idf_component_register(
    SRCS "src/mira_usb_hid.c"
    INCLUDE_DIRS "src"
    REQUIRES freertos esp_timer mbedtls usb mira_ui log
)
