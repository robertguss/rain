#include "rain_rt_core.h"

enum { RAIN_JSON_MAX_DEPTH = 64u, RAIN_JSON_KSET_INL = 4u };

static bool rain_utf8_valid_raw(const uint8_t *p, uint32_t n) {
    uint32_t i = 0u;
    while (i < n) {
        while (i + 8u <= n) {
            uint64_t w = 0ull;
            rain_mem_copy(&w, p + i, 8u);
            if ((w & 0x8080808080808080ull) != 0ull) break;
            i += 8u;
        }
        if (i >= n) break;
        uint8_t b0 = p[i];
        if (b0 < 0x80u) { i += 1u; continue; }
        if (b0 >= 0xC2u && b0 <= 0xDFu) {
            if (i + 1u >= n || (p[i + 1u] & 0xC0u) != 0x80u) return false;
            i += 2u; continue;
        }
        if (b0 >= 0xE0u && b0 <= 0xEFu) {
            if (i + 2u >= n) return false;
            uint8_t b1 = p[i + 1u];
            uint8_t b2 = p[i + 2u];
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u) return false;
            if (b0 == 0xE0u && b1 < 0xA0u) return false;
            if (b0 == 0xEDu && b1 >= 0xA0u) return false;
            i += 3u; continue;
        }
        if (b0 >= 0xF0u && b0 <= 0xF4u) {
            if (i + 3u >= n) return false;
            uint8_t b1 = p[i + 1u];
            uint8_t b2 = p[i + 2u];
            uint8_t b3 = p[i + 3u];
            if ((b1 & 0xC0u) != 0x80u || (b2 & 0xC0u) != 0x80u || (b3 & 0xC0u) != 0x80u) {
                return false;
            }
            if (b0 == 0xF0u && b1 < 0x90u) return false;
            if (b0 == 0xF4u && b1 >= 0x90u) return false;
            i += 4u; continue;
        }
        return false;
    }
    return true;
}

static int32_t rain_jcur_hex(uint8_t c) {
    if (c >= (uint8_t)'0' && c <= (uint8_t)'9') return (int32_t)(c - (uint8_t)'0');
    if (c >= (uint8_t)'A' && c <= (uint8_t)'F') return (int32_t)(c - (uint8_t)'A' + 10u);
    if (c >= (uint8_t)'a' && c <= (uint8_t)'f') return (int32_t)(c - (uint8_t)'a' + 10u);
    return -1;
}

static bool rain_jcur_hex4(RainJsonCur *c, uint32_t *out, uint32_t *err) {
    if (c->pos + 4u > c->len) { *err = RAIN_JERR_EOF; return false; }
    uint32_t v = 0u;
    for (uint32_t i = 0u; i < 4u; i++) {
        int32_t d = rain_jcur_hex(c->p[c->pos + i]);
        if (d < 0) { *err = RAIN_JERR_UNICODE; return false; }
        v = (v << 4u) | (uint32_t)d;
    }
    c->pos += 4u;
    *out = v;
    return true;
}

