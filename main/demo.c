#include "demo.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mira_ui.h"
#include "mira_ui_system.h"
#include "sdkconfig.h"

#if CONFIG_MIRA_DEMO_ENABLED

static const mira_state_id_t s_sequence[] = {
    MIRA_STATE_BOOT,
    MIRA_STATE_WIFI_CONNECTING,
    MIRA_STATE_READY,
    MIRA_STATE_VPN_CONNECTING,
    MIRA_STATE_ONLINE,
    MIRA_STATE_WIFI_ERROR,
    MIRA_STATE_VPN_ERROR,
    MIRA_STATE_IDLE,
};

static void demo_task(void *arg)
{
    (void)arg;
    size_t index = 0;
    for (;;) {
        mira_ui_set_demo_state(s_sequence[index]);
        uint32_t pause_ms = 1500u + (uint32_t)((index * 137u) % 1001u);
        index = (index + 1) % (sizeof s_sequence / sizeof s_sequence[0]);
        vTaskDelay(pdMS_TO_TICKS(pause_ms));
    }
}

void mira_demo_start(void)
{
    if (xTaskCreate(demo_task, "mira_demo", 2048, NULL, 3, NULL) != pdPASS) {
        /* Demo is optional; the rest of the firmware keeps running. */
    }
}

#else

void mira_demo_start(void)
{
}

#endif
