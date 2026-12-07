#include "rainc.h"

static void emit_cap_context_hdr(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\nenum { RAIN_CAP_NONE = 0, RAIN_CAP_OS = 1, RAIN_CAP_EVENT = 2, "
               "RAIN_CAP_MOCK = 3 };\n");
    fprintf(o, "typedef struct { int net_h; int files_h; int clock_h; int env_h; "
               "int stdio_h; } Rain_CapCtx;\n");
    fprintf(o, "__attribute__((weak)) _Thread_local Rain_CapCtx g_rain_caps = "
               "{ 0, 0, 0, 0, 0 };\n");
    fprintf(o, "static void rain_cu_cap(void *p) { g_rain_caps = *(Rain_CapCtx *)p; }\n");
    fprintf(o, "static inline int64_t rain_net_handler_kind(void) {\n");
    fprintf(o, "    return (int64_t)g_rain_caps.net_h;\n}\n");
}

static void emit_cap_context_and_net(FILE *o) {
    assert(o != NULL);
    emit_cap_context_hdr(o);
    fprintf(o, "static inline RainRes_Bytes_Int rain_net_roundtrip_blocking("
               "const Rain_Bytes *in) {\n");
    fprintf(o, "    int fds[2] = {-1, -1};\n");
    fprintf(o, "    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    ssize_t wr = write(fds[0], in->data, in->len);\n");
    fprintf(o, "    if (wr < 0 || (uint32_t)wr != in->len) {\n");
    fprintf(o, "        close(fds[0]); close(fds[1]);\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    Rain_Bytes out; memset(&out, 0, sizeof(out)); uint32_t got = 0u;\n");
    fprintf(o, "    while (got < in->len) {\n");
    fprintf(o, "        ssize_t n = read(fds[1], out.data + got, in->len - got);\n");
    fprintf(o, "        if (n <= 0) { close(fds[0]); close(fds[1]);\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = false, .err = 3 }; }\n");
    fprintf(o, "        got += (uint32_t)n;\n    }\n");
    fprintf(o, "    out.len = got; close(fds[0]); close(fds[1]);\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_net_roundtrip_evented("
               "const Rain_Bytes *in) {\n");
    fprintf(o, "    int fds[2] = {-1, -1};\n");
    fprintf(o, "    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    (void)fcntl(fds[0], F_SETFL, O_NONBLOCK);\n");
    fprintf(o, "    (void)fcntl(fds[1], F_SETFL, O_NONBLOCK);\n");
    fprintf(o, "    ssize_t wr = write(fds[0], in->data, in->len);\n");
    fprintf(o, "    if (wr < 0 || (uint32_t)wr != in->len) {\n");
    fprintf(o, "        close(fds[0]); close(fds[1]);\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    Rain_Bytes out; memset(&out, 0, sizeof(out));\n");
    fprintf(o, "#ifdef __APPLE__\n    int kq = kqueue();\n");
    fprintf(o, "    if (kq < 0) { close(fds[0]); close(fds[1]);\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 4 }; }\n");
    fprintf(o, "    struct kevent ev, oev;\n");
    fprintf(o, "    EV_SET(&ev, fds[1], EVFILT_READ, EV_ADD | EV_ONESHOT, 0, 0, NULL);\n");
    fprintf(o, "    (void)kevent(kq, &ev, 1, &oev, 1, NULL); close(kq);\n");
    fprintf(o, "#elif defined(__linux__)\n    int ep = epoll_create1(EPOLL_CLOEXEC);\n");
    fprintf(o, "    if (ep < 0) { close(fds[0]); close(fds[1]);\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 4 }; }\n");
    fprintf(o, "    struct epoll_event ev; memset(&ev, 0, sizeof(ev));\n");
    fprintf(o, "    ev.events = EPOLLIN | EPOLLONESHOT;\n");
    fprintf(o, "    if (epoll_ctl(ep, EPOLL_CTL_ADD, fds[1], &ev) == 0)\n");
    fprintf(o, "        (void)epoll_wait(ep, &ev, 1, 5000);\n    close(ep);\n#endif\n");
    fprintf(o, "    uint32_t got = 0u;\n");
    fprintf(o, "    while (got < in->len) {\n");
    fprintf(o, "        ssize_t n = read(fds[1], out.data + got, in->len - got);\n");
    fprintf(o, "        if (n <= 0) { close(fds[0]); close(fds[1]);\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = false, .err = 3 }; }\n");
    fprintf(o, "        got += (uint32_t)n;\n    }\n");
    fprintf(o, "    out.len = got; close(fds[0]); close(fds[1]);\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_net_loopback_roundtrip("
               "const Rain_Bytes *in) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_NET, \"net\", \"net_loopback\"))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 11 };\n");
    fprintf(o, "    if (g_rain_caps.net_h == RAIN_CAP_MOCK)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = true, .ok = *in };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.net_h == RAIN_CAP_EVENT || "
               "g_rain_caps.net_h == RAIN_CAP_OS)\n");
    fprintf(o, "        return rain_sim_loopback_echo(in);\n");
    fprintf(o, "#endif\n");
    fprintf(o, "    if (g_rain_caps.net_h == RAIN_CAP_EVENT)\n");
    fprintf(o, "        return rain_net_roundtrip_evented(in);\n");
    fprintf(o, "    if (g_rain_caps.net_h == RAIN_CAP_OS)\n");
    fprintf(o, "        return rain_net_roundtrip_blocking(in);\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };\n}\n");
}