static bool rain_jcur_push_cp(Rain_ByteBuf *b, uint32_t cp, uint32_t *err) {
    uint8_t tmp[4];
    uint32_t n = 0u;
    if (cp < 0x80u) {
        tmp[0] = (uint8_t)cp; n = 1u;
    } else if (cp < 0x800u) {
        tmp[0] = (uint8_t)(0xC0u | (cp >> 6u));
        tmp[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 2u;
    } else if (cp < 0x10000u) {
        tmp[0] = (uint8_t)(0xE0u | (cp >> 12u));
        tmp[1] = (uint8_t)(0x80u | ((cp >> 6u) & 0x3Fu));
        tmp[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 3u;
    } else {
        tmp[0] = (uint8_t)(0xF0u | (cp >> 18u));
        tmp[1] = (uint8_t)(0x80u | ((cp >> 12u) & 0x3Fu));
        tmp[2] = (uint8_t)(0x80u | ((cp >> 6u) & 0x3Fu));
        tmp[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
        n = 4u;
    }
    if (!rain_buf_append_raw(b, tmp, n).is_ok) { *err = RAIN_JERR_OOM; return false; }
    return true;
}

static bool rain_jcur_unesc_one(RainJsonCur *c, Rain_ByteBuf *b, uint32_t *err) {
    if (c->pos >= c->len) { *err = RAIN_JERR_EOF; return false; }
    uint8_t ch = c->p[c->pos++];
    uint8_t out = 0u;
    if (ch == (uint8_t)'"' || ch == (uint8_t)'\\' || ch == (uint8_t)'/') out = ch;
    else if (ch == (uint8_t)'b') out = 0x08u;
    else if (ch == (uint8_t)'f') out = 0x0Cu;
    else if (ch == (uint8_t)'n') out = 0x0Au;
    else if (ch == (uint8_t)'r') out = 0x0Du;
    else if (ch == (uint8_t)'t') out = 0x09u;
    else if (ch == (uint8_t)'u') {
        uint32_t u1 = 0u;
        if (!rain_jcur_hex4(c, &u1, err)) return false;
        if (u1 >= 0xDC00u && u1 <= 0xDFFFu) { *err = RAIN_JERR_UNICODE; return false; }
        uint32_t cp = u1;
        if (u1 >= 0xD800u && u1 <= 0xDBFFu) {
            if (c->pos + 2u > c->len) { *err = RAIN_JERR_UNICODE; return false; }
            if (c->p[c->pos] != (uint8_t)'\\' || c->p[c->pos + 1u] != (uint8_t)'u') {
                *err = RAIN_JERR_UNICODE; return false;
            }
            c->pos += 2u;
            uint32_t u2 = 0u;
            if (!rain_jcur_hex4(c, &u2, err)) return false;
            if (u2 < 0xDC00u || u2 > 0xDFFFu) { *err = RAIN_JERR_UNICODE; return false; }
            cp = 0x10000u + (((u1 - 0xD800u) << 10u) | (u2 - 0xDC00u));
        }
        return rain_jcur_push_cp(b, cp, err);
    } else {
        *err = RAIN_JERR_SYNTAX; return false;
    }
    if (!rain_buf_push_byte(b, (int64_t)out).is_ok) { *err = RAIN_JERR_OOM; return false; }
    return true;
}

static bool rain_jcur_read_str_esc(RainJsonCur *c, uint32_t start, Rain_Bytes *out,
                                   uint32_t *err) {
    RainRes_ByteBuf_Int br = rain_buf_new(32);
    if (!br.is_ok) { *err = RAIN_JERR_OOM; return false; }
    Rain_ByteBuf b = br.ok;
    if (c->pos > start && !rain_buf_append_raw(&b, c->p + start, c->pos - start).is_ok) {
        (void)rain_buf_free(b); *err = RAIN_JERR_OOM; return false;
    }
    uint32_t run = c->pos;
    while (c->pos < c->len) {
        uint8_t ch = c->p[c->pos];
        if (ch == (uint8_t)'"') {
            if (c->pos > run && !rain_buf_append_raw(&b, c->p + run, c->pos - run).is_ok) {
                (void)rain_buf_free(b); *err = RAIN_JERR_OOM; return false;
            }
            c->pos += 1u;
            if (!rain_utf8_valid_raw(b.data, b.len)) {
                (void)rain_buf_free(b); *err = RAIN_JERR_UNICODE; return false;
            }
            if (!rain_buf_into_bytes(&b, out)) { *err = RAIN_JERR_OOM; return false; }
            return true;
        }
        if (ch < 0x20u) { (void)rain_buf_free(b); *err = RAIN_JERR_SYNTAX; return false; }
        if (ch != (uint8_t)'\\') { c->pos += 1u; continue; }
        if (c->pos > run && !rain_buf_append_raw(&b, c->p + run, c->pos - run).is_ok) {
            (void)rain_buf_free(b); *err = RAIN_JERR_OOM; return false;
        }
        c->pos += 1u;
        if (!rain_jcur_unesc_one(c, &b, err)) { (void)rain_buf_free(b); return false; }
        run = c->pos;
    }
    (void)rain_buf_free(b);
    *err = RAIN_JERR_EOF;
    return false;
}

bool rain_jcur_read_key_slow(RainJsonCur *c, uint32_t start, Rain_Slice *raw_out,
                             Rain_Bytes *esc_out, bool *is_esc, uint32_t *err) {
    while (c->pos < c->len) {
        uint8_t ch = c->p[c->pos];
        if (ch == (uint8_t)'"') {
            uint32_t n = c->pos - start;
            if (!rain_utf8_valid_raw(c->p + start, n)) {
                *err = RAIN_JERR_UNICODE; return false;
            }
            c->pos += 1u;
            *is_esc = false;
            raw_out->ptr = c->p + start;
            raw_out->len = n;
            return true;
        }
        if (ch == (uint8_t)'\\') {
            if (!rain_jcur_read_str_esc(c, start, esc_out, err)) return false;
            *is_esc = true;
            raw_out->ptr = rain_bytes_ptr(esc_out);
            raw_out->len = rain_bytes_raw_len(esc_out);
            return true;
        }
        if (ch < 0x20u) { *err = RAIN_JERR_SYNTAX; return false; }
        c->pos += 1u;
    }
    *err = RAIN_JERR_EOF;
    return false;
}

static bool rain_jcur_scan_num(RainJsonCur *c, uint32_t *start_out, bool *is_flt,
                               uint32_t *err) {
    rain_jcur_skip_ws(c);
    if (c->pos >= c->len) { *err = RAIN_JERR_EOF; return false; }
    uint32_t start = c->pos;
    uint8_t ch = c->p[c->pos];
    if (ch != (uint8_t)'-' && (ch < (uint8_t)'0' || ch > (uint8_t)'9')) {
        *err = (ch == (uint8_t)'"' || ch == (uint8_t)'[' || ch == (uint8_t)'{' ||
                ch == (uint8_t)'t' || ch == (uint8_t)'f' || ch == (uint8_t)'n')
                   ? RAIN_JERR_TYPE : RAIN_JERR_SYNTAX;
        return false;
    }
    if (ch == (uint8_t)'-') c->pos += 1u;
    if (c->pos >= c->len || c->p[c->pos] < (uint8_t)'0' || c->p[c->pos] > (uint8_t)'9') {
        *err = RAIN_JERR_NUMBER; return false;
    }
    if (c->p[c->pos] == (uint8_t)'0') {
        c->pos += 1u;
        if (c->pos < c->len && c->p[c->pos] >= (uint8_t)'0' && c->p[c->pos] <= (uint8_t)'9') {
            *err = RAIN_JERR_NUMBER; return false;
        }
    } else {
        while (c->pos < c->len && c->p[c->pos] >= (uint8_t)'0' && c->p[c->pos] <= (uint8_t)'9') {
            c->pos += 1u;
        }
    }
    bool flt = false;
    if (c->pos < c->len && c->p[c->pos] == (uint8_t)'.') {
        flt = true; c->pos += 1u;
        if (c->pos >= c->len || c->p[c->pos] < (uint8_t)'0' || c->p[c->pos] > (uint8_t)'9') {
            *err = RAIN_JERR_NUMBER; return false;
        }
        while (c->pos < c->len && c->p[c->pos] >= (uint8_t)'0' && c->p[c->pos] <= (uint8_t)'9') {
            c->pos += 1u;
        }
    }
    if (c->pos < c->len && (c->p[c->pos] == (uint8_t)'e' || c->p[c->pos] == (uint8_t)'E')) {
        flt = true; c->pos += 1u;
        if (c->pos < c->len && (c->p[c->pos] == (uint8_t)'+' || c->p[c->pos] == (uint8_t)'-')) {
            c->pos += 1u;
        }
        if (c->pos >= c->len || c->p[c->pos] < (uint8_t)'0' || c->p[c->pos] > (uint8_t)'9') {
            *err = RAIN_JERR_NUMBER; return false;
        }
        while (c->pos < c->len && c->p[c->pos] >= (uint8_t)'0' && c->p[c->pos] <= (uint8_t)'9') {
            c->pos += 1u;
        }
    }
    *start_out = start;
    *is_flt = flt;
    return true;
}

bool rain_jcur_read_i64_slow(RainJsonCur *c, int64_t *out, uint32_t *err) {
    (void)out;
    uint32_t start = 0u;
    bool flt = false;
    if (!rain_jcur_scan_num(c, &start, &flt, err)) return false;
    *err = flt ? RAIN_JERR_TYPE : RAIN_JERR_NUMBER;
    return false;
}

bool rain_jcur_read_u64(RainJsonCur *c, uint64_t *out, uint32_t *err) {
    uint32_t start = 0u;
    bool flt = false;
    if (!rain_jcur_scan_num(c, &start, &flt, err)) return false;
    if (flt) { *err = RAIN_JERR_TYPE; return false; }
    if (c->p[start] == (uint8_t)'-') { *err = RAIN_JERR_NUMBER; return false; }
    uint64_t acc = 0ull;
    for (uint32_t i = start; i < c->pos; i++) {
        uint64_t d = (uint64_t)(c->p[i] - (uint8_t)'0');
        if (acc > 1844674407370955161ull || (acc == 1844674407370955161ull && d > 5ull)) {
            *err = RAIN_JERR_NUMBER; return false;
        }
        acc = acc * 10ull + d;
    }
    *out = acc;
    return true;
}

bool rain_jcur_read_f64(RainJsonCur *c, double *out, uint32_t *err) {
    uint32_t start = 0u;
    bool flt = false;
    if (!rain_jcur_scan_num(c, &start, &flt, err)) return false;
    Rain_Slice sl = { c->p + start, c->pos - start };
    RainRes_Float64_Int r = rain_slice_parse_float(sl);
    if (!r.is_ok || !rain_float_is_finite(r.ok)) { *err = RAIN_JERR_NUMBER; return false; }
    *out = rain_float_canon(r.ok);
    return true;
}

bool rain_jcur_read_f32(RainJsonCur *c, float *out, uint32_t *err) {
    uint32_t start = 0u;
    bool flt = false;
    if (!rain_jcur_scan_num(c, &start, &flt, err)) return false;
    Rain_Slice sl = { c->p + start, c->pos - start };
    RainRes_Float64_Int r = rain_slice_parse_float(sl);
    if (!r.is_ok) { *err = RAIN_JERR_NUMBER; return false; }
    float fv = (float)r.ok;
    if (!rain_f32_is_finite(fv)) { *err = RAIN_JERR_NUMBER; return false; }
    *out = rain_f32_canon(fv);
    return true;
}

void rain_jkset_init(RainJsonKeySet *ks) {
    ks->heap = NULL;
    ks->count = 0u;
    ks->cap = RAIN_JSON_KSET_INL;
}

void rain_jkset_free(RainJsonKeySet *ks) {
    RainJsonKeyEntry *arr = ks->heap != NULL ? ks->heap : ks->inl;
    for (uint32_t i = 0u; i < ks->count; i++) {
        if (arr[i].owned) rain_drop_Bytes(&arr[i].esc);
    }
    if (ks->heap != NULL) { rain_rt_free(ks->heap); ks->heap = NULL; }
    ks->count = 0u;
}

bool rain_jkset_insert(RainJsonKeySet *ks, Rain_Slice raw, Rain_Bytes esc, bool is_esc,
                       uint32_t *err) {
    RainJsonKeyEntry *arr = ks->heap != NULL ? ks->heap : ks->inl;
    uint64_t h = (uint64_t)rain_hash_raw_bytes(raw.ptr, raw.len);
    for (uint32_t i = 0u; i < ks->count; i++) {
        if (arr[i].hash == h && arr[i].len == raw.len &&
            (raw.len == 0u || rain_mem_cmp(arr[i].ptr, raw.ptr, raw.len) == 0)) {
            if (is_esc) rain_drop_Bytes(&esc);
            *err = RAIN_JERR_SYNTAX;
            return false;
        }
    }
    if (ks->count >= ks->cap) {
        if (rain_sim_fault(RAIN_SIM_OOM, "oom", "json_kset")) {
            if (is_esc) rain_drop_Bytes(&esc);
            *err = RAIN_JERR_OOM;
            return false;
        }
        uint32_t nc = ks->cap * 2u;
        RainJsonKeyEntry *np = (RainJsonKeyEntry *)rain_rt_malloc(
            (size_t)nc * sizeof(RainJsonKeyEntry));
        if (!np) {
            if (is_esc) rain_drop_Bytes(&esc);
            *err = RAIN_JERR_OOM;
            return false;
        }
        rain_mem_copy(np, arr, (size_t)ks->count * sizeof(RainJsonKeyEntry));
        for (uint32_t i = 0u; i < ks->count; i++) {
            if (np[i].owned) np[i].ptr = rain_bytes_ptr(&np[i].esc);
        }
        if (ks->heap != NULL) rain_rt_free(ks->heap);
        ks->heap = np;
        ks->cap = nc;
        arr = np;
    }
    RainJsonKeyEntry *e = &arr[ks->count++];
    e->hash = h;
    e->len = raw.len;
    e->owned = is_esc;
    if (is_esc) {
        e->esc = esc;
        e->ptr = rain_bytes_ptr(&e->esc);
    } else {
        e->ptr = raw.ptr;
    }
    return true;
}

static bool rain_jcur_skip_obj(RainJsonCur *c, uint32_t *err) {
    if (c->depth >= RAIN_JSON_MAX_DEPTH) { *err = RAIN_JERR_DEPTH; return false; }
    c->depth += 1u;
    c->pos += 1u;
    rain_jcur_skip_ws(c);
    if (c->pos < c->len && c->p[c->pos] == (uint8_t)'}') {
        c->pos += 1u; c->depth -= 1u; return true;
    }
    RainJsonKeySet ks;
    rain_jkset_init(&ks);
    for (;;) {
        Rain_Slice raw = { NULL, 0u };
        Rain_Bytes esc;
        bool is_esc = false;
        if (!rain_jcur_read_obj_key(c, &raw, &esc, &is_esc, err)) {
            rain_jkset_free(&ks); c->depth -= 1u; return false;
        }
        if (!rain_jkset_insert(&ks, raw, esc, is_esc, err)) {
            rain_jkset_free(&ks); c->depth -= 1u; return false;
        }
        if (!rain_jcur_expect(c, (uint8_t)':', err) || !rain_jcur_skip_value(c, err)) {
            rain_jkset_free(&ks); c->depth -= 1u; return false;
        }
        rain_jcur_skip_ws(c);
        if (c->pos >= c->len) {
            *err = RAIN_JERR_EOF; rain_jkset_free(&ks); c->depth -= 1u; return false;
        }
        if (c->p[c->pos] == (uint8_t)',') { c->pos += 1u; continue; }
        if (c->p[c->pos] == (uint8_t)'}') {
            c->pos += 1u; rain_jkset_free(&ks); c->depth -= 1u; return true;
        }
        *err = RAIN_JERR_SYNTAX; rain_jkset_free(&ks); c->depth -= 1u; return false;
    }
}

static bool rain_jcur_skip_arr(RainJsonCur *c, uint32_t *err) {
    if (c->depth >= RAIN_JSON_MAX_DEPTH) { *err = RAIN_JERR_DEPTH; return false; }
    c->depth += 1u;
    c->pos += 1u;
    rain_jcur_skip_ws(c);
    if (c->pos < c->len && c->p[c->pos] == (uint8_t)']') {
        c->pos += 1u; c->depth -= 1u; return true;
    }
    for (;;) {
        if (!rain_jcur_skip_value(c, err)) { c->depth -= 1u; return false; }
        rain_jcur_skip_ws(c);
        if (c->pos >= c->len) { *err = RAIN_JERR_EOF; c->depth -= 1u; return false; }
        if (c->p[c->pos] == (uint8_t)',') { c->pos += 1u; continue; }
        if (c->p[c->pos] == (uint8_t)']') { c->pos += 1u; c->depth -= 1u; return true; }
        *err = RAIN_JERR_SYNTAX; c->depth -= 1u; return false;
    }
}

bool rain_jcur_skip_value(RainJsonCur *c, uint32_t *err) {
    rain_jcur_skip_ws(c);
    if (c->pos >= c->len) { *err = RAIN_JERR_EOF; return false; }
    uint8_t ch = c->p[c->pos];
    if (ch == (uint8_t)'{') return rain_jcur_skip_obj(c, err);
    if (ch == (uint8_t)'[') return rain_jcur_skip_arr(c, err);
    if (ch == (uint8_t)'"') {
        Rain_Slice raw = { NULL, 0u };
        Rain_Bytes esc;
        bool is_esc = false;
        if (!rain_jcur_read_key(c, &raw, &esc, &is_esc, err)) return false;
        if (is_esc) rain_drop_Bytes(&esc);
        return true;
    }
    if (ch == (uint8_t)'n') {
        if (c->pos + 4u > c->len) { *err = RAIN_JERR_EOF; return false; }
        if (rain_mem_cmp(c->p + c->pos, "null", 4u) != 0) {
            *err = RAIN_JERR_SYNTAX; return false;
        }
        c->pos += 4u; return true;
    }
    if (ch == (uint8_t)'t' || ch == (uint8_t)'f') {
        bool bv = false;
        return rain_jcur_read_bool(c, &bv, err);
    }
    uint32_t start = 0u;
    bool flt = false;
    return rain_jcur_scan_num(c, &start, &flt, err);
}

uint32_t rain_jenc_write_bytes_slow(Rain_ByteBuf *out, const uint8_t *p, uint32_t n) {
    static const uint8_t hx[16] = "0123456789abcdef";
    uint8_t hi = 0u;
    for (uint32_t i = 0u; i < n; i++) hi |= p[i];
    if ((hi & 0x80u) != 0u && !rain_utf8_valid_raw(p, n)) return RAIN_JERR_UNICODE;
    if (out->cap - out->len < n + 2u && !rain_buf_grow(out, n + 2u)) return RAIN_JERR_OOM;
    out->data[out->len++] = (uint8_t)'"';
    uint32_t run = 0u;
    for (uint32_t i = 0u; i < n; i++) {
        uint8_t c = p[i];
        if (c >= 0x20u && c != (uint8_t)'"' && c != (uint8_t)'\\') continue;
        if (i > run && !rain_buf_append_raw(out, p + run, i - run).is_ok) return RAIN_JERR_OOM;
        uint8_t esc[6];
        uint32_t elen = 2u;
        esc[0] = (uint8_t)'\\';
        if (c == (uint8_t)'"') esc[1] = (uint8_t)'"';
        else if (c == (uint8_t)'\\') esc[1] = (uint8_t)'\\';
        else if (c == 0x08u) esc[1] = (uint8_t)'b';
        else if (c == 0x0Cu) esc[1] = (uint8_t)'f';
        else if (c == 0x0Au) esc[1] = (uint8_t)'n';
        else if (c == 0x0Du) esc[1] = (uint8_t)'r';
        else if (c == 0x09u) esc[1] = (uint8_t)'t';
        else {
            esc[1] = (uint8_t)'u'; esc[2] = (uint8_t)'0'; esc[3] = (uint8_t)'0';
            esc[4] = hx[c >> 4u]; esc[5] = hx[c & 0x0Fu];
            elen = 6u;
        }
        if (!rain_buf_append_raw(out, esc, elen).is_ok) return RAIN_JERR_OOM;
        run = i + 1u;
    }
    if (n > run && !rain_buf_append_raw(out, p + run, n - run).is_ok) return RAIN_JERR_OOM;
    if (!rain_buf_push_byte(out, (int64_t)'"').is_ok) return RAIN_JERR_OOM;
    return RAIN_JERR_OK;
}
