#include "rainc.h"

static void emit_cap_context_hdr(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\nenum { RAIN_CAP_NONE = 0, RAIN_CAP_OS = 1, RAIN_CAP_EVENT = 2, "
               "RAIN_CAP_MOCK = 3 };\n");
    fprintf(o, "typedef struct Rain_SignalFrame Rain_SignalFrame;\n");
    fprintf(o, "typedef struct { int net_h; int files_h; int clock_h; int env_h; "
               "int stdio_h; int entropy_h; int process_h; int signal_h; "
               "Rain_SignalFrame *sig_frame; } Rain_CapCtx;\n");
    fputs("__attribute__((weak)) _Thread_local Rain_CapCtx g_rain_thread_caps;\n"
          "static inline Rain_CapCtx *rain_current_caps(void) {\n"
          "    if (!rain_fiber_active()) return &g_rain_thread_caps;\n"
          "    return rain_fiber_local(RAIN_SLOT_CAPS, sizeof(Rain_CapCtx), NULL, NULL);\n"
          "}\n"
          "#define g_rain_caps (*rain_current_caps())\n"
          "static inline bool rain_socket_evented(void) {\n"
          "    return rain_fiber_active() || g_rain_caps.net_h == RAIN_CAP_EVENT;\n}\n", o);
    fprintf(o, "static void rain_cu_cap(void *p) { g_rain_caps = *(Rain_CapCtx *)p; }\n");
    fprintf(o, "static inline int64_t rain_net_handler_kind(void) {\n");
    fprintf(o, "    return (int64_t)g_rain_caps.net_h;\n}\n");
}

static void emit_cap_context_and_net(FILE *o) {
    assert(o != NULL);
    emit_cap_context_hdr(o);
    fputs(
        "static inline int rain_event_wait_fd(int fd, bool want_wr, int64_t ms);\n"
        "static int rain_loopback_copy(int tx, int rx, const Rain_Bytes *in, Rain_Bytes *out,\n"
        "                              bool evented) {\n"
        "    uint32_t len = rain_bytes_raw_len(in), sent = 0u, got = 0u;\n"
        "    if (!rain_bytes_reserve(out, len)) return 2;\n"
        "    const uint8_t *src = rain_bytes_ptr(in);\n"
        "    uint8_t *dst = rain_bytes_mut_ptr(out);\n"
        "    while (got < len) {\n"
        "        bool writing = got == sent;\n"
        "        uint32_t chunk = len - sent < 1024u ? len - sent : 1024u;\n"
        "        ssize_t n;\n"
        "        if (writing) n = send(tx, src + sent, chunk, 0);\n"
        "        else n = recv(rx, dst + got, sent - got, 0);\n"
        "        if (n > 0) {\n"
        "            if (writing) sent += (uint32_t)n;\n"
        "            else got += (uint32_t)n;\n"
        "            continue;\n"
        "        }\n"
        "        if (n < 0 && errno == EINTR) continue;\n"
        "        if (n < 0 && evented && (errno == EAGAIN || errno == EWOULDBLOCK) &&\n"
        "            rain_event_wait_fd(writing ? tx : rx, writing, 5000) > 0) continue;\n"
        "        return writing ? 2 : 3;\n"
        "    }\n"
        "    dst[got] = 0u;\n"
        "    if (out->tag == RAIN_BYTES_HEAP_TAG) out->u.heap.len = got;\n"
        "    else out->tag = (uint8_t)got;\n"
        "    return 0;\n"
        "}\n", o);
    fputs(
        "static RainRes_Bytes_Int rain_net_roundtrip(const Rain_Bytes *in, bool evented) {\n"
        "    int fds[2];\n"
        "    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)\n"
        "        return (RainRes_Bytes_Int){ .err = 1 };\n"
        "    Rain_Bytes out = {0};\n"
        "    int err = 4;\n"
        "    if (!evented || (fcntl(fds[0], F_SETFL, O_NONBLOCK) == 0 &&\n"
        "                     fcntl(fds[1], F_SETFL, O_NONBLOCK) == 0))\n"
        "        err = rain_loopback_copy(fds[0], fds[1], in, &out, evented);\n"
        "    close(fds[0]); close(fds[1]);\n"
        "    if (err) { rain_drop_Bytes(&out); return (RainRes_Bytes_Int){ .err = err }; }\n"
        "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n"
        "}\n", o);
    fprintf(o, "static inline RainRes_Bytes_Int rain_net_loopback_roundtrip("
               "const Rain_Bytes *in) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_NET, \"net\", \"net_loopback\"))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 11 };\n");
    fprintf(o, "    if (g_rain_caps.net_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        Rain_Bytes cp; if (!rain_clone_try_Bytes(in, &cp))\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = true, .ok = cp };\n    }\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.net_h == RAIN_CAP_EVENT || "
               "g_rain_caps.net_h == RAIN_CAP_OS)\n");
    fprintf(o, "        return rain_sim_loopback_echo(in);\n");
    fprintf(o, "#endif\n");
    fprintf(o, "    if (g_rain_caps.net_h == RAIN_CAP_EVENT || g_rain_caps.net_h == RAIN_CAP_OS)\n"
               "        return rain_net_roundtrip(in, rain_socket_evented());\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };\n}\n");
}

