/* Host tests for preserved certificate NVS store. */
#include <stdio.h>
#include <string.h>

#include "signet_cert_store.h"
#include "nvs_mock.h"
#include "test_util.h"

static void test_namespace_is_preserved_literal(void)
{
    CHECK(strcmp(signet_cert_store_namespace(), "mira_cert") == 0);
    CHECK(strcmp(SIGNET_CERT_NVS_NAMESPACE, "mira_cert") == 0);
}

static void test_load_preserves_stored_cert_key_and_account_fields(void)
{
    nvs_mock_reset();
    const char *cert = "-----BEGIN CERTIFICATE-----\ncert-body\n-----END CERTIFICATE-----\n";
    const char *key = "-----BEGIN PRIVATE KEY-----\nkey-body\n-----END PRIVATE KEY-----\n";
    const char *domain = "node.example.com";
    const char *acct_url = "https://acme.example/acct/123";
    const char *acct_dir = "https://acme.example/directory";

    /* Older saves may omit the trailing NUL on cert blobs; key stores include it. */
    CHECK(nvs_mock_set_blob("mira_cert", "cert", cert, strlen(cert)));
    CHECK(nvs_mock_set_blob("mira_cert", "key", key, strlen(key) + 1));
    CHECK(nvs_mock_set_str("mira_cert", "domain", domain));
    CHECK(nvs_mock_set_str("mira_cert", "acct_url", acct_url));
    CHECK(nvs_mock_set_str("mira_cert", "acct_dir", acct_dir));

    char cert_out[512];
    char key_out[512];
    char domain_out[128];
    memset(cert_out, 0x11, sizeof cert_out);
    memset(key_out, 0x22, sizeof key_out);
    memset(domain_out, 0x33, sizeof domain_out);
    size_t cert_len = 0;
    size_t key_len = 0;
    CHECK(signet_cert_store_load_identity(cert_out, sizeof cert_out, &cert_len,
                                          key_out, sizeof key_out, &key_len,
                                          domain_out, sizeof domain_out));
    CHECK(cert_len == strlen(cert) + 1);
    CHECK(strcmp(cert_out, cert) == 0);
    CHECK(key_len == strlen(key) + 1);
    CHECK(strcmp(key_out, key) == 0);
    CHECK(strcmp(domain_out, domain) == 0);

    char buf[256];
    CHECK(signet_cert_store_load_str("acct_url", buf, sizeof buf));
    CHECK(strcmp(buf, acct_url) == 0);
    CHECK(signet_cert_store_load_str("acct_dir", buf, sizeof buf));
    CHECK(strcmp(buf, acct_dir) == 0);

    CHECK(nvs_mock_erase_calls() == 0);
    CHECK(nvs_mock_has("mira_cert", "cert"));
    CHECK(nvs_mock_has("mira_cert", "key"));
    CHECK(nvs_mock_has("mira_cert", "domain"));
    CHECK(nvs_mock_has("mira_cert", "acct_url"));
    CHECK(nvs_mock_has("mira_cert", "acct_dir"));
    CHECK(!nvs_mock_has_namespace("signet_cert"));
}

static void test_missing_identity_does_not_erase(void)
{
    nvs_mock_reset();
    CHECK(nvs_mock_set_str("mira_cert", "domain", "node.example.com"));
    CHECK(nvs_mock_set_str("mira_cert", "acct_url", "https://acme.example/acct/123"));
    char cert[64];
    char key[64];
    char domain[64];
    size_t cert_len = 0;
    size_t key_len = 0;
    CHECK(!signet_cert_store_load_identity(cert, sizeof cert, &cert_len,
                                           key, sizeof key, &key_len,
                                           domain, sizeof domain));
    CHECK(nvs_mock_erase_calls() == 0);
    CHECK(nvs_mock_has("mira_cert", "domain"));
    CHECK(nvs_mock_has("mira_cert", "acct_url"));
}

static void test_saves_remain_in_preserved_namespace(void)
{
    nvs_mock_reset();
    CHECK(signet_cert_store_save_str("domain", "node.example.com"));
    CHECK(signet_cert_store_save_blob("cert", "CERT", 4));
    CHECK(nvs_mock_has("mira_cert", "domain"));
    CHECK(nvs_mock_has("mira_cert", "cert"));
    CHECK(!nvs_mock_has_namespace("signet_cert"));
    CHECK(nvs_mock_erase_calls() == 0);
    char buf[64];
    CHECK(signet_cert_store_load_str("domain", buf, sizeof buf));
    CHECK(strcmp(buf, "node.example.com") == 0);
}

static void test_factory_reset_shutdown_blocks_writes_and_erases(void)
{
    nvs_mock_reset();
    signet_cert_store_set_factory_reset_shutdown(false);
    CHECK(!signet_cert_store_factory_reset_shutdown());
    CHECK(signet_cert_store_save_str("domain", "before.example.com"));
    CHECK(signet_cert_store_save_blob("cert", "CERT", 4));
    CHECK(nvs_mock_has("mira_cert", "domain"));
    CHECK(nvs_mock_has("mira_cert", "cert"));

    signet_cert_store_set_factory_reset_shutdown(true);
    CHECK(signet_cert_store_factory_reset_shutdown());
    CHECK(!signet_cert_store_save_str("domain", "after.example.com"));
    CHECK(!signet_cert_store_save_blob("cert", "NEWCERT", 7));
    CHECK(!signet_cert_store_save_str("acct_url", "https://acme.example/acct/new"));
    signet_cert_store_erase("domain");
    signet_cert_store_erase("cert");
    CHECK(nvs_mock_erase_calls() == 0);
    CHECK(nvs_mock_has("mira_cert", "domain"));
    CHECK(nvs_mock_has("mira_cert", "cert"));
    char buf[64];
    CHECK(signet_cert_store_load_str("domain", buf, sizeof buf));
    CHECK(strcmp(buf, "before.example.com") == 0);
    CHECK(!nvs_mock_has("mira_cert", "acct_url"));

    /* Loads remain readable, and clearing the latch (test seam only) restores
     * normal writes. */
    signet_cert_store_set_factory_reset_shutdown(false);
    CHECK(signet_cert_store_save_str("domain", "after.example.com"));
    CHECK(signet_cert_store_load_str("domain", buf, sizeof buf));
    CHECK(strcmp(buf, "after.example.com") == 0);
}

int main(void)
{
    RUN_TEST(test_namespace_is_preserved_literal);
    RUN_TEST(test_load_preserves_stored_cert_key_and_account_fields);
    RUN_TEST(test_missing_identity_does_not_erase);
    RUN_TEST(test_saves_remain_in_preserved_namespace);
    RUN_TEST(test_factory_reset_shutdown_blocks_writes_and_erases);
    printf("test_cert_store: all tests passed\n");
    return 0;
}
