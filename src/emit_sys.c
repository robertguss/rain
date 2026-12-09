#include "rainc.h"
#include <string.h>

static void emit_bytes_slice_ext_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\nstatic inline RainRes_Int_Int rain_bytes_byte_at("
               "const Rain_Bytes *b, int64_t i) {\n");
    fprintf(o, "    uint32_t bl = rain_bytes_raw_len(b);\n");
    fprintf(o, "    if (i < 0 || (uint64_t)i >= (uint64_t)bl)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, "
               ".ok = (int64_t)rain_bytes_ptr(b)[i] };\n}\n");
    fprintf(o, "static inline bool rain_bytes_eq(const Rain_Bytes *a, const Rain_Bytes *b) {\n");
    fprintf(o, "    uint32_t al = rain_bytes_raw_len(a); uint32_t bl = rain_bytes_raw_len(b);\n");
    fprintf(o, "    return al == bl && (al == 0u || "
               "memcmp(rain_bytes_ptr(a), rain_bytes_ptr(b), al) == 0);\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_bytes_append("
               "Rain_Bytes *d, const Rain_Bytes *s) {\n");
    fprintf(o, "    uint32_t dl = rain_bytes_raw_len(d); uint32_t sl = rain_bytes_raw_len(s);\n");
    fprintf(o, "    if ((uint64_t)dl + (uint64_t)sl > 16777216ull || "
               "!rain_bytes_reserve(d, dl + sl))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    uint8_t *dp = rain_bytes_mut_ptr(d);\n");
    fprintf(o, "    if (sl > 0u) memcpy(dp + dl, rain_bytes_ptr(s), sl);\n");
    fprintf(o, "    dp[dl + sl] = 0u;\n");
    fprintf(o, "    if (d->tag == RAIN_BYTES_HEAP_TAG) d->u.heap.len = dl + sl;\n");
    fprintf(o, "    else d->tag = (uint8_t)(dl + sl);\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_bytes_append_int("
               "Rain_Bytes *d, int64_t n) {\n");
    fprintf(o, "    char tmp[32]; int k = snprintf(tmp, sizeof(tmp), \"%%lld\", (long long)n);\n");
    fprintf(o, "    uint32_t dl = rain_bytes_raw_len(d);\n");
    fprintf(o, "    if (k <= 0 || (uint64_t)dl + (uint64_t)k > 16777216ull ||\n");
    fprintf(o, "        !rain_bytes_reserve(d, dl + (uint32_t)k))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    uint8_t *dp = rain_bytes_mut_ptr(d);\n");
    fprintf(o, "    memcpy(dp + dl, tmp, (size_t)k); dp[dl + (uint32_t)k] = 0u;\n");
    fprintf(o, "    if (d->tag == RAIN_BYTES_HEAP_TAG) d->u.heap.len = dl + (uint32_t)k;\n");
    fprintf(o, "    else d->tag = (uint8_t)(dl + (uint32_t)k);\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_bytes_from_slice(Rain_Slice s) {\n");
    fprintf(o, "    Rain_Bytes b;\n");
    fprintf(o, "    if (!rain_bytes_from_raw(s.ptr, s.len, &b))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = b };\n}\n");
    fprintf(o, "static inline bool rain_slice_eq_bytes(Rain_Slice s, const Rain_Bytes *b) {\n");
    fprintf(o, "    uint32_t bl = rain_bytes_raw_len(b);\n");
    fprintf(o, "    return s.len == bl && (s.len == 0u || "
               "memcmp(s.ptr, rain_bytes_ptr(b), s.len) == 0);\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_slice_find_byte("
               "Rain_Slice s, int64_t start, int64_t ch) {\n");
    fprintf(o, "    if (start < 0 || (uint64_t)start >= (uint64_t)s.len || ch < 0 || ch > 255)\n");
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
    fprintf(o, "    uint32_t sl = rain_bytes_raw_len(s);\n");
    fprintf(o, "    if (!rain_buf_grow(b, sl))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    if (sl > 0u) memcpy(b->data + b->len, rain_bytes_ptr(s), sl);\n");
    fprintf(o, "    b->len += sl;\n");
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

static void emit_float_sys_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Unit_Int rain_buf_append_float("
               "Rain_ByteBuf *b, double x) {\n");
    fprintf(o, "    char tmp[64]; int k = 0;\n");
    fprintf(o, "    if (isnan(x)) { memcpy(tmp, \"NaN\", 3u); k = 3; }\n");
    fprintf(o, "    else if (isinf(x)) {\n");
    fprintf(o, "        if (signbit(x)) { memcpy(tmp, \"-Inf\", 4u); k = 4; }\n");
    fprintf(o, "        else { memcpy(tmp, \"Inf\", 3u); k = 3; }\n    } else {\n");
    fprintf(o, "        k = snprintf(tmp, sizeof(tmp), \"%%.17g\", x == 0.0 ? 0.0 : x);\n    }\n");
    fprintf(o, "    if (k <= 0 || !rain_buf_grow(b, (uint32_t)k))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    memcpy(b->data + b->len, tmp, (size_t)k); b->len += (uint32_t)k;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Float64_Int rain_slice_parse_float(Rain_Slice s) {\n");
    fprintf(o, "    if (s.len == 0u || s.len > 16777216u)\n");
    fprintf(o, "        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    uint32_t p = 0u;\n");
    fprintf(o, "    if (s.ptr[p] == '+' || s.ptr[p] == '-') p++;\n");
    fprintf(o, "    uint32_t d1 = 0u, d2 = 0u;\n");
    fprintf(o, "    while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') { p++; d1++; }\n");
    fprintf(o, "    if (p < s.len && s.ptr[p] == '.') {\n");
    fprintf(o, "        p++;\n");
    fprintf(o, "        while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') { p++; d2++; }\n");
    fprintf(o, "    }\n");
    fprintf(o, "    if (d1 == 0u && d2 == 0u)\n");
    fprintf(o, "        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    if (p < s.len && (s.ptr[p] == 'e' || s.ptr[p] == 'E')) {\n");
    fprintf(o, "        p++;\n");
    fprintf(o, "        if (p < s.len && (s.ptr[p] == '+' || s.ptr[p] == '-')) p++;\n");
    fprintf(o, "        uint32_t ed = 0u;\n");
    fprintf(o, "        while (p < s.len && s.ptr[p] >= '0' && s.ptr[p] <= '9') { p++; ed++; }\n");
    fprintf(o, "        if (ed == 0u)\n");
    fprintf(o, "            return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    }\n");
    fprintf(o, "    if (p != s.len)\n");
    fprintf(o, "        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };\n");
    fputs(
        "    char local[128];\n"
        "    char *buf = s.len < sizeof(local) ? local : malloc((size_t)s.len + 1u);\n"
        "    if (!buf) return (RainRes_Float64_Int){ .err = 2 };\n"
        "    memcpy(buf, s.ptr, s.len); buf[s.len] = 0;\n"
        "    char *end = NULL; double v = strtod(buf, &end);\n"
        "    bool valid = end == buf + s.len && isfinite(v);\n"
        "    if (buf != local) free(buf);\n"
        "    if (!valid)\n", o);
    fprintf(o, "        return (RainRes_Float64_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Float64_Int){ .is_ok = true, .ok = v };\n}\n");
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
    fprintf(o, "    const char *s = g_rain_argv[idx]; Rain_Bytes out;\n");
    fprintf(o, "    if (!rain_bytes_from_raw((const uint8_t *)s, (uint32_t)strlen(s), &out))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_file_write_buf("
               "const Rain_Bytes *path, const Rain_ByteBuf *b) {\n");
    fputs("    if (!rain_valid_path(path)) return (RainRes_Int_Int){ .err = 1 };\n", o);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_write_buf\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS)\n");
    fprintf(o, "        return rain_sim_vfs_write(path, b->data, b->len);\n#endif\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_MOCK)\n");
    fprintf(o, "        return rain_mock_file_write_raw(path, b->data, b->len);\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"wb\");\n");
    fprintf(o, "    if (!fp) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    size_t nw = fwrite(b->data, 1u, b->len, fp);\n");
    fprintf(o, "    if (fclose(fp) != 0 || nw != b->len)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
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
    fprintf(o, "        RainRes_Bytes_Int rd = rain_mock_get(path, false);\n");
    fprintf(o, "        if (!rd.is_ok) { (void)rain_buf_free(rb.ok);\n");
    fprintf(o, "            return (RainRes_ByteBuf_Int){ .is_ok = false, .err = rd.err }; }\n");
    fprintf(o, "        uint32_t rlen = rain_bytes_raw_len(&rd.ok);\n");
    fprintf(o, "        uint32_t n = rlen > rb.ok.cap ? rb.ok.cap : rlen;\n");
    fprintf(o, "        if (n > 0u) memcpy(rb.ok.data, rain_bytes_ptr(&rd.ok), n);\n");
    fprintf(o, "        rb.ok.len = n; rain_drop_Bytes(&rd.ok);\n");
    fprintf(o, "        return rb;\n    }\n");
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS) { (void)rain_buf_free(rb.ok);\n");
    fprintf(o, "        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 9 }; }\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf)) { (void)rain_buf_free(rb.ok);\n");
    fprintf(o, "        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"rb\");\n");
    fprintf(o, "    if (!fp) { (void)rain_buf_free(rb.ok);\n");
    fprintf(o, "        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    rb.ok.len = (uint32_t)fread(rb.ok.data, 1u, rb.ok.cap, fp);\n");
    fprintf(o, "    bool fe = ferror(fp) != 0; fclose(fp);\n");
    fprintf(o, "    if (fe) { (void)rain_buf_free(rb.ok);\n");
    fprintf(o, "        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 2 }; }\n");
    fprintf(o, "    return rb;\n}\n");
}

