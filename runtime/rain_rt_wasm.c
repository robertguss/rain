#include "rain_rt_wasm.h"

extern unsigned char __heap_base;

Rain_FiberHooks g_rain_fiber_hooks;
int64_t g_rain_test_exp = 0LL;
int64_t g_rain_test_got = 0LL;
int64_t g_rain_test_fail_line = 0LL;
bool g_rain_test_has_eq = false;
bool g_rain_test_eq_unsigned = false;
Rain_FiberLocals *g_rain_fiber_locals = NULL;
Rain_Unwind g_rain_thread_unwind;
Rain_CapCtx g_rain_thread_caps;
int g_rain_argc = 0;
char **g_rain_argv = NULL;
_Atomic uint64_t g_rain_cown_seq = 1ull;
_Atomic uint32_t g_rain_cown_waiters_total = 0u;

typedef struct Rain_WasmBlk {
    size_t span;
    size_t used;
    struct Rain_WasmBlk *next;
    size_t magic;
} Rain_WasmBlk;
_Static_assert(sizeof(Rain_WasmBlk) == 16u, "wasm block header must be 16 bytes");

enum {
    RAIN_WASM_PAGE = 65536u,
    RAIN_WASM_MIN_BLK = 32u,
    RAIN_WASM_CLEANUP_HARD_MAX = 1048576u
};
#define RAIN_WASM_ALLOC_MAGIC ((size_t)0x5257414cu)
#define RAIN_WASM_FREE_MAGIC ((size_t)0x52574652u)

static uint8_t *g_wasm_heap_start;
static uint8_t *g_wasm_heap_end;
static Rain_WasmBlk *g_wasm_free_head;
static bool g_wasm_heap_ready;
static int64_t g_wasm_live_blocks;

static size_t wasm_align16(size_t n) {
    if (n > SIZE_MAX - 15u) return 0u;
    return (n + 15u) & ~(size_t)15u;
}

static size_t wasm_cstr_len(const char *s) {
    size_t n = 0u;
    if (!s) return 0u;
    while (s[n] != '\0') n++;
    return n;
}

static bool wasm_cstr_contains(const char *hay, const char *needle) {
    size_t nl = wasm_cstr_len(needle);
    if (nl == 0u) return true;
    size_t hl = wasm_cstr_len(hay);
    if (nl > hl) return false;
    for (size_t i = 0u; i <= hl - nl; i++) {
        if (rain_mem_cmp(hay + i, needle, nl) == 0) return true;
    }
    return false;
}

static void wasm_insert_free_blk(Rain_WasmBlk *blk) {
    blk->used = 0u;
    blk->magic = RAIN_WASM_FREE_MAGIC;
    Rain_WasmBlk *prev = NULL;
    Rain_WasmBlk *cur = g_wasm_free_head;
    while (cur != NULL && (uintptr_t)cur < (uintptr_t)blk) {
        prev = cur;
        cur = cur->next;
    }
    if (cur != NULL && (uint8_t *)blk + blk->span == (uint8_t *)cur) {
        blk->span += cur->span;
        blk->next = cur->next;
    } else {
        blk->next = cur;
    }
    if (prev != NULL && (uint8_t *)prev + prev->span == (uint8_t *)blk) {
        prev->span += blk->span;
        prev->next = blk->next;
    } else if (prev != NULL) {
        prev->next = blk;
    } else {
        g_wasm_free_head = blk;
    }
}

static void wasm_heap_init(void) {
    if (g_wasm_heap_ready) return;
    g_wasm_heap_ready = true;
    uintptr_t raw = (uintptr_t)&__heap_base;
    uintptr_t base = (raw + 15u) & ~(uintptr_t)15u;
    size_t cur_bytes = __builtin_wasm_memory_size(0) * (size_t)RAIN_WASM_PAGE;
    g_wasm_heap_start = (uint8_t *)base;
    g_wasm_heap_end = (uint8_t *)base;
    if (cur_bytes > base) {
        size_t avail = (cur_bytes - (size_t)base) & ~(size_t)15u;
        if (avail >= RAIN_WASM_MIN_BLK) {
            Rain_WasmBlk *b = (Rain_WasmBlk *)(void *)g_wasm_heap_start;
            b->span = avail;
            g_wasm_heap_end = g_wasm_heap_start + avail;
            wasm_insert_free_blk(b);
        }
    }
}

