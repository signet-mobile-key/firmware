#include "signet_usb_hid.h"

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

#define SIGNET_USB_HID_TASK_NAME          "signet_usb"
#define SIGNET_USB_HID_TASK_STACK         4096
#define SIGNET_USB_HID_TASK_PRIO          5
#define SIGNET_USB_HID_REPORT_SIZE        64
#define SIGNET_USB_HID_CTRL_DESC_MAX      56
#define SIGNET_USB_HID_USAGE_PAGE_FIDO    0xF1D0u
#define SIGNET_USB_HID_HID_REPORT_DESC    0x22u
#define SIGNET_USB_HID_CANCEL_WAIT_MS     200
#define SIGNET_USB_HID_CANCEL_ATTEMPTS    2
#define SIGNET_USB_HID_CLEANUP_ABANDON_MS 1000
/* ESP-IDF 5.5.7 has no public API to halt/flush a control transfer on the
 * default EP0 pipe. A timed-out HID descriptor probe therefore quarantines
 * only its own slot; the remaining static slots keep processing new devices
 * while cleanup defers closing the stuck device until callback/disconnect. */
#define SIGNET_USB_HID_MAX_SLOTS          3
#define SIGNET_USB_HID_MAX_PENDING_DEVS   4
#define SIGNET_USB_HID_CLIENT_EVENTS      8
#define SIGNET_USB_HID_EVENT_WAIT_TICKS   pdMS_TO_TICKS(10)

/* Note: the ESP32-S3 USB OTG host owns GPIO19/20. The native USB
 * Serial/JTAG console is disabled in sdkconfig.defaults
 * (CONFIG_ESP_CONSOLE_SECONDARY_NONE=y); use the primary UART console for
 * logs while the USB host stack is active. */

static const char *TAG = "signet_usb";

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
    bool in_use;
    bool abandoned;
    bool present;
    bool iface_claimed;
    uint8_t interface_num;
    uint8_t interface_alt;
    uint8_t in_ep_addr;
    uint8_t out_ep_addr;
    usb_device_handle_t dev;
    hid_pipe_t in;
    hid_pipe_t out;
    int active_ops;
    bool cleanup_pending;
    TickType_t cleanup_since;
    bool gone_pending;
} hid_slot_t;

typedef struct {
    bool started;
    bool init_in_progress;
    bool startup_ok;
    SemaphoreHandle_t startup_sem;
    SemaphoreHandle_t lock;
    usb_host_client_handle_t client;
    hid_slot_t slots[SIGNET_USB_HID_MAX_SLOTS];
    hid_slot_t *active;
    bool present;
    uint8_t pending_addrs[SIGNET_USB_HID_MAX_PENDING_DEVS];
    size_t pending_addr_head;
    size_t pending_addr_count;
    bool pool_exhausted_logged;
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
    return (uint32_t)CONFIG_SIGNET_AGENT_USB_TIMEOUT_MS;
}

static void queue_new_device(uint8_t addr)
{
    if (s.pending_addr_count >= SIGNET_USB_HID_MAX_PENDING_DEVS) {
        /* Keep the most recent event rather than dropping a newly attached key. */
        s.pending_addr_head = (s.pending_addr_head + 1) % SIGNET_USB_HID_MAX_PENDING_DEVS;
        s.pending_addr_count--;
    }
    size_t tail = (s.pending_addr_head + s.pending_addr_count) % SIGNET_USB_HID_MAX_PENDING_DEVS;
    s.pending_addrs[tail] = addr;
    s.pending_addr_count++;
}

static bool pop_new_device(uint8_t *addr)
{
    if (s.pending_addr_count == 0) return false;
    *addr = s.pending_addrs[s.pending_addr_head];
    s.pending_addr_head = (s.pending_addr_head + 1) % SIGNET_USB_HID_MAX_PENDING_DEVS;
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
        /* Multiple slots may exist while an abandoned probe drains. Match the
         * event to its device handle so a stuck slot cannot hide disconnect
         * handling for the active device (or vice versa). */
        for (int i = 0; i < SIGNET_USB_HID_MAX_SLOTS; i++) {
            hid_slot_t *slot = &s.slots[i];
            if (slot->in_use && slot->dev == event_msg->dev_gone.dev_hdl) {
                slot->gone_pending = true;
                break;
            }
        }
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
    SemaphoreHandle_t done = p->done;
    xSemaphoreGive(s.lock);
    if (done != NULL) {
        xSemaphoreGive(done);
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
            return page == SIGNET_USB_HID_USAGE_PAGE_FIDO;
        }
        i += data_size;
    }
    return false;
}

static void slot_request_cleanup_locked(hid_slot_t *slot)
{
    if (!slot->cleanup_pending) {
        slot->cleanup_pending = true;
        slot->cleanup_since = xTaskGetTickCount();
    }
}

static void wake_slot_waiters_locked(hid_slot_t *slot)
{
    if (slot->in.done != NULL) xSemaphoreGive(slot->in.done);
    if (slot->out.done != NULL) xSemaphoreGive(slot->out.done);
}

