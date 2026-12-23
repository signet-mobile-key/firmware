#include "mira_usb_hid.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "usb/usb_host.h"
#include "usb/usb_types_ch9.h"

#define MIRA_USB_HID_TASK_NAME          "mira_usb"
#define MIRA_USB_HID_TASK_STACK         4096
#define MIRA_USB_HID_TASK_PRIO          5
#define MIRA_USB_HID_REPORT_SIZE        64
#define MIRA_USB_HID_CTRL_DESC_MAX      56
#define MIRA_USB_HID_USAGE_PAGE_FIDO    0xF1D0u
#define MIRA_USB_HID_HID_REPORT_DESC    0x22u
#define MIRA_USB_HID_CANCEL_WAIT_MS     200
#define MIRA_USB_HID_MAX_PENDING_DEVS   4
#define MIRA_USB_HID_CLIENT_EVENTS      8
#define MIRA_USB_HID_EVENT_WAIT_TICKS   pdMS_TO_TICKS(10)

/* Note: the ESP32-S3 USB OTG host owns GPIO19/20. The native USB
 * Serial/JTAG console is disabled in sdkconfig.defaults
 * (CONFIG_ESP_CONSOLE_SECONDARY_NONE=y); use the primary UART console for
 * logs while the USB host stack is active. */

static const char *TAG = "mira_usb";

typedef struct {
    usb_transfer_t *xfer;
    SemaphoreHandle_t done;
    bool submitted;
    bool completed;
    bool aborted;
    usb_transfer_status_t status;
    int actual;
} hid_pipe_t;

typedef struct {
    uint8_t interface_num;
    uint8_t alt_setting;
    uint8_t in_ep;
    uint8_t out_ep;
} hid_match_t;

typedef struct {
    bool started;
    bool init_in_progress;
    bool startup_ok;
    SemaphoreHandle_t startup_sem;
    SemaphoreHandle_t lock;
    usb_host_client_handle_t client;
    usb_device_handle_t dev;
    uint8_t interface_num;
    uint8_t interface_alt;
    bool iface_claimed;
    uint8_t in_ep_addr;
    uint8_t out_ep_addr;
    hid_pipe_t in;
    hid_pipe_t out;
    int active_ops;
    bool present;
    bool cleanup_pending;
    bool gone_pending;
    usb_device_handle_t gone_dev;
    uint8_t pending_addrs[MIRA_USB_HID_MAX_PENDING_DEVS];
    size_t pending_addr_head;
    size_t pending_addr_count;
} hid_state_t;

static hid_state_t s;
static portMUX_TYPE s_init_mux = portMUX_INITIALIZER_UNLOCKED;

static bool state_present(void)
{
    return __atomic_load_n(&s.present, __ATOMIC_ACQUIRE);
}

static void state_set_present(bool present)
{
    __atomic_store_n(&s.present, present, __ATOMIC_RELEASE);
}

static uint32_t default_timeout_ms(void)
{
    return (uint32_t)CONFIG_MIRA_AGENT_USB_TIMEOUT_MS;
}

static void queue_new_device(uint8_t addr)
{
    if (s.pending_addr_count >= MIRA_USB_HID_MAX_PENDING_DEVS) {
        /* Keep the most recent event rather than dropping a newly attached key. */
        s.pending_addr_head = (s.pending_addr_head + 1) % MIRA_USB_HID_MAX_PENDING_DEVS;
        s.pending_addr_count--;
    }
    size_t tail = (s.pending_addr_head + s.pending_addr_count) % MIRA_USB_HID_MAX_PENDING_DEVS;
    s.pending_addrs[tail] = addr;
    s.pending_addr_count++;
}

static bool pop_new_device(uint8_t *addr)
{
    if (s.pending_addr_count == 0) return false;
    *addr = s.pending_addrs[s.pending_addr_head];
    s.pending_addr_head = (s.pending_addr_head + 1) % MIRA_USB_HID_MAX_PENDING_DEVS;
    s.pending_addr_count--;
    return true;
}

static void clear_pending_devices(void)
{
    s.pending_addr_head = 0;
    s.pending_addr_count = 0;
}

