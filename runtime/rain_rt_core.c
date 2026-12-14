#include "rain_rt_internal.h"

Rain_FiberHooks g_rain_fiber_hooks;
_Thread_local int64_t g_rain_test_exp = 0LL;
_Thread_local int64_t g_rain_test_got = 0LL;
_Thread_local int64_t g_rain_test_fail_line = 0LL;
_Thread_local bool g_rain_test_has_eq = false;
_Thread_local Rain_FiberLocals *g_rain_fiber_locals;

bool rain_fiber_active(void) { return g_rain_fiber_locals != NULL; }

void *rain_fiber_local(unsigned key, size_t size, const void *init,
                                    void (*drop)(void *)) {
    assert(g_rain_fiber_locals);
    assert(key < RAIN_SLOT_COUNT);
    Rain_FiberSlot *slot = &g_rain_fiber_locals->slots[key];
    if (!slot->data) {
        slot->data = calloc(1, size);
        if (!slot->data) abort();
        if (init) memcpy(slot->data, init, size);
        slot->drop = drop ? drop : free;
    }
    return slot->data;
}

void rain_fiber_drop_locals(Rain_FiberLocals *locals) {
    for (unsigned i = 0; i < RAIN_SLOT_COUNT; i++) {
        Rain_FiberSlot *slot = &locals->slots[i];
        void *data = slot->data;
        void (*drop)(void *) = slot->drop;
        slot->data = NULL;
        slot->drop = NULL;
        if (data) drop(data);
    }
}

