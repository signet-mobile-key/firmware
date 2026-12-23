#include <string.h>

#include "signet_cert_logic.h"
#include "test_util.h"

static void test_https_url_validation(void)
{
    CHECK(signet_cert_url_https_ok("https://acme.example/directory", 128));
    CHECK(signet_cert_url_https_ok("https://acme.example:8443/v2/order?id=1", 128));
    CHECK(!signet_cert_url_https_ok("http://acme.example/directory", 128));
    CHECK(!signet_cert_url_https_ok(" HTTPS://acme.example/directory", 128));
    CHECK(!signet_cert_url_https_ok("https://", 128));
    CHECK(!signet_cert_url_https_ok("https:///path", 128));
    CHECK(!signet_cert_url_https_ok("https://acme.example/\n", 128));
    CHECK(!signet_cert_url_https_ok("https://acme.example/\"x", 128));
    CHECK(!signet_cert_url_https_ok("https://user@acme.example/", 128));
    CHECK(!signet_cert_url_https_ok("https://acme.example/ space", 128));
    CHECK(!signet_cert_url_https_ok("https://acme.example/\\evil", 128));
    CHECK(!signet_cert_url_https_ok("https://acme.example/<x>", 128));
    CHECK(!signet_cert_url_https_ok(NULL, 128));
    /* max_len excludes NUL: 24-char string rejected with cap 23. */
    const char *u = "https://acme.example/abc";
    CHECK(strlen(u) == 24);
    CHECK(signet_cert_url_https_ok(u, 24));
    CHECK(!signet_cert_url_https_ok(u, 23));
    /* Must read at most max_len+1 bytes even without NUL nearby. */
    char huge[300];
    memset(huge, 'a', sizeof huge);
    CHECK(!signet_cert_url_https_ok(huge, 64));
}

static void test_dns_domain_validation(void)
{
    CHECK(signet_cert_domain_ok("example.com"));
    CHECK(signet_cert_domain_ok("signet-1.example.com"));
    CHECK(signet_cert_domain_ok("a.b.c.example"));
    CHECK(signet_cert_domain_ok("123.example"));
    CHECK(!signet_cert_domain_ok("localhost"));
    CHECK(!signet_cert_domain_ok("-bad.example"));
    CHECK(!signet_cert_domain_ok("bad-.example"));
    CHECK(!signet_cert_domain_ok("bad..example"));
    CHECK(!signet_cert_domain_ok(".example"));
    CHECK(!signet_cert_domain_ok("example."));
    CHECK(!signet_cert_domain_ok("example.com\n"));
    CHECK(!signet_cert_domain_ok("*.example.com"));
    CHECK(!signet_cert_domain_ok("exa mple.com"));
    CHECK(!signet_cert_domain_ok("example.com:443"));
    CHECK(!signet_cert_domain_ok(""));
    CHECK(!signet_cert_domain_ok(NULL));

    char label63[70];
    memset(label63, 'a', 63);
    label63[63] = '.';
    label63[64] = 'c';
    label63[65] = 'o';
    label63[66] = 'm';
    label63[67] = '\0';
    CHECK(signet_cert_domain_ok(label63));
    memset(label63, 'a', 64);
    label63[64] = '.';
    label63[65] = 'c';
    label63[66] = 'o';
    label63[67] = 'm';
    label63[68] = '\0';
    CHECK(!signet_cert_domain_ok(label63));

    char long_domain[140];
    memset(long_domain, 'a', sizeof long_domain);
    long_domain[127] = '\0';
    CHECK(!signet_cert_domain_ok(long_domain)); /* no dot / too long */
}

static void test_sanitize_text(void)
{
    char out[32];
    signet_cert_sanitize_text(out, sizeof out, "err\"quoted\\\nline\x7f");
    CHECK(strcmp(out, "err quoted  line ") == 0);
    signet_cert_sanitize_text(out, 4, "abcdef");
    CHECK(strcmp(out, "abc") == 0);
    signet_cert_sanitize_text(out, sizeof out, NULL);
    CHECK(out[0] == '\0');
    signet_cert_sanitize_text(NULL, 4, "x");
}

int main(void)
{
    RUN_TEST(test_https_url_validation);
    RUN_TEST(test_dns_domain_validation);
    RUN_TEST(test_sanitize_text);
    printf("test_cert_logic: all tests passed\n");
    return 0;
}
