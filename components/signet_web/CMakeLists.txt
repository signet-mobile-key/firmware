idf_component_register(
    SRCS "src/signet_web.c"
    INCLUDE_DIRS "include"
    EMBED_FILES "assets/index.html" "assets/portal.css" "assets/portal.js"
        "assets/api.html" "assets/api.css" "assets/api.js" "assets/openapi.json"
)
