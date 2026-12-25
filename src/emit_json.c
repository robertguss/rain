#include "rainc.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    RainArena *arena;
    const TypeRef **types;
    char (*mangles)[128];
    bool *want_to;
    bool *want_from;
    uint32_t count;
    uint32_t cap;
} JsonEmitList;

static int32_t jlist_find(const JsonEmitList *jl, const char *m) {
    for (uint32_t i = 0u; i < jl->count; i++) {
        if (strcmp(jl->mangles[i], m) == 0) { return (int32_t)i; }
    }
    return -1;
}

static void jlist_collect_type(JsonEmitList *jl, const Program *prog, const TypeRef *ty,
                               bool is_to, bool is_from, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    char m[128];
    c_mangle_name(ty, m);
    int32_t idx = jlist_find(jl, m);
    if (idx >= 0) {
        if (is_to) { jl->want_to[idx] = true; }
        if (is_from) { jl->want_from[idx] = true; }
        return;
    }
    if (jl->count >= jl->cap) {
        uint32_t next_cap = jl->cap == 0u ? 32u : jl->cap * 2u;
        if (next_cap > RAIN_TABLE_HARD_MAX) { return; }
        const TypeRef **nt = (const TypeRef **)arena_alloc(
            jl->arena, sizeof(const TypeRef *) * (size_t)next_cap);
        char (*nm)[128] = (char (*)[128])arena_alloc(jl->arena, 128u * (size_t)next_cap);
        bool *nto = (bool *)arena_alloc(jl->arena, sizeof(bool) * (size_t)next_cap);
        bool *nfr = (bool *)arena_alloc(jl->arena, sizeof(bool) * (size_t)next_cap);
        if (jl->count > 0u) {
            memcpy(nt, jl->types, sizeof(const TypeRef *) * (size_t)jl->count);
            memcpy(nm, jl->mangles, 128u * (size_t)jl->count);
            memcpy(nto, jl->want_to, sizeof(bool) * (size_t)jl->count);
            memcpy(nfr, jl->want_from, sizeof(bool) * (size_t)jl->count);
        }
        jl->types = nt;
        jl->mangles = nm;
        jl->want_to = nto;
        jl->want_from = nfr;
        jl->cap = next_cap;
    }
    uint32_t slot = jl->count++;
    jl->types[slot] = ty;
    snprintf(jl->mangles[slot], 128u, "%s", m);
    jl->want_to[slot] = is_to;
    jl->want_from[slot] = is_from;
    if (is_array_type(ty) || strcmp(ty->name, "List") == 0) {
        jlist_collect_type(jl, prog, ty->arg0, false, false, depth + 1u);
    } else if (strcmp(ty->name, "Map") == 0) {
        jlist_collect_type(jl, prog, ty->arg1, false, false, depth + 1u);
    } else {
        const StructDef *sd = find_struct_def(prog, ty->name);
        if (sd != NULL) {
            for (uint32_t f = 0u; f < sd->field_count; f++) {
                jlist_collect_type(jl, prog, sd->fields[f].type_ref, false, false, depth + 1u);
            }
        }
        const EnumDef *ed = find_enum_def(prog, ty->name);
        if (ed != NULL) {
            for (uint32_t v = 0u; v < ed->variant_count; v++) {
                for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                    jlist_collect_type(jl, prog, ed->variants[v].fields[f], false, false,
                                       depth + 1u);
                }
            }
        }
    }
}

static void jlist_scan_block(JsonEmitList *jl, const Program *prog, Stmt *const *stmts,
                             uint32_t count);

static void jlist_scan_expr(JsonEmitList *jl, const Program *prog, const Expr *e);

static void jlist_scan_expr_list(JsonEmitList *jl, const Program *prog, const Expr *e) {
    if (e->kind == EX_CALL) {
        const char *c = e->u.call.callee;
        if (e->u.call.callee_mod[0] == '\0' && strcmp(c, "__json_to") == 0 &&
            e->u.call.arg_count == 1u) {
            jlist_collect_type(jl, prog, e->u.call.args[0].expr->resolved_type, true, false, 0u);
        } else if (e->u.call.callee_mod[0] == '\0' && strcmp(c, "__json_from") == 0 &&
                   e->u.call.arg_count == 2u) {
            jlist_collect_type(jl, prog, e->u.call.args[0].expr->type_arg_ref, false, true, 0u);
        }
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            jlist_scan_expr(jl, prog, e->u.call.args[i].expr);
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            jlist_scan_expr(jl, prog, e->u.slit.inits[i].value);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            jlist_scan_expr(jl, prog, e->u.elit.args[i]);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            jlist_scan_expr(jl, prog, e->u.array_lit.elems[i]);
        }
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            jlist_scan_block(jl, prog, e->u.when_ex.arms[a].body, e->u.when_ex.arms[a].body_count);
        }
    }
}

