#include "rain_rt_core.h"

Rain_CoreHooks g_rain_core_hooks;

typedef struct {
    size_t size;
    size_t magic;
} Rain_BumpHdr;
_Static_assert(sizeof(Rain_BumpHdr) == 16u || sizeof(Rain_BumpHdr) == 8u, "bump header size");

enum { RAIN_BUMP_ALIGN = 16u };
#define RAIN_BUMP_MAGIC ((size_t)0x5241494e42554d50ull)

static uint8_t *g_rain_bump_base;
static size_t g_rain_bump_cap;
static size_t g_rain_bump_off;
static uint8_t *g_rain_bump_last;

static size_t rain_align16(size_t n) {
    size_t mask = (size_t)RAIN_BUMP_ALIGN - 1u;
    if (n > SIZE_MAX - mask) return 0u;
    return (n + mask) & ~mask;
}

static size_t rain_bump_hdr_span(void) {
    return sizeof(Rain_BumpHdr) <= 16u ? 16u : rain_align16(sizeof(Rain_BumpHdr));
}

void rain_core_set_hooks(const Rain_CoreHooks *hooks) {
    if (hooks == NULL) {
        rain_mem_set(&g_rain_core_hooks, 0, sizeof(g_rain_core_hooks));
        return;
    }
    g_rain_core_hooks = *hooks;
}

const Rain_CoreHooks *rain_core_get_hooks(void) {
    return &g_rain_core_hooks;
}

static void *rain_bump_alloc(size_t size);
static void *rain_bump_realloc(void *ptr, size_t new_size);
static void rain_bump_free(void *ptr);

void rain_core_init_bump_arena(void *buf, size_t cap) {
    if (buf == NULL || cap < 32u) {
        g_rain_bump_base = NULL;
        g_rain_bump_cap = 0u;
        g_rain_bump_off = 0u;
        g_rain_bump_last = NULL;
        if (g_rain_core_hooks.alloc_fn == rain_bump_alloc) {
            g_rain_core_hooks.alloc_fn = NULL;
            g_rain_core_hooks.realloc_fn = NULL;
            g_rain_core_hooks.free_fn = NULL;
        }
        return;
    }
    uintptr_t raw = (uintptr_t)buf;
    uintptr_t mask = (uintptr_t)RAIN_BUMP_ALIGN - 1u;
    uintptr_t aligned = (raw + mask) & ~mask;
    size_t pad = (size_t)(aligned - raw);
    if (pad >= cap || cap - pad < 32u) {
        g_rain_bump_base = NULL;
        g_rain_bump_cap = 0u;
    } else {
        g_rain_bump_base = (uint8_t *)aligned;
        g_rain_bump_cap = cap - pad;
        g_rain_core_hooks.alloc_fn = rain_bump_alloc;
        g_rain_core_hooks.realloc_fn = rain_bump_realloc;
        g_rain_core_hooks.free_fn = rain_bump_free;
    }
    g_rain_bump_off = 0u;
    g_rain_bump_last = NULL;
}

void rain_core_reset_bump_arena(void) {
    g_rain_bump_off = 0u;
    g_rain_bump_last = NULL;
}

size_t rain_core_bump_used(void) {
    return g_rain_bump_off;
}

static void *rain_bump_alloc(size_t size) {
    if (g_rain_bump_base == NULL) return NULL;
    size_t req = size == 0u ? 1u : size;
    size_t payload = rain_align16(req);
    size_t hspan = rain_bump_hdr_span();
    if (payload == 0u || payload > g_rain_bump_cap - g_rain_bump_off ||
        hspan > g_rain_bump_cap - g_rain_bump_off - payload) {
        return NULL;
    }
    uint8_t *slot = g_rain_bump_base + g_rain_bump_off;
    uint8_t *user = slot + hspan;
    Rain_BumpHdr *hdr = (Rain_BumpHdr *)(void *)(user - sizeof(Rain_BumpHdr));
    hdr->size = req;
    hdr->magic = RAIN_BUMP_MAGIC;
    g_rain_bump_off += hspan + payload;
    g_rain_bump_last = user;
    return user;
}

static void *rain_bump_realloc(void *ptr, size_t new_size) {
    if (ptr == NULL) return rain_bump_alloc(new_size);
    if (g_rain_bump_base == NULL) return NULL;
    uint8_t *u = (uint8_t *)ptr;
    Rain_BumpHdr *hdr = (Rain_BumpHdr *)(void *)(u - sizeof(Rain_BumpHdr));
    RAIN_CORE_ASSERT(hdr->magic == RAIN_BUMP_MAGIC);
    size_t old_size = hdr->size;
    size_t req = new_size == 0u ? 1u : new_size;
    if (u == g_rain_bump_last) {
        size_t old_span = rain_align16(old_size == 0u ? 1u : old_size);
        size_t new_span = rain_align16(req);
        if (new_span != 0u && new_span <= old_span + (g_rain_bump_cap - g_rain_bump_off)) {
            g_rain_bump_off = (size_t)(u - g_rain_bump_base) + new_span;
            hdr->size = req;
            return u;
        }
    }
    void *np = rain_bump_alloc(req);
    if (np == NULL) return NULL;
    size_t copy_n = old_size < req ? old_size : req;
    if (copy_n > 0u) rain_mem_copy(np, ptr, copy_n);
    return np;
}

