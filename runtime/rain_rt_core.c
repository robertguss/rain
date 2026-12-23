#include "rain_rt_internal.h"

Rain_FiberHooks g_rain_fiber_hooks;
_Thread_local int64_t g_rain_test_exp = 0LL;
_Thread_local int64_t g_rain_test_got = 0LL;
_Thread_local int64_t g_rain_test_fail_line = 0LL;
_Thread_local bool g_rain_test_has_eq = false;
_Thread_local Rain_FiberLocals *g_rain_fiber_locals;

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
enum { RAIN_CLEANUP_HARD_MAX = 1048576u };
static pthread_once_t g_rain_unwind_tsd_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_rain_unwind_tsd_key;
static void rain_unwind_tsd_dtor(void *ptr) {
    Rain_Unwind *u = (Rain_Unwind *)ptr;
    if (u != NULL) {
        free(u->heap_cleanups);
        u->heap_cleanups = NULL;
        u->cleanup_cap = 0u;
    }
}
static void rain_unwind_tsd_init(void) {
    if (pthread_key_create(&g_rain_unwind_tsd_key, rain_unwind_tsd_dtor) != 0) abort();
}
static void rain_unwind_drop(void *ptr) {
    Rain_Unwind *u = (Rain_Unwind *)ptr;
    if (u != NULL) {
        free(u->heap_cleanups);
        u->heap_cleanups = NULL;
        u->cleanup_cap = 0u;
        free(u);
    }
}
__attribute__((destructor)) static void rain_thread_unwind_dtor(void) {
    free(g_rain_thread_unwind.heap_cleanups);
    g_rain_thread_unwind.heap_cleanups = NULL;
    g_rain_thread_unwind.cleanup_cap = 0u;
}
bool rain_unwind_grow(Rain_Unwind *u) {
    assert(u != NULL);
    uint32_t cur = u->cleanup_cap ? u->cleanup_cap : RAIN_CLEANUP_MAX;
    assert(u->cleanup_top >= cur);
    if (cur >= RAIN_CLEANUP_HARD_MAX) return false;
    uint32_t next = cur > RAIN_CLEANUP_HARD_MAX / 2u ? RAIN_CLEANUP_HARD_MAX : cur * 2u;
    size_t bytes = (size_t)next * sizeof(Rain_CleanupEntry);
    Rain_CleanupEntry *buf = (Rain_CleanupEntry *)realloc(u->heap_cleanups, bytes);
    if (buf == NULL) return false;
    if (u->heap_cleanups == NULL) {
        memcpy(buf, u->inl_cleanups, (size_t)u->cleanup_top * sizeof(Rain_CleanupEntry));
        if (u == &g_rain_thread_unwind) {
            (void)pthread_once(&g_rain_unwind_tsd_once, rain_unwind_tsd_init);
            (void)pthread_setspecific(g_rain_unwind_tsd_key, u);
        }
    }
    u->heap_cleanups = buf;
    u->cleanup_cap = next;
    return true;
}
Rain_ForeignEntryGuard rain_foreign_enter(void) {
    Rain_ForeignEntryGuard g;
    g.prev_fiber = g_rain_fiber_locals;
    g_rain_fiber_locals = NULL;
    g.prev_caps = g_rain_thread_caps;
    memset(&g_rain_thread_caps, 0, sizeof(g_rain_thread_caps));
    g.prev_floor = g_rain_thread_unwind.foreign_floor;
    g_rain_thread_unwind.foreign_floor = g_rain_thread_unwind.isolate_top;
    g.host_fp = rain_fp_save();
    rain_fp_set_canonical();
    return g;
}
void rain_foreign_exit(const Rain_ForeignEntryGuard *g) {
    assert(g != NULL);
    rain_fp_restore(g->host_fp);
    g_rain_thread_unwind.foreign_floor = g->prev_floor;
    g_rain_thread_caps = g->prev_caps;
    g_rain_fiber_locals = g->prev_fiber;
}
void rain_cu_errdefer(void *ctx) {
    Rain_ErrDeferCtx *c = (Rain_ErrDeferCtx *)ctx;
    if (c && c->armed && *c->armed) {
        *c->armed = false;
        c->fn(c->val);
    }
}
Rain_Unwind *rain_current_unwind(void) {
    Rain_Unwind *unwind = rain_existing_unwind();
    if (unwind) return unwind;
    return rain_fiber_local(RAIN_SLOT_UNWIND, sizeof(Rain_Unwind), NULL, rain_unwind_drop);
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
static const char *rain_trap_reason(int64_t code) {
    if (code == 90LL) return "arithmetic domain or division by zero";
    if (code == 91LL) return "integer overflow";
    if (code == 92LL) return "byte value out of range";
    if (code == 93LL) return "null pointer passed across extern C callback";
    return "panic";
}
static void rain_print_trap_backtrace(int64_t code) {
    fprintf(stderr, "RAIN_PANIC: code=%lld (%s)\n",
            (long long)code, rain_trap_reason(code));
    fflush(stderr);
#if defined(__APPLE__) || defined(__GLIBC__)
    void *frames[32];
    int count = backtrace(frames, 32);
    if (count > 0) backtrace_symbols_fd(frames, count, STDERR_FILENO);
#endif
}
_Noreturn void rain_trap(int64_t code) {
    Rain_Unwind *unwind = rain_existing_unwind();
    if (unwind) {
        uint32_t floor = unwind->foreign_floor;
        while (unwind->isolate_top > floor &&
               unwind->isolates[unwind->isolate_top - 1u].unwinding) {
            unwind->isolate_top -= 1u;
            unwind->isolates[unwind->isolate_top].unwinding = false;
        }
        if (unwind->isolate_top > floor) {
            uint32_t idx = unwind->isolate_top - 1u;
            uint32_t mark = unwind->isolates[idx].cleanup_mark;
            unwind->isolates[idx].trap_code = code;
            unwind->isolates[idx].unwinding = true;
            while (unwind->cleanup_top > mark) {
                unwind->cleanup_top -= 1u;
                Rain_CleanupEntry ce = rain_unwind_entries(unwind)[unwind->cleanup_top];
                ce.fn(ce.ctx);
            }
            unwind->isolates[idx].unwinding = false;
            unwind->isolate_top = idx;
            longjmp(unwind->isolates[idx].jb, 1);
        }
    }
    rain_print_trap_backtrace(code);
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
    if (cap <= 0 || cap > (int64_t)RAIN_BYTES_MAX)
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 };
    if (rain_sim_fault(RAIN_SIM_OOM, "oom", "buf_new"))
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 2 };
    uint8_t *p = (uint8_t *)malloc((size_t)cap);
    if (!p) return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 2 };
    rain_alloc_inc();
    return (RainRes_ByteBuf_Int){ .is_ok = true,
        .ok = { .data = p, .len = 0u, .cap = (uint32_t)cap } };
}
int rain_buf_free(Rain_ByteBuf b) {
    if (b.data) rain_alloc_dec();
    free(b.data); return 0;
}
RainRes_Unit_Int rain_buf_append_u64(Rain_ByteBuf *b, uint64_t x) {
    char tmp[32];
    int k = snprintf(tmp, sizeof(tmp), "%llu", (unsigned long long)x);
    if (k <= 0 || !rain_buf_grow(b, (uint32_t)k))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    memcpy(b->data + b->len, tmp, (size_t)k);
    b->len += (uint32_t)k;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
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
RainRes_Unit_Int rain_buf_append_f32(Rain_ByteBuf *b, float x) {
    char tmp[64]; int k = 0;
    if (isnan(x)) { memcpy(tmp, "NaN", 3u); k = 3; }
    else if (isinf(x)) {
        if (signbit(x)) { memcpy(tmp, "-Inf", 4u); k = 4; }
        else { memcpy(tmp, "Inf", 3u); k = 3; }
    } else {
        k = snprintf(tmp, sizeof(tmp), "%.9g", x == 0.0f ? 0.0 : (double)x);
    }
    if (k <= 0 || !rain_buf_grow(b, (uint32_t)k))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    memcpy(b->data + b->len, tmp, (size_t)k); b->len += (uint32_t)k;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Unit_Int rain_buf_append_json_float(Rain_ByteBuf *b, double x) {
    if (!isfinite(x)) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    double v = (x == 0.0) ? 0.0 : x;
    char tmp[64];
    int k = 0;
    for (int p = 15; p <= 17; p++) {
        k = snprintf(tmp, sizeof(tmp), "%.*g", p, v);
        if (p == 17 || (k > 0 && strtod(tmp, NULL) == v)) break;
    }
    if (k <= 0 || !rain_buf_grow(b, (uint32_t)k))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    memcpy(b->data + b->len, tmp, (size_t)k);
    b->len += (uint32_t)k;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Unit_Int rain_buf_append_json_f32(Rain_ByteBuf *b, float x) {
    if (!isfinite(x)) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    float v = (x == 0.0f) ? 0.0f : x;
    char tmp[64];
    int k = 0;
    for (int p = 6; p <= 9; p++) {
        k = snprintf(tmp, sizeof(tmp), "%.*g", p, (double)v);
        if (p == 9 || (k > 0 && strtof(tmp, NULL) == v && (float)strtod(tmp, NULL) == v)) break;
    }
    if (k <= 0 || !rain_buf_grow(b, (uint32_t)k))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    memcpy(b->data + b->len, tmp, (size_t)k);
    b->len += (uint32_t)k;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static bool rain_check_float_syntax(Rain_Slice s) {
    if (s.len == 0u || s.len > RAIN_BYTES_MAX) return false;
    uint32_t p = 0u;
    if (s.ptr[p] == '+' || s.ptr[p] == '-') p++;
    uint32_t d1 = 0u, d2 = 0u;
    while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') { p++; d1++; }
    if (p < s.len && s.ptr[p] == '.') {
        p++;
        while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') { p++; d2++; }
    }
    if (d1 == 0u && d2 == 0u) return false;
    if (p < s.len && (s.ptr[p] == 'e' || s.ptr[p] == 'E')) {
        p++;
        if (p < s.len && (s.ptr[p] == '+' || s.ptr[p] == '-')) p++;
        uint32_t ed = 0u;
        while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') { p++; ed++; }
        if (ed == 0u) return false;
    }
    return p == s.len;
}
RainRes_Float64_Int rain_slice_parse_float(Rain_Slice s) {
    if (!rain_check_float_syntax(s))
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
RainRes_f32_Int rain_slice_parse_f32(Rain_Slice s) {
    if (!rain_check_float_syntax(s))
        return (RainRes_f32_Int){ .is_ok = false, .err = 1 };
    char local[128];
    char *buf = s.len < sizeof(local) ? local : malloc((size_t)s.len + 1u);
    if (!buf) return (RainRes_f32_Int){ .err = 2 };
    memcpy(buf, s.ptr, s.len); buf[s.len] = 0;
    char *end = NULL; float v = strtof(buf, &end);
    bool valid = end == buf + s.len && isfinite(v);
    if (buf != local) free(buf);
    if (!valid)
        return (RainRes_f32_Int){ .is_ok = false, .err = 1 };
    return (RainRes_f32_Int){ .is_ok = true, .ok = rain_f32_canon(v) };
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