static void jlist_scan_expr(JsonEmitList *jl, const Program *prog, const Expr *e) {
    if (e == NULL) { return; }
    switch (e->kind) {
        case EX_INT: case EX_FLOAT: case EX_BOOL: case EX_UNIT: case EX_STR:
        case EX_TYPE_ARG: case EX_VAR: case EX_FN_REF:
            return;
        case EX_FIELD: jlist_scan_expr(jl, prog, e->u.field.base); return;
        case EX_INDEX:
            jlist_scan_expr(jl, prog, e->u.index_expr.base);
            jlist_scan_expr(jl, prog, e->u.index_expr.index);
            return;
        case EX_SUBSLICE:
            jlist_scan_expr(jl, prog, e->u.subslice.base);
            jlist_scan_expr(jl, prog, e->u.subslice.start);
            jlist_scan_expr(jl, prog, e->u.subslice.end);
            return;
        case EX_UNARY: jlist_scan_expr(jl, prog, e->u.unary.operand); return;
        case EX_BINARY:
            jlist_scan_expr(jl, prog, e->u.binary.lhs);
            jlist_scan_expr(jl, prog, e->u.binary.rhs);
            return;
        case EX_TRY: case EX_OK: case EX_ERR:
            jlist_scan_expr(jl, prog, e->u.wrap.inner);
            return;
        case EX_ARRAY_REPEAT:
            jlist_scan_expr(jl, prog, e->u.array_repeat.value);
            jlist_scan_expr(jl, prog, e->u.array_repeat.count_expr);
            return;
        case EX_ISOLATE:
            jlist_scan_block(jl, prog, e->u.isolate_ex.body, e->u.isolate_ex.body_count);
            return;
        case EX_IF: case EX_MATCH:
            if (e->u.branch_stmt != NULL) {
                Stmt *bs = e->u.branch_stmt;
                jlist_scan_block(jl, prog, &bs, 1u);
            }
            return;
        case EX_CLOSURE:
            if (e->u.closure != NULL) {
                jlist_scan_block(jl, prog, e->u.closure->body, e->u.closure->body_count);
            }
            return;
        case EX_CALL: case EX_STRUCT_LIT: case EX_ENUM_LIT:
        case EX_ARRAY_LIT: case EX_WHEN:
            jlist_scan_expr_list(jl, prog, e);
            return;
    }
}

static void jlist_scan_stmt(JsonEmitList *jl, const Program *prog, const Stmt *st) {
    switch (st->kind) {
        case ST_LET: jlist_scan_expr(jl, prog, st->u.let_st.init); return;
        case ST_UNPACK: jlist_scan_expr(jl, prog, st->u.unpack_st.init); return;
        case ST_ASSIGN:
            jlist_scan_expr(jl, prog, st->u.assign_st.lhs);
            jlist_scan_expr(jl, prog, st->u.assign_st.value);
            return;
        case ST_DISCARD: jlist_scan_expr(jl, prog, st->u.discard_st.value); return;
        case ST_RETURN: jlist_scan_expr(jl, prog, st->u.ret_st.value); return;
        case ST_YIELD: jlist_scan_expr(jl, prog, st->u.yield_st.value); return;
        case ST_CALL: jlist_scan_expr(jl, prog, st->u.call_st.call_expr); return;
        case ST_BREAK: case ST_CONTINUE: case ST_DEFER: case ST_RETRY: return;
        case ST_IF:
            jlist_scan_expr(jl, prog, st->u.if_st.cond);
            jlist_scan_block(jl, prog, st->u.if_st.then_stmts, st->u.if_st.then_count);
            jlist_scan_block(jl, prog, st->u.if_st.else_stmts, st->u.if_st.else_count);
            return;
        case ST_WHILE:
            jlist_scan_expr(jl, prog, st->u.while_st.cond);
            jlist_scan_block(jl, prog, st->u.while_st.body, st->u.while_st.body_count);
            return;
        case ST_FOR_RANGE:
            jlist_scan_expr(jl, prog, st->u.for_range_st.start);
            jlist_scan_expr(jl, prog, st->u.for_range_st.end);
            jlist_scan_block(jl, prog, st->u.for_range_st.body, st->u.for_range_st.body_count);
            return;
        case ST_FOR_EACH:
            jlist_scan_expr(jl, prog, st->u.for_each_st.iter);
            jlist_scan_block(jl, prog, st->u.for_each_st.body, st->u.for_each_st.body_count);
            return;
        case ST_MATCH:
            jlist_scan_expr(jl, prog, st->u.match_st.scrutinee);
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                jlist_scan_block(jl, prog, st->u.match_st.arms[a].body,
                                 st->u.match_st.arms[a].body_count);
            }
            return;
        case ST_WITH:
            jlist_scan_expr(jl, prog, st->u.with_st.init);
            jlist_scan_block(jl, prog, st->u.with_st.body, st->u.with_st.body_count);
            return;
        case ST_WITH_COWN:
            jlist_scan_expr(jl, prog, st->u.with_cown_st.init);
            jlist_scan_block(jl, prog, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
            return;
        case ST_WHEN:
            for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
                jlist_scan_block(jl, prog, st->u.when_st.arms[a].body,
                                 st->u.when_st.arms[a].body_count);
            }
            return;
        case ST_SCOPE:
            jlist_scan_block(jl, prog, st->u.scope_st.body, st->u.scope_st.body_count);
            return;
        case ST_SPAWN:
            jlist_scan_block(jl, prog, st->u.spawn_st->body, st->u.spawn_st->body_count);
            return;
        case ST_HANDLE:
            jlist_scan_block(jl, prog, st->u.handle_st.body, st->u.handle_st.body_count);
            return;
    }
}

