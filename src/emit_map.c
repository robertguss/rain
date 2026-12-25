#include "rainc.h"
#include <string.h>

typedef struct {
    const char *type;
    const char *prefix;
    const char *suffix;
    const char *key;
    const char *key_type;
    const char *eq;
    const char *hash;
    const TypeRef *key_ref;
    bool key_drop;
} Table;

static void emit_key_hash_stmt(FILE *o, const TypeRef *kt, const char *hash_sym,
                               const char *kp, const char *seed_expr) {
    assert(o != NULL);
    assert(kt != NULL);
    if (strcmp(kt->name, "Bytes") == 0) {
        fprintf(o, "    uint64_t h = rain_hash_bytes_keyed("
                   "rain_bytes_ptr(%s), rain_bytes_raw_len(%s), %s);\n",
                kp, kp, seed_expr);
    } else if (strcmp(kt->name, "Slice") == 0) {
        fprintf(o, "    uint64_t h = rain_hash_bytes_keyed((%s)->ptr, (%s)->len, %s);\n",
                kp, kp, seed_expr);
    } else {
        fprintf(o, "    uint64_t h = rain_mix_u64((uint64_t)%s(%s) ^ %s);\n",
                hash_sym, kp, seed_expr);
    }
}

static void emit_table_basic(FILE *o, const Table *t, const char *vn, bool v_drop) {
    const char *tp = t->type;
    const char *p = t->prefix;
    const char *s = t->suffix;
    fprintf(o, "\nstatic inline RainRes_%s_%s_Int rain_%s_new_%s(int64_t cap) {\n", tp, s, p, s);
    fprintf(o, "    uint32_t rc = rain_map_round_cap(cap);\n");
    fprintf(o, "    if (rc == 0u) return (RainRes_%s_%s_Int){ .is_ok = false, .err = 1 };\n",
            tp, s);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"%s_new\"))\n", p);
    fprintf(o, "        return (RainRes_%s_%s_Int){ .is_ok = false, .err = 2 };\n", tp, s);
    fprintf(o, "    uint32_t *idx = NULL;\n"
               "    uint8_t *ctrl = rain_swiss_alloc_table(rc, &idx);\n");
    fprintf(o, "    if (!ctrl) return (RainRes_%s_%s_Int){ .is_ok = false, .err = 2 };\n", tp, s);
    fprintf(o, "    rain_alloc_inc();\n"
               "    uint32_t ecap = cap > 0 ? (uint32_t)cap : 0u;\n"
               "    Rain_%sEntry_%s *ent = NULL;\n"
               "    RainSwissMeta *meta = NULL;\n"
               "    if (ecap > 0u) {\n"
               "        if ((uint64_t)ecap > SIZE_MAX / sizeof(*ent) ||\n"
               "            (uint64_t)ecap > SIZE_MAX / sizeof(*meta) ||\n"
               "            rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"%s_new\") ||\n"
               "            !(ent = (Rain_%sEntry_%s *)rain_rt_malloc("
               "(size_t)ecap * sizeof(*ent)))) {\n"
               "            rain_rt_free(ctrl); rain_alloc_dec();\n"
               "            return (RainRes_%s_%s_Int){ .is_ok = false, .err = 2 };\n"
               "        }\n        rain_alloc_inc();\n"
               "        if (!(meta = (RainSwissMeta *)rain_rt_malloc("
               "(size_t)ecap * sizeof(*meta)))) {\n"
               "            rain_rt_free(ent); rain_alloc_dec();\n"
               "            rain_rt_free(ctrl); rain_alloc_dec();\n"
               "            return (RainRes_%s_%s_Int){ .is_ok = false, .err = 2 };\n"
               "        }\n        rain_alloc_inc();\n    }\n",
            tp, s, p, tp, s, tp, s, tp, s);
    fprintf(o, "    return (RainRes_%s_%s_Int){ .is_ok = true,\n"
               "        .ok = { .ctrl = ctrl, .idx = idx, .entries = ent, .meta = meta,\n"
               "                .len = 0u, .cap = rc, .ecap = ecap, .used = 0u,\n"
               "                .seed = rain_map_next_seed() } };\n}\n", tp, s);
    fprintf(o, "static inline int rain_%s_free_%s(Rain_%s_%s m) {\n", p, s, tp, s);
    if (t->key_drop || v_drop) {
        fprintf(o, "    if (m.entries) { for (uint32_t i = 0u; i < m.len; i++) {");
        if (t->key_drop) { fprintf(o, " rain_drop_%s(&m.entries[i].key);", t->key); }
        if (v_drop) { fprintf(o, " rain_drop_%s(&m.entries[i].val);", vn); }
        fprintf(o, " } }\n");
    }
    fprintf(o, "    if (m.meta) { rain_rt_free(m.meta); rain_alloc_dec(); }\n"
               "    if (m.entries) { rain_rt_free(m.entries); rain_alloc_dec(); }\n"
               "    if (m.ctrl) { rain_rt_free(m.ctrl); rain_alloc_dec(); }\n"
               "    return 0;\n}\n");
    fprintf(o, "static inline void rain_drop_%s_%s(Rain_%s_%s *p) {\n"
               "    (void)rain_%s_free_%s(*p); rain_mem_set(p, 0, sizeof(*p));\n}\n",
            tp, s, tp, s, p, s);
    fprintf(o, "static inline void rain_cu_drop_%s_%s(void *p) {\n"
               "    rain_drop_%s_%s((Rain_%s_%s *)p);\n}\n", tp, s, tp, s, tp, s);
    fprintf(o, "static inline int64_t rain_%s_len_%s(const Rain_%s_%s *m) {\n"
               "    return (int64_t)m->len;\n}\n", p, s, tp, s);
    fprintf(o, "static inline int64_t rain_%s_cap_%s(const Rain_%s_%s *m) {\n"
               "    return (int64_t)m->cap;\n}\n", p, s, tp, s);
    fprintf(o, "static inline int rain_%s_clear_%s(Rain_%s_%s *m) {\n", p, s, tp, s);
    if (t->key_drop || v_drop) {
        fprintf(o, "    if (m->entries) { for (uint32_t i = 0u; i < m->len; i++) {");
        if (t->key_drop) { fprintf(o, " rain_drop_%s(&m->entries[i].key);", t->key); }
        if (v_drop) { fprintf(o, " rain_drop_%s(&m->entries[i].val);", vn); }
        fprintf(o, " } }\n");
    }
    fprintf(o, "    if (m->ctrl && m->cap > 0u)\n"
               "        rain_mem_set(m->ctrl, RAIN_SWISS_EMPTY, (size_t)m->cap + 8u);\n"
               "    m->len = 0u; m->used = 0u; return 0;\n}\n");
}

