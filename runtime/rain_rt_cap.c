#include "rain_rt_internal.h"

Rain_FiberHooks g_rain_fiber_hooks;
_Thread_local int64_t g_rain_test_exp = 0LL;
_Thread_local int64_t g_rain_test_got = 0LL;
_Thread_local int64_t g_rain_test_fail_line = 0LL;
_Thread_local bool g_rain_test_has_eq = false;
_Thread_local bool g_rain_test_eq_unsigned = false;
_Thread_local Rain_FiberLocals *g_rain_fiber_locals;
_Thread_local Rain_Unwind g_rain_thread_unwind;
_Thread_local Rain_CapCtx g_rain_thread_caps;
int g_rain_argc = 0;
char **g_rain_argv = NULL;

void *rain_fiber_local(unsigned key, size_t size, const void *init, void (*drop)(void *)) {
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

enum { RAIN_CLEANUP_HARD_MAX = 1048576u };
static pthread_once_t g_rain_unwind_tsd_once = PTHREAD_ONCE_INIT;
static pthread_key_t g_rain_unwind_tsd_key;
static atomic_bool g_rain_unwind_tsd_ready = false;

static void rain_unwind_tsd_dtor(void *ptr) {
    free(ptr);
}

static void rain_unwind_tsd_init(void) {
    if (pthread_key_create(&g_rain_unwind_tsd_key, rain_unwind_tsd_dtor) != 0) abort();
    atomic_store_explicit(&g_rain_unwind_tsd_ready, true, memory_order_release);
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
    if (atomic_load_explicit(&g_rain_unwind_tsd_ready, memory_order_acquire)) {
        (void)pthread_setspecific(g_rain_unwind_tsd_key, NULL);
    }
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
    }
    u->heap_cleanups = buf;
    u->cleanup_cap = next;
    if (u == &g_rain_thread_unwind) {
        (void)pthread_once(&g_rain_unwind_tsd_once, rain_unwind_tsd_init);
        (void)pthread_setspecific(g_rain_unwind_tsd_key, buf);
    }
    return true;
}

Rain_ForeignEntryGuard rain_foreign_enter(void) {
    Rain_ForeignEntryGuard g;
    g.prev_fiber = g_rain_fiber_locals;
    g_rain_fiber_locals = NULL;
    g.prev_caps = g_rain_thread_caps;
    memset(&g_rain_thread_caps, 0, sizeof(g_rain_thread_caps));
    g.prev_floor = g_rain_thread_unwind.foreign_floor;
    g.prev_cu_floor = g_rain_thread_unwind.cu_floor;
    g_rain_thread_unwind.foreign_floor = g_rain_thread_unwind.isolate_top;
    g_rain_thread_unwind.cu_floor = g_rain_thread_unwind.cleanup_top;
    g.host_fp = rain_fp_save();
    rain_fp_set_canonical();
    return g;
}

void rain_foreign_exit(const Rain_ForeignEntryGuard *g) {
    assert(g != NULL);
    rain_fp_restore(g->host_fp);
    g_rain_thread_unwind.cu_floor = g->prev_cu_floor;
    g_rain_thread_unwind.foreign_floor = g->prev_floor;
    g_rain_thread_caps = g->prev_caps;
    g_rain_fiber_locals = g->prev_fiber;
}

bool rain_test_should_run(const char *tname) {
    const char *filt = getenv("RAIN_TEST_FILTER");
    if (!filt || !filt[0]) return true;
    return strstr(tname, filt) != NULL;
}

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} Rain_TestJsonBuf;

static Rain_TestJsonBuf g_rain_tjson = {0};

