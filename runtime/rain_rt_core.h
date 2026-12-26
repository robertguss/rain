#ifndef RAIN_RT_CORE_H
#define RAIN_RT_CORE_H
#pragma STDC FP_CONTRACT OFF

#if !defined(__STDC_HOSTED__) || (__STDC_HOSTED__ == 0) || defined(RAIN_FREESTANDING)
#define RAIN_IS_FREESTANDING 1
#else
#define RAIN_IS_FREESTANDING 0
#endif

#include <float.h>
#include <limits.h>
#include <stdalign.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdnoreturn.h>

#if !RAIN_IS_FREESTANDING
#include <assert.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#if !defined(__x86_64__) && !defined(__aarch64__)
#include <fenv.h>
#endif
#endif

#if RAIN_IS_FREESTANDING
#if defined(RAIN_RELEASE) || defined(NDEBUG)
#define RAIN_CORE_ASSERT(cond) ((void)0)
#else
#define RAIN_CORE_ASSERT(cond) do { if (!(cond)) __builtin_trap(); } while (0)
#endif
#else
#define RAIN_CORE_ASSERT(cond) assert(cond)
#endif

typedef struct {
    void *(*alloc_fn)(size_t size);
    void *(*realloc_fn)(void *ptr, size_t new_size);
    void (*free_fn)(void *ptr);
    void (*trap_fn)(int64_t code);
    uint64_t (*seed_fn)(void);
    void (*print_fn)(const uint8_t *data, uint32_t len);
} Rain_CoreHooks;

extern Rain_CoreHooks g_rain_core_hooks;
void rain_core_set_hooks(const Rain_CoreHooks *hooks);
const Rain_CoreHooks *rain_core_get_hooks(void);
void rain_core_init_bump_arena(void *buf, size_t cap);
void rain_core_reset_bump_arena(void);
size_t rain_core_bump_used(void);

void *rain_core_malloc(size_t size);
void *rain_core_calloc(size_t count, size_t elem_size);
void *rain_core_realloc(void *ptr, size_t new_size);
void rain_core_free(void *ptr);
_Noreturn void rain_trap(int64_t code);
int rain_panic(int64_t code);
uint64_t rain_map_next_seed(void);

static inline void *rain_mem_copy(void *dst, const void *src, size_t n) {
#if !RAIN_IS_FREESTANDING
    if (n > 0u) memcpy(dst, src, n);
    return dst;
#else
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0u; i < n; i++) d[i] = s[i];
    return dst;
#endif
}

static inline void *rain_mem_move(void *dst, const void *src, size_t n) {
#if !RAIN_IS_FREESTANDING
    if (n > 0u) memmove(dst, src, n);
    return dst;
#else
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (d == s || n == 0u) return dst;
    if ((uintptr_t)d < (uintptr_t)s) {
        for (size_t i = 0u; i < n; i++) d[i] = s[i];
    } else {
        for (size_t i = n; i > 0u; i--) d[i - 1u] = s[i - 1u];
    }
    return dst;
#endif
}

static inline void *rain_mem_set(void *dst, int c, size_t n) {
#if !RAIN_IS_FREESTANDING
    if (n > 0u) memset(dst, c, n);
    return dst;
#else
    uint8_t *d = (uint8_t *)dst;
    uint8_t v = (uint8_t)c;
    for (size_t i = 0u; i < n; i++) d[i] = v;
    return dst;
#endif
}

static inline int rain_mem_cmp(const void *a, const void *b, size_t n) {
#if !RAIN_IS_FREESTANDING
    return n == 0u ? 0 : memcmp(a, b, n);
#else
    const uint8_t *pa = (const uint8_t *)a;
    const uint8_t *pb = (const uint8_t *)b;
    for (size_t i = 0u; i < n; i++) {
        if (pa[i] != pb[i]) return pa[i] < pb[i] ? -1 : 1;
    }
    return 0;
#endif
}

static inline const void *rain_mem_chr(const void *s, int c, size_t n) {
#if !RAIN_IS_FREESTANDING
    return n == 0u ? NULL : memchr(s, c, n);
#else
    const uint8_t *p = (const uint8_t *)s;
    uint8_t target = (uint8_t)c;
    for (size_t i = 0u; i < n; i++) {
        if (p[i] == target) return p + i;
    }
    return NULL;
#endif
}

static inline void *rain_rt_malloc(size_t size) {
#if !RAIN_IS_FREESTANDING
    if (__builtin_expect(g_rain_core_hooks.alloc_fn != NULL, 0))
        return g_rain_core_hooks.alloc_fn(size);
    return malloc(size);
#else
    return rain_core_malloc(size);
#endif
}

static inline void *rain_rt_calloc(size_t count, size_t elem_size) {
#if !RAIN_IS_FREESTANDING
    if (__builtin_expect(g_rain_core_hooks.alloc_fn != NULL, 0))
        return rain_core_calloc(count, elem_size);
    return calloc(count, elem_size);
#else
    return rain_core_calloc(count, elem_size);
#endif
}

static inline void *rain_rt_realloc(void *ptr, size_t new_size) {
#if !RAIN_IS_FREESTANDING
    if (__builtin_expect(g_rain_core_hooks.realloc_fn != NULL ||
                         g_rain_core_hooks.alloc_fn != NULL, 0))
        return rain_core_realloc(ptr, new_size);
    return realloc(ptr, new_size);
#else
    return rain_core_realloc(ptr, new_size);
#endif
}

static inline void rain_rt_free(void *ptr) {
#if !RAIN_IS_FREESTANDING
    if (__builtin_expect(g_rain_core_hooks.free_fn != NULL ||
                         g_rain_core_hooks.alloc_fn != NULL, 0)) {
        rain_core_free(ptr);
        return;
    }
    free(ptr);
#else
    rain_core_free(ptr);
#endif
}

static inline _Noreturn void rain_core_abort(void) {
#if !RAIN_IS_FREESTANDING
    if (__builtin_expect(g_rain_core_hooks.trap_fn != NULL, 0)) {
        g_rain_core_hooks.trap_fn(99LL);
        __builtin_trap();
    }
    abort();
#else
    rain_trap(99LL);
#endif
}

enum {
    RAIN_SIM_NET = 1u, RAIN_SIM_FILES = 2u, RAIN_SIM_CLOCK = 4u, RAIN_SIM_OOM = 8u,
    RAIN_SIM_SCHED = 16u, RAIN_SIM_CRASH = 32u, RAIN_SIM_EV_MIN = 64u,
    RAIN_SIM_EV_MAX = 4096u, RAIN_SIM_EV_HARD_MAX = 262144u,
    RAIN_SIM_TASK_MAX = 4096u, RAIN_SIM_WAIT_MAX = 64u
};

#ifdef RAIN_SIM_MODE
bool rain_sim_fault(uint32_t kind, const char *kn, const char *op);
void rain_sim_sched_yield(void);
int rain_sim_yield(void);
bool rain_sim_is_active(void);
bool rain_sim_fault_fired(int64_t code);
int rain_sim_crash_recover(void);
int rain_sim_net_partition(int64_t a, int64_t b);
int rain_sim_net_heal(void);
#else
static inline bool rain_sim_fault(uint32_t k, const char *kn, const char *op) {
    (void)k; (void)kn; (void)op; return false;
}
static inline void rain_sim_sched_yield(void) {}
static inline int rain_sim_yield(void) { return 0; }
static inline bool rain_sim_is_active(void) { return false; }
static inline bool rain_sim_fault_fired(int64_t code) { (void)code; return false; }
static inline int rain_sim_net_partition(int64_t a, int64_t b) { (void)a; (void)b; return 0; }
static inline int rain_sim_net_heal(void) { return 0; }
static inline int rain_sim_crash_recover(void) { return 0; }
#endif

#if defined(RAIN_RELEASE) || (RAIN_IS_FREESTANDING && !defined(RAIN_WASM_RT))
static inline void rain_alloc_inc(void) {}
static inline void rain_alloc_dec(void) {}
static inline int64_t rain_alloc_count(void) { return 0LL; }
#elif defined(RAIN_WASM_RT)
static inline void rain_alloc_inc(void) {}
static inline void rain_alloc_dec(void) {}
int64_t rain_alloc_count(void);
#else
void rain_alloc_inc(void);
void rain_alloc_dec(void);
int64_t rain_alloc_count(void);
#endif

enum { RAIN_ISOLATE_MAX = 32u, RAIN_CLEANUP_MAX = 512u };
typedef void (*Rain_CleanupFn)(void *);
typedef struct { Rain_CleanupFn fn; void *ctx; } Rain_CleanupEntry;
typedef struct { bool *armed; void *val; Rain_CleanupFn fn; } Rain_ErrDeferCtx;
void rain_cu_errdefer(void *ctx);

enum { RAIN_BYTES_SSO_MAX = 23u, RAIN_BYTES_HEAP_TAG = 0xFFu };
#define RAIN_BYTES_MAX 2147483647u
#define RAIN_LIST_MAX 2147483647u
#define RAIN_MAP_MAX_CAP 1073741824u
#define RAIN_MAP_MAX_LEN 939524096u

typedef struct {
    union {
        struct {
            uint8_t *ptr;
            uint32_t len;
            uint32_t cap;
        } heap;
        uint8_t inl[RAIN_BYTES_SSO_MAX + 1u];
    } u;
    uint8_t pad[7];
    uint8_t tag;
} Rain_Bytes;
_Static_assert(sizeof(Rain_Bytes) == 32u, "Rain_Bytes must be 32 bytes");

typedef struct { const uint8_t *ptr; uint32_t len; } Rain_Slice;
typedef struct { const uint8_t *ptr; } Rain_WireView;
typedef void *Rain_ExternPtr;
typedef struct { uint8_t *data; uint32_t len; uint32_t cap; } Rain_ByteBuf;
typedef struct Rain_List_Bytes { Rain_Bytes *items; uint32_t len; uint32_t cap; } Rain_List_Bytes;