static void jlist_scan_block(JsonEmitList *jl, const Program *prog, Stmt *const *stmts,
                             uint32_t count) {
    for (uint32_t i = 0u; i < count; i++) {
        jlist_scan_stmt(jl, prog, stmts[i]);
    }
}

static bool emit_jenc_scalar(FILE *o, const TypeRef *ty) {
    if (strcmp(ty->name, "Bool") == 0) {
        fputs("    const char *s = *v ? \"true\" : \"false\";\n"
              "    uint32_t n = *v ? 4u : 5u;\n"
              "    if (!rain_buf_append_raw(out, (const uint8_t *)s, n).is_ok) {\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
              "    }\n    return true;\n", o);
        return true;
    }
    if (strcmp(ty->name, "Bytes") == 0) {
        fputs("    RainRes_Unit_JsonError r = rain_Json_encode_str(v, out);\n"
              "    if (!r.is_ok) { *eo = r.err; return false; }\n    return true;\n", o);
        return true;
    }
    if (strcmp(ty->name, "u64") == 0) {
        fputs("    if (!rain_buf_append_u64(out, *v).is_ok) {\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
              "    }\n    return true;\n", o);
        return true;
    }
    if (is_int_scalar_type(ty)) {
        fputs("    if (!rain_buf_append_int(out, (int64_t)(*v)).is_ok) {\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
              "    }\n    return true;\n", o);
        return true;
    }
    if (strcmp(ty->name, "f32") == 0 || strcmp(ty->name, "Float64") == 0) {
        bool is32 = strcmp(ty->name, "f32") == 0;
        const char *fin = is32 ? "rain_f32_is_finite" : "rain_float_is_finite";
        const char *fn = is32 ? "rain_buf_append_json_f32" : "rain_buf_append_json_float";
        fprintf(o, "    if (!%s(*v)) {\n"
                   "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidNumber };\n"
                   "        return false;\n    }\n"
                   "    if (!%s(out, *v).is_ok) {\n"
                   "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
                   "        return false;\n    }\n    return true;\n", fin, fn);
        return true;
    }
    return false;
}

static void emit_jenc_map(FILE *o, const TypeRef *ty) {
    char vm[128];
    c_mangle_name(ty->arg1, vm);
    fputs("    if (!rain_buf_push_byte(out, 123).is_ok) {\n"
          "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
          "    }\n"
          "    if (v->len > 0u && v->slots) {\n"
          "        if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"json_map_sort\")) {\n"
          "            *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
          "        }\n"
          "        uint32_t *ix = (uint32_t *)rain_rt_malloc((size_t)v->len * sizeof(uint32_t));\n"
          "        if (!ix) {\n"
          "            *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
          "        }\n"
          "        uint32_t cnt = 0u;\n"
          "        for (uint32_t i = 0u; i < v->cap; i++) {\n"
          "            if (v->slots[i].psl) ix[cnt++] = i;\n        }\n"
          "        for (uint32_t g = cnt / 2u; g > 0u; g /= 2u) {\n"
          "            for (uint32_t i = g; i < cnt; i++) {\n"
          "                uint32_t t = ix[i], j = i;\n"
          "                while (j >= g && rain___trait_Ord_Bytes_cmp(\n"
          "                       &v->slots[t].key, &v->slots[ix[j - g]].key) < 0) {\n"
          "                    ix[j] = ix[j - g]; j -= g;\n                }\n"
          "                ix[j] = t;\n            }\n        }\n", o);
    fprintf(o, "        for (uint32_t k = 0u; k < cnt; k++) {\n"
               "            if (k > 0u && !rain_buf_push_byte(out, 44).is_ok) {\n"
               "                rain_rt_free(ix);\n"
               "                *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
               "                return false;\n            }\n"
               "            RainRes_Unit_JsonError kr = rain_Json_encode_str(\n"
               "                &v->slots[ix[k]].key, out);\n"
               "            if (!kr.is_ok) { rain_rt_free(ix); *eo = kr.err; return false; }\n"
               "            if (!rain_buf_push_byte(out, 58).is_ok) {\n"
               "                rain_rt_free(ix);\n"
               "                *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
               "                return false;\n            }\n"
               "            if (!rain_jenc_%s(&v->slots[ix[k]].val, out, eo)) {\n"
               "                rain_rt_free(ix); return false;\n            }\n        }\n"
               "        rain_rt_free(ix);\n    }\n"
               "    if (!rain_buf_push_byte(out, 125).is_ok) {\n"
               "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
               "    }\n    return true;\n", vm);
}