static void rt_tjson_append(const char *s, size_t n) {
    if (n == 0u) return;
    if (g_rain_tjson.len + n + 1u > g_rain_tjson.cap) {
        size_t nc = g_rain_tjson.cap ? g_rain_tjson.cap : 256u;
        while (nc < g_rain_tjson.len + n + 1u) nc *= 2u;
        char *p = (char *)realloc(g_rain_tjson.data, nc);
        if (!p) rain_trap(9LL);
        g_rain_tjson.data = p;
        g_rain_tjson.cap = nc;
    }
    memcpy(g_rain_tjson.data + g_rain_tjson.len, s, n);
    g_rain_tjson.len += n;
    g_rain_tjson.data[g_rain_tjson.len] = '\0';
}

static void rt_tjson_puts(const char *s) {
    rt_tjson_append(s, strlen(s));
}

void rain_test_json_begin(const char *mod_name) {
    g_rain_tjson.len = 0u;
    rt_tjson_puts("{\"module\":\"");
    rt_tjson_puts(mod_name);
    rt_tjson_puts("\",\"tests\":[");
}

void rain_test_json_case(bool first, const char *tname, bool is_ok, int64_t code,
                         int64_t line, bool has_eq, bool eq_unsigned,
                         int64_t exp_v, int64_t got_v) {
    char num[128];
    if (!first) rt_tjson_puts(",");
    rt_tjson_puts("{\"name\":\"");
    rt_tjson_puts(tname);
    int n = snprintf(num, sizeof(num), "\",\"ok\":%s,\"code\":%lld",
                     is_ok ? "true" : "false", (long long)code);
    if (n > 0) rt_tjson_append(num, (size_t)n);
    if (!is_ok && line > 0LL) {
        n = snprintf(num, sizeof(num), ",\"line\":%lld", (long long)line);
        if (n > 0) rt_tjson_append(num, (size_t)n);
        if (has_eq) {
            if (eq_unsigned) {
                n = snprintf(num, sizeof(num), ",\"expected\":%llu,\"actual\":%llu",
                             (unsigned long long)(uint64_t)exp_v,
                             (unsigned long long)(uint64_t)got_v);
            } else {
                n = snprintf(num, sizeof(num), ",\"expected\":%lld,\"actual\":%lld",
                             (long long)exp_v, (long long)got_v);
            }
            if (n > 0) rt_tjson_append(num, (size_t)n);
        }
    }
    rt_tjson_puts("}");
}

void rain_test_json_end(uint32_t passed, uint32_t failed, uint32_t skipped) {
    char tail[128];
    int n = snprintf(tail, sizeof(tail),
                     "],\"ok\":%s,\"passed\":%u,\"failed\":%u,\"skipped\":%u}\n",
                     failed == 0u ? "true" : "false", passed, failed, skipped);
    if (n > 0) rt_tjson_append(tail, (size_t)n);
    fflush(stdout);
    const char *marker = getenv("RAIN_TEST_JSON_MARKER");
    if (marker && marker[0]) {
        fprintf(stdout, "\nRAIN_TEST_JSON:%s:", marker);
    }
    if (g_rain_tjson.data && g_rain_tjson.len > 0u) {
        (void)fwrite(g_rain_tjson.data, 1u, g_rain_tjson.len, stdout);
    }
    fflush(stdout);
    free(g_rain_tjson.data);
    g_rain_tjson.data = NULL;
    g_rain_tjson.len = 0u;
    g_rain_tjson.cap = 0u;
}

Rain_Unwind *rain_current_unwind(void) {
    Rain_Unwind *unwind = rain_existing_unwind();
    if (unwind) return unwind;
    return rain_fiber_local(RAIN_SLOT_UNWIND, sizeof(Rain_Unwind), NULL, rain_unwind_drop);
}