static void client_event_cb(const usb_host_client_event_msg_t *event_msg, void *arg)
{
    (void)arg;
    switch (event_msg->event) {
    case USB_HOST_CLIENT_EVENT_NEW_DEV:
        queue_new_device(event_msg->new_dev.address);
        break;
    case USB_HOST_CLIENT_EVENT_DEV_GONE:
        s.gone_pending = true;
        s.gone_dev = event_msg->dev_gone.dev_hdl;
        break;
    default:
        break;
    }
}

static void transfer_done_cb(usb_transfer_t *transfer)
{
    hid_pipe_t *p = (hid_pipe_t *)transfer->context;
    if (p == NULL || s.lock == NULL) return;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    p->submitted = false;
    p->completed = true;
    p->status = transfer->status;
    p->actual = transfer->actual_num_bytes;
    xSemaphoreGive(s.lock);
    if (p->done != NULL) {
        xSemaphoreGive(p->done);
    }
}

static bool report_descriptor_matches_fido(const uint8_t *desc, size_t len)
{
    size_t i = 0;
    while (i < len) {
        uint8_t prefix = desc[i++];
        if (prefix == 0xFEu) {
            /* Long item: 0xFE, bDataSize, bLongItemTag, data. */
            if (i + 2 > len) return false;
            uint8_t data_size = desc[i++];
            i++; /* long item tag */
            if ((size_t)data_size > len - i) return false;
            i += data_size;
            continue;
        }
        uint8_t size_code = prefix & 0x03u;
        size_t data_size = (size_code == 3u) ? 4u : (size_t)size_code;
        unsigned type = (prefix >> 2) & 0x03u;
        unsigned tag = (prefix >> 4) & 0x0Fu;
        if (data_size > len - i) return false;
        if (type == 1u && tag == 0u) {
            /* Global Usage Page item. The first usage page identifies the
             * interface's top-level application collection. */
            uint32_t page = 0;
            for (size_t b = 0; b < data_size; b++) {
                page |= (uint32_t)desc[i + b] << (8u * b);
            }
            return page == MIRA_USB_HID_USAGE_PAGE_FIDO;
        }
        i += data_size;
    }
    return false;
}

static bool wait_pipe_pumped(hid_pipe_t *p, uint32_t timeout_ms)
{
    TickType_t start = xTaskGetTickCount();
    TickType_t timeout_ticks = pdMS_TO_TICKS(timeout_ms);
    if (timeout_ticks == 0) timeout_ticks = 1;
    for (;;) {
        if (xSemaphoreTake(p->done, 0) == pdTRUE) return true;
        if (s.gone_pending) return false;
        uint32_t flags = 0;
        (void)usb_host_lib_handle_events(0, &flags);
        if (s.client != NULL) {
            (void)usb_host_client_handle_events(s.client, 0);
        }
        if (xSemaphoreTake(p->done, 0) == pdTRUE) return true;
        if (s.gone_pending) return false;
        if ((TickType_t)(xTaskGetTickCount() - start) >= timeout_ticks) return false;
        vTaskDelay(1);
    }
}

