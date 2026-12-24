#include <string.h>

#include "signet_console_ring.h"
#include "test_util.h"

static void test_empty_and_init(void)
{
    uint8_t buf[8];
    signet_console_ring_t rb;
    signet_console_ring_init(&rb, buf, sizeof buf);
    CHECK(signet_console_ring_cursor(&rb) == 0);

    uint8_t out[8];
    memset(out, 0xaa, sizeof out);
    signet_console_ring_read_t r;
    signet_console_ring_read(&rb, false, 0, out, sizeof out, &r);
    CHECK(r.len == 0);
    CHECK(r.next_cursor == 0);
    CHECK(r.dropped == 0);
    CHECK(!r.resynced);
    CHECK(out[0] == 0xaa);

    signet_console_ring_read(&rb, true, 0, out, sizeof out, &r);
    CHECK(r.len == 0);
    CHECK(r.next_cursor == 0);
    CHECK(r.dropped == 0);

    signet_console_ring_append(&rb, NULL, 0);
    CHECK(signet_console_ring_cursor(&rb) == 0);

    signet_console_ring_init(&rb, NULL, sizeof buf);
    signet_console_ring_append(&rb, (const uint8_t *)"x", 1);
    CHECK(signet_console_ring_cursor(&rb) == 0);
    signet_console_ring_read(&rb, false, 0, out, sizeof out, &r);
    CHECK(r.len == 0);
    CHECK(r.next_cursor == 0);
}

static void test_append_and_read_deltas(void)
{
    uint8_t buf[16];
    signet_console_ring_t rb;
    signet_console_ring_init(&rb, buf, sizeof buf);
    signet_console_ring_append(&rb, (const uint8_t *)"hello", 5);
    CHECK(signet_console_ring_cursor(&rb) == 5);

    uint8_t out[16];
    signet_console_ring_read_t r;
    signet_console_ring_read(&rb, false, 0, out, sizeof out, &r);
    CHECK(r.len == 5);
    CHECK(memcmp(out, "hello", 5) == 0);
    CHECK(r.next_cursor == 5);
    CHECK(r.dropped == 0);
    CHECK(!r.resynced);

    signet_console_ring_append(&rb, (const uint8_t *)" world", 6);
    CHECK(signet_console_ring_cursor(&rb) == 11);

    /* No new data after the current cursor. */
    signet_console_ring_read(&rb, true, 11, out, sizeof out, &r);
    CHECK(r.len == 0);
    CHECK(r.next_cursor == 11);
    CHECK(r.dropped == 0);
    CHECK(!r.resynced);

    /* Partial delta from an older cursor within the retained window. */
    signet_console_ring_read(&rb, true, 5, out, sizeof out, &r);
    CHECK(r.len == 6);
    CHECK(memcmp(out, " world", 6) == 0);
    CHECK(r.next_cursor == 11);
    CHECK(r.dropped == 0);

    signet_console_ring_read(&rb, true, 2, out, sizeof out, &r);
    CHECK(r.len == 9);
    CHECK(memcmp(out, "llo world", 9) == 0);
    CHECK(r.next_cursor == 11);
    CHECK(r.dropped == 0);
}