typedef struct RainRes_Int_Int { bool is_ok; int64_t ok; int64_t err; } RainRes_Int_Int;
typedef struct RainRes_u64_Int { bool is_ok; uint64_t ok; int64_t err; } RainRes_u64_Int;
typedef struct RainRes_Float64_Int { bool is_ok; double ok; int64_t err; } RainRes_Float64_Int;
typedef struct RainRes_f32_Int { bool is_ok; float ok; int64_t err; } RainRes_f32_Int;
typedef struct RainRes_Unit_Int { bool is_ok; int ok; int64_t err; } RainRes_Unit_Int;
typedef struct RainRes_Slice_Int { bool is_ok; Rain_Slice ok; int64_t err; } RainRes_Slice_Int;
typedef struct RainRes_Bytes_Int { bool is_ok; Rain_Bytes ok; int64_t err; } RainRes_Bytes_Int;
typedef struct RainRes_Bool_Int { bool is_ok; bool ok; int64_t err; } RainRes_Bool_Int;
typedef struct RainRes_ByteBuf_Int {
    bool is_ok;
    Rain_ByteBuf ok;
    int64_t err;
} RainRes_ByteBuf_Int;
typedef struct RainRes_List_Bytes_Int {
    bool is_ok;
    Rain_List_Bytes ok;
    int64_t err;
} RainRes_List_Bytes_Int;

#if defined(__x86_64__)
typedef struct { uint32_t mxcsr; uint16_t x87cw; } Rain_FpState;
static inline Rain_FpState rain_fp_save(void) {
    Rain_FpState s = {0};
    __asm__ volatile("stmxcsr %0" : "=m"(s.mxcsr) : : "memory");
    __asm__ volatile("fnstcw %0" : "=m"(s.x87cw) : : "memory");
    return s;
}
static inline void rain_fp_restore(Rain_FpState s) {
    __asm__ volatile("ldmxcsr %0" : : "m"(s.mxcsr) : "memory");
    __asm__ volatile("fldcw %0" : : "m"(s.x87cw) : "memory");
}
static inline void rain_fp_set_canonical(void) {
    Rain_FpState s = { .mxcsr = 0x1F80u, .x87cw = 0x037Fu };
    rain_fp_restore(s);
}
#elif defined(__aarch64__)
typedef struct { uint64_t fpcr; } Rain_FpState;
static inline Rain_FpState rain_fp_save(void) {
    Rain_FpState s = {0};
    __asm__ volatile("mrs %0, fpcr" : "=r"(s.fpcr) : : "memory");
    return s;
}
static inline void rain_fp_restore(Rain_FpState s) {
    __asm__ volatile("msr fpcr, %0" : : "r"(s.fpcr) : "memory");
}
static inline void rain_fp_set_canonical(void) {
    Rain_FpState s = { .fpcr = 0ULL };
    rain_fp_restore(s);
}
#elif !RAIN_IS_FREESTANDING
typedef fenv_t Rain_FpState;
static inline Rain_FpState rain_fp_save(void) {
    Rain_FpState s; (void)fegetenv(&s); return s;
}
static inline void rain_fp_restore(Rain_FpState s) { (void)fesetenv(&s); }
static inline void rain_fp_set_canonical(void) { (void)fesetenv(FE_DFL_ENV); }
#else
typedef struct { uint32_t _unused; } Rain_FpState;
static inline Rain_FpState rain_fp_save(void) { return (Rain_FpState){0}; }
static inline void rain_fp_restore(Rain_FpState s) { (void)s; }
static inline void rain_fp_set_canonical(void) {}
#endif

#if RAIN_IS_FREESTANDING && !defined(RAIN_WASM_RT)
static inline uint32_t rain_cleanup_push(Rain_CleanupFn fn, void *ctx) {
    (void)fn; (void)ctx; return 0u;
}
static inline void rain_cleanup_pop_to(uint32_t mark) { (void)mark; }
typedef struct { Rain_FpState host_fp; } Rain_ForeignEntryGuard;
static inline Rain_ForeignEntryGuard rain_foreign_enter(void) {
    Rain_ForeignEntryGuard g = { .host_fp = rain_fp_save() };
    rain_fp_set_canonical();
    return g;
}
static inline void rain_foreign_exit(const Rain_ForeignEntryGuard *g) {
    RAIN_CORE_ASSERT(g != NULL);
    rain_fp_restore(g->host_fp);
}
#endif

bool rain_buf_grow(Rain_ByteBuf *b, uint32_t add);
RainRes_ByteBuf_Int rain_buf_new(int64_t cap);
int rain_buf_free(Rain_ByteBuf b);
static inline void rain_drop_ByteBuf(Rain_ByteBuf *b) {
    if (b->data != NULL) { rain_rt_free(b->data); rain_alloc_dec(); }
    b->data = NULL; b->len = 0u; b->cap = 0u;
}
static inline void rain_cu_drop_ByteBuf(void *p) { rain_drop_ByteBuf((Rain_ByteBuf *)p); }
static inline void rain_drop_Res_ByteBuf_Int(RainRes_ByteBuf_Int *p) {
    if (p->is_ok) rain_drop_ByteBuf(&p->ok);
    rain_mem_set(p, 0, sizeof(*p));
}
static inline void rain_cu_drop_Res_ByteBuf_Int(void *p) {
    rain_drop_Res_ByteBuf_Int((RainRes_ByteBuf_Int *)p);
}
static inline bool rain_clone_try_ByteBuf(const Rain_ByteBuf *s, Rain_ByteBuf *o) {
    uint32_t cap = s->len > 0u ? s->len : (s->cap > 0u ? s->cap : 16u);
    RainRes_ByteBuf_Int r = rain_buf_new((int64_t)cap);
    if (!r.is_ok) { rain_mem_set(o, 0, sizeof(*o)); return false; }
    if (s->len > 0u) rain_mem_copy(r.ok.data, s->data, s->len);
    r.ok.len = s->len;
    *o = r.ok;
    return true;
}
static inline bool rain_clone_try_Res_ByteBuf_Int(const RainRes_ByteBuf_Int *s,
                                                  RainRes_ByteBuf_Int *o) {
    *o = *s;
    if (s->is_ok) return rain_clone_try_ByteBuf(&s->ok, &o->ok);
    return true;
}
static inline int64_t rain_buf_len(const Rain_ByteBuf *b) { return (int64_t)b->len; }
static inline int64_t rain_buf_cap(const Rain_ByteBuf *b) { return (int64_t)b->cap; }
static inline int rain_buf_clear(Rain_ByteBuf *b) { b->len = 0u; return 0; }
static inline RainRes_Unit_Int rain_buf_consume_front(Rain_ByteBuf *b, int64_t n) {
    if (n < 0 || (uint64_t)n > (uint64_t)b->len)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    if (n > 0) {
        uint32_t rem = b->len - (uint32_t)n;
        if (rem > 0u) rain_mem_move(b->data, b->data + (uint32_t)n, rem);
        b->len = rem;
    }
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Int_Int rain_buf_byte_at(const Rain_ByteBuf *b, int64_t i) {
    if (i < 0 || (uint64_t)i >= (uint64_t)b->len)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)b->data[i] };
}
static inline RainRes_Unit_Int rain_buf_push_byte(Rain_ByteBuf *b, int64_t v) {
    if (__builtin_expect((uint64_t)v > 255ull, 0))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    if (__builtin_expect(b->len >= b->cap, 0)) {
        if (!rain_buf_grow(b, 1u)) return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    }
    b->data[b->len++] = (uint8_t)v;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Unit_Int rain_buf_append_raw(Rain_ByteBuf *b, const uint8_t *p, uint32_t n) {
    if (__builtin_expect(b->cap - b->len < n, 0)) {
        if (!rain_buf_grow(b, n)) return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    }
    if (n > 0u) rain_mem_copy(b->data + b->len, p, n);
    b->len += n;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Unit_Int rain_buf_append_slice(Rain_ByteBuf *b, Rain_Slice s) {
    return rain_buf_append_raw(b, s.ptr, s.len);
}
static inline RainRes_Slice_Int rain_raw_slice(const uint8_t *p, uint32_t bl,
                                               int64_t s, int64_t n) {
    if (s < 0 || n < 0 || (uint64_t)s + (uint64_t)n > (uint64_t)bl)
        return (RainRes_Slice_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Slice_Int){ .is_ok = true,
        .ok = { .ptr = p + (uint32_t)s, .len = (uint32_t)n } };
}
static inline RainRes_Slice_Int rain_buf_slice(const Rain_ByteBuf *b, int64_t s, int64_t n) {
    return rain_raw_slice(b->data, b->len, s, n);
}

RainRes_Unit_Int rain_buf_append_u64(Rain_ByteBuf *b, uint64_t x);
RainRes_Unit_Int rain_buf_append_float(Rain_ByteBuf *b, double x);
RainRes_Unit_Int rain_buf_append_f32(Rain_ByteBuf *b, float x);
RainRes_Unit_Int rain_buf_append_json_float(Rain_ByteBuf *b, double x);
RainRes_Unit_Int rain_buf_append_json_f32(Rain_ByteBuf *b, float x);
RainRes_Float64_Int rain_slice_parse_float(Rain_Slice s);
RainRes_f32_Int rain_slice_parse_f32(Rain_Slice s);
bool rain_slice_ct_eq(Rain_Slice a, Rain_Slice b);
int rain_print_int(int64_t x);
int rain_print_u64(uint64_t x);
int rain_print_float(double x);
int rain_print_f32(float x);
int rain_bytes_print(const Rain_Bytes *b);
int rain_slice_print(Rain_Slice s);

double rain_core_trunc(double x);
double rain_core_floor(double x);
double rain_core_ceil(double x);
float rain_core_truncf(float x);
float rain_core_floorf(float x);
float rain_core_ceilf(float x);
double rain_core_fma(double a, double b, double c);
float rain_core_fmaf(float a, float b, float c);

static inline RainRes_Int_Int rain_div_checked(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = a / b };
}
static inline RainRes_Int_Int rain_rem_checked(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = a % b };
}
static inline RainRes_Int_Int rain_div_floor(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    int64_t q = a / b; int64_t r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) q -= 1;
    return (RainRes_Int_Int){ .is_ok = true, .ok = q };
}
static inline RainRes_Int_Int rain_div_ceil(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    int64_t q = a / b; int64_t r = a % b;
    if (r != 0 && ((r < 0) == (b < 0))) q += 1;
    return (RainRes_Int_Int){ .is_ok = true, .ok = q };
}
static inline RainRes_Int_Int rain_div_exact(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    if (a % b != 0) return (RainRes_Int_Int){ .is_ok = false, .err = 3 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = a / b };
}
static inline RainRes_Int_Int rain_add_checked(int64_t a, int64_t b) {
    int64_t r = 0; if (__builtin_add_overflow(a, b, &r))
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = r };
}
static inline RainRes_Int_Int rain_sub_checked(int64_t a, int64_t b) {
    int64_t r = 0; if (__builtin_sub_overflow(a, b, &r))
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = r };
}
static inline bool rain_u64_mul_ovf(uint64_t a, uint64_t b, uint64_t *out) {
#if defined(__SIZEOF_INT128__) && !defined(__wasm__)
    return __builtin_mul_overflow(a, b, out);
#else
    *out = a * b;
    uint64_t a0 = (uint32_t)a, a1 = a >> 32u;
    uint64_t b0 = (uint32_t)b, b1 = b >> 32u;
    if (a1 != 0ull && b1 != 0ull) return true;
    uint64_t m1 = a1 * b0, m2 = a0 * b1;
    uint64_t mid = m1 + m2;
    if (mid < m1 || (mid >> 32u) != 0ull) return true;
    uint64_t lo = a0 * b0;
    return lo > UINT64_MAX - (mid << 32u);
#endif
}
static inline bool rain_i64_mul_ovf(int64_t a, int64_t b, int64_t *out) {
#if defined(__SIZEOF_INT128__) && !defined(__wasm__)
    return __builtin_mul_overflow(a, b, out);
#else
    *out = (int64_t)((uint64_t)a * (uint64_t)b);
    if (a == 0LL || b == 0LL) return false;
    uint64_t ua = a < 0LL ? (0ull - (uint64_t)a) : (uint64_t)a;
    uint64_t ub = b < 0LL ? (0ull - (uint64_t)b) : (uint64_t)b;
    uint64_t up = 0ull;
    if (rain_u64_mul_ovf(ua, ub, &up)) return true;
    uint64_t lim = ((a < 0LL) != (b < 0LL)) ? ((uint64_t)INT64_MAX + 1ull) : (uint64_t)INT64_MAX;
    return up > lim;
#endif
}
static inline RainRes_Int_Int rain_mul_checked(int64_t a, int64_t b) {
    int64_t r = 0; if (rain_i64_mul_ovf(a, b, &r))
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = r };
}
static inline int64_t rain_div_unchecked(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1)) rain_trap(90LL);
    return a / b;
}
static inline int64_t rain_mod_trap(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1)) rain_trap(90LL);
    return a % b;
}
static inline int64_t rain_add_trap(int64_t a, int64_t b) {
    int64_t r = 0; if (__builtin_add_overflow(a, b, &r)) rain_trap(91LL);
    return r;
}
static inline int64_t rain_sub_trap(int64_t a, int64_t b) {
    int64_t r = 0; if (__builtin_sub_overflow(a, b, &r)) rain_trap(91LL);
    return r;
}
static inline int64_t rain_mul_trap(int64_t a, int64_t b) {
    int64_t r = 0; if (rain_i64_mul_ovf(a, b, &r)) rain_trap(91LL);
    return r;
}
static inline int64_t rain_neg_trap(int64_t a) {
    if (a == INT64_MIN) rain_trap(91LL); return -a;
}
static inline int64_t rain_shl(int64_t a, int64_t b) {
    if (b < 0 || b >= 64) return 0;
    return (int64_t)((uint64_t)a << (uint32_t)b);
}
static inline int64_t rain_shr(int64_t a, int64_t b) {
    if (b < 0 || b >= 64) return a < 0 ? -1 : 0;
    uint64_t u = (uint64_t)a >> (uint32_t)b;
    if (a < 0 && b > 0) u |= (~0ULL << (64u - (uint32_t)b));
    return (int64_t)u;
}
static inline uint8_t rain_byte_trap(int64_t v) {
    if (v < 0 || v > 255) rain_trap(92LL); return (uint8_t)v;
}