static bool control_get_report_descriptor(usb_device_handle_t dev, hid_pipe_t *p,
                                          uint8_t interface_num, uint8_t *desc_out,
                                          size_t desc_cap, size_t *desc_len)
{
    if (desc_out == NULL || desc_len == NULL) return false;
    *desc_len = 0;
    if (p->done == NULL) return false;

    xSemaphoreTake(p->done, 0);
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (p->xfer == NULL || p->submitted) {
        xSemaphoreGive(s.lock);
        return false;
    }
    usb_transfer_t *t = p->xfer;
    size_t req_len = MIRA_USB_HID_CTRL_DESC_MAX;
    if (req_len > desc_cap) req_len = desc_cap;
    if (req_len == 0) {
        xSemaphoreGive(s.lock);
        return false;
    }

    usb_setup_packet_t setup;
    memset(&setup, 0, sizeof(setup));
    setup.bmRequestType = USB_BM_REQUEST_TYPE_DIR_IN |
                          USB_BM_REQUEST_TYPE_TYPE_STANDARD |
                          USB_BM_REQUEST_TYPE_RECIP_INTERFACE;
    setup.bRequest = USB_B_REQUEST_GET_DESCRIPTOR;
    setup.wValue = (uint16_t)((uint16_t)MIRA_USB_HID_HID_REPORT_DESC << 8);
    setup.wIndex = interface_num;
    setup.wLength = (uint16_t)req_len;
    memcpy(t->data_buffer, &setup, sizeof(setup));
    memset(t->data_buffer + sizeof(setup), 0, req_len);

    t->device_handle = dev;
    t->bEndpointAddress = 0;
    t->num_bytes = (int)(sizeof(setup) + req_len);
    t->actual_num_bytes = 0;
    t->flags = 0;
    t->timeout_ms = default_timeout_ms();
    t->callback = transfer_done_cb;
    t->context = p;

    p->completed = false;
    p->aborted = false;
    p->status = USB_TRANSFER_STATUS_ERROR;
    p->actual = 0;
    p->submitted = true;
    xSemaphoreGive(s.lock);

    esp_err_t err = usb_host_transfer_submit_control(s.client, t);
    if (err != ESP_OK) {
        xSemaphoreTake(s.lock, portMAX_DELAY);
        p->submitted = false;
        xSemaphoreGive(s.lock);
        ESP_LOGW(TAG, "HID report descriptor request submit failed: %s", esp_err_to_name(err));
        return false;
    }

    bool signaled = wait_pipe_pumped(p, default_timeout_ms());
    xSemaphoreTake(s.lock, portMAX_DELAY);
    usb_transfer_status_t status = p->status;
    int actual = p->actual;
    bool submitted = p->submitted;
    xSemaphoreGive(s.lock);

    bool ok = false;
    if (signaled && status == USB_TRANSFER_STATUS_COMPLETED &&
            actual >= (int)sizeof(usb_setup_packet_t)) {
        size_t data_len = (size_t)actual - sizeof(usb_setup_packet_t);
        if (data_len > req_len) data_len = req_len;
        if (data_len > desc_cap) data_len = desc_cap;
        if (data_len > 0) {
            memcpy(desc_out, t->data_buffer + sizeof(usb_setup_packet_t), data_len);
            *desc_len = data_len;
            ok = true;
        }
    } else if (!signaled && submitted) {
        ESP_LOGW(TAG, "HID report descriptor request timed out");
    }
    return ok;
}

static bool find_fido_interface(usb_device_handle_t dev, hid_match_t *match)
{
    const usb_config_desc_t *cfg = NULL;
    esp_err_t err = usb_host_get_active_config_descriptor(dev, &cfg);
    if (err != ESP_OK || cfg == NULL) {
        ESP_LOGD(TAG, "active configuration descriptor unavailable: %s", esp_err_to_name(err));
        return false;
    }

    const usb_standard_desc_t *desc = (const usb_standard_desc_t *)cfg;
    int offset = 0;
    while ((desc = usb_parse_next_descriptor(desc, cfg->wTotalLength, &offset)) != NULL) {
        if (s.gone_pending) return false;
        if (desc->bDescriptorType != USB_B_DESCRIPTOR_TYPE_INTERFACE) continue;
        if (desc->bLength < sizeof(usb_intf_desc_t)) continue;
        const usb_intf_desc_t *intf = (const usb_intf_desc_t *)desc;
        if (intf->bInterfaceClass != USB_CLASS_HID) continue;

        uint8_t in_ep = 0;
        uint8_t out_ep = 0;
        bool have_in = false;
        bool have_out = false;
        int intf_offset = offset;
        for (int i = 0; i < (int)intf->bNumEndpoints; i++) {
            int ep_offset = intf_offset;
            const usb_ep_desc_t *ep = usb_parse_endpoint_descriptor_by_index(
                intf, i, cfg->wTotalLength, &ep_offset);
            if (ep == NULL) break;
            if (USB_EP_DESC_GET_XFERTYPE(ep) != USB_TRANSFER_TYPE_INTR) continue;
            if (USB_EP_DESC_GET_MPS(ep) != MIRA_USB_HID_REPORT_SIZE) continue;
            if (USB_EP_DESC_GET_EP_DIR(ep)) {
                if (!have_in) {
                    have_in = true;
                    in_ep = ep->bEndpointAddress;
                }
            } else {
                if (!have_out) {
                    have_out = true;
                    out_ep = ep->bEndpointAddress;
                }
            }
        }
        if (!have_in || !have_out) continue;

        uint8_t report_desc[MIRA_USB_HID_CTRL_DESC_MAX];
        size_t report_len = 0;
        bool got = control_get_report_descriptor(dev, &s.in, intf->bInterfaceNumber,
                                                 report_desc, sizeof(report_desc),
                                                 &report_len);
        if (!got) {
            xSemaphoreTake(s.lock, portMAX_DELAY);
            bool in_flight = s.in.submitted;
            xSemaphoreGive(s.lock);
            if (in_flight || s.gone_pending) return false;
            continue;
        }
        if (!report_descriptor_matches_fido(report_desc, report_len)) continue;

        match->interface_num = intf->bInterfaceNumber;
        match->alt_setting = intf->bAlternateSetting;
        match->in_ep = in_ep;
        match->out_ep = out_ep;
        return true;
    }
    return false;
}

