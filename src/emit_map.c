#include "rainc.h"
#include <string.h>

void emit_map_seed_runtime(FILE *o) {
    assert(o != NULL);
    fprintf(o, "\n__attribute__((weak)) _Atomic uint64_t g_rain_map_seq = 1ull;\n");
    fprintf(o, "__attribute__((weak)) _Atomic uint64_t g_rain_map_root = 0ull;\n");
    fprintf(o, "static inline uint32_t rain_map_round_cap(int64_t cap) {\n");
    fprintf(o, "    if (cap < 0 || cap > 1048576) return 0u;\n");
    fprintf(o, "    uint32_t want = cap <= 4 ? 8u : (uint32_t)cap;\n");
    fprintf(o, "    uint32_t c = 8u;\n");
    fprintf(o, "    while (c < want && c < 2097152u) c <<= 1u;\n");
    fprintf(o, "    if ((uint64_t)want * 8ull > (uint64_t)c * 7ull && c < 2097152u) c <<= 1u;\n");
    fprintf(o, "    return c;\n}\n");
    fprintf(o, "static inline uint64_t rain_map_root_key(void) {\n");
    fprintf(o, "    uint64_t rk = atomic_load(&g_rain_map_root);\n");
    fprintf(o, "    if (rk != 0ull) return rk;\n    uint64_t sd = 0ull;\n");
    fprintf(o, "#ifdef __APPLE__\n    arc4random_buf(&sd, sizeof(sd));\n");
    fprintf(o, "#elif defined(__linux__)\n");
    fprintf(o, "    if (getrandom(&sd, sizeof(sd), 0u) != (ssize_t)sizeof(sd)) {\n");
    fprintf(o, "        FILE *uf = fopen(\"/dev/urandom\", \"rb\");\n");
    fprintf(o, "        if (uf) { (void)fread(&sd, 1u, sizeof(sd), uf); fclose(uf); }\n    }\n");
    fprintf(o, "#else\n    sd = (uint64_t)time(NULL) ^ (uint64_t)(uintptr_t)&sd;\n#endif\n");
    fprintf(o, "    sd = rain_mix_u64(sd ^ (uint64_t)(uintptr_t)&g_rain_map_root);\n");
    fprintf(o, "    if (sd == 0ull) sd = 0x9e3779b97f4a7c15ull;\n");
    fprintf(o, "    uint64_t exp = 0ull;\n");
    fprintf(o, "    if (atomic_compare_exchange_strong(&g_rain_map_root, &exp, sd)) return sd;\n");
    fprintf(o, "    return exp;\n}\n");
    fprintf(o, "static inline uint64_t rain_map_next_seed(void) {\n");
    fprintf(o, "    uint64_t seq = atomic_fetch_add(&g_rain_map_seq, 1ull);\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();\n");
    fprintf(o, "    uint64_t sd = g_rain_sim_seed;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return rain_mix_u64(sd ^ (seq * 0x9e3779b97f4a7c15ull));\n");
    fprintf(o, "#else\n");
    fprintf(o, "    return rain_mix_u64(rain_map_root_key() ^ (seq * 0x9e3779b97f4a7c15ull));\n"
               "#endif\n}\n");
}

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
    fprintf(o, "    Rain_MapSlot_%s *p = (Rain_MapSlot_%s *)calloc(rc, sizeof(Rain_MapSlot_%s));\n",
            mn, mn, mn);
    fprintf(o, "    if (!p) return (RainRes_Map_%s_Int){ .is_ok = false, .err = 2 };\n", mn);
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_Map_%s_Int){ .is_ok = true,\n", mn);
    fprintf(o, "        .ok = { .slots = p, .len = 0u, .cap = rc, "
               ".seed = rain_map_next_seed() } };\n}\n");
    fprintf(o, "static inline int rain_map_free_%s(Rain_Map_%s m) {\n", mn, mn);
    if (k_drop || v_drop) {
        fprintf(o, "    if (m.slots) { for (uint32_t i = 0u; i < m.cap; i++) {\n");
        fprintf(o, "        if (m.slots[i].occ) {");
        if (k_drop) { fprintf(o, " rain_drop_%s(&m.slots[i].key);", kn); }
        if (v_drop) { fprintf(o, " rain_drop_%s(&m.slots[i].val);", vn); }
        fprintf(o, " }\n    } }\n");
    }
    fprintf(o, "    if (m.slots) rain_alloc_dec();\n");
    fprintf(o, "    free(m.slots); return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_map_len_%s(const Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    return (int64_t)m->len;\n}\n");
    fprintf(o, "static inline int64_t rain_map_cap_%s(const Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    return (int64_t)m->cap;\n}\n");
    fprintf(o, "static inline int rain_map_clear_%s(Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    if (m->slots && m->cap > 0u) {\n");
    if (k_drop || v_drop) {
        fprintf(o, "        for (uint32_t i = 0u; i < m->cap; i++) {\n");
        fprintf(o, "            if (m->slots[i].occ) {");
        if (k_drop) { fprintf(o, " rain_drop_%s(&m->slots[i].key);", kn); }
        if (v_drop) { fprintf(o, " rain_drop_%s(&m->slots[i].val);", vn); }
        fprintf(o, " }\n        }\n");
    }
    fprintf(o, "        memset(m->slots, 0, (size_t)m->cap * sizeof(Rain_MapSlot_%s));\n    }\n",
            mn);
    fprintf(o, "    m->len = 0u; return 0;\n}\n");
}

