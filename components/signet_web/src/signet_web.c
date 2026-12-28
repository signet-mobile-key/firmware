#include "signet_web.h"

#include <string.h>

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_end");
extern const uint8_t portal_css_start[] asm("_binary_portal_css_start");
extern const uint8_t portal_css_end[] asm("_binary_portal_css_end");
extern const uint8_t portal_js_start[] asm("_binary_portal_js_start");
extern const uint8_t portal_js_end[] asm("_binary_portal_js_end");
extern const uint8_t api_html_start[] asm("_binary_api_html_start");
extern const uint8_t api_html_end[] asm("_binary_api_html_end");
extern const uint8_t api_css_start[] asm("_binary_api_css_start");
extern const uint8_t api_css_end[] asm("_binary_api_css_end");
extern const uint8_t api_js_start[] asm("_binary_api_js_start");
extern const uint8_t api_js_end[] asm("_binary_api_js_end");
extern const uint8_t openapi_json_start[] asm("_binary_openapi_json_start");
extern const uint8_t openapi_json_end[] asm("_binary_openapi_json_end");

const uint8_t *signet_web_asset(const char *path, size_t *len, const char **mime)
{
    if (!path || !len || !mime) {
        return NULL;
    }
    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
        *len = (size_t)(index_html_end - index_html_start);
        *mime = "text/html; charset=utf-8";
        return index_html_start;
    }
    if (strcmp(path, "/portal.css") == 0) {
        *len = (size_t)(portal_css_end - portal_css_start);
        *mime = "text/css; charset=utf-8";
        return portal_css_start;
    }
    if (strcmp(path, "/portal.js") == 0) {
        *len = (size_t)(portal_js_end - portal_js_start);
        *mime = "application/javascript; charset=utf-8";
        return portal_js_start;
    }
    if (strcmp(path, "/api") == 0 || strcmp(path, "/api/") == 0) {
        *len = (size_t)(api_html_end - api_html_start);
        *mime = "text/html; charset=utf-8";
        return api_html_start;
    }
    if (strcmp(path, "/api/docs.css") == 0) {
        *len = (size_t)(api_css_end - api_css_start);
        *mime = "text/css; charset=utf-8";
        return api_css_start;
    }
    if (strcmp(path, "/api/docs.js") == 0) {
        *len = (size_t)(api_js_end - api_js_start);
        *mime = "application/javascript; charset=utf-8";
        return api_js_start;
    }
    if (strcmp(path, "/api/openapi.json") == 0) {
        *len = (size_t)(openapi_json_end - openapi_json_start);
        *mime = "application/json; charset=utf-8";
        return openapi_json_start;
    }
    return NULL;
}