static inline double rain_float_canon(double x) {
    if (__builtin_isnan(x)) {
        uint64_t b = 0x7ff8000000000000ull; double d = 0.0;
        rain_mem_copy(&d, &b, 8u); return d;
    }
    return x;
}
static inline int64_t rain_float_to_bits(double x) {
    double c = rain_float_canon(x); uint64_t b = 0ull;
    rain_mem_copy(&b, &c, 8u); return (int64_t)b;
}
static inline double rain_float_from_bits(int64_t bits) {
    uint64_t b = (uint64_t)bits; double d = 0.0;
    rain_mem_copy(&d, &b, 8u); return rain_float_canon(d);
}
static inline uint64_t rain_float64_order_key(double x) {
    uint64_t b = 0ull;
    if (__builtin_isnan(x)) { b = 0x7ff8000000000000ull; }
    else if (x == 0.0) { b = 0ull; }
    else { rain_mem_copy(&b, &x, 8u); }
    return (b >> 63u) ? ~b : (b ^ 0x8000000000000000ull);
}
static inline double rain_int_to_float(int64_t x) { return (double)x; }
static inline RainRes_Int_Int rain_float_to_int(double x) {
    if (__builtin_isnan(x) || __builtin_isinf(x) ||
        x < -9223372036854775808.0 || x >= 9223372036854775808.0)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)x };
}
static inline bool rain_float_is_nan(double x) { return __builtin_isnan(x) != 0; }
static inline bool rain_float_is_finite(double x) { return __builtin_isfinite(x) != 0; }
static inline double rain_float_abs(double x) { return __builtin_fabs(x); }
static inline double rain_float_sqrt(double x) {
#if !RAIN_IS_FREESTANDING
    return sqrt(x);
#else
    return rain_float_canon(__builtin_sqrt(x));
#endif
}
static inline double rain_float_floor(double x) {
#if !RAIN_IS_FREESTANDING
    return floor(x);
#else
    return rain_core_floor(x);
#endif
}
static inline double rain_float_ceil(double x) {
#if !RAIN_IS_FREESTANDING
    return ceil(x);
#else
    return rain_core_ceil(x);
#endif
}
static inline double rain_float_trunc(double x) {
#if !RAIN_IS_FREESTANDING
    return trunc(x);
#else
    return rain_core_trunc(x);
#endif
}
static inline double rain_float_min(double a, double b) {
    if (__builtin_isnan(a) || __builtin_isnan(b)) return rain_float_canon(__builtin_nan(""));
    if (a == 0.0 && b == 0.0) return __builtin_signbit(a) ? a : b;
    return a < b ? a : b;
}
static inline double rain_float_max(double a, double b) {
    if (__builtin_isnan(a) || __builtin_isnan(b)) return rain_float_canon(__builtin_nan(""));
    if (a == 0.0 && b == 0.0) return __builtin_signbit(a) ? b : a;
    return a > b ? a : b;
}
static inline double rain_float_fma(double a, double b, double c) {
#if !RAIN_IS_FREESTANDING
    return fma(a, b, c);
#else
    return rain_core_fma(a, b, c);
#endif
}

static inline float rain_f32_canon(float x) {
    if (__builtin_isnan(x)) {
        uint32_t b = 0x7fc00000u; float f = 0.0f;
        rain_mem_copy(&f, &b, 4u); return f;
    }
    return x;
}
static inline uint32_t rain_f32_to_bits(float x) {
    float c = rain_f32_canon(x); uint32_t b = 0u;
    rain_mem_copy(&b, &c, 4u); return b;
}
static inline float rain_f32_from_bits(uint32_t b) {
    float f = 0.0f; rain_mem_copy(&f, &b, 4u); return rain_f32_canon(f);
}
static inline uint32_t rain_f32_order_key(float x) {
    uint32_t b = 0u;
    if (__builtin_isnan(x)) { b = 0x7fc00000u; }
    else if (x == 0.0f) { b = 0u; }
    else { rain_mem_copy(&b, &x, 4u); }
    return (b >> 31u) ? ~b : (b ^ 0x80000000u);
}
static inline bool rain_f32_is_nan(float x) { return __builtin_isnan(x) != 0; }
static inline bool rain_f32_is_finite(float x) { return __builtin_isfinite(x) != 0; }
static inline float rain_f32_abs(float x) { return __builtin_fabsf(x); }
static inline float rain_f32_sqrt(float x) {
#if !RAIN_IS_FREESTANDING
    return rain_f32_canon(sqrtf(x));
#else
    return rain_f32_canon(__builtin_sqrtf(x));
#endif
}
static inline float rain_f32_floor(float x) {
#if !RAIN_IS_FREESTANDING
    return rain_f32_canon(floorf(x));
#else
    return rain_core_floorf(x);
#endif
}
static inline float rain_f32_ceil(float x) {
#if !RAIN_IS_FREESTANDING
    return rain_f32_canon(ceilf(x));
#else
    return rain_core_ceilf(x);
#endif
}
static inline float rain_f32_trunc(float x) {
#if !RAIN_IS_FREESTANDING
    return rain_f32_canon(truncf(x));
#else
    return rain_core_truncf(x);
#endif
}
static inline float rain_f32_min(float a, float b) {
    if (__builtin_isnan(a) || __builtin_isnan(b)) return rain_f32_canon(__builtin_nanf(""));
    if (a == 0.0f && b == 0.0f) return __builtin_signbit(a) ? a : b;
    return a < b ? a : b;
}
static inline float rain_f32_max(float a, float b) {
    if (__builtin_isnan(a) || __builtin_isnan(b)) return rain_f32_canon(__builtin_nanf(""));
    if (a == 0.0f && b == 0.0f) return __builtin_signbit(a) ? b : a;
    return a > b ? a : b;
}
static inline float rain_f32_fma(float a, float b, float c) {
#if !RAIN_IS_FREESTANDING
    return rain_f32_canon(fmaf(a, b, c));
#else
    return rain_core_fmaf(a, b, c);
#endif
}

