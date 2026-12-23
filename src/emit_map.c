#include "rainc.h"
#include <string.h>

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

static void emit_map_alloc_and_basic(FILE *o, const char *mn, const char *kn, const char *vn,
                                     bool k_drop, bool v_drop) {
    fprintf(o, "\nstatic inline RainRes_Map_%s_Int rain_map_new_%s(int64_t cap) {\n", mn, mn);
    fprintf(o, "    uint32_t rc = rain_map_round_cap(cap);\n");
    fprintf(o, "    if (rc == 0u) return (RainRes_Map_%s_Int){ .is_ok = false, .err = 1 };\n", mn);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"map_new\"))\n");
    fprintf(o, "        return (RainRes_Map_%s_Int){ .is_ok = false, .err = 2 };\n", mn);
    fprintf(o, "    Rain_MapSlot_%s *p = (Rain_MapSlot_%s *)rain_rt_calloc("
               "rc, sizeof(Rain_MapSlot_%s));\n",
            mn, mn, mn);
    fprintf(o, "    if (!p) return (RainRes_Map_%s_Int){ .is_ok = false, .err = 2 };\n", mn);
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_Map_%s_Int){ .is_ok = true,\n", mn);
    fprintf(o, "        .ok = { .slots = p, .len = 0u, .cap = rc, "
               ".seed = rain_map_next_seed() } };\n}\n");
    fprintf(o, "static inline int rain_map_free_%s(Rain_Map_%s m) {\n", mn, mn);
    if (k_drop || v_drop) {
        fprintf(o, "    if (m.slots) { for (uint32_t i = 0u; i < m.cap; i++) {\n");
        fprintf(o, "        if (m.slots[i].psl) {");
        if (k_drop) { fprintf(o, " rain_drop_%s(&m.slots[i].key);", kn); }
        if (v_drop) { fprintf(o, " rain_drop_%s(&m.slots[i].val);", vn); }
        fprintf(o, " }\n    } }\n");
    }
    fprintf(o, "    if (m.slots) rain_alloc_dec();\n");
    fprintf(o, "    rain_rt_free(m.slots); return 0;\n}\n");
    fprintf(o, "static inline void rain_drop_Map_%s(Rain_Map_%s *p) {\n"
               "    (void)rain_map_free_%s(*p); rain_mem_set(p, 0, sizeof(*p));\n}\n", mn, mn, mn);
    fprintf(o, "static inline void rain_cu_drop_Map_%s(void *p) {\n"
               "    rain_drop_Map_%s((Rain_Map_%s *)p);\n}\n", mn, mn, mn);
    fprintf(o, "static inline int64_t rain_map_len_%s(const Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    return (int64_t)m->len;\n}\n");
    fprintf(o, "static inline int64_t rain_map_cap_%s(const Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    return (int64_t)m->cap;\n}\n");
    fprintf(o, "static inline int rain_map_clear_%s(Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    if (m->slots && m->cap > 0u) {\n");
    if (k_drop || v_drop) {
        fprintf(o, "        for (uint32_t i = 0u; i < m->cap; i++) {\n");
        fprintf(o, "            if (m->slots[i].psl) {");
        if (k_drop) { fprintf(o, " rain_drop_%s(&m->slots[i].key);", kn); }
        if (v_drop) { fprintf(o, " rain_drop_%s(&m->slots[i].val);", vn); }
        fprintf(o, " }\n        }\n");
    }
    fprintf(o, "        rain_mem_set(m->slots, 0, (size_t)m->cap * sizeof(Rain_MapSlot_%s));\n"
               "    }\n",
            mn);
    fprintf(o, "    m->len = 0u; return 0;\n}\n");
}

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
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    fprintf(o, "    uint32_t tag = (uint8_t)(h >> 56u);\n");
    fprintf(o, "    uint32_t hash = (tag << 24u) | ((uint32_t)h & 0xffffffu);\n");
    fprintf(o, "    uint32_t idx = hash & mask;\n");
    fprintf(o, "    for (uint32_t d = 1u; d <= m->cap; d++) {\n");
    fprintf(o, "        const Rain_%sSlot_%s *sl = &m->slots[idx];\n", t->type, t->suffix);
    fprintf(o, "        if (sl->psl < d) return (RainTableProbe){ hash, idx, d, false };\n");
    if (slice) {
        fprintf(o, "        if (sl->hash == hash && rain_bytes_raw_len(&sl->key) == k->len &&\n");
        fprintf(o, "            (!k->len || !rain_mem_cmp("
                   "rain_bytes_ptr(&sl->key), k->ptr, k->len)))\n");
    } else {
        fprintf(o, "        if (sl->hash == hash && %s(&sl->key, k))\n", t->eq);
    }
    fprintf(o, "            return (RainTableProbe){ hash, idx, d, true };\n");
    fprintf(o, "        idx = (idx + 1u) & mask;\n    }\n    rain_core_abort();\n}\n");
    fprintf(o, "static inline bool rain_%s_has%s_%s(", t->prefix, mode, t->suffix);
    fprintf(o, "const Rain_%s_%s *m, const %s *k) {\n", t->type, t->suffix,
            slice ? "Rain_Slice" : t->key_type);
    fprintf(o, "    return rain_%s_probe%s_%s(m, k).found;\n}\n", t->prefix, mode, t->suffix);
}