static void emit_file_ext_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Int_Int rain_file_append_buf("
               "const Rain_Bytes *path, const Rain_ByteBuf *b) {\n");
    fputs("    if (!rain_valid_path(path)) return (RainRes_Int_Int){ .err = 1 };\n", o);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_append_buf\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS)\n");
    fprintf(o, "        return rain_sim_vfs_append(path, b->data, b->len);\n#endif\n");
    fputs(
        "    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {\n"
        "        Rain_MockStore *store = rain_mock_current(false);\n"
        "        (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "        Rain_MockEntry *e = rain_mock_find_in(store, path, false, false);\n"
        "        if (!e) {\n"
        "            (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "            return rain_mock_file_write_raw(path, b->data, b->len);\n"
        "        }\n"
        "        uint32_t n = rain_bytes_raw_len(&e->value) + b->len;\n"
        "        if (!rain_bytes_reserve(&e->value, n)) {\n"
        "            (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "            return (RainRes_Int_Int){ .err = 2 };\n"
        "        }\n"
        "        uint8_t *dst = rain_bytes_mut_ptr(&e->value);\n"
        "        if (b->len) memcpy(dst + n - b->len, b->data, b->len);\n"
        "        dst[n] = 0u; e->tick = g_rain_mock_clock_ms;\n"
        "        if (e->value.tag == RAIN_BYTES_HEAP_TAG) e->value.u.heap.len = n;\n"
        "        else e->value.tag = (uint8_t)n;\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        return (RainRes_Int_Int){ .is_ok = true, .ok = b->len };\n"
        "    }\n", o);
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    FILE *fp = fopen(pbuf, \"ab\");\n");
    fprintf(o, "    if (!fp) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    size_t nw = fwrite(b->data, 1u, b->len, fp);\n");
    fprintf(o, "    if (fclose(fp) != 0 || nw != b->len)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)nw };\n}\n");
}

static void emit_file_rename_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline void rain_fsync_parent_dir(const char *path) {\n");
    fprintf(o, "    const char *sl = strrchr(path, '/');\n");
    fprintf(o, "    char dir[1025];\n");
    fprintf(o, "    if (sl == NULL) { dir[0] = '.'; dir[1] = '\\0'; }\n");
    fprintf(o, "    else if (sl == path) { dir[0] = '/'; dir[1] = '\\0'; }\n");
    fprintf(o, "    else { size_t n = (size_t)(sl - path); if (n > 1024u) n = 1024u;\n");
    fprintf(o, "        memcpy(dir, path, n); dir[n] = '\\0'; }\n");
    fprintf(o, "    int dfd = open(dir, O_RDONLY);\n");
    fprintf(o, "    if (dfd >= 0) { (void)fsync(dfd); close(dfd); }\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_file_rename("
               "const Rain_Bytes *oldp, const Rain_Bytes *newp) {\n");
    fputs("    if (!rain_valid_path(oldp) || !rain_valid_path(newp)) return "
               "(RainRes_Unit_Int){ .err = 1 };\n", o);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_rename\"))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS)\n");
    fprintf(o, "        return rain_sim_vfs_rename(oldp, newp);\n#endif\n");
    fputs(
        "    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {\n"
        "        Rain_MockStore *store = rain_mock_current(false);\n"
        "        (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "        Rain_MockEntry *src = rain_mock_find_in(store, oldp, false, false);\n"
        "        if (!src || !rain_vdir_file_ok(newp, false, false)) {\n"
        "            (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "            return (RainRes_Unit_Int){ .err = 1 };\n"
        "        }\n"
        "        Rain_MockEntry *dst = rain_mock_find_in(store, newp, false, false);\n"
        "        if (src != dst) {\n"
        "            Rain_Bytes name;\n"
        "            if (!rain_clone_try_Bytes(newp, &name)) {\n"
        "                (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "                return (RainRes_Unit_Int){ .err = 2 };\n"
        "            }\n"
        "            if (dst) rain_mock_unlink(dst);\n"
        "            rain_vdir_note_parent(oldp, false); rain_vdir_note_parent(newp, false);\n"
        "            rain_drop_Bytes(&src->key); src->key = name;\n"
        "        }\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        return (RainRes_Unit_Int){ .is_ok = true };\n"
        "    }\n", o);
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char ob[1025]; char nb[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(oldp, ob) || !rain_cpath_copy(newp, nb))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    if (rename(ob, nb) != 0)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    rain_fsync_parent_dir(nb);\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
}

static void emit_file_rm_exists_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Unit_Int rain_file_remove(const Rain_Bytes *path) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_remove\"))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS) return rain_sim_vfs_remove(path);\n");
    fputs(
        "#endif\n"
        "    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {\n"
        "        Rain_MockStore *store = rain_mock_current(false);\n"
        "        (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "        Rain_MockEntry *e = rain_mock_find_in(store, path, false, false);\n"
        "        if (e) rain_mock_unlink(e);\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        return e ? (RainRes_Unit_Int){ .is_ok = true }\n"
        "                 : (RainRes_Unit_Int){ .err = 1 };\n"
        "    }\n", o);
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    if (unlink(pbuf) != 0)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline bool rain_file_exists(const Rain_Bytes *path) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS) return rain_sim_vfs_exists(path);\n");
    fputs(
        "#endif\n"
        "    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {\n"
        "        Rain_MockStore *store = rain_mock_current(false);\n"
        "        (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "        bool ok = rain_mock_find_in(store, path, false, false) != NULL;\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        return ok;\n"
        "    }\n", o);
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS) return false;\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf)) return false;\n");
    fprintf(o, "    return access(pbuf, F_OK) == 0;\n}\n");
}