static void emit_tcp_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Bytes_Int rain_tcp_echo_roundtrip("
               "const Rain_Bytes *in) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_NET, \"net\", \"tcp_echo\"))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 11 };\n");
    fprintf(o, "    if (g_rain_caps.net_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        Rain_Bytes cp; if (!rain_clone_try_Bytes(in, &cp))\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = true, .ok = cp };\n    }\n");
    fprintf(o, "    if (g_rain_caps.net_h == RAIN_CAP_NONE)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_loopback_echo(in);\n#endif\n");
    fprintf(o, "    int srv = socket(AF_INET, SOCK_STREAM, 0);\n");
    fprintf(o, "    if (srv < 0) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    struct sockaddr_in addr; memset(&addr, 0, sizeof(addr));\n");
    fprintf(o, "    addr.sin_family = AF_INET; addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);\n");
    fprintf(o, "    addr.sin_port = 0;\n");
    fprintf(o, "    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0 ||\n");
    fprintf(o, "        listen(srv, 4) != 0) {\n");
    fprintf(o, "        close(srv); return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    }\n");
    fprintf(o, "    socklen_t alen = sizeof(addr);\n");
    fprintf(o, "    if (getsockname(srv, (struct sockaddr *)&addr, &alen) != 0) {\n");
    fprintf(o, "        close(srv); return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    }\n");
    fprintf(o, "    int cli = socket(AF_INET, SOCK_STREAM, 0);\n");
    fprintf(o, "    if (cli < 0 || connect(cli, (struct sockaddr *)&addr, alen) != 0) {\n");
    fprintf(o, "        if (cli >= 0) close(cli); close(srv);\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 3 };\n    }\n");
    fprintf(o, "    int acc = accept(srv, NULL, NULL);\n");
    fprintf(o, "    if (acc < 0) { close(cli); close(srv);\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 4 }; }\n");
    fputs(
        "    Rain_Bytes out = {0};\n"
        "    int err = rain_loopback_copy(cli, acc, in, &out, false);\n"
        "    close(acc); close(cli); close(srv);\n"
        "    if (err) { rain_drop_Bytes(&out); return (RainRes_Bytes_Int){ .err = err }; }\n"
        "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n"
        "}\n", o);
}