static void test_wrap_overwrite_and_dropped(void)
{
    uint8_t buf[8];
    signet_console_ring_t rb;
    signet_console_ring_init(&rb, buf, sizeof buf);
    signet_console_ring_append(&rb, (const uint8_t *)"0123456789", 10);
    CHECK(signet_console_ring_cursor(&rb) == 10);

    uint8_t out[8];
    signet_console_ring_read_t r;
    signet_console_ring_read(&rb, false, 0, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, "23456789", 8) == 0);
    CHECK(r.next_cursor == 10);
    CHECK(r.dropped == 0);

    /* Cursor 0 is two bytes older than the oldest retained byte (2). */
    signet_console_ring_read(&rb, true, 0, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, "23456789", 8) == 0);
    CHECK(r.next_cursor == 10);
    CHECK(r.dropped == 2);
    CHECK(!r.resynced);

    /* Cursor 1 lost only one byte. */
    signet_console_ring_read(&rb, true, 1, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, "23456789", 8) == 0);
    CHECK(r.dropped == 1);

    /* Cursor 2 is exactly the oldest retained byte. */
    signet_console_ring_read(&rb, true, 2, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, "23456789", 8) == 0);
    CHECK(r.dropped == 0);

    /* Cursor 5 still inside the retained window. */
    signet_console_ring_read(&rb, true, 5, out, sizeof out, &r);
    CHECK(r.len == 5);
    CHECK(memcmp(out, "56789", 5) == 0);
    CHECK(r.next_cursor == 10);
    CHECK(r.dropped == 0);

    /* Append in two wrapped chunks and confirm ordering. */
    signet_console_ring_append(&rb, (const uint8_t *)"AB", 2);
    CHECK(signet_console_ring_cursor(&rb) == 12);
    signet_console_ring_read(&rb, true, 8, out, sizeof out, &r);
    CHECK(r.len == 4);
    CHECK(memcmp(out, "89AB", 4) == 0);
    CHECK(r.next_cursor == 12);
    CHECK(r.dropped == 0);

    signet_console_ring_read(&rb, false, 0, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, "456789AB", 8) == 0);
}

static void test_large_append(void)
{
    uint8_t buf[8];
    signet_console_ring_t rb;
    signet_console_ring_init(&rb, buf, sizeof buf);
    signet_console_ring_append(&rb, (const uint8_t *)"abcdefghij", 10);
    CHECK(signet_console_ring_cursor(&rb) == 10);

    uint8_t out[8];
    signet_console_ring_read_t r;
    signet_console_ring_read(&rb, false, 0, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, "cdefghij", 8) == 0);
    CHECK(r.next_cursor == 10);

    /* A second huge append replaces the whole ring. */
    uint8_t big[32];
    for (size_t i = 0; i < sizeof big; i++) big[i] = (uint8_t)('a' + (i % 26));
    signet_console_ring_append(&rb, big, sizeof big);
    CHECK(signet_console_ring_cursor(&rb) == 10 + 32);
    signet_console_ring_read(&rb, false, 0, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, big + 24, 8) == 0);
    CHECK(r.next_cursor == 42);

    signet_console_ring_read(&rb, true, 10, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, big + 24, 8) == 0);
    CHECK(r.dropped == 24);
}

static void test_cap_limits_partial_reads(void)
{
    uint8_t buf[8];
    signet_console_ring_t rb;
    signet_console_ring_init(&rb, buf, sizeof buf);
    signet_console_ring_append(&rb, (const uint8_t *)"0123456789", 10);

    uint8_t out[3];
    signet_console_ring_read_t r;
    signet_console_ring_read(&rb, true, 0, out, sizeof out, &r);
    CHECK(r.len == 3);
    CHECK(memcmp(out, "234", 3) == 0);
    CHECK(r.next_cursor == 5);
    CHECK(r.dropped == 2);

    signet_console_ring_read(&rb, true, 5, out, sizeof out, &r);
    CHECK(r.len == 3);
    CHECK(memcmp(out, "567", 3) == 0);
    CHECK(r.next_cursor == 8);
    CHECK(r.dropped == 0);

    signet_console_ring_read(&rb, true, 8, out, sizeof out, &r);
    CHECK(r.len == 2);
    CHECK(memcmp(out, "89", 2) == 0);
    CHECK(r.next_cursor == 10);
    CHECK(r.dropped == 0);

    /* Snapshot truncation starts at the oldest retained byte. */
    signet_console_ring_read(&rb, false, 0, out, sizeof out, &r);
    CHECK(r.len == 3);
    CHECK(memcmp(out, "234", 3) == 0);
    CHECK(r.next_cursor == 5);

    /* Zero-capacity read advances nothing and returns start cursor. */
    signet_console_ring_read(&rb, true, 9, NULL, 0, &r);
    CHECK(r.len == 0);
    CHECK(r.next_cursor == 9);
    CHECK(r.dropped == 0);
}

