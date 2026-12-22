idf_component_register(
    SRCS "app_main.c" "demo.c"
    INCLUDE_DIRS "." "include"
    REQUIRES mira_ui mira_config mira_net nvs_flash
)