static void emit_mock_store_lifecycle(FILE *o) {
    assert(o != NULL);
    fputs(
        "static inline bool rain_bytes_eq(const Rain_Bytes *a, const Rain_Bytes *b);\n"
        "__attribute__((weak)) _Thread_local int64_t g_rain_thread_clock_ms = 1000LL;\n"
        "static inline int64_t *rain_current_mock_clock(void) {\n"
        "    static const int64_t start = 1000LL;\n"
        "    if (!rain_fiber_active()) return &g_rain_thread_clock_ms;\n"
        "    return rain_fiber_local(RAIN_SLOT_CLOCK, sizeof(start), &start, NULL);\n"
        "}\n"
        "#define g_rain_mock_clock_ms (*rain_current_mock_clock())\n"
        "typedef struct { Rain_Bytes key, value; int64_t tick; uint32_t refs;\n"
        "    bool used; } Rain_MockEntry;\n"
        "typedef struct { _Atomic uint32_t refs; Rain_MockEntry files[16], env[16]; }\n"
        "    Rain_MockStore;\n"
        "__attribute__((weak)) pthread_mutex_t g_rain_mock_mu = PTHREAD_MUTEX_INITIALIZER;\n"
        "__attribute__((weak)) pthread_key_t g_rain_mock_key;\n"
        "__attribute__((weak)) pthread_once_t g_rain_mock_once = PTHREAD_ONCE_INIT;\n"
        "static void rain_mock_clear(Rain_MockEntry *entry) {\n"
        "    rain_drop_Bytes(&entry->key); rain_drop_Bytes(&entry->value);\n"
        "    entry->used = false;\n"
        "}\n", o);
    fputs(
        "static void rain_mock_unlink(Rain_MockEntry *e) {\n"
        "    rain_vdir_note_parent(&e->key, false);\n"
        "    rain_drop_Bytes(&e->key); e->used = false;\n"
        "    if (!e->refs) rain_drop_Bytes(&e->value);\n"
        "}\n"
        "static void rain_mock_store_release(Rain_MockStore *store) {\n"
        "    if (!store) return;\n"
        "    if (atomic_fetch_sub(&store->refs, 1u) != 1u) return;\n"
        "    for (uint32_t i = 0; i < 16u; i++) {\n"
        "        rain_mock_clear(&store->files[i]); rain_mock_clear(&store->env[i]);\n"
        "    }\n"
        "    free(store);\n"
        "}\n"
        "static void rain_mock_destroy(void *ptr) {\n"
        "    rain_mock_store_release((Rain_MockStore *)ptr);\n"
        "}\n", o);
    fputs(
        "static void rain_mock_at_exit(void) {\n"
        "    Rain_MockStore *store = pthread_getspecific(g_rain_mock_key);\n"
        "    (void)pthread_setspecific(g_rain_mock_key, NULL);\n"
        "    rain_mock_destroy(store);\n"
        "}\n", o);
    fputs(
        "static void rain_mock_init(void) {\n"
        "    if (pthread_key_create(&g_rain_mock_key, rain_mock_destroy) != 0) abort();\n"
        "    if (atexit(rain_mock_at_exit) != 0) abort();\n"
        "}\n", o);
}

static void emit_mock_store(FILE *o) {
    assert(o != NULL);
    emit_mock_store_lifecycle(o);
    fputs(
        "static Rain_MockStore *rain_mock_current(bool create) {\n"
        "    if (rain_fiber_active()) {\n"
        "        Rain_MockStore *st = rain_fiber_local(RAIN_SLOT_STORE,\n"
        "            sizeof(Rain_MockStore), NULL, rain_mock_destroy);\n"
        "        if (atomic_load(&st->refs) == 0u) atomic_store(&st->refs, 1u);\n"
        "        return st;\n"
        "    }\n"
        "    if (pthread_once(&g_rain_mock_once, rain_mock_init) != 0) abort();\n"
        "    Rain_MockStore *store = pthread_getspecific(g_rain_mock_key);\n"
        "    if (!store && create) {\n"
        "        store = calloc(1, sizeof(*store));\n"
        "        if (!store) return NULL;\n"
        "        atomic_init(&store->refs, 1u);\n"
        "        if (pthread_setspecific(g_rain_mock_key, store) != 0) { free(store); "
               "return NULL; }\n"
        "    }\n"
        "    return store;\n"
        "}\n"
        "static Rain_MockEntry *rain_mock_find_in(Rain_MockStore *store,\n"
        "    const Rain_Bytes *key, bool env, bool create) {\n"
        "    if (!store) return NULL;\n"
        "    Rain_MockEntry *entries = env ? store->env : store->files, *vacant = NULL;\n"
        "    for (uint32_t i = 0; i < 16u; i++) {\n"
        "        Rain_MockEntry *e = &entries[i];\n"
        "        if (e->used && rain_bytes_eq(&e->key, key)) return e;\n"
        "        if (!e->used && !e->refs && !vacant) vacant = e;\n"
        "    }\n"
        "    if (!create || !vacant) return NULL;\n"
        "    if (env) vacant->key = rain_clone_Bytes(key);\n"
        "    else if (!rain_clone_try_Bytes(key, &vacant->key)) return NULL;\n"
        "    if (!env) { rain_vdir_note_parent(key, false);\n"
        "        vacant->tick = g_rain_mock_clock_ms; }\n"
        "    vacant->used = true; return vacant;\n"
        "}\n", o);
    fputs(
        "static RainRes_Bytes_Int rain_mock_get(const Rain_Bytes *key, bool env) {\n"
        "    Rain_MockStore *store = rain_mock_current(false);\n"
        "    (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "    Rain_MockEntry *e = rain_mock_find_in(store, key, env, false);\n"
        "    if (!e) {\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        return (RainRes_Bytes_Int){ .err = 1 };\n"
        "    }\n"
        "    Rain_Bytes out;\n"
        "    bool ok = rain_clone_try_Bytes(&e->value, &out);\n"
        "    (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "    if (!ok) return (RainRes_Bytes_Int){ .err = 2 };\n"
        "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n"
        "}\n", o);
}