static void request_cleanup(void)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    s.cleanup_pending = true;
    xSemaphoreGive(s.lock);
}

static void open_and_probe(uint8_t addr)
{
    usb_device_handle_t dev = NULL;
    esp_err_t err = usb_host_device_open(s.client, addr, &dev);
    if (err != ESP_OK || dev == NULL) {
        ESP_LOGW(TAG, "failed to open USB device at address %u: %s",
                 (unsigned)addr, esp_err_to_name(err));
        return;
    }

    usb_transfer_t *in_t = NULL;
    usb_transfer_t *out_t = NULL;
    err = usb_host_transfer_alloc(MIRA_USB_HID_REPORT_SIZE, 0, &in_t);
    if (err != ESP_OK || in_t == NULL) {
        ESP_LOGE(TAG, "failed to allocate HID IN transfer: %s", esp_err_to_name(err));
        usb_host_device_close(s.client, dev);
        return;
    }
    err = usb_host_transfer_alloc(MIRA_USB_HID_REPORT_SIZE, 0, &out_t);
    if (err != ESP_OK || out_t == NULL) {
        ESP_LOGE(TAG, "failed to allocate HID OUT transfer: %s", esp_err_to_name(err));
        usb_host_transfer_free(in_t);
        usb_host_device_close(s.client, dev);
        return;
    }

    xSemaphoreTake(s.lock, portMAX_DELAY);
    s.dev = dev;
    s.iface_claimed = false;
    s.interface_num = 0;
    s.interface_alt = 0;
    s.in_ep_addr = 0;
    s.out_ep_addr = 0;
    s.in.xfer = in_t;
    s.out.xfer = out_t;
    s.in.submitted = false;
    s.in.completed = false;
    s.in.aborted = false;
    s.in.status = USB_TRANSFER_STATUS_ERROR;
    s.in.actual = 0;
    s.out.submitted = false;
    s.out.completed = false;
    s.out.aborted = false;
    s.out.status = USB_TRANSFER_STATUS_ERROR;
    s.out.actual = 0;
    s.cleanup_pending = false;
    state_set_present(false);
    in_t->device_handle = dev;
    in_t->bEndpointAddress = 0;
    in_t->num_bytes = 0;
    in_t->actual_num_bytes = 0;
    in_t->flags = 0;
    in_t->timeout_ms = default_timeout_ms();
    in_t->callback = transfer_done_cb;
    in_t->context = &s.in;
    out_t->device_handle = dev;
    out_t->bEndpointAddress = 0;
    out_t->num_bytes = 0;
    out_t->actual_num_bytes = 0;
    out_t->flags = 0;
    out_t->timeout_ms = default_timeout_ms();
    out_t->callback = transfer_done_cb;
    out_t->context = &s.out;
    xSemaphoreGive(s.lock);
    xSemaphoreTake(s.in.done, 0);
    xSemaphoreTake(s.out.done, 0);

    hid_match_t match;
    if (!find_fido_interface(dev, &match)) {
        if (!s.gone_pending) {
            ESP_LOGD(TAG, "USB device %u has no FIDO2 HID interface", (unsigned)addr);
        }
        request_cleanup();
        return;
    }
    if (s.gone_pending) {
        request_cleanup();
        return;
    }

    err = usb_host_interface_claim(s.client, dev, match.interface_num, match.alt_setting);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "failed to claim FIDO HID interface %u: %s",
                 (unsigned)match.interface_num, esp_err_to_name(err));
        request_cleanup();
        return;
    }

    xSemaphoreTake(s.lock, portMAX_DELAY);
    s.iface_claimed = true;
    s.interface_num = match.interface_num;
    s.interface_alt = match.alt_setting;
    s.in_ep_addr = match.in_ep;
    s.out_ep_addr = match.out_ep;
    in_t->device_handle = dev;
    in_t->bEndpointAddress = match.in_ep;
    in_t->num_bytes = MIRA_USB_HID_REPORT_SIZE;
    in_t->actual_num_bytes = 0;
    in_t->flags = 0;
    in_t->timeout_ms = default_timeout_ms();
    in_t->callback = transfer_done_cb;
    in_t->context = &s.in;
    out_t->device_handle = dev;
    out_t->bEndpointAddress = match.out_ep;
    out_t->num_bytes = MIRA_USB_HID_REPORT_SIZE;
    out_t->actual_num_bytes = 0;
    out_t->flags = 0;
    out_t->timeout_ms = default_timeout_ms();
    out_t->callback = transfer_done_cb;
    out_t->context = &s.out;
    s.in.submitted = false;
    s.in.completed = false;
    s.in.aborted = false;
    s.in.status = USB_TRANSFER_STATUS_ERROR;
    s.in.actual = 0;
    s.out.submitted = false;
    s.out.completed = false;
    s.out.aborted = false;
    s.out.status = USB_TRANSFER_STATUS_ERROR;
    s.out.actual = 0;
    if (s.gone_pending) {
        s.cleanup_pending = true;
        xSemaphoreGive(s.lock);
        return;
    }
    s.cleanup_pending = false;
    clear_pending_devices();
    state_set_present(true);
    xSemaphoreGive(s.lock);

    ESP_LOGI(TAG, "FIDO2 HID interface %u claimed (IN 0x%02x, OUT 0x%02x)",
             (unsigned)match.interface_num, (unsigned)match.in_ep, (unsigned)match.out_ep);
}