static inline const uint8_t *rain_bytes_ptr(const Rain_Bytes *b) {
    return b->tag == RAIN_BYTES_HEAP_TAG ? b->u.heap.ptr : b->u.inl;
}
static inline uint8_t *rain_bytes_mut_ptr(Rain_Bytes *b) {
    return b->tag == RAIN_BYTES_HEAP_TAG ? b->u.heap.ptr : b->u.inl;
}
static inline uint32_t rain_bytes_raw_len(const Rain_Bytes *b) {
    return b->tag == RAIN_BYTES_HEAP_TAG ? b->u.heap.len : (uint32_t)b->tag;
}
static inline void rain_drop_Bytes(Rain_Bytes *b) {
    if (__builtin_expect(b->tag == RAIN_BYTES_HEAP_TAG, 0)) {
        if (b->u.heap.ptr != NULL) { rain_rt_free(b->u.heap.ptr); rain_alloc_dec(); }
        b->u.heap.ptr = NULL; b->u.heap.len = 0u; b->u.heap.cap = 0u;
    }
    b->tag = 0u;
}
static inline void rain_cu_drop_Bytes(void *p) { rain_drop_Bytes((Rain_Bytes *)p); }
static inline bool rain_bytes_reserve(Rain_Bytes *b, uint32_t need) {
    if (need > RAIN_BYTES_MAX) return false;
    if (b->tag != RAIN_BYTES_HEAP_TAG) {
        if (need <= RAIN_BYTES_SSO_MAX) return true;
        if (rain_sim_fault(RAIN_SIM_OOM, "oom", "bytes_grow")) return false;
        uint64_t nc = 32ull;
        while (nc < (uint64_t)need && nc < (uint64_t)RAIN_BYTES_MAX) nc *= 2ull;
        if (nc > (uint64_t)RAIN_BYTES_MAX) nc = (uint64_t)RAIN_BYTES_MAX;
        uint8_t *p = (uint8_t *)rain_rt_malloc((size_t)nc + 1u);
        if (!p) return false;
        uint32_t old_n = (uint32_t)b->tag;
        if (old_n > 0u) rain_mem_copy(p, b->u.inl, old_n);
        p[old_n] = 0u; rain_alloc_inc();
        rain_mem_set(b, 0, sizeof(*b)); b->u.heap.ptr = p;
        b->u.heap.len = old_n; b->u.heap.cap = (uint32_t)nc;
        b->tag = RAIN_BYTES_HEAP_TAG; return true;
    }
    if (need <= b->u.heap.cap) return true;
    if (rain_sim_fault(RAIN_SIM_OOM, "oom", "bytes_grow")) return false;
    uint64_t nc = b->u.heap.cap < 32u ? 32ull : (uint64_t)b->u.heap.cap;
    while (nc < (uint64_t)need && nc < (uint64_t)RAIN_BYTES_MAX) nc *= 2ull;
    if (nc > (uint64_t)RAIN_BYTES_MAX) nc = (uint64_t)RAIN_BYTES_MAX;
    uint8_t *np = (uint8_t *)rain_rt_realloc(b->u.heap.ptr, (size_t)nc + 1u);
    if (!np) return false;
    b->u.heap.ptr = np; b->u.heap.cap = (uint32_t)nc; return true;
}
static inline bool rain_bytes_from_raw(const uint8_t *s, uint32_t n, Rain_Bytes *out) {
    rain_mem_set(out, 0, sizeof(*out));
    if (n <= RAIN_BYTES_SSO_MAX) {
        if (n > 0u) rain_mem_copy(out->u.inl, s, n);
        out->u.inl[n] = 0u; out->tag = (uint8_t)n; return true;
    }
    if (!rain_bytes_reserve(out, n)) return false;
    rain_mem_copy(out->u.heap.ptr, s, n); out->u.heap.ptr[n] = 0u;
    out->u.heap.len = n; return true;
}
static inline bool rain_clone_try_Bytes(const Rain_Bytes *s, Rain_Bytes *o) {
    if (__builtin_expect(s->tag != RAIN_BYTES_HEAP_TAG, 1)) { *o = *s; return true; }
    return rain_bytes_from_raw(s->u.heap.ptr, s->u.heap.len, o);
}
static inline RainRes_Bytes_Int rain_bytes_clone(const Rain_Bytes *s) {
    Rain_Bytes out;
    if (!rain_clone_try_Bytes(s, &out))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
static inline Rain_Bytes rain_bytes_lit(const char *s, uint32_t n) {
    Rain_Bytes b; rain_mem_set(&b, 0, sizeof(b));
    if (n <= RAIN_BYTES_SSO_MAX) {
        if (n > 0u) rain_mem_copy(b.u.inl, s, n);
        b.u.inl[n] = 0u; b.tag = (uint8_t)n; return b;
    }
    uint8_t *p = (uint8_t *)rain_rt_malloc((size_t)n + 1u);
    if (!p) rain_core_abort();
    rain_mem_copy(p, s, n); p[n] = 0u; rain_alloc_inc();
    b.u.heap.ptr = p; b.u.heap.len = n; b.u.heap.cap = n;
    b.tag = RAIN_BYTES_HEAP_TAG; return b;
}
static inline Rain_Bytes rain_clone_Bytes(const Rain_Bytes *s) {
    if (s->tag != RAIN_BYTES_HEAP_TAG) return *s;
    return rain_bytes_lit((const char *)s->u.heap.ptr, s->u.heap.len);
}
static inline int64_t rain_bytes_len(const Rain_Bytes *b) {
    return (int64_t)rain_bytes_raw_len(b);
}
static inline RainRes_Unit_Int rain_bytes_push_byte(Rain_Bytes *b, int64_t v) {
    uint32_t n = rain_bytes_raw_len(b);
    if (v < 0 || v > 255 || n >= RAIN_BYTES_MAX || !rain_bytes_reserve(b, n + 1u))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    uint8_t *p = rain_bytes_mut_ptr(b); p[n] = (uint8_t)v; p[n + 1u] = 0u;
    if (b->tag == RAIN_BYTES_HEAP_TAG) b->u.heap.len = n + 1u;
    else b->tag = (uint8_t)(n + 1u);
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Slice_Int rain_bytes_slice(const Rain_Bytes *b, int64_t s, int64_t n) {
    uint32_t bl = rain_bytes_raw_len(b);
    if (s < 0 || n < 0 || (uint64_t)s + (uint64_t)n > (uint64_t)bl)
        return (RainRes_Slice_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Slice_Int){ .is_ok = true,
        .ok = { .ptr = rain_bytes_ptr(b) + (uint32_t)s, .len = (uint32_t)n } };
}
static inline int64_t rain_slice_len(Rain_Slice s) { return (int64_t)s.len; }
static inline RainRes_Int_Int rain_slice_byte_at(Rain_Slice s, int64_t i) {
    if (i < 0 || (uint64_t)i >= (uint64_t)s.len)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)s.ptr[i] };
}
static inline bool rain_slice_eq(Rain_Slice a, Rain_Slice b) {
    if (a.len != b.len) return false;
    return a.len == 0u || rain_mem_cmp(a.ptr, b.ptr, a.len) == 0;
}
static inline void rain_drop_Res_Bytes_Int(RainRes_Bytes_Int *p) {
    if (p->is_ok) rain_drop_Bytes(&p->ok);
    rain_mem_set(p, 0, sizeof(*p));
}
static inline bool rain_clone_try_Res_Bytes_Int(const RainRes_Bytes_Int *s, RainRes_Bytes_Int *o) {
    *o = *s;
    if (s->is_ok) return rain_clone_try_Bytes(&s->ok, &o->ok);
    return true;
}
static inline RainRes_Bytes_Int rain_clone_Res_Bytes_Int(const RainRes_Bytes_Int *s) {
    RainRes_Bytes_Int o = *s;
    if (s->is_ok) o.ok = rain_clone_Bytes(&s->ok);
    return o;
}
static inline void rain_cu_drop_Res_Bytes_Int(void *p) {
    rain_drop_Res_Bytes_Int((RainRes_Bytes_Int *)p);
}

enum { RAIN_DECIMAL_MAX = 20u };
_Static_assert(sizeof("-9223372036854775808") - 1u == RAIN_DECIMAL_MAX, "signed decimal");

static inline Rain_Slice rain_u64_decimal(uint8_t digits[static RAIN_DECIMAL_MAX], uint64_t mag) {
    static const char pairs[201] =
        "00010203040506070809101112131415161718192021222324252627282930313233343536373839"
        "40414243444546474849505152535455565758596061626364656667686970717273747576777879"
        "8081828384858687888990919293949596979899";
    uint32_t start = RAIN_DECIMAL_MAX;
    while (mag >= 100ull) {
        uint64_t q = mag / 100ull;
        uint32_t r = (uint32_t)(mag - q * 100ull) * 2u;
        mag = q;
        start -= 2u;
        digits[start] = (uint8_t)pairs[r];
        digits[start + 1u] = (uint8_t)pairs[r + 1u];
    }
    if (mag >= 10ull) {
        uint32_t r = (uint32_t)mag * 2u;
        start -= 2u;
        digits[start] = (uint8_t)pairs[r];
        digits[start + 1u] = (uint8_t)pairs[r + 1u];
    } else {
        digits[--start] = (uint8_t)('0' + mag);
    }
    RAIN_CORE_ASSERT(start < RAIN_DECIMAL_MAX);
    return (Rain_Slice){ .ptr = digits + start, .len = RAIN_DECIMAL_MAX - start };
}

static inline Rain_Slice rain_decimal(uint8_t digits[static RAIN_DECIMAL_MAX], int64_t n) {
    uint64_t mag = n < 0 ? 0ull - (uint64_t)n : (uint64_t)n;
    Rain_Slice s = rain_u64_decimal(digits, mag);
    if (n < 0) {
        uint32_t off = (uint32_t)(s.ptr - digits) - 1u;
        digits[off] = '-';
        return (Rain_Slice){ .ptr = digits + off, .len = s.len + 1u };
    }
    return s;
}