static void emit_file_sync_runtime(FILE *o) {
    assert(o != NULL);
    fputs(
        "static inline bool rain_valid_path(const Rain_Bytes *p) {\n"
        "    uint32_t n = rain_bytes_raw_len(p);\n"
        "    return n > 0u && n <= 1024u && !memchr(rain_bytes_ptr(p), 0, n);\n"
        "}\n", o);
    fputs(
        "static inline bool rain_cpath_copy(const Rain_Bytes *p, char out[1025]) {\n"
        "    if (!rain_valid_path(p)) return false;\n"
        "    uint32_t n = rain_bytes_raw_len(p);\n"
        "    memcpy(out, rain_bytes_ptr(p), n); out[n] = 0; return true;\n"
        "}\n", o);
    fputs(
        "static RainRes_Int_Int rain_mock_file_write_raw(const Rain_Bytes *path,\n"
        "                                                const uint8_t *buf, uint32_t len) {\n"
        "    if (!rain_vdir_file_ok(path, false, false)) return (RainRes_Int_Int){ .err = 1 };\n"
        "    Rain_Bytes data;\n"
        "    if (!rain_bytes_from_raw(buf, len, &data)) return (RainRes_Int_Int){ .err = 2 };\n"
        "    Rain_MockStore *store = rain_mock_current(true);\n"
        "    (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "    Rain_MockEntry *e = rain_mock_find_in(store, path, false, true);\n"
        "    if (!e) {\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        rain_drop_Bytes(&data); return (RainRes_Int_Int){ .err = 2 };\n"
        "    }\n"
        "    rain_drop_Bytes(&e->value); e->value = data; e->tick = g_rain_mock_clock_ms;\n"
        "    (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)len };\n"
        "}\n", o);
    fprintf(o, "static inline RainRes_Unit_Int rain_file_sync(const Rain_Bytes *path) {\n");
    fputs("    if (!rain_valid_path(path)) return (RainRes_Unit_Int){ .err = 1 };\n", o);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_sync\"))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS) return rain_sim_vfs_sync(path);\n");
    fprintf(o, "#endif\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_MOCK)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    int fd; do { fd = open(pbuf, O_RDONLY); } while (fd < 0 && errno == EINTR);\n");
    fprintf(o, "    if (fd < 0) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    int rc; do { rc = fsync(fd); } while (rc < 0 && errno == EINTR); close(fd);\n");
    fprintf(o, "    if (rc != 0) return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
}