static bool emit_jenc_container(FILE *o, const TypeRef *ty) {
    if (is_array_type(ty) || strcmp(ty->name, "List") == 0) {
        bool is_arr = is_array_type(ty);
        char em[128];
        c_mangle_name(ty->arg0, em);
        fputs("    if (!rain_buf_push_byte(out, 91).is_ok) {\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
              "    }\n", o);
        if (is_arr) {
            fprintf(o, "    uint32_t n = %uu;\n", array_type_len(ty));
        } else {
            fputs("    uint32_t n = v->len;\n", o);
        }
        fprintf(o, "    for (uint32_t i = 0u; i < n; i++) {\n"
                   "        if (i > 0u && !rain_buf_push_byte(out, 44).is_ok) {\n"
                   "            *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
                   "            return false;\n        }\n"
                   "        if (!rain_jenc_%s(&v->%s[i], out, eo)) return false;\n    }\n"
                   "    if (!rain_buf_push_byte(out, 93).is_ok) {\n"
                   "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
                   "        return false;\n"
                   "    }\n    return true;\n", em, is_arr ? "data" : "items");
        return true;
    }
    if (strcmp(ty->name, "Map") == 0) {
        emit_jenc_map(o, ty);
        return true;
    }
    return false;
}

static void emit_jenc_enum(FILE *o, const EnumDef *ed) {
    fputs("    switch (v->tag) {\n", o);
    for (uint32_t k = 0u; k < ed->variant_count; k++) {
        const VariantDef *vd = &ed->variants[k];
        char vt[160], vn[96];
        c_enum_tag_ident(ed->name, vd->name, vt);
        c_safe_ident(vd->name, vn);
        uint32_t nl = (uint32_t)strlen(vd->name);
        fprintf(o, "        case %s: {\n", vt);
        if (vd->field_count == 0u) {
            fprintf(o, "            if (!rain_buf_append_raw(out, (const uint8_t *)"
                       "\"\\\"%s\\\"\", %uu).is_ok) {\n"
                       "                *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
                       "                return false;\n            }\n",
                    vd->name, nl + 2u);
        } else {
            bool tup = vd->field_count > 1u;
            fprintf(o, "            if (!rain_buf_append_raw(out, (const uint8_t *)"
                       "\"{\\\"%s\\\":%s\", %uu).is_ok) {\n"
                       "                *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
                       "                return false;\n            }\n",
                    vd->name, tup ? "[" : "", nl + (tup ? 5u : 4u));
            for (uint32_t f = 0u; f < vd->field_count; f++) {
                char fm[128];
                c_mangle_name(vd->fields[f], fm);
                if (f > 0u) {
                    fputs("            if (!rain_buf_push_byte(out, 44).is_ok) {\n"
                          "                *eo = (Rain_JsonError){"
                          " .tag = RainTagG_JsonError_Oom };\n"
                          "                return false;\n            }\n", o);
                }
                fprintf(o, "            if (!rain_jenc_%s(&v->u.%s._%u, out, eo)) return false;\n",
                        fm, vn, f);
            }
            fprintf(o, "            if (!rain_buf_append_raw(out, (const uint8_t *)\"%s}\","
                       " %uu).is_ok) {\n"
                       "                *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
                       "                return false;\n            }\n",
                    tup ? "]" : "", tup ? 2u : 1u);
        }
        fputs("            return true;\n        }\n", o);
    }
    fputs("        default: break;\n    }\n"
          "    *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
          "    return false;\n", o);
}

static void emit_jenc_body(FILE *o, const Program *prog, const TypeRef *ty,
                           const char *mn, const char *ct) {
    fprintf(o, "static bool rain_jenc_%s(const %s *v, Rain_ByteBuf *out, Rain_JsonError *eo) {\n"
               "    (void)v;\n", mn, ct);
    if (emit_jenc_scalar(o, ty) || emit_jenc_container(o, ty)) {
        fputs("}\n", o);
        return;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL) {
        fputs("    if (!rain_buf_push_byte(out, 123).is_ok) {\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
              "    }\n", o);
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            char fm[128], fn[96], hdr[128];
            c_mangle_name(sd->fields[f].type_ref, fm);
            c_safe_ident(sd->fields[f].name, fn);
            (void)snprintf(hdr, sizeof(hdr), "%s\\\"%s\\\":", f > 0u ? "," : "",
                           sd->fields[f].name);
            uint32_t raw_len = (uint32_t)strlen(sd->fields[f].name) + (f > 0u ? 4u : 3u);
            fprintf(o, "    if (!rain_buf_append_raw(out, (const uint8_t *)\"%s\", %uu).is_ok) {\n"
                       "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
                       "        return false;\n    }\n"
                       "    if (!rain_jenc_%s(&v->%s, out, eo)) return false;\n",
                    hdr, raw_len, fm, fn);
        }
        fputs("    if (!rain_buf_push_byte(out, 125).is_ok) {\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
              "    }\n    return true;\n}\n", o);
        return;
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    assert(ed != NULL);
    emit_jenc_enum(o, ed);
    fputs("}\n", o);
}