static void abandon_active_slot_locked(hid_slot_t *slot, const char *reason)
{
    bool newly_abandoned = !slot->abandoned;

    if (s.active == slot) {
        s.active = NULL;
        state_set_present(false);
    }
    slot->present = false;
    slot->abandoned = true;
    slot->in.aborted = true;
    slot->out.aborted = true;
    slot_request_cleanup_locked(slot);
    wake_slot_waiters_locked(slot);

    if (newly_abandoned) {
        ESP_LOGW(TAG, "quarantining USB device slot until transfer completion/disconnect (%s); new devices may use another slot",
                 reason);
    }
}

static bool wait_pipe_pumped(hid_slot_t *slot, hid_pipe_t *p, uint32_t timeout_ms)
{
    TickType_t start = xTaskGetTickCount();
    TickType_t timeout_ticks = pdMS_TO_TICKS(timeout_ms);
    if (timeout_ticks == 0) timeout_ticks = 1;
    for (;;) {
        if (xSemaphoreTake(p->done, 0) == pdTRUE) return true;
        if (slot->gone_pending || slot->abandoned) return false;
        uint32_t flags = 0;
        (void)usb_host_lib_handle_events(0, &flags);
        if (s.client != NULL) {
            (void)usb_host_client_handle_events(s.client, 0);
        }
        if (xSemaphoreTake(p->done, 0) == pdTRUE) return true;
        if (slot->gone_pending || slot->abandoned) return false;
        if ((TickType_t)(xTaskGetTickCount() - start) >= timeout_ticks) return false;
        vTaskDelay(1);
    }
}

static bool control_get_report_descriptor(hid_slot_t *slot, uint8_t interface_num,
                                          uint8_t *desc_out, size_t desc_cap,
                                          size_t *desc_len)
{
    if (desc_out == NULL || desc_len == NULL) return false;
    *desc_len = 0;
    hid_pipe_t *p = &slot->in;
    if (p->done == NULL || slot->dev == NULL) return false;

    while (xSemaphoreTake(p->done, 0) == pdTRUE) {
    }
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (p->xfer == NULL || p->submitted) {
        xSemaphoreGive(s.lock);
        return false;
    }
    usb_transfer_t *t = p->xfer;
    size_t req_len = SIGNET_USB_HID_CTRL_DESC_MAX;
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
    setup.wValue = (uint16_t)((uint16_t)SIGNET_USB_HID_HID_REPORT_DESC << 8);
    setup.wIndex = interface_num;
    setup.wLength = (uint16_t)req_len;
    memcpy(t->data_buffer, &setup, sizeof(setup));
    memset(t->data_buffer + sizeof(setup), 0, req_len);

    t->device_handle = slot->dev;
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

    bool signaled = wait_pipe_pumped(slot, p, default_timeout_ms());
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
    } else if (!signaled) {
        if (submitted) {
            /* ESP-IDF 5.5.7 limitation: usb_host_endpoint_halt/flush/clear()
             * only resolve non-default EP1-16 pipes, so there is no public way
             * to abort a control transfer on the default EP0 pipe. Closing the
             * device is also illegal while the transfer is in flight (the USBH
             * close path asserts zero in-flight control transfers). The caller
             * therefore quarantines this device slot until the EP0 callback
             * arrives (normally on unplug/disconnect), while other slots keep
             * processing new devices and cleanup never blocks the event task. */
            ESP_LOGW(TAG, "HID report descriptor probe timed out with EP0 transfer still in flight; quarantining device slot for disconnect-only recovery");
        } else {
            ESP_LOGW(TAG, "HID report descriptor probe timed out");
        }
    }
    return ok;
}