static void emit_map_grow_and_put(FILE *o, const char *mn, const char *kn, const char *vn,
                                  const char *kct, const char *vct, bool k_drop, bool v_drop) {
    fprintf(o, "static inline bool rain_map_grow_%s(Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    if (m->cap >= 2097152u) return false;\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"map_grow\")) return false;\n");
    fprintf(o, "    uint32_t nc = m->cap * 2u;\n");
    fprintf(o, "    Rain_MapSlot_%s *ns = (Rain_MapSlot_%s *)calloc(nc, sizeof(*ns));\n",
            mn, mn);
    fprintf(o, "    if (!ns) return false;\n");
    fprintf(o, "    uint32_t cm = rain_cleanup_push(free, ns);\n");
    fprintf(o, "    Rain_Map_%s nm = { .slots = ns, .len = 0u, .cap = nc, .seed = m->seed };\n",
            mn);
    fprintf(o, "    for (uint32_t i = 0u; i < m->cap; i++) {\n");
    fprintf(o, "        if (m->slots[i].occ)\n");
    fprintf(o, "            (void)rain_map_put_raw_%s(&nm, m->slots[i].key, m->slots[i].val);\n",
            mn);
    fprintf(o, "    }\n");
    fprintf(o, "    free(m->slots); *m = nm; rain_cleanup_pop_to(cm); return true;\n}\n");
    fprintf(o, "static inline RainRes_Bool_Int rain_map_put_%s("
               "Rain_Map_%s *m, const %s *k, const %s *v) {\n", mn, mn, kct, vct);
    fprintf(o, "    int upd = rain_map_update_existing_%s(m, k, v);\n", mn);
    fprintf(o, "    if (upd > 0) return (RainRes_Bool_Int){ .is_ok = true, .ok = false };\n");
    fprintf(o, "    if (upd < 0) return (RainRes_Bool_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    if ((uint64_t)(m->len + 1u) * 8ull > (uint64_t)m->cap * 7ull) {\n");
    fprintf(o, "        if (!rain_map_grow_%s(m))\n", mn);
    fprintf(o, "            return (RainRes_Bool_Int){ .is_ok = false, .err = 2 };\n    }\n");
    if (k_drop) {
        fprintf(o, "    %s ck; if (!rain_clone_try_%s(k, &ck))\n"
                   "        return (RainRes_Bool_Int){ .is_ok = false, .err = 2 };\n", kct, kn);
    } else {
        fprintf(o, "    %s ck = *k;\n", kct);
    }
    if (v_drop) {
        fprintf(o, "    %s cv; if (!rain_clone_try_%s(v, &cv)) {\n", vct, vn);
        if (k_drop) { fprintf(o, "        rain_drop_%s(&ck);\n", kn); }
        fprintf(o, "        return (RainRes_Bool_Int){ .is_ok = false, .err = 2 };\n    }\n");
    } else {
        fprintf(o, "    %s cv = *v;\n", vct);
    }
    fprintf(o, "    bool ins = rain_map_put_raw_%s(m, ck, cv);\n", mn);
    fprintf(o, "    return (RainRes_Bool_Int){ .is_ok = true, .ok = ins };\n}\n");
}