static void emit_files_runtime(FILE *o) {
    assert(o != NULL);
    emit_mock_store(o);
    emit_file_sync_runtime(o);
    fprintf(o, "static inline RainRes_Int_Int rain_file_write("
               "const Rain_Bytes *path, const Rain_Bytes *content) {\n");
    fputs("    if (!rain_valid_path(path)) return (RainRes_Int_Int){ .err = 1 };\n", o);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_write\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "    uint32_t clen = rain_bytes_raw_len(content);\n");
    fprintf(o, "    const uint8_t *cp = rain_bytes_ptr(content);\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS)\n");
    fprintf(o, "        return rain_sim_vfs_write(path, cp, clen);\n#endif\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_MOCK)\n");
    fprintf(o, "        return rain_mock_file_write_raw(path, cp, clen);\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"wb\");\n");
    fprintf(o, "    if (!fp) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    size_t nw = fwrite(cp, 1, clen, fp);\n");
    fprintf(o, "    if (fclose(fp) != 0 || nw != clen)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)nw };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_file_read(const Rain_Bytes *path) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_read\"))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS) {\n");
    fprintf(o, "        uint8_t *tmp = (uint8_t *)malloc(65536u);\n");
    fprintf(o, "        if (!tmp) return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "        int64_t n = rain_sim_vfs_read(path, tmp, 65536u);\n");
    fprintf(o, "        if (n < 0) { free(tmp); "
               "return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "        Rain_Bytes out;\n");
    fprintf(o, "        bool ok = rain_bytes_from_raw(tmp, (uint32_t)n, &out); free(tmp);\n");
    fprintf(o, "        if (!ok) return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n    }\n#endif\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_MOCK) return rain_mock_get(path, "
               "false);\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"rb\");\n");
    fprintf(o, "    if (!fp) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    Rain_Bytes out; memset(&out, 0, sizeof(out)); uint8_t ch[4096];\n");
    fprintf(o, "    for (;;) {\n");
    fprintf(o, "        size_t nr = fread(ch, 1u, sizeof(ch), fp);\n");
    fprintf(o, "        if (nr > 0u) {\n");
    fprintf(o, "            uint32_t cur = rain_bytes_raw_len(&out);\n");
    fprintf(o, "            if (!rain_bytes_reserve(&out, cur + (uint32_t)nr)) {\n");
    fprintf(o, "                fclose(fp); rain_drop_Bytes(&out);\n");
    fprintf(o, "                return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "            }\n            uint8_t *op = rain_bytes_mut_ptr(&out);\n");
    fprintf(o, "            memcpy(op + cur, ch, nr); op[cur + nr] = 0u;\n");
    fprintf(o, "            if (out.tag == RAIN_BYTES_HEAP_TAG)\n"
               "                out.u.heap.len = cur + (uint32_t)nr;\n");
    fprintf(o, "            else out.tag = (uint8_t)(cur + (uint32_t)nr);\n        }\n");
    fprintf(o, "        if (nr < sizeof(ch)) break;\n    }\n");
    fprintf(o, "    bool fe = ferror(fp) != 0; fclose(fp);\n");
    fprintf(o, "    if (fe) { rain_drop_Bytes(&out);\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 }; }\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
}

static void emit_env_stdio_runtime(FILE *o) {
    assert(o != NULL);
    fputs("static inline int64_t rain_process_id(void) {\n", o);
    fputs("#ifdef RAIN_SIM_MODE\n    return 1;\n#else\n", o);
    fputs("    return g_rain_caps.env_h == RAIN_CAP_OS ? (int64_t)getpid() : 1;\n#endif\n}\n", o);
    fputs(
        "static inline int rain_env_mock_set(const Rain_Bytes *k, const Rain_Bytes *v) {\n"
        "    if (g_rain_caps.env_h != RAIN_CAP_MOCK) return 0;\n"
        "    Rain_MockStore *store = rain_mock_current(true);\n"
        "    Rain_Bytes data = rain_clone_Bytes(v);\n"
        "    (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "    Rain_MockEntry *e = rain_mock_find_in(store, k, true, true);\n"
        "    if (!e) {\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        rain_drop_Bytes(&data); return 0;\n"
        "    }\n"
        "    rain_drop_Bytes(&e->value); e->value = data;\n"
        "    (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "    return 0;\n"
        "}\n", o);
    fputs(
        "static inline RainRes_Bytes_Int rain_env_get(const Rain_Bytes *k) {\n"
        "    if (g_rain_caps.env_h == RAIN_CAP_MOCK) return rain_mock_get(k, true);\n", o);
    fprintf(o, "    if (g_rain_caps.env_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char kbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(k, kbuf))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    const char *val = getenv(kbuf);\n");
    fprintf(o, "    if (!val) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    Rain_Bytes out;\n");
    fprintf(o, "    if (!rain_bytes_from_raw((const uint8_t *)val,\n"
               "            (uint32_t)strlen(val), &out))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
    fputs("__attribute__((weak)) _Thread_local int64_t g_rain_thread_stdio_bytes;\n"
          "static inline int64_t *rain_current_stdio_bytes(void) {\n"
          "    if (!rain_fiber_active()) return &g_rain_thread_stdio_bytes;\n"
          "    return rain_fiber_local(RAIN_SLOT_STDIO, sizeof(int64_t), NULL, NULL);\n"
          "}\n"
          "#define g_rain_mock_stdio_bytes (*rain_current_stdio_bytes())\n", o);
    fprintf(o, "static inline int64_t rain_stdio_write(const Rain_Bytes *msg) {\n");
    fprintf(o, "    uint32_t ml = rain_bytes_raw_len(msg);\n");
    fprintf(o, "    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        g_rain_mock_stdio_bytes += (int64_t)ml;\n");
    fprintf(o, "        return (int64_t)ml;\n    }\n");
    fprintf(o, "    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return 0LL;\n");
    fputs("    flockfile(stdout);\n"
          "    bool ok = fwrite(rain_bytes_ptr(msg), 1, ml, stdout) == ml &&\n"
          "              fputc('\\n', stdout) != EOF && fflush(stdout) == 0;\n"
          "    funlockfile(stdout);\n"
          "    return ok ? (int64_t)ml : -1;\n}\n", o);
    fprintf(o, "static inline int64_t rain_stdio_mock_len(void) {\n");
    fprintf(o, "    return g_rain_mock_stdio_bytes;\n}\n");
}

static void emit_clock_env_stdio_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline int64_t rain_clock_now_ms(void) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.clock_h == RAIN_CAP_OS) return rain_sim_clock_now();\n");
    fprintf(o, "    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        if (rain_sim_fault(RAIN_SIM_CLOCK, \"clock\", \"clock_jump\")) {\n");
    fprintf(o, "            int64_t j = 0LL;\n");
    fprintf(o, "            g_rain_mock_clock_ms = __builtin_add_overflow("
               "g_rain_mock_clock_ms, 5000LL, &j) ? INT64_MAX : j;\n        }\n");
    fprintf(o, "        return g_rain_mock_clock_ms < 0LL ? 0LL : g_rain_mock_clock_ms;\n    }\n");
    fprintf(o, "#endif\n");
    fprintf(o, "    if (g_rain_caps.clock_h == RAIN_CAP_MOCK)\n");
    fprintf(o, "        return g_rain_mock_clock_ms < 0LL ? 0LL : g_rain_mock_clock_ms;\n");
    fprintf(o, "    if (g_rain_caps.clock_h != RAIN_CAP_OS) return 0LL;\n");
    fprintf(o, "    struct timespec ts; (void)clock_gettime(CLOCK_MONOTONIC, &ts);\n");
    fprintf(o, "    int64_t ms = (int64_t)ts.tv_sec * 1000LL + "
               "(int64_t)(ts.tv_nsec / 1000000L);\n");
    fprintf(o, "    return ms < 0LL ? 0LL : ms;\n}\n");
    fprintf(o, "static inline int rain_clock_tick(int64_t delta_ms) {\n");
    fprintf(o, "    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        int64_t nxt = 0LL;\n");
    fprintf(o, "        if (__builtin_add_overflow(g_rain_mock_clock_ms, delta_ms, &nxt))\n");
    fprintf(o, "            nxt = delta_ms < 0LL ? 0LL : INT64_MAX;\n");
    fprintf(o, "        g_rain_mock_clock_ms = nxt < 0LL ? 0LL : nxt;\n    }\n");
    fprintf(o, "    return 0;\n}\n");
    emit_env_stdio_runtime(o);
}

void emit_cap_runtime(FILE *o) {
    assert(o != NULL);
    emit_cap_context_and_net(o);
    emit_tcp_runtime(o);
    emit_files_runtime(o);
    emit_clock_env_stdio_runtime(o);
}