static bool find_fido_interface(hid_slot_t *slot, hid_match_t *match, bool *probe_stuck)
{
    *probe_stuck = false;
    usb_device_handle_t dev = slot->dev;
    const usb_config_desc_t *cfg = NULL;
    esp_err_t err = usb_host_get_active_config_descriptor(dev, &cfg);
    if (err != ESP_OK || cfg == NULL) {
        ESP_LOGD(TAG, "active configuration descriptor unavailable: %s", esp_err_to_name(err));
        return false;
    }

    const usb_standard_desc_t *desc = (const usb_standard_desc_t *)cfg;
    int offset = 0;
    while ((desc = usb_parse_next_descriptor(desc, cfg->wTotalLength, &offset)) != NULL) {
        if (slot->gone_pending) return false;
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
            if (USB_EP_DESC_GET_MPS(ep) != SIGNET_USB_HID_REPORT_SIZE) continue;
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

        uint8_t report_desc[SIGNET_USB_HID_CTRL_DESC_MAX];
        size_t report_len = 0;
        bool got = control_get_report_descriptor(slot, intf->bInterfaceNumber,
                                                 report_desc, sizeof(report_desc),
                                                 &report_len);
        if (!got) {
            xSemaphoreTake(s.lock, portMAX_DELAY);
            bool in_flight = slot->in.submitted;
            bool gone = slot->gone_pending;
            xSemaphoreGive(s.lock);
            if (gone) return false;
            if (in_flight) {
                *probe_stuck = true;
                return false;
            }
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

static void request_cleanup(hid_slot_t *slot)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    slot_request_cleanup_locked(slot);
    xSemaphoreGive(s.lock);
}

static hid_slot_t *slot_acquire(void)
{
    hid_slot_t *slot = NULL;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    for (int i = 0; i < SIGNET_USB_HID_MAX_SLOTS; i++) {
        if (!s.slots[i].in_use) {
            slot = &s.slots[i];
            break;
        }
    }
    if (slot != NULL) {
        slot->in_use = true;
        slot->abandoned = false;
        slot->present = false;
        slot->iface_claimed = false;
        slot->interface_num = 0;
        slot->interface_alt = 0;
        slot->in_ep_addr = 0;
        slot->out_ep_addr = 0;
        slot->dev = NULL;
        slot->in.xfer = NULL;
        slot->in.submitted = false;
        slot->in.completed = false;
        slot->in.aborted = false;
        slot->in.status = USB_TRANSFER_STATUS_ERROR;
        slot->in.actual = 0;
        slot->out.xfer = NULL;
        slot->out.submitted = false;
        slot->out.completed = false;
        slot->out.aborted = false;
        slot->out.status = USB_TRANSFER_STATUS_ERROR;
        slot->out.actual = 0;
        slot->active_ops = 0;
        slot->cleanup_pending = false;
        slot->cleanup_since = 0;
        slot->gone_pending = false;
        s.active = slot;
        s.pool_exhausted_logged = false;
        while (xSemaphoreTake(slot->in.done, 0) == pdTRUE) {
        }
        while (xSemaphoreTake(slot->out.done, 0) == pdTRUE) {
        }
    }
    xSemaphoreGive(s.lock);
    return slot;
}

static void slot_release_unused(hid_slot_t *slot)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (s.active == slot) {
        s.active = NULL;
        state_set_present(false);
    }
    slot->in_use = false;
    slot->abandoned = false;
    slot->present = false;
    slot->iface_claimed = false;
    slot->dev = NULL;
    slot->in.xfer = NULL;
    slot->out.xfer = NULL;
    slot->cleanup_pending = false;
    slot->cleanup_since = 0;
    slot->gone_pending = false;
    slot->active_ops = 0;
    xSemaphoreGive(s.lock);
}

static void open_and_probe(hid_slot_t *slot, uint8_t addr)
{
    usb_device_handle_t dev = NULL;
    esp_err_t err = usb_host_device_open(s.client, addr, &dev);
    if (err != ESP_OK || dev == NULL) {
        ESP_LOGW(TAG, "failed to open USB device at address %u: %s",
                 (unsigned)addr, esp_err_to_name(err));
        slot_release_unused(slot);
        return;
    }

    usb_transfer_t *in_t = NULL;
    usb_transfer_t *out_t = NULL;
    err = usb_host_transfer_alloc(SIGNET_USB_HID_REPORT_SIZE, 0, &in_t);
    if (err != ESP_OK || in_t == NULL) {
        ESP_LOGE(TAG, "failed to allocate HID IN transfer: %s", esp_err_to_name(err));
        usb_host_device_close(s.client, dev);
        slot_release_unused(slot);
        return;
    }
    err = usb_host_transfer_alloc(SIGNET_USB_HID_REPORT_SIZE, 0, &out_t);
    if (err != ESP_OK || out_t == NULL) {
        ESP_LOGE(TAG, "failed to allocate HID OUT transfer: %s", esp_err_to_name(err));
        usb_host_transfer_free(in_t);
        usb_host_device_close(s.client, dev);
        slot_release_unused(slot);
        return;
    }

    xSemaphoreTake(s.lock, portMAX_DELAY);
    slot->dev = dev;
    slot->iface_claimed = false;
    slot->interface_num = 0;
    slot->interface_alt = 0;
    slot->in_ep_addr = 0;
    slot->out_ep_addr = 0;
    slot->in.xfer = in_t;
    slot->in.submitted = false;
    slot->in.completed = false;
    slot->in.aborted = false;
    slot->in.status = USB_TRANSFER_STATUS_ERROR;
    slot->in.actual = 0;
    slot->out.xfer = out_t;
    slot->out.submitted = false;
    slot->out.completed = false;
    slot->out.aborted = false;
    slot->out.status = USB_TRANSFER_STATUS_ERROR;
    slot->out.actual = 0;
    slot->cleanup_pending = false;
    slot->present = false;
    state_set_present(false);
    in_t->device_handle = dev;
    in_t->bEndpointAddress = 0;
    in_t->num_bytes = 0;
    in_t->actual_num_bytes = 0;
    in_t->flags = 0;
    in_t->timeout_ms = default_timeout_ms();
    in_t->callback = transfer_done_cb;
    in_t->context = &slot->in;
    out_t->device_handle = dev;
    out_t->bEndpointAddress = 0;
    out_t->num_bytes = 0;
    out_t->actual_num_bytes = 0;
    out_t->flags = 0;
    out_t->timeout_ms = default_timeout_ms();
    out_t->callback = transfer_done_cb;
    out_t->context = &slot->out;
    xSemaphoreGive(s.lock);
    while (xSemaphoreTake(slot->in.done, 0) == pdTRUE) {
    }
    while (xSemaphoreTake(slot->out.done, 0) == pdTRUE) {
    }

    hid_match_t match;
    bool probe_stuck = false;
    if (!find_fido_interface(slot, &match, &probe_stuck)) {
        if (probe_stuck) {
            xSemaphoreTake(s.lock, portMAX_DELAY);
            abandon_active_slot_locked(slot, "EP0 descriptor probe still in flight");
            xSemaphoreGive(s.lock);
            return;
        }
        if (!slot->gone_pending) {
            ESP_LOGD(TAG, "USB device %u has no FIDO2 HID interface", (unsigned)addr);
        }
        request_cleanup(slot);
        return;
    }
    if (slot->gone_pending) {
        request_cleanup(slot);
        return;
    }

    err = usb_host_interface_claim(s.client, dev, match.interface_num, match.alt_setting);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "failed to claim FIDO HID interface %u: %s",
                 (unsigned)match.interface_num, esp_err_to_name(err));
        request_cleanup(slot);
        return;
    }

    xSemaphoreTake(s.lock, portMAX_DELAY);
    slot->iface_claimed = true;
    slot->interface_num = match.interface_num;
    slot->interface_alt = match.alt_setting;
    slot->in_ep_addr = match.in_ep;
    slot->out_ep_addr = match.out_ep;
    in_t->device_handle = dev;
    in_t->bEndpointAddress = match.in_ep;
    in_t->num_bytes = SIGNET_USB_HID_REPORT_SIZE;
    in_t->actual_num_bytes = 0;
    in_t->flags = 0;
    in_t->timeout_ms = default_timeout_ms();
    in_t->callback = transfer_done_cb;
    in_t->context = &slot->in;
    out_t->device_handle = dev;
    out_t->bEndpointAddress = match.out_ep;
    out_t->num_bytes = SIGNET_USB_HID_REPORT_SIZE;
    out_t->actual_num_bytes = 0;
    out_t->flags = 0;
    out_t->timeout_ms = default_timeout_ms();
    out_t->callback = transfer_done_cb;
    out_t->context = &slot->out;
    slot->in.submitted = false;
    slot->in.completed = false;
    slot->in.aborted = false;
    slot->in.status = USB_TRANSFER_STATUS_ERROR;
    slot->in.actual = 0;
    slot->out.submitted = false;
    slot->out.completed = false;
    slot->out.aborted = false;
    slot->out.status = USB_TRANSFER_STATUS_ERROR;
    slot->out.actual = 0;
    if (slot->gone_pending) {
        slot_request_cleanup_locked(slot);
        xSemaphoreGive(s.lock);
        return;
    }
    slot->cleanup_pending = false;
    slot->cleanup_since = 0;
    clear_pending_devices();
    slot->present = true;
    state_set_present(true);
    xSemaphoreGive(s.lock);

    ESP_LOGI(TAG, "FIDO2 HID interface %u claimed (IN 0x%02x, OUT 0x%02x)",
             (unsigned)match.interface_num, (unsigned)match.in_ep, (unsigned)match.out_ep);
}

