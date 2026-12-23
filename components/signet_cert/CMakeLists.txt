idf_component_register(
    SRCS "core/signet_cert_logic.c" "core/signet_cert_store.c" "src/signet_cert.c"
    INCLUDE_DIRS "include" "core"
    REQUIRES signet_vpn
    PRIV_REQUIRES freertos nvs_flash esp_http_client mbedtls esp_netif json
)