static void test_cursor_ahead_resets(void)
{
    uint8_t buf[8];
    signet_console_ring_t rb;
    signet_console_ring_init(&rb, buf, sizeof buf);
    signet_console_ring_append(&rb, (const uint8_t *)"boot-one", 8);

    uint8_t out[8];
    signet_console_ring_read_t r;
    /* Client holds a cursor from an earlier boot that is ahead of the new
     * device cursor: return the full retained snapshot and flag resync. */
    signet_console_ring_read(&rb, true, 500, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, "boot-one", 8) == 0);
    CHECK(r.next_cursor == 8);
    CHECK(r.dropped == 0);
    CHECK(r.resynced);

    /* Same behaviour for a cursor just one past the latest byte. */
    signet_console_ring_read(&rb, true, 9, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(r.next_cursor == 8);
    CHECK(r.dropped == 0);
    CHECK(r.resynced);

    /* Reset ring is empty but cursor-ahead still reports a resync. */
    signet_console_ring_init(&rb, buf, sizeof buf);
    signet_console_ring_read(&rb, true, 9, out, sizeof out, &r);
    CHECK(r.len == 0);
    CHECK(r.next_cursor == 0);
    CHECK(r.dropped == 0);
    CHECK(r.resynced);
}

static void test_uint32_cursor_wrap(void)
{
    uint8_t buf[8];
    signet_console_ring_t rb;
    signet_console_ring_init(&rb, buf, sizeof buf);
    signet_console_ring_append(&rb, (const uint8_t *)"abcd", 4);
    /* Craft a ring state whose cursor is about to wrap. */
    rb.cursor = 0xFFFFFFFEu;
    rb.head = 4;
    rb.len = 4;

    signet_console_ring_append(&rb, (const uint8_t *)"efgh", 4);
    CHECK(signet_console_ring_cursor(&rb) == 2u);

    uint8_t out[8];
    signet_console_ring_read_t r;
    signet_console_ring_read(&rb, false, 0, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, "abcdefgh", 8) == 0);
    CHECK(r.next_cursor == 2u);

    signet_console_ring_read(&rb, true, 0xFFFFFFFEu, out, sizeof out, &r);
    CHECK(r.len == 4);
    CHECK(memcmp(out, "efgh", 4) == 0);
    CHECK(r.next_cursor == 2u);
    CHECK(r.dropped == 0);
    CHECK(!r.resynced);

    signet_console_ring_read(&rb, true, 0xFFFFFFFCu, out, sizeof out, &r);
    CHECK(r.len == 6);
    CHECK(memcmp(out, "cdefgh", 6) == 0);
    CHECK(r.next_cursor == 2u);
    CHECK(r.dropped == 0);

    /* A pre-wrap cursor one byte older than the retained window. */
    signet_console_ring_read(&rb, true, 0xFFFFFFF9u, out, sizeof out, &r);
    CHECK(r.len == 8);
    CHECK(memcmp(out, "abcdefgh", 8) == 0);
    CHECK(r.next_cursor == 2u);
    CHECK(r.dropped == 1);
    CHECK(!r.resynced);

    /* Append across the wrap again and verify ordering. */
    signet_console_ring_append(&rb, (const uint8_t *)"ij", 2);
    CHECK(signet_console_ring_cursor(&rb) == 4u);
    signet_console_ring_read(&rb, true, 2u, out, sizeof out, &r);
    CHECK(r.len == 2);
    CHECK(memcmp(out, "ij", 2) == 0);
    CHECK(r.next_cursor == 4u);
}

int main(void)
{
    RUN_TEST(test_empty_and_init);
    RUN_TEST(test_append_and_read_deltas);
    RUN_TEST(test_wrap_overwrite_and_dropped);
    RUN_TEST(test_large_append);
    RUN_TEST(test_cap_limits_partial_reads);
    RUN_TEST(test_cursor_ahead_resets);
    RUN_TEST(test_uint32_cursor_wrap);
    printf("test_console_ring: all tests passed\n");
    return 0;
}