static void process_pending_gone(void)
{
    for (int i = 0; i < SIGNET_USB_HID_MAX_SLOTS; i++) {
        hid_slot_t *slot = &s.slots[i];
        if (!slot->in_use || !slot->gone_pending) continue;
        xSemaphoreTake(s.lock, portMAX_DELAY);
        slot->gone_pending = false;
        if (slot->dev != NULL) {
            slot->present = false;
            if (s.active == slot) state_set_present(false);
            slot->in.aborted = true;
            slot->out.aborted = true;
            slot_request_cleanup_locked(slot);
            wake_slot_waiters_locked(slot);
        }
        xSemaphoreGive(s.lock);
    }
}

static void cleanup_slot(hid_slot_t *slot)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (!slot->in_use || !slot->cleanup_pending) {
        xSemaphoreGive(s.lock);
        return;
    }
    if (slot->present) {
        slot->present = false;
        if (s.active == slot) state_set_present(false);
    }
    if (!slot->abandoned && s.active == slot) {
        TickType_t elapsed = xTaskGetTickCount() - slot->cleanup_since;
        if (elapsed >= pdMS_TO_TICKS(SIGNET_USB_HID_CLEANUP_ABANDON_MS)) {
            abandon_active_slot_locked(slot, "cleanup drain timed out");
        }
    }
    bool blocked = (slot->active_ops > 0 || slot->in.submitted || slot->out.submitted);
    usb_device_handle_t dev = slot->dev;
    bool claimed = slot->iface_claimed;
    uint8_t iface = slot->interface_num;
    xSemaphoreGive(s.lock);

    if (blocked) {
        /* If this slot is abandoned, the event task keeps pumping client
         * events; cleanup retries when the callback/disconnect arrives. Other
         * free slots remain available to new devices. */
        return;
    }

    if (dev == NULL) {
        usb_transfer_t *in_t = NULL;
        usb_transfer_t *out_t = NULL;
        xSemaphoreTake(s.lock, portMAX_DELAY);
        in_t = slot->in.xfer;
        out_t = slot->out.xfer;
        slot->in.xfer = NULL;
        slot->out.xfer = NULL;
        if (s.active == slot) {
            s.active = NULL;
            state_set_present(false);
        }
        slot->cleanup_pending = false;
        slot->abandoned = false;
        slot->in_use = false;
        slot->cleanup_since = 0;
        xSemaphoreGive(s.lock);
        if (in_t != NULL) usb_host_transfer_free(in_t);
        if (out_t != NULL) usb_host_transfer_free(out_t);
        return;
    }

    if (claimed) {
        esp_err_t err = usb_host_interface_release(s.client, dev, iface);
        if (err != ESP_OK) {
            ESP_LOGD(TAG, "interface release pending: %s", esp_err_to_name(err));
            return;
        }
        xSemaphoreTake(s.lock, portMAX_DELAY);
        if (slot->dev == dev) slot->iface_claimed = false;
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
    if (slot->dev == dev) {
        in_t = slot->in.xfer;
        out_t = slot->out.xfer;
        slot->in.xfer = NULL;
        slot->out.xfer = NULL;
        slot->dev = NULL;
        slot->iface_claimed = false;
        slot->interface_num = 0;
        slot->interface_alt = 0;
        slot->in_ep_addr = 0;
        slot->out_ep_addr = 0;
        slot->in.submitted = false;
        slot->in.completed = false;
        slot->in.aborted = false;
        slot->in.status = USB_TRANSFER_STATUS_ERROR;
        slot->in.actual = 0;
        slot->out.submitted = false;
        slot->out.completed = false;
        slot->out.aborted = false;
        slot->out.status = USB_TRANSFER_STATUS_ERROR;
        slot->out.actual = 0;
        slot->present = false;
        if (s.active == slot) {
            s.active = NULL;
            state_set_present(false);
        }
        slot->cleanup_pending = false;
        slot->abandoned = false;
        slot->cleanup_since = 0;
    }
    xSemaphoreGive(s.lock);
    if (in_t != NULL) usb_host_transfer_free(in_t);
    if (out_t != NULL) usb_host_transfer_free(out_t);

    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (slot->dev == NULL) {
        slot->in_use = false;
    }
    xSemaphoreGive(s.lock);
}