static void emit_tcp_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Bytes_Int rain_tcp_echo_roundtrip("
               "const Rain_Bytes *in) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_NET, \"net\", \"tcp_echo\"))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 11 };\n");
    fprintf(o, "    if (g_rain_caps.net_h == RAIN_CAP_MOCK)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = true, .ok = *in };\n");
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
    fprintf(o, "#ifdef SO_NOSIGPIPE\n    int sp1 = 1;\n");
    fprintf(o, "    (void)setsockopt(cli, SOL_SOCKET, SO_NOSIGPIPE, &sp1, sizeof(sp1));\n"
               "#endif\n");
    fprintf(o, "#ifdef MSG_NOSIGNAL\n    int sfl = MSG_NOSIGNAL;\n"
               "#else\n    int sfl = 0;\n#endif\n");
    fprintf(o, "    ssize_t wr = send(cli, in->data, in->len, sfl);\n");
    fprintf(o, "    Rain_Bytes out; memset(&out, 0, sizeof(out)); uint32_t got = 0u;\n");
    fprintf(o, "    if (wr == (ssize_t)in->len) {\n");
    fprintf(o, "        while (got < in->len) {\n");
    fprintf(o, "            ssize_t n = recv(acc, out.data + got, in->len - got, 0);\n");
    fprintf(o, "            if (n <= 0) break; got += (uint32_t)n;\n        }\n    }\n");
    fprintf(o, "    close(acc); close(cli); close(srv);\n");
    fprintf(o, "    if (got != in->len)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 5 };\n");
    fprintf(o, "    out.len = got; return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
}

static void emit_file_sync_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline bool rain_cpath_copy(const Rain_Bytes *p, char out[1025]) {\n");
    fprintf(o, "    if (p->len == 0u || p->len > 1024u) return false;\n");
    fprintf(o, "    if (memchr(p->data, 0, p->len) != NULL) return false;\n");
    fprintf(o, "    memcpy(out, p->data, p->len); out[p->len] = '\\0'; return true;\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_mock_file_write("
               "const Rain_Bytes *path, const Rain_Bytes *content) {\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 16u; i++) {\n");
    fprintf(o, "        if (g_rain_mock_files[i].used && "
               "rain_bytes_eq_raw(&g_rain_mock_files[i].path, path)) {\n");
    fprintf(o, "            g_rain_mock_files[i].data = *content;\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = true, "
               ".ok = (int64_t)content->len };\n        }\n    }\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 16u; i++) {\n");
    fprintf(o, "        if (!g_rain_mock_files[i].used) {\n");
    fprintf(o, "            g_rain_mock_files[i] = (Rain_MockFile){ *path, *content, true };\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = true, "
               ".ok = (int64_t)content->len };\n        }\n    }\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_mock_file_read(const Rain_Bytes *path) {\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 16u; i++) {\n");
    fprintf(o, "        if (g_rain_mock_files[i].used && "
               "rain_bytes_eq_raw(&g_rain_mock_files[i].path, path))\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = true, "
               ".ok = g_rain_mock_files[i].data };\n    }\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_file_sync(const Rain_Bytes *path) {\n");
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
    fprintf(o, "    int fd = open(pbuf, O_RDONLY);\n");
    fprintf(o, "    if (fd < 0) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    int rc = fsync(fd); close(fd);\n");
    fprintf(o, "    if (rc != 0) return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
}

static void emit_files_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\ntypedef struct { Rain_Bytes path; Rain_Bytes data; bool used; } "
               "Rain_MockFile;\n");
    fprintf(o, "__attribute__((weak)) _Thread_local Rain_MockFile g_rain_mock_files[16];\n");
    fprintf(o, "static inline bool rain_bytes_eq_raw(const Rain_Bytes *a, "
               "const Rain_Bytes *b) {\n");
    fprintf(o, "    return a->len == b->len && "
               "(a->len == 0u || memcmp(a->data, b->data, a->len) == 0);\n}\n");
    emit_file_sync_runtime(o);
    fprintf(o, "static inline RainRes_Int_Int rain_file_write("
               "const Rain_Bytes *path, const Rain_Bytes *content) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_write\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS)\n");
    fprintf(o, "        return rain_sim_vfs_write(path, content->data, content->len);\n#endif\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_MOCK)\n");
    fprintf(o, "        return rain_mock_file_write(path, content);\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"wb\");\n");
    fprintf(o, "    if (!fp) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    size_t nw = fwrite(content->data, 1, content->len, fp);\n");
    fprintf(o, "    if (fclose(fp) != 0 || nw != content->len)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)nw };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_file_read(const Rain_Bytes *path) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_read\"))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS) {\n");
    fprintf(o, "        Rain_Bytes out; memset(&out, 0, sizeof(out));\n");
    fprintf(o, "        int64_t n = rain_sim_vfs_read(path, out.data, 1024u);\n");
    fprintf(o, "        if (n < 0) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "        out.len = (uint32_t)n;\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n    }\n#endif\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_MOCK) return rain_mock_file_read(path);\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"rb\");\n");
    fprintf(o, "    if (!fp) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    Rain_Bytes out; memset(&out, 0, sizeof(out));\n");
    fprintf(o, "    out.len = (uint32_t)fread(out.data, 1, 1024u, fp);\n");
    fprintf(o, "    bool fe = ferror(fp) != 0; fclose(fp);\n");
    fprintf(o, "    if (fe) return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
}