static void emit_table_clone(FILE *o, const Table *t, const char *vn, bool v_drop) {
    const char *tp = t->type;
    const char *p = t->prefix;
    const char *s = t->suffix;
    fprintf(o, "static inline bool rain_clone_try_%s_%s("
               "const Rain_%s_%s *s, Rain_%s_%s *o) {\n"
               "    uint32_t rc = s->cap >= 8u ? s->cap : 8u;\n"
               "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"%s_new\")) {\n"
               "        rain_mem_set(o, 0, sizeof(*o)); return false;\n    }\n"
               "    uint32_t *idx = NULL;\n"
               "    uint8_t *ctrl = rain_swiss_alloc_table(rc, &idx);\n"
               "    if (!ctrl) { rain_mem_set(o, 0, sizeof(*o)); return false; }\n"
               "    rain_alloc_inc();\n"
               "    Rain_%s_%s r = { .ctrl = ctrl, .idx = idx, .entries = NULL, .meta = NULL,\n"
               "        .len = 0u, .cap = rc, .ecap = 0u, .used = 0u, .seed = s->seed };\n"
               "    if (s->len > 0u && s->ctrl && s->entries && s->meta) {\n"
               "        if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"%s_new\") ||\n"
               "            (uint64_t)s->len > SIZE_MAX / sizeof(*r.entries) ||\n"
               "            (uint64_t)s->len > SIZE_MAX / sizeof(*r.meta) ||\n"
               "            !(r.entries = (Rain_%sEntry_%s *)rain_rt_malloc(\n"
               "                (size_t)s->len * sizeof(*r.entries)))) {\n"
               "            rain_drop_%s_%s(&r); rain_mem_set(o, 0, sizeof(*o)); return false;\n"
               "        }\n        rain_alloc_inc();\n"
               "        if (!(r.meta = (RainSwissMeta *)rain_rt_malloc(\n"
               "                (size_t)s->len * sizeof(*r.meta)))) {\n"
               "            rain_drop_%s_%s(&r); rain_mem_set(o, 0, sizeof(*o)); return false;\n"
               "        }\n        rain_alloc_inc(); r.ecap = s->len;\n"
               "        rain_mem_copy(ctrl, s->ctrl, (size_t)rc * 5u + 8u);\n"
               "        rain_mem_copy(r.meta, s->meta, (size_t)s->len * sizeof(*r.meta));\n"
               "        r.used = s->used;\n",
            tp, s, tp, s, tp, s, p, tp, s, p, tp, s, tp, s, tp, s);
    if (!t->key_drop && !v_drop) {
        fprintf(o, "        rain_mem_copy(r.entries, s->entries,\n"
                   "            (size_t)s->len * sizeof(*r.entries));\n"
                   "        r.len = s->len;\n");
    } else {
        fprintf(o, "        for (uint32_t i = 0u; i < s->len; i++) {\n"
                   "            Rain_%sEntry_%s it; rain_mem_set(&it, 0, sizeof(it));\n", tp, s);
        if (t->key_drop) {
            fprintf(o, "            if (!rain_clone_try_%s(&s->entries[i].key, &it.key)) {\n"
                       "                rain_drop_%s_%s(&r); rain_mem_set(o, 0, sizeof(*o));\n"
                       "                return false;\n            }\n", t->key, tp, s);
        } else {
            fprintf(o, "            it.key = s->entries[i].key;\n");
        }
        if (v_drop) {
            fprintf(o, "            if (!rain_clone_try_%s(&s->entries[i].val, &it.val)) {\n", vn);
            if (t->key_drop) { fprintf(o, "                rain_drop_%s(&it.key);\n", t->key); }
            fprintf(o, "                rain_drop_%s_%s(&r); rain_mem_set(o, 0, sizeof(*o));\n"
                       "                return false;\n            }\n", tp, s);
        } else if (vn != NULL) {
            fprintf(o, "            it.val = s->entries[i].val;\n");
        }
        fprintf(o, "            r.entries[r.len++] = it;\n        }\n");
    }
    fprintf(o, "    }\n    *o = r; return true;\n}\n");
}

