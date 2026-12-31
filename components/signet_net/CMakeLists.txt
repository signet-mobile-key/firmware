idf_component_register(
    SRCS "core/signet_net_logic.c" "core/signet_portal_logic.c"
         "core/signet_ota_logic.c" "core/signet_ota_health.c"
         "core/signet_portal_busy.c" "core/signet_quiet_logic.c"
         "src/softap.c" "src/captive_dns.c"
         "src/http_portal.c" "src/net_service.c" "src/wifi_sta.c"
    INCLUDE_DIRS "include" "core"
    REQUIRES signet_ui signet_config signet_web signet_vpn signet_cert signet_console signet_led
    PRIV_REQUIRES esp_wifi wpa_supplicant esp_netif esp_http_server esp_https_server nvs_flash esp_timer lwip esp_event esp_driver_gpio app_update esp_partition esp_app_format signet_agent freertos log
)