static void emit_place_and_grow(FILE *o, const Table *t) {
    assert(o != NULL);
    assert(t != NULL);
    const char *p = t->prefix;
    const char *s = t->suffix;
    fprintf(o, "static inline void rain_%s_place_%s(Rain_%s_%s *m, ", p, s, t->type, s);
    fprintf(o, "Rain_%sSlot_%s item) {\n", t->type, s);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    fprintf(o, "    uint32_t idx = (item.hash + item.psl - 1u) & mask;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < m->cap; i++) {\n");
    fprintf(o, "        Rain_%sSlot_%s *sl = &m->slots[idx];\n", t->type, s);
    fprintf(o, "        if (!sl->psl) { *sl = item; m->len++; return; }\n");
    fprintf(o, "        if (sl->psl < item.psl) {\n");
    fprintf(o, "            Rain_%sSlot_%s tmp = *sl; *sl = item; item = tmp;\n", t->type, s);
        fprintf(o, "        }\n        item.psl++; idx = (idx + 1u) & mask;\n"
                   "    }\n    rain_core_abort();\n}\n");
    fprintf(o, "static inline bool rain_%s_grow_%s(Rain_%s_%s *m) {\n", p, s, t->type, s);
    fprintf(o, "    if (m->cap >= RAIN_MAP_MAX_CAP) return false;\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"%s_grow\")) return false;\n", p);
    fprintf(o, "    Rain_%s_%s next = { .cap = m->cap * 2u, .seed = m->seed };\n", t->type, s);
    fprintf(o, "    next.slots = rain_rt_calloc(next.cap, sizeof(*next.slots));\n");
    fprintf(o, "    if (!next.slots) return false;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < m->cap; i++) {\n");
    fprintf(o, "        if (m->slots[i].psl) {\n");
    fprintf(o, "            Rain_%sSlot_%s item = m->slots[i];\n", t->type, s);
    fprintf(o, "            item.psl = 1u; rain_%s_place_%s(&next, item);\n", p, s);
    fprintf(o, "        }\n    }\n    rain_rt_free(m->slots); *m = next; return true;\n}\n");
}