static bool wasm_heap_grow(size_t need_span) {
    size_t tail_avail = 0u;
    Rain_WasmBlk *cur = g_wasm_free_head;
    while (cur != NULL) {
        if ((uint8_t *)cur + cur->span == g_wasm_heap_end) tail_avail = cur->span;
        cur = cur->next;
    }
    size_t deficit = need_span > tail_avail ? (need_span - tail_avail) : RAIN_WASM_MIN_BLK;
    size_t pages = (deficit + (size_t)RAIN_WASM_PAGE - 1u) / (size_t)RAIN_WASM_PAGE;
    if (pages < 4u) pages = 4u;
    size_t prev_pages = __builtin_wasm_memory_grow(0, pages);
    if (prev_pages == (size_t)-1) return false;
    uint8_t *mem_end = (uint8_t *)((prev_pages + pages) * (size_t)RAIN_WASM_PAGE);
    if ((uintptr_t)mem_end <= (uintptr_t)g_wasm_heap_end) return false;
    size_t added = ((size_t)(mem_end - g_wasm_heap_end)) & ~(size_t)15u;
    if (added < RAIN_WASM_MIN_BLK) return false;
    Rain_WasmBlk *nb = (Rain_WasmBlk *)(void *)g_wasm_heap_end;
    nb->span = added;
    g_wasm_heap_end += added;
    wasm_insert_free_blk(nb);
    return true;
}

void *rain_wasm_raw_alloc(size_t size) {
    wasm_heap_init();
    size_t req = size == 0u ? 1u : size;
    size_t pay = wasm_align16(req);
    if (pay == 0u || pay > SIZE_MAX - sizeof(Rain_WasmBlk)) return NULL;
    size_t need = sizeof(Rain_WasmBlk) + pay;
    for (uint32_t attempt = 0u; attempt < 2u; attempt++) {
        Rain_WasmBlk *prev = NULL;
        Rain_WasmBlk *cur = g_wasm_free_head;
        while (cur != NULL) {
            if (cur->span >= need) {
                if (cur->span - need >= RAIN_WASM_MIN_BLK) {
                    Rain_WasmBlk *rem = (Rain_WasmBlk *)(void *)((uint8_t *)cur + need);
                    rem->span = cur->span - need;
                    rem->used = 0u;
                    rem->magic = RAIN_WASM_FREE_MAGIC;
                    rem->next = cur->next;
                    if (prev != NULL) prev->next = rem;
                    else g_wasm_free_head = rem;
                    cur->span = need;
                } else {
                    if (prev != NULL) prev->next = cur->next;
                    else g_wasm_free_head = cur->next;
                }
                cur->used = req;
                cur->next = NULL;
                cur->magic = RAIN_WASM_ALLOC_MAGIC;
                return (uint8_t *)cur + sizeof(Rain_WasmBlk);
            }
            prev = cur;
            cur = cur->next;
        }
        if (attempt == 0u && !wasm_heap_grow(need)) return NULL;
    }
    return NULL;
}

void rain_wasm_raw_free(void *ptr) {
    if (ptr == NULL) return;
    Rain_WasmBlk *blk = (Rain_WasmBlk *)(void *)((uint8_t *)ptr - sizeof(Rain_WasmBlk));
    RAIN_CORE_ASSERT(blk->magic == RAIN_WASM_ALLOC_MAGIC);
    wasm_insert_free_blk(blk);
}

void *rain_wasm_raw_realloc(void *ptr, size_t new_size) {
    if (ptr == NULL) return rain_wasm_raw_alloc(new_size);
    Rain_WasmBlk *blk = (Rain_WasmBlk *)(void *)((uint8_t *)ptr - sizeof(Rain_WasmBlk));
    RAIN_CORE_ASSERT(blk->magic == RAIN_WASM_ALLOC_MAGIC);
    size_t old_req = blk->used;
    size_t req = new_size == 0u ? 1u : new_size;
    size_t pay = wasm_align16(req);
    if (pay == 0u || pay > SIZE_MAX - sizeof(Rain_WasmBlk)) return NULL;
    size_t need = sizeof(Rain_WasmBlk) + pay;
    if (need <= blk->span) {
        if (blk->span - need >= RAIN_WASM_MIN_BLK) {
            Rain_WasmBlk *rem = (Rain_WasmBlk *)(void *)((uint8_t *)blk + need);
            rem->span = blk->span - need;
            blk->span = need;
            wasm_insert_free_blk(rem);
        }
        blk->used = req;
        return ptr;
    }
    void *np = rain_wasm_raw_alloc(req);
    if (np == NULL) return NULL;
    size_t copy_n = old_req < req ? old_req : req;
    if (copy_n > 0u) rain_mem_copy(np, ptr, copy_n);
    rain_wasm_raw_free(ptr);
    return np;
}

