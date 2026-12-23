idf_component_register(
    SRCS
        "state_defs.c"
        "core/signet_ui_core.c"
        "core/signet_ui_owner.c"
        "port/signet_ui_api.c"
        "port/signet_ui_esp.c"
    INCLUDE_DIRS
        "include"
        "core"
        "glyphs"
        "port"
    REQUIRES
        esp_lcd driver freertos esp_timer
)
