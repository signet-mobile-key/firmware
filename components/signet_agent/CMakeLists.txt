idf_component_register(
    SRCS
        "core/signet_agent_proto.c"
        "core/signet_ctaphid.c"
        "core/signet_cbor.c"
        "core/signet_ctap2.c"
        "core/signet_agent_session.c"
        "src/signet_usb_hid.c"
        "src/signet_agent.c"
    INCLUDE_DIRS "include" "core" "src"
    REQUIRES freertos esp_timer mbedtls usb signet_ui log
)