static void process_pending_gone(void)
{
    if (!s.gone_pending) return;
    usb_device_handle_t gone = s.gone_dev;
    s.gone_pending = false;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (s.dev != NULL && s.dev == gone) {
        state_set_present(false);
        s.in.aborted = true;
        s.out.aborted = true;
        s.cleanup_pending = true;
        if (s.in.done != NULL) xSemaphoreGive(s.in.done);
        if (s.out.done != NULL) xSemaphoreGive(s.out.done);
    }
    xSemaphoreGive(s.lock);
}

static void process_cleanup(void)
{
    if (!s.cleanup_pending) return;

    usb_device_handle_t dev;
    bool claimed;
    uint8_t iface;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (s.active_ops > 0 || s.in.submitted || s.out.submitted) {
        xSemaphoreGive(s.lock);
        return;
    }
    dev = s.dev;
    claimed = s.iface_claimed;
    iface = s.interface_num;
    xSemaphoreGive(s.lock);

    if (dev == NULL) {
        xSemaphoreTake(s.lock, portMAX_DELAY);
        s.cleanup_pending = false;
        xSemaphoreGive(s.lock);
        return;
    }

    if (claimed) {
        esp_err_t err = usb_host_interface_release(s.client, dev, iface);
        if (err != ESP_OK) {
            ESP_LOGD(TAG, "interface release pending: %s", esp_err_to_name(err));
            return;
        }
        xSemaphoreTake(s.lock, portMAX_DELAY);
        if (s.dev == dev) s.iface_claimed = false;
        xSemaphoreGive(s.lock);
    }

    esp_err_t err = usb_host_device_close(s.client, dev);
    if (err != ESP_OK) {
        ESP_LOGD(TAG, "device close pending: %s", esp_err_to_name(err));
        return;
    }

    usb_transfer_t *in_t = NULL;
    usb_transfer_t *out_t = NULL;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (s.dev == dev) {
        in_t = s.in.xfer;
        out_t = s.out.xfer;
        s.in.xfer = NULL;
        s.out.xfer = NULL;
        s.dev = NULL;
        s.iface_claimed = false;
        s.interface_num = 0;
        s.interface_alt = 0;
        s.in_ep_addr = 0;
        s.out_ep_addr = 0;
        s.in.submitted = false;
        s.in.completed = false;
        s.in.aborted = false;
        s.in.status = USB_TRANSFER_STATUS_ERROR;
        s.in.actual = 0;
        s.out.submitted = false;
        s.out.completed = false;
        s.out.aborted = false;
        s.out.status = USB_TRANSFER_STATUS_ERROR;
        s.out.actual = 0;
        state_set_present(false);
        s.cleanup_pending = false;
    }
    xSemaphoreGive(s.lock);
    usb_host_transfer_free(in_t);
    usb_host_transfer_free(out_t);
}

