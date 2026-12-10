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
    fprintf(o, "    size_t off = rain_swiss_slots_off(rc);\n");
    fprintf(o, "    uint8_t *raw = (uint8_t *)malloc(\n"
               "        off + (size_t)rc * sizeof(Rain_MapSlot_%s));\n", mn);
    fprintf(o, "    if (!raw) return (RainRes_Map_%s_Int){ .is_ok = false, .err = 2 };\n", mn);
    fprintf(o, "    memset(raw, RAIN_CTRL_EMPTY, (size_t)rc + (size_t)RAIN_SWISS_WIDTH);\n");
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_Map_%s_Int){ .is_ok = true,\n", mn);
    fprintf(o, "        .ok = { .ctrl = raw, .slots = (Rain_MapSlot_%s *)(raw + off),\n", mn);
    fprintf(o, "                .len = 0u, .cap = rc, .growth_left = rain_swiss_max_load(rc),\n");
    fprintf(o, "                .seed = rain_map_next_seed() } };\n}\n");
    fprintf(o, "static inline int rain_map_free_%s(Rain_Map_%s m) {\n", mn, mn);
    if (k_drop || v_drop) {
        fprintf(o, "    if (m.ctrl) { for (uint32_t i = 0u; i < m.cap; i++) {\n");
        fprintf(o, "        if ((m.ctrl[i] & 0x80u) == 0u) {");
        if (k_drop) { fprintf(o, " rain_drop_%s(&m.slots[i].key);", kn); }
        if (v_drop) { fprintf(o, " rain_drop_%s(&m.slots[i].val);", vn); }
        fprintf(o, " }\n    } }\n");
    }
    fprintf(o, "    if (m.ctrl) rain_alloc_dec();\n");
    fprintf(o, "    free(m.ctrl); return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_map_len_%s(const Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    return (int64_t)m->len;\n}\n");
    fprintf(o, "static inline int64_t rain_map_cap_%s(const Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    return (int64_t)m->cap;\n}\n");
    fprintf(o, "static inline int rain_map_clear_%s(Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    if (m->ctrl && m->cap > 0u) {\n");
    if (k_drop || v_drop) {
        fprintf(o, "        for (uint32_t i = 0u; i < m->cap; i++) {\n");
        fprintf(o, "            if ((m->ctrl[i] & 0x80u) == 0u) {");
        if (k_drop) { fprintf(o, " rain_drop_%s(&m->slots[i].key);", kn); }
        if (v_drop) { fprintf(o, " rain_drop_%s(&m->slots[i].val);", vn); }
        fprintf(o, " }\n        }\n");
    }
    fprintf(o, "        memset(m->ctrl, RAIN_CTRL_EMPTY,\n");
    fprintf(o, "               (size_t)m->cap + (size_t)RAIN_SWISS_WIDTH);\n    }\n");
    fprintf(o, "    m->len = 0u; m->growth_left = rain_swiss_max_load(m->cap); return 0;\n}\n");
}

static void emit_map_grow(FILE *o, const char *mn, const TypeRef *kt, const char *hash_sym) {
    fprintf(o, "static inline bool rain_map_grow_%s(Rain_Map_%s *m) {\n", mn, mn);
    fprintf(o, "    uint32_t nc = (m->len * 2u < m->cap) ? m->cap : (m->cap * 2u);\n");
    fprintf(o, "    if (nc > 2097152u) return false;\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"map_grow\")) return false;\n");
    fprintf(o, "    size_t off = rain_swiss_slots_off(nc);\n");
    fprintf(o, "    uint8_t *raw = (uint8_t *)malloc(\n"
               "        off + (size_t)nc * sizeof(Rain_MapSlot_%s));\n", mn);
    fprintf(o, "    if (!raw) return false;\n");
    fprintf(o, "    memset(raw, RAIN_CTRL_EMPTY, (size_t)nc + (size_t)RAIN_SWISS_WIDTH);\n");
    fprintf(o, "    uint32_t cm = rain_cleanup_push(free, raw);\n");
    fprintf(o, "    Rain_Map_%s nm = { .ctrl = raw, .slots = (Rain_MapSlot_%s *)(raw + off),\n",
            mn, mn);
    fprintf(o, "        .len = m->len, .cap = nc,\n");
    fprintf(o, "        .growth_left = rain_swiss_max_load(nc) - m->len, .seed = m->seed };\n");
    fprintf(o, "    uint32_t nmask = nc - 1u;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < m->cap; i++) {\n");
    fprintf(o, "        if ((m->ctrl[i] & 0x80u) == 0u) {\n");
    emit_key_hash_stmt(o, kt, hash_sym, "&m->slots[i].key", "m->seed");
    fprintf(o, "            uint32_t dst = rain_swiss_find_empty(nm.ctrl, nc, h);\n");
    fprintf(o, "            nm.slots[dst] = m->slots[i];\n");
    fprintf(o, "            rain_ctrl_set(nm.ctrl, nmask, dst, rain_ctrl_h2(h));\n");
    fprintf(o, "        }\n    }\n");
    fprintf(o, "    free(m->ctrl); *m = nm; rain_cleanup_pop_to(cm); return true;\n}\n");
}