__attribute__((visibility("default"))) uint8_t *rain_wasm_alloc(uint32_t size) {
    return (uint8_t *)rain_rt_malloc((size_t)size);
}

__attribute__((visibility("default"))) void rain_wasm_free(void *ptr) {
    rain_rt_free(ptr);
}

int64_t rain_wasm_live_allocs(void) {
    return g_wasm_live_blocks;
}

#ifndef RAIN_RELEASE
static int64_t g_wasm_total_allocs;

int64_t rain_alloc_count(void) {
    return g_wasm_total_allocs;
}
#endif

void *rain_backend_alloc(size_t size) {
    if (g_rain_core_hooks.alloc_fn != NULL) return g_rain_core_hooks.alloc_fn(size);
    void *p = rain_wasm_raw_alloc(size);
    if (p != NULL) {
        g_wasm_live_blocks += 1LL;
#ifndef RAIN_RELEASE
        g_wasm_total_allocs += 1LL;
#endif
    }
    return p;
}

void *rain_backend_realloc(void *ptr, size_t new_size) {
    if (g_rain_core_hooks.realloc_fn != NULL) return g_rain_core_hooks.realloc_fn(ptr, new_size);
    if (g_rain_core_hooks.alloc_fn != NULL) return NULL;
    if (ptr == NULL) return rain_backend_alloc(new_size);
    return rain_wasm_raw_realloc(ptr, new_size);
}

void rain_backend_free(void *ptr) {
    if (g_rain_core_hooks.free_fn != NULL) {
        g_rain_core_hooks.free_fn(ptr);
        return;
    }
    if (g_rain_core_hooks.alloc_fn != NULL) return;
    if (ptr != NULL) {
        g_wasm_live_blocks -= 1LL;
        rain_wasm_raw_free(ptr);
    }
}

bool rain_backend_oom_fault(const char *op) {
    (void)op;
    return false;
}

static uint64_t g_wasm_seed_seq = 1ull;
static uint64_t g_wasm_seed_root = 0ull;

uint64_t rain_backend_seed(void) {
    if (g_rain_core_hooks.seed_fn != NULL) return g_rain_core_hooks.seed_fn();
    if (g_wasm_seed_root == 0ull) {
        uint64_t sd = 0ull;
        if (!rain_wasm_csprng_fill((uint8_t *)&sd, 8u) || sd == 0ull) {
            sd = 0x5241494e5741534dull;
        }
        g_wasm_seed_root = rain_mix_u64(sd);
        if (g_wasm_seed_root == 0ull) g_wasm_seed_root = 0x9e3779b97f4a7c15ull;
    }
    uint64_t seq = g_wasm_seed_seq++;
    return rain_mix_u64(g_wasm_seed_root ^ (seq * 0x9e3779b97f4a7c15ull));
}

void rain_backend_print(const uint8_t *data, uint32_t len) {
    if (g_rain_core_hooks.print_fn != NULL) {
        g_rain_core_hooks.print_fn(data, len);
        return;
    }
    rain_wasm_write_fd(1, data, len);
}

Rain_CapCtx *rain_current_caps(void) {
    return &g_rain_thread_caps;
}

void rain_cu_cap(void *p) {
    g_rain_thread_caps = *(Rain_CapCtx *)p;
}

Rain_Unwind *rain_current_unwind(void) {
    return &g_rain_thread_unwind;
}

