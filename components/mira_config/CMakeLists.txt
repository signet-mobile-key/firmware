idf_component_register(
    SRCS "src/mira_config.c" "src/mira_config_json.c" "port/mira_config_nvs.c"
    INCLUDE_DIRS "include"
    REQUIRES nvs_flash
)
