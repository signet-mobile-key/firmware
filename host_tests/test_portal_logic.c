#include <string.h>

#include "signet_portal_logic.h"
#include "test_util.h"

static void test_builder_truncation_fails_without_underflow(void)
{
    char buf[8];
    signet_jbuf_t jb;
    signet_jbuf_init(&jb, buf, sizeof buf);
    CHECK(signet_jbuf_append(&jb, "1234"));
    CHECK(signet_jbuf_ok(&jb));
    CHECK(!signet_jbuf_append(&jb, "5678"));
    CHECK(!signet_jbuf_ok(&jb));
    /* Buffer remains NUL terminated; a failed builder never writes past cap. */
    CHECK(strlen(buf) < sizeof buf);
    CHECK(!signet_jbuf_append(&jb, "x"));
    CHECK(!signet_jbuf_append_fmt(&jb, "%d", 1));
    CHECK(strlen(buf) < sizeof buf);

    signet_jbuf_init(&jb, buf, 4);
    CHECK(strcmp(buf, "") == 0);
    CHECK(signet_jbuf_append_fmt(&jb, "abc") == true);
    CHECK(signet_jbuf_ok(&jb));
    CHECK(!signet_jbuf_append_fmt(&jb, "d"));
    CHECK(!signet_jbuf_ok(&jb));

    signet_jbuf_init(&jb, buf, 0);
    CHECK(!signet_jbuf_ok(&jb));
    CHECK(!signet_jbuf_append(&jb, "a"));
}

static void test_json_escaping_and_utf8(void)
{
    char buf[128];
    signet_jbuf_t jb;
    signet_jbuf_init(&jb, buf, sizeof buf);
    /* quote, backslash, newline, 0x7f, valid UTF-8 (é), invalid byte 0xff */
    const char input[] = { 'a', '"', '\\', '\n', 0x7f, '\xc3', '\xa9', (char)0xff, '\0' };
    CHECK(signet_jbuf_append_json_string(&jb, input));
    CHECK(strcmp(buf, "\"a\\\"\\\\\\u000a\\u007f\xc3\xa9\\ufffd\"") == 0);

    signet_jbuf_init(&jb, buf, 12);
    CHECK(!signet_jbuf_append_json_string(&jb, "0123456789ab"));
    CHECK(!signet_jbuf_ok(&jb));
    CHECK(strlen(buf) < sizeof buf);

    signet_jbuf_init(&jb, buf, sizeof buf);
    CHECK(signet_jbuf_append_json_string(&jb, NULL));
    CHECK(strcmp(buf, "\"\"") == 0);
}

static void test_content_type_json(void)
{
    CHECK(signet_portal_content_type_json("application/json"));
    CHECK(signet_portal_content_type_json("Application/JSON"));
    CHECK(signet_portal_content_type_json("application/json; charset=utf-8"));
    CHECK(signet_portal_content_type_json("application/json ;charset=utf-8"));
    CHECK(signet_portal_content_type_json("application/json\t"));
    CHECK(!signet_portal_content_type_json("application/jsonx"));
    CHECK(!signet_portal_content_type_json("application/jsonp"));
    CHECK(!signet_portal_content_type_json("text/plain"));
    CHECK(!signet_portal_content_type_json(" application/json"));
    CHECK(!signet_portal_content_type_json("application/x-www-form-urlencoded"));
    CHECK(!signet_portal_content_type_json(""));
    CHECK(!signet_portal_content_type_json(NULL));
}

static void test_request_guard_accepts_signet_and_legacy_headers(void)
{
    /* Canonical new header only. */
    CHECK(signet_portal_request_headers_ok(true, "1", false, ""));
    /* Legacy X-MIRA-Request only (older clients still work). */
    CHECK(signet_portal_request_headers_ok(false, "", true, "1"));
    /* Transition clients send both. */
    CHECK(signet_portal_request_headers_ok(true, "1", true, "1"));
    /* Missing both, empty, or wrong values are rejected. */
    CHECK(!signet_portal_request_headers_ok(false, "", false, ""));
    CHECK(!signet_portal_request_headers_ok(true, "", false, ""));
    CHECK(!signet_portal_request_headers_ok(false, "", true, ""));
    CHECK(!signet_portal_request_headers_ok(true, "0", false, ""));
    CHECK(!signet_portal_request_headers_ok(false, "", true, "0"));
    CHECK(!signet_portal_request_headers_ok(true, "true", false, ""));
    CHECK(!signet_portal_request_headers_ok(false, "", true, "1 "));
    CHECK(!signet_portal_request_headers_ok(true, "00000001", true, "1"));
    CHECK(!signet_portal_request_headers_ok(true, "1", true, "00000001"));
    CHECK(!signet_portal_request_headers_ok(true, "0", true, "1"));
    CHECK(!signet_portal_request_headers_ok(true, "1", true, "0"));
    CHECK(!signet_portal_request_headers_ok(true, NULL, false, ""));
    CHECK(!signet_portal_request_headers_ok(false, "", true, NULL));
}

