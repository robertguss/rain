#include "rainc.h"

static void emit_cap_context_and_net(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\nenum { RAIN_CAP_NONE = 0, RAIN_CAP_OS = 1, RAIN_CAP_EVENT = 2, "
               "RAIN_CAP_MOCK = 3 };\n");
    fprintf(o, "typedef struct { int net_h; int files_h; int clock_h; int env_h; "
               "int stdio_h; } Rain_CapCtx;\n");
    fprintf(o, "static _Thread_local Rain_CapCtx g_rain_caps = { 0, 0, 0, 0, 0 };\n");
    fprintf(o, "static inline int64_t rain_net_handler_kind(void) {\n");
    fprintf(o, "    return (int64_t)g_rain_caps.net_h;\n}\n");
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
    fprintf(o, "    (void)kevent(kq, &ev, 1, &oev, 1, NULL); close(kq);\n#endif\n");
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
    fprintf(o, "    ssize_t wr = send(cli, in->data, in->len, 0);\n");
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

static void emit_sim_vfs_runtime(FILE *o) {
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "typedef struct { Rain_Bytes path; uint8_t data[4096]; uint32_t len; bool used; }"
               " Rain_SimFile;\n");
    fprintf(o, "static Rain_SimFile g_rain_sim_files[32];\n");
    fprintf(o, "static inline RainRes_Int_Int rain_sim_vfs_write("
               "const Rain_Bytes *path, const uint8_t *buf, uint32_t len) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    uint32_t n = len > 4096u ? 4096u : len;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (g_rain_sim_files[i].used && "
               "rain_bytes_eq_raw(&g_rain_sim_files[i].path, path)) {\n");
    fprintf(o, "            if (n > 0u) memcpy(g_rain_sim_files[i].data, buf, n);\n");
    fprintf(o, "            g_rain_sim_files[i].len = n;\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n };\n"
               "        }\n    }\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (!g_rain_sim_files[i].used) {\n");
    fprintf(o, "            g_rain_sim_files[i].path = *path; g_rain_sim_files[i].used = true;\n");
    fprintf(o, "            if (n > 0u) memcpy(g_rain_sim_files[i].data, buf, n);\n");
    fprintf(o, "            g_rain_sim_files[i].len = n;\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n };\n"
               "        }\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n}\n");
    fprintf(o, "static inline int64_t rain_sim_vfs_read("
               "const Rain_Bytes *path, uint8_t *out, uint32_t cap) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (g_rain_sim_files[i].used && "
               "rain_bytes_eq_raw(&g_rain_sim_files[i].path, path)) {\n");
    fprintf(o, "            uint32_t n = g_rain_sim_files[i].len > cap ? cap "
               ": g_rain_sim_files[i].len;\n");
    fprintf(o, "            if (n > 0u) memcpy(out, g_rain_sim_files[i].data, n);\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (int64_t)n;\n        }\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n    return -1;\n}\n#endif\n");
}