static void emit_probe(FILE *o, const Table *t, bool slice) {
    assert(t != NULL);
    assert(!slice || strcmp(t->key_ref->name, "Bytes") == 0);
    const char *mode = slice ? "_slice" : "";
    fprintf(o, "static inline RainTableProbe rain_%s_probe%s_%s(", t->prefix, mode, t->suffix);
    fprintf(o, "const Rain_%s_%s *m, const %s *k) {\n", t->type, t->suffix,
            slice ? "Rain_Slice" : t->key_type);
    if (slice) {
        fprintf(o, "    uint64_t h = rain_hash_bytes_keyed(k->ptr, k->len, m->seed);\n");
    } else {
        emit_key_hash_stmt(o, t->key_ref, t->hash, "k", "m->seed");
    }
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n"
               "    uint32_t pos = (uint32_t)h & mask;\n"
               "    uint8_t h2 = (uint8_t)(h >> 57u);\n"
               "    uint32_t step = 0u, ins = RAIN_SWISS_NONE;\n"
               "    for (;;) {\n"
               "        uint64_t w = rain_swiss_load8(m->ctrl + pos);\n"
               "        uint64_t mm = rain_swar_match(w, h2);\n"
               "        while (mm != 0ull) {\n"
               "            uint32_t lane = (uint32_t)__builtin_ctzll(mm) >> 3u;\n"
               "            uint32_t slot = (pos + lane) & mask;\n"
               "            uint32_t ei = m->idx[slot];\n");
    if (slice) {
        fprintf(o, "            const Rain_Bytes *ek = &m->entries[ei].key;\n"
                   "            if (rain_bytes_raw_len(ek) == k->len &&\n"
                   "                (!k->len || !rain_mem_cmp(rain_bytes_ptr(ek),"
                   " k->ptr, k->len)))\n");
    } else {
        fprintf(o, "            if (%s(&m->entries[ei].key, k))\n", t->eq);
    }
    fprintf(o, "                return (RainTableProbe){ slot, ei, h2, true };\n"
               "            mm &= mm - 1ull;\n        }\n"
               "        uint64_t em = rain_swar_empty(w);\n"
               "        if (em != 0ull) {\n"
               "            if (ins == RAIN_SWISS_NONE) {\n"
               "                uint32_t lane = (uint32_t)__builtin_ctzll(em) >> 3u;\n"
               "                ins = (pos + lane) & mask;\n            }\n"
               "            return (RainTableProbe){ ins, (uint32_t)h, h2, false };\n        }\n"
               "        if (ins == RAIN_SWISS_NONE) {\n"
               "            uint64_t dm = rain_swar_free(w);\n"
               "            if (dm != 0ull) {\n"
               "                uint32_t lane = (uint32_t)__builtin_ctzll(dm) >> 3u;\n"
               "                ins = (pos + lane) & mask;\n            }\n        }\n"
               "        step += 8u; pos = (pos + step) & mask;\n    }\n}\n");
    fprintf(o, "static inline bool rain_%s_has%s_%s(", t->prefix, mode, t->suffix);
    fprintf(o, "const Rain_%s_%s *m, const %s *k) {\n", t->type, t->suffix,
            slice ? "Rain_Slice" : t->key_type);
    fprintf(o, "    return rain_%s_probe%s_%s(m, k).found;\n}\n", t->prefix, mode, t->suffix);
}

