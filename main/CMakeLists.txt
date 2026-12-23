idf_component_register(
    SRCS "app_main.c" "demo.c"
    INCLUDE_DIRS "." "include"
    REQUIRES mira_agent mira_ui mira_config mira_net mira_vpn nvs_flash esp_timer
)
