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
    RainRes_ByteBuf_Int over = rain_buf_new((int64_t)RAIN_BYTES_MAX + 1LL);
    assert(!over.is_ok && over.err == 1);
    const uint32_t cross = 16777216u;
    RainRes_ByteBuf_Int buf = rain_buf_new(cross);
    assert(buf.is_ok);
    memset(buf.ok.data, 'x', cross - 1u);
    buf.ok.len = cross - 1u;
    RainRes_Unit_Int result = rain_buf_append_int(&buf.ok, 42);
    assert(result.is_ok);
    assert(buf.ok.len == cross + 1u);
    assert(buf.ok.data[cross - 1u] == '4' && buf.ok.data[cross] == '2');
    Rain_Bytes bytes = rain_bytes_lit((const char *)buf.ok.data, cross - 1u);
    result = rain_bytes_append_int(&bytes, 42);
    assert(result.is_ok);
    assert(rain_bytes_raw_len(&bytes) == cross + 1u);
    assert(rain_bytes_ptr(&bytes)[cross + 1u] == 0u);
    assert(memcmp(rain_bytes_ptr(&bytes), buf.ok.data, cross + 1u) == 0);
    uint32_t saved_bcap = bytes.u.heap.cap;
    bytes.u.heap.len = RAIN_BYTES_MAX - 1u;
    bytes.u.heap.cap = RAIN_BYTES_MAX - 1u;
    result = rain_bytes_append_int(&bytes, -1);
    assert(!result.is_ok && result.err == 2);
    assert(rain_bytes_raw_len(&bytes) == RAIN_BYTES_MAX - 1u);
    bytes.u.heap.len = cross + 1u;
    bytes.u.heap.cap = saved_bcap;
    uint32_t saved_cap = buf.ok.cap;
    buf.ok.len = RAIN_BYTES_MAX - 1u;
    buf.ok.cap = RAIN_BYTES_MAX - 1u;
    result = rain_buf_append_int(&buf.ok, 10);
    assert(!result.is_ok && result.err == 2);
    assert(buf.ok.len == RAIN_BYTES_MAX - 1u);
    buf.ok.len = cross + 1u;
    buf.ok.cap = saved_cap;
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