static void emit_tcp_reactor_helpers(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\n__attribute__((weak)) _Atomic int64_t g_rain_fd_to[16384];\n");
    fprintf(o, "static inline int64_t rain_fd_timeout_get(int fd) {\n");
    fprintf(o, "    if (fd < 0 || fd >= 16384) return 0LL;\n");
    fprintf(o, "    return atomic_load(&g_rain_fd_to[fd]);\n}\n");
    fprintf(o, "static inline void rain_fd_timeout_set(int fd, int64_t ms) {\n");
    fprintf(o, "    if (fd >= 0 && fd < 16384) atomic_store(&g_rain_fd_to[fd], ms);\n}\n");
    fprintf(o, "static inline void rain_fd_setup(int fd) {\n");
    fprintf(o, "    int dfl = fcntl(fd, F_GETFD, 0);\n");
    fprintf(o, "    if (dfl >= 0) (void)fcntl(fd, F_SETFD, dfl | FD_CLOEXEC);\n");
    fprintf(o, "#ifdef SO_NOSIGPIPE\n    int one = 1;\n");
    fprintf(o, "    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));\n"
               "#endif\n}\n");
    fputs("static inline bool rain_fd_set_status(int fd, int flags) {\n"
          "    int rc;\n"
          "    do { rc = fcntl(fd, F_SETFL, flags); } while (rc < 0 && errno == EINTR);\n"
          "    return rc == 0;\n}\n"
          "static inline bool rain_fd_set_nonblocking(int fd, bool nonblocking) {\n"
          "    int flags = fcntl(fd, F_GETFL, 0);\n"
          "    int want = nonblocking ? flags | O_NONBLOCK : flags & ~O_NONBLOCK;\n"
          "    return flags >= 0 && (flags == want || rain_fd_set_status(fd, want));\n}\n"
          "static inline bool rain_event_prepare_fd(int fd) {\n"
          "    return !rain_socket_evented() || rain_fd_set_nonblocking(fd, true);\n}\n"
          "static inline int rain_event_socket_flags(int flags) {\n"
          "    return rain_socket_evented() ? flags | MSG_DONTWAIT : flags;\n}\n",
          o);
    fputs("static inline int rain_event_wait_once(int fd, bool want_wr, int to_ms) {\n", o);
    fprintf(o, "#ifdef __APPLE__\n    int kq = kqueue();\n    if (kq < 0) return -1;\n");
    fprintf(o, "    (void)fcntl(kq, F_SETFD, FD_CLOEXEC);\n");
    fprintf(o, "    struct kevent ev; struct kevent out;\n");
    fprintf(o, "    EV_SET(&ev, (uintptr_t)fd, want_wr ? EVFILT_WRITE : EVFILT_READ,\n");
    fprintf(o, "           EV_ADD | EV_ONESHOT, 0, 0, NULL);\n");
    fprintf(o, "    struct timespec ts; struct timespec *tsp = NULL;\n");
    fprintf(o, "    if (to_ms > 0LL) {\n");
    fprintf(o, "        ts.tv_sec = (time_t)(to_ms / 1000LL);\n");
    fprintf(o, "        ts.tv_nsec = (long)((to_ms %% 1000LL) * 1000000LL); tsp = &ts;\n    }\n");
    fprintf(o, "    int n = kevent(kq, &ev, 1, &out, 1, tsp);\n");
    fprintf(o, "    int se = errno; close(kq); errno = se;\n");
    fputs("    if (n > 0 && (out.flags & EV_ERROR) != 0) { errno = (int)out.data; return -1; }\n"
          "    return n;\n", o);
    fprintf(o, "#elif defined(__linux__)\n    int ep = epoll_create1(EPOLL_CLOEXEC);\n");
    fprintf(o, "    if (ep < 0) return -1;\n");
    fprintf(o, "    struct epoll_event ev; memset(&ev, 0, sizeof(ev));\n");
    fprintf(o, "    ev.events = (want_wr ? EPOLLOUT : EPOLLIN) | EPOLLONESHOT;\n");
    fprintf(o, "    if (epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev) != 0) { close(ep); return -1; }\n");
    fprintf(o, "    int n = epoll_wait(ep, &ev, 1, to_ms > 0 ? to_ms : -1);\n");
    fprintf(o, "    int se = errno; close(ep); errno = se; return n;\n");
    fprintf(o, "#else\n    (void)fd; (void)want_wr; (void)to_ms; return 1;\n#endif\n}\n");
    fputs("static inline int rain_event_wait_fd(int fd, bool want_wr, int64_t to_ms) {\n"
          "#ifndef RAIN_SIM_MODE\n"
          "    if (rain_fiber_active()) return rain_fiber_wait_fd(fd, want_wr, to_ms);\n"
          "#endif\n"
          "    int64_t deadline = to_ms > 0 ? rain_time_add(rain_monotonic_ms(), to_ms) : -1;\n"
          "    for (;;) {\n"
          "        int64_t remain = deadline < 0 ? 0 : deadline - rain_monotonic_ms();\n"
          "        if (deadline >= 0 && remain <= 0) return 0;\n"
          "        int ms = remain > INT_MAX ? INT_MAX : (int)remain;\n"
          "        int n = rain_event_wait_once(fd, want_wr, ms);\n"
          "        if (n < 0 && errno == EINTR) continue;\n"
          "        if (n == 0 && remain > INT_MAX) continue;\n"
          "        return n;\n"
          "    }\n"
          "}\n", o);
}

static void emit_tcp_accept_native(FILE *o) {
    fputs("static inline int rain_socket_accept_for(int fd, int64_t ms) {\n"
          "    bool evented = rain_socket_evented();\n"
          "    int64_t until = ms < 0 ? -1 : rain_time_add(rain_monotonic_ms(), ms);\n"
          "    if ((evented || ms >= 0) && !rain_fd_set_nonblocking(fd, true)) return -1;\n"
          "    for (;;) {\n"
          "        int cfd = accept(fd, NULL, NULL);\n"
          "        int accept_error = errno;\n"
          "        if (cfd >= 0) {\n"
          "            rain_fd_setup(cfd);\n"
          "            if (!rain_fd_set_nonblocking(cfd, evented)) { close(cfd); return -1; }\n"
          "            rain_fd_timeout_set(cfd, 0LL); return cfd;\n"
          "        }\n"
          "        bool interrupted = accept_error == EINTR;\n"
          "        if (!interrupted && accept_error != EAGAIN && accept_error != EWOULDBLOCK) {\n"
          "            errno = accept_error; return -1;\n"
          "        }\n"
          "        int64_t remaining = until < 0 ? 0 : until - rain_monotonic_ms();\n"
          "        if (until >= 0 && remaining <= 0) { errno = ETIMEDOUT; return -1; }\n"
          "        if (interrupted) continue;\n"
          "        int64_t wait = remaining > INT_MAX ? INT_MAX : remaining;\n"
          "        int w = rain_event_wait_fd(fd, false, wait);\n"
          "        if (w < 0) return -1;\n"
          "    }\n"
          "}\n"
          "static inline int rain_socket_accept(int fd) {\n"
          "    return rain_socket_accept_for(fd, -1);\n"
          "}\n", o);
}