static void emit_files_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\ntypedef struct { Rain_Bytes path; Rain_Bytes data; bool used; } "
               "Rain_MockFile;\n");
    fprintf(o, "static _Thread_local Rain_MockFile g_rain_mock_files[16];\n");
    fprintf(o, "static inline bool rain_bytes_eq_raw(const Rain_Bytes *a, "
               "const Rain_Bytes *b) {\n");
    fprintf(o, "    return a->len == b->len && "
               "(a->len == 0u || memcmp(a->data, b->data, a->len) == 0);\n}\n");
    emit_sim_vfs_runtime(o);
    fprintf(o, "static inline RainRes_Int_Int rain_file_write("
               "const Rain_Bytes *path, const Rain_Bytes *content) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_write\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS)\n");
    fprintf(o, "        return rain_sim_vfs_write(path, content->data, content->len);\n#endif\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        for (uint32_t i = 0u; i < 16u; i++) {\n");
    fprintf(o, "            if (g_rain_mock_files[i].used && "
               "rain_bytes_eq_raw(&g_rain_mock_files[i].path, path)) {\n");
    fprintf(o, "                g_rain_mock_files[i].data = *content;\n");
    fprintf(o, "                return (RainRes_Int_Int){ .is_ok = true, "
               ".ok = (int64_t)content->len };\n            }\n        }\n");
    fprintf(o, "        for (uint32_t i = 0u; i < 16u; i++) {\n");
    fprintf(o, "            if (!g_rain_mock_files[i].used) {\n");
    fprintf(o, "                g_rain_mock_files[i] = "
               "(Rain_MockFile){ *path, *content, true };\n");
    fprintf(o, "                return (RainRes_Int_Int){ .is_ok = true, "
               ".ok = (int64_t)content->len };\n            }\n        }\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025]; memcpy(pbuf, path->data, path->len); pbuf[path->len] = 0;\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"wb\");\n");
    fprintf(o, "    if (!fp) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    size_t nw = fwrite(content->data, 1, content->len, fp); fclose(fp);\n");
    fprintf(o, "    if (nw != content->len)\n");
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
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        for (uint32_t i = 0u; i < 16u; i++) {\n");
    fprintf(o, "            if (g_rain_mock_files[i].used && "
               "rain_bytes_eq_raw(&g_rain_mock_files[i].path, path))\n");
    fprintf(o, "                return (RainRes_Bytes_Int){ .is_ok = true, "
               ".ok = g_rain_mock_files[i].data };\n        }\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n    }\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025]; memcpy(pbuf, path->data, path->len); pbuf[path->len] = 0;\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"rb\");\n");
    fprintf(o, "    if (!fp) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    Rain_Bytes out; memset(&out, 0, sizeof(out));\n");
    fprintf(o, "    out.len = (uint32_t)fread(out.data, 1, 1024u, fp); fclose(fp);\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
}

static void emit_clock_env_stdio_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\nstatic _Thread_local int64_t g_rain_mock_clock_ms = 1000LL;\n");
    fprintf(o, "static inline int64_t rain_clock_now_ms(void) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.clock_h == RAIN_CAP_OS) return rain_sim_clock_now();\n");
    fprintf(o, "    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        if (rain_sim_fault(RAIN_SIM_CLOCK, \"clock\", \"clock_jump\"))\n");
    fprintf(o, "            g_rain_mock_clock_ms += 5000LL;\n");
    fprintf(o, "        return g_rain_mock_clock_ms;\n    }\n");
    fprintf(o, "#endif\n");
    fprintf(o, "    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) return g_rain_mock_clock_ms;\n");
    fprintf(o, "    if (g_rain_caps.clock_h != RAIN_CAP_OS) return -1LL;\n");
    fprintf(o, "    struct timespec ts; (void)clock_gettime(CLOCK_MONOTONIC, &ts);\n");
    fprintf(o, "    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);\n}\n");
    fprintf(o, "static inline int rain_clock_tick(int64_t delta_ms) {\n");
    fprintf(o, "    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) g_rain_mock_clock_ms += delta_ms;\n");
    fprintf(o, "    return 0;\n}\n");
    fprintf(o, "typedef struct { Rain_Bytes k; Rain_Bytes v; bool used; } Rain_MockEnv;\n");
    fprintf(o, "static _Thread_local Rain_MockEnv g_rain_mock_env[16];\n");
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
    fprintf(o, "    char kbuf[1025]; memcpy(kbuf, k->data, k->len); kbuf[k->len] = 0;\n");
    fprintf(o, "    const char *val = getenv(kbuf);\n");
    fprintf(o, "    if (!val) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, "
               ".ok = rain_bytes_lit(val, (uint32_t)strlen(val)) };\n}\n");
    fprintf(o, "static _Thread_local int64_t g_rain_mock_stdio_bytes = 0LL;\n");
    fprintf(o, "static inline int64_t rain_stdio_write(const Rain_Bytes *msg) {\n");
    fprintf(o, "    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        g_rain_mock_stdio_bytes += (int64_t)msg->len;\n");
    fprintf(o, "        return (int64_t)msg->len;\n    }\n");
    fprintf(o, "    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return -1LL;\n");
    fprintf(o, "    fwrite(msg->data, 1, msg->len, stdout); putchar('\\n');\n");
    fprintf(o, "    return (int64_t)msg->len;\n}\n");
    fprintf(o, "static inline int64_t rain_stdio_mock_len(void) {\n");
    fprintf(o, "    return g_rain_mock_stdio_bytes;\n}\n");
}

