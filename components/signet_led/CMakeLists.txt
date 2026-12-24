idf_component_register(
    SRCS "core/signet_led_logic.c" "src/signet_led_esp.c"
    INCLUDE_DIRS "include" "core"
    REQUIRES signet_ui
    PRIV_REQUIRES esp_driver_rmt esp_timer freertos log
)