static void emit_put_take(FILE *o, const Table *t, const char *vn, const char *vct, bool vd) {
    const char *s = t->suffix;
    fprintf(o, "static inline RainRes_Bool_Int rain_map_put_take_%s(", s);
    fprintf(o, "Rain_Map_%s *m, const %s *k, %s v) {\n", s, t->key_type, vct);
    fprintf(o, "    RainTableProbe probe = rain_map_probe_%s(m, k);\n", s);
    fprintf(o, "    if (probe.found) {\n");
    if (vd) { fprintf(o, "        rain_drop_%s(&m->slots[probe.idx].val);\n", vn); }
    fprintf(o, "        m->slots[probe.idx].val = v;\n");
    fprintf(o, "        return (RainRes_Bool_Int){ .is_ok = true, .ok = false };\n    }\n");
    fprintf(o, "    if ((uint64_t)(m->len + 1u) * 8ull > (uint64_t)m->cap * 7ull) {\n");
    fprintf(o, "        if (!rain_map_grow_%s(m)) {\n", s);
    if (vd) { fprintf(o, "            rain_drop_%s(&v);\n", vn); }
    fprintf(o, "            return (RainRes_Bool_Int){ .err = 2 };\n        }\n");
    fprintf(o, "        probe.psl = 1u;\n    }\n");
    fprintf(o, "    Rain_MapSlot_%s item;\n", s);
    fprintf(o, "    item.hash = probe.hash; item.psl = probe.psl;\n");
    if (t->key_drop) {
        fprintf(o, "    if (!rain_clone_try_%s(k, &item.key)) {\n", t->key);
        if (vd) { fprintf(o, "        rain_drop_%s(&v);\n", vn); }
        fprintf(o, "        return (RainRes_Bool_Int){ .err = 2 };\n    }\n");
    } else {
        fprintf(o, "    item.key = *k;\n");
    }
    fprintf(o, "    item.val = v;\n");
    fprintf(o, "    rain_map_place_%s(m, item);\n", s);
    fprintf(o, "    return (RainRes_Bool_Int){ .is_ok = true, .ok = true };\n}\n");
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
        fprintf(o, "        %s nv; if (!rain_clone_try_%s(v, &nv))\n", vct, vn);
        fprintf(o, "            return (RainRes_Bool_Int){ .err = 2 };\n");
        fprintf(o, "        rain_drop_%s(&m->slots[probe.idx].val);\n", vn);
        fprintf(o, "        m->slots[probe.idx].val = nv;\n");
    } else if (map) {
        fprintf(o, "        m->slots[probe.idx].val = *v;\n");
    }
    fprintf(o, "        return (RainRes_Bool_Int){ .is_ok = true, .ok = false };\n    }\n");
    fprintf(o, "    if ((uint64_t)(m->len + 1u) * 8ull > (uint64_t)m->cap * 7ull) {\n");
    fprintf(o, "        if (!rain_%s_grow_%s(m)) return (RainRes_Bool_Int){ .err = 2 };\n", p, s);
    fprintf(o, "        probe.psl = 1u;\n    }\n");
    fprintf(o, "    Rain_%sSlot_%s item;\n", t->type, s);
    fprintf(o, "    item.hash = probe.hash; item.psl = probe.psl;\n");
    if (t->key_drop) {
        fprintf(o, "    if (!rain_clone_try_%s(k, &item.key))\n", t->key);
        fprintf(o, "        return (RainRes_Bool_Int){ .err = 2 };\n");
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
    fprintf(o, "    rain_%s_place_%s(m, item);\n", p, s);
    fprintf(o, "    return (RainRes_Bool_Int){ .is_ok = true, .ok = true };\n}\n");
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
        fprintf(o, "    if (!probe.found) return (RainRes_%s_Int){ .err = 1 };\n", vn);
        fprintf(o, "    %s out = m->slots[probe.idx].val;\n", vct);
    } else {
        fprintf(o, "    if (!probe.found) return false;\n");
    }
    fprintf(o, "    uint32_t idx = probe.idx; m->len--;\n");
    if (t->key_drop) { fprintf(o, "    rain_drop_%s(&m->slots[idx].key);\n", t->key); }
    fprintf(o, "    for (uint32_t step = 0u; step < m->cap; step++) {\n");
    fprintf(o, "        uint32_t next = (idx + 1u) & (m->cap - 1u);\n");
    fprintf(o, "        if (m->slots[next].psl <= 1u) {\n");
    fprintf(o, "            rain_mem_set(&m->slots[idx], 0, sizeof(m->slots[idx])); break;\n"
               "        }\n");
    fprintf(o, "        m->slots[idx] = m->slots[next];\n");
    fprintf(o, "        m->slots[idx].psl--; idx = next;\n    }\n");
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
        fprintf(o, "    %s out; if (!rain_clone_try_%s(&m->slots[probe.idx].val, &out))\n",
                vct, vn);
        fprintf(o, "        return (RainRes_%s_Int){ .err = 2 };\n", vn);
    } else {
        fprintf(o, "    %s out = m->slots[probe.idx].val;\n", vct);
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
    fprintf(o, "    const Rain_Bytes *v = &m->slots[probe.idx].val;\n");
    fprintf(o, "    return rain_bytes_slice(v, 0, rain_bytes_raw_len(v));\n}\n");
}

