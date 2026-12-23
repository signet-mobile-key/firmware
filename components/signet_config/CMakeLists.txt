idf_component_register(
    SRCS "src/signet_config.c" "src/signet_config_json.c" "port/signet_config_nvs.c"
    INCLUDE_DIRS "include"
    REQUIRES nvs_flash
)