static void emit_sim_mask_helpers(FILE *o) {
    fprintf(o, "static void rain_sim_parse_mask(const char *m) {\n");
    fprintf(o, "    memset(g_rain_sim_mask, 0, sizeof(g_rain_sim_mask));\n");
    fprintf(o, "    if (!m) return;\n");
    fprintf(o, "    if (m[0] == '0' && (m[1] == 'x' || m[1] == 'X')) m += 2;\n");
    fprintf(o, "    size_t len = strlen(m);\n");
    fprintf(o, "    for (size_t i = 0u; i < len && i < 256u; i++) {\n");
    fprintf(o, "        char c = m[len - 1u - i]; uint64_t v = 0ull;\n");
    fprintf(o, "        if (c >= '0' && c <= '9') v = (uint64_t)(c - '0');\n");
    fprintf(o, "        else if (c >= 'a' && c <= 'f') v = (uint64_t)(c - 'a' + 10);\n");
    fprintf(o, "        else if (c >= 'A' && c <= 'F') v = (uint64_t)(c - 'A' + 10);\n");
    fprintf(o, "        else continue;\n");
    fprintf(o, "        g_rain_sim_mask[i / 16u] |= (v << ((i %% 16u) * 4u));\n    }\n}\n");
    fprintf(o, "static void rain_sim_fprint_mask(FILE *fp, const uint64_t w[16]) {\n");
    fprintf(o, "    int hi = 15;\n");
    fprintf(o, "    while (hi > 0 && w[hi] == 0ull) hi--;\n");
    fprintf(o, "    fprintf(fp, \"0x%%llx\", (unsigned long long)w[hi]);\n");
    fprintf(o, "    for (int k = hi - 1; k >= 0; k--)\n");
    fprintf(o, "        fprintf(fp, \"%%016llx\", (unsigned long long)w[k]);\n}\n");
}