static void emit_map_put_and_grow(FILE *o, const char *mn, const TypeRef *kt, const char *kn,
                                  const char *vn, const char *kct, const char *vct,
                                  const char *eq_sym, const char *hash_sym,
                                  bool k_drop, bool v_drop) {
    fprintf(o, "static inline bool rain_map_put_raw_%s("
               "Rain_Map_%s *m, %s ck, %s cv) {\n", mn, mn, kct, vct);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "&ck", "m->seed");
    fprintf(o, "    uint32_t idx = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    uint32_t dist = 0u;\n");
    fprintf(o, "    for (uint32_t step = 0u; step < m->cap; step++) {\n");
    fprintf(o, "        Rain_MapSlot_%s *sl = &m->slots[idx];\n", mn);
    fprintf(o, "        if (!sl->occ) {\n");
    fprintf(o, "            sl->key = ck; sl->val = cv; sl->psl = dist; sl->occ = 1u;\n");
    fprintf(o, "            m->len += 1u; return true;\n        }\n");
    fprintf(o, "        if (sl->psl < dist) {\n");
    fprintf(o, "            %s tk = sl->key; %s tv = sl->val; uint32_t tp = sl->psl;\n", kct, vct);
    fprintf(o, "            sl->key = ck; sl->val = cv; sl->psl = dist;\n");
    fprintf(o, "            ck = tk; cv = tv; dist = tp;\n        }\n");
    fprintf(o, "        idx = (idx + 1u) & mask; dist += 1u;\n    }\n    return false;\n}\n");
    fprintf(o, "static inline int rain_map_update_existing_%s("
               "Rain_Map_%s *m, const %s *k, const %s *v) {\n", mn, mn, kct, vct);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "m->seed");
    fprintf(o, "    uint32_t idx = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t d = 0u; d < m->cap; d++) {\n");
    fprintf(o, "        Rain_MapSlot_%s *sl = &m->slots[idx];\n", mn);
    fprintf(o, "        if (!sl->occ || sl->psl < d) return 0;\n");
    fprintf(o, "        if (%s(&sl->key, k)) {\n", eq_sym);
    if (v_drop) {
        fprintf(o, "            %s nv; if (!rain_clone_try_%s(v, &nv)) return -1;\n", vct, vn);
        fprintf(o, "            rain_drop_%s(&sl->val); sl->val = nv; return 1;\n        }\n", vn);
    } else {
        fprintf(o, "            sl->val = *v; return 1;\n        }\n");
    }
    fprintf(o, "        idx = (idx + 1u) & mask;\n    }\n    return 0;\n}\n");
    emit_map_grow_and_put(o, mn, kn, vn, kct, vct, k_drop, v_drop);
}