static void emit_rehash_and_grow(FILE *o, const Table *t) {
    assert(o != NULL);
    assert(t != NULL);
    const char *p = t->prefix;
    const char *s = t->suffix;
    const char *tp = t->type;
    fprintf(o, "static inline uint32_t rain_%s_find_empty_%s("
               "const uint8_t *ctrl, uint32_t cap, uint32_t h1) {\n"
               "    uint32_t mask = cap - 1u, pos = h1 & mask, step = 0u;\n"
               "    for (;;) {\n"
               "        uint64_t em = rain_swar_empty(rain_swiss_load8(ctrl + pos));\n"
               "        if (em != 0ull)\n"
               "            return (pos + ((uint32_t)__builtin_ctzll(em) >> 3u)) & mask;\n"
               "        step += 8u; pos = (pos + step) & mask;\n    }\n}\n", p, s);
    fprintf(o, "static __attribute__((unused, noinline)) bool rain_%s_rehash_%s("
               "Rain_%s_%s *m, uint32_t ncap) {\n"
               "    if (ncap > RAIN_MAP_MAX_CAP) return false;\n"
               "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"%s_grow\")) return false;\n"
               "    uint32_t *nidx = NULL;\n"
               "    uint8_t *nctrl = rain_swiss_alloc_table(ncap, &nidx);\n"
               "    if (!nctrl) return false;\n"
               "    for (uint32_t i = 0u; i < m->len; i++) {\n"
               "        uint32_t h1 = m->meta[i].h1;\n"
               "        uint8_t h2 = m->ctrl[m->meta[i].slot];\n"
               "        uint32_t slot = rain_%s_find_empty_%s(nctrl, ncap, h1);\n"
               "        rain_swiss_ctrl_set(nctrl, ncap, slot, h2);\n"
               "        nidx[slot] = i;\n        m->meta[i].slot = slot;\n    }\n"
               "    rain_rt_free(m->ctrl);\n"
               "    m->ctrl = nctrl; m->idx = nidx; m->cap = ncap; m->used = m->len;\n"
               "    return true;\n}\n", p, s, tp, s, p, p, s);
    fprintf(o, "static __attribute__((unused, noinline)) bool rain_%s_grow_entries_%s("
               "Rain_%s_%s *m) {\n"
               "    uint64_t nec = m->ecap == 0u ? 8ull : (uint64_t)m->ecap * 2ull;\n"
               "    if (nec > (uint64_t)RAIN_MAP_MAX_LEN) nec = (uint64_t)RAIN_MAP_MAX_LEN;\n"
               "    if ((uint64_t)m->len >= nec || nec > SIZE_MAX / sizeof(*m->entries) ||\n"
               "        nec > SIZE_MAX / sizeof(*m->meta) ||\n"
               "        rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"%s_grow\")) return false;\n"
               "    bool was_e = (m->entries == NULL);\n"
               "    Rain_%sEntry_%s *np = (Rain_%sEntry_%s *)rain_rt_realloc(\n"
               "        m->entries, (size_t)nec * sizeof(*np));\n"
               "    if (!np) return false;\n"
               "    if (was_e) rain_alloc_inc();\n    m->entries = np;\n"
               "    bool was_m = (m->meta == NULL);\n"
               "    RainSwissMeta *nm = (RainSwissMeta *)rain_rt_realloc(\n"
               "        m->meta, (size_t)nec * sizeof(*nm));\n"
               "    if (!nm) return false;\n"
               "    if (was_m) rain_alloc_inc();\n"
               "    m->meta = nm; m->ecap = (uint32_t)nec; return true;\n}\n",
            p, s, tp, s, p, tp, s, tp, s);
    fprintf(o, "static inline bool rain_%s_ensure_insert_%s("
               "Rain_%s_%s *m, RainTableProbe *pr) {\n"
               "    uint32_t add = m->ctrl[pr->slot] == RAIN_SWISS_EMPTY ? 1u : 0u;\n"
               "    if ((uint64_t)(m->used + add) * 8ull > (uint64_t)m->cap * 7ull) {\n"
               "        uint32_t ncap = (uint64_t)(m->len + 1u) * 8ull > (uint64_t)m->cap * 7ull\n"
               "                            ? (m->cap >= RAIN_MAP_MAX_CAP ? 0u : m->cap * 2u)\n"
               "                            : m->cap;\n"
               "        if (ncap == 0u || !rain_%s_rehash_%s(m, ncap)) return false;\n"
               "        pr->slot = rain_%s_find_empty_%s(m->ctrl, m->cap, pr->idx);\n    }\n"
               "    if (m->len >= m->ecap && !rain_%s_grow_entries_%s(m)) return false;\n"
               "    return true;\n}\n", p, s, tp, s, p, s, p, s, p, s);
}