static void emit_map_put(FILE *o, const char *mn, const TypeRef *kt, const char *kn,
                         const char *vn, const char *kct, const char *vct,
                         const char *eq_sym, const char *hash_sym, bool k_drop, bool v_drop) {
    fprintf(o, "static inline RainRes_Bool_Int rain_map_put_%s("
               "Rain_Map_%s *m, const %s *k, const %s *v) {\n", mn, mn, kct, vct);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "m->seed");
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    uint32_t first_avail = UINT32_MAX;\n");
    fprintf(o, "    for (uint32_t step = 0u; step < m->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(m->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (%s(&m->slots[idx].key, k)) {\n", eq_sym);
    if (v_drop) {
        fprintf(o, "                %s nv; if (!rain_clone_try_%s(v, &nv))\n"
                   "                    return (RainRes_Bool_Int){ .is_ok = false, .err = 2 };\n"
                   "                rain_drop_%s(&m->slots[idx].val); m->slots[idx].val = nv;\n",
                vct, vn, vn);
    } else {
        fprintf(o, "                m->slots[idx].val = *v;\n");
    }
    fprintf(o, "                return (RainRes_Bool_Int){ .is_ok = true, .ok = false };\n"
               "            }\n        }\n");
    fprintf(o, "        if (first_avail == UINT32_MAX) {\n");
    fprintf(o, "            Rain_CtrlMask av = rain_ctrl_match_avail(m->ctrl + g);\n");
    fprintf(o, "            if (av != 0u) first_avail = (g + rain_ctrl_next(&av)) & mask;\n"
               "        }\n");
    fprintf(o, "        if (rain_ctrl_match_empty(m->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    uint32_t ins = first_avail;\n");
    fprintf(o, "    if (m->growth_left == 0u || ins == UINT32_MAX) {\n");
    fprintf(o, "        if (!rain_map_grow_%s(m))\n", mn);
    fprintf(o, "            return (RainRes_Bool_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "        ins = rain_swiss_find_empty(m->ctrl, m->cap, h);\n    }\n");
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
    fprintf(o, "    if (m->ctrl[ins] == (uint8_t)RAIN_CTRL_EMPTY) m->growth_left -= 1u;\n");
    fprintf(o, "    m->slots[ins].key = ck; m->slots[ins].val = cv;\n");
    fprintf(o, "    rain_ctrl_set(m->ctrl, m->cap - 1u, ins, h2); m->len += 1u;\n");
    fprintf(o, "    return (RainRes_Bool_Int){ .is_ok = true, .ok = true };\n}\n");
}

