idf_component_register(
    SRCS
        "core/mira_agent_proto.c"
        "core/mira_ctaphid.c"
        "core/mira_cbor.c"
        "core/mira_ctap2.c"
        "core/mira_agent_session.c"
        "src/mira_usb_hid.c"
        "src/mira_agent.c"
    INCLUDE_DIRS "include" "core" "src"
    REQUIRES freertos esp_timer mbedtls usb mira_ui log
)
