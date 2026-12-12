#include "rain_rt.h"

static void check_number(Rain_ByteBuf *buf, int64_t n) {
    char expected[32];
    int count = snprintf(expected, sizeof(expected), "key-%lld", (long long)n);
    assert(count >= 5);
    assert((size_t)count < sizeof(expected));
    Rain_Bytes key = rain_bytes_lit("key-", 4u);
    RainRes_Unit_Int result = rain_bytes_append_int(&key, n);
    assert(result.is_ok);
    assert(rain_bytes_len(&key) == count);
    assert(memcmp(rain_bytes_ptr(&key), expected, (size_t)count + 1u) == 0);
    rain_drop_Bytes(&key);
    rain_buf_clear(buf);
    result = rain_buf_append_slice(buf, (Rain_Slice){ (const uint8_t *)"key-", 4u });
    assert(result.is_ok);
    result = rain_buf_append_int(buf, n);
    assert(result.is_ok);
    assert(buf->len == (uint32_t)count);
    assert(memcmp(buf->data, expected, buf->len) == 0);
}

static void check_full(void) {
    const uint32_t limit = 16777216u;
    RainRes_ByteBuf_Int buf = rain_buf_new(limit);
    assert(buf.is_ok);
    buf.ok.len = limit - 1u;
    RainRes_Unit_Int result = rain_buf_append_int(&buf.ok, 10);
    assert(!result.is_ok);
    assert(result.err == 2);
    assert(buf.ok.len == limit - 1u);
    assert(buf.ok.data[limit - 1u] == 0u);
    result = rain_buf_append_int(&buf.ok, 9);
    assert(result.is_ok);
    assert(buf.ok.len == limit);
    assert(buf.ok.data[limit - 1u] == '9');
    Rain_Bytes bytes = rain_bytes_lit((const char *)buf.ok.data, limit - 1u);
    result = rain_bytes_append_int(&bytes, -1);
    assert(!result.is_ok);
    assert(result.err == 2);
    assert(rain_bytes_raw_len(&bytes) == limit - 1u);
    assert(rain_bytes_ptr(&bytes)[limit - 1u] == 0u);
    result = rain_bytes_append_int(&bytes, 9);
    assert(result.is_ok);
    assert(rain_bytes_raw_len(&bytes) == limit);
    assert(rain_bytes_ptr(&bytes)[limit] == 0u);
    assert(memcmp(rain_bytes_ptr(&bytes), buf.ok.data, limit) == 0);
    rain_drop_Bytes(&bytes);
    rain_buf_free(buf.ok);
}

int main(void) {
    RainRes_ByteBuf_Int buf = rain_buf_new(1);
    assert(buf.is_ok);
    check_number(&buf.ok, INT64_MIN);
    check_number(&buf.ok, INT64_MAX);
    check_number(&buf.ok, 0);
    int64_t power = 1;
    for (unsigned i = 0; i < 19u; i++) {
        for (int delta = -1; delta <= 1; delta++) {
            check_number(&buf.ok, power + delta);
            check_number(&buf.ok, -power + delta);
        }
        if (i < 18u) power *= 10;
    }
    uint64_t seed = 291u;
    for (unsigned i = 0; i < 100000u; i++) {
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        check_number(&buf.ok, (int64_t)seed);
    }
    rain_buf_free(buf.ok);
    check_full();
    return 0;
}
