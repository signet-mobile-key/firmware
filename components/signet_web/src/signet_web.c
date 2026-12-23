#include "signet_web.h"

#include <string.h>

extern const uint8_t index_html_start[] asm("_binary_index_html_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_end");
extern const uint8_t portal_css_start[] asm("_binary_portal_css_start");
extern const uint8_t portal_css_end[] asm("_binary_portal_css_end");
extern const uint8_t portal_js_start[] asm("_binary_portal_js_start");
extern const uint8_t portal_js_end[] asm("_binary_portal_js_end");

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
    return NULL;
}