static void emit_put_take(FILE *o, const Table *t, const char *vn, const char *vct, bool vd) {
    const char *s = t->suffix;
    fprintf(o, "static inline RainRes_Bool_Int rain_map_put_take_%s(", s);
    fprintf(o, "Rain_Map_%s *m, const %s *k, %s v) {\n", s, t->key_type, vct);
    fprintf(o, "    RainTableProbe probe = rain_map_probe_%s(m, k);\n", s);
    fprintf(o, "    if (probe.found) {\n");
    if (vd) { fprintf(o, "        rain_drop_%s(&m->entries[probe.idx].val);\n", vn); }
    fprintf(o, "        m->entries[probe.idx].val = v;\n"
               "        return (RainRes_Bool_Int){ .is_ok = true, .ok = false };\n    }\n");
    fprintf(o, "    if (!rain_map_ensure_insert_%s(m, &probe)) {\n", s);
    if (vd) { fprintf(o, "        rain_drop_%s(&v);\n", vn); }
    fprintf(o, "        return (RainRes_Bool_Int){ .err = 2 };\n    }\n"
               "    Rain_MapEntry_%s item;\n", s);
    if (t->key_drop) {
        fprintf(o, "    if (!rain_clone_try_%s(k, &item.key)) {\n", t->key);
        if (vd) { fprintf(o, "        rain_drop_%s(&v);\n", vn); }
        fprintf(o, "        return (RainRes_Bool_Int){ .err = 2 };\n    }\n");
    } else {
        fprintf(o, "    item.key = *k;\n");
    }
    fprintf(o, "    item.val = v;\n"
               "    uint32_t ei = m->len++;\n    m->entries[ei] = item;\n"
               "    m->meta[ei] = (RainSwissMeta){ .h1 = probe.idx, .slot = probe.slot };\n"
               "    if (m->ctrl[probe.slot] == RAIN_SWISS_EMPTY) m->used++;\n"
               "    rain_swiss_ctrl_set(m->ctrl, m->cap, probe.slot, probe.h2);\n"
               "    m->idx[probe.slot] = ei;\n"
               "    return (RainRes_Bool_Int){ .is_ok = true, .ok = true };\n}\n");
}