static void emit_tcp_socket_runtime(FILE *o) {
    assert(o != NULL);
    emit_tcp_reactor_helpers(o);
    emit_tcp_accept_native(o);
    fprintf(o, "\nstatic inline RainRes_TcpListener_Int rain_tcp_listen(int64_t port) {\n");
    fprintf(o, "    if (g_rain_caps.net_h != RAIN_CAP_OS && "
               "g_rain_caps.net_h != RAIN_CAP_EVENT)\n");
    fprintf(o, "        return (RainRes_TcpListener_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    if (port < 0 || port > 65535)\n");
    fprintf(o, "        return (RainRes_TcpListener_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n"
               "    return rain_sim_tcp_listen(\"127.0.0.1\", port);\n#endif\n");
    fprintf(o, "    int fd = socket(AF_INET, SOCK_STREAM, 0);\n");
    fprintf(o, "    if (fd < 0) return (RainRes_TcpListener_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    rain_fd_setup(fd);\n");
    fprintf(o, "    int one = 1; (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, "
               "sizeof(one));\n");
    fprintf(o, "    struct sockaddr_in a; memset(&a, 0, sizeof(a));\n");
    fprintf(o, "    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);\n");
    fprintf(o, "    a.sin_port = htons((uint16_t)port);\n");
    fprintf(o, "    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || "
               "listen(fd, SOMAXCONN > 1024 ? SOMAXCONN : 1024) != 0) {\n");
    fprintf(o, "        close(fd); return (RainRes_TcpListener_Int)"
               "{ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    }\n");
    fputs("    if (!rain_event_prepare_fd(fd)) {\n"
          "        close(fd); return (RainRes_TcpListener_Int){ .err = 1 };\n"
          "    }\n", o);
    fprintf(o, "    socklen_t alen = sizeof(a);\n");
    fprintf(o, "    (void)getsockname(fd, (struct sockaddr *)&a, &alen);\n");
    fprintf(o, "    return (RainRes_TcpListener_Int){ .is_ok = true,\n");
    fprintf(o, "        .ok = { .fd = fd, .port = ntohs(a.sin_port) } };\n}\n");
    fprintf(o, "static inline int64_t rain_tcp_local_port(const Rain_TcpListener *l) {\n");
    fprintf(o, "    return (int64_t)l->port;\n}\n");
}

static void emit_tcp_accept_api(FILE *o) {
    fputs("static inline RainRes_TcpStream_Int rain_tcp_accept_wait(\n"
          "        const Rain_TcpListener *l, int64_t ms) {\n"
          "#ifdef RAIN_SIM_MODE\n"
          "    return rain_sim_tcp_accept_for(l, ms);\n"
          "#else\n"
          "    int cfd = rain_socket_accept_for(l->fd, ms);\n"
          "    if (cfd < 0) return (RainRes_TcpStream_Int){ .err = errno == ETIMEDOUT ? 12 : 1 };\n"
          "    return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = cfd } };\n"
          "#endif\n"
          "}\n"
          "static inline RainRes_TcpStream_Int rain_tcp_accept(const Rain_TcpListener *l) {\n"
          "    return rain_tcp_accept_wait(l, -1);\n"
          "}\n"
          "static inline RainRes_TcpStream_Int rain_tcp_accept_for(\n"
          "        const Rain_TcpListener *l, int64_t ms) {\n"
          "    if (ms < 0) return (RainRes_TcpStream_Int){ .err = 1 };\n"
          "    return rain_tcp_accept_wait(l, ms);\n"
          "}\n", o);
}

static void emit_tcp_connect_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_TcpStream_Int rain_tcp_connect_local(int64_t port) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_NET, \"net\", \"tcp_connect\"))\n");
    fprintf(o, "        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 11 };\n");
    fprintf(o, "    if (g_rain_caps.net_h != RAIN_CAP_OS && "
               "g_rain_caps.net_h != RAIN_CAP_EVENT)\n");
    fprintf(o, "        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    if (port <= 0 || port > 65535)\n");
    fprintf(o, "        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n"
               "    return rain_sim_tcp_connect(\"127.0.0.1\", port);\n#endif\n");
    fprintf(o, "    int fd = socket(AF_INET, SOCK_STREAM, 0);\n");
    fprintf(o, "    if (fd < 0) return (RainRes_TcpStream_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    rain_fd_setup(fd);\n");
    fputs("    if (!rain_event_prepare_fd(fd)) {\n"
          "        close(fd); return (RainRes_TcpStream_Int){ .err = 1 };\n"
          "    }\n", o);
    fprintf(o, "    struct sockaddr_in a; memset(&a, 0, sizeof(a));\n");
    fprintf(o, "    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);\n");
    fprintf(o, "    a.sin_port = htons((uint16_t)port);\n");
    fprintf(o, "    int rc; do { rc = connect(fd, (struct sockaddr *)&a, sizeof(a)); }\n"
               "    while (rc != 0 && errno == EINTR);\n");
    fprintf(o, "    if (rc != 0 && errno == EINPROGRESS) {\n");
    fprintf(o, "        int errv = 0; socklen_t elen = sizeof(errv);\n");
    fprintf(o, "        if (rain_event_wait_fd(fd, true, 5000LL) > 0 && "
               "getsockopt(fd, SOL_SOCKET, SO_ERROR, &errv, &elen) == 0 && errv == 0) rc = 0;\n");
    fprintf(o, "    }\n    if (rc != 0) {\n");
    fprintf(o, "        close(fd); return (RainRes_TcpStream_Int)"
               "{ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    rain_fd_timeout_set(fd, 0LL);\n");
    fprintf(o, "    return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = fd } };\n}\n");
}

static void emit_tcp_io_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Unit_Int rain_tcp_set_timeout("
               "const Rain_TcpStream *s, int64_t ms) {\n");
    fprintf(o, "    if (s->fd < 0 || ms < 0 || ms > 3600000LL ||\n");
    fprintf(o, "        (rain_socket_evented() && s->fd >= 16384))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_set_timeout(s, ms);\n#endif\n");
    fprintf(o, "    rain_fd_timeout_set(s->fd, ms);\n");
    fprintf(o, "    struct timeval tv;\n");
    fprintf(o, "    tv.tv_sec = (time_t)(ms / 1000LL);\n");
    fprintf(o, "    tv.tv_usec = (suseconds_t)((ms %% 1000LL) * 1000LL);\n");
    fprintf(o, "    if (setsockopt(s->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0 ||\n");
    fprintf(o, "        setsockopt(s->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_tcp_send_raw("
               "int fd, const uint8_t *p, uint32_t len) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_NET, \"net\", \"tcp_send\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 11 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_send_raw(fd, p, len);\n#endif\n");
    fprintf(o, "#ifdef MSG_NOSIGNAL\n    int sfl = MSG_NOSIGNAL;\n"
               "#else\n    int sfl = 0;\n#endif\n");
    fputs("    sfl = rain_event_socket_flags(sfl);\n"
          "    int64_t to_ms = rain_fd_timeout_get(fd);\n"
          "    int64_t until = to_ms > 0 ? rain_time_add(rain_monotonic_ms(), to_ms) : -1;\n", o);
    fprintf(o, "    uint32_t sent = 0u;\n");
    fprintf(o, "    while (sent < len) {\n");
    fprintf(o, "        ssize_t n = send(fd, p + sent, len - sent, sfl);\n");
    fprintf(o, "        if (n > 0) { sent += (uint32_t)n; continue; }\n");
    fprintf(o, "        if (n < 0 && errno == EINTR) continue;\n");
    fprintf(o, "        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {\n");
    fprintf(o, "            if (rain_socket_evented()) {\n");
    fputs("                int64_t rem = until < 0 ? 0 : until - rain_monotonic_ms();\n"
          "                if (until >= 0 && rem <= 0)\n"
          "                    return (RainRes_Int_Int){ .is_ok = false, .err = 12 };\n"
          "                int w = rain_event_wait_fd(fd, true, until < 0 ? 0 : rem);\n", o);
    fprintf(o, "                if (w > 0) continue;\n");
    fprintf(o, "                return (RainRes_Int_Int){ .is_ok = false, "
               ".err = w == 0 ? 12 : 1 };\n            }\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 12 };\n        }\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n    }\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)sent };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_tcp_send("
               "const Rain_TcpStream *s, const Rain_Bytes *b) {\n");
    fprintf(o, "    return rain_tcp_send_raw(s->fd, rain_bytes_ptr(b), "
               "rain_bytes_raw_len(b));\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_tcp_send_buf("
               "const Rain_TcpStream *s, const Rain_ByteBuf *b) {\n");
    fprintf(o, "    return rain_tcp_send_raw(s->fd, b->data, b->len);\n}\n");
}