static void process_cleanup(void)
{
    for (int i = 0; i < SIGNET_USB_HID_MAX_SLOTS; i++) {
        cleanup_slot(&s.slots[i]);
    }
}

static void process_pending_new(void)
{
    if (s.pending_addr_count == 0) return;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    bool active_busy = (s.active != NULL);
    xSemaphoreGive(s.lock);
    if (active_busy) return;
    hid_slot_t *slot = slot_acquire();
    if (slot == NULL) {
        if (!s.pool_exhausted_logged) {
            s.pool_exhausted_logged = true;
            ESP_LOGE(TAG, "all %d USB HID slots are busy/quarantined; deferring new device until a transfer completes or disconnects",
                     SIGNET_USB_HID_MAX_SLOTS);
        }
        return;
    }
    uint8_t addr = 0;
    if (!pop_new_device(&addr)) {
        slot_release_unused(slot);
        return;
    }
    open_and_probe(slot, addr);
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
        .max_num_event_msg = SIGNET_USB_HID_CLIENT_EVENTS,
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
            (void)usb_host_client_handle_events(s.client, SIGNET_USB_HID_EVENT_WAIT_TICKS);
        }
        process_pending_gone();
        process_cleanup();
        process_pending_new();
    }
}

static bool transfer_status_needs_recovery(usb_transfer_status_t status)
{
    return status == USB_TRANSFER_STATUS_ERROR ||
           status == USB_TRANSFER_STATUS_TIMED_OUT ||
           status == USB_TRANSFER_STATUS_STALL ||
           status == USB_TRANSFER_STATUS_OVERFLOW;
}

static bool wait_for_pipe_drain(hid_slot_t *slot, hid_pipe_t *p, TickType_t timeout_ticks)
{
    TickType_t start = xTaskGetTickCount();
    for (;;) {
        bool still_submitted;
        bool stop_waiting;
        xSemaphoreTake(s.lock, portMAX_DELAY);
        still_submitted = p->submitted;
        stop_waiting = slot->abandoned || slot->gone_pending;
        xSemaphoreGive(s.lock);
        if (!still_submitted) return true;
        if (stop_waiting) return false;

        TickType_t elapsed = xTaskGetTickCount() - start;
        if (elapsed >= timeout_ticks) return false;
        TickType_t remaining = timeout_ticks - elapsed;
        (void)xSemaphoreTake(p->done, remaining);
    }
}

/* The USB host HCD halts and flushes an interrupt pipe when a transfer ends
 * with STALL/ERROR/OVERFLOW, and leaves that pipe halted until it is cleared.
 * Factor out the bounded recovery sequence so non-completed transfers and
 * failed submits restore the endpoint before the next transfer can use it. */
