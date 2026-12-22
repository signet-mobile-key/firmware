idf_component_register(
    SRCS "src/mira_cert.c"
    INCLUDE_DIRS "include"
    REQUIRES mira_vpn
    PRIV_REQUIRES freertos nvs_flash esp_http_client mbedtls esp_netif json
)