static void emit_tcp_recv_buf(FILE *o) {
    assert(o != NULL);
    fputs(
        "static RainRes_Int_Int rain_tcp_read(int fd, uint8_t *p, uint32_t n, int flags) {\n"
        "    flags = rain_event_socket_flags(flags);\n"
        "    for (;;) {\n"
        "        ssize_t r = recv(fd, p, n, flags);\n"
        "        if (r >= 0) return (RainRes_Int_Int){ .is_ok = true, .ok = r };\n"
        "        if (errno == EINTR) continue;\n"
        "        if (errno != EAGAIN && errno != EWOULDBLOCK) return (RainRes_Int_Int){ "
               ".err = 1 };\n"
        "        if (!rain_socket_evented()) return (RainRes_Int_Int){ .err = 12 };\n"
        "        int w = rain_event_wait_fd(fd, false, rain_fd_timeout_get(fd));\n"
        "        if (w <= 0) return (RainRes_Int_Int){ .err = w == 0 ? 12 : 1 };\n"
        "    }\n"
        "}\n", o);
    fprintf(o, "static inline RainRes_Int_Int rain_tcp_recv_buf("
               "const Rain_TcpStream *s, Rain_ByteBuf *buf, int64_t max_b) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_recv_buf(s, buf, max_b);\n#endif\n");
    fprintf(o, "    if (max_b <= 0 || max_b > 16777216)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    uint32_t want = (uint32_t)max_b;\n");
    fprintf(o, "    if (!rain_buf_grow(buf, want))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fputs("    RainRes_Int_Int r = rain_tcp_read(s->fd, buf->data + buf->len, want, 0);\n"
          "    if (r.is_ok) buf->len += (uint32_t)r.ok;\n"
          "    return r;\n}\n", o);
}

static void emit_tcp_recv_and_close(FILE *o) {
    assert(o != NULL);
    fputs(
        "static inline RainRes_Bytes_Int rain_tcp_recv(const Rain_TcpStream *s) {\n"
        "#ifdef RAIN_SIM_MODE\n"
        "    return rain_sim_tcp_recv(s);\n"
        "#endif\n"
        "    uint8_t probe[4096];\n"
        "    RainRes_Int_Int want = rain_tcp_read(s->fd, probe, sizeof(probe), MSG_PEEK);\n"
        "    if (!want.is_ok) return (RainRes_Bytes_Int){ .err = want.err };\n"
        "    Rain_Bytes out = {0};\n"
        "    if (want.ok == 0) return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n"
        "    if (!rain_bytes_reserve(&out, (uint32_t)want.ok)) return "
               "(RainRes_Bytes_Int){ .err = 2 };\n"
        "    uint8_t *dst = rain_bytes_mut_ptr(&out);\n"
        "    RainRes_Int_Int r = rain_tcp_read(s->fd, dst, (uint32_t)want.ok, 0);\n"
        "    if (!r.is_ok) { rain_drop_Bytes(&out); return (RainRes_Bytes_Int){ .err = r.err }; }\n"
        "    dst[r.ok] = 0u;\n"
        "    if (out.tag == RAIN_BYTES_HEAP_TAG) out.u.heap.len = (uint32_t)r.ok;\n"
        "    else out.tag = (uint8_t)r.ok;\n"
        "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n"
        "}\n", o);
    fprintf(o, "static inline int rain_tcp_close_stream(Rain_TcpStream s) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_close_stream(s);\n#endif\n");
    fprintf(o, "    if (s.fd >= 0) { rain_fd_timeout_set(s.fd, 0LL); close(s.fd); }\n"
               "    return 0;\n}\n");
    fprintf(o, "static inline int rain_tcp_close_listener(Rain_TcpListener l) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_tcp_close_listener(l);\n#endif\n");
    fprintf(o, "    if (l.fd >= 0) close(l.fd); return 0;\n}\n");
}