static bool recover_endpoint(hid_slot_t *slot, hid_pipe_t *p, uint8_t ep_addr)
{
    usb_device_handle_t dev;
    bool can_recover;

    xSemaphoreTake(s.lock, portMAX_DELAY);
    dev = slot->dev;
    can_recover = slot->in_use && slot->present && !slot->abandoned &&
                  !slot->gone_pending && dev != NULL && slot->iface_claimed;
    xSemaphoreGive(s.lock);
    if (!can_recover) return false;

    esp_err_t err = usb_host_endpoint_halt(dev, ep_addr);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "endpoint halt failed on 0x%02x: %s", ep_addr, esp_err_to_name(err));
        return false;
    }
    err = usb_host_endpoint_flush(dev, ep_addr);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "endpoint flush failed on 0x%02x: %s", ep_addr, esp_err_to_name(err));
        return false;
    }

    TickType_t wait_ticks = pdMS_TO_TICKS(SIGNET_USB_HID_CANCEL_WAIT_MS);
    if (wait_ticks == 0) wait_ticks = 1;
    if (!wait_for_pipe_drain(slot, p, wait_ticks)) {
        ESP_LOGW(TAG, "timed out draining endpoint 0x%02x after halt/flush", ep_addr);
        return false;
    }

    xSemaphoreTake(s.lock, portMAX_DELAY);
    bool still_present = slot->in_use && slot->present && !slot->abandoned &&
                         !slot->gone_pending && slot->dev == dev &&
                         slot->iface_claimed;
    xSemaphoreGive(s.lock);
    if (!still_present) return false;

    err = usb_host_endpoint_clear(dev, ep_addr);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "endpoint clear failed on 0x%02x: %s", ep_addr, esp_err_to_name(err));
        return false;
    }
    return true;
}

static void invalidate_slot(hid_slot_t *slot, const char *reason)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (slot->in_use && slot->present && !slot->abandoned && !slot->gone_pending) {
        ESP_LOGW(TAG, "marking USB device slot unusable until cleanup (%s)", reason);
        slot->present = false;
        if (s.active == slot) state_set_present(false);
        slot->in.aborted = true;
        slot->out.aborted = true;
        slot_request_cleanup_locked(slot);
        wake_slot_waiters_locked(slot);
    }
    xSemaphoreGive(s.lock);
}

static bool cancel_pipe(hid_slot_t *slot, hid_pipe_t *p, uint8_t ep_addr)
{
    TickType_t wait_ticks = pdMS_TO_TICKS(SIGNET_USB_HID_CANCEL_WAIT_MS);
    if (wait_ticks == 0) wait_ticks = 1;

    for (int attempt = 0; attempt < SIGNET_USB_HID_CANCEL_ATTEMPTS; attempt++) {
        usb_device_handle_t dev;
        bool submitted;
        bool can_cancel;

        xSemaphoreTake(s.lock, portMAX_DELAY);
        dev = slot->dev;
        submitted = p->submitted;
        can_cancel = slot->in_use && slot->present && !slot->abandoned &&
                     !slot->gone_pending && dev != NULL && slot->iface_claimed;
        xSemaphoreGive(s.lock);

        if (!submitted) return true;
        if (!can_cancel) return false;

        esp_err_t err = usb_host_endpoint_halt(dev, ep_addr);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "endpoint halt failed during cancel on 0x%02x: %s",
                     ep_addr, esp_err_to_name(err));
        }
        err = usb_host_endpoint_flush(dev, ep_addr);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "endpoint flush failed during cancel on 0x%02x: %s",
                     ep_addr, esp_err_to_name(err));
        }

        if (wait_for_pipe_drain(slot, p, wait_ticks)) {
            xSemaphoreTake(s.lock, portMAX_DELAY);
            bool still_present = slot->in_use && slot->present && !slot->abandoned &&
                                 !slot->gone_pending && slot->dev == dev &&
                                 slot->iface_claimed;
            xSemaphoreGive(s.lock);
            if (!still_present) return true;

            err = usb_host_endpoint_clear(dev, ep_addr);
            if (err == ESP_OK) return true;
            ESP_LOGW(TAG, "endpoint clear failed after cancel on 0x%02x: %s",
                     ep_addr, esp_err_to_name(err));
        } else {
            ESP_LOGW(TAG, "cancel attempt %d timed out waiting for endpoint 0x%02x callback",
                     attempt + 1, ep_addr);
        }
    }

    bool still_submitted;
    bool still_usable;
    xSemaphoreTake(s.lock, portMAX_DELAY);
    still_submitted = p->submitted;
    still_usable = slot->in_use && slot->present && !slot->abandoned &&
                   !slot->gone_pending && slot->dev != NULL && slot->iface_claimed;
    if (still_usable) {
        /* The bounded cancel retries could not force the pipe back to active
         * (or confirm its completion callback). Quarantine the slot and leave
         * final cleanup to transfer completion/disconnect; reusing the pipe
         * without a successful CLEAR_FEATURE(ENDPOINT_HALT) handshake would
         * only wedge it again. Other slots continue serving new devices. */
        abandon_active_slot_locked(slot, still_submitted
                                   ? "endpoint cancel timed out; disconnect required"
                                   : "endpoint clear failed after cancel; disconnect required");
    }
    xSemaphoreGive(s.lock);
    return !still_submitted && !still_usable;
}

