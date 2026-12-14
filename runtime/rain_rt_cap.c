#include "rain_rt_internal.h"

_Thread_local Rain_CapCtx g_rain_thread_caps;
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
    if (!env) { rain_vdir_note_parent(key, false);
        vacant->tick = g_rain_mock_clock_ms; }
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
RainRes_Int_Int rain_mock_file_write_raw(const Rain_Bytes *path,
                                                const uint8_t *buf, uint32_t len) {
    if (!rain_vdir_file_ok(path, false, false)) return (RainRes_Int_Int){ .err = 1 };
    Rain_Bytes data;
    if (!rain_bytes_from_raw(buf, len, &data)) return (RainRes_Int_Int){ .err = 2 };
    Rain_MockStore *store = rain_mock_current(true);
    (void)pthread_mutex_lock(&g_rain_mock_mu);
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
RainRes_Int_Int rain_file_write(const Rain_Bytes *path, const Rain_Bytes *content) {
    if (!rain_valid_path(path)) return (RainRes_Int_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_write"))
        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };
    uint32_t clen = rain_bytes_raw_len(content);
    const uint8_t *cp = rain_bytes_ptr(content);
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS)
        return rain_sim_vfs_write(path, cp, clen);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK)
        return rain_mock_file_write_raw(path, cp, clen);
    if (g_rain_caps.files_h != RAIN_CAP_OS)
        return (RainRes_Int_Int){ .is_ok = false, .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    FILE *fp = fopen(pbuf, "wb");
    if (!fp) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    size_t nw = fwrite(cp, 1, clen, fp);
    if (fclose(fp) != 0 || nw != clen)
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)nw };
}
RainRes_Bytes_Int rain_file_read(const Rain_Bytes *path) {
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_read"))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        uint8_t *tmp = (uint8_t *)malloc(65536u);
        if (!tmp) return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
        int64_t n = rain_sim_vfs_read(path, tmp, 65536u);
        if (n < 0) { free(tmp); return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 }; }
        Rain_Bytes out;
        bool ok = rain_bytes_from_raw(tmp, (uint32_t)n, &out); free(tmp);
        if (!ok) return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
    }
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) return rain_mock_get(path, false);
    if (g_rain_caps.files_h != RAIN_CAP_OS)
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    FILE *fp = fopen(pbuf, "rb");
    if (!fp) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    Rain_Bytes out; memset(&out, 0, sizeof(out)); uint8_t ch[4096];
    for (;;) {
        size_t nr = fread(ch, 1u, sizeof(ch), fp);
        if (nr > 0u) {
            uint32_t cur = rain_bytes_raw_len(&out);
            if (!rain_bytes_reserve(&out, cur + (uint32_t)nr)) {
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
    if (g_rain_caps.env_h != RAIN_CAP_MOCK) return 0;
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
}
_Thread_local int64_t g_rain_thread_stdio_bytes;
static inline int64_t *rain_current_stdio_bytes(void) {
    if (!rain_fiber_active()) return &g_rain_thread_stdio_bytes;
    return rain_fiber_local(RAIN_SLOT_STDIO, sizeof(int64_t), NULL, NULL);
}
#define g_rain_mock_stdio_bytes (*rain_current_stdio_bytes())
int64_t rain_stdio_write(const Rain_Bytes *msg) {
    uint32_t ml = rain_bytes_raw_len(msg);
    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {
        g_rain_mock_stdio_bytes += (int64_t)ml;
        return (int64_t)ml;
    }
    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return 0LL;
    flockfile(stdout);
    bool ok = fwrite(rain_bytes_ptr(msg), 1, ml, stdout) == ml &&
              fputc('\n', stdout) != EOF && fflush(stdout) == 0;
    funlockfile(stdout);
    return ok ? (int64_t)ml : -1;
}
int64_t rain_stdio_mock_len(void) {
    return g_rain_mock_stdio_bytes;
}

RainRes_Int_Int rain_bytes_byte_at(const Rain_Bytes *b, int64_t i) {
    uint32_t bl = rain_bytes_raw_len(b);
    if (i < 0 || (uint64_t)i >= (uint64_t)bl)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)rain_bytes_ptr(b)[i] };
}
bool rain_bytes_eq(const Rain_Bytes *a, const Rain_Bytes *b) {
    uint32_t al = rain_bytes_raw_len(a); uint32_t bl = rain_bytes_raw_len(b);
    return al == bl && (al == 0u || memcmp(rain_bytes_ptr(a), rain_bytes_ptr(b), al) == 0);
}
RainRes_Unit_Int rain_bytes_append(Rain_Bytes *d, const Rain_Bytes *s) {
    uint32_t dl = rain_bytes_raw_len(d); uint32_t sl = rain_bytes_raw_len(s);
    if ((uint64_t)dl + (uint64_t)sl > 16777216ull || !rain_bytes_reserve(d, dl + sl))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    uint8_t *dp = rain_bytes_mut_ptr(d);
    if (sl > 0u) memcpy(dp + dl, rain_bytes_ptr(s), sl);
    dp[dl + sl] = 0u;
    if (d->tag == RAIN_BYTES_HEAP_TAG) d->u.heap.len = dl + sl;
    else d->tag = (uint8_t)(dl + sl);
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Unit_Int rain_bytes_append_int(Rain_Bytes *d, int64_t n) {
    uint8_t digits[RAIN_DECIMAL_MAX];
    Rain_Slice text = rain_decimal(digits, n);
    assert(text.len > 0u);
    assert(text.len <= RAIN_DECIMAL_MAX);
    uint32_t length = rain_bytes_raw_len(d);
    assert(length <= 16777216u);
    if (!rain_bytes_reserve(d, length + text.len)) {
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    }
    uint8_t *dest = rain_bytes_mut_ptr(d);
    memcpy(dest + length, text.ptr, text.len);
    length += text.len;
    dest[length] = 0u;
    if (d->tag == RAIN_BYTES_HEAP_TAG) d->u.heap.len = length;
    else d->tag = (uint8_t)length;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Bytes_Int rain_bytes_from_slice(Rain_Slice s) {
    Rain_Bytes b;
    if (!rain_bytes_from_raw(s.ptr, s.len, &b))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = b };
}
bool rain_slice_eq_bytes(Rain_Slice s, const Rain_Bytes *b) {
    uint32_t bl = rain_bytes_raw_len(b);
    return s.len == bl && (s.len == 0u || memcmp(s.ptr, rain_bytes_ptr(b), s.len) == 0);
}
RainRes_Int_Int rain_slice_find_byte(Rain_Slice s, int64_t start, int64_t ch) {
    if (start < 0 || (uint64_t)start >= (uint64_t)s.len || ch < 0 || ch > 255)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    for (uint32_t i = (uint32_t)start; i < s.len; i++) {
        if (s.ptr[i] == (uint8_t)ch)
            return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)i };
    }
    return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
}
RainRes_Int_Int rain_slice_parse_int(Rain_Slice s) {
    if (s.len == 0u) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    uint32_t i = 0u; bool neg = false;
    if (s.ptr[0] == '-') { neg = true; i = 1u; }
    if (i >= s.len) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    int64_t acc = 0;
    for (; i < s.len; i++) {
        if (s.ptr[i] < '0' || s.ptr[i] > '9')
            return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
        int64_t d = (int64_t)(s.ptr[i] - '0');
        if (__builtin_mul_overflow(acc, 10, &acc) ||
            __builtin_add_overflow(acc, neg ? -d : d, &acc))
            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    }
    return (RainRes_Int_Int){ .is_ok = true, .ok = acc };
}

bool rain_buf_grow(Rain_ByteBuf *b, uint32_t add) {
    uint64_t need = (uint64_t)b->len + (uint64_t)add;
    if (need <= (uint64_t)b->cap) return true;
    if (need > 16777216ull) return false;
    if (rain_sim_fault(RAIN_SIM_OOM, "oom", "buf_grow")) return false;
    uint64_t nc = b->cap == 0u ? 16ull : (uint64_t)b->cap;
    while (nc < need) nc *= 2ull;
    if (nc > 16777216ull) nc = 16777216ull;
    bool was_null = (b->data == NULL);
    uint8_t *np = (uint8_t *)realloc(b->data, (size_t)nc);
    if (!np) return false;
    if (was_null) rain_alloc_inc();
    b->data = np; b->cap = (uint32_t)nc; return true;
}
