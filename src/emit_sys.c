#include "rainc.h"
#include <string.h>

static void emit_bytes_slice_ext_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\nstatic inline RainRes_Int_Int rain_bytes_byte_at("
               "const Rain_Bytes *b, int64_t i) {\n");
    fprintf(o, "    if (i < 0 || (uint64_t)i >= (uint64_t)b->len)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)b->data[i] };\n}\n");
    fprintf(o, "static inline bool rain_bytes_eq(const Rain_Bytes *a, const Rain_Bytes *b) {\n");
    fprintf(o, "    return a->len == b->len && (a->len == 0u || "
               "memcmp(a->data, b->data, a->len) == 0);\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_bytes_append("
               "Rain_Bytes *d, const Rain_Bytes *s) {\n");
    fprintf(o, "    if ((uint64_t)d->len + (uint64_t)s->len > 1024u)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    if (s->len > 0u) memcpy(d->data + d->len, s->data, s->len);\n");
    fprintf(o, "    d->len += s->len;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_bytes_append_int("
               "Rain_Bytes *d, int64_t n) {\n");
    fprintf(o, "    char tmp[32]; int k = snprintf(tmp, sizeof(tmp), \"%%lld\", (long long)n);\n");
    fprintf(o, "    if (k <= 0 || (uint64_t)d->len + (uint64_t)k > 1024u)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    memcpy(d->data + d->len, tmp, (size_t)k); d->len += (uint32_t)k;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_bytes_from_slice(Rain_Slice s) {\n");
    fprintf(o, "    if (s.len > 1024u)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    Rain_Bytes b; memset(&b, 0, sizeof(b));\n");
    fprintf(o, "    if (s.len > 0u) memcpy(b.data, s.ptr, s.len); b.len = s.len;\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = b };\n}\n");
    fprintf(o, "static inline bool rain_slice_eq_bytes(Rain_Slice s, const Rain_Bytes *b) {\n");
    fprintf(o, "    return s.len == b->len && (s.len == 0u || "
               "memcmp(s.ptr, b->data, s.len) == 0);\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_slice_find_byte("
               "Rain_Slice s, int64_t start, int64_t ch) {\n");
    fprintf(o, "    if (start < 0 || ch < 0 || ch > 255)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    for (uint32_t i = (uint32_t)start; i < s.len; i++) {\n");
    fprintf(o, "        if (s.ptr[i] == (uint8_t)ch)\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)i };\n    }\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_slice_parse_int(Rain_Slice s) {\n");
    fprintf(o, "    if (s.len == 0u) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    uint32_t i = 0u; bool neg = false;\n");
    fprintf(o, "    if (s.ptr[0] == '-') { neg = true; i = 1u; }\n");
    fprintf(o, "    if (i >= s.len) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    int64_t acc = 0;\n");
    fprintf(o, "    for (; i < s.len; i++) {\n");
    fprintf(o, "        if (s.ptr[i] < '0' || s.ptr[i] > '9')\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "        int64_t d = (int64_t)(s.ptr[i] - '0');\n");
    fprintf(o, "        if (__builtin_mul_overflow(acc, 10, &acc) ||\n");
    fprintf(o, "            __builtin_add_overflow(acc, neg ? -d : d, &acc))\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = acc };\n}\n");
}