static usb_transfer_t *begin_transfer(bool is_out, uint32_t timeout_ms,
                                      const uint8_t *send_report, uint8_t *ep_addr_out,
                                      hid_slot_t **slot_out, hid_pipe_t **pipe_out)
{
    if (s.lock == NULL) return NULL;

    xSemaphoreTake(s.lock, portMAX_DELAY);
    hid_slot_t *slot = s.active;
    if (!state_present() || slot == NULL || !slot->in_use || !slot->present ||
            slot->abandoned || slot->gone_pending || slot->dev == NULL ||
            !slot->iface_claimed) {
        xSemaphoreGive(s.lock);
        return NULL;
    }

    hid_pipe_t *p = is_out ? &slot->out : &slot->in;
    usb_transfer_t *t = p->xfer;
    uint8_t ep = is_out ? slot->out_ep_addr : slot->in_ep_addr;
    if (t == NULL || p->done == NULL || p->submitted || ep == 0) {
        xSemaphoreGive(s.lock);
        return NULL;
    }

    while (xSemaphoreTake(p->done, 0) == pdTRUE) {
    }
    p->completed = false;
    p->aborted = false;
    p->status = USB_TRANSFER_STATUS_ERROR;
    p->actual = 0;
    p->submitted = true;
    slot->active_ops++;

    t->device_handle = slot->dev;
    t->bEndpointAddress = ep;
    t->num_bytes = SIGNET_USB_HID_REPORT_SIZE;
    t->actual_num_bytes = 0;
    t->flags = 0;
    t->timeout_ms = timeout_ms;
    t->callback = transfer_done_cb;
    t->context = p;
    if (send_report != NULL) {
        memcpy(t->data_buffer, send_report, SIGNET_USB_HID_REPORT_SIZE);
    } else {
        memset(t->data_buffer, 0, SIGNET_USB_HID_REPORT_SIZE);
    }
    *ep_addr_out = ep;
    *slot_out = slot;
    *pipe_out = p;
    xSemaphoreGive(s.lock);
    return t;
}

static void finish_active_op(hid_slot_t *slot)
{
    xSemaphoreTake(s.lock, portMAX_DELAY);
    if (slot->active_ops > 0) slot->active_ops--;
    xSemaphoreGive(s.lock);
}

static bool finish_transfer(hid_slot_t *slot, hid_pipe_t *p, usb_transfer_t *t,
                            uint8_t ep_addr, uint32_t timeout_ms, bool is_in,
                            uint8_t report[SIGNET_USB_HID_REPORT_SIZE])
{
    TickType_t ticks = pdMS_TO_TICKS(timeout_ms);
    if (ticks == 0) ticks = 1;
    bool signaled = (xSemaphoreTake(p->done, ticks) == pdTRUE);
    if (!signaled) {
        bool need_cancel;
        xSemaphoreTake(s.lock, portMAX_DELAY);
        need_cancel = p->submitted && !p->aborted && state_present();
        xSemaphoreGive(s.lock);
        if (need_cancel) {
            (void)cancel_pipe(slot, p, ep_addr);
        }

        /* A completion callback with an error status may have raced the
         * timeout; recover that halted pipe as well instead of only handling
         * the non-timeout completion path. */
        bool needs_recovery = false;
        usb_transfer_status_t status = USB_TRANSFER_STATUS_COMPLETED;
        xSemaphoreTake(s.lock, portMAX_DELAY);
        if (!p->submitted && !p->aborted && p->completed &&
                transfer_status_needs_recovery(p->status)) {
            needs_recovery = true;
            status = p->status;
        }
        xSemaphoreGive(s.lock);
        if (needs_recovery) {
            ESP_LOGW(TAG, "HID transfer on endpoint 0x%02x ended with status %d during timeout; recovering endpoint",
                     ep_addr, (int)status);
            if (!recover_endpoint(slot, p, ep_addr)) {
                invalidate_slot(slot, "endpoint recovery failed");
            }
        }
        finish_active_op(slot);
        return false;
    }

    xSemaphoreTake(s.lock, portMAX_DELAY);
    bool aborted = p->aborted || !state_present();
    bool completed = p->completed;
    usb_transfer_status_t status = p->status;
    int actual = p->actual;
    xSemaphoreGive(s.lock);

    bool ok = false;
    if (!aborted && completed) {
        if (status == USB_TRANSFER_STATUS_COMPLETED) {
            if (is_in) {
                if (report != NULL && actual > 0 && actual <= SIGNET_USB_HID_REPORT_SIZE) {
                    memcpy(report, t->data_buffer, (size_t)actual);
                    if (actual < SIGNET_USB_HID_REPORT_SIZE) {
                        memset(report + actual, 0, SIGNET_USB_HID_REPORT_SIZE - (size_t)actual);
                    }
                    ok = true;
                }
            } else {
                ok = (actual == SIGNET_USB_HID_REPORT_SIZE);
            }
        } else if (transfer_status_needs_recovery(status)) {
            ESP_LOGW(TAG, "HID transfer on endpoint 0x%02x ended with status %d; recovering endpoint",
                     ep_addr, (int)status);
            if (!recover_endpoint(slot, p, ep_addr)) {
                invalidate_slot(slot, "endpoint recovery failed");
            }
        }
    }

    finish_active_op(slot);
    return ok;
}