#ifndef RAIN_RELEASE
_Atomic int64_t g_rain_live_allocs = 0LL;
_Atomic int64_t g_rain_total_allocs = 0LL;
_Atomic bool g_rain_leak_checked = false;
void rain_alloc_inc(void) {
    atomic_fetch_add(&g_rain_live_allocs, 1LL);
    atomic_fetch_add_explicit(&g_rain_total_allocs, 1LL, memory_order_relaxed);
}
void rain_alloc_dec(void) { atomic_fetch_sub(&g_rain_live_allocs, 1LL); }
int64_t rain_alloc_count(void) {
    return atomic_load_explicit(&g_rain_total_allocs, memory_order_relaxed);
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
    if (code == 93LL) return "null pointer passed across C ABI boundary";
    return "panic";
}

static void rain_print_trap_backtrace(int64_t code) {
    fprintf(stderr, "RAIN_PANIC: code=%lld (%s)\n", (long long)code, rain_trap_reason(code));
    fflush(stderr);
#if defined(__APPLE__) || defined(__GLIBC__)
    void *frames[32];
    int count = backtrace(frames, 32);
    if (count > 0) backtrace_symbols_fd(frames, count, STDERR_FILENO);
#endif
}

void *rain_backend_alloc(size_t size) {
    if (g_rain_core_hooks.alloc_fn != NULL) return g_rain_core_hooks.alloc_fn(size);
    return malloc(size);
}

void *rain_backend_realloc(void *ptr, size_t new_size) {
    if (g_rain_core_hooks.realloc_fn != NULL) return g_rain_core_hooks.realloc_fn(ptr, new_size);
    if (g_rain_core_hooks.alloc_fn != NULL) return NULL;
    return realloc(ptr, new_size);
}

void rain_backend_free(void *ptr) {
    if (g_rain_core_hooks.free_fn != NULL) {
        g_rain_core_hooks.free_fn(ptr);
        return;
    }
    if (g_rain_core_hooks.alloc_fn != NULL) return;
    free(ptr);
}

bool rain_backend_oom_fault(const char *op) {
    return rain_sim_fault(RAIN_SIM_OOM, "oom", op);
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
    if (g_rain_core_hooks.trap_fn != NULL) {
        g_rain_core_hooks.trap_fn(code);
        __builtin_trap();
    }
    rain_print_trap_backtrace(code);
    abort();
}

static _Atomic uint64_t g_rain_map_seq = 1ull;
#ifndef RAIN_SIM_MODE
static _Atomic uint64_t g_rain_map_root = 0ull;