static void rain_bump_free(void *ptr) {
    if (ptr == NULL || g_rain_bump_base == NULL) return;
    uint8_t *u = (uint8_t *)ptr;
    if (u == g_rain_bump_last) {
        size_t hspan = rain_bump_hdr_span();
        Rain_BumpHdr *hdr = (Rain_BumpHdr *)(void *)(u - sizeof(Rain_BumpHdr));
        RAIN_CORE_ASSERT(hdr->magic == RAIN_BUMP_MAGIC);
        hdr->magic = 0u;
        g_rain_bump_off = (size_t)(u - g_rain_bump_base) - hspan;
        g_rain_bump_last = NULL;
    }
}

__attribute__((weak)) void *rain_backend_alloc(size_t size) {
    if (g_rain_core_hooks.alloc_fn != NULL) return g_rain_core_hooks.alloc_fn(size);
    return rain_bump_alloc(size);
}

__attribute__((weak)) void *rain_backend_realloc(void *ptr, size_t new_size) {
    if (g_rain_core_hooks.realloc_fn != NULL) return g_rain_core_hooks.realloc_fn(ptr, new_size);
    if (g_rain_core_hooks.alloc_fn != NULL) return NULL;
    return rain_bump_realloc(ptr, new_size);
}

__attribute__((weak)) void rain_backend_free(void *ptr) {
    if (g_rain_core_hooks.free_fn != NULL) {
        g_rain_core_hooks.free_fn(ptr);
        return;
    }
    if (g_rain_core_hooks.alloc_fn != NULL) return;
    rain_bump_free(ptr);
}

__attribute__((weak)) bool rain_backend_oom_fault(const char *op) {
    (void)op;
    return false;
}

__attribute__((weak)) _Noreturn void rain_trap(int64_t code) {
    if (g_rain_core_hooks.trap_fn != NULL) g_rain_core_hooks.trap_fn(code);
    __builtin_trap();
}

static uint64_t g_rain_core_seed_seq = 1ull;

__attribute__((weak)) uint64_t rain_backend_seed(void) {
    if (g_rain_core_hooks.seed_fn != NULL) return g_rain_core_hooks.seed_fn();
    uint64_t seq = g_rain_core_seed_seq++;
    return rain_mix_u64(0x5241494e434f5245ull ^ (seq * 0x9e3779b97f4a7c15ull));
}

__attribute__((weak)) void rain_backend_print(const uint8_t *data, uint32_t len) {
    if (g_rain_core_hooks.print_fn != NULL) g_rain_core_hooks.print_fn(data, len);
}

void *rain_core_malloc(size_t size) {
    return rain_backend_alloc(size);
}

void *rain_core_calloc(size_t count, size_t elem_size) {
    if (elem_size != 0u && count > SIZE_MAX / elem_size) return NULL;
    size_t total = count * elem_size;
    void *p = rain_backend_alloc(total == 0u ? 1u : total);
    if (p != NULL && total > 0u) rain_mem_set(p, 0, total);
    return p;
}

void *rain_core_realloc(void *ptr, size_t new_size) {
    return rain_backend_realloc(ptr, new_size);
}

void rain_core_free(void *ptr) {
    if (ptr != NULL) rain_backend_free(ptr);
}

void rain_cu_errdefer(void *ctx) {
    Rain_ErrDeferCtx *c = (Rain_ErrDeferCtx *)ctx;
    if (c && c->armed && *c->armed) {
        *c->armed = false;
        c->fn(c->val);
    }
}

int rain_panic(int64_t code) {
    rain_trap(code);
}

uint64_t rain_map_next_seed(void) {
    return rain_backend_seed();
}

RainRes_ByteBuf_Int rain_buf_new(int64_t cap) {
    if (cap <= 0 || cap > (int64_t)RAIN_BYTES_MAX)
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 };
    if (rain_backend_oom_fault("buf_new"))
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 2 };
    uint8_t *p = (uint8_t *)rain_rt_malloc((size_t)cap);
    if (!p) return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 2 };
    rain_alloc_inc();
    return (RainRes_ByteBuf_Int){ .is_ok = true,
        .ok = { .data = p, .len = 0u, .cap = (uint32_t)cap } };
}

int rain_buf_free(Rain_ByteBuf b) {
    if (b.data) rain_alloc_dec();
    rain_rt_free(b.data);
    return 0;
}

bool rain_buf_grow(Rain_ByteBuf *b, uint32_t add) {
    RAIN_CORE_ASSERT(b != NULL);
    uint64_t need = (uint64_t)b->len + (uint64_t)add;
    if (need <= (uint64_t)b->cap) return true;
    if (need > (uint64_t)RAIN_BYTES_MAX) return false;
    if (rain_backend_oom_fault("buf_grow"))
        return false;
    uint64_t nc = b->cap == 0u ? 16ull : (uint64_t)b->cap;
    while (nc < need && nc < (uint64_t)RAIN_BYTES_MAX) nc *= 2ull;
    if (nc > (uint64_t)RAIN_BYTES_MAX) nc = (uint64_t)RAIN_BYTES_MAX;
    bool was_null = (b->data == NULL);
    uint8_t *np = (uint8_t *)rain_rt_realloc(b->data, (size_t)nc);
    if (!np) return false;
    if (was_null) rain_alloc_inc();
    b->data = np;
    b->cap = (uint32_t)nc;
    return true;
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

#if RAIN_IS_FREESTANDING
__attribute__((weak)) void *memcpy(void *dst, const void *src, size_t n) {
    return rain_mem_copy(dst, src, n);
}

__attribute__((weak)) void *memmove(void *dst, const void *src, size_t n) {
    return rain_mem_move(dst, src, n);
}

__attribute__((weak)) void *memset(void *dst, int c, size_t n) {
    return rain_mem_set(dst, c, n);
}

__attribute__((weak)) int memcmp(const void *a, const void *b, size_t n) {
    return rain_mem_cmp(a, b, n);
}
#endif