static void process_pending_new(void)
{
    if (s.dev != NULL || s.cleanup_pending || s.pending_addr_count == 0) return;
    uint8_t addr = 0;
    if (!pop_new_device(&addr)) return;
    open_and_probe(addr);
}

static void usb_event_task(void *arg)
{
    (void)arg;
    usb_host_config_t host_config = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    esp_err_t err = usb_host_install(&host_config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB host install failed: %s", esp_err_to_name(err));
        s.startup_ok = false;
        xSemaphoreGive(s.startup_sem);
        vTaskDelete(NULL);
        return;
    }

    usb_host_client_config_t client_config = {
        .is_synchronous = false,
        .max_num_event_msg = MIRA_USB_HID_CLIENT_EVENTS,
        .async = {
            .client_event_callback = client_event_cb,
            .callback_arg = NULL,
        },
    };
    err = usb_host_client_register(&client_config, &s.client);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB host client register failed: %s", esp_err_to_name(err));
        s.client = NULL;
        (void)usb_host_uninstall();
        s.startup_ok = false;
        xSemaphoreGive(s.startup_sem);
        vTaskDelete(NULL);
        return;
    }

    s.startup_ok = true;
    xSemaphoreGive(s.startup_sem);

    for (;;) {
        uint32_t flags = 0;
        (void)usb_host_lib_handle_events(0, &flags);
        if (s.client != NULL) {
            (void)usb_host_client_handle_events(s.client, MIRA_USB_HID_EVENT_WAIT_TICKS);
        }
        process_pending_gone();
        process_cleanup();
        process_pending_new();
        if (s.gone_pending) {
            process_pending_gone();
            process_cleanup();
        }
    }
}

static void cancel_pipe(hid_pipe_t *p, uint8_t ep_addr)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    usb_device_handle_t dev = s.dev;
    bool submitted = p->submitted;
    xSemaphoreGive(s.lock);
    if (!submitted || dev == NULL) return;

    esp_err_t err = usb_host_endpoint_halt(dev, ep_addr);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "endpoint halt failed on 0x%02x: %s", ep_addr, esp_err_to_name(err));
    }
    err = usb_host_endpoint_flush(dev, ep_addr);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "endpoint flush failed on 0x%02x: %s", ep_addr, esp_err_to_name(err));
    }

    TickType_t wait = pdMS_TO_TICKS(MIRA_USB_HID_CANCEL_WAIT_MS);
    if (wait == 0) wait = 1;
    if (xSemaphoreTake(p->done, wait) != pdTRUE) {
        ESP_LOGW(TAG, "timed out waiting for canceled transfer on endpoint 0x%02x", ep_addr);
    }

    bool present;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    submitted = p->submitted;
    present = state_present();
    xSemaphoreGive(s.lock);
    if (!submitted && present) {
        err = usb_host_endpoint_clear(dev, ep_addr);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "endpoint clear failed on 0x%02x: %s", ep_addr, esp_err_to_name(err));
        }
    }
}