static void emit_mock_stream_open(FILE *o) {
    assert(o != NULL);
    fputs(
        "typedef struct { Rain_MockStore *store; Rain_MockEntry *e; uint32_t off; }\n"
        "    Rain_MockOpen;\n"
        "__attribute__((weak)) Rain_MockOpen g_rain_mock_open[128];\n"
        "static Rain_MockOpen *rain_mock_stream_locked(int fd) {\n"
        "    if (fd > -2 || fd < -129) return NULL;\n"
        "    Rain_MockOpen *of = &g_rain_mock_open[-2 - fd];\n"
        "    return of->e ? of : NULL;\n"
        "}\n"
        "static RainRes_File_Int rain_mock_stream_open(const Rain_Bytes *path, int64_t mode)"
        " {\n"
        "    if (mode < 0 || mode > 3 || !rain_vdir_file_ok(path, false, true))\n"
        "        return (RainRes_File_Int){ .err = 1 };\n"
        "    Rain_MockStore *store = rain_mock_current(mode != 0);\n"
        "    if (!store) return (RainRes_File_Int){ .err = mode == 0 ? 1 : 2 };\n"
        "    (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "    for (int i = 0; i < 128; i++) {\n"
        "        Rain_MockOpen *of = &g_rain_mock_open[i];\n"
        "        if (of->e) continue;\n"
        "        Rain_MockEntry *e = rain_mock_find_in(store, path, false, mode != 0);\n"
        "        if (!e) {\n"
        "            (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "            return (RainRes_File_Int){ .err = mode == 0 ? 1 : 2 };\n"
        "        }\n"
        "        if (mode == 1) { rain_drop_Bytes(&e->value); e->tick ="
        " g_rain_mock_clock_ms; }\n"
        "        of->store = store; atomic_fetch_add(&store->refs, 1u);\n"
        "        of->e = e; e->refs++;\n"
        "        of->off = mode == 2 ? rain_bytes_raw_len(&e->value) : 0;\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        return (RainRes_File_Int){ .is_ok = true, .ok = { .fd = -2 - i, .mode ="
        " (int)mode } };\n"
        "    }\n"
        "    (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "    return (RainRes_File_Int){ .err = 2 };\n"
        "}\n"
        "static int rain_mock_stream_close_fd(int fd) {\n"
        "    (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "    Rain_MockOpen *of = rain_mock_stream_locked(fd);\n"
        "    if (!of) { (void)pthread_mutex_unlock(&g_rain_mock_mu); return -1; }\n"
        "    Rain_MockEntry *e = of->e; Rain_MockStore *store = of->store;\n"
        "    assert(e && e->refs);\n"
        "    of->e = NULL; of->store = NULL; e->refs--;\n"
        "    if (!e->refs && !e->used) rain_drop_Bytes(&e->value);\n"
        "    (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "    rain_mock_store_release(store);\n"
        "    return 0;\n"
        "}\n", o);
}

static void emit_mock_stream_meta(FILE *o) {
    assert(o != NULL);
    fputs(
        "static bool rain_mock_stream_meta_fd(int fd, int op, int64_t off,\n"
        "                                     RainRes_Int_Int *out) {\n"
        "    (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "    Rain_MockOpen *of = rain_mock_stream_locked(fd);\n"
        "    if (!of) { (void)pthread_mutex_unlock(&g_rain_mock_mu); return false; }\n"
        "    if (op == 0) {\n"
        "        if (off < 0 || off > 16777216) *out = (RainRes_Int_Int){ .err = 1 };\n"
        "        else { of->off = (uint32_t)off; *out = (RainRes_Int_Int){ .is_ok = true,\n"
        "            .ok = off }; }\n"
        "    } else if (op == 1) {\n"
        "        *out = (RainRes_Int_Int){ .is_ok = true,\n"
        "            .ok = rain_bytes_raw_len(&of->e->value) };\n"
        "    }\n"
        "    (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "    return true;\n"
        "}\n", o);
}

static void emit_mock_stream_io(FILE *o) {
    assert(o != NULL);
    emit_mock_stream_meta(o);
    fputs(
        "static bool rain_mock_stream_read_fd(int fd, int mode, Rain_ByteBuf *b,\n"
        "                                     int64_t max_b, RainRes_Int_Int *out) {\n"
        "    (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "    Rain_MockOpen *of = rain_mock_stream_locked(fd);\n"
        "    if (!of) { (void)pthread_mutex_unlock(&g_rain_mock_mu); return false; }\n"
        "    if ((mode != 0 && mode != 3) || max_b <= 0 || max_b > 16777216) {\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        *out = (RainRes_Int_Int){ .err = 1 }; return true;\n"
        "    }\n"
        "    Rain_Bytes *v = &of->e->value; uint32_t n = rain_bytes_raw_len(v);\n"
        "    n = of->off < n ? n - of->off : 0;\n"
        "    if (n > (uint32_t)max_b) n = (uint32_t)max_b;\n"
        "    if (!rain_buf_grow(b, n)) {\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        *out = (RainRes_Int_Int){ .err = 2 }; return true;\n"
        "    }\n"
        "    if (n) memcpy(b->data + b->len, rain_bytes_ptr(v) + of->off, n);\n"
        "    b->len += n; of->off += n;\n"
        "    (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "    *out = (RainRes_Int_Int){ .is_ok = true, .ok = n }; return true;\n"
        "}\n"
        "static bool rain_mock_stream_write_fd(int fd, int mode, const Rain_ByteBuf *b,\n"
        "                                      RainRes_Int_Int *out) {\n"
        "    (void)pthread_mutex_lock(&g_rain_mock_mu);\n"
        "    Rain_MockOpen *of = rain_mock_stream_locked(fd);\n"
        "    if (!of) { (void)pthread_mutex_unlock(&g_rain_mock_mu); return false; }\n"
        "    if (!mode) {\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        *out = (RainRes_Int_Int){ .err = 1 }; return true;\n"
        "    }\n"
        "    if (!b->len) {\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        *out = (RainRes_Int_Int){ .is_ok = true }; return true;\n"
        "    }\n"
        "    Rain_Bytes *v = &of->e->value; uint32_t n = rain_bytes_raw_len(v);\n"
        "    uint32_t off = mode == 2 ? n : of->off;\n"
        "    if (b->len > 16777216u - off || !rain_bytes_reserve(v, off + b->len > n ?\n"
        "        off + b->len : n)) {\n"
        "        (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "        *out = (RainRes_Int_Int){ .err = 2 }; return true;\n"
        "    }\n"
        "    uint32_t end = off + b->len, size = end > n ? end : n;\n"
        "    uint8_t *data = rain_bytes_mut_ptr(v);\n"
        "    if (off > n) memset(data + n, 0, off - n);\n"
        "    memcpy(data + off, b->data, b->len); data[size] = 0;\n"
        "    if (v->tag == RAIN_BYTES_HEAP_TAG) v->u.heap.len = size;\n"
        "    else v->tag = (uint8_t)size;\n"
        "    of->off = end; of->e->tick = g_rain_mock_clock_ms;\n"
        "    (void)pthread_mutex_unlock(&g_rain_mock_mu);\n"
        "    *out = (RainRes_Int_Int){ .is_ok = true, .ok = b->len }; return true;\n"
        "}\n", o);
}

static void emit_stream_file_runtime_a(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\nstatic inline RainRes_File_Int rain_file_open("
               "const Rain_Bytes *path, int64_t mode) {\n");
    fputs("    if (!rain_valid_path(path)) return (RainRes_File_Int){ .err = 1 };\n", o);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_open\"))\n");
    fprintf(o, "        return (RainRes_File_Int){ .is_ok = false, .err = 10 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    if (g_rain_caps.files_h == RAIN_CAP_OS) "
               "return rain_sim_file_open(path, mode);\n#endif\n");
    fputs("    if (g_rain_caps.files_h == RAIN_CAP_MOCK)\n"
          "        return rain_mock_stream_open(path, mode);\n", o);
    fprintf(o, "    if (g_rain_caps.files_h != RAIN_CAP_OS)\n");
    fprintf(o, "        return (RainRes_File_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    if (mode < 0 || mode > 3)\n");
    fprintf(o, "        return (RainRes_File_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    char pbuf[1025];\n");
    fprintf(o, "    if (!rain_cpath_copy(path, pbuf))\n");
    fprintf(o, "        return (RainRes_File_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    int fl = (mode == 0) ? O_RDONLY :\n"
               "             (mode == 1) ? (O_WRONLY|O_CREAT|O_TRUNC) :\n");
    fprintf(o, "             (mode == 2) ? (O_WRONLY|O_CREAT|O_APPEND) : (O_RDWR|O_CREAT);\n");
    fprintf(o, "    int fd = open(pbuf, fl, 0644);\n");
    fprintf(o, "    if (fd < 0) return (RainRes_File_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_File_Int){ .is_ok = true, "
               ".ok = { .fd = fd, .mode = (int)mode } };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_file_read_chunk("
               "const Rain_File *f, Rain_ByteBuf *buf, int64_t max_b) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_read_chunk\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };\n");
    fputs(
        "    RainRes_Int_Int mres = {0};\n"
        "    if (rain_mock_stream_read_fd(f->fd, f->mode, buf, max_b, &mres)) return mres;\n", o);
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_file_read_chunk(f, buf, max_b);\n"
               "#endif\n");
    fprintf(o, "    if (f->fd < 0 || max_b <= 0 || max_b > 16777216)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fputs(
        "    if (f->mode != 0 && f->mode != 3) return (RainRes_Int_Int){ .err = 1 };\n"
        "    if ((uint64_t)buf->len + (uint64_t)max_b > buf->cap) {\n"
        "        struct stat st;\n"
        "        off_t off = lseek(f->fd, 0, SEEK_CUR);\n"
        "        if (off >= 0 && fstat(f->fd, &st) == 0 && S_ISREG(st.st_mode)) {\n"
        "            if (off >= st.st_size) {\n"
        "                uint8_t byte; ssize_t n;\n"
        "                do { n = pread(f->fd, &byte, 1, off); } while (n < 0 && errno == EINTR);\n"
        "                if (n == 0) return (RainRes_Int_Int){ .is_ok = true, .ok = 0 };\n"
        "                if (n < 0) return (RainRes_Int_Int){ .err = 1 };\n"
        "            } else if (st.st_size - off < max_b) max_b = st.st_size - off;\n"
        "        }\n"
        "    }\n", o);
    fprintf(o, "    if (!rain_buf_grow(buf, (uint32_t)max_b))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    for (;;) {\n");
    fprintf(o, "        ssize_t n = read(f->fd, buf->data + buf->len, (size_t)max_b);\n");
    fprintf(o, "        if (n >= 0) { buf->len += (uint32_t)n;\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n }; }\n");
    fprintf(o, "        if (errno == EINTR) continue;\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n    }\n}\n");
}