static inline RainRes_Unit_Int rain_buf_append_bytes(Rain_ByteBuf *b, const Rain_Bytes *s) {
    return rain_buf_append_raw(b, rain_bytes_ptr(s), rain_bytes_raw_len(s));
}
static inline RainRes_Unit_Int rain_buf_append_int(Rain_ByteBuf *b, int64_t n) {
    uint8_t digits[RAIN_DECIMAL_MAX];
    Rain_Slice text = rain_decimal(digits, n);
    return rain_buf_append_raw(b, text.ptr, text.len);
}
static inline RainRes_Int_Int rain_bytes_byte_at(const Rain_Bytes *b, int64_t i) {
    uint32_t bl = rain_bytes_raw_len(b);
    if (i < 0 || (uint64_t)i >= (uint64_t)bl)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)rain_bytes_ptr(b)[i] };
}
static inline bool rain_bytes_eq(const Rain_Bytes *a, const Rain_Bytes *b) {
    uint32_t al = rain_bytes_raw_len(a); uint32_t bl = rain_bytes_raw_len(b);
    return al == bl && (al == 0u || rain_mem_cmp(rain_bytes_ptr(a), rain_bytes_ptr(b), al) == 0);
}
static inline RainRes_Unit_Int rain_bytes_append(Rain_Bytes *d, const Rain_Bytes *s) {
    uint32_t dl = rain_bytes_raw_len(d); uint32_t sl = rain_bytes_raw_len(s);
    if ((uint64_t)dl + (uint64_t)sl > (uint64_t)RAIN_BYTES_MAX || !rain_bytes_reserve(d, dl + sl))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    uint8_t *dp = rain_bytes_mut_ptr(d);
    if (sl > 0u) rain_mem_copy(dp + dl, rain_bytes_ptr(s), sl);
    dp[dl + sl] = 0u;
    if (d->tag == RAIN_BYTES_HEAP_TAG) d->u.heap.len = dl + sl;
    else d->tag = (uint8_t)(dl + sl);
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Unit_Int rain_bytes_append_int(Rain_Bytes *d, int64_t n) {
    uint8_t digits[RAIN_DECIMAL_MAX];
    Rain_Slice text = rain_decimal(digits, n);
    uint32_t length = rain_bytes_raw_len(d);
    if ((uint64_t)length + (uint64_t)text.len > (uint64_t)RAIN_BYTES_MAX ||
        !rain_bytes_reserve(d, length + text.len))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    uint8_t *dest = rain_bytes_mut_ptr(d);
    rain_mem_copy(dest + length, text.ptr, text.len);
    length += text.len;
    dest[length] = 0u;
    if (d->tag == RAIN_BYTES_HEAP_TAG) d->u.heap.len = length;
    else d->tag = (uint8_t)length;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Bytes_Int rain_bytes_from_slice(Rain_Slice s) {
    Rain_Bytes b;
    if (!rain_bytes_from_raw(s.ptr, s.len, &b))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = b };
}
static inline bool rain_slice_eq_bytes(Rain_Slice s, const Rain_Bytes *b) {
    uint32_t bl = rain_bytes_raw_len(b);
    return s.len == bl && (s.len == 0u || rain_mem_cmp(s.ptr, rain_bytes_ptr(b), s.len) == 0);
}
static inline RainRes_Int_Int rain_slice_find_byte(Rain_Slice s, int64_t start, int64_t ch) {
    if (start < 0 || (uint64_t)start >= (uint64_t)s.len || ch < 0 || ch > 255)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    const void *hit = rain_mem_chr(s.ptr + (uint32_t)start, (int)ch,
                                   (size_t)(s.len - (uint32_t)start));
    if (!hit) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)((const uint8_t *)hit - s.ptr) };
}
static inline RainRes_Int_Int rain_slice_first_ctrl(Rain_Slice s, int64_t start, bool allow_tab) {
    if (start < 0 || (uint64_t)start >= (uint64_t)s.len)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    const uint8_t *p = s.ptr;
    uint32_t i = (uint32_t)start;
    uint32_t n = s.len;
    while (i + 8u <= n) {
        uint64_t w = 0ull;
        rain_mem_copy(&w, p + i, 8u);
        uint64_t lt20 = (w - 0x2020202020202020ull) & ~w & 0x8080808080808080ull;
        uint64_t x7f = w ^ 0x7F7F7F7F7F7F7F7Full;
        uint64_t eq7f = (x7f - 0x0101010101010101ull) & ~x7f & 0x8080808080808080ull;
        uint64_t hit = lt20 | eq7f;
        if (hit == 0ull) {
            i += 8u;
            continue;
        }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        i += (uint32_t)__builtin_ctzll(hit) >> 3u;
        uint8_t b = p[i];
        if ((b < 32u && !(allow_tab && b == 9u)) || b == 127u)
            return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)i };
        i += 1u;
#else
        uint32_t end = i + 8u;
        while (i < end) {
            uint8_t b = p[i];
            if ((b < 32u && !(allow_tab && b == 9u)) || b == 127u)
                return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)i };
            i += 1u;
        }