static void emit_bytebuf_alloc_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\nstatic inline bool rain_buf_grow(Rain_ByteBuf *b, uint32_t add) {\n");
    fprintf(o, "    uint64_t need = (uint64_t)b->len + (uint64_t)add;\n");
    fprintf(o, "    if (need <= (uint64_t)b->cap) return true;\n");
    fprintf(o, "    if (need > 16777216ull) return false;\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"buf_grow\")) return false;\n");
    fprintf(o, "    uint64_t nc = b->cap == 0u ? 16ull : (uint64_t)b->cap;\n");
    fprintf(o, "    while (nc < need) nc *= 2ull;\n");
    fprintf(o, "    if (nc > 16777216ull) nc = 16777216ull;\n");
    fprintf(o, "    bool was_null = (b->data == NULL);\n");
    fprintf(o, "    uint8_t *np = (uint8_t *)realloc(b->data, (size_t)nc);\n");
    fprintf(o, "    if (!np) return false;\n");
    fprintf(o, "    if (was_null) rain_alloc_inc();\n");
    fprintf(o, "    b->data = np; b->cap = (uint32_t)nc; return true;\n}\n");
    fprintf(o, "static inline RainRes_ByteBuf_Int rain_buf_new(int64_t cap) {\n");
    fprintf(o, "    if (cap <= 0 || cap > 16777216)\n");
    fprintf(o, "        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"buf_new\"))\n");
    fprintf(o, "        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    uint8_t *p = (uint8_t *)calloc((size_t)cap, 1u);\n");
    fprintf(o, "    if (!p) return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_ByteBuf_Int){ .is_ok = true,\n");
    fprintf(o, "        .ok = { .data = p, .len = 0u, .cap = (uint32_t)cap } };\n}\n");
    fprintf(o, "static inline int rain_buf_free(Rain_ByteBuf b) {\n");
    fprintf(o, "    if (b.data) rain_alloc_dec();\n");
    fprintf(o, "    free(b.data); return 0;\n}\n");
}

static void emit_bytebuf_runtime(FILE *o) {
    assert(o != NULL);
    emit_bytebuf_alloc_runtime(o);
    fprintf(o, "static inline int64_t rain_buf_len(const Rain_ByteBuf *b) {\n");
    fprintf(o, "    return (int64_t)b->len;\n}\n");
    fprintf(o, "static inline int64_t rain_buf_cap(const Rain_ByteBuf *b) {\n");
    fprintf(o, "    return (int64_t)b->cap;\n}\n");
    fprintf(o, "static inline int rain_buf_clear(Rain_ByteBuf *b) { b->len = 0u; return 0; }\n");
    fprintf(o, "static inline RainRes_Int_Int rain_buf_byte_at("
               "const Rain_ByteBuf *b, int64_t i) {\n");
    fprintf(o, "    if (i < 0 || (uint64_t)i >= (uint64_t)b->len)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)b->data[i] };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_buf_push_byte(Rain_ByteBuf *b, int64_t v) {\n");
    fprintf(o, "    if (v < 0 || v > 255 || !rain_buf_grow(b, 1u))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    b->data[b->len++] = (uint8_t)v;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_buf_append_bytes("
               "Rain_ByteBuf *b, const Rain_Bytes *s) {\n");
    fprintf(o, "    if (!rain_buf_grow(b, s->len))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    if (s->len > 0u) memcpy(b->data + b->len, s->data, s->len);\n");
    fprintf(o, "    b->len += s->len;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_buf_append_slice("
               "Rain_ByteBuf *b, Rain_Slice s) {\n");
    fprintf(o, "    if (!rain_buf_grow(b, s.len))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    if (s.len > 0u) memcpy(b->data + b->len, s.ptr, s.len);\n");
    fprintf(o, "    b->len += s.len;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_buf_append_int("
               "Rain_ByteBuf *b, int64_t n) {\n");
    fprintf(o, "    char tmp[32]; int k = snprintf(tmp, sizeof(tmp), \"%%lld\", (long long)n);\n");
    fprintf(o, "    if (k <= 0 || !rain_buf_grow(b, (uint32_t)k))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    memcpy(b->data + b->len, tmp, (size_t)k); b->len += (uint32_t)k;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Slice_Int rain_buf_slice("
               "const Rain_ByteBuf *b, int64_t s, int64_t n) {\n");
    fprintf(o, "    if (s < 0 || n < 0 || (uint64_t)s + (uint64_t)n > (uint64_t)b->len)\n");
    fprintf(o, "        return (RainRes_Slice_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Slice_Int){ .is_ok = true,\n");
    fprintf(o, "        .ok = { .ptr = b->data + (uint32_t)s, .len = (uint32_t)n } };\n}\n");
}