static void emit_map_keys_fn(FILE *o, const char *mn, const char *kn, const char *kct,
                             bool k_drop) {
    fprintf(o, "static inline RainRes_List_%s_Int rain_map_keys_%s(const Rain_Map_%s *m) {\n",
            kn, mn, mn);
    fprintf(o, "    int64_t lc = m->len > 0u ? (int64_t)m->len : 1LL;\n");
    fprintf(o, "    RainRes_List_%s_Int r = rain_list_new_%s(lc);\n", kn, kn);
    fprintf(o, "    if (!r.is_ok) return r;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < m->cap; i++) {\n");
    fprintf(o, "        if (m->slots[i].psl) {\n");
    if (k_drop) {
        fprintf(o, "            %s kc; if (!rain_clone_try_%s(&m->slots[i].key, &kc)) {\n",
                kct, kn);
        fprintf(o, "                (void)rain_list_free_%s(r.ok);\n", kn);
        fprintf(o, "                return (RainRes_List_%s_Int){ .is_ok = false, .err = 2 }; }\n",
                kn);
        fprintf(o, "            RainRes_Int_Int pr = rain_list_push_%s(&r.ok, kc);\n", kn);
    } else {
        fprintf(o, "            RainRes_Int_Int pr = rain_list_push_%s(&r.ok, m->slots[i].key);\n",
                kn);
    }
    fprintf(o, "            if (!pr.is_ok) { (void)rain_list_free_%s(r.ok);\n", kn);
    fprintf(o, "                return (RainRes_List_%s_Int){ .is_ok = false, .err = 2 }; }\n",
            kn);
    fprintf(o, "        }\n    }\n    return r;\n}\n");
}

static void emit_set_basic(FILE *o, const char *kn, bool k_drop) {
    fprintf(o, "\nstatic inline RainRes_Set_%s_Int rain_set_new_%s(int64_t cap) {\n", kn, kn);
    fprintf(o, "    uint32_t rc = rain_map_round_cap(cap);\n");
    fprintf(o, "    if (rc == 0u) return (RainRes_Set_%s_Int){ .is_ok = false, .err = 1 };\n", kn);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"set_new\"))\n");
    fprintf(o, "        return (RainRes_Set_%s_Int){ .is_ok = false, .err = 2 };\n", kn);
    fprintf(o, "    Rain_SetSlot_%s *p = (Rain_SetSlot_%s *)rain_rt_calloc("
               "rc, sizeof(Rain_SetSlot_%s));\n",
            kn, kn, kn);
    fprintf(o, "    if (!p) return (RainRes_Set_%s_Int){ .is_ok = false, .err = 2 };\n", kn);
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_Set_%s_Int){ .is_ok = true,\n", kn);
    fprintf(o, "        .ok = { .slots = p, .len = 0u, .cap = rc, "
               ".seed = rain_map_next_seed() } };\n}\n");
    fprintf(o, "static inline int rain_set_free_%s(Rain_Set_%s s) {\n", kn, kn);
    if (k_drop) {
        fprintf(o, "    if (s.slots) { for (uint32_t i = 0u; i < s.cap; i++)\n"
                   "        if (s.slots[i].psl) rain_drop_%s(&s.slots[i].key); }\n", kn);
    }
    fprintf(o, "    if (s.slots) rain_alloc_dec();\n");
    fprintf(o, "    rain_rt_free(s.slots); return 0;\n}\n");
    fprintf(o, "static inline void rain_drop_Set_%s(Rain_Set_%s *p) {\n"
               "    (void)rain_set_free_%s(*p); rain_mem_set(p, 0, sizeof(*p));\n}\n", kn, kn, kn);
    fprintf(o, "static inline void rain_cu_drop_Set_%s(void *p) {\n"
               "    rain_drop_Set_%s((Rain_Set_%s *)p);\n}\n", kn, kn, kn);
    fprintf(o, "static inline int64_t rain_set_len_%s(const Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    return (int64_t)s->len;\n}\n");
    fprintf(o, "static inline int64_t rain_set_cap_%s(const Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    return (int64_t)s->cap;\n}\n");
    fprintf(o, "static inline int rain_set_clear_%s(Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    if (s->slots && s->cap > 0u) {\n");
    if (k_drop) {
        fprintf(o, "        for (uint32_t i = 0u; i < s->cap; i++)\n"
                   "            if (s->slots[i].psl) rain_drop_%s(&s->slots[i].key);\n", kn);
    }
    fprintf(o, "        rain_mem_set(s->slots, 0, (size_t)s->cap * sizeof(Rain_SetSlot_%s));\n"
               "    }\n",
            kn);
    fprintf(o, "    s->len = 0u; return 0;\n}\n");
}

