idf_component_register(
    SRCS
        "state_defs.c"
        "core/mira_ui_core.c"
        "core/mira_ui_owner.c"
        "port/mira_ui_api.c"
        "port/mira_ui_esp.c"
    INCLUDE_DIRS
        "include"
        "core"
        "glyphs"
        "port"
    REQUIRES
        esp_lcd driver freertos esp_timer
)