static uint64_t rain_map_root_key(void) {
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
#endif

uint64_t rain_backend_seed(void) {
    if (g_rain_core_hooks.seed_fn != NULL) return g_rain_core_hooks.seed_fn();
    uint64_t seq = atomic_fetch_add(&g_rain_map_seq, 1ull);
#ifdef RAIN_SIM_MODE
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    rain_sim_init_locked();
    uint64_t sd = g_rain_sim_seed;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return rain_mix_u64(sd ^ (seq * 0x9e3779b97f4a7c15ull));
#else
    return rain_mix_u64(rain_map_root_key() ^ (seq * 0x9e3779b97f4a7c15ull));
#endif
}

void rain_backend_print(const uint8_t *data, uint32_t len) {
    if (g_rain_core_hooks.print_fn != NULL) {
        g_rain_core_hooks.print_fn(data, len);
        return;
    }
    if (len > 0u) (void)fwrite(data, 1u, len, stdout);
}
Rain_CapCtx *rain_current_caps(void) {
    if (!rain_fiber_active()) return &g_rain_thread_caps;
    return rain_fiber_local(RAIN_SLOT_CAPS, sizeof(Rain_CapCtx), NULL, NULL);
}
bool rain_socket_evented(void) {
    return rain_fiber_active() || g_rain_caps.net_h == RAIN_CAP_EVENT;
}
void rain_cu_cap(void *p) { g_rain_caps = *(Rain_CapCtx *)p; }
int64_t rain_net_handler_kind(void) {
    return (int64_t)g_rain_caps.net_h;
}
static int rain_loopback_copy(int tx, int rx, const Rain_Bytes *in, Rain_Bytes *out,
                              bool evented) {
    uint32_t len = rain_bytes_raw_len(in), sent = 0u, got = 0u;
    if (!rain_bytes_reserve(out, len)) return 2;
    const uint8_t *src = rain_bytes_ptr(in);
    uint8_t *dst = rain_bytes_mut_ptr(out);
    while (got < len) {
        bool writing = got == sent;
        uint32_t chunk = len - sent < 1024u ? len - sent : 1024u;
        ssize_t n;
        if (writing) n = send(tx, src + sent, chunk, 0);
        else n = recv(rx, dst + got, sent - got, 0);
        if (n > 0) {
            if (writing) sent += (uint32_t)n;
            else got += (uint32_t)n;
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && evented && (errno == EAGAIN || errno == EWOULDBLOCK) &&
            rain_event_wait_fd(writing ? tx : rx, writing, 5000) > 0) continue;
        return writing ? 2 : 3;
    }
    dst[got] = 0u;
    if (out->tag == RAIN_BYTES_HEAP_TAG) out->u.heap.len = got;
    else out->tag = (uint8_t)got;
    return 0;
}
static RainRes_Bytes_Int rain_net_roundtrip(const Rain_Bytes *in, bool evented) {
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)
        return (RainRes_Bytes_Int){ .err = 1 };
    Rain_Bytes out = {0};
    int err = 4;
    if (!evented || (fcntl(fds[0], F_SETFL, O_NONBLOCK) == 0 &&
                     fcntl(fds[1], F_SETFL, O_NONBLOCK) == 0))
        err = rain_loopback_copy(fds[0], fds[1], in, &out, evented);
    rain_event_forget_fd(fds[0]);
    rain_event_forget_fd(fds[1]);
    close(fds[0]); close(fds[1]);
    if (err) { rain_drop_Bytes(&out); return (RainRes_Bytes_Int){ .err = err }; }
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
RainRes_Bytes_Int rain_net_loopback_roundtrip(const Rain_Bytes *in) {
    if (rain_sim_fault(RAIN_SIM_NET, "net", "net_loopback"))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 11 };
    if (g_rain_caps.net_h == RAIN_CAP_MOCK) {
        Rain_Bytes cp; if (!rain_clone_try_Bytes(in, &cp))
            return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = cp };
    }
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.net_h == RAIN_CAP_EVENT || g_rain_caps.net_h == RAIN_CAP_OS)
        return rain_sim_loopback_echo(in);
#endif
    if (g_rain_caps.net_h == RAIN_CAP_EVENT || g_rain_caps.net_h == RAIN_CAP_OS)
        return rain_net_roundtrip(in, rain_socket_evented());
    return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };
}
RainRes_Bytes_Int rain_tcp_echo_roundtrip(const Rain_Bytes *in) {
    if (rain_sim_fault(RAIN_SIM_NET, "net", "tcp_echo"))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 11 };
    if (g_rain_caps.net_h == RAIN_CAP_MOCK) {
        Rain_Bytes cp; if (!rain_clone_try_Bytes(in, &cp))
            return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = cp };
    }
    if (g_rain_caps.net_h == RAIN_CAP_NONE)
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };
#ifdef RAIN_SIM_MODE
    return rain_sim_loopback_echo(in);
#endif
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    struct sockaddr_in addr; memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||
        listen(srv, 4) != 0) {
        close(srv); return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    }
    socklen_t alen = sizeof(addr);
    if (getsockname(srv, (struct sockaddr *)&addr, &alen) != 0) {
        close(srv); return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    }
    int cli = socket(AF_INET, SOCK_STREAM, 0);
    if (cli < 0 || connect(cli, (struct sockaddr *)&addr, alen) != 0) {
        if (cli >= 0) close(cli); close(srv);
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 3 };
    }
    int acc = accept(srv, NULL, NULL);
    if (acc < 0) { close(cli); close(srv);
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 4 }; }
    Rain_Bytes out = {0};
    int err = rain_loopback_copy(cli, acc, in, &out, false);
    close(acc); close(cli); close(srv);
    if (err) { rain_drop_Bytes(&out); return (RainRes_Bytes_Int){ .err = err }; }
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
_Thread_local int64_t g_rain_thread_clock_ms = 1000LL;
int64_t *rain_current_mock_clock(void) {
    static const int64_t start = 1000LL;
    if (!rain_fiber_active()) return &g_rain_thread_clock_ms;
    return rain_fiber_local(RAIN_SLOT_CLOCK, sizeof(start), &start, NULL);
}