#endif
    }
    while (i < n) {
        uint8_t b = p[i];
        if ((b < 32u && !(allow_tab && b == 9u)) || b == 127u)
            return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)i };
        i += 1u;
    }
    return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
}
static inline RainRes_Int_Int rain_slice_parse_int(Rain_Slice s) {
    if (s.len == 0u) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    uint32_t i = 0u; bool neg = false;
    if (s.ptr[0] == '-') { neg = true; i = 1u; }
    if (i >= s.len) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    int64_t acc = 0;
    for (; i < s.len; i++) {
        uint8_t c = s.ptr[i];
        if (c < '0' || c > '9') return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
        int64_t d = (int64_t)(c - '0');
        if (rain_i64_mul_ovf(acc, 10LL, &acc) ||
            __builtin_add_overflow(acc, neg ? -d : d, &acc))
            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    }
    return (RainRes_Int_Int){ .is_ok = true, .ok = acc };
}
static inline RainRes_u64_Int rain_slice_parse_u64(Rain_Slice s) {
    if (s.len == 0u) return (RainRes_u64_Int){ .is_ok = false, .err = 1 };
    uint64_t acc = 0ull;
    for (uint32_t i = 0u; i < s.len; i++) {
        uint8_t c = s.ptr[i];
        if (c < '0' || c > '9') return (RainRes_u64_Int){ .is_ok = false, .err = 1 };
        uint64_t d = (uint64_t)(c - '0');
        if (rain_u64_mul_ovf(acc, 10ull, &acc) ||
            __builtin_add_overflow(acc, d, &acc))
            return (RainRes_u64_Int){ .is_ok = false, .err = 2 };
    }
    return (RainRes_u64_Int){ .is_ok = true, .ok = acc };
}
static inline uint64_t rain_mix_u64(uint64_t z) {
    z += 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
static inline uint64_t rain_wymix(uint64_t a, uint64_t b) {
#if defined(__SIZEOF_INT128__) && !defined(__wasm__)
    __uint128_t p = (__uint128_t)a * (__uint128_t)b;
    return (uint64_t)p ^ (uint64_t)(p >> 64);
#else
    return rain_mix_u64(a ^ b);
#endif
}
static inline uint64_t rain_load_u64(const uint8_t *p) {
    uint64_t v = 0ull; rain_mem_copy(&v, p, 8u); return v;
}
static inline uint32_t rain_load_u32(const uint8_t *p) {
    uint32_t v = 0u; rain_mem_copy(&v, p, 4u); return v;
}
static inline uint64_t rain_hash_bytes_keyed(const uint8_t *p, uint32_t n, uint64_t seed) {
    const uint64_t k0 = 0xa0761d6478bd642full;
    const uint64_t k1 = 0xe7037ed1a0b428dbull;
    const uint64_t k2 = 0x8ebc6af09c88c6e3ull;
    uint64_t s = seed ^ rain_wymix(seed ^ k0, k1);
    uint64_t a = 0ull, b = 0ull;
    if (n <= 16u) {
        if (n >= 4u) {
            uint32_t m = (n >> 3u) << 2u;
            a = ((uint64_t)rain_load_u32(p) << 32u) | (uint64_t)rain_load_u32(p + m);
            b = ((uint64_t)rain_load_u32(p + n - 4u) << 32u) |
                (uint64_t)rain_load_u32(p + n - 4u - m);
        } else if (n > 0u) {
            a = ((uint64_t)p[0] << 16u) | ((uint64_t)p[n >> 1u] << 8u) | (uint64_t)p[n - 1u];
        }
    } else {
        uint32_t rem = n;
        const uint8_t *q = p;
        while (rem > 16u) {
            s = rain_wymix(rain_load_u64(q) ^ k1, rain_load_u64(q + 8u) ^ s);
            q += 16u; rem -= 16u;
        }
        a = rain_load_u64(p + n - 16u);
        b = rain_load_u64(p + n - 8u);
    }
    return rain_wymix(k1 ^ (uint64_t)n, rain_wymix(a ^ k1, b ^ s) ^ k2);
}
static inline int64_t rain_hash_raw_bytes(const uint8_t *p, uint32_t n) {
    return (int64_t)rain_hash_bytes_keyed(p, n, 0x5241494e563039ull);
}
static inline int64_t rain_cmp_raw_bytes(const uint8_t *a, uint32_t an,
                                         const uint8_t *b, uint32_t bn) {
    uint32_t mn = an < bn ? an : bn;
    if (mn > 0u) { int c = rain_mem_cmp(a, b, mn); if (c != 0) return c < 0 ? -1LL : 1LL; }
    return an < bn ? -1LL : (an > bn ? 1LL : 0LL);
}

static inline bool rain___trait_Eq_Int_eq(const int64_t *a, const int64_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_Bool_eq(const bool *a, const bool *b) { return *a == *b; }
static inline bool rain___trait_Eq_Bytes_eq(const Rain_Bytes *a, const Rain_Bytes *b) {
    uint32_t al = rain_bytes_raw_len(a); uint32_t bl = rain_bytes_raw_len(b);
    return al == bl && (al == 0u || rain_mem_cmp(rain_bytes_ptr(a), rain_bytes_ptr(b), al) == 0);
}
static inline bool rain___trait_Eq_Slice_eq(const Rain_Slice *a, const Rain_Slice *b) {
    return a->len == b->len && (a->len == 0u || rain_mem_cmp(a->ptr, b->ptr, a->len) == 0);
}
static inline int64_t rain___trait_Hash_Int_hash(const int64_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(*x));
}
static inline int64_t rain___trait_Hash_Bool_hash(const bool *x) {
    return (int64_t)rain_mix_u64(*x ? 1ull : 0ull);
}
static inline int64_t rain___trait_Hash_Bytes_hash(const Rain_Bytes *x) {
    return rain_hash_raw_bytes(rain_bytes_ptr(x), rain_bytes_raw_len(x));
}
static inline int64_t rain___trait_Hash_Slice_hash(const Rain_Slice *x) {
    return rain_hash_raw_bytes(x->ptr, x->len);
}
static inline int64_t rain___trait_Ord_Int_cmp(const int64_t *a, const int64_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_Bool_cmp(const bool *a, const bool *b) {
    return ((int64_t)*a) - ((int64_t)*b);
}
static inline int64_t rain___trait_Ord_Bytes_cmp(const Rain_Bytes *a, const Rain_Bytes *b) {
    return rain_cmp_raw_bytes(rain_bytes_ptr(a), rain_bytes_raw_len(a),
                              rain_bytes_ptr(b), rain_bytes_raw_len(b));
}
static inline int64_t rain___trait_Ord_Slice_cmp(const Rain_Slice *a, const Rain_Slice *b) {
    return rain_cmp_raw_bytes(a->ptr, a->len, b->ptr, b->len);
}
static inline bool rain___trait_Eq_Float64_eq(const double *a, const double *b) {
    return rain_float64_order_key(*a) == rain_float64_order_key(*b);
}
static inline int64_t rain___trait_Hash_Float64_hash(const double *x) {
    return (int64_t)rain_mix_u64(rain_float64_order_key(*x));
}
static inline int64_t rain___trait_Ord_Float64_cmp(const double *a, const double *b) {
    uint64_t ka = rain_float64_order_key(*a);
    uint64_t kb = rain_float64_order_key(*b);
    return ka < kb ? -1LL : (ka > kb ? 1LL : 0LL);
}
static inline bool rain___trait_Eq_f32_eq(const float *a, const float *b) {
    return rain_f32_order_key(*a) == rain_f32_order_key(*b);
}
static inline int64_t rain___trait_Hash_f32_hash(const float *x) {
    return (int64_t)rain_mix_u64((uint64_t)rain_f32_order_key(*x));
}
static inline int64_t rain___trait_Ord_f32_cmp(const float *a, const float *b) {
    uint32_t ka = rain_f32_order_key(*a);
    uint32_t kb = rain_f32_order_key(*b);
    return ka < kb ? -1LL : (ka > kb ? 1LL : 0LL);
}
static inline bool rain___trait_Eq_u8_eq(const uint8_t *a, const uint8_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_u16_eq(const uint16_t *a, const uint16_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_u32_eq(const uint32_t *a, const uint32_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_u64_eq(const uint64_t *a, const uint64_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_i8_eq(const int8_t *a, const int8_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_i16_eq(const int16_t *a, const int16_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_i32_eq(const int32_t *a, const int32_t *b) { return *a == *b; }
static inline int64_t rain___trait_Hash_u8_hash(const uint8_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(*x));
}
static inline int64_t rain___trait_Hash_u16_hash(const uint16_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(*x));
}
static inline int64_t rain___trait_Hash_u32_hash(const uint32_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(*x));
}
static inline int64_t rain___trait_Hash_u64_hash(const uint64_t *x) {
    return (int64_t)rain_mix_u64(*x);
}
static inline int64_t rain___trait_Hash_i8_hash(const int8_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(int64_t)(*x));
}
static inline int64_t rain___trait_Hash_i16_hash(const int16_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(int64_t)(*x));
}
static inline int64_t rain___trait_Hash_i32_hash(const int32_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(int64_t)(*x));
}
static inline int64_t rain___trait_Ord_u8_cmp(const uint8_t *a, const uint8_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_u16_cmp(const uint16_t *a, const uint16_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_u32_cmp(const uint32_t *a, const uint32_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_u64_cmp(const uint64_t *a, const uint64_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_i8_cmp(const int8_t *a, const int8_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_i16_cmp(const int16_t *a, const int16_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_i32_cmp(const int32_t *a, const int32_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline bool rain___trait_Eq_ExternPtr_eq(const Rain_ExternPtr *a,
                                                const Rain_ExternPtr *b) {
    return (uintptr_t)*a == (uintptr_t)*b;
}
static inline int64_t rain___trait_Hash_ExternPtr_hash(const Rain_ExternPtr *x) {
    return (int64_t)rain_mix_u64((uint64_t)(uintptr_t)*x);
}

static inline uint32_t rain_map_round_cap(int64_t cap) {
    if (cap < 0 || cap > (int64_t)RAIN_MAP_MAX_LEN) return 0u;
    uint64_t want = cap <= 4 ? 8ull : (uint64_t)cap;
    uint64_t c = 8ull;
    while (c < want && c < (uint64_t)RAIN_MAP_MAX_CAP) c <<= 1u;
    if (want * 8ull > c * 7ull && c < (uint64_t)RAIN_MAP_MAX_CAP) c <<= 1u;
    return (uint32_t)c;
}
enum { RAIN_SWISS_EMPTY = 0x80u, RAIN_SWISS_DEL = 0xFEu };
#define RAIN_SWISS_NONE 0xFFFFFFFFu
typedef struct { uint32_t h1; uint32_t slot; } RainSwissMeta;
static inline uint64_t rain_swiss_load8(const uint8_t *p) {
    uint64_t w = 0ull;
    rain_mem_copy(&w, p, 8u);
    return w;
}
static inline uint64_t rain_swar_match(uint64_t w, uint8_t tag) {
    uint64_t x = w ^ (0x0101010101010101ull * (uint64_t)tag);
    return (x - 0x0101010101010101ull) & ~x & 0x8080808080808080ull;
}
static inline uint64_t rain_swar_empty(uint64_t w) {
    return w & ~(w << 1u) & 0x8080808080808080ull;
}
static inline uint64_t rain_swar_free(uint64_t w) {
    return w & 0x8080808080808080ull;
}
static inline void rain_swiss_ctrl_set(uint8_t *ctrl, uint32_t cap, uint32_t slot, uint8_t tag) {
    ctrl[slot] = tag;
    if (slot < 8u) ctrl[cap + slot] = tag;
}
static inline uint8_t *rain_swiss_alloc_table(uint32_t cap, uint32_t **idx_out) {
    uint64_t bytes = (uint64_t)cap * 5ull + 8ull;
    if (cap < 8u || bytes > (uint64_t)SIZE_MAX) return NULL;
    uint8_t *ctrl = (uint8_t *)rain_rt_malloc((size_t)bytes);
    if (!ctrl) return NULL;
    rain_mem_set(ctrl, RAIN_SWISS_EMPTY, (size_t)cap + 8u);
    *idx_out = (uint32_t *)(void *)(ctrl + (size_t)cap + 8u);
    return ctrl;
}
static inline uint16_t rain_rd_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8u));
}
static inline uint16_t rain_rd_u16_be(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8u) | (uint16_t)p[1]);
}
static inline uint32_t rain_rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) |
           ((uint32_t)p[2] << 16u) | ((uint32_t)p[3] << 24u);
}
static inline uint32_t rain_rd_u32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
           ((uint32_t)p[2] << 8u) | (uint32_t)p[3];
}
static inline uint64_t rain_rd_u64_le(const uint8_t *p) {
    return (uint64_t)rain_rd_u32_le(p) | ((uint64_t)rain_rd_u32_le(p + 4u) << 32u);
}
static inline uint64_t rain_rd_u64_be(const uint8_t *p) {
    return ((uint64_t)rain_rd_u32_be(p) << 32u) | (uint64_t)rain_rd_u32_be(p + 4u);
}
static inline void rain_wr_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8u);
}
static inline void rain_wr_u16_be(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8u); p[1] = (uint8_t)v;
}
static inline void rain_wr_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8u);
    p[2] = (uint8_t)(v >> 16u); p[3] = (uint8_t)(v >> 24u);
}
static inline void rain_wr_u32_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24u); p[1] = (uint8_t)(v >> 16u);
    p[2] = (uint8_t)(v >> 8u); p[3] = (uint8_t)v;
}
static inline void rain_wr_u64_le(uint8_t *p, uint64_t v) {
    rain_wr_u32_le(p, (uint32_t)v);
    rain_wr_u32_le(p + 4u, (uint32_t)(v >> 32u));
}
static inline void rain_wr_u64_be(uint8_t *p, uint64_t v) {
    rain_wr_u32_be(p, (uint32_t)(v >> 32u));
    rain_wr_u32_be(p + 4u, (uint32_t)v);
}
static inline float rain_rd_f32_le(const uint8_t *p) {
    uint32_t b = rain_rd_u32_le(p); float f = 0.0f;
    rain_mem_copy(&f, &b, 4u); return rain_f32_canon(f);
}
static inline float rain_rd_f32_be(const uint8_t *p) {
    uint32_t b = rain_rd_u32_be(p); float f = 0.0f;
    rain_mem_copy(&f, &b, 4u); return rain_f32_canon(f);
}
static inline double rain_rd_f64_le(const uint8_t *p) {
    uint64_t b = rain_rd_u64_le(p); double d = 0.0;
    rain_mem_copy(&d, &b, 8u); return rain_float_canon(d);
}
static inline double rain_rd_f64_be(const uint8_t *p) {
    uint64_t b = rain_rd_u64_be(p); double d = 0.0;
    rain_mem_copy(&d, &b, 8u); return rain_float_canon(d);
}
static inline void rain_wr_f32_le(uint8_t *p, float v) {
    uint32_t b = 0x7fc00000u;
    if (!__builtin_isnan(v)) rain_mem_copy(&b, &v, 4u);
    rain_wr_u32_le(p, b);
}
static inline void rain_wr_f32_be(uint8_t *p, float v) {
    uint32_t b = 0x7fc00000u;
    if (!__builtin_isnan(v)) rain_mem_copy(&b, &v, 4u);
    rain_wr_u32_be(p, b);
}
static inline void rain_wr_f64_le(uint8_t *p, double v) {
    double c = rain_float_canon(v); uint64_t b = 0ull; rain_mem_copy(&b, &c, 8u);
    rain_wr_u64_le(p, b);
}
static inline void rain_wr_f64_be(uint8_t *p, double v) {
    double c = rain_float_canon(v); uint64_t b = 0ull; rain_mem_copy(&b, &c, 8u);
    rain_wr_u64_be(p, b);
}

enum { RAIN_UDP_PAYLOAD_MAX = 65507u };