static usb_transfer_t *begin_transfer(hid_pipe_t *p, bool is_out, uint32_t timeout_ms,
                                      const uint8_t *send_report, uint8_t *ep_addr_out)
{
    if (p->done == NULL || s.lock == NULL) return NULL;
    xSemaphoreTake(p->done, 0);
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (!state_present() || p->xfer == NULL || p->submitted || s.dev == NULL) {
        xSemaphoreGive(s.lock);
        return NULL;
    }
    usb_transfer_t *t = p->xfer;
    uint8_t ep = is_out ? s.out_ep_addr : s.in_ep_addr;
    p->completed = false;
    p->aborted = false;
    p->status = USB_TRANSFER_STATUS_ERROR;
    p->actual = 0;
    p->submitted = true;
    s.active_ops++;
    t->device_handle = s.dev;
    t->bEndpointAddress = ep;
    t->num_bytes = MIRA_USB_HID_REPORT_SIZE;
    t->actual_num_bytes = 0;
    t->flags = 0;
    t->timeout_ms = timeout_ms;
    t->callback = transfer_done_cb;
    t->context = p;
    if (send_report != NULL) {
        memcpy(t->data_buffer, send_report, MIRA_USB_HID_REPORT_SIZE);
    } else {
        memset(t->data_buffer, 0, MIRA_USB_HID_REPORT_SIZE);
    }
    *ep_addr_out = ep;
    xSemaphoreGive(s.lock);
    return t;
}

static bool finish_transfer(hid_pipe_t *p, usb_transfer_t *t, uint8_t ep_addr,
                            uint32_t timeout_ms, bool is_in,
                            uint8_t report[MIRA_USB_HID_REPORT_SIZE])
{
    TickType_t ticks = pdMS_TO_TICKS(timeout_ms);
    if (ticks == 0) ticks = 1;
    bool signaled = (xSemaphoreTake(p->done, ticks) == pdTRUE);
    if (!signaled) {
        bool need_cancel;
        xSemaphoreTake(s.lock, portMAX_DELAY);
        need_cancel = p->submitted && !p->aborted && state_present();
        xSemaphoreGive(s.lock);
        if (need_cancel) cancel_pipe(p, ep_addr);
        xSemaphoreTake(s.lock, portMAX_DELAY);
        s.active_ops--;
        xSemaphoreGive(s.lock);
        return false;
    }

    xSemaphoreTake(s.lock, portMAX_DELAY);
    bool aborted = p->aborted || !state_present();
    bool completed = p->completed;
    usb_transfer_status_t status = p->status;
    int actual = p->actual;
    xSemaphoreGive(s.lock);

    bool ok = false;
    if (!aborted && completed && status == USB_TRANSFER_STATUS_COMPLETED) {
        if (is_in) {
            if (report != NULL && actual > 0 && actual <= MIRA_USB_HID_REPORT_SIZE) {
                memcpy(report, t->data_buffer, (size_t)actual);
                if (actual < MIRA_USB_HID_REPORT_SIZE) {
                    memset(report + actual, 0, MIRA_USB_HID_REPORT_SIZE - (size_t)actual);
                }
                ok = true;
            }
        } else {
            ok = (actual == MIRA_USB_HID_REPORT_SIZE);
        }
    }

    xSemaphoreTake(s.lock, portMAX_DELAY);
    s.active_ops--;
    xSemaphoreGive(s.lock);
    return ok;
}

static bool submit_started_transfer(hid_pipe_t *p, usb_transfer_t *t, uint8_t ep_addr,
                                    uint32_t timeout_ms, bool is_in,
                                    uint8_t report[MIRA_USB_HID_REPORT_SIZE])
{
    esp_err_t err = usb_host_transfer_submit(t);
    if (err != ESP_OK) {
        xSemaphoreTake(s.lock, portMAX_DELAY);
        p->submitted = false;
        s.active_ops--;
        xSemaphoreGive(s.lock);
        ESP_LOGW(TAG, "HID report submit failed on endpoint 0x%02x: %s",
                 ep_addr, esp_err_to_name(err));
        return false;
    }
    return finish_transfer(p, t, ep_addr, timeout_ms, is_in, report);
}