static void emit_map_keys_fn(FILE *o, const char *mn, const char *kn, const char *kct,
                             bool k_drop) {
    fprintf(o, "static inline RainRes_List_%s_Int rain_map_keys_%s(const Rain_Map_%s *m) {\n",
            kn, mn, mn);
    fprintf(o, "    int64_t lc = m->len > 0u ? (int64_t)m->len : 1LL;\n");
    fprintf(o, "    RainRes_List_%s_Int r = rain_list_new_%s(lc);\n", kn, kn);
    fprintf(o, "    if (!r.is_ok) return r;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < m->cap; i++) {\n");
    fprintf(o, "        if ((m->ctrl[i] & 0x80u) == 0u) {\n");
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
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t step = 0u; step < m->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(m->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (%s(&m->slots[idx].key, k)) {\n", eq_sym);
    if (v_drop) {
        fprintf(o, "                %s out; if (!rain_clone_try_%s(&m->slots[idx].val, &out))\n"
                   "                    return (RainRes_%s_Int){ .is_ok = false, .err = 2 };\n"
                   "                return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n"
                   "            }\n", vct, vn, vn, vn);
    } else {
        fprintf(o, "                return (RainRes_%s_Int){ .is_ok = true, "
                   ".ok = m->slots[idx].val };\n            }\n", vn);
    }
    fprintf(o, "        }\n        if (rain_ctrl_match_empty(m->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n}\n", vn);
    fprintf(o, "static inline bool rain_map_has_%s(const Rain_Map_%s *m, const %s *k) {\n",
            mn, mn, kct);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "m->seed");
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t step = 0u; step < m->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(m->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (%s(&m->slots[idx].key, k)) return true;\n        }\n", eq_sym);
    fprintf(o, "        if (rain_ctrl_match_empty(m->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    return false;\n}\n");
    fprintf(o, "static inline RainRes_%s_Int rain_map_remove_%s("
               "Rain_Map_%s *m, const %s *k) {\n", vn, mn, mn, kct);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "m->seed");
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t step = 0u; step < m->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(m->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (%s(&m->slots[idx].key, k)) {\n", eq_sym);
    fprintf(o, "                %s out = m->slots[idx].val; m->len -= 1u;\n", vct);
    if (k_drop) { fprintf(o, "                rain_drop_%s(&m->slots[idx].key);\n", kn); }
    fprintf(o, "                rain_ctrl_set(m->ctrl, mask, idx, (uint8_t)RAIN_CTRL_DELETED);\n");
    fprintf(o, "                return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n"
               "            }\n        }\n", vn);
    fprintf(o, "        if (rain_ctrl_match_empty(m->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n}\n", vn);
    emit_map_keys_fn(o, mn, kn, kct, k_drop);
}

static void emit_map_slice_ops(FILE *o, const char *mn, const TypeRef *vt, const char *vn,
                               const char *vct, bool v_drop) {
    fprintf(o, "static inline bool rain_map_has_slice_%s("
               "const Rain_Map_%s *m, Rain_Slice k) {\n", mn, mn);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    fprintf(o, "    uint64_t h = rain_hash_bytes_keyed(k.ptr, k.len, m->seed);\n");
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t step = 0u; step < m->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(m->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (rain_bytes_eq_slice(&m->slots[idx].key, k)) return true;\n"
               "        }\n");
    fprintf(o, "        if (rain_ctrl_match_empty(m->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    return false;\n}\n");
    fprintf(o, "static inline RainRes_%s_Int rain_map_get_slice_%s("
               "const Rain_Map_%s *m, Rain_Slice k) {\n", vn, mn, mn);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    fprintf(o, "    uint64_t h = rain_hash_bytes_keyed(k.ptr, k.len, m->seed);\n");
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t step = 0u; step < m->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(m->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (rain_bytes_eq_slice(&m->slots[idx].key, k)) {\n");
    if (v_drop) {
        fprintf(o, "                %s out; if (!rain_clone_try_%s(&m->slots[idx].val, &out))\n"
                   "                    return (RainRes_%s_Int){ .is_ok = false, .err = 2 };\n"
                   "                return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n"
                   "            }\n", vct, vn, vn, vn);
    } else {
        fprintf(o, "                return (RainRes_%s_Int){ .is_ok = true, "
                   ".ok = m->slots[idx].val };\n            }\n", vn);
    }
    fprintf(o, "        }\n        if (rain_ctrl_match_empty(m->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n}\n", vn);
    if (strcmp(vt->name, "Bytes") != 0) { return; }
    fprintf(o, "static inline RainRes_Slice_Int rain_map_get_view_%s("
               "const Rain_Map_%s *m, Rain_Slice k) {\n", mn, mn);
    fprintf(o, "    uint32_t mask = m->cap - 1u;\n");
    fprintf(o, "    uint64_t h = rain_hash_bytes_keyed(k.ptr, k.len, m->seed);\n");
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t step = 0u; step < m->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(m->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (rain_bytes_eq_slice(&m->slots[idx].key, k)) {\n");
    fprintf(o, "                const Rain_Bytes *vp = &m->slots[idx].val;\n");
    fprintf(o, "                return (RainRes_Slice_Int){ .is_ok = true,\n");
    fprintf(o, "                    .ok = { .ptr = rain_bytes_ptr(vp), "
               ".len = rain_bytes_raw_len(vp) } };\n            }\n        }\n");
    fprintf(o, "        if (rain_ctrl_match_empty(m->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    return (RainRes_Slice_Int){ .is_ok = false, .err = 1 };\n}\n");
}

static void emit_set_alloc_and_grow(FILE *o, const char *kn, const TypeRef *kt,
                                    const char *hash_sym, bool k_drop) {
    fprintf(o, "\nstatic inline RainRes_Set_%s_Int rain_set_new_%s(int64_t cap) {\n", kn, kn);
    fprintf(o, "    uint32_t rc = rain_map_round_cap(cap);\n");
    fprintf(o, "    if (rc == 0u) return (RainRes_Set_%s_Int){ .is_ok = false, .err = 1 };\n", kn);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"set_new\"))\n");
    fprintf(o, "        return (RainRes_Set_%s_Int){ .is_ok = false, .err = 2 };\n", kn);
    fprintf(o, "    size_t off = rain_swiss_slots_off(rc);\n");
    fprintf(o, "    uint8_t *raw = (uint8_t *)malloc(\n"
               "        off + (size_t)rc * sizeof(Rain_SetSlot_%s));\n", kn);
    fprintf(o, "    if (!raw) return (RainRes_Set_%s_Int){ .is_ok = false, .err = 2 };\n", kn);
    fprintf(o, "    memset(raw, RAIN_CTRL_EMPTY, (size_t)rc + (size_t)RAIN_SWISS_WIDTH);\n");
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_Set_%s_Int){ .is_ok = true,\n", kn);
    fprintf(o, "        .ok = { .ctrl = raw, .slots = (Rain_SetSlot_%s *)(raw + off),\n", kn);
    fprintf(o, "                .len = 0u, .cap = rc, .growth_left = rain_swiss_max_load(rc),\n");
    fprintf(o, "                .seed = rain_map_next_seed() } };\n}\n");
    fprintf(o, "static inline int rain_set_free_%s(Rain_Set_%s s) {\n", kn, kn);
    if (k_drop) {
        fprintf(o, "    if (s.ctrl) { for (uint32_t i = 0u; i < s.cap; i++)\n"
                   "        if ((s.ctrl[i] & 0x80u) == 0u) rain_drop_%s(&s.slots[i].key); }\n",
                kn);
    }
    fprintf(o, "    if (s.ctrl) rain_alloc_dec();\n");
    fprintf(o, "    free(s.ctrl); return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_set_len_%s(const Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    return (int64_t)s->len;\n}\n");
    fprintf(o, "static inline int64_t rain_set_cap_%s(const Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    return (int64_t)s->cap;\n}\n");
    fprintf(o, "static inline int rain_set_clear_%s(Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    if (s->ctrl && s->cap > 0u) {\n");
    if (k_drop) {
        fprintf(o, "        for (uint32_t i = 0u; i < s->cap; i++)\n"
                   "            if ((s->ctrl[i] & 0x80u) == 0u) rain_drop_%s(&s->slots[i].key);\n",
                kn);
    }
    fprintf(o, "        memset(s->ctrl, RAIN_CTRL_EMPTY,\n");
    fprintf(o, "               (size_t)s->cap + (size_t)RAIN_SWISS_WIDTH);\n    }\n");
    fprintf(o, "    s->len = 0u; s->growth_left = rain_swiss_max_load(s->cap); return 0;\n}\n");
    fprintf(o, "static inline bool rain_set_grow_%s(Rain_Set_%s *s) {\n", kn, kn);
    fprintf(o, "    uint32_t nc = (s->len * 2u < s->cap) ? s->cap : (s->cap * 2u);\n");
    fprintf(o, "    if (nc > 2097152u) return false;\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"set_grow\")) return false;\n");
    fprintf(o, "    size_t off = rain_swiss_slots_off(nc);\n");
    fprintf(o, "    uint8_t *raw = (uint8_t *)malloc(\n"
               "        off + (size_t)nc * sizeof(Rain_SetSlot_%s));\n", kn);
    fprintf(o, "    if (!raw) return false;\n");
    fprintf(o, "    memset(raw, RAIN_CTRL_EMPTY, (size_t)nc + (size_t)RAIN_SWISS_WIDTH);\n");
    fprintf(o, "    uint32_t cm = rain_cleanup_push(free, raw);\n");
    fprintf(o, "    Rain_Set_%s ns = { .ctrl = raw, .slots = (Rain_SetSlot_%s *)(raw + off),\n",
            kn, kn);
    fprintf(o, "        .len = s->len, .cap = nc,\n");
    fprintf(o, "        .growth_left = rain_swiss_max_load(nc) - s->len, .seed = s->seed };\n");
    fprintf(o, "    uint32_t nmask = nc - 1u;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < s->cap; i++) {\n");
    fprintf(o, "        if ((s->ctrl[i] & 0x80u) == 0u) {\n");
    emit_key_hash_stmt(o, kt, hash_sym, "&s->slots[i].key", "s->seed");
    fprintf(o, "            uint32_t dst = rain_swiss_find_empty(ns.ctrl, nc, h);\n");
    fprintf(o, "            ns.slots[dst] = s->slots[i];\n");
    fprintf(o, "            rain_ctrl_set(ns.ctrl, nmask, dst, rain_ctrl_h2(h));\n");
    fprintf(o, "        }\n    }\n");
    fprintf(o, "    free(s->ctrl); *s = ns; rain_cleanup_pop_to(cm); return true;\n}\n");
}

static void emit_set_add(FILE *o, const char *kn, const TypeRef *kt, const char *kct,
                         const char *eq_sym, const char *hash_sym, bool k_drop) {
    fprintf(o, "static inline RainRes_Bool_Int rain_set_add_%s(Rain_Set_%s *s, const %s *k) {\n",
            kn, kn, kct);
    fprintf(o, "    uint32_t mask = s->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "s->seed");
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    uint32_t first_avail = UINT32_MAX;\n");
    fprintf(o, "    for (uint32_t step = 0u; step < s->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(s->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (%s(&s->slots[idx].key, k))\n"
               "                return (RainRes_Bool_Int){ .is_ok = true, .ok = false };\n"
               "        }\n", eq_sym);
    fprintf(o, "        if (first_avail == UINT32_MAX) {\n");
    fprintf(o, "            Rain_CtrlMask av = rain_ctrl_match_avail(s->ctrl + g);\n");
    fprintf(o, "            if (av != 0u) first_avail = (g + rain_ctrl_next(&av)) & mask;\n"
               "        }\n");
    fprintf(o, "        if (rain_ctrl_match_empty(s->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    uint32_t ins = first_avail;\n");
    fprintf(o, "    if (s->growth_left == 0u || ins == UINT32_MAX) {\n");
    fprintf(o, "        if (!rain_set_grow_%s(s))\n", kn);
    fprintf(o, "            return (RainRes_Bool_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "        ins = rain_swiss_find_empty(s->ctrl, s->cap, h);\n    }\n");
    if (k_drop) {
        fprintf(o, "    %s ck; if (!rain_clone_try_%s(k, &ck))\n"
                   "        return (RainRes_Bool_Int){ .is_ok = false, .err = 2 };\n", kct, kn);
    } else {
        fprintf(o, "    %s ck = *k;\n", kct);
    }
    fprintf(o, "    if (s->ctrl[ins] == (uint8_t)RAIN_CTRL_EMPTY) s->growth_left -= 1u;\n");
    fprintf(o, "    s->slots[ins].key = ck;\n");
    fprintf(o, "    rain_ctrl_set(s->ctrl, s->cap - 1u, ins, h2); s->len += 1u;\n");
    fprintf(o, "    return (RainRes_Bool_Int){ .is_ok = true, .ok = true };\n}\n");
}

static void emit_set_has_rm(FILE *o, const char *kn, const TypeRef *kt, const char *kct,
                            const char *eq_sym, const char *hash_sym, bool k_drop) {
    fprintf(o, "static inline bool rain_set_has_%s(const Rain_Set_%s *s, const %s *k) {\n",
            kn, kn, kct);
    fprintf(o, "    uint32_t mask = s->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "s->seed");
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t step = 0u; step < s->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(s->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (%s(&s->slots[idx].key, k)) return true;\n        }\n", eq_sym);
    fprintf(o, "        if (rain_ctrl_match_empty(s->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    return false;\n}\n");
    fprintf(o, "static inline bool rain_set_remove_%s(Rain_Set_%s *s, const %s *k) {\n",
            kn, kn, kct);
    fprintf(o, "    uint32_t mask = s->cap - 1u;\n");
    emit_key_hash_stmt(o, kt, hash_sym, "k", "s->seed");
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t step = 0u; step < s->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(s->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (%s(&s->slots[idx].key, k)) {\n", eq_sym);
    fprintf(o, "                s->len -= 1u;\n");
    if (k_drop) { fprintf(o, "                rain_drop_%s(&s->slots[idx].key);\n", kn); }
    fprintf(o, "                rain_ctrl_set(s->ctrl, mask, idx, (uint8_t)RAIN_CTRL_DELETED);\n");
    fprintf(o, "                return true;\n            }\n        }\n");
    fprintf(o, "        if (rain_ctrl_match_empty(s->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    return false;\n}\n");
}

static void emit_set_slice_ops(FILE *o, const char *kn) {
    fprintf(o, "static inline bool rain_set_has_slice_%s("
               "const Rain_Set_%s *s, Rain_Slice k) {\n", kn, kn);
    fprintf(o, "    uint32_t mask = s->cap - 1u;\n");
    fprintf(o, "    uint64_t h = rain_hash_bytes_keyed(k.ptr, k.len, s->seed);\n");
    fprintf(o, "    uint8_t h2 = rain_ctrl_h2(h);\n");
    fprintf(o, "    uint32_t g = (uint32_t)(h & (uint64_t)mask);\n");
    fprintf(o, "    for (uint32_t step = 0u; step < s->cap;\n"
               "         step += (uint32_t)RAIN_SWISS_WIDTH) {\n");
    fprintf(o, "        Rain_CtrlMask mm = rain_ctrl_match(s->ctrl + g, h2);\n");
    fprintf(o, "        while (mm != 0u) {\n");
    fprintf(o, "            uint32_t idx = (g + rain_ctrl_next(&mm)) & mask;\n");
    fprintf(o, "            if (rain_bytes_eq_slice(&s->slots[idx].key, k)) return true;\n"
               "        }\n");
    fprintf(o, "        if (rain_ctrl_match_empty(s->ctrl + g) != 0u) break;\n");
    fprintf(o, "        g = (g + step + (uint32_t)RAIN_SWISS_WIDTH) & mask;\n    }\n");
    fprintf(o, "    return false;\n}\n");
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
        fprintf(o, "\nstruct Rain_MapSlot_%s { %s key; %s val; };\n",
                mst->map_mangles[i], kct, vct);
        emit_map_alloc_and_basic(o, mst->map_mangles[i], kn, vn, kd, vd);
        emit_map_grow(o, mst->map_mangles[i], kt, hash_sym);
        emit_map_put(o, mst->map_mangles[i], kt, kn, vn, kct, vct, eq_sym, hash_sym, kd, vd);
        emit_map_get_rm_keys(o, mst->map_mangles[i], kt, kn, vn, kct, vct,
                             eq_sym, hash_sym, kd, vd);
        if (strcmp(kt->name, "Bytes") == 0) {
            emit_map_slice_ops(o, mst->map_mangles[i], vt, vn, vct, vd);
        }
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
        fprintf(o, "\nstruct Rain_SetSlot_%s { %s key; };\n", mst->set_mangles[i], kct);
        emit_set_alloc_and_grow(o, mst->set_mangles[i], kt, hash_sym, kd);
        emit_set_add(o, mst->set_mangles[i], kt, kct, eq_sym, hash_sym, kd);
        emit_set_has_rm(o, mst->set_mangles[i], kt, kct, eq_sym, hash_sym, kd);
        if (strcmp(kt->name, "Bytes") == 0) {
            emit_set_slice_ops(o, mst->set_mangles[i]);
        }
    }
    if (mst->map_count > 0u || mst->set_count > 0u) {
        fprintf(o, "\n");
    }
}