static void test_origin_matches_host(void)
{
    CHECK(signet_portal_origin_matches("http://192.168.4.1", "192.168.4.1", false));
    CHECK(signet_portal_origin_matches("HTTP://192.168.4.1", "192.168.4.1", false));
    CHECK(signet_portal_origin_matches("http://192.168.4.1:8080", "192.168.4.1:8080", false));
    CHECK(signet_portal_origin_matches("https://Node.Example.COM", " node.example.com\t", true));
    CHECK(!signet_portal_origin_matches("http://192.168.4.1", "192.168.4.1", true));
    CHECK(!signet_portal_origin_matches("https://evil.example", "signet.example", true));
    CHECK(!signet_portal_origin_matches("http://signet.example/", "signet.example", false));
    CHECK(!signet_portal_origin_matches("http://signet.example?x=1", "signet.example?x=1", false));
    CHECK(!signet_portal_origin_matches("http://user@signet.example", "user@signet.example", false));
    CHECK(!signet_portal_origin_matches("http://signet.example", "signet.example:80", false));
    CHECK(!signet_portal_origin_matches("http://", "signet.example", false));
    CHECK(!signet_portal_origin_matches("http://signet.example\n", "signet.example", false));
    CHECK(!signet_portal_origin_matches(NULL, "signet.example", false));
    CHECK(!signet_portal_origin_matches("http://signet.example", NULL, false));
    CHECK(!signet_portal_origin_matches("http://signet.example", "", false));
}


static void test_console_query_and_header_format(void)
{
    bool has_after = true;
    uint32_t after = 99;
    CHECK(signet_portal_console_query(NULL, &has_after, &after));
    CHECK(!has_after && after == 0);
    CHECK(signet_portal_console_query("", &has_after, &after));
    CHECK(!has_after && after == 0);
    CHECK(signet_portal_console_query("after=0", &has_after, &after));
    CHECK(has_after && after == 0);
    CHECK(signet_portal_console_query("after=00042", &has_after, &after));
    CHECK(has_after && after == 42);
    CHECK(signet_portal_console_query("after=4294967295", &has_after, &after));
    CHECK(has_after && after == UINT32_MAX);

    CHECK(!signet_portal_console_query("after=", &has_after, &after));
    CHECK(!signet_portal_console_query("after", &has_after, &after));
    CHECK(!signet_portal_console_query("after=-1", &has_after, &after));
    CHECK(!signet_portal_console_query("after=+1", &has_after, &after));
    CHECK(!signet_portal_console_query("after= 1", &has_after, &after));
    CHECK(!signet_portal_console_query("after=1 ", &has_after, &after));
    CHECK(!signet_portal_console_query("after=0x10", &has_after, &after));
    CHECK(!signet_portal_console_query("after=4294967296", &has_after, &after));
    CHECK(!signet_portal_console_query("after=999999999999999999999", &has_after, &after));
    CHECK(!signet_portal_console_query("after=1&x=2", &has_after, &after));
    CHECK(!signet_portal_console_query("after=1&after=2", &has_after, &after));
    CHECK(!signet_portal_console_query("before=1", &has_after, &after));
    CHECK(!signet_portal_console_query("after=1", NULL, &after));
    CHECK(!signet_portal_console_query("after=1", &has_after, NULL));

    char hdr[16];
    CHECK(signet_portal_format_u32(0, hdr, sizeof hdr));
    CHECK(strcmp(hdr, "0") == 0);
    CHECK(signet_portal_format_u32(UINT32_MAX, hdr, sizeof hdr));
    CHECK(strcmp(hdr, "4294967295") == 0);
    char short_hdr[4];
    CHECK(!signet_portal_format_u32(1000, short_hdr, sizeof short_hdr));
    CHECK(!signet_portal_format_u32(1, hdr, 0));
    CHECK(!signet_portal_format_u32(1, NULL, sizeof hdr));
}

int main(void)
{
    RUN_TEST(test_builder_truncation_fails_without_underflow);
    RUN_TEST(test_json_escaping_and_utf8);
    RUN_TEST(test_content_type_json);
    RUN_TEST(test_request_guard_accepts_signet_and_legacy_headers);
    RUN_TEST(test_origin_matches_host);
    RUN_TEST(test_console_query_and_header_format);
    printf("test_portal_logic: all tests passed\n");
    return 0;
}