void *rain_fiber_copy_arg(const void *arg, size_t size) {
    void *data = malloc(size);
    if (!data) abort();
    memcpy(data, arg, size);
    return data;
}
_Thread_local Rain_Unwind g_rain_thread_unwind;
static inline Rain_Unwind *rain_existing_unwind(void) {
    if (!rain_fiber_active()) return &g_rain_thread_unwind;
    return g_rain_fiber_locals->slots[RAIN_SLOT_UNWIND].data;
}
Rain_Unwind *rain_current_unwind(void) {
    Rain_Unwind *unwind = rain_existing_unwind();
    if (unwind) return unwind;
    return rain_fiber_local(RAIN_SLOT_UNWIND, sizeof(Rain_Unwind), NULL, NULL);
}
#ifndef RAIN_RELEASE
_Atomic int64_t g_rain_live_allocs = 0LL;
_Atomic bool g_rain_leak_checked = false;
void rain_alloc_inc(void) {
    atomic_fetch_add(&g_rain_live_allocs, 1LL);
}
void rain_alloc_dec(void) {
    atomic_fetch_sub(&g_rain_live_allocs, 1LL);
}
__attribute__((destructor)) static void rain_leak_dtor(void) {
    if (atomic_exchange(&g_rain_leak_checked, true)) return;
    const char *chk = getenv("RAIN_CHECK_LEAKS");
    int64_t live = atomic_load(&g_rain_live_allocs);
    if (chk && chk[0] == '1' && live != 0LL) {
        fprintf(stderr, "RAIN_LEAK_DETECTED: %lld\n", (long long)live);
        abort();
    }
}
#endif
uint32_t rain_cleanup_push(Rain_CleanupFn fn, void *ctx) {
    Rain_Unwind *unwind = rain_existing_unwind();
    if (!unwind) return 0u;
    uint32_t mark = unwind->cleanup_top;
    if (unwind->isolate_top > 0u) {
        if (mark >= RAIN_CLEANUP_MAX) abort();
        unwind->cleanups[mark] = (Rain_CleanupEntry){ fn, ctx };
        unwind->cleanup_top = mark + 1u;
    }
    return mark;
}
void rain_cleanup_pop_to(uint32_t mark) {
    Rain_Unwind *unwind = rain_existing_unwind();
    if (unwind && unwind->cleanup_top > mark) unwind->cleanup_top = mark;
}
_Noreturn void rain_trap(int64_t code) {
    Rain_Unwind *unwind = rain_existing_unwind();
    if (unwind) {
        while (unwind->isolate_top > 0u &&
               unwind->isolates[unwind->isolate_top - 1u].unwinding) {
            unwind->isolate_top -= 1u;
            unwind->isolates[unwind->isolate_top].unwinding = false;
        }
        if (unwind->isolate_top > 0u) {
            uint32_t idx = unwind->isolate_top - 1u;
            uint32_t mark = unwind->isolates[idx].cleanup_mark;
            unwind->isolates[idx].trap_code = code;
            unwind->isolates[idx].unwinding = true;
            while (unwind->cleanup_top > mark) {
                unwind->cleanup_top -= 1u;
                Rain_CleanupEntry ce = unwind->cleanups[unwind->cleanup_top];
                ce.fn(ce.ctx);
            }
            unwind->isolates[idx].unwinding = false;
            unwind->isolate_top = idx;
            longjmp(unwind->isolates[idx].jb, 1);
        }
    }
    abort();
}
int rain_panic(int64_t code) { rain_trap(code); }
_Atomic uint64_t g_rain_map_seq = 1ull;
_Atomic uint64_t g_rain_map_root = 0ull;
static inline uint64_t rain_map_root_key(void) {
    uint64_t rk = atomic_load(&g_rain_map_root);
    if (rk != 0ull) return rk;
    uint64_t sd = 0ull;
#ifdef __APPLE__
    arc4random_buf(&sd, sizeof(sd));
#elif defined(__linux__)
    if (getrandom(&sd, sizeof(sd), 0u) != (ssize_t)sizeof(sd)) {
        FILE *uf = fopen("/dev/urandom", "rb");
        if (uf) { (void)fread(&sd, 1u, sizeof(sd), uf); fclose(uf); }
    }
#else
    sd = (uint64_t)time(NULL) ^ (uint64_t)(uintptr_t)&sd;
#endif
    sd = rain_mix_u64(sd ^ (uint64_t)(uintptr_t)&g_rain_map_root);
    if (sd == 0ull) sd = 0x9e3779b97f4a7c15ull;
    uint64_t exp = 0ull;
    if (atomic_compare_exchange_strong(&g_rain_map_root, &exp, sd)) return sd;
    return exp;
}
uint64_t rain_map_next_seed(void) {
    uint64_t seq = atomic_fetch_add(&g_rain_map_seq, 1ull);
#ifdef RAIN_SIM_MODE
    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();
    uint64_t sd = g_rain_sim_seed;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return rain_mix_u64(sd ^ (seq * 0x9e3779b97f4a7c15ull));
#else
    return rain_mix_u64(rain_map_root_key() ^ (seq * 0x9e3779b97f4a7c15ull));
#endif
}
RainRes_ByteBuf_Int rain_buf_new(int64_t cap) {
    if (cap <= 0 || cap > 16777216)
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 };
    if (rain_sim_fault(RAIN_SIM_OOM, "oom", "buf_new"))
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 2 };
    uint8_t *p = (uint8_t *)calloc((size_t)cap, 1u);
    if (!p) return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 2 };
    rain_alloc_inc();
    return (RainRes_ByteBuf_Int){ .is_ok = true,
        .ok = { .data = p, .len = 0u, .cap = (uint32_t)cap } };
}
int rain_buf_free(Rain_ByteBuf b) {
    if (b.data) rain_alloc_dec();
    free(b.data); return 0;
}
int64_t rain_buf_len(const Rain_ByteBuf *b) {
    return (int64_t)b->len;
}
int64_t rain_buf_cap(const Rain_ByteBuf *b) {
    return (int64_t)b->cap;
}
int rain_buf_clear(Rain_ByteBuf *b) { b->len = 0u; return 0; }
RainRes_Int_Int rain_buf_byte_at(const Rain_ByteBuf *b, int64_t i) {
    if (i < 0 || (uint64_t)i >= (uint64_t)b->len)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)b->data[i] };
}
RainRes_Unit_Int rain_buf_push_byte(Rain_ByteBuf *b, int64_t v) {
    if (v < 0 || v > 255 || !rain_buf_grow(b, 1u))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    b->data[b->len++] = (uint8_t)v;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Unit_Int rain_buf_append_bytes(Rain_ByteBuf *b, const Rain_Bytes *s) {
    uint32_t sl = rain_bytes_raw_len(s);
    if (!rain_buf_grow(b, sl))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    if (sl > 0u) memcpy(b->data + b->len, rain_bytes_ptr(s), sl);
    b->len += sl;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Unit_Int rain_buf_append_slice(Rain_ByteBuf *b, Rain_Slice s) {
    if (!rain_buf_grow(b, s.len))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    if (s.len > 0u) memcpy(b->data + b->len, s.ptr, s.len);
    b->len += s.len;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Unit_Int rain_buf_append_int(Rain_ByteBuf *b, int64_t n) {
    uint8_t digits[RAIN_DECIMAL_MAX];
    Rain_Slice text = rain_decimal(digits, n);
    assert(text.len > 0u);
    assert(text.len <= RAIN_DECIMAL_MAX);
    return rain_buf_append_slice(b, text);
}
RainRes_Slice_Int rain_buf_slice(const Rain_ByteBuf *b, int64_t s, int64_t n) {
    if (s < 0 || n < 0 || (uint64_t)s + (uint64_t)n > (uint64_t)b->len)
        return (RainRes_Slice_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Slice_Int){ .is_ok = true,
        .ok = { .ptr = b->data + (uint32_t)s, .len = (uint32_t)n } };
}
RainRes_Unit_Int rain_buf_append_float(Rain_ByteBuf *b, double x) {
    char tmp[64]; int k = 0;
    if (isnan(x)) { memcpy(tmp, "NaN", 3u); k = 3; }
    else if (isinf(x)) {
        if (signbit(x)) { memcpy(tmp, "-Inf", 4u); k = 4; }
        else { memcpy(tmp, "Inf", 3u); k = 3; }
    } else {
        k = snprintf(tmp, sizeof(tmp), "%.17g", x == 0.0 ? 0.0 : x);
    }
    if (k <= 0 || !rain_buf_grow(b, (uint32_t)k))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    memcpy(b->data + b->len, tmp, (size_t)k); b->len += (uint32_t)k;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Float64_Int rain_slice_parse_float(Rain_Slice s) {
    if (s.len == 0u || s.len > 16777216u)
        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };
    uint32_t p = 0u;
    if (s.ptr[p] == '+' || s.ptr[p] == '-') p++;
    uint32_t d1 = 0u, d2 = 0u;
    while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') { p++; d1++; }
    if (p < s.len && s.ptr[p] == '.') {
        p++;
        while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') { p++; d2++; }
    }
    if (d1 == 0u && d2 == 0u)
        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };
    if (p < s.len && (s.ptr[p] == 'e' || s.ptr[p] == 'E')) {
        p++;
        if (p < s.len && (s.ptr[p] == '+' || s.ptr[p] == '-')) p++;
        uint32_t ed = 0u;
        while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') { p++; ed++; }
        if (ed == 0u)
            return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };
    }
    if (p != s.len)
        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };
    char local[128];
    char *buf = s.len < sizeof(local) ? local : malloc((size_t)s.len + 1u);
    if (!buf) return (RainRes_Float64_Int){ .err = 2 };
    memcpy(buf, s.ptr, s.len); buf[s.len] = 0;
    char *end = NULL; double v = strtod(buf, &end);
    bool valid = end == buf + s.len && isfinite(v);
    if (buf != local) free(buf);
    if (!valid)
        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Float64_Int){ .is_ok = true, .ok = v };
}
bool rain_slice_ct_eq(Rain_Slice a, Rain_Slice b) {
    static const uint8_t zero_byte = 0u;
    const volatile uint8_t *pa = a.len > 0u ? (const volatile uint8_t *)a.ptr : &zero_byte;
    const volatile uint8_t *pb = b.len > 0u ? (const volatile uint8_t *)b.ptr : &zero_byte;
    uint32_t max_len = a.len > b.len ? a.len : b.len;
    volatile uint32_t acc = a.len ^ b.len;
    for (uint32_t i = 0u; i < max_len; i++) {
        uint32_t ia = i < a.len ? i : 0u;
        uint32_t ib = i < b.len ? i : 0u;
        uint8_t ma = (uint8_t)(0u - (uint32_t)(i < a.len));
        uint8_t mb = (uint8_t)(0u - (uint32_t)(i < b.len));
        uint8_t ba = (uint8_t)(pa[ia] & ma);
        uint8_t bb = (uint8_t)(pb[ib] & mb);
        acc |= (uint32_t)(ba ^ bb);
    }
    return acc == 0u;
}
int g_rain_argc = 0;
char **g_rain_argv = NULL;