static void emit_stream_file_runtime_b(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Int_Int rain_file_write_chunk("
               "const Rain_File *f, const Rain_ByteBuf *buf) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_write_chunk\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };\n");
    fputs(
        "    RainRes_Int_Int mres = {0};\n"
        "    if (rain_mock_stream_write_fd(f->fd, f->mode, buf, &mres)) return mres;\n", o);
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_file_write_chunk(f, buf);\n#endif\n");
    fprintf(o, "    if (f->fd < 0 || f->mode == 0) return (RainRes_Int_Int){ .err = 1 };\n");
    fprintf(o, "    uint32_t wr = 0u;\n");
    fprintf(o, "    while (wr < buf->len) {\n");
    fprintf(o, "        ssize_t n = write(f->fd, buf->data + wr, buf->len - wr);\n");
    fprintf(o, "        if (n > 0) { wr += (uint32_t)n; continue; }\n");
    fprintf(o, "        if (n < 0 && errno == EINTR) continue;\n");
    fputs("        if (wr > 0u) break;\n", o);
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)wr };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_file_seek(const Rain_File *f, int64_t off) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_seek\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };\n");
    fputs(
        "    RainRes_Int_Int mres = {0};\n"
        "    if (rain_mock_stream_meta_fd(f->fd, 0, off, &mres)) return mres;\n", o);
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_file_seek(f, off);\n#endif\n");
    fprintf(o, "    if (f->fd < 0 || off < 0)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    off_t r = lseek(f->fd, (off_t)off, SEEK_SET);\n");
    fprintf(o, "    if (r < 0) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)r };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_file_size(const Rain_File *f) {\n");
    fputs(
        "    RainRes_Int_Int mres = {0};\n"
        "    if (rain_mock_stream_meta_fd(f->fd, 1, 0, &mres)) return mres;\n", o);
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_file_size(f);\n#endif\n");
    fprintf(o, "    if (f->fd < 0) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    struct stat st;\n");
    fprintf(o, "    if (fstat(f->fd, &st) != 0)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)st.st_size };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_file_sync_fd(const Rain_File *f) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_FILES, \"files\", \"file_sync_fd\"))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 10 };\n");
    fputs(
        "    RainRes_Int_Int mres = {0};\n"
        "    if (rain_mock_stream_meta_fd(f->fd, 2, 0, &mres))\n"
        "        return (RainRes_Unit_Int){ .is_ok = true };\n", o);
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_file_sync_fd(f);\n#endif\n");
    fprintf(o, "    if (f->fd < 0) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    int rc; do { rc = fsync(f->fd); } while (rc < 0 && errno == EINTR);\n");
    fprintf(o, "    if (rc != 0) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline int rain_file_close(Rain_File f) {\n");
    fputs("    if (rain_mock_stream_close_fd(f.fd) == 0) return 0;\n", o);
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_file_close(f);\n#endif\n");
    fprintf(o, "    if (f.fd >= 0) close(f.fd); return 0;\n}\n");
}

static void emit_udp_bind_send_runtime(FILE *o) {
    assert(o != NULL);
    fputs("static bool rain_udp_send_buffer(int fd) {\n"
          "    int size = 0, target = 65535; socklen_t n = sizeof(size);\n"
          "    return getsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, &n) == 0 &&\n"
          "           (size >= target || setsockopt(fd, SOL_SOCKET, SO_SNDBUF,\n"
          "                                        &target, sizeof(target)) == 0);\n}\n", o);
    fprintf(o, "\nstatic inline RainRes_UdpSocket_Int rain_udp_bind(int64_t port) {\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_NET, \"net\", \"udp_bind\"))\n");
    fprintf(o, "        return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 11 };\n");
    fprintf(o, "    if (g_rain_caps.net_h != RAIN_CAP_OS && "
               "g_rain_caps.net_h != RAIN_CAP_EVENT)\n");
    fprintf(o, "        return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 9 };\n");
    fprintf(o, "    if (port < 0 || port > 65535)\n");
    fprintf(o, "        return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n"
               "    return rain_sim_udp_bind(\"127.0.0.1\", port);\n#endif\n");
    fprintf(o, "    int fd = socket(AF_INET, SOCK_DGRAM, 0);\n");
    fprintf(o, "    if (fd < 0) return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 1 };\n");
    fputs("    rain_fd_setup(fd);\n"
          "    if (!rain_udp_send_buffer(fd) || !rain_event_prepare_fd(fd)) {\n"
          "        close(fd); return (RainRes_UdpSocket_Int){ .err = 1 };\n"
          "    }\n", o);
    fprintf(o, "    struct sockaddr_in sa; memset(&sa, 0, sizeof(sa));\n");
    fprintf(o, "    sa.sin_family = AF_INET; sa.sin_port = htons((uint16_t)port);\n");
    fprintf(o, "    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);\n");
    fprintf(o, "    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {\n");
    fprintf(o, "        close(fd); return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 2 };\n"
               "    }\n");
    fprintf(o, "    socklen_t sl = sizeof(sa);\n");
    fprintf(o, "    if (getsockname(fd, (struct sockaddr *)&sa, &sl) != 0) {\n");
    fprintf(o, "        close(fd); return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 3 };\n"
               "    }\n");
    fprintf(o, "    rain_fd_timeout_set(fd, 0LL);\n");
    fprintf(o, "    return (RainRes_UdpSocket_Int){ .is_ok = true,\n");
    fprintf(o, "        .ok = { .fd = fd, .port = ntohs(sa.sin_port) } };\n}\n");
    fprintf(o, "static inline int64_t rain_udp_local_port(const Rain_UdpSocket *u) {\n");
    fprintf(o, "    return (int64_t)u->port;\n}\n");
}

static void emit_udp_send_runtime(FILE *o) {
    fputs("static inline RainRes_Int_Int rain_udp_send_addr(int fd, const Rain_ByteBuf *buf,\n"
          "        const struct sockaddr *addr, socklen_t addr_len) {\n"
          "    int flags = rain_event_socket_flags(0);\n"
          "    for (;;) {\n"
          "        ssize_t n = sendto(fd, buf->data, buf->len, flags, addr, addr_len);\n"
          "        if (n >= 0) return (RainRes_Int_Int){ .is_ok = true, .ok = n };\n"
          "        if (errno == EINTR) continue;\n"
          "        if (rain_socket_evented() &&\n"
          "            (errno == EAGAIN || errno == EWOULDBLOCK)) {\n"
          "            int w = rain_event_wait_fd(fd, true, rain_fd_timeout_get(fd));\n"
          "            if (w > 0) continue;\n"
          "            return (RainRes_Int_Int){ .err = w == 0 ? 12 : 1 };\n"
          "        }\n"
          "        return (RainRes_Int_Int){ .err = 1 };\n"
          "    }\n}\n", o);
    fprintf(o, "static inline RainRes_Int_Int rain_udp_send_to("
               "const Rain_UdpSocket *u, int64_t port, const Rain_ByteBuf *buf) {\n");
    fprintf(o, "    if (u->fd < 0 || port <= 0 || port > 65535 || buf->len > "
               "RAIN_UDP_PAYLOAD_MAX)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n"
               "    return rain_sim_udp_send_to(u, \"127.0.0.1\", port, buf);\n#endif\n");
    fprintf(o, "    struct sockaddr_in sa; memset(&sa, 0, sizeof(sa));\n");
    fprintf(o, "    sa.sin_family = AF_INET; sa.sin_port = htons((uint16_t)port);\n");
    fprintf(o, "    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);\n");
    fputs("    return rain_udp_send_addr(u->fd, buf, (struct sockaddr *)&sa, sizeof(sa));\n"
          "}\n", o);
}