static bool emit_jdec_float(FILE *o, const TypeRef *ty) {
    if (strcmp(ty->name, "f32") != 0 && strcmp(ty->name, "Float64") != 0) { return false; }
    bool is32 = strcmp(ty->name, "f32") == 0;
    fputs("    RainRes_JsonVal_JsonError r = rain_Json_get_node(doc, idx);\n"
          "    if (!r.is_ok) { *eo = r.err; return false; }\n"
          "    double dv = 0.0;\n"
          "    if (r.ok.tag == RainTagG_JsonVal_JNum) dv = r.ok.u.JNum._0;\n"
          "    else if (r.ok.tag == RainTagG_JsonVal_JInt) dv = (double)r.ok.u.JInt._0;\n"
          "    else {\n        rain_drop_JsonVal(&r.ok);\n"
          "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
          "        return false;\n    }\n", o);
    if (is32) {
        fputs("    float fv = (float)dv;\n"
              "    if (!rain_f32_is_finite(fv)) {\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidNumber };\n"
              "        return false;\n    }\n"
              "    *out = rain_f32_canon(fv); return true;\n", o);
    } else {
        fputs("    if (!rain_float_is_finite(dv)) {\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidNumber };\n"
              "        return false;\n    }\n"
              "    *out = rain_float_canon(dv); return true;\n", o);
    }
    return true;
}

static bool emit_jdec_scalar(FILE *o, const TypeRef *ty, const char *ct) {
    if (strcmp(ty->name, "Bool") == 0) {
        fputs("    RainRes_JsonVal_JsonError r = rain_Json_get_node(doc, idx);\n"
              "    if (!r.is_ok) { *eo = r.err; return false; }\n"
              "    if (r.ok.tag != RainTagG_JsonVal_JBool) {\n"
              "        rain_drop_JsonVal(&r.ok);\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
              "        return false;\n    }\n"
              "    *out = r.ok.u.JBool._0; return true;\n", o);
        return true;
    }
    if (strcmp(ty->name, "Bytes") == 0) {
        fputs("    RainRes_JsonVal_JsonError r = rain_Json_get_node(doc, idx);\n"
              "    if (!r.is_ok) { *eo = r.err; return false; }\n"
              "    if (r.ok.tag != RainTagG_JsonVal_JStr) {\n"
              "        rain_drop_JsonVal(&r.ok);\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
              "        return false;\n    }\n"
              "    *out = r.ok.u.JStr._0; return true;\n", o);
        return true;
    }
    if (strcmp(ty->name, "u64") == 0) {
        fputs("    RainRes_u64_JsonError r = rain_Json_node_as_u64(doc, idx);\n"
              "    if (!r.is_ok) { *eo = r.err; return false; }\n"
              "    *out = r.ok; return true;\n", o);
        return true;
    }
    if (is_int_scalar_type(ty)) {
        fputs("    RainRes_JsonVal_JsonError r = rain_Json_get_node(doc, idx);\n"
              "    if (!r.is_ok) { *eo = r.err; return false; }\n"
              "    if (r.ok.tag != RainTagG_JsonVal_JInt) {\n"
              "        rain_drop_JsonVal(&r.ok);\n"
              "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
              "        return false;\n    }\n", o);
        if (strcmp(ty->name, "Int") != 0) {
            rain_i128 lo = 0, hi = 0;
            (void)type_int_bounds128(ty, &lo, &hi);
            fprintf(o, "    if (r.ok.u.JInt._0 < %lldLL || r.ok.u.JInt._0 > %lldLL) {\n"
                       "        *eo = (Rain_JsonError){"
                       " .tag = RainTagG_JsonError_InvalidNumber };\n"
                       "        return false;\n    }\n",
                    (long long)lo, (long long)hi);
        }
        fprintf(o, "    *out = (%s)r.ok.u.JInt._0; return true;\n", ct);
        return true;
    }
    return emit_jdec_float(o, ty);
}

static void emit_jdec_map(FILE *o, const TypeRef *ty) {
    char vm[128], vct[128];
    c_mangle_name(ty->arg1, vm);
    c_type_name(ty->arg1, vct);
    fprintf(o, "    RainRes_Int_JsonError lr = rain_Json_obj_len(doc, idx);\n"
               "    if (!lr.is_ok) { *eo = lr.err; return false; }\n"
               "    RainRes_Map_Bytes_%s_Int mr = rain_map_new_Bytes_%s(lr.ok > 4 ? lr.ok : 4);\n"
               "    if (!mr.is_ok) {\n"
               "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
               "        return false;\n    }\n"
               "    for (int64_t i = 0; i < lr.ok; i++) {\n"
               "        RainRes_JsonEntry_JsonError er = rain_Json_obj_entry_at(doc, idx, i);\n"
               "        if (!er.is_ok) {\n"
               "            rain_drop_Map_Bytes_%s(&mr.ok); *eo = er.err; return false;\n"
               "        }\n"
               "        %s vl; rain_mem_set(&vl, 0, sizeof(vl));\n"
               "        if (!rain_jdec_%s(doc, er.ok.val_idx, &vl, eo)) {\n"
               "            rain_drop_JsonEntry(&er.ok); rain_drop_Map_Bytes_%s(&mr.ok);\n"
               "            return false;\n        }\n"
               "        RainRes_Bool_Int pr = rain_map_put_take_Bytes_%s(&mr.ok, &er.ok.key, vl);\n"
               "        rain_drop_JsonEntry(&er.ok);\n"
               "        if (!pr.is_ok) {\n"
               "            rain_drop_Map_Bytes_%s(&mr.ok);\n"
               "            *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
               "            return false;\n        }\n    }\n"
               "    *out = mr.ok; return true;\n",
            vm, vm, vm, vct, vm, vm, vm, vm);
}