static void emit_file_buf_and_args_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\n__attribute__((weak)) int g_rain_argc = 0;\n");
    fprintf(o, "__attribute__((weak)) char **g_rain_argv = NULL;\n");
    fprintf(o, "static inline int64_t rain_args_count(void) {\n");
    fprintf(o, "    if (g_rain_caps.env_h == RAIN_CAP_OS) return (int64_t)g_rain_argc;\n");
    fprintf(o, "    return 0;\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_args_get(int64_t idx) {\n");
    fprintf(o, "    if (g_rain_caps.env_h != RAIN_CAP_OS || idx < 0 || idx >= g_rain_argc)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    const char *s = g_rain_argv[idx];\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true,\n");
    fprintf(o, "        .ok = rain_bytes_lit(s, (uint32_t)strlen(s)) };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_file_write_buf("
               "const Rain_Bytes *path, const Rain_ByteBuf *b) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_write_buf\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS)\n");
    fprintf(o, "        return rain_sim_vfs_write(path, b->data, b->len);\n#endif\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        Rain_Bytes tmp; memset(&tmp, 0, sizeof(tmp));\n");
    fprintf(o, "        tmp.len = b->len > 1024u ? 1024u : b->len;\n");
    fprintf(o, "        if (tmp.len > 0u) memcpy(tmp.data, b->data, tmp.len);\n");
    fprintf(o, "        return rain_file_write(path, &tmp);\n    }\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025]; memcpy(pbuf, path->data, path->len); pbuf[path->len] = 0;\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"wb\");\n");
    fprintf(o, "    if (!fp) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    size_t nw = fwrite(b->data, 1u, b->len, fp); fclose(fp);\n");
    fprintf(o, "    if (nw != b->len) return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)nw };\n}\n");
    fprintf(o, "static inline RainRes_ByteBuf_Int rain_file_read_buf("
               "const Rain_Bytes *path, int64_t cap) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_read_buf\"))\n");
    fprintf(o, "        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "    RainRes_ByteBuf_Int rb = rain_buf_new(cap);\n");
    fprintf(o, "    if (!rb.is_ok) return rb;\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS) {\n");
    fprintf(o, "        int64_t n = rain_sim_vfs_read(path, rb.ok.data, rb.ok.cap);\n");
    fprintf(o, "        if (n < 0) { (void)rain_buf_free(rb.ok);\n");
    fprintf(o, "            return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "        rb.ok.len = (uint32_t)n; return rb;\n    }\n#endif\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {\n");
    fprintf(o, "        RainRes_Bytes_Int rd = rain_file_read(path);\n");
    fprintf(o, "        if (!rd.is_ok) { (void)rain_buf_free(rb.ok);\n");
    fprintf(o, "            return (RainRes_ByteBuf_Int){ .is_ok = false, .err = rd.err }; }\n");
    fprintf(o, "        uint32_t n = rd.ok.len > rb.ok.cap ? rb.ok.cap : rd.ok.len;\n");
    fprintf(o, "        if (n > 0u) memcpy(rb.ok.data, rd.ok.data, n); rb.ok.len = n;\n");
    fprintf(o, "        return rb;\n    }\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS) { (void)rain_buf_free(rb.ok);\n");
    fprintf(o, "        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 9 }; }\n");
    fprintf(o, "    char pbuf[1025]; memcpy(pbuf, path->data, path->len); pbuf[path->len] = 0;\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"rb\");\n");
    fprintf(o, "    if (!fp) { (void)rain_buf_free(rb.ok);\n");
    fprintf(o, "        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    rb.ok.len = (uint32_t)fread(rb.ok.data, 1u, rb.ok.cap, fp); fclose(fp);\n");
    fprintf(o, "    return rb;\n}\n");
}

