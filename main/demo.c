#include "demo.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "signet_ui.h"
#include "signet_ui_system.h"
#include "sdkconfig.h"

#if CONFIG_SIGNET_DEMO_ENABLED

static const signet_state_id_t s_sequence[] = {
    SIGNET_STATE_BOOT,
    SIGNET_STATE_WIFI_CONNECTING,
    SIGNET_STATE_READY,
    SIGNET_STATE_VPN_CONNECTING,
    SIGNET_STATE_ONLINE,
    SIGNET_STATE_WIFI_ERROR,
    SIGNET_STATE_VPN_ERROR,
    SIGNET_STATE_IDLE,
};

static void demo_task(void *arg)
{
    (void)arg;
    size_t index = 0;
    for (;;) {
        signet_ui_set_demo_state(s_sequence[index]);
        uint32_t pause_ms = 1500u + (uint32_t)((index * 137u) % 1001u);
        index = (index + 1) % (sizeof s_sequence / sizeof s_sequence[0]);
        vTaskDelay(pdMS_TO_TICKS(pause_ms));
    }
}

void signet_demo_start(void)
{
    if (xTaskCreate(demo_task, "signet_demo", 2048, NULL, 3, NULL) != pdPASS) {
        /* Demo is optional; the rest of the firmware keeps running. */
    }
}

#else

void signet_demo_start(void)
{
}

#endif