static bool submit_started_transfer(hid_slot_t *slot, hid_pipe_t *p, usb_transfer_t *t,
                                    uint8_t ep_addr, uint32_t timeout_ms, bool is_in,
                                    uint8_t report[SIGNET_USB_HID_REPORT_SIZE])
{
    esp_err_t err = usb_host_transfer_submit(t);
    if (err != ESP_OK) {
        xSemaphoreTake(s.lock, portMAX_DELAY);
        p->submitted = false;
        xSemaphoreGive(s.lock);
        ESP_LOGW(TAG, "HID report submit failed on endpoint 0x%02x: %s",
                 ep_addr, esp_err_to_name(err));

        bool present;
        xSemaphoreTake(s.lock, portMAX_DELAY);
        present = slot->in_use && slot->present && !slot->abandoned &&
                  !slot->gone_pending && slot->dev != NULL && slot->iface_claimed;
        xSemaphoreGive(s.lock);
        if (present && !recover_endpoint(slot, p, ep_addr)) {
            invalidate_slot(slot, "endpoint recovery failed after submit failure");
        }

        finish_active_op(slot);
        return false;
    }
    return finish_transfer(slot, p, t, ep_addr, timeout_ms, is_in, report);
}

static bool usb_hid_send(void *ctx, const uint8_t report[64], uint32_t timeout_ms)
{
    if (ctx != &s || report == NULL) return false;
    if (timeout_ms == 0) timeout_ms = default_timeout_ms();

    hid_slot_t *slot = NULL;
    hid_pipe_t *p = NULL;
    uint8_t ep_addr = 0;
    usb_transfer_t *t = begin_transfer(true, timeout_ms, report, &ep_addr, &slot, &p);
    if (t == NULL) return false;
    return submit_started_transfer(slot, p, t, ep_addr, timeout_ms, false, NULL);
}

static bool usb_hid_recv(void *ctx, uint8_t report[64], uint32_t timeout_ms)
{
    if (ctx != &s || report == NULL) return false;
    if (timeout_ms == 0) timeout_ms = default_timeout_ms();

    hid_slot_t *slot = NULL;
    hid_pipe_t *p = NULL;
    uint8_t ep_addr = 0;
    usb_transfer_t *t = begin_transfer(false, timeout_ms, NULL, &ep_addr, &slot, &p);
    if (t == NULL) return false;
    return submit_started_transfer(slot, p, t, ep_addr, timeout_ms, true, report);
}

static const signet_hid_transport_ops_t s_ops = {
    .send = usb_hid_send,
    .recv = usb_hid_recv,
};

static void delete_slot_semaphores(void)
{
    for (int i = 0; i < SIGNET_USB_HID_MAX_SLOTS; i++) {
        if (s.slots[i].in.done != NULL) {
            vSemaphoreDelete(s.slots[i].in.done);
            s.slots[i].in.done = NULL;
        }
        if (s.slots[i].out.done != NULL) {
            vSemaphoreDelete(s.slots[i].out.done);
            s.slots[i].out.done = NULL;
        }
    }
}

bool signet_usb_hid_init(void)
{
#if !CONFIG_SIGNET_AGENT_USB_HOST
    ESP_LOGW(TAG, "USB OTG host disabled by CONFIG_SIGNET_AGENT_USB_HOST");
    return false;
#else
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
    s.startup_sem = xSemaphoreCreateBinary();
    if (s.lock == NULL || s.startup_sem == NULL) {
        ESP_LOGE(TAG, "failed to allocate USB HID synchronization objects");
        goto out;
    }
    for (int i = 0; i < SIGNET_USB_HID_MAX_SLOTS; i++) {
        s.slots[i].in.done = xSemaphoreCreateBinary();
        s.slots[i].out.done = xSemaphoreCreateBinary();
        if (s.slots[i].in.done == NULL || s.slots[i].out.done == NULL) {
            ESP_LOGE(TAG, "failed to allocate USB HID slot synchronization objects");
            goto out;
        }
    }

    s.startup_ok = false;
    if (xTaskCreate(usb_event_task, SIGNET_USB_HID_TASK_NAME, SIGNET_USB_HID_TASK_STACK,
                    NULL, SIGNET_USB_HID_TASK_PRIO, NULL) != pdPASS) {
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
        delete_slot_semaphores();
        if (s.startup_sem != NULL) {
            vSemaphoreDelete(s.startup_sem);
            s.startup_sem = NULL;
        }
        if (s.lock != NULL) {
            vSemaphoreDelete(s.lock);
            s.lock = NULL;
        }
    }
    __atomic_store_n(&s.started, ok, __ATOMIC_RELEASE);
    __atomic_store_n(&s.init_in_progress, false, __ATOMIC_RELEASE);
    return ok;
#endif
}

bool signet_usb_hid_present(void)
{
    return state_present();
}

const signet_hid_transport_ops_t *signet_usb_hid_ops(void)
{
    return &s_ops;
}

void *signet_usb_hid_ctx(void)
{
    return &s;
}