static void emit_put(FILE *o, const Table *t, const char *vn, const char *vct, bool vd) {
    assert(o != NULL);
    assert(t != NULL);
    bool map = vn != NULL;
    const char *p = t->prefix;
    const char *s = t->suffix;
    fprintf(o, "static inline RainRes_Bool_Int rain_%s_%s_%s(", p, map ? "put" : "add", s);
    fprintf(o, "Rain_%s_%s *m, const %s *k", t->type, s, t->key_type);
    if (map) { fprintf(o, ", const %s *v", vct); }
    fprintf(o, ") {\n    RainTableProbe probe = rain_%s_probe_%s(m, k);\n", p, s);
    fprintf(o, "    if (probe.found) {\n");
    if (vd) {
        fprintf(o, "        %s nv; if (!rain_clone_try_%s(v, &nv))\n"
                   "            return (RainRes_Bool_Int){ .err = 2 };\n"
                   "        rain_drop_%s(&m->entries[probe.idx].val);\n"
                   "        m->entries[probe.idx].val = nv;\n", vct, vn, vn);
    } else if (map) {
        fprintf(o, "        m->entries[probe.idx].val = *v;\n");
    }
    fprintf(o, "        return (RainRes_Bool_Int){ .is_ok = true, .ok = false };\n    }\n"
               "    if (!rain_%s_ensure_insert_%s(m, &probe))\n"
               "        return (RainRes_Bool_Int){ .err = 2 };\n"
               "    Rain_%sEntry_%s item;\n", p, s, t->type, s);
    if (t->key_drop) {
        fprintf(o, "    if (!rain_clone_try_%s(k, &item.key))\n"
                   "        return (RainRes_Bool_Int){ .err = 2 };\n", t->key);
    } else {
        fprintf(o, "    item.key = *k;\n");
    }
    if (vd) {
        fprintf(o, "    if (!rain_clone_try_%s(v, &item.val)) {\n", vn);
        if (t->key_drop) { fprintf(o, "        rain_drop_%s(&item.key);\n", t->key); }
        fprintf(o, "        return (RainRes_Bool_Int){ .err = 2 };\n    }\n");
    } else if (map) {
        fprintf(o, "    item.val = *v;\n");
    }
    fprintf(o, "    uint32_t ei = m->len++;\n    m->entries[ei] = item;\n"
               "    m->meta[ei] = (RainSwissMeta){ .h1 = probe.idx, .slot = probe.slot };\n"
               "    if (m->ctrl[probe.slot] == RAIN_SWISS_EMPTY) m->used++;\n"
               "    rain_swiss_ctrl_set(m->ctrl, m->cap, probe.slot, probe.h2);\n"
               "    m->idx[probe.slot] = ei;\n"
               "    return (RainRes_Bool_Int){ .is_ok = true, .ok = true };\n}\n");
}