static void emit_sim_runtime_core(FILE *o) {
    fprintf(o, "\nenum { RAIN_SIM_NET = 1u, RAIN_SIM_FILES = 2u, RAIN_SIM_CLOCK = 4u, "
               "RAIN_SIM_OOM = 8u, RAIN_SIM_SCHED = 16u, RAIN_SIM_EV_MAX = 1024u };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "static pthread_mutex_t g_rain_sim_mu = PTHREAD_MUTEX_INITIALIZER;\n");
    fprintf(o, "static bool g_rain_sim_inited = false;\n");
    fprintf(o, "static uint64_t g_rain_sim_fault_rng = 0x9e3779b97f4a7c15ull;\n");
    fprintf(o, "static uint64_t g_rain_sim_sched_rng = 0xbf58476d1ce4e5b9ull;\n");
    fprintf(o, "static uint32_t g_rain_sim_kinds = 0u;\n");
    fprintf(o, "static uint32_t g_rain_sim_rate = 20u;\n");
    fprintf(o, "static bool g_rain_sim_use_mask = false;\n");
    fprintf(o, "static uint64_t g_rain_sim_mask[16];\n");
    fprintf(o, "static uint32_t g_rain_sim_events = 0u;\n");
    fprintf(o, "static uint64_t g_rain_sim_fired_mask[16];\n");
    fprintf(o, "static uint32_t g_rain_sim_fired_cnt = 0u;\n");
    fprintf(o, "static int64_t g_rain_sim_clock = 1000LL;\n");
    fprintf(o, "static const char *g_rain_sim_ev_kind[RAIN_SIM_EV_MAX];\n");
    fprintf(o, "static const char *g_rain_sim_ev_op[RAIN_SIM_EV_MAX];\n");
    emit_sim_mask_helpers(o);
    fprintf(o, "static void rain_sim_dump_trace(void) {\n");
    fprintf(o, "    fprintf(stderr, \"RAIN_SIM_TRACE:{\\\"events\\\":%%u,\\\"faults\\\":%%u,"
               "\\\"mask\\\":\\\"\", g_rain_sim_events, g_rain_sim_fired_cnt);\n");
    fprintf(o, "    rain_sim_fprint_mask(stderr, g_rain_sim_fired_mask);\n");
    fprintf(o, "    fprintf(stderr, \"\\\",\\\"fired\\\":[\");\n");
    fprintf(o, "    bool first = true;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < RAIN_SIM_EV_MAX && i < g_rain_sim_events; i++) {\n");
    fprintf(o, "        if (((g_rain_sim_fired_mask[i / 64u] >> (i %% 64u)) & 1ull) != 0ull) {\n");
    fprintf(o, "            fprintf(stderr, \"%%s{\\\"event\\\":%%u,\\\"kind\\\":\\\"%%s\\\","
               "\\\"op\\\":\\\"%%s\\\"}\", first ? \"\" : \",\", i, "
               "g_rain_sim_ev_kind[i], g_rain_sim_ev_op[i]);\n");
    fprintf(o, "            first = false;\n        }\n    }\n");
    fprintf(o, "    fprintf(stderr, \"]}\\n\");\n}\n");
    fprintf(o, "static void rain_sim_init_locked(void) {\n");
    fprintf(o, "    if (g_rain_sim_inited) return;\n    g_rain_sim_inited = true;\n");
    fprintf(o, "    const char *s = getenv(\"RAIN_SIM_SEED\");\n");
    fprintf(o, "    uint64_t seed = (s && s[0]) ? (uint64_t)strtoull(s, NULL, 0) : 1ull;\n");
    fprintf(o, "    g_rain_sim_fault_rng = seed ^ 0x9e3779b97f4a7c15ull;\n");
    fprintf(o, "    g_rain_sim_sched_rng = seed ^ 0xbf58476d1ce4e5b9ull;\n");
    fprintf(o, "    const char *f = getenv(\"RAIN_SIM_FAULTS\");\n");
    fprintf(o, "    if (f) {\n");
    fprintf(o, "        if (strstr(f, \"net\")) g_rain_sim_kinds |= RAIN_SIM_NET;\n");
    fprintf(o, "        if (strstr(f, \"files\")) g_rain_sim_kinds |= RAIN_SIM_FILES;\n");
    fprintf(o, "        if (strstr(f, \"clock\")) g_rain_sim_kinds |= RAIN_SIM_CLOCK;\n");
    fprintf(o, "        if (strstr(f, \"oom\")) g_rain_sim_kinds |= RAIN_SIM_OOM;\n");
    fprintf(o, "        if (strstr(f, \"sched\")) g_rain_sim_kinds |= RAIN_SIM_SCHED;\n    }\n");
    fprintf(o, "    const char *r = getenv(\"RAIN_SIM_RATE\");\n");
    fprintf(o, "    if (r && r[0]) g_rain_sim_rate = (uint32_t)strtoul(r, NULL, 10);\n");
    fprintf(o, "    const char *m = getenv(\"RAIN_SIM_FAULT_MASK\");\n");
    fprintf(o, "    if (m && m[0]) { g_rain_sim_use_mask = true; rain_sim_parse_mask(m); }\n");
    fprintf(o, "    g_rain_sim_clock = 1000LL + (int64_t)(seed %% 10000ull);\n");
    fprintf(o, "    (void)atexit(rain_sim_dump_trace);\n}\n");
}

void emit_sim_runtime(FILE *o) {
    assert(o != NULL);
    emit_sim_runtime_core(o);
    fprintf(o, "static inline uint64_t rain_sim_step_rng(uint64_t *st) {\n");
    fprintf(o, "    uint64_t z = (*st += 0x9e3779b97f4a7c15ull);\n");
    fprintf(o, "    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;\n");
    fprintf(o, "    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;\n");
    fprintf(o, "    return z ^ (z >> 31);\n}\n");
    fprintf(o, "static inline bool rain_sim_fault_locked(uint32_t kind, "
               "const char *kn, const char *op) {\n");
    fprintf(o, "    rain_sim_init_locked();\n");
    fprintf(o, "    if ((g_rain_sim_kinds & kind) == 0u && !g_rain_sim_use_mask) return false;\n");
    fprintf(o, "    uint32_t ev = g_rain_sim_events++;\n");
    fprintf(o, "    if (ev < RAIN_SIM_EV_MAX) {\n");
    fprintf(o, "        g_rain_sim_ev_kind[ev] = kn; g_rain_sim_ev_op[ev] = op;\n    }\n");
    fprintf(o, "    bool fire = g_rain_sim_use_mask\n");
    fprintf(o, "        ? (ev < RAIN_SIM_EV_MAX && "
               "(((g_rain_sim_mask[ev / 64u] >> (ev %% 64u)) & 1ull) != 0ull))\n");
    fprintf(o, "        : ((rain_sim_step_rng(&g_rain_sim_fault_rng) %% 100ull) < "
               "(uint64_t)g_rain_sim_rate);\n");
    fprintf(o, "    if (fire) {\n");
    fprintf(o, "        g_rain_sim_fired_cnt += 1u;\n");
    fprintf(o, "        if (ev < RAIN_SIM_EV_MAX)\n");
    fprintf(o, "            g_rain_sim_fired_mask[ev / 64u] |= (1ull << (ev %% 64u));\n    }\n");
    fprintf(o, "    return fire;\n}\n");
    fprintf(o, "static inline bool rain_sim_fault(uint32_t kind, "
               "const char *kn, const char *op) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    bool f = rain_sim_fault_locked(kind, kn, op);\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return f;\n}\n");
    fprintf(o, "static inline void rain_sim_jitter(void) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();\n");
    fprintf(o, "    bool y = ((g_rain_sim_kinds & RAIN_SIM_SCHED) != 0u) && "
               "((rain_sim_step_rng(&g_rain_sim_sched_rng) & 1ull) != 0ull);\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    if (y) (void)sched_yield();\n}\n");
    fprintf(o, "static inline int64_t rain_sim_clock_now(void) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();\n");
    fprintf(o, "    g_rain_sim_clock += 1LL + "
               "(int64_t)(rain_sim_step_rng(&g_rain_sim_sched_rng) %% 25ull);\n");
    fprintf(o, "    if (rain_sim_fault_locked(RAIN_SIM_CLOCK, \"clock\", \"clock_jump\"))\n");
    fprintf(o, "        g_rain_sim_clock += 5000LL;\n");
    fprintf(o, "    int64_t t = g_rain_sim_clock;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return t;\n}\n");
    fprintf(o, "static inline void rain_sim_shuffle_u32(uint32_t *arr, uint32_t n) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();\n");
    fprintf(o, "    if ((g_rain_sim_kinds & RAIN_SIM_SCHED) != 0u) {\n");
    fprintf(o, "        for (uint32_t i = n; i > 1u; i--) {\n");
    fprintf(o, "            uint32_t j = (uint32_t)(rain_sim_step_rng(&g_rain_sim_sched_rng) "
               "%% (uint64_t)i);\n");
    fprintf(o, "            uint32_t tmp = arr[i - 1u]; arr[i - 1u] = arr[j]; arr[j] = tmp;\n");
    fprintf(o, "        }\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n}\n");
    fprintf(o, "#else\n");
    fprintf(o, "#define rain_sim_fault(k, kn, op) (false)\n");
    fprintf(o, "#define rain_sim_jitter() ((void)0)\n");
    fprintf(o, "#define rain_sim_shuffle_u32(a, n) ((void)(a), (void)(n))\n");
    fprintf(o, "#endif\n");
}

void emit_cap_runtime(FILE *o) {
    assert(o != NULL);
    emit_cap_context_and_net(o);
    emit_tcp_runtime(o);
    emit_files_runtime(o);
    emit_clock_env_stdio_runtime(o);
}
