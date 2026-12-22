idf_component_register(
    SRCS "src/mira_vpn.c"
    INCLUDE_DIRS "include"
    REQUIRES mira_config
    PRIV_REQUIRES microlink_v6 freertos lwip
)