static bool emit_jdec_container(FILE *o, const Program *prog, const TypeRef *ty) {
    if (is_array_type(ty)) {
        char em[128];
        c_mangle_name(ty->arg0, em);
        uint32_t alen = array_type_len(ty);
        bool edrop = type_needs_drop(prog, ty->arg0, 0u);
        fprintf(o, "    RainRes_Int_JsonError lr = rain_Json_arr_len(doc, idx);\n"
                   "    if (!lr.is_ok) { *eo = lr.err; return false; }\n"
                   "    if (lr.ok != %uLL) {\n"
                   "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
                   "        return false;\n    }\n"
                   "    rain_mem_set(out, 0, sizeof(*out));\n"
                   "    for (uint32_t i = 0u; i < %uu; i++) {\n"
                   "        RainRes_Int_JsonError ar = rain_Json_arr_get(doc, idx, (int64_t)i);\n"
                   "        if (!ar.is_ok || !rain_jdec_%s(doc, ar.ok, &out->data[i], eo)) {\n"
                   "            if (!ar.is_ok) *eo = ar.err;\n", alen, alen, em);
        if (edrop) {
            fprintf(o, "            for (uint32_t j = i; j > 0u; j--) "
                       "rain_drop_%s(&out->data[j - 1u]);\n", em);
        }
        fputs("            rain_mem_set(out, 0, sizeof(*out)); return false;\n        }\n    }\n"
              "    return true;\n", o);
        return true;
    }
    if (strcmp(ty->name, "List") == 0) {
        char em[128], ect[128];
        c_mangle_name(ty->arg0, em);
        c_type_name(ty->arg0, ect);
        fprintf(o, "    RainRes_Int_JsonError lr = rain_Json_arr_len(doc, idx);\n"
                   "    if (!lr.is_ok) { *eo = lr.err; return false; }\n"
                   "    RainRes_List_%s_Int xr = rain_list_new_%s(lr.ok > 4 ? lr.ok : 4);\n"
                   "    if (!xr.is_ok) {\n"
                   "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
                   "        return false;\n    }\n"
                   "    for (int64_t i = 0; i < lr.ok; i++) {\n"
                   "        RainRes_Int_JsonError ar = rain_Json_arr_get(doc, idx, i);\n"
                   "        if (!ar.is_ok) {\n"
                   "            rain_drop_List_%s(&xr.ok); *eo = ar.err; return false;\n        }\n"
                   "        %s el; rain_mem_set(&el, 0, sizeof(el));\n"
                   "        if (!rain_jdec_%s(doc, ar.ok, &el, eo)) {\n"
                   "            rain_drop_List_%s(&xr.ok); return false;\n        }\n"
                   "        if (!rain_list_push_%s(&xr.ok, el).is_ok) {\n"
                   "            rain_drop_List_%s(&xr.ok);\n"
                   "            *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
                   "            return false;\n        }\n    }\n"
                   "    *out = xr.ok; return true;\n",
                em, em, em, ect, em, em, em, em);
        return true;
    }
    if (strcmp(ty->name, "Map") == 0) {
        emit_jdec_map(o, ty);
        return true;
    }
    return false;
}

static void emit_jdec_enum_variant(FILE *o, const Program *prog, const char *ename,
                                   const VariantDef *vd) {
    char vt[160], vn[96];
    c_enum_tag_ident(ename, vd->name, vt);
    c_safe_ident(vd->name, vn);
    uint32_t nl = (uint32_t)strlen(vd->name);
    fprintf(o, "    if (kl == %uu && rain_mem_cmp(kp, \"%s\", %uu) == 0) {\n"
               "        rain_drop_JsonEntry(&er.ok); out->tag = %s;\n",
            nl, vd->name, nl, vt);
    if (vd->field_count == 1u) {
        char fm[128];
        c_mangle_name(vd->fields[0], fm);
        fprintf(o, "        return rain_jdec_%s(doc, vi, &out->u.%s._0, eo);\n    }\n", fm, vn);
        return;
    }
    fprintf(o, "        RainRes_Int_JsonError al = rain_Json_arr_len(doc, vi);\n"
               "        if (!al.is_ok) { *eo = al.err; return false; }\n"
               "        if (al.ok != %uLL) {\n"
               "            *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
               "            return false;\n        }\n", vd->field_count);
    for (uint32_t f = 0u; f < vd->field_count; f++) {
        char fm[128];
        c_mangle_name(vd->fields[f], fm);
        fprintf(o, "        {\n            RainRes_Int_JsonError ai = "
                   "rain_Json_arr_get(doc, vi, %uLL);\n"
                   "            if (!ai.is_ok || !rain_jdec_%s(doc, ai.ok,"
                   " &out->u.%s._%u, eo)) {\n"
                   "                if (!ai.is_ok) *eo = ai.err;\n", f, fm, vn, f);
        for (uint32_t j = f; j > 0u; j--) {
            if (!type_needs_drop(prog, vd->fields[j - 1u], 0u)) { continue; }
            char pm[128];
            c_mangle_name(vd->fields[j - 1u], pm);
            fprintf(o, "                rain_drop_%s(&out->u.%s._%u);\n", pm, vn, j - 1u);
        }
        fputs("                rain_mem_set(out, 0, sizeof(*out)); return false;\n"
              "            }\n        }\n", o);
    }
    fputs("        return true;\n    }\n", o);
}

