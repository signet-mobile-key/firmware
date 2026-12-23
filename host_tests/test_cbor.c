#include "test_util.h"
#include "mira_cbor.h"
#include <stdint.h>
#include <string.h>

static void test_uint_round_trip(void)
{
    static const uint64_t values[] = {
        0, 23, 24, 255, 256, 65535, 1000000, UINT32_MAX, UINT64_MAX
    };
    uint8_t buf[16];

    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); ++i) {
        mira_cbor_writer_t w;
        mira_cbor_writer_init(&w, buf, sizeof(buf));
        TEST_ASSERT(mira_cbor_put_uint(&w, values[i]));
        TEST_ASSERT(!w.err);
        TEST_ASSERT(w.len > 0);

        mira_cbor_reader_t r;
        mira_cbor_reader_init(&r, buf, w.len);
        mira_cbor_type_t type = MIRA_CBOR_OTHER;
        TEST_ASSERT(mira_cbor_peek_type(&r, &type));
        TEST_ASSERT(type == MIRA_CBOR_UINT);
        TEST_ASSERT(r.pos == 0);
        uint64_t got = 0;
        TEST_ASSERT(mira_cbor_read_uint(&r, &got));
        TEST_ASSERT(got == values[i]);
        TEST_ASSERT(r.pos == w.len);
    }

    /* Canonical short encodings for boundary values. */
    static const struct {
        uint64_t value;
        uint8_t enc[9];
        size_t len;
    } cases[] = {
        {0, {0x00}, 1},
        {23, {0x17}, 1},
        {24, {0x18, 0x18}, 2},
        {255, {0x18, 0xff}, 2},
        {256, {0x19, 0x01, 0x00}, 3},
        {65535, {0x19, 0xff, 0xff}, 3},
        {1000000, {0x1a, 0x00, 0x0f, 0x42, 0x40}, 5},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        mira_cbor_writer_t w;
        mira_cbor_writer_init(&w, buf, sizeof(buf));
        TEST_ASSERT(mira_cbor_put_uint(&w, cases[i].value));
        TEST_ASSERT(w.len == cases[i].len);
        TEST_ASSERT(memcmp(buf, cases[i].enc, cases[i].len) == 0);
    }
}