static void emit_tcp_socket_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\nstatic inline RainRes_TcpListener_Int rain_tcp_listen(int64_t port) {\n");
    fprintf(o, "    if (g_rain_caps.net_h != RAIN_CAP_OS && "
               "g_rain_caps.net_h != RAIN_CAP_EVENT)\n");
    fprintf(o, "        return (RainRes_TcpListener_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_listen(port);\n#endif\n");
    fprintf(o, "    int fd = socket(AF_INET, SOCK_STREAM, 0);\n");
    fprintf(o, "    if (fd < 0) return (RainRes_TcpListener_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    int one = 1; (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, "
               "sizeof(one));\n");
    fprintf(o, "    struct sockaddr_in a; memset(&a, 0, sizeof(a));\n");
    fprintf(o, "    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);\n");
    fprintf(o, "    a.sin_port = htons((uint16_t)port);\n");
    fprintf(o, "    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || "
               "listen(fd, 16) != 0) {\n");
    fprintf(o, "        close(fd); return (RainRes_TcpListener_Int)"
               "{ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    }\n");
    fprintf(o, "    socklen_t alen = sizeof(a);\n");
    fprintf(o, "    (void)getsockname(fd, (struct sockaddr *)&a, &alen);\n");
    fprintf(o, "    return (RainRes_TcpListener_Int){ .is_ok = true,\n");
    fprintf(o, "        .ok = { .fd = fd, .port = ntohs(a.sin_port) } };\n}\n");
    fprintf(o, "static inline int64_t rain_tcp_local_port(const Rain_TcpListener *l) {\n");
    fprintf(o, "    return (int64_t)l->port;\n}\n");
    fprintf(o, "static inline RainRes_TcpStream_Int rain_tcp_accept("
               "const Rain_TcpListener *l) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_accept(l);\n#endif\n");
    fprintf(o, "    int cfd = accept(l->fd, NULL, NULL);\n");
    fprintf(o, "    if (cfd < 0) return (RainRes_TcpStream_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = cfd } };\n}\n");
    fprintf(o, "static inline RainRes_TcpStream_Int rain_tcp_connect_local(int64_t port) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_NET, \"net\", \"tcp_connect\"))\n");
    fprintf(o, "        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 11 };\n");
    fprintf(o, "    if (g_rain_caps.net_h != RAIN_CAP_OS && "
               "g_rain_caps.net_h != RAIN_CAP_EVENT)\n");
    fprintf(o, "        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_connect(port);\n#endif\n");
    fprintf(o, "    int fd = socket(AF_INET, SOCK_STREAM, 0);\n");
    fprintf(o, "    if (fd < 0) return (RainRes_TcpStream_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    struct sockaddr_in a; memset(&a, 0, sizeof(a));\n");
    fprintf(o, "    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);\n");
    fprintf(o, "    a.sin_port = htons((uint16_t)port);\n");
    fprintf(o, "    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {\n");
    fprintf(o, "        close(fd); return (RainRes_TcpStream_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    }\n");
    fprintf(o, "    return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = fd } };\n}\n");
}

static void emit_tcp_io_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Int_Int rain_tcp_send_raw("
               "int fd, const uint8_t *p, uint32_t len) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_NET, \"net\", \"tcp_send\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 11 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_send_raw(fd, p, len);\n#endif\n");
    fprintf(o, "    uint32_t sent = 0u;\n");
    fprintf(o, "    while (sent < len) {\n");
    fprintf(o, "        ssize_t n = send(fd, p + sent, len - sent, 0);\n");
    fprintf(o, "        if (n <= 0) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "        sent += (uint32_t)n;\n    }\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)sent };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_tcp_send("
               "const Rain_TcpStream *s, const Rain_Bytes *b) {\n");
    fprintf(o, "    return rain_tcp_send_raw(s->fd, b->data, b->len);\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_tcp_send_buf("
               "const Rain_TcpStream *s, const Rain_ByteBuf *b) {\n");
    fprintf(o, "    return rain_tcp_send_raw(s->fd, b->data, b->len);\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_tcp_recv(const Rain_TcpStream *s) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_recv(s);\n#endif\n");
    fprintf(o, "    Rain_Bytes out; memset(&out, 0, sizeof(out));\n");
    fprintf(o, "    ssize_t n = recv(s->fd, out.data, 1024u, 0);\n");
    fprintf(o, "    if (n < 0) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    out.len = (uint32_t)n;\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
    fprintf(o, "static inline int rain_tcp_close_stream(Rain_TcpStream s) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_close_stream(s);\n#endif\n");
    fprintf(o, "    if (s.fd >= 0) close(s.fd); return 0;\n}\n");
    fprintf(o, "static inline int rain_tcp_close_listener(Rain_TcpListener l) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_close_listener(l);\n#endif\n");
    fprintf(o, "    if (l.fd >= 0) close(l.fd); return 0;\n}\n");
}