static void emit_map_clone(FILE *o, const char *mn, const char *kn, const char *vn,
                           bool k_drop, bool v_drop) {
    fprintf(o, "static inline bool rain_clone_try_Map_%s("
               "const Rain_Map_%s *s, Rain_Map_%s *o) {\n"
               "    uint32_t rc = s->cap > 0u ? s->cap : 8u;\n"
               "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"map_new\"))"
               " { rain_mem_set(o, 0, sizeof(*o)); return false; }\n"
               "    Rain_MapSlot_%s *p = (Rain_MapSlot_%s *)rain_rt_calloc("
               "rc, sizeof(Rain_MapSlot_%s));\n"
               "    if (!p) { rain_mem_set(o, 0, sizeof(*o)); return false; }\n"
               "    rain_alloc_inc();\n"
               "    Rain_Map_%s r = { .slots = p, .len = 0u, .cap = rc, .seed = s->seed };\n",
            mn, mn, mn, mn, mn, mn, mn);
    if (!k_drop && !v_drop) {
        fprintf(o, "    if (s->slots && s->cap > 0u) {"
                   " rain_mem_copy(p, s->slots, (size_t)s->cap * sizeof(*p));"
                   " r.len = s->len; }\n");
    } else {
        fprintf(o, "    for (uint32_t i = 0u; s->slots && i < s->cap; i++) {\n"
                   "        if (!s->slots[i].psl) continue;\n"
                   "        Rain_MapSlot_%s it; rain_mem_set(&it, 0, sizeof(it));\n"
                   "        it.hash = s->slots[i].hash; it.psl = s->slots[i].psl;\n", mn);
        if (k_drop) {
            fprintf(o, "        if (!rain_clone_try_%s(&s->slots[i].key, &it.key))"
                       " { rain_drop_Map_%s(&r); rain_mem_set(o, 0, sizeof(*o));"
                       " return false; }\n",
                    kn, mn);
        } else {
            fprintf(o, "        it.key = s->slots[i].key;\n");
        }
        if (v_drop) {
            fprintf(o, "        if (!rain_clone_try_%s(&s->slots[i].val, &it.val)) {\n", vn);
            if (k_drop) { fprintf(o, "            rain_drop_%s(&it.key);\n", kn); }
            fprintf(o, "            rain_drop_Map_%s(&r); rain_mem_set(o, 0, sizeof(*o));"
                       " return false;\n        }\n", mn);
        } else {
            fprintf(o, "        it.val = s->slots[i].val;\n");
        }
        fprintf(o, "        p[i] = it; r.len++;\n    }\n");
    }
    fprintf(o, "    *o = r; return true;\n}\n");
}

