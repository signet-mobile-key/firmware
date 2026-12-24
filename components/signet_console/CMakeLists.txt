idf_component_register(
    SRCS "core/signet_console_ring.c" "src/signet_console_esp.c"
    INCLUDE_DIRS "include" "core"
    PRIV_REQUIRES freertos log
)
