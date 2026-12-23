idf_component_register(
    SRCS "core/mira_net_logic.c" "core/mira_portal_logic.c"
         "core/mira_ota_logic.c" "core/mira_ota_health.c"
         "core/mira_portal_busy.c" "core/mira_quiet_logic.c"
         "src/softap.c" "src/captive_dns.c"
         "src/http_portal.c" "src/net_service.c" "src/wifi_sta.c"
    INCLUDE_DIRS "include" "core"
    REQUIRES mira_ui mira_config mira_web mira_vpn mira_cert
    PRIV_REQUIRES esp_wifi esp_netif esp_http_server esp_https_server nvs_flash esp_timer lwip esp_event esp_driver_gpio app_update esp_partition esp_app_format mira_agent
)