static inline RainRes_List_Bytes_Int rain_list_new_Bytes(int64_t cap) {
    if (cap <= 0 || cap > (int64_t)RAIN_LIST_MAX)
        return (RainRes_List_Bytes_Int){ .is_ok = false, .err = 1 };
    if ((uint64_t)cap > SIZE_MAX / sizeof(Rain_Bytes) ||
        rain_sim_fault(RAIN_SIM_OOM, "oom", "list_new"))
        return (RainRes_List_Bytes_Int){ .is_ok = false, .err = 2 };
    Rain_Bytes *p = (Rain_Bytes *)rain_rt_malloc((size_t)cap * sizeof(Rain_Bytes));
    if (!p) return (RainRes_List_Bytes_Int){ .is_ok = false, .err = 2 };
    rain_alloc_inc();
    return (RainRes_List_Bytes_Int){ .is_ok = true,
        .ok = { .items = p, .len = 0u, .cap = (uint32_t)cap } };
}
static inline int rain_list_free_Bytes(Rain_List_Bytes xs) {
    if (xs.items) { for (uint32_t i = 0u; i < xs.len; i++) rain_drop_Bytes(&xs.items[i]); }
    if (xs.items) rain_alloc_dec();
    rain_rt_free(xs.items); return 0;
}
static inline void rain_drop_List_Bytes(Rain_List_Bytes *p) {
    (void)rain_list_free_Bytes(*p);
    rain_mem_set(p, 0, sizeof(*p));
}
static inline void rain_cu_drop_List_Bytes(void *p) {
    rain_drop_List_Bytes((Rain_List_Bytes *)p);
}
static inline void rain_drop_Res_List_Bytes_Int(RainRes_List_Bytes_Int *p) {
    if (p->is_ok) rain_drop_List_Bytes(&p->ok);
    rain_mem_set(p, 0, sizeof(*p));
}
static inline void rain_cu_drop_Res_List_Bytes_Int(void *p) {
    rain_drop_Res_List_Bytes_Int((RainRes_List_Bytes_Int *)p);
}
static inline bool rain_clone_try_List_Bytes(const Rain_List_Bytes *s, Rain_List_Bytes *o) {
    uint32_t cap = s->len > 0u ? s->len : (s->cap > 0u ? s->cap : 4u);
    RainRes_List_Bytes_Int r = rain_list_new_Bytes((int64_t)cap);
    if (!r.is_ok) { rain_mem_set(o, 0, sizeof(*o)); return false; }
    for (uint32_t i = 0u; i < s->len; i++) {
        if (!rain_clone_try_Bytes(&s->items[i], &r.ok.items[i])) {
            r.ok.len = i;
            rain_drop_List_Bytes(&r.ok);
            rain_mem_set(o, 0, sizeof(*o));
            return false;
        }
    }
    r.ok.len = s->len;
    *o = r.ok;
    return true;
}
static inline bool rain_clone_try_Res_List_Bytes_Int(const RainRes_List_Bytes_Int *s,
                                                     RainRes_List_Bytes_Int *o) {
    *o = *s;
    if (s->is_ok) return rain_clone_try_List_Bytes(&s->ok, &o->ok);
    return true;
}
static inline int64_t rain_list_len_Bytes(const Rain_List_Bytes *xs) {
    return (int64_t)xs->len;
}
static inline int64_t rain_list_cap_Bytes(const Rain_List_Bytes *xs) {
    return (int64_t)xs->cap;
}
static inline int rain_list_clear_Bytes(Rain_List_Bytes *xs) {
    for (uint32_t i = 0u; i < xs->len; i++) rain_drop_Bytes(&xs->items[i]);
    xs->len = 0u; return 0;
}
static inline bool rain_list_grow_Bytes(Rain_List_Bytes *xs) {
    uint64_t nc = xs->cap == 0u ? 8ull : (uint64_t)xs->cap * 2ull;
    if (nc > (uint64_t)RAIN_LIST_MAX) nc = (uint64_t)RAIN_LIST_MAX;
    if ((uint64_t)xs->len >= nc || nc > SIZE_MAX / sizeof(Rain_Bytes) ||
        rain_sim_fault(RAIN_SIM_OOM, "oom", "list_grow")) {
        return false;
    }
    bool was_null = (xs->items == NULL);
    Rain_Bytes *np = (Rain_Bytes *)rain_rt_realloc(xs->items,
                                                   (size_t)nc * sizeof(Rain_Bytes));
    if (!np) return false;
    if (was_null) rain_alloc_inc();
    xs->items = np; xs->cap = (uint32_t)nc;
    return true;
}
static inline RainRes_Int_Int rain_list_push_Bytes(Rain_List_Bytes *xs, Rain_Bytes v) {
    if (xs->len >= xs->cap && !rain_list_grow_Bytes(xs)) {
        rain_drop_Bytes(&v);
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    }
    uint32_t idx = xs->len++; xs->items[idx] = v;
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)idx };
}
static inline RainRes_Unit_Int rain_list_swap_Bytes(Rain_List_Bytes *xs, int64_t i, int64_t j) {
    if ((uint64_t)i >= xs->len || (uint64_t)j >= xs->len)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    Rain_Bytes tmp = xs->items[i]; xs->items[i] = xs->items[j]; xs->items[j] = tmp;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Unit_Int rain_list_swap_u_Bytes(Rain_List_Bytes *xs, int64_t i, int64_t j) {
    Rain_Bytes tmp = xs->items[i]; xs->items[i] = xs->items[j]; xs->items[j] = tmp;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline void rain_list_cswap_u_Bytes(Rain_List_Bytes *xs, int64_t i, int64_t j, bool cond) {
    Rain_Bytes a = xs->items[i]; Rain_Bytes b = xs->items[j];
    xs->items[i] = cond ? b : a; xs->items[j] = cond ? a : b;
}
static inline RainRes_Bytes_Int rain_list_get_Bytes(const Rain_List_Bytes *xs, int64_t i) {
    if (i < 0 || (uint64_t)i >= (uint64_t)xs->len)
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    Rain_Bytes out; if (!rain_clone_try_Bytes(&xs->items[i], &out))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
static inline RainRes_Unit_Int rain_list_set_Bytes(Rain_List_Bytes *xs, int64_t i, Rain_Bytes v) {
    if (i < 0 || (uint64_t)i >= (uint64_t)xs->len) {
        rain_drop_Bytes(&v);
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    }
    rain_drop_Bytes(&xs->items[i]);
    xs->items[i] = v;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Bytes_Int rain_list_pop_Bytes(Rain_List_Bytes *xs) {
    if (xs->len == 0u)
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    xs->len -= 1u;
    Rain_Bytes out = xs->items[xs->len];
    rain_mem_set(&xs->items[xs->len], 0, sizeof(out));
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}

static inline bool rain_buf_into_bytes(Rain_ByteBuf *b, Rain_Bytes *out) {
    rain_mem_set(out, 0, sizeof(*out));
    if (b->len <= RAIN_BYTES_SSO_MAX) {
        if (b->len > 0u) rain_mem_copy(out->u.inl, b->data, b->len);
        out->u.inl[b->len] = 0u;
        out->tag = (uint8_t)b->len;
        rain_drop_ByteBuf(b);
        return true;
    }
    if (b->cap <= b->len) {
        if (!rain_buf_grow(b, 1u)) {
            rain_drop_ByteBuf(b);
            return false;
        }
    }
    b->data[b->len] = 0u;
    out->u.heap.ptr = b->data;
    out->u.heap.len = b->len;
    out->u.heap.cap = b->cap - 1u;
    out->tag = RAIN_BYTES_HEAP_TAG;
    b->data = NULL;
    b->len = 0u;
    b->cap = 0u;
    return true;
}

enum {
    RAIN_JERR_OK = 0u,
    RAIN_JERR_EOF = 1u,
    RAIN_JERR_SYNTAX = 2u,
    RAIN_JERR_UNICODE = 3u,
    RAIN_JERR_NUMBER = 4u,
    RAIN_JERR_DEPTH = 5u,
    RAIN_JERR_NOT_FOUND = 6u,
    RAIN_JERR_BOUNDS = 7u,
    RAIN_JERR_TYPE = 8u,
    RAIN_JERR_OOM = 9u
};

typedef struct {
    const uint8_t *p;
    uint32_t len;
    uint32_t pos;
    uint32_t depth;
} RainJsonCur;

typedef struct {
    uint64_t hash;
    const uint8_t *ptr;
    uint32_t len;
    bool owned;
    Rain_Bytes esc;
} RainJsonKeyEntry;

typedef struct {
    RainJsonKeyEntry *heap;
    RainJsonKeyEntry inl[4];
    uint32_t count;
    uint32_t cap;
} RainJsonKeySet;

static inline bool rain_jcur_is_val_start(uint8_t ch) {
    return ch == (uint8_t)'{' || ch == (uint8_t)'[' || ch == (uint8_t)'"' ||
           ch == (uint8_t)'t' || ch == (uint8_t)'f' || ch == (uint8_t)'n' ||
           ch == (uint8_t)'-' || (ch >= (uint8_t)'0' && ch <= (uint8_t)'9');
}

static inline void rain_jcur_skip_ws(RainJsonCur *c) {
    while (c->pos < c->len) {
        uint8_t ch = c->p[c->pos];
        if (ch == (uint8_t)' ' || ch == (uint8_t)'\t' ||
            ch == (uint8_t)'\n' || ch == (uint8_t)'\r') {
            c->pos += 1u;
        } else {
            break;
        }
    }
}

static inline bool rain_jcur_expect(RainJsonCur *c, uint8_t ch, uint32_t *err) {
    rain_jcur_skip_ws(c);
    if (c->pos >= c->len) { *err = RAIN_JERR_EOF; return false; }
    if (c->p[c->pos] != ch) { *err = RAIN_JERR_SYNTAX; return false; }
    c->pos += 1u;
    return true;
}

static inline bool rain_jcur_open(RainJsonCur *c, uint8_t ch, uint32_t *err) {
    if (c->depth >= 64u) { *err = RAIN_JERR_DEPTH; return false; }
    rain_jcur_skip_ws(c);
    if (c->pos >= c->len) { *err = RAIN_JERR_EOF; return false; }
    uint8_t got = c->p[c->pos];
    if (got != ch) {
        *err = rain_jcur_is_val_start(got) ? RAIN_JERR_TYPE : RAIN_JERR_SYNTAX;
        return false;
    }
    c->pos += 1u;
    c->depth += 1u;
    return true;
}

static inline int32_t rain_jcur_next_elem(RainJsonCur *c, uint8_t close_ch, bool first,
                                          uint32_t *err) {
    rain_jcur_skip_ws(c);
    if (c->pos >= c->len) { *err = RAIN_JERR_EOF; return -1; }
    uint8_t ch = c->p[c->pos];
    if (first) {
        if (ch == close_ch) { c->pos += 1u; c->depth -= 1u; return 0; }
        return 1;
    }
    if (ch == (uint8_t)',') { c->pos += 1u; return 1; }
    if (ch == close_ch) { c->pos += 1u; c->depth -= 1u; return 0; }
    *err = RAIN_JERR_SYNTAX;
    return -1;
}

bool rain_jcur_read_key_slow(RainJsonCur *c, uint32_t start, Rain_Slice *raw_out,
                             Rain_Bytes *esc_out, bool *is_esc, uint32_t *err);
bool rain_jcur_read_i64_slow(RainJsonCur *c, int64_t *out, uint32_t *err);
bool rain_jcur_read_u64(RainJsonCur *c, uint64_t *out, uint32_t *err);
bool rain_jcur_read_f64(RainJsonCur *c, double *out, uint32_t *err);
bool rain_jcur_read_f32(RainJsonCur *c, float *out, uint32_t *err);
void rain_jkset_init(RainJsonKeySet *ks);
void rain_jkset_free(RainJsonKeySet *ks);
bool rain_jkset_insert(RainJsonKeySet *ks, Rain_Slice raw, Rain_Bytes esc, bool is_esc,
                       uint32_t *err);
bool rain_jcur_skip_value(RainJsonCur *c, uint32_t *err);
uint32_t rain_jenc_write_bytes_slow(Rain_ByteBuf *out, const uint8_t *p, uint32_t n);

static inline uint64_t rain_json_swar_special(uint64_t w) {
    uint64_t hi = w & 0x8080808080808080ull;
    uint64_t lt20 = (w - 0x2020202020202020ull) & ~w & 0x8080808080808080ull;
    uint64_t xq = w ^ 0x2222222222222222ull;
    uint64_t eqq = (xq - 0x0101010101010101ull) & ~xq & 0x8080808080808080ull;
    uint64_t xb = w ^ 0x5C5C5C5C5C5C5C5Cull;
    uint64_t eqb = (xb - 0x0101010101010101ull) & ~xb & 0x8080808080808080ull;
    return hi | lt20 | eqq | eqb;
}

static inline bool rain_jcur_read_key(RainJsonCur *c, Rain_Slice *raw_out, Rain_Bytes *esc_out,
                                      bool *is_esc, uint32_t *err) {
    rain_jcur_skip_ws(c);
    if (__builtin_expect(c->pos >= c->len, 0)) { *err = RAIN_JERR_EOF; return false; }
    uint8_t ch0 = c->p[c->pos];
    if (__builtin_expect(ch0 != (uint8_t)'"', 0)) {
        *err = rain_jcur_is_val_start(ch0) ? RAIN_JERR_TYPE : RAIN_JERR_SYNTAX;
        return false;
    }
    uint32_t pos = c->pos + 1u;
    uint32_t start = pos;
    const uint8_t *p = c->p;
    uint32_t len = c->len;
    while (pos + 8u <= len) {
        uint64_t w = 0ull;
        rain_mem_copy(&w, p + pos, 8u);
        uint64_t hit = rain_json_swar_special(w);
        if (hit == 0ull) { pos += 8u; continue; }
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
        pos += (uint32_t)__builtin_ctzll(hit) >> 3u;
#endif
        break;
    }
    while (pos < len) {
        uint8_t ch = p[pos];
        if (ch == (uint8_t)'"') {
            c->pos = pos + 1u;
            *is_esc = false;
            raw_out->ptr = p + start;
            raw_out->len = pos - start;
            return true;
        }
        if (__builtin_expect(ch == (uint8_t)'\\' || ch < 0x20u || ch >= 0x80u, 0)) {
            c->pos = pos;
            return rain_jcur_read_key_slow(c, start, raw_out, esc_out, is_esc, err);
        }
        pos += 1u;
    }
    c->pos = pos;
    *err = RAIN_JERR_EOF;
    return false;
}

static inline bool rain_jcur_read_obj_key(RainJsonCur *c, Rain_Slice *raw_out,
                                          Rain_Bytes *esc_out, bool *is_esc, uint32_t *err) {
    if (!rain_jcur_read_key(c, raw_out, esc_out, is_esc, err)) {
        if (*err == RAIN_JERR_TYPE) *err = RAIN_JERR_SYNTAX;
        return false;
    }
    return true;
}

static inline bool rain_jcur_read_bytes(RainJsonCur *c, Rain_Bytes *out, uint32_t *err) {
    Rain_Slice raw = { NULL, 0u };
    Rain_Bytes esc;
    bool is_esc = false;
    if (!rain_jcur_read_key(c, &raw, &esc, &is_esc, err)) return false;
    if (is_esc) { *out = esc; return true; }
    if (!rain_bytes_from_raw(raw.ptr, raw.len, out)) { *err = RAIN_JERR_OOM; return false; }
    return true;
}

static inline bool rain_jcur_read_obj_key_bytes(RainJsonCur *c, Rain_Bytes *out, uint32_t *err) {
    if (!rain_jcur_read_bytes(c, out, err)) {
        if (*err == RAIN_JERR_TYPE) *err = RAIN_JERR_SYNTAX;
        return false;
    }
    return true;
}

static inline bool rain_jcur_read_bool(RainJsonCur *c, bool *out, uint32_t *err) {
    rain_jcur_skip_ws(c);
    if (__builtin_expect(c->pos >= c->len, 0)) { *err = RAIN_JERR_EOF; return false; }
    uint8_t ch = c->p[c->pos];
    if (ch == (uint8_t)'t') {
        if (c->pos + 4u > c->len) { *err = RAIN_JERR_EOF; return false; }
        if (rain_mem_cmp(c->p + c->pos, "true", 4u) != 0) {
            *err = RAIN_JERR_SYNTAX; return false;
        }
        c->pos += 4u; *out = true; return true;
    }
    if (ch == (uint8_t)'f') {
        if (c->pos + 5u > c->len) { *err = RAIN_JERR_EOF; return false; }
        if (rain_mem_cmp(c->p + c->pos, "false", 5u) != 0) {
            *err = RAIN_JERR_SYNTAX; return false;
        }
        c->pos += 5u; *out = false; return true;
    }
    *err = rain_jcur_is_val_start(ch) ? RAIN_JERR_TYPE : RAIN_JERR_SYNTAX;
    return false;
}

static inline bool rain_jcur_read_i64(RainJsonCur *c, int64_t *out, uint32_t *err) {
    rain_jcur_skip_ws(c);
    uint32_t pos = c->pos;
    uint32_t len = c->len;
    if (__builtin_expect(pos >= len, 0)) { *err = RAIN_JERR_EOF; return false; }
    const uint8_t *p = c->p;
    uint32_t saved = pos;
    bool neg = false;
    if (p[pos] == (uint8_t)'-') { neg = true; pos += 1u; }
    if (__builtin_expect(pos >= len, 0)) {
        c->pos = saved; return rain_jcur_read_i64_slow(c, out, err);
    }
    uint8_t d0 = p[pos];
    if (__builtin_expect((uint8_t)(d0 - (uint8_t)'0') > 9u, 0)) {
        c->pos = saved; return rain_jcur_read_i64_slow(c, out, err);
    }
    uint64_t acc = (uint64_t)(d0 - (uint8_t)'0');
    pos += 1u;
    if (d0 == (uint8_t)'0') {
        if (__builtin_expect(pos < len && (uint8_t)(p[pos] - (uint8_t)'0') <= 9u, 0)) {
            *err = RAIN_JERR_NUMBER; return false;
        }
    } else {
        uint32_t fast_end = (len - pos > 17u) ? (pos + 17u) : len;
        while (pos < fast_end) {
            uint8_t d = (uint8_t)(p[pos] - (uint8_t)'0');
            if (d > 9u) break;
            acc = acc * 10ull + (uint64_t)d;
            pos += 1u;
        }
        if (__builtin_expect(pos < len && (uint8_t)(p[pos] - (uint8_t)'0') <= 9u, 0)) {
            uint64_t last_d = neg ? 8ull : 7ull;
            while (pos < len) {
                uint8_t d = (uint8_t)(p[pos] - (uint8_t)'0');
                if (d > 9u) break;
                if (acc > 922337203685477580ull ||
                    (acc == 922337203685477580ull && (uint64_t)d > last_d)) {
                    c->pos = saved; return rain_jcur_read_i64_slow(c, out, err);
                }
                acc = acc * 10ull + (uint64_t)d;
                pos += 1u;
            }
        }
    }
    if (__builtin_expect(pos < len &&
                         (p[pos] == (uint8_t)'.' || p[pos] == (uint8_t)'e' ||
                          p[pos] == (uint8_t)'E'), 0)) {
        c->pos = saved; return rain_jcur_read_i64_slow(c, out, err);
    }
    c->pos = pos;
    *out = neg ? (acc == 9223372036854775808ull ? INT64_MIN : -(int64_t)acc) : (int64_t)acc;
    return true;
}

static inline uint32_t rain_jenc_write_bytes(Rain_ByteBuf *out, const Rain_Bytes *s) {
    const uint8_t *p = rain_bytes_ptr(s);
    uint32_t n = rain_bytes_raw_len(s);
    uint32_t i = 0u;
    while (i + 8u <= n) {
        uint64_t w = 0ull;
        rain_mem_copy(&w, p + i, 8u);
        if (__builtin_expect(rain_json_swar_special(w) != 0ull, 0)) {
            return rain_jenc_write_bytes_slow(out, p, n);
        }
        i += 8u;
    }
    for (; i < n; i++) {
        uint8_t ch = p[i];
        if (__builtin_expect(ch < 0x20u || ch >= 0x80u ||
                             ch == (uint8_t)'"' || ch == (uint8_t)'\\', 0)) {
            return rain_jenc_write_bytes_slow(out, p, n);
        }
    }
    if (__builtin_expect(out->cap - out->len < n + 2u, 0)) {
        if (!rain_buf_grow(out, n + 2u)) return RAIN_JERR_OOM;
    }
    uint8_t *dst = out->data + out->len;
    dst[0] = (uint8_t)'"';
    if (n > 0u) rain_mem_copy(dst + 1u, p, n);
    dst[n + 1u] = (uint8_t)'"';
    out->len += n + 2u;
    return RAIN_JERR_OK;
}

#endif
