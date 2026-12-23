idf_component_register(
    SRCS "src/signet_vpn.c"
    INCLUDE_DIRS "include"
    REQUIRES signet_config
    PRIV_REQUIRES microlink_v6 freertos lwip
)