static void test_negative_ints(void)
{
    static const struct {
        uint8_t enc[9];
        size_t len;
        int64_t value;
    } cases[] = {
        {{0x20}, 1, -1},
        {{0x21}, 1, -2},
        {{0x27}, 1, -8},
        {{0x37}, 1, -24},
        {{0x38, 0x18}, 2, -25},
        {{0x3b, 0x7f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}, 9, INT64_MIN},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        mira_cbor_reader_t r;
        mira_cbor_reader_init(&r, cases[i].enc, cases[i].len);
        mira_cbor_type_t type = MIRA_CBOR_OTHER;
        TEST_ASSERT(mira_cbor_peek_type(&r, &type));
        TEST_ASSERT(type == MIRA_CBOR_NEGINT);
        uint64_t u = 0;
        TEST_ASSERT(!mira_cbor_read_uint(&r, &u));
        mira_cbor_reader_init(&r, cases[i].enc, cases[i].len);
        int64_t got = 0;
        TEST_ASSERT(mira_cbor_read_int(&r, &got));
        TEST_ASSERT(got == cases[i].value);
        TEST_ASSERT(r.pos == cases[i].len);
    }

    const uint8_t overflow[] = {0x3b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    mira_cbor_reader_t r;
    mira_cbor_reader_init(&r, overflow, sizeof(overflow));
    int64_t i = 0;
    TEST_ASSERT(!mira_cbor_read_int(&r, &i));

    const uint8_t zero[] = {0x00};
    mira_cbor_reader_init(&r, zero, sizeof(zero));
    TEST_ASSERT(mira_cbor_read_int(&r, &i));
    TEST_ASSERT(i == 0);
}

static void test_other_types(void)
{
    uint8_t buf[64];
    mira_cbor_writer_t w;
    mira_cbor_writer_init(&w, buf, sizeof(buf));

    const uint8_t bytes[] = {1, 2, 3};
    TEST_ASSERT(mira_cbor_put_bytes(&w, bytes, sizeof(bytes)));
    TEST_ASSERT(mira_cbor_put_text(&w, "hi"));
    TEST_ASSERT(mira_cbor_put_bool(&w, true));
    TEST_ASSERT(mira_cbor_put_bool(&w, false));
    TEST_ASSERT(mira_cbor_put_null(&w));
    TEST_ASSERT(mira_cbor_put_array(&w, 2));
    TEST_ASSERT(mira_cbor_put_uint(&w, 7));
    TEST_ASSERT(mira_cbor_put_text(&w, "x"));
    TEST_ASSERT(mira_cbor_put_map(&w, 2));
    TEST_ASSERT(mira_cbor_put_text(&w, "k1"));
    TEST_ASSERT(mira_cbor_put_uint(&w, 1));
    TEST_ASSERT(mira_cbor_put_text(&w, "k2"));
    TEST_ASSERT(mira_cbor_put_bool(&w, true));
    TEST_ASSERT(!w.err);

    mira_cbor_reader_t r;
    mira_cbor_reader_init(&r, buf, w.len);
    mira_cbor_type_t type;

    const uint8_t *bdata = NULL;
    size_t blen = 0;
    TEST_ASSERT(mira_cbor_peek_type(&r, &type) && type == MIRA_CBOR_BYTES);
    TEST_ASSERT(mira_cbor_read_bytes(&r, &bdata, &blen));
    TEST_ASSERT(blen == sizeof(bytes));
    TEST_ASSERT(memcmp(bdata, bytes, sizeof(bytes)) == 0);

    const char *text = NULL;
    size_t tlen = 0;
    TEST_ASSERT(mira_cbor_peek_type(&r, &type) && type == MIRA_CBOR_TEXT);
    TEST_ASSERT(mira_cbor_read_text(&r, &text, &tlen));
    TEST_ASSERT(tlen == 2 && memcmp(text, "hi", 2) == 0);

    bool b = false;
    TEST_ASSERT(mira_cbor_peek_type(&r, &type) && type == MIRA_CBOR_BOOL);
    TEST_ASSERT(mira_cbor_read_bool(&r, &b) && b);
    TEST_ASSERT(mira_cbor_read_bool(&r, &b) && !b);

    TEST_ASSERT(mira_cbor_peek_type(&r, &type) && type == MIRA_CBOR_NULL);
    TEST_ASSERT(mira_cbor_skip(&r));

    size_t count = 0;
    TEST_ASSERT(mira_cbor_peek_type(&r, &type) && type == MIRA_CBOR_ARRAY);
    TEST_ASSERT(mira_cbor_read_array_len(&r, &count) && count == 2);
    uint64_t u = 0;
    TEST_ASSERT(mira_cbor_read_uint(&r, &u) && u == 7);
    size_t item_len = 0;
    TEST_ASSERT(mira_cbor_read_text(&r, &text, &item_len) && item_len == 1);
    TEST_ASSERT(text[0] == 'x');

    TEST_ASSERT(mira_cbor_peek_type(&r, &type) && type == MIRA_CBOR_MAP);
    TEST_ASSERT(mira_cbor_read_map_len(&r, &count) && count == 2);
    TEST_ASSERT(mira_cbor_read_text(&r, &text, &tlen) && tlen == 2);
    TEST_ASSERT(memcmp(text, "k1", 2) == 0);
    TEST_ASSERT(mira_cbor_read_uint(&r, &u) && u == 1);
    TEST_ASSERT(mira_cbor_read_text(&r, &text, &tlen) && tlen == 2);
    TEST_ASSERT(memcmp(text, "k2", 2) == 0);
    TEST_ASSERT(mira_cbor_read_bool(&r, &b) && b);
    TEST_ASSERT(r.pos == w.len);
}

static void test_peek_types(void)
{
    static const struct {
        uint8_t enc[2];
        size_t len;
        mira_cbor_type_t type;
    } cases[] = {
        {{0x18, 0x2a}, 2, MIRA_CBOR_UINT},
        {{0x20}, 1, MIRA_CBOR_NEGINT},
        {{0x41, 0x00}, 2, MIRA_CBOR_BYTES},
        {{0x61, 'a'}, 2, MIRA_CBOR_TEXT},
        {{0x80}, 1, MIRA_CBOR_ARRAY},
        {{0xa0}, 1, MIRA_CBOR_MAP},
        {{0xf5}, 1, MIRA_CBOR_BOOL},
        {{0xf6}, 1, MIRA_CBOR_NULL},
        {{0xfa, 0x00}, 2, MIRA_CBOR_OTHER},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        mira_cbor_reader_t r;
        mira_cbor_reader_init(&r, cases[i].enc, cases[i].len);
        mira_cbor_type_t type = (mira_cbor_type_t)99;
        /* OTHER float32 is truncated at 2 bytes, so only headers that are
         * complete can be classified; skip the truncated case here. */
        if (i + 1 == sizeof(cases) / sizeof(cases[0])) {
            uint8_t full[5] = {0xfa, 0x00, 0x00, 0x00, 0x00};
            mira_cbor_reader_init(&r, full, sizeof(full));
            TEST_ASSERT(mira_cbor_peek_type(&r, &type) && type == MIRA_CBOR_OTHER);
            TEST_ASSERT(r.pos == 0);
            TEST_ASSERT(mira_cbor_skip(&r) && r.pos == sizeof(full));
            continue;
        }
        TEST_ASSERT(mira_cbor_peek_type(&r, &type));
        TEST_ASSERT(type == cases[i].type);
        TEST_ASSERT(r.pos == 0);
    }
}

static void test_nested_map_skip(void)
{
    uint8_t buf[64];
    mira_cbor_writer_t w;
    mira_cbor_writer_init(&w, buf, sizeof(buf));

    TEST_ASSERT(mira_cbor_put_map(&w, 2));
    TEST_ASSERT(mira_cbor_put_text(&w, "a"));
    TEST_ASSERT(mira_cbor_put_map(&w, 1));
    TEST_ASSERT(mira_cbor_put_text(&w, "b"));
    TEST_ASSERT(mira_cbor_put_array(&w, 2));
    TEST_ASSERT(mira_cbor_put_uint(&w, 1));
    const uint8_t raw[] = {0xaa, 0xbb};
    TEST_ASSERT(mira_cbor_put_bytes(&w, raw, sizeof(raw)));
    TEST_ASSERT(mira_cbor_put_text(&w, "c"));
    TEST_ASSERT(mira_cbor_put_bool(&w, true));
    TEST_ASSERT(!w.err);

    mira_cbor_reader_t r;
    mira_cbor_reader_init(&r, buf, w.len);
    size_t count = 0;
    TEST_ASSERT(mira_cbor_read_map_len(&r, &count) && count == 2);
    const char *text = NULL;
    size_t tlen = 0;
    TEST_ASSERT(mira_cbor_read_text(&r, &text, &tlen) && tlen == 1 && text[0] == 'a');
    TEST_ASSERT(mira_cbor_skip(&r));
    TEST_ASSERT(mira_cbor_read_text(&r, &text, &tlen) && tlen == 1 && text[0] == 'c');
    bool b = false;
    TEST_ASSERT(mira_cbor_read_bool(&r, &b) && b);
    TEST_ASSERT(r.pos == w.len);

    /* Excessive nesting must be rejected without recursing forever. */
    uint8_t deep[40];
    for (size_t i = 0; i < sizeof(deep); ++i) {
        deep[i] = 0x81;
    }
    deep[sizeof(deep) - 1] = 0x00;
    mira_cbor_reader_init(&r, deep, sizeof(deep));
    TEST_ASSERT(!mira_cbor_skip(&r));
}

static void test_reject_truncated_and_indefinite(void)
{
    mira_cbor_reader_t r;
    uint64_t u = 0;
    int64_t i = 0;
    bool b = false;
    const uint8_t *bdata = NULL;
    size_t blen = 0;
    const char *text = NULL;
    size_t tlen = 0;
    size_t count = 0;
    mira_cbor_type_t type;

    static const uint8_t trunc_uint1[] = {0x18};
    static const uint8_t trunc_uint2[] = {0x19, 0x01};
    static const uint8_t trunc_uint4[] = {0x1a, 0x00, 0x00, 0x00};
    static const uint8_t trunc_uint8[] = {0x1b, 0, 0, 0, 0, 0, 0, 0};
    static const uint8_t trunc_bytes[] = {0x44, 0x01, 0x02, 0x03};
    static const uint8_t trunc_text[] = {0x63, 'a'};
    static const uint8_t trunc_array[] = {0x82, 0x01};
    static const uint8_t trunc_map[] = {0xa1, 0x61, 'a'};
    static const uint8_t indef_array[] = {0x9f, 0xff};
    static const uint8_t indef_map[] = {0xbf, 0xff};
    static const uint8_t indef_bytes[] = {0x5f, 0xff};
    static const uint8_t indef_text[] = {0x7f, 0xff};
    static const uint8_t huge_bytes[] = {0x5a, 0xff, 0xff, 0xff, 0xff};
    static const uint8_t huge_text[] = {0x7b, 0xff, 0xff, 0xff, 0xff,
                                        0xff, 0xff, 0xff, 0xff};
    static const uint8_t bad_ai[] = {0x1c};
    static const uint8_t reserved_ai[] = {0x1d};

    mira_cbor_reader_init(&r, trunc_uint1, sizeof(trunc_uint1));
    TEST_ASSERT(!mira_cbor_read_uint(&r, &u));
    mira_cbor_reader_init(&r, trunc_uint2, sizeof(trunc_uint2));
    TEST_ASSERT(!mira_cbor_read_uint(&r, &u));
    mira_cbor_reader_init(&r, trunc_uint4, sizeof(trunc_uint4));
    TEST_ASSERT(!mira_cbor_read_uint(&r, &u));
    mira_cbor_reader_init(&r, trunc_uint8, sizeof(trunc_uint8));
    TEST_ASSERT(!mira_cbor_read_uint(&r, &u));
    mira_cbor_reader_init(&r, trunc_uint1, sizeof(trunc_uint1));
    TEST_ASSERT(!mira_cbor_peek_type(&r, &type));
    mira_cbor_reader_init(&r, trunc_uint1, sizeof(trunc_uint1));
    TEST_ASSERT(!mira_cbor_skip(&r));

    mira_cbor_reader_init(&r, trunc_bytes, sizeof(trunc_bytes));
    TEST_ASSERT(!mira_cbor_read_bytes(&r, &bdata, &blen));
    mira_cbor_reader_init(&r, trunc_text, sizeof(trunc_text));
    TEST_ASSERT(!mira_cbor_read_text(&r, &text, &tlen));
    mira_cbor_reader_init(&r, trunc_array, sizeof(trunc_array));
    TEST_ASSERT(mira_cbor_read_array_len(&r, &count) && count == 2);
    mira_cbor_reader_init(&r, trunc_array, sizeof(trunc_array));
    TEST_ASSERT(!mira_cbor_skip(&r));
    mira_cbor_reader_init(&r, trunc_map, sizeof(trunc_map));
    TEST_ASSERT(!mira_cbor_skip(&r));

    mira_cbor_reader_init(&r, indef_array, sizeof(indef_array));
    TEST_ASSERT(!mira_cbor_read_array_len(&r, &count));
    mira_cbor_reader_init(&r, indef_array, sizeof(indef_array));
    TEST_ASSERT(!mira_cbor_peek_type(&r, &type));
    mira_cbor_reader_init(&r, indef_array, sizeof(indef_array));
    TEST_ASSERT(!mira_cbor_skip(&r));
    mira_cbor_reader_init(&r, indef_map, sizeof(indef_map));
    TEST_ASSERT(!mira_cbor_read_map_len(&r, &count));
    mira_cbor_reader_init(&r, indef_bytes, sizeof(indef_bytes));
    TEST_ASSERT(!mira_cbor_read_bytes(&r, &bdata, &blen));
    mira_cbor_reader_init(&r, indef_text, sizeof(indef_text));
    TEST_ASSERT(!mira_cbor_read_text(&r, &text, &tlen));

    mira_cbor_reader_init(&r, huge_bytes, sizeof(huge_bytes));
    TEST_ASSERT(!mira_cbor_read_bytes(&r, &bdata, &blen));
    mira_cbor_reader_init(&r, huge_bytes, sizeof(huge_bytes));
    TEST_ASSERT(!mira_cbor_skip(&r));
    mira_cbor_reader_init(&r, huge_text, sizeof(huge_text));
    TEST_ASSERT(!mira_cbor_read_text(&r, &text, &tlen));
    mira_cbor_reader_init(&r, bad_ai, sizeof(bad_ai));
    TEST_ASSERT(!mira_cbor_read_uint(&r, &u));
    mira_cbor_reader_init(&r, reserved_ai, sizeof(reserved_ai));
    TEST_ASSERT(!mira_cbor_read_uint(&r, &u));

    mira_cbor_reader_init(&r, NULL, 0);
    TEST_ASSERT(!mira_cbor_peek_type(&r, &type));
    TEST_ASSERT(!mira_cbor_read_uint(&r, &u));
    TEST_ASSERT(!mira_cbor_read_int(&r, &i));
    TEST_ASSERT(!mira_cbor_read_bytes(&r, &bdata, &blen));
    TEST_ASSERT(!mira_cbor_read_text(&r, &text, &tlen));
    TEST_ASSERT(!mira_cbor_read_bool(&r, &b));
    TEST_ASSERT(!mira_cbor_read_array_len(&r, &count));
    TEST_ASSERT(!mira_cbor_read_map_len(&r, &count));
    TEST_ASSERT(!mira_cbor_skip(&r));
}

static void test_writer_cap_overflow(void)
{
    uint8_t buf[2];
    mira_cbor_writer_t w;
    mira_cbor_writer_init(&w, buf, sizeof(buf));
    TEST_ASSERT(!mira_cbor_put_uint(&w, 1000000));
    TEST_ASSERT(w.err);
    TEST_ASSERT(w.len <= w.cap);
    TEST_ASSERT(!mira_cbor_put_null(&w));
    TEST_ASSERT(w.err);

    mira_cbor_writer_init(&w, buf, 0);
    TEST_ASSERT(!mira_cbor_put_uint(&w, 0));
    TEST_ASSERT(w.err);

    mira_cbor_writer_init(&w, buf, sizeof(buf));
    TEST_ASSERT(mira_cbor_put_uint(&w, 1));
    TEST_ASSERT(!mira_cbor_put_bytes(&w, (const uint8_t[]){1, 2}, 2));
    TEST_ASSERT(w.err);
    TEST_ASSERT(w.len <= w.cap);

    mira_cbor_writer_init(&w, buf, 2);
    TEST_ASSERT(!mira_cbor_put_text(&w, "toolong"));
    TEST_ASSERT(w.err);

    mira_cbor_writer_init(&w, buf, sizeof(buf));
    TEST_ASSERT(!mira_cbor_put_bytes(&w, NULL, 1));
    TEST_ASSERT(!mira_cbor_put_text(&w, NULL));

    mira_cbor_writer_init(&w, NULL, 0);
    TEST_ASSERT(!mira_cbor_put_uint(&w, 1));
}

int main(void)
{
    RUN_TEST(test_uint_round_trip);
    RUN_TEST(test_negative_ints);
    RUN_TEST(test_other_types);
    RUN_TEST(test_peek_types);
    RUN_TEST(test_nested_map_skip);
    RUN_TEST(test_reject_truncated_and_indefinite);
    RUN_TEST(test_writer_cap_overflow);
    printf("test_cbor: all tests passed\n");
    return 0;
}