static void emit_clock_env_stdio_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\n__attribute__((weak)) _Thread_local int64_t g_rain_mock_clock_ms = 1000LL;\n");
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
    fprintf(o, "typedef struct { Rain_Bytes k; Rain_Bytes v; bool used; } Rain_MockEnv;\n");
    fprintf(o, "__attribute__((weak)) _Thread_local Rain_MockEnv g_rain_mock_env[16];\n");
    fprintf(o, "static inline int rain_env_mock_set(const Rain_Bytes *k, const Rain_Bytes *v) {\n");
    fprintf(o, "    if (g_rain_caps.env_h != RAIN_CAP_MOCK) return 0;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 16u; i++) {\n");
    fprintf(o, "        if (g_rain_mock_env[i].used && "
               "rain_bytes_eq_raw(&g_rain_mock_env[i].k, k)) {\n");
    fprintf(o, "            g_rain_mock_env[i].v = *v; return 0;\n        }\n    }\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 16u; i++) {\n");
    fprintf(o, "        if (!g_rain_mock_env[i].used) {\n");
    fprintf(o, "            g_rain_mock_env[i] = (Rain_MockEnv){ *k, *v, true }; return 0;\n");
    fprintf(o, "        }\n    }\n    return 0;\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_env_get(const Rain_Bytes *k) {\n");
    fprintf(o, "    if (g_rain_caps.env_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        for (uint32_t i = 0u; i < 16u; i++) {\n");
    fprintf(o, "            if (g_rain_mock_env[i].used && "
               "rain_bytes_eq_raw(&g_rain_mock_env[i].k, k))\n");
    fprintf(o, "                return (RainRes_Bytes_Int){ .is_ok = true, "
               ".ok = g_rain_mock_env[i].v };\n        }\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n    }\n");
    fprintf(o, "    if (g_rain_caps.env_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char kbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(k, kbuf))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    const char *val = getenv(kbuf);\n");
    fprintf(o, "    if (!val) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, "
               ".ok = rain_bytes_lit(val, (uint32_t)strlen(val)) };\n}\n");
    fprintf(o, "__attribute__((weak)) _Thread_local int64_t g_rain_mock_stdio_bytes = 0LL;\n");
    fprintf(o, "static inline int64_t rain_stdio_write(const Rain_Bytes *msg) {\n");
    fprintf(o, "    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        g_rain_mock_stdio_bytes += (int64_t)msg->len;\n");
    fprintf(o, "        return (int64_t)msg->len;\n    }\n");
    fprintf(o, "    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return 0LL;\n");
    fprintf(o, "    fwrite(msg->data, 1, msg->len, stdout); putchar('\\n');\n");
    fprintf(o, "    return (int64_t)msg->len;\n}\n");
    fprintf(o, "static inline int64_t rain_stdio_mock_len(void) {\n");
    fprintf(o, "    return g_rain_mock_stdio_bytes;\n}\n");
}

void emit_cap_runtime(FILE *o) {
    assert(o != NULL);
    emit_cap_context_and_net(o);
    emit_tcp_runtime(o);
    emit_files_runtime(o);
    emit_clock_env_stdio_runtime(o);
}