pthread_mutex_t g_rain_mock_mu = PTHREAD_MUTEX_INITIALIZER;
pthread_key_t g_rain_mock_key;
pthread_once_t g_rain_mock_once = PTHREAD_ONCE_INIT;
static void rain_mock_clear(Rain_MockEntry *entry) {
    rain_drop_Bytes(&entry->key); rain_drop_Bytes(&entry->value);
    entry->used = false;
}
void rain_mock_unlink(Rain_MockEntry *e) {
    rain_vdir_note_parent(&e->key, false);
    rain_drop_Bytes(&e->key); e->used = false;
    if (!e->refs) rain_drop_Bytes(&e->value);
}
void rain_mock_store_release(Rain_MockStore *store) {
    if (!store) return;
    if (atomic_fetch_sub(&store->refs, 1u) != 1u) return;
    for (uint32_t i = 0; i < 16u; i++) {
        rain_mock_clear(&store->files[i]); rain_mock_clear(&store->env[i]);
    }
    free(store);
}
static void rain_mock_destroy(void *ptr) {
    rain_mock_store_release((Rain_MockStore *)ptr);
}
static void rain_mock_at_exit(void) {
    Rain_MockStore *store = pthread_getspecific(g_rain_mock_key);
    (void)pthread_setspecific(g_rain_mock_key, NULL);
    rain_mock_destroy(store);
}
static void rain_mock_init(void) {
    if (pthread_key_create(&g_rain_mock_key, rain_mock_destroy) != 0) abort();
    if (atexit(rain_mock_at_exit) != 0) abort();
}
Rain_MockStore *rain_mock_current(bool create) {
    if (rain_fiber_active()) {
        Rain_MockStore *st = rain_fiber_local(RAIN_SLOT_STORE,
            sizeof(Rain_MockStore), NULL, rain_mock_destroy);
        if (atomic_load(&st->refs) == 0u) atomic_store(&st->refs, 1u);
        return st;
    }
    if (pthread_once(&g_rain_mock_once, rain_mock_init) != 0) abort();
    Rain_MockStore *store = pthread_getspecific(g_rain_mock_key);
    if (!store && create) {
        store = calloc(1, sizeof(*store));
        if (!store) return NULL;
        atomic_init(&store->refs, 1u);
        if (pthread_setspecific(g_rain_mock_key, store) != 0) { free(store); return NULL; }
    }
    return store;
}
Rain_MockEntry *rain_mock_find_in(Rain_MockStore *store,
    const Rain_Bytes *key, bool env, bool create) {
    if (!store) return NULL;
    Rain_MockEntry *entries = env ? store->env : store->files, *vacant = NULL;
    for (uint32_t i = 0; i < 16u; i++) {
        Rain_MockEntry *e = &entries[i];
        if (e->used && rain_bytes_eq(&e->key, key)) return e;
        if (!e->used && !e->refs && !vacant) vacant = e;
    }
    if (!create || !vacant) return NULL;
    if (env) vacant->key = rain_clone_Bytes(key);
    else if (!rain_clone_try_Bytes(key, &vacant->key)) return NULL;
    if (!env) {
        rain_vdir_note_parent(key, false);
        vacant->tick = g_rain_mock_clock_ms;
        vacant->mode = 0644u;
    }
    vacant->used = true; return vacant;
}
RainRes_Bytes_Int rain_mock_get(const Rain_Bytes *key, bool env) {
    Rain_MockStore *store = rain_mock_current(false);
    (void)pthread_mutex_lock(&g_rain_mock_mu);
    Rain_MockEntry *e = rain_mock_find_in(store, key, env, false);
    if (!e) {
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        return (RainRes_Bytes_Int){ .err = 1 };
    }
    Rain_Bytes out;
    bool ok = rain_clone_try_Bytes(&e->value, &out);
    (void)pthread_mutex_unlock(&g_rain_mock_mu);
    if (!ok) return (RainRes_Bytes_Int){ .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
bool rain_valid_path(const Rain_Bytes *p) {
    uint32_t n = rain_bytes_raw_len(p);
    return n > 0u && n <= 1024u && !memchr(rain_bytes_ptr(p), 0, n);
}
bool rain_cpath_copy(const Rain_Bytes *p, char out[1025]) {
    if (!rain_valid_path(p)) return false;
    uint32_t n = rain_bytes_raw_len(p);
    memcpy(out, rain_bytes_ptr(p), n); out[n] = 0; return true;
}
RainRes_Int_Int rain_mock_file_write_raw(const Rain_Bytes *path, const uint8_t *buf,
                                         uint32_t len, bool exclusive) {
    if (!rain_vdir_file_ok(path, false, exclusive)) return (RainRes_Int_Int){ .err = 1 };
    Rain_Bytes data;
    if (!rain_bytes_from_raw(buf, len, &data)) return (RainRes_Int_Int){ .err = 2 };
    Rain_MockStore *store = rain_mock_current(true);
    (void)pthread_mutex_lock(&g_rain_mock_mu);
    if (exclusive && rain_mock_find_in(store, path, false, false)) {
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        rain_drop_Bytes(&data);
        return (RainRes_Int_Int){ .err = 1 };
    }
    Rain_MockEntry *e = rain_mock_find_in(store, path, false, true);
    if (!e) {
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        rain_drop_Bytes(&data); return (RainRes_Int_Int){ .err = 2 };
    }
    rain_drop_Bytes(&e->value); e->value = data; e->tick = g_rain_mock_clock_ms;
    (void)pthread_mutex_unlock(&g_rain_mock_mu);
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)len };
}
RainRes_Unit_Int rain_file_sync(const Rain_Bytes *path) {
    if (!rain_valid_path(path)) return (RainRes_Unit_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_sync"))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) return rain_sim_vfs_sync(path);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK)
        return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
    if (g_rain_caps.files_h != RAIN_CAP_OS)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    int fd; do { fd = open(pbuf, O_RDONLY); } while (fd < 0 && errno == EINTR);
    if (fd < 0) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    int rc; do { rc = fsync(fd); } while (rc < 0 && errno == EINTR); close(fd);
    if (rc != 0) return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static RainRes_Int_Int rain_file_write_impl(const Rain_Bytes *path, const Rain_Bytes *content,
                                            bool exclusive) {
    if (!rain_valid_path(path)) return (RainRes_Int_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", exclusive ? "file_write_new" : "file_write"))
        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };
    uint32_t clen = rain_bytes_raw_len(content);
    const uint8_t *cp = rain_bytes_ptr(content);
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS)
        return rain_sim_vfs_write(path, cp, clen, exclusive);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK)
        return rain_mock_file_write_raw(path, cp, clen, exclusive);
    if (g_rain_caps.files_h != RAIN_CAP_OS)
        return (RainRes_Int_Int){ .is_ok = false, .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    FILE *fp;
    if (exclusive) {
        int fd = open(pbuf, O_CREAT | O_WRONLY | O_EXCL | O_CLOEXEC, 0666);
        if (fd < 0) return (RainRes_Int_Int){ .err = 1 };
        fp = fdopen(fd, "wb");
        if (!fp) close(fd);
    } else {
        fp = fopen(pbuf, "wb");
    }
    if (!fp) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    size_t nw = fwrite(cp, 1, clen, fp);
    if (fclose(fp) != 0 || nw != clen)
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)nw };
}
RainRes_Int_Int rain_file_write(const Rain_Bytes *path, const Rain_Bytes *content) {
    return rain_file_write_impl(path, content, false);
}
RainRes_Int_Int rain_file_write_new(const Rain_Bytes *path, const Rain_Bytes *content) {
    return rain_file_write_impl(path, content, true);
}
RainRes_Bytes_Int rain_file_read(const Rain_Bytes *path) {
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_read"))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) return rain_sim_vfs_read_bytes(path);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) return rain_mock_get(path, false);
    if (g_rain_caps.files_h != RAIN_CAP_OS)
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    struct stat st;
    if (stat(pbuf, &st) != 0 || !S_ISREG(st.st_mode))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    FILE *fp = fopen(pbuf, "rb");
    if (!fp) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    Rain_Bytes out; memset(&out, 0, sizeof(out)); uint8_t ch[4096];
    for (;;) {
        size_t nr = fread(ch, 1u, sizeof(ch), fp);
        if (nr > 0u) {
            uint32_t cur = rain_bytes_raw_len(&out);
            if ((uint64_t)cur + (uint64_t)nr > (uint64_t)RAIN_BYTES_MAX ||
                !rain_bytes_reserve(&out, cur + (uint32_t)nr)) {
                fclose(fp); rain_drop_Bytes(&out);
                return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
            }
            uint8_t *op = rain_bytes_mut_ptr(&out);
            memcpy(op + cur, ch, nr); op[cur + nr] = 0u;
            if (out.tag == RAIN_BYTES_HEAP_TAG)
                out.u.heap.len = cur + (uint32_t)nr;
            else out.tag = (uint8_t)(cur + (uint32_t)nr);
        }
        if (nr < sizeof(ch)) break;
    }
    bool fe = ferror(fp) != 0; fclose(fp);
    if (fe) { rain_drop_Bytes(&out);
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 }; }
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
int64_t rain_clock_now_ms(void) {
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.clock_h == RAIN_CAP_OS) return rain_sim_clock_now();
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) {
        if (rain_sim_fault(RAIN_SIM_CLOCK, "clock", "clock_jump")) {
            int64_t j = 0LL;
            g_rain_mock_clock_ms = __builtin_add_overflow(g_rain_mock_clock_ms, 5000LL,
                &j) ? INT64_MAX : j;
        }
        return g_rain_mock_clock_ms < 0LL ? 0LL : g_rain_mock_clock_ms;
    }