void emit_list_ops_for(FILE *o, const char *tn, const TypeRef *elem_ty) {
    assert(o != NULL);
    assert(tn != NULL);
    assert(elem_ty != NULL);
    char ct[128];
    c_type_name(elem_ty, ct);
    fprintf(o, "\nstatic inline RainRes_List_%s_Int rain_list_new_%s(int64_t cap) {\n", tn, tn);
    fprintf(o, "    if (cap <= 0 || cap > 1048576)\n");
    fprintf(o, "        return (RainRes_List_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"list_new\"))\n");
    fprintf(o, "        return (RainRes_List_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    %s *p = (%s *)calloc((size_t)cap, sizeof(%s));\n", ct, ct, ct);
    fprintf(o, "    if (!p) return (RainRes_List_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_List_%s_Int){ .is_ok = true,\n", tn);
    fprintf(o, "        .ok = { .items = p, .len = 0u, .cap = (uint32_t)cap } };\n}\n");
    fprintf(o, "static inline int rain_list_free_%s(Rain_List_%s xs) {\n", tn, tn);
    fprintf(o, "    if (xs.items) rain_alloc_dec();\n");
    fprintf(o, "    free(xs.items); return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_list_len_%s(const Rain_List_%s *xs) {\n", tn, tn);
    fprintf(o, "    return (int64_t)xs->len;\n}\n");
    fprintf(o, "static inline int64_t rain_list_cap_%s(const Rain_List_%s *xs) {\n", tn, tn);
    fprintf(o, "    return (int64_t)xs->cap;\n}\n");
    fprintf(o, "static inline int rain_list_clear_%s(Rain_List_%s *xs) {\n", tn, tn);
    fprintf(o, "    xs->len = 0u; return 0;\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_list_push_%s(Rain_List_%s *xs, %s v) {\n",
            tn, tn, ct);
    fprintf(o, "    if (xs->len >= xs->cap) {\n");
    fprintf(o, "        uint64_t nc = xs->cap == 0u ? 8ull : (uint64_t)xs->cap * 2ull;\n");
    fprintf(o, "        if (nc > 1048576ull) nc = 1048576ull;\n");
    fprintf(o, "        if (xs->len >= nc || "
               "rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"list_grow\"))\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "        bool was_null = (xs->items == NULL);\n");
    fprintf(o, "        %s *np = (%s *)realloc(xs->items, (size_t)nc * sizeof(%s));\n", ct, ct, ct);
    fprintf(o, "        if (!np) return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "        if (was_null) rain_alloc_inc();\n");
    fprintf(o, "        xs->items = np; xs->cap = (uint32_t)nc;\n    }\n");
    fprintf(o, "    uint32_t idx = xs->len++; xs->items[idx] = v;\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)idx };\n}\n");
    fprintf(o, "static inline RainRes_%s_Int rain_list_get_%s("
               "const Rain_List_%s *xs, int64_t i) {\n", tn, tn, tn);
    fprintf(o, "    if (i < 0 || (uint64_t)i >= (uint64_t)xs->len)\n");
    fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = xs->items[i] };\n}\n", tn);
    fprintf(o, "static inline RainRes_Unit_Int rain_list_set_%s("
               "Rain_List_%s *xs, int64_t i, %s v) {\n", tn, tn, ct);
    fprintf(o, "    if (i < 0 || (uint64_t)i >= (uint64_t)xs->len)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    xs->items[i] = v;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_%s_Int rain_list_pop_%s(Rain_List_%s *xs) {\n", tn, tn, tn);
    fprintf(o, "    if (xs->len == 0u)\n");
    fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    xs->len -= 1u;\n");
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = xs->items[xs->len] };\n}\n", tn);
}

void emit_sys_runtime(FILE *o) {
    assert(o != NULL);
    emit_bytes_slice_ext_runtime(o);
    emit_bytebuf_runtime(o);
    emit_file_buf_and_args_runtime(o);
    emit_tcp_socket_runtime(o);
    emit_tcp_io_runtime(o);
}