static void emit_jdec_enum(FILE *o, const Program *prog, const EnumDef *ed) {
    fputs("    RainRes_JsonVal_JsonError gv = rain_Json_get_node(doc, idx);\n"
          "    if (!gv.is_ok) { *eo = gv.err; return false; }\n"
          "    rain_mem_set(out, 0, sizeof(*out));\n"
          "    if (gv.ok.tag == RainTagG_JsonVal_JStr) {\n"
          "        uint32_t sl = rain_bytes_raw_len(&gv.ok.u.JStr._0);\n"
          "        const uint8_t *sp = rain_bytes_ptr(&gv.ok.u.JStr._0);\n"
          "        (void)sl; (void)sp;\n", o);
    for (uint32_t k = 0u; k < ed->variant_count; k++) {
        const VariantDef *vd = &ed->variants[k];
        if (vd->field_count != 0u) { continue; }
        char vt[160];
        c_enum_tag_ident(ed->name, vd->name, vt);
        uint32_t nl = (uint32_t)strlen(vd->name);
        fprintf(o, "        if (sl == %uu && rain_mem_cmp(sp, \"%s\", %uu) == 0) {\n"
                   "            rain_drop_JsonVal(&gv.ok); out->tag = %s; return true;\n"
                   "        }\n", nl, vd->name, nl, vt);
    }
    fputs("        rain_drop_JsonVal(&gv.ok);\n"
          "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
          "        return false;\n    }\n"
          "    rain_drop_JsonVal(&gv.ok);\n"
          "    RainRes_Int_JsonError ol = rain_Json_obj_len(doc, idx);\n"
          "    if (!ol.is_ok) { *eo = ol.err; return false; }\n"
          "    if (ol.ok != 1) {\n"
          "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
          "        return false;\n    }\n"
          "    RainRes_JsonEntry_JsonError er = rain_Json_obj_entry_at(doc, idx, 0);\n"
          "    if (!er.is_ok) { *eo = er.err; return false; }\n"
          "    uint32_t kl = rain_bytes_raw_len(&er.ok.key);\n"
          "    const uint8_t *kp = rain_bytes_ptr(&er.ok.key);\n"
          "    int64_t vi = er.ok.val_idx;\n"
          "    (void)kl; (void)kp; (void)vi;\n", o);
    for (uint32_t k = 0u; k < ed->variant_count; k++) {
        if (ed->variants[k].field_count > 0u) {
            emit_jdec_enum_variant(o, prog, ed->name, &ed->variants[k]);
        }
    }
    fputs("    rain_drop_JsonEntry(&er.ok);\n"
          "    *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
          "    return false;\n", o);
}

static void emit_jdec_body(FILE *o, const Program *prog, const TypeRef *ty,
                           const char *mn, const char *ct) {
    fprintf(o, "static bool rain_jdec_%s(const Rain_JsonDoc *doc, int64_t idx, %s *out,"
               " Rain_JsonError *eo) {\n", mn, ct);
    if (emit_jdec_scalar(o, ty, ct) || emit_jdec_container(o, prog, ty)) {
        fputs("}\n", o);
        return;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL) {
        fputs("    RainRes_Int_JsonError ol = rain_Json_obj_len(doc, idx);\n"
              "    if (!ol.is_ok) { *eo = ol.err; return false; }\n"
              "    rain_mem_set(out, 0, sizeof(*out));\n", o);
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            char fm[128], fn[96];
            c_mangle_name(sd->fields[f].type_ref, fm);
            c_safe_ident(sd->fields[f].name, fn);
            uint32_t nl = (uint32_t)strlen(sd->fields[f].name);
            fprintf(o, "    {\n        Rain_Slice ks = { (const uint8_t *)\"%s\", %uu };\n"
                       "        RainRes_Int_JsonError fi = rain_Json_obj_get_slice(doc, idx, ks);\n"
                       "        if (!fi.is_ok || !rain_jdec_%s(doc, fi.ok, &out->%s, eo)) {\n"
                       "            if (!fi.is_ok) *eo = fi.err;\n",
                    sd->fields[f].name, nl, fm, fn);
            for (uint32_t j = f; j > 0u; j--) {
                if (!type_needs_drop(prog, sd->fields[j - 1u].type_ref, 0u)) { continue; }
                char pm[128], pn[96];
                c_mangle_name(sd->fields[j - 1u].type_ref, pm);
                c_safe_ident(sd->fields[j - 1u].name, pn);
                fprintf(o, "            rain_drop_%s(&out->%s);\n", pm, pn);
            }
            fputs("            rain_mem_set(out, 0, sizeof(*out));\n"
                  "            return false;\n        }\n    }\n", o);
        }
        fputs("    return true;\n}\n", o);
        return;
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    assert(ed != NULL);
    emit_jdec_enum(o, prog, ed);
    fputs("}\n", o);
}