static bool usb_hid_send(void *ctx, const uint8_t report[64], uint32_t timeout_ms)
{
    if (ctx != &s || report == NULL) return false;
    if (timeout_ms == 0) timeout_ms = default_timeout_ms();
    hid_pipe_t *p = &s.out;
    uint8_t ep_addr = 0;
    usb_transfer_t *t = begin_transfer(p, true, timeout_ms, report, &ep_addr);
    if (t == NULL) return false;
    return submit_started_transfer(p, t, ep_addr, timeout_ms, false, NULL);
}

static bool usb_hid_recv(void *ctx, uint8_t report[64], uint32_t timeout_ms)
{
    if (ctx != &s || report == NULL) return false;
    if (timeout_ms == 0) timeout_ms = default_timeout_ms();
    hid_pipe_t *p = &s.in;
    uint8_t ep_addr = 0;
    usb_transfer_t *t = begin_transfer(p, false, timeout_ms, NULL, &ep_addr);
    if (t == NULL) return false;
    return submit_started_transfer(p, t, ep_addr, timeout_ms, true, report);
}

static const mira_hid_transport_ops_t s_ops = {
    .send = usb_hid_send,
    .recv = usb_hid_recv,
};

bool mira_usb_hid_init(void)
{
    portENTER_CRITICAL(&s_init_mux);
    if (__atomic_load_n(&s.started, __ATOMIC_ACQUIRE)) {
        portEXIT_CRITICAL(&s_init_mux);
        return true;
    }
    if (__atomic_load_n(&s.init_in_progress, __ATOMIC_ACQUIRE)) {
        portEXIT_CRITICAL(&s_init_mux);
        while (__atomic_load_n(&s.init_in_progress, __ATOMIC_ACQUIRE)) {
            vTaskDelay(1);
        }
        return __atomic_load_n(&s.started, __ATOMIC_ACQUIRE);
    }
    __atomic_store_n(&s.init_in_progress, true, __ATOMIC_RELEASE);
    portEXIT_CRITICAL(&s_init_mux);

    bool ok = false;
    s.lock = xSemaphoreCreateMutex();
    s.in.done = xSemaphoreCreateBinary();
    s.out.done = xSemaphoreCreateBinary();
    s.startup_sem = xSemaphoreCreateBinary();
    if (s.lock == NULL || s.in.done == NULL || s.out.done == NULL || s.startup_sem == NULL) {
        ESP_LOGE(TAG, "failed to allocate USB HID synchronization objects");
        goto out;
    }

    s.startup_ok = false;
    if (xTaskCreate(usb_event_task, MIRA_USB_HID_TASK_NAME, MIRA_USB_HID_TASK_STACK,
                    NULL, MIRA_USB_HID_TASK_PRIO, NULL) != pdPASS) {
        ESP_LOGE(TAG, "failed to create USB event task");
        goto out;
    }
    if (xSemaphoreTake(s.startup_sem, portMAX_DELAY) != pdTRUE) {
        ESP_LOGE(TAG, "USB event task did not report startup");
        goto out;
    }
    ok = s.startup_ok;

out:
    if (!ok) {
        if (s.startup_sem != NULL) {
            vSemaphoreDelete(s.startup_sem);
            s.startup_sem = NULL;
        }
        if (s.in.done != NULL) {
            vSemaphoreDelete(s.in.done);
            s.in.done = NULL;
        }
        if (s.out.done != NULL) {
            vSemaphoreDelete(s.out.done);
            s.out.done = NULL;
        }
        if (s.lock != NULL) {
            vSemaphoreDelete(s.lock);
            s.lock = NULL;
        }
    }
    __atomic_store_n(&s.started, ok, __ATOMIC_RELEASE);
    __atomic_store_n(&s.init_in_progress, false, __ATOMIC_RELEASE);
    return ok;
}

bool mira_usb_hid_present(void)
{
    return state_present();
}

const mira_hid_transport_ops_t *mira_usb_hid_ops(void)
{
    return &s_ops;
}

void *mira_usb_hid_ctx(void)
{
    return &s;
}
