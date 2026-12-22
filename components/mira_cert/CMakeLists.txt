idf_component_register(
    SRCS "core/mira_cert_logic.c" "src/mira_cert.c"
    INCLUDE_DIRS "include" "core"
    REQUIRES mira_vpn
    PRIV_REQUIRES freertos nvs_flash esp_http_client mbedtls esp_netif json
)