#endif
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK)
        return g_rain_mock_clock_ms < 0LL ? 0LL : g_rain_mock_clock_ms;
    if (g_rain_caps.clock_h != RAIN_CAP_OS) return 0LL;
    struct timespec ts; (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    int64_t ms = (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
    return ms < 0LL ? 0LL : ms;
}
static int64_t rain_ms_to_ns_sat(int64_t ms) {
    if (ms <= 0LL) return 0LL;
    if (ms > INT64_MAX / 1000000LL) return INT64_MAX;
    return ms * 1000000LL;
}
int64_t rain_clock_now_ns(void) {
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.clock_h == RAIN_CAP_OS || g_rain_caps.clock_h == RAIN_CAP_MOCK)
        return rain_ms_to_ns_sat(rain_clock_now_ms());
#endif
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK)
        return rain_ms_to_ns_sat(g_rain_mock_clock_ms);
    if (g_rain_caps.clock_h != RAIN_CAP_OS) return 0LL;
    struct timespec ts; (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    if (ts.tv_sec < 0) return 0LL;
    if ((int64_t)ts.tv_sec > (INT64_MAX - (int64_t)ts.tv_nsec) / 1000000000LL)
        return INT64_MAX;
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}
int rain_clock_tick(int64_t delta_ms) {
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) {
        int64_t nxt = 0LL;
        if (__builtin_add_overflow(g_rain_mock_clock_ms, delta_ms, &nxt))
            nxt = delta_ms < 0LL ? 0LL : INT64_MAX;
        g_rain_mock_clock_ms = nxt < 0LL ? 0LL : nxt;
    }
    return 0;
}
int64_t rain_process_id(void) {
#ifdef RAIN_SIM_MODE
    return 1;
#else
    return g_rain_caps.env_h == RAIN_CAP_OS ? (int64_t)getpid() : 1;
#endif
}
int rain_env_mock_set(const Rain_Bytes *k, const Rain_Bytes *v) {
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.env_h != RAIN_CAP_MOCK && g_rain_caps.env_h != RAIN_CAP_OS) return 0;
#else
    if (g_rain_caps.env_h != RAIN_CAP_MOCK) return 0;
