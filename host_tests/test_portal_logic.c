#include <string.h>

#include "mira_portal_logic.h"
#include "test_util.h"

static void test_builder_truncation_fails_without_underflow(void)
{
    char buf[8];
    mira_jbuf_t jb;
    mira_jbuf_init(&jb, buf, sizeof buf);
    CHECK(mira_jbuf_append(&jb, "1234"));
    CHECK(mira_jbuf_ok(&jb));
    CHECK(!mira_jbuf_append(&jb, "5678"));
    CHECK(!mira_jbuf_ok(&jb));
    /* Buffer remains NUL terminated; a failed builder never writes past cap. */
    CHECK(strlen(buf) < sizeof buf);
    CHECK(!mira_jbuf_append(&jb, "x"));
    CHECK(!mira_jbuf_append_fmt(&jb, "%d", 1));
    CHECK(strlen(buf) < sizeof buf);

    mira_jbuf_init(&jb, buf, 4);
    CHECK(strcmp(buf, "") == 0);
    CHECK(mira_jbuf_append_fmt(&jb, "abc") == true);
    CHECK(mira_jbuf_ok(&jb));
    CHECK(!mira_jbuf_append_fmt(&jb, "d"));
    CHECK(!mira_jbuf_ok(&jb));

    mira_jbuf_init(&jb, buf, 0);
    CHECK(!mira_jbuf_ok(&jb));
    CHECK(!mira_jbuf_append(&jb, "a"));
}

static void test_json_escaping_and_utf8(void)
{
    char buf[128];
    mira_jbuf_t jb;
    mira_jbuf_init(&jb, buf, sizeof buf);
    /* quote, backslash, newline, 0x7f, valid UTF-8 (é), invalid byte 0xff */
    const char input[] = { 'a', '"', '\\', '\n', 0x7f, '\xc3', '\xa9', (char)0xff, '\0' };
    CHECK(mira_jbuf_append_json_string(&jb, input));
    CHECK(strcmp(buf, "\"a\\\"\\\\\\u000a\\u007f\xc3\xa9\\ufffd\"") == 0);

    mira_jbuf_init(&jb, buf, 12);
    CHECK(!mira_jbuf_append_json_string(&jb, "0123456789ab"));
    CHECK(!mira_jbuf_ok(&jb));
    CHECK(strlen(buf) < sizeof buf);

    mira_jbuf_init(&jb, buf, sizeof buf);
    CHECK(mira_jbuf_append_json_string(&jb, NULL));
    CHECK(strcmp(buf, "\"\"") == 0);
}

static void test_content_type_json(void)
{
    CHECK(mira_portal_content_type_json("application/json"));
    CHECK(mira_portal_content_type_json("Application/JSON"));
    CHECK(mira_portal_content_type_json("application/json; charset=utf-8"));
    CHECK(mira_portal_content_type_json("application/json ;charset=utf-8"));
    CHECK(mira_portal_content_type_json("application/json\t"));
    CHECK(!mira_portal_content_type_json("application/jsonx"));
    CHECK(!mira_portal_content_type_json("application/jsonp"));
    CHECK(!mira_portal_content_type_json("text/plain"));
    CHECK(!mira_portal_content_type_json(" application/json"));
    CHECK(!mira_portal_content_type_json("application/x-www-form-urlencoded"));
    CHECK(!mira_portal_content_type_json(""));
    CHECK(!mira_portal_content_type_json(NULL));
}

static void test_origin_matches_host(void)
{
    CHECK(mira_portal_origin_matches("http://192.168.4.1", "192.168.4.1", false));
    CHECK(mira_portal_origin_matches("HTTP://192.168.4.1", "192.168.4.1", false));
    CHECK(mira_portal_origin_matches("http://192.168.4.1:8080", "192.168.4.1:8080", false));
    CHECK(mira_portal_origin_matches("https://Node.Example.COM", " node.example.com\t", true));
    CHECK(!mira_portal_origin_matches("http://192.168.4.1", "192.168.4.1", true));
    CHECK(!mira_portal_origin_matches("https://evil.example", "mira.example", true));
    CHECK(!mira_portal_origin_matches("http://mira.example/", "mira.example", false));
    CHECK(!mira_portal_origin_matches("http://mira.example?x=1", "mira.example?x=1", false));
    CHECK(!mira_portal_origin_matches("http://user@mira.example", "user@mira.example", false));
    CHECK(!mira_portal_origin_matches("http://mira.example", "mira.example:80", false));
    CHECK(!mira_portal_origin_matches("http://", "mira.example", false));
    CHECK(!mira_portal_origin_matches("http://mira.example\n", "mira.example", false));
    CHECK(!mira_portal_origin_matches(NULL, "mira.example", false));
    CHECK(!mira_portal_origin_matches("http://mira.example", NULL, false));
    CHECK(!mira_portal_origin_matches("http://mira.example", "", false));
}

int main(void)
{
    RUN_TEST(test_builder_truncation_fails_without_underflow);
    RUN_TEST(test_json_escaping_and_utf8);
    RUN_TEST(test_content_type_json);
    RUN_TEST(test_origin_matches_host);
    printf("test_portal_logic: all tests passed\n");
    return 0;
}