static void emit_map_keys_fn(FILE *o, const char *mn, const char *kn, const char *kct,
                             bool k_drop) {
    fprintf(o, "static inline RainRes_List_%s_Int rain_map_keys_%s(const Rain_Map_%s *m) {\n",
            kn, mn, mn);
    fprintf(o, "    int64_t lc = m->len > 0u ? (int64_t)m->len : 1LL;\n");
    fprintf(o, "    RainRes_List_%s_Int r = rain_list_new_%s(lc);\n", kn, kn);
    fprintf(o, "    if (!r.is_ok) return r;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < m->cap; i++) {\n");
    fprintf(o, "        if (m->slots[i].occ) {\n");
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

static void emit_map_get_rm_keys(FILE *o, const char *mn, const TypeRef *kt, const char *kn,
                                 const char *vn, const char *kct, const char *vct,
                                 const char *eq_sym, const char *hash_sym,
                                 bool k_drop, bool v_drop) {
    fprintf(o, "static inline RainRes_%s_Int rain_map_get_%s("
               "const Rain_Map_%s *m, const %s *k) {\n", vn, mn, mn, kct);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "m->seed");
    fprintf(o, "    uint32_t idx = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t d = 0u; d < m->cap; d++) {\n");
    fprintf(o, "        const Rain_MapSlot_%s *sl = &m->slots[idx];\n", mn);
    fprintf(o, "        if (!sl->occ || sl->psl < d) break;\n");
    fprintf(o, "        if (%s(&sl->key, k)) {\n", eq_sym);
    if (v_drop) {
        fprintf(o, "            %s out; if (!rain_clone_try_%s(&sl->val, &out))\n"
                   "                return (RainRes_%s_Int){ .is_ok = false, .err = 2 };\n"
                   "            return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n        }\n",
                vct, vn, vn, vn);
    } else {
        fprintf(o, "            return (RainRes_%s_Int){ .is_ok = true, .ok = sl->val };\n"
                   "        }\n", vn);
    }
    fprintf(o, "        idx = (idx + 1u) & mask;\n    }\n");
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n}\n", vn);
    fprintf(o, "static inline bool rain_map_has_%s(const Rain_Map_%s *m, const %s *k) {\n",
            mn, mn, kct);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "m->seed");
    fprintf(o, "    uint32_t idx = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t d = 0u; d < m->cap; d++) {\n");
    fprintf(o, "        const Rain_MapSlot_%s *sl = &m->slots[idx];\n", mn);
    fprintf(o, "        if (!sl->occ || sl->psl < d) break;\n");
    fprintf(o, "        if (%s(&sl->key, k)) return true;\n", eq_sym);
    fprintf(o, "        idx = (idx + 1u) & mask;\n    }\n    return false;\n}\n");
    fprintf(o, "static inline RainRes_%s_Int rain_map_remove_%s("
               "Rain_Map_%s *m, const %s *k) {\n", vn, mn, mn, kct);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "m->seed");
    fprintf(o, "    uint32_t idx = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t d = 0u; d < m->cap; d++) {\n");
    fprintf(o, "        Rain_MapSlot_%s *sl = &m->slots[idx];\n", mn);
    fprintf(o, "        if (!sl->occ || sl->psl < d) break;\n");
    fprintf(o, "        if (%s(&sl->key, k)) {\n", eq_sym);
    fprintf(o, "            %s out = sl->val; m->len -= 1u;\n", vct);
    if (k_drop) { fprintf(o, "            rain_drop_%s(&sl->key);\n", kn); }
    fprintf(o, "            for (uint32_t s = 0u; s < m->cap; s++) {\n");
    fprintf(o, "                uint32_t nxt = (idx + 1u) & mask;\n");
    fprintf(o, "                if (!m->slots[nxt].occ || m->slots[nxt].psl == 0u) {\n");
    fprintf(o, "                    memset(&m->slots[idx], 0, sizeof(m->slots[idx])); break;\n");
    fprintf(o, "                }\n");
    fprintf(o, "                m->slots[idx] = m->slots[nxt];\n");
    fprintf(o, "                m->slots[idx].psl -= 1u; idx = nxt;\n            }\n");
    fprintf(o, "            return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n        }\n",
            vn);
    fprintf(o, "        idx = (idx + 1u) & mask;\n    }\n");
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n}\n", vn);
    emit_map_keys_fn(o, mn, kn, kct, k_drop);
}