static void emit_set_clone(FILE *o, const char *kn, bool k_drop) {
    fprintf(o, "static inline bool rain_clone_try_Set_%s("
               "const Rain_Set_%s *s, Rain_Set_%s *o) {\n"
               "    uint32_t rc = s->cap > 0u ? s->cap : 8u;\n"
               "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"set_new\"))"
               " { rain_mem_set(o, 0, sizeof(*o)); return false; }\n"
               "    Rain_SetSlot_%s *p = (Rain_SetSlot_%s *)rain_rt_calloc("
               "rc, sizeof(Rain_SetSlot_%s));\n"
               "    if (!p) { rain_mem_set(o, 0, sizeof(*o)); return false; }\n"
               "    rain_alloc_inc();\n"
               "    Rain_Set_%s r = { .slots = p, .len = 0u, .cap = rc, .seed = s->seed };\n",
            kn, kn, kn, kn, kn, kn, kn);
    if (!k_drop) {
        fprintf(o, "    if (s->slots && s->cap > 0u) {"
                   " rain_mem_copy(p, s->slots, (size_t)s->cap * sizeof(*p));"
                   " r.len = s->len; }\n");
    } else {
        fprintf(o, "    for (uint32_t i = 0u; s->slots && i < s->cap; i++) {\n"
                   "        if (!s->slots[i].psl) continue;\n"
                   "        Rain_SetSlot_%s it; rain_mem_set(&it, 0, sizeof(it));\n"
                   "        it.hash = s->slots[i].hash; it.psl = s->slots[i].psl;\n"
                   "        if (!rain_clone_try_%s(&s->slots[i].key, &it.key))"
                   " { rain_drop_Set_%s(&r); rain_mem_set(o, 0, sizeof(*o)); return false; }\n"
                   "        p[i] = it; r.len++;\n    }\n", kn, kn, kn);
    }
    fprintf(o, "    *o = r; return true;\n}\n");
}

static void emit_one_set_ops(FILE *o, const Program *prog, const MapSetTable *mst, uint32_t i) {
    const TypeRef *kt = mst->set_keys[i];
    char kct[128], eq_sym[160], hash_sym[160];
    c_type_name(kt, kct);
    resolve_trait_c_symbol(prog, "Eq", kt, "eq", eq_sym);
    resolve_trait_c_symbol(prog, "Hash", kt, "hash", hash_sym);
    bool kd = type_needs_drop(prog, kt, 0u);
    fprintf(o, "\nstruct Rain_SetSlot_%s { %s key; uint32_t psl, hash; };\n",
            mst->set_mangles[i], kct);
    const char *kn = mst->set_mangles[i];
    Table t = {"Set", "set", kn, kn, kct, eq_sym, hash_sym, kt, kd};
    emit_set_basic(o, kn, kd);
    if (!type_is_linear(prog, kt, 0u)) { emit_set_clone(o, kn, kd); }
    emit_probe(o, &t, false);
    emit_place_and_grow(o, &t);
    emit_put(o, &t, NULL, NULL, false);
    emit_remove(o, &t, NULL, NULL);
    if (strcmp(kt->name, "Bytes") == 0) { emit_probe(o, &t, true); }
}

void emit_all_map_set_ops(FILE *o, const Program *prog, const MapSetTable *mst) {
    assert(o != NULL);
    assert(prog != NULL);
    assert(mst != NULL);
    if (mst->map_count || mst->set_count) {
        fprintf(o, "typedef struct { uint32_t hash, idx, psl; bool found; } RainTableProbe;\n");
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
        fprintf(o, "\nstruct Rain_MapSlot_%s { %s key; %s val; uint32_t psl, hash; };\n",
                mst->map_mangles[i], kct, vct);
        emit_map_alloc_and_basic(o, mst->map_mangles[i], kn, vn, kd, vd);
        if (!type_is_linear(prog, kt, 0u) && !type_is_linear(prog, vt, 0u)) {
            emit_map_clone(o, mst->map_mangles[i], kn, vn, kd, vd);
        }
        Table t = {"Map", "map", mst->map_mangles[i], kn, kct, eq_sym, hash_sym, kt, kd};
        emit_probe(o, &t, false);
        emit_place_and_grow(o, &t);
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