bool rain_unwind_grow(Rain_Unwind *u) {
    if (!u) return false;
    uint32_t cur = u->cleanup_cap ? u->cleanup_cap : RAIN_CLEANUP_MAX;
    if (cur >= RAIN_WASM_CLEANUP_HARD_MAX) return false;
    uint32_t next = cur > RAIN_WASM_CLEANUP_HARD_MAX / 2u ? RAIN_WASM_CLEANUP_HARD_MAX : cur * 2u;
    size_t bytes = (size_t)next * sizeof(Rain_CleanupEntry);
    Rain_CleanupEntry *buf = (Rain_CleanupEntry *)rain_wasm_raw_realloc(u->heap_cleanups, bytes);
    if (buf == NULL) return false;
    if (u->heap_cleanups == NULL && u->cleanup_top > 0u) {
        rain_mem_copy(buf, u->inl_cleanups, (size_t)u->cleanup_top * sizeof(Rain_CleanupEntry));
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
    rain_mem_set(&g_rain_thread_caps, 0, sizeof(g_rain_thread_caps));
    g.prev_floor = g_rain_thread_unwind.foreign_floor;
    g.prev_cu_floor = g_rain_thread_unwind.cu_floor;
    g_rain_thread_unwind.foreign_floor = g_rain_thread_unwind.isolate_top;
    g_rain_thread_unwind.cu_floor = g_rain_thread_unwind.cleanup_top;
    g.host_fp = rain_fp_save();
    rain_fp_set_canonical();
    return g;
}

void rain_foreign_exit(const Rain_ForeignEntryGuard *g) {
    RAIN_CORE_ASSERT(g != NULL);
    rain_fp_restore(g->host_fp);
    g_rain_thread_unwind.cu_floor = g->prev_cu_floor;
    g_rain_thread_unwind.foreign_floor = g->prev_floor;
    g_rain_thread_caps = g->prev_caps;
    g_rain_fiber_locals = g->prev_fiber;
}

static const char *wasm_trap_reason(int64_t code) {
    if (code == 90LL) return "arithmetic domain or division by zero";
    if (code == 91LL) return "integer overflow";
    if (code == 92LL) return "byte value out of range";
    if (code == 93LL) return "null pointer passed across C ABI boundary";
    if (code == 98LL) return "cooperative scheduler deadlock";
    return "panic";
}

static uint32_t wasm_put_i64(char *dst, int64_t v) {
    char rev[24];
    uint32_t n = 0u;
    uint32_t w = 0u;
    uint64_t mag = v < 0LL ? (0ull - (uint64_t)v) : (uint64_t)v;
    if (v < 0LL) dst[w++] = '-';
    do {
        rev[n++] = (char)('0' + (mag % 10ull));
        mag /= 10ull;
    } while (mag > 0ull);
    while (n > 0u) dst[w++] = rev[--n];
    return w;
}

static void wasm_buf_puts(Rain_ByteBuf *b, const char *s) {
    size_t n = wasm_cstr_len(s);
    if (n > 0u && rain_buf_grow(b, (uint32_t)n)) {
        rain_mem_copy(b->data + b->len, s, n);
        b->len += (uint32_t)n;
    }
}

static void wasm_buf_put_i64(Rain_ByteBuf *b, int64_t v) {
    char tmp[24];
    uint32_t n = wasm_put_i64(tmp, v);
    if (rain_buf_grow(b, n)) {
        rain_mem_copy(b->data + b->len, tmp, n);
        b->len += n;
    }
}

static void wasm_buf_put_u64(Rain_ByteBuf *b, uint64_t v) {
    char rev[24];
    char tmp[24];
    uint32_t n = 0u;
    if (v == 0ull) rev[n++] = '0';
    while (v > 0ull) {
        rev[n++] = (char)('0' + (v % 10ull));
        v /= 10ull;
    }
    for (uint32_t i = 0u; i < n; i++) tmp[i] = rev[n - 1u - i];
    if (rain_buf_grow(b, n)) {
        rain_mem_copy(b->data + b->len, tmp, n);
        b->len += n;
    }
}

_Noreturn void rain_trap(int64_t code) {
    Rain_Unwind *u = &g_rain_thread_unwind;
    while (u->cleanup_top > u->cu_floor) {
        u->cleanup_top -= 1u;
        Rain_CleanupEntry ce = rain_unwind_entries(u)[u->cleanup_top];
        ce.fn(ce.ctx);
    }
    if (g_rain_core_hooks.trap_fn != NULL) {
        g_rain_core_hooks.trap_fn(code);
        __builtin_trap();
    }
    char msg[128];
    uint32_t pos = 0u;
    const char *pfx = "RAIN_PANIC: code=";
    size_t pl = wasm_cstr_len(pfx);
    rain_mem_copy(msg + pos, pfx, pl);
    pos += (uint32_t)pl;
    pos += wasm_put_i64(msg + pos, code);
    msg[pos++] = ' ';
    msg[pos++] = '(';
    const char *rsn = wasm_trap_reason(code);
    size_t rl = wasm_cstr_len(rsn);
    rain_mem_copy(msg + pos, rsn, rl);
    pos += (uint32_t)rl;
    msg[pos++] = ')';
    msg[pos++] = '\n';
    rain_wasm_write_fd(2, (const uint8_t *)msg, pos);
    __builtin_trap();
}

struct Rain_ScopeTask {
    Rain_ScopeTask *next;
    Rain_Scope *group;
    void *(*entry)(void *);
    void *arg;
};

static Rain_ScopeTask *g_wasm_q_head;
static Rain_ScopeTask *g_wasm_q_tail;

void rain_cown_lock_one(Rain_CownHeader *h) {
    if (h->mu != 0u) rain_trap(98LL);
    h->mu = 1u;
}

uint32_t rain_cown_acquire_all(Rain_CownHeader **ptrs, uint32_t count) {
    for (uint32_t i = 1u; i < count; i++) {
        Rain_CownHeader *key = ptrs[i];
        uint32_t j = i;
        while (j > 0u && (ptrs[j - 1u]->cid > key->cid ||
               (ptrs[j - 1u]->cid == key->cid && (uintptr_t)ptrs[j - 1u] > (uintptr_t)key))) {
            ptrs[j] = ptrs[j - 1u];
            j -= 1u;
        }
        ptrs[j] = key;
    }
    uint32_t uniq = 0u;
    for (uint32_t i = 0u; i < count; i++) {
        if (uniq == 0u || ptrs[i] != ptrs[uniq - 1u]) ptrs[uniq++] = ptrs[i];
    }
    for (uint32_t i = 0u; i < uniq; i++) rain_cown_lock_one(ptrs[i]);
    return uniq;
}

void rain_cown_release_all(Rain_CownHeader **ptrs, uint32_t uniq) {
    for (uint32_t i = uniq; i > 0u; i--) rain_cown_unlock_one(&ptrs[i - 1u]->mu);
}

void rain_cu_when(void *p) {
    Rain_WhenLockCtx *w = (Rain_WhenLockCtx *)p;
    rain_cown_release_all(w->ptrs, w->uniq);
}

void rain_cu_when_one(void *p) {
    Rain_CownHeader *h = (Rain_CownHeader *)p;
    rain_cown_unlock_one(&h->mu);
}

void rain_cown_acquire_one(Rain_CownHeader *h) {
    rain_cown_lock_one(h);
}

void rain_cown_unlock_one_hdr(Rain_CownHeader *h) {
    rain_cown_unlock_one(&h->mu);
}

void rain_cown_release_one(Rain_CownHeader *h, bool is_mut) {
    if (is_mut) atomic_fetch_add(&h->version, 1ull);
    rain_cown_unlock_one(&h->mu);
}

bool rain_cown_bump_versions(Rain_CownHeader **ptrs, const bool *is_mut, uint32_t count) {
    bool any = false;
    for (uint32_t i = 0u; i < count; i++) {
        if (is_mut[i]) {
            atomic_fetch_add(&ptrs[i]->version, 1ull);
            any = true;
        }
    }
    return any;
}

void rain_cown_broadcast_if_waiters(void) {}

bool rain_wasm_pump_one(void) {
    Rain_ScopeTask *t = g_wasm_q_head;
    if (t == NULL) return false;
    g_wasm_q_head = t->next;
    if (g_wasm_q_head == NULL) g_wasm_q_tail = NULL;
    Rain_CapCtx prev_caps = g_rain_thread_caps;
    uint32_t prev_cu = g_rain_thread_unwind.cu_floor;
    g_rain_thread_unwind.cu_floor = g_rain_thread_unwind.cleanup_top;
    (void)t->entry(t->arg);
    g_rain_thread_unwind.cu_floor = prev_cu;
    g_rain_thread_caps = prev_caps;
    atomic_fetch_sub(&t->group->pending, 1u);
    if (t->arg != NULL) rain_rt_free(t->arg);
    rain_rt_free(t);
    return true;
}

void rain_cown_wait_versions(Rain_CownHeader **ptrs, const uint64_t *snaps, uint32_t count) {
    for (;;) {
        for (uint32_t i = 0u; i < count; i++) {
            if (atomic_load(&ptrs[i]->version) != snaps[i]) return;
        }
        if (!rain_wasm_pump_one()) rain_trap(98LL);
    }
}

void rain_spawn_launch(Rain_Scope *group, void *(*fn)(void *), const void *arg, size_t size) {
    Rain_ScopeTask *t = (Rain_ScopeTask *)rain_rt_malloc(sizeof(Rain_ScopeTask));
    if (!t) rain_core_abort();
    void *ac = NULL;
    if (size > 0u) {
        ac = rain_rt_malloc(size);
        if (!ac) rain_core_abort();
        rain_mem_copy(ac, arg, size);
    }
    t->next = NULL;
    t->group = group;
    t->entry = fn;
    t->arg = ac;
    atomic_fetch_add(&group->pending, 1u);
    if (g_wasm_q_tail != NULL) g_wasm_q_tail->next = t;
    else g_wasm_q_head = t;
    g_wasm_q_tail = t;
}

void rain_scope_join(void *raw) {
    Rain_Scope *group = (Rain_Scope *)raw;
    while (atomic_load(&group->pending) > 0u) {
        if (!rain_wasm_pump_one()) rain_trap(98LL);
    }
}

bool rain_test_should_run(const char *tname) {
    const char *filt = rain_wasm_getenv_cstr("RAIN_TEST_FILTER");
    if (!filt || !filt[0]) return true;
    return wasm_cstr_contains(tname, filt);
}

static Rain_ByteBuf g_wasm_tjson = {0};

void rain_test_json_begin(const char *mod_name) {
    g_wasm_tjson.len = 0u;
    wasm_buf_puts(&g_wasm_tjson, "{\"module\":\"");
    wasm_buf_puts(&g_wasm_tjson, mod_name);
    wasm_buf_puts(&g_wasm_tjson, "\",\"tests\":[");
}

void rain_test_json_case(bool first, const char *tname, bool is_ok, int64_t code,
                         int64_t line, bool has_eq, bool eq_unsigned,
                         int64_t exp_v, int64_t got_v) {
    if (!first) wasm_buf_puts(&g_wasm_tjson, ",");
    wasm_buf_puts(&g_wasm_tjson, "{\"name\":\"");
    wasm_buf_puts(&g_wasm_tjson, tname);
    wasm_buf_puts(&g_wasm_tjson, "\",\"ok\":");
    wasm_buf_puts(&g_wasm_tjson, is_ok ? "true" : "false");
    wasm_buf_puts(&g_wasm_tjson, ",\"code\":");
    wasm_buf_put_i64(&g_wasm_tjson, code);
    if (!is_ok && line > 0LL) {
        wasm_buf_puts(&g_wasm_tjson, ",\"line\":");
        wasm_buf_put_i64(&g_wasm_tjson, line);
        if (has_eq) {
            wasm_buf_puts(&g_wasm_tjson, ",\"expected\":");
            if (eq_unsigned) wasm_buf_put_u64(&g_wasm_tjson, (uint64_t)exp_v);
            else wasm_buf_put_i64(&g_wasm_tjson, exp_v);
            wasm_buf_puts(&g_wasm_tjson, ",\"actual\":");
            if (eq_unsigned) wasm_buf_put_u64(&g_wasm_tjson, (uint64_t)got_v);
            else wasm_buf_put_i64(&g_wasm_tjson, got_v);
        }
    }
    wasm_buf_puts(&g_wasm_tjson, "}");
}

void rain_test_json_end(uint32_t passed, uint32_t failed, uint32_t skipped) {
    wasm_buf_puts(&g_wasm_tjson, "],\"ok\":");
    wasm_buf_puts(&g_wasm_tjson, failed == 0u ? "true" : "false");
    wasm_buf_puts(&g_wasm_tjson, ",\"passed\":");
    wasm_buf_put_i64(&g_wasm_tjson, (int64_t)passed);
    wasm_buf_puts(&g_wasm_tjson, ",\"failed\":");
    wasm_buf_put_i64(&g_wasm_tjson, (int64_t)failed);
    wasm_buf_puts(&g_wasm_tjson, ",\"skipped\":");
    wasm_buf_put_i64(&g_wasm_tjson, (int64_t)skipped);
    wasm_buf_puts(&g_wasm_tjson, "}\n");
    const char *marker = rain_wasm_getenv_cstr("RAIN_TEST_JSON_MARKER");
    if (marker && marker[0]) {
        Rain_ByteBuf pfx = {0};
        wasm_buf_puts(&pfx, "\nRAIN_TEST_JSON:");
        wasm_buf_puts(&pfx, marker);
        wasm_buf_puts(&pfx, ":");
        rain_backend_print(pfx.data, pfx.len);
        rain_rt_free(pfx.data);
    }
    rain_backend_print(g_wasm_tjson.data, g_wasm_tjson.len);
    rain_rt_free(g_wasm_tjson.data);
    g_wasm_tjson = (Rain_ByteBuf){0};
}