static void emit_set_alloc_and_add(FILE *o, const char *kn, const TypeRef *kt, const char *kct,
                                   const char *hash_sym, bool k_drop) {
    fprintf(o, "\nstatic inline RainRes_Set_%s_Int rain_set_new_%s(int64_t cap) {\n", kn, kn);
    fprintf(o, "    uint32_t rc = rain_map_round_cap(cap);\n");
    fprintf(o, "    if (rc == 0u) return (RainRes_Set_%s_Int){ .is_ok = false, .err = 1 };\n", kn);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"set_new\"))\n");
    fprintf(o, "        return (RainRes_Set_%s_Int){ .is_ok = false, .err = 2 };\n", kn);
    fprintf(o, "    Rain_SetSlot_%s *p = (Rain_SetSlot_%s *)calloc(rc, sizeof(Rain_SetSlot_%s));\n",
            kn, kn, kn);
    fprintf(o, "    if (!p) return (RainRes_Set_%s_Int){ .is_ok = false, .err = 2 };\n", kn);
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_Set_%s_Int){ .is_ok = true,\n", kn);
    fprintf(o, "        .ok = { .slots = p, .len = 0u, .cap = rc, "
               ".seed = rain_map_next_seed() } };\n}\n");
    fprintf(o, "static inline int rain_set_free_%s(Rain_Set_%s s) {\n", kn, kn);
    if (k_drop) {
        fprintf(o, "    if (s.slots) { for (uint32_t i = 0u; i < s.cap; i++)\n"
                   "        if (s.slots[i].occ) rain_drop_%s(&s.slots[i].key); }\n", kn);
    }
    fprintf(o, "    if (s.slots) rain_alloc_dec();\n");
    fprintf(o, "    free(s.slots); return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_set_len_%s(const Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    return (int64_t)s->len;\n}\n");
    fprintf(o, "static inline int64_t rain_set_cap_%s(const Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    return (int64_t)s->cap;\n}\n");
    fprintf(o, "static inline int rain_set_clear_%s(Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    if (s->slots && s->cap > 0u) {\n");
    if (k_drop) {
        fprintf(o, "        for (uint32_t i = 0u; i < s->cap; i++)\n"
                   "            if (s->slots[i].occ) rain_drop_%s(&s->slots[i].key);\n", kn);
    }
    fprintf(o, "        memset(s->slots, 0, (size_t)s->cap * sizeof(Rain_SetSlot_%s));\n    }\n",
            kn);
    fprintf(o, "    s->len = 0u; return 0;\n}\n");
    fprintf(o, "static inline bool rain_set_add_raw_%s(Rain_Set_%s *s, %s ck) {\n",
            kn, kn, kct);
    fprintf(o, "    uint32_t mask = s->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "&ck", "s->seed");
    fprintf(o, "    uint32_t idx = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    uint32_t dist = 0u;\n");
    fprintf(o, "    for (uint32_t step = 0u; step < s->cap; step++) {\n");
    fprintf(o, "        Rain_SetSlot_%s *sl = &s->slots[idx];\n", kn);
    fprintf(o, "        if (!sl->occ) {\n");
    fprintf(o, "            sl->key = ck; sl->psl = dist; sl->occ = 1u;\n");
    fprintf(o, "            s->len += 1u; return true;\n        }\n");
    fprintf(o, "        if (sl->psl < dist) {\n");
    fprintf(o, "            %s tk = sl->key; uint32_t tp = sl->psl;\n", kct);
    fprintf(o, "            sl->key = ck; sl->psl = dist; ck = tk; dist = tp;\n        }\n");
    fprintf(o, "        idx = (idx + 1u) & mask; dist += 1u;\n    }\n    return false;\n}\n");
}

static void emit_set_grow_has_rm(FILE *o, const char *kn, const TypeRef *kt, const char *kct,
                                 const char *eq_sym, const char *hash_sym, bool k_drop) {
    fprintf(o, "static inline bool rain_set_has_%s(const Rain_Set_%s *s, const %s *k) {\n",
            kn, kn, kct);
    fprintf(o, "    uint32_t mask = s->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "s->seed");
    fprintf(o, "    uint32_t idx = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t d = 0u; d < s->cap; d++) {\n");
    fprintf(o, "        const Rain_SetSlot_%s *sl = &s->slots[idx];\n", kn);
    fprintf(o, "        if (!sl->occ || sl->psl < d) break;\n");
    fprintf(o, "        if (%s(&sl->key, k)) return true;\n", eq_sym);
    fprintf(o, "        idx = (idx + 1u) & mask;\n    }\n    return false;\n}\n");
    fprintf(o, "static inline bool rain_set_grow_%s(Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    if (s->cap >= 2097152u) return false;\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"set_grow\")) return false;\n");
    fprintf(o, "    uint32_t nc = s->cap * 2u;\n");
    fprintf(o, "    Rain_SetSlot_%s *ns = (Rain_SetSlot_%s *)calloc(nc, sizeof(*ns));\n",
            kn, kn);
    fprintf(o, "    if (!ns) return false;\n");
    fprintf(o, "    uint32_t cm = rain_cleanup_push(free, ns);\n");
    fprintf(o, "    Rain_Set_%s ns2 = { .slots = ns, .len = 0u, .cap = nc, .seed = s->seed };\n",
            kn);
    fprintf(o, "    for (uint32_t i = 0u; i < s->cap; i++) {\n");
    fprintf(o, "        if (s->slots[i].occ) (void)rain_set_add_raw_%s(&ns2, s->slots[i].key);\n",
            kn);
    fprintf(o, "    }\n");
    fprintf(o, "    free(s->slots); *s = ns2; rain_cleanup_pop_to(cm); return true;\n}\n");
    fprintf(o, "static inline RainRes_Bool_Int rain_set_add_%s(Rain_Set_%s *s, const %s *k) {\n",
            kn, kn, kct);
    fprintf(o, "    if (rain_set_has_%s(s, k))\n", kn);
    fprintf(o, "        return (RainRes_Bool_Int){ .is_ok = true, .ok = false };\n");
    fprintf(o, "    if ((uint64_t)(s->len + 1u) * 8ull > (uint64_t)s->cap * 7ull) {\n");
    fprintf(o, "        if (!rain_set_grow_%s(s))\n", kn);
    fprintf(o, "            return (RainRes_Bool_Int){ .is_ok = false, .err = 2 };\n    }\n");
    if (k_drop) {
        fprintf(o, "    %s ck; if (!rain_clone_try_%s(k, &ck))\n"
                   "        return (RainRes_Bool_Int){ .is_ok = false, .err = 2 };\n", kct, kn);
    } else {
        fprintf(o, "    %s ck = *k;\n", kct);
    }
    fprintf(o, "    return (RainRes_Bool_Int){ .is_ok = true, "
               ".ok = rain_set_add_raw_%s(s, ck) };\n}\n", kn);
    fprintf(o, "static inline bool rain_set_remove_%s(Rain_Set_%s *s, const %s *k) {\n",
            kn, kn, kct);
    fprintf(o, "    uint32_t mask = s->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "s->seed");
    fprintf(o, "    uint32_t idx = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t d = 0u; d < s->cap; d++) {\n");
    fprintf(o, "        Rain_SetSlot_%s *sl = &s->slots[idx];\n", kn);
    fprintf(o, "        if (!sl->occ || sl->psl < d) break;\n");
    fprintf(o, "        if (%s(&sl->key, k)) {\n", eq_sym);
    fprintf(o, "            s->len -= 1u;\n");
    if (k_drop) { fprintf(o, "            rain_drop_%s(&sl->key);\n", kn); }
    fprintf(o, "            for (uint32_t t = 0u; t < s->cap; t++) {\n");
    fprintf(o, "                uint32_t nxt = (idx + 1u) & mask;\n");
    fprintf(o, "                if (!s->slots[nxt].occ || s->slots[nxt].psl == 0u) {\n");
    fprintf(o, "                    memset(&s->slots[idx], 0, sizeof(s->slots[idx])); break;\n");
    fprintf(o, "                }\n");
    fprintf(o, "                s->slots[idx] = s->slots[nxt];\n");
    fprintf(o, "                s->slots[idx].psl -= 1u; idx = nxt;\n            }\n");
    fprintf(o, "            return true;\n        }\n");
    fprintf(o, "        idx = (idx + 1u) & mask;\n    }\n    return false;\n}\n");
}

void emit_all_map_set_ops(FILE *o, const Program *prog, const MapSetTable *mst) {
    assert(o != NULL);
    assert(prog != NULL);
    assert(mst != NULL);
    for (uint32_t i = 0u; i < mst->map_count; i++) {
        const TypeRef *kt = mst->map_keys[i];
        const TypeRef *vt = mst->map_vals[i];
        char kn[128];
        char vn[128];
        char kct[128];
        char vct[128];
        char eq_sym[160];
        char hash_sym[160];
        c_mangle_name(kt, kn);
        c_mangle_name(vt, vn);
        c_type_name(kt, kct);
        c_type_name(vt, vct);
        resolve_trait_c_symbol(prog, "Eq", kt, "eq", eq_sym);
        resolve_trait_c_symbol(prog, "Hash", kt, "hash", hash_sym);
        bool kd = type_needs_drop(prog, kt, 0u);
        bool vd = type_needs_drop(prog, vt, 0u);
        fprintf(o, "\nstruct Rain_MapSlot_%s { %s key; %s val; uint32_t psl; uint8_t occ; };\n",
                mst->map_mangles[i], kct, vct);
        emit_map_alloc_and_basic(o, mst->map_mangles[i], kn, vn, kd, vd);
        emit_map_put_and_grow(o, mst->map_mangles[i], kt, kn, vn, kct, vct,
                              eq_sym, hash_sym, kd, vd);
        emit_map_get_rm_keys(o, mst->map_mangles[i], kt, kn, vn, kct, vct,
                             eq_sym, hash_sym, kd, vd);
    }
    for (uint32_t i = 0u; i < mst->set_count; i++) {
        const TypeRef *kt = mst->set_keys[i];
        char kct[128];
        char eq_sym[160];
        char hash_sym[160];
        c_type_name(kt, kct);
        resolve_trait_c_symbol(prog, "Eq", kt, "eq", eq_sym);
        resolve_trait_c_symbol(prog, "Hash", kt, "hash", hash_sym);
        bool kd = type_needs_drop(prog, kt, 0u);
        fprintf(o, "\nstruct Rain_SetSlot_%s { %s key; uint32_t psl; uint8_t occ; };\n",
                mst->set_mangles[i], kct);
        emit_set_alloc_and_add(o, mst->set_mangles[i], kt, kct, hash_sym, kd);
        emit_set_grow_has_rm(o, mst->set_mangles[i], kt, kct, eq_sym, hash_sym, kd);
    }
    if (mst->map_count > 0u || mst->set_count > 0u) {
        fprintf(o, "\n");
    }
}