static void emit_remove(FILE *o, const Table *t, const char *vn, const char *vct) {
    assert(o != NULL);
    assert(t != NULL);
    if (vn) { fprintf(o, "static inline RainRes_%s_Int ", vn); }
    else { fprintf(o, "static inline bool "); }
    fprintf(o, "rain_%s_remove_%s(Rain_%s_%s *m, const %s *k) {\n",
            t->prefix, t->suffix, t->type, t->suffix, t->key_type);
    fprintf(o, "    RainTableProbe probe = rain_%s_probe_%s(m, k);\n", t->prefix, t->suffix);
    if (vn) {
        fprintf(o, "    if (!probe.found) return (RainRes_%s_Int){ .err = 1 };\n"
                   "    %s out = m->entries[probe.idx].val;\n", vn, vct);
    } else {
        fprintf(o, "    if (!probe.found) return false;\n");
    }
    if (t->key_drop) { fprintf(o, "    rain_drop_%s(&m->entries[probe.idx].key);\n", t->key); }
    fprintf(o, "    rain_swiss_ctrl_set(m->ctrl, m->cap, probe.slot, RAIN_SWISS_DEL);\n"
               "    uint32_t last = --m->len;\n"
               "    if (probe.idx != last) {\n"
               "        m->entries[probe.idx] = m->entries[last];\n"
               "        RainSwissMeta mm = m->meta[last];\n"
               "        m->meta[probe.idx] = mm;\n"
               "        m->idx[mm.slot] = probe.idx;\n    }\n");
    if (vn) { fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n", vn); }
    else { fprintf(o, "    return true;\n}\n"); }
}

static void emit_get(FILE *o, const Table *t, const char *vn, const char *vct, bool vd,
                     bool slice) {
    assert(t != NULL);
    const char *mode = slice ? "_slice" : "";
    fprintf(o, "static inline RainRes_%s_Int rain_map_get%s_%s(", vn, mode, t->suffix);
    fprintf(o, "const Rain_Map_%s *m, const %s *k) {\n", t->suffix,
            slice ? "Rain_Slice" : t->key_type);
    fprintf(o, "    RainTableProbe probe = rain_map_probe%s_%s(m, k);\n", mode, t->suffix);
    fprintf(o, "    if (!probe.found) return (RainRes_%s_Int){ .err = 1 };\n", vn);
    if (vd) {
        fprintf(o, "    %s out; if (!rain_clone_try_%s(&m->entries[probe.idx].val, &out))\n"
                   "        return (RainRes_%s_Int){ .err = 2 };\n", vct, vn, vn);
    } else {
        fprintf(o, "    %s out = m->entries[probe.idx].val;\n", vct);
    }
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n", vn);
}

static void emit_get_view(FILE *o, const char *mn) {
    assert(o != NULL);
    assert(mn != NULL);
    fprintf(o, "static inline RainRes_Slice_Int rain_map_get_view_%s(", mn);
    fprintf(o, "const Rain_Map_%s *m, const Rain_Slice *k) {\n", mn);
    fprintf(o, "    RainTableProbe probe = rain_map_probe_slice_%s(m, k);\n", mn);
    fprintf(o, "    if (!probe.found) return (RainRes_Slice_Int){ .err = 1 };\n");
    fprintf(o, "    const Rain_Bytes *v = &m->entries[probe.idx].val;\n");
    fprintf(o, "    return rain_bytes_slice(v, 0, rain_bytes_raw_len(v));\n}\n");
}

static void emit_map_keys_fn(FILE *o, const char *mn, const char *kn, const char *kct,
                             bool k_drop) {
    fprintf(o, "static inline RainRes_List_%s_Int rain_map_keys_%s(const Rain_Map_%s *m) {\n",
            kn, mn, mn);
    fprintf(o, "    int64_t lc = m->len > 0u ? (int64_t)m->len : 1LL;\n");
    fprintf(o, "    RainRes_List_%s_Int r = rain_list_new_%s(lc);\n", kn, kn);
    fprintf(o, "    if (!r.is_ok) return r;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < m->len; i++) {\n");
    if (k_drop) {
        fprintf(o, "        %s kc; if (!rain_clone_try_%s(&m->entries[i].key, &kc)) {\n",
                kct, kn);
        fprintf(o, "            (void)rain_list_free_%s(r.ok);\n"
                   "            return (RainRes_List_%s_Int){ .is_ok = false, .err = 2 }; }\n",
                kn, kn);
        fprintf(o, "        RainRes_Int_Int pr = rain_list_push_%s(&r.ok, kc);\n", kn);
    } else {
        fprintf(o, "        RainRes_Int_Int pr = rain_list_push_%s(&r.ok, m->entries[i].key);\n",
                kn);
    }
    fprintf(o, "        if (!pr.is_ok) { (void)rain_list_free_%s(r.ok);\n"
               "            return (RainRes_List_%s_Int){ .is_ok = false, .err = 2 }; }\n"
               "    }\n    return r;\n}\n", kn, kn);
}

static void emit_one_set_ops(FILE *o, const Program *prog, const MapSetTable *mst, uint32_t i) {
    const TypeRef *kt = mst->set_keys[i];
    char kct[128], eq_sym[160], hash_sym[160];
    c_type_name(kt, kct);
    resolve_trait_c_symbol(prog, "Eq", kt, "eq", eq_sym);
    resolve_trait_c_symbol(prog, "Hash", kt, "hash", hash_sym);
    bool kd = type_needs_drop(prog, kt, 0u);
    const char *kn = mst->set_mangles[i];
    fprintf(o, "\nstruct Rain_SetEntry_%s { %s key; };\n", kn, kct);
    Table t = {"Set", "set", kn, kn, kct, eq_sym, hash_sym, kt, kd};
    emit_table_basic(o, &t, NULL, false);
    if (!type_is_linear(prog, kt, 0u)) { emit_table_clone(o, &t, NULL, false); }
    emit_probe(o, &t, false);
    emit_rehash_and_grow(o, &t);
    emit_put(o, &t, NULL, NULL, false);
    emit_remove(o, &t, NULL, NULL);
    if (strcmp(kt->name, "Bytes") == 0) { emit_probe(o, &t, true); }
}

void emit_all_map_set_ops(FILE *o, const Program *prog, const MapSetTable *mst) {
    assert(o != NULL);
    assert(prog != NULL);
    assert(mst != NULL);
    if (mst->map_count || mst->set_count) {
        fprintf(o, "typedef struct { uint32_t slot, idx; uint8_t h2; bool found; }"
                   " RainTableProbe;\n");
    }
    for (uint32_t i = 0u; i < mst->map_count; i++) {
        const TypeRef *kt = mst->map_keys[i];
        const TypeRef *vt = mst->map_vals[i];
        char kn[128], vn[128], kct[128], vct[128], eq_sym[160], hash_sym[160];
        c_mangle_name(kt, kn);
        c_mangle_name(vt, vn);
        c_type_name(kt, kct);
        c_type_name(vt, vct);
        resolve_trait_c_symbol(prog, "Eq", kt, "eq", eq_sym);
        resolve_trait_c_symbol(prog, "Hash", kt, "hash", hash_sym);
        bool kd = type_needs_drop(prog, kt, 0u);
        bool vd = type_needs_drop(prog, vt, 0u);
        bool vc = !vd || !type_has_owned_container(prog, vt, 0u);
        fprintf(o, "\nstruct Rain_MapEntry_%s { %s key; %s val; };\n",
                mst->map_mangles[i], kct, vct);
        Table t = {
            "Map", "map", mst->map_mangles[i], kn, kct, eq_sym, hash_sym, kt, kd
        };
        emit_table_basic(o, &t, vn, vd);
        if (!type_is_linear(prog, kt, 0u) && !type_is_linear(prog, vt, 0u)) {
            emit_table_clone(o, &t, vn, vd);
        }
        emit_probe(o, &t, false);
        emit_rehash_and_grow(o, &t);
        emit_put_take(o, &t, vn, vct, vd);
        if (vc) {
            emit_put(o, &t, vn, vct, vd);
            emit_get(o, &t, vn, vct, vd, false);
        }
        emit_remove(o, &t, vn, vct);
        emit_map_keys_fn(o, t.suffix, kn, kct, kd);
        if (strcmp(kt->name, "Bytes") == 0) {
            emit_probe(o, &t, true);
            if (vc) { emit_get(o, &t, vn, vct, vd, true); }
            if (strcmp(vt->name, "Bytes") == 0) { emit_get_view(o, t.suffix); }
        }
    }
    for (uint32_t i = 0u; i < mst->set_count; i++) {
        emit_one_set_ops(o, prog, mst, i);
    }
    if (mst->map_count > 0u || mst->set_count > 0u) {
        fprintf(o, "\n");
    }
}