static void emit_udp_recv_close_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Unit_Int rain_udp_set_timeout("
               "const Rain_UdpSocket *u, int64_t ms) {\n");
    fprintf(o, "    if (u->fd < 0 || ms < 0 || ms > 3600000LL ||\n");
    fprintf(o, "        (rain_socket_evented() && u->fd >= 4096))\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_udp_set_timeout(u, ms);\n#endif\n");
    fprintf(o, "    rain_fd_timeout_set(u->fd, ms);\n");
    fprintf(o, "    struct timeval tv; tv.tv_sec = (time_t)(ms / 1000LL);\n");
    fprintf(o, "    tv.tv_usec = (suseconds_t)((ms %% 1000LL) * 1000LL);\n");
    fprintf(o, "    if (setsockopt(u->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_UdpPacket_Int rain_udp_recv_from_buf("
               "const Rain_UdpSocket *u, Rain_ByteBuf *buf, int64_t max_b) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_udp_recv_from_buf(u, buf, max_b);\n"
               "#endif\n");
    fprintf(o, "    if (u->fd < 0 || max_b <= 0 || max_b > 65535)\n");
    fprintf(o, "        return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    if (!rain_buf_grow(buf, (uint32_t)max_b))\n");
    fprintf(o, "        return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 2 };\n");
    fputs("    int flags = rain_event_socket_flags(0);\n", o);
    fprintf(o, "    for (;;) {\n");
    fprintf(o, "        struct sockaddr_storage sa; socklen_t sl = sizeof(sa);\n");
    fputs("        ssize_t n = recvfrom(u->fd, buf->data + buf->len, (size_t)max_b, flags,\n"
          "                             (struct sockaddr *)&sa, &sl);\n", o);
    fprintf(o, "        if (n >= 0) {\n");
    fprintf(o, "            uint16_t sp = sa.ss_family == AF_INET6\n");
    fprintf(o, "                ? ntohs(((struct sockaddr_in6 *)&sa)->sin6_port)\n");
    fprintf(o, "                : ntohs(((struct sockaddr_in *)&sa)->sin_port);\n");
    fprintf(o, "            buf->len += (uint32_t)n;\n");
    fprintf(o, "            return (RainRes_UdpPacket_Int){ .is_ok = true,\n");
    fprintf(o, "                .ok = { .port = (int64_t)sp, .len = (int64_t)n } };\n        }\n");
    fprintf(o, "        if (errno == EINTR) continue;\n");
    fprintf(o, "        if (errno == EAGAIN || errno == EWOULDBLOCK) {\n");
    fprintf(o, "            if (rain_socket_evented()) {\n");
    fprintf(o, "                int w = rain_event_wait_fd(u->fd, false, "
               "rain_fd_timeout_get(u->fd));\n");
    fprintf(o, "                if (w > 0) continue;\n");
    fprintf(o, "                return (RainRes_UdpPacket_Int){ .is_ok = false,\n");
    fprintf(o, "                    .err = w == 0 ? 12 : 1 };\n            }\n");
    fprintf(o, "            return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 12 };\n"
               "        }\n");
    fprintf(o, "        return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 1 };\n    }\n}\n");
    fprintf(o, "static inline int rain_udp_close(Rain_UdpSocket u) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    return rain_sim_udp_close(u);\n#endif\n");
    fprintf(o, "    if (u.fd >= 0) { rain_fd_timeout_set(u.fd, 0LL); close(u.fd); }\n"
               "    return 0;\n}\n");
}

static void emit_list_access_ops(FILE *o, const char *tn, const char *ct, bool drop) {
    fprintf(o, "static inline RainRes_Unit_Int rain_list_swap_%s("
               "Rain_List_%s *xs, int64_t i, int64_t j) {\n", tn, tn);
    fprintf(o, "    if ((uint64_t)i >= xs->len || (uint64_t)j >= xs->len)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    %s tmp = xs->items[i]; xs->items[i] = xs->items[j]; xs->items[j] = tmp;\n", ct);
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_%s_Int rain_list_get_%s("
               "const Rain_List_%s *xs, int64_t i) {\n", tn, tn, tn);
    fprintf(o, "    if (i < 0 || (uint64_t)i >= (uint64_t)xs->len)\n");
    fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    if (drop) {
        fprintf(o, "    %s out; if (!rain_clone_try_%s(&xs->items[i], &out))\n"
                   "        return (RainRes_%s_Int){ .is_ok = false, .err = 2 };\n"
                   "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n",
                ct, tn, tn, tn);
    } else {
        fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = xs->items[i] };\n}\n", tn);
    }
    fprintf(o, "static inline RainRes_Unit_Int rain_list_set_%s("
               "Rain_List_%s *xs, int64_t i, %s v) {\n", tn, tn, ct);
    fprintf(o, "    if (i < 0 || (uint64_t)i >= (uint64_t)xs->len) {\n");
    if (drop) { fprintf(o, "        rain_drop_%s(&v);\n", tn); }
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n    }\n");
    if (drop) { fprintf(o, "    rain_drop_%s(&xs->items[i]);\n", tn); }
    fprintf(o, "    xs->items[i] = v;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_%s_Int rain_list_pop_%s(Rain_List_%s *xs) {\n", tn, tn, tn);
    fprintf(o, "    if (xs->len == 0u)\n");
    fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    xs->len -= 1u;\n");
    fprintf(o, "    %s out = xs->items[xs->len];\n", ct);
    if (drop) { fprintf(o, "    memset(&xs->items[xs->len], 0, sizeof(out));\n"); }
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n", tn);
}

void emit_list_ops_for(FILE *o, const Program *prog, const char *tn, const TypeRef *elem_ty) {
    assert(o != NULL);
    assert(prog != NULL);
    assert(tn != NULL);
    assert(elem_ty != NULL);
    char ct[128];
    c_type_name(elem_ty, ct);
    bool drop = type_needs_drop(prog, elem_ty, 0u);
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
    if (drop) {
        fprintf(o, "    if (xs.items) { for (uint32_t i = 0u; i < xs.len; i++)"
                   " rain_drop_%s(&xs.items[i]); }\n", tn);
    }
    fprintf(o, "    if (xs.items) rain_alloc_dec();\n");
    fprintf(o, "    free(xs.items); return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_list_len_%s(const Rain_List_%s *xs) {\n", tn, tn);
    fprintf(o, "    return (int64_t)xs->len;\n}\n");
    fprintf(o, "static inline int64_t rain_list_cap_%s(const Rain_List_%s *xs) {\n", tn, tn);
    fprintf(o, "    return (int64_t)xs->cap;\n}\n");
    fprintf(o, "static inline int rain_list_clear_%s(Rain_List_%s *xs) {\n", tn, tn);
    if (drop) {
        fprintf(o, "    for (uint32_t i = 0u; i < xs->len; i++) rain_drop_%s(&xs->items[i]);\n",
                tn);
    }
    fprintf(o, "    xs->len = 0u; return 0;\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_list_push_%s(Rain_List_%s *xs, %s v) {\n",
            tn, tn, ct);
    fprintf(o, "    if (xs->len >= xs->cap) {\n");
    fprintf(o, "        uint64_t nc = xs->cap == 0u ? 8ull : (uint64_t)xs->cap * 2ull;\n");
    fprintf(o, "        if (nc > 1048576ull) nc = 1048576ull;\n");
    fprintf(o, "        if (xs->len >= nc || "
               "rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"list_grow\")) {\n");
    if (drop) { fprintf(o, "            rain_drop_%s(&v);\n", tn); }
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n        }\n");
    fprintf(o, "        bool was_null = (xs->items == NULL);\n");
    fprintf(o, "        %s *np = (%s *)realloc(xs->items, (size_t)nc * sizeof(%s));\n", ct, ct, ct);
    fprintf(o, "        if (!np) {\n");
    if (drop) { fprintf(o, "            rain_drop_%s(&v);\n", tn); }
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n        }\n");
    fprintf(o, "        if (was_null) rain_alloc_inc();\n");
    fprintf(o, "        xs->items = np; xs->cap = (uint32_t)nc;\n    }\n");
    fprintf(o, "    uint32_t idx = xs->len++; xs->items[idx] = v;\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)idx };\n}\n");
    emit_list_access_ops(o, tn, ct, drop);
}

void emit_sys_runtime(FILE *o) {
    assert(o != NULL);
    emit_bytes_slice_ext_runtime(o);
    emit_bytebuf_runtime(o);
    emit_float_sys_runtime(o);
    emit_file_buf_and_args_runtime(o);
    emit_file_ext_runtime(o);
    emit_file_rename_runtime(o);
    emit_file_rm_exists_runtime(o);
    emit_tcp_socket_runtime(o);
    emit_tcp_accept_api(o);
    emit_tcp_connect_runtime(o);
    emit_tcp_io_runtime(o);
    emit_tcp_recv_buf(o);
    emit_tcp_recv_and_close(o);
    emit_mock_stream_open(o);
    emit_mock_stream_io(o);
    emit_stream_file_runtime_a(o);
    emit_stream_file_runtime_b(o);
    emit_udp_bind_send_runtime(o);
    emit_udp_send_runtime(o);
    emit_udp_recv_close_runtime(o);
}
