idf_component_register(
    SRCS "app_main.c" "demo.c"
    INCLUDE_DIRS "." "include"
    REQUIRES signet_agent signet_ui signet_config signet_net signet_vpn signet_console signet_led nvs_flash esp_timer freertos log
)