#endif
    Rain_MockStore *store = rain_mock_current(true);
    Rain_Bytes data = rain_clone_Bytes(v);
    (void)pthread_mutex_lock(&g_rain_mock_mu);
    Rain_MockEntry *e = rain_mock_find_in(store, k, true, true);
    if (!e) {
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        rain_drop_Bytes(&data); return 0;
    }
    rain_drop_Bytes(&e->value); e->value = data;
    (void)pthread_mutex_unlock(&g_rain_mock_mu);
    return 0;
}
RainRes_Bytes_Int rain_env_get(const Rain_Bytes *k) {
    if (g_rain_caps.env_h == RAIN_CAP_MOCK) return rain_mock_get(k, true);
    if (g_rain_caps.env_h != RAIN_CAP_OS)
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };
#ifdef RAIN_SIM_MODE
    return rain_mock_get(k, true);
#else
    char kbuf[1025];
    if (!rain_cpath_copy(k, kbuf))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    const char *val = getenv(kbuf);
    if (!val) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    Rain_Bytes out;
    if (!rain_bytes_from_raw((const uint8_t *)val,
            (uint32_t)strlen(val), &out))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
#endif
}
_Thread_local int64_t g_rain_thread_stdio_bytes;
static inline int64_t *rain_current_stdio_bytes(void) {
    if (!rain_fiber_active()) return &g_rain_thread_stdio_bytes;
    return rain_fiber_local(RAIN_SLOT_STDIO, sizeof(int64_t), NULL, NULL);
}
#define g_rain_mock_stdio_bytes (*rain_current_stdio_bytes())
static int64_t rain_stdio_emit(FILE *fp, const Rain_Bytes *msg, bool nl) {
    uint32_t ml = rain_bytes_raw_len(msg);
    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {
        g_rain_mock_stdio_bytes += (int64_t)ml;
        return (int64_t)ml;
    }
    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return 0LL;
    flockfile(fp);
    bool ok = fwrite(rain_bytes_ptr(msg), 1, ml, fp) == ml &&
              (!nl || fputc('\n', fp) != EOF) && fflush(fp) == 0;
    funlockfile(fp);
    return ok ? (int64_t)ml : -1;
}
int64_t rain_stdio_write(const Rain_Bytes *msg) {
    return rain_stdio_emit(stdout, msg, true);
}
int64_t rain_stdio_write_raw(const Rain_Bytes *msg) {
    return rain_stdio_emit(stdout, msg, false);
}
int64_t rain_stdio_write_err(const Rain_Bytes *msg) {
    return rain_stdio_emit(stderr, msg, true);
}
int64_t rain_stdio_write_err_raw(const Rain_Bytes *msg) {
    return rain_stdio_emit(stderr, msg, false);
}
int64_t rain_stdio_mock_len(void) {
    return g_rain_mock_stdio_bytes;
}