static void emit_json_root_wrappers(FILE *o, const JsonEmitList *jl) {
    for (uint32_t i = 0u; i < jl->count; i++) {
        const char *mn = jl->mangles[i];
        char ct[128];
        c_type_name(jl->types[i], ct);
        if (jl->want_to[i]) {
            fprintf(o, "static RainRes_Bytes_JsonError rain_json_to_%s(const %s *v) {\n"
                       "    RainRes_ByteBuf_Int br = rain_buf_new(64);\n"
                       "    if (!br.is_ok) return (RainRes_Bytes_JsonError){ .is_ok = false,"
                       " .err = { .tag = RainTagG_JsonError_Oom } };\n"
                       "    Rain_JsonError eo = { .tag = RainTagG_JsonError_Oom };\n"
                       "    if (!rain_jenc_%s(v, &br.ok, &eo)) {\n"
                       "        rain_buf_free(br.ok);\n"
                       "        return (RainRes_Bytes_JsonError){ .is_ok = false, .err = eo };\n"
                       "    }\n"
                       "    Rain_Slice sl = { .ptr = br.ok.data, .len = br.ok.len };\n"
                       "    RainRes_Bytes_Int sr = rain_bytes_from_slice(sl);\n"
                       "    rain_buf_free(br.ok);\n"
                       "    if (!sr.is_ok) return (RainRes_Bytes_JsonError){ .is_ok = false,"
                       " .err = { .tag = RainTagG_JsonError_Oom } };\n"
                       "    return (RainRes_Bytes_JsonError){ .is_ok = true, .ok = sr.ok };\n}\n",
                    mn, ct, mn);
        }
        if (jl->want_from[i]) {
            fprintf(o, "static RainRes_%s_JsonError rain_json_from_%s(Rain_Slice s) {\n"
                       "    RainRes_JsonDoc_JsonError pr = rain_Json_parse(s);\n"
                       "    if (!pr.is_ok) return (RainRes_%s_JsonError)"
                       "{ .is_ok = false, .err = pr.err };\n"
                       "    RainRes_Bool_JsonError dr = rain_Json_has_duplicate_keys(&pr.ok);\n"
                       "    if (!dr.is_ok) {\n"
                       "        rain_Json_free_doc(pr.ok);\n"
                       "        return (RainRes_%s_JsonError){ .is_ok = false, .err = dr.err };\n"
                       "    }\n"
                       "    if (dr.ok) {\n"
                       "        rain_Json_free_doc(pr.ok);\n"
                       "        return (RainRes_%s_JsonError){ .is_ok = false,"
                       " .err = { .tag = RainTagG_JsonError_InvalidSyntax } };\n    }\n"
                       "    int64_t root = rain_Json_root_idx(&pr.ok);\n"
                       "    %s val; rain_mem_set(&val, 0, sizeof(val));\n"
                       "    Rain_JsonError eo = { .tag = RainTagG_JsonError_InvalidType };\n"
                       "    bool ok = rain_jdec_%s(&pr.ok, root, &val, &eo);\n"
                       "    rain_Json_free_doc(pr.ok);\n"
                       "    if (!ok) return (RainRes_%s_JsonError){ .is_ok = false, .err = eo };\n"
                       "    return (RainRes_%s_JsonError){ .is_ok = true, .ok = val };\n}\n",
                    mn, mn, mn, mn, mn, ct, mn, mn, mn);
        }
    }
}

void emit_all_json_derive_ops(RainArena *arena, FILE *o, const Program *prog) {
    assert(arena != NULL);
    assert(o != NULL);
    assert(prog != NULL);
    RainArena sc = arena_carve_top(arena, 2u * 1024u * 1024u);
    JsonEmitList jl;
    memset(&jl, 0, sizeof(jl));
    jl.arena = &sc;
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_extern && prog->fns[i].type_param_count == 0u &&
            !prog->fns[i].is_derived) {
            jlist_scan_block(&jl, prog, prog->fns[i].body, prog->fns[i].body_count);
        }
    }
    for (uint32_t t = 0u; t < prog->test_count; t++) {
        jlist_scan_block(&jl, prog, prog->tests[t].body, prog->tests[t].body_count);
    }
    if (jl.count > 0u) {
        for (uint32_t i = 0u; i < jl.count; i++) {
            char ct[128];
            c_type_name(jl.types[i], ct);
            fprintf(o, "static bool rain_jenc_%s(const %s *v, Rain_ByteBuf *out,"
                       " Rain_JsonError *eo) __attribute__((unused));\n"
                       "static bool rain_jdec_%s(const Rain_JsonDoc *doc, int64_t idx,"
                       " %s *out, Rain_JsonError *eo) __attribute__((unused));\n",
                    jl.mangles[i], ct, jl.mangles[i], ct);
        }
        for (uint32_t i = 0u; i < jl.count; i++) {
            char ct[128];
            c_type_name(jl.types[i], ct);
            emit_jenc_body(o, prog, jl.types[i], jl.mangles[i], ct);
            emit_jdec_body(o, prog, jl.types[i], jl.mangles[i], ct);
        }
        emit_json_root_wrappers(o, &jl);
        fputc('\n', o);
    }
    arena_release_top(arena, &sc);
}
