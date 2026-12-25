#include "rainc.h"
#include <stdio.h>
#include <string.h>

enum { JFLAG_TO = 1u, JFLAG_FROM = 2u, JFLAG_TO_BUF = 4u };

typedef struct {
    RainArena *arena;
    const TypeRef **types;
    char (*mangles)[128];
    uint8_t *flags;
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
                               uint8_t flg, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    char m[128];
    c_mangle_name(ty, m);
    int32_t idx = jlist_find(jl, m);
    if (idx >= 0) { jl->flags[idx] |= flg; return; }
    if (jl->count >= jl->cap) {
        uint32_t next_cap = jl->cap == 0u ? 32u : jl->cap * 2u;
        if (next_cap > RAIN_TABLE_HARD_MAX) { return; }
        const TypeRef **nt = (const TypeRef **)arena_alloc(
            jl->arena, sizeof(const TypeRef *) * (size_t)next_cap);
        char (*nm)[128] = (char (*)[128])arena_alloc(jl->arena, 128u * (size_t)next_cap);
        uint8_t *nf = (uint8_t *)arena_alloc(jl->arena, sizeof(uint8_t) * (size_t)next_cap);
        if (jl->count > 0u) {
            memcpy(nt, jl->types, sizeof(const TypeRef *) * (size_t)jl->count);
            memcpy(nm, jl->mangles, 128u * (size_t)jl->count);
            memcpy(nf, jl->flags, sizeof(uint8_t) * (size_t)jl->count);
        }
        jl->types = nt;
        jl->mangles = nm;
        jl->flags = nf;
        jl->cap = next_cap;
    }
    uint32_t slot = jl->count++;
    jl->types[slot] = ty;
    snprintf(jl->mangles[slot], 128u, "%s", m);
    jl->flags[slot] = flg;
    if (is_array_type(ty) || strcmp(ty->name, "List") == 0) {
        jlist_collect_type(jl, prog, ty->arg0, 0u, depth + 1u);
    } else if (strcmp(ty->name, "Map") == 0) {
        jlist_collect_type(jl, prog, ty->arg1, 0u, depth + 1u);
    } else {
        const StructDef *sd = find_struct_def(prog, ty->name);
        if (sd != NULL) {
            for (uint32_t f = 0u; f < sd->field_count; f++) {
                jlist_collect_type(jl, prog, sd->fields[f].type_ref, 0u, depth + 1u);
            }
        }
        const EnumDef *ed = find_enum_def(prog, ty->name);
        if (ed != NULL) {
            for (uint32_t v = 0u; v < ed->variant_count; v++) {
                for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                    jlist_collect_type(jl, prog, ed->variants[v].fields[f], 0u, depth + 1u);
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
            jlist_collect_type(jl, prog, e->u.call.args[0].expr->resolved_type, JFLAG_TO, 0u);
        } else if (e->u.call.callee_mod[0] == '\0' && strcmp(c, "__json_to_buf") == 0 &&
                   e->u.call.arg_count == 2u) {
            jlist_collect_type(jl, prog, e->u.call.args[0].expr->resolved_type, JFLAG_TO_BUF, 0u);
        } else if (e->u.call.callee_mod[0] == '\0' && strcmp(c, "__json_from") == 0 &&
                   e->u.call.arg_count == 2u) {
            jlist_collect_type(jl, prog, e->u.call.args[0].expr->type_arg_ref, JFLAG_FROM, 0u);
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

static void emit_je_mapper(FILE *o) {
    fputs("static inline Rain_JsonError rain_je_from_u32(uint32_t e) {\n"
          "    switch (e) {\n"
          "        case RAIN_JERR_EOF:\n"
          "            return (Rain_JsonError){ .tag = RainTagG_JsonError_UnexpectedEof };\n"
          "        case RAIN_JERR_SYNTAX:\n"
          "            return (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidSyntax };\n"
          "        case RAIN_JERR_UNICODE:\n"
          "            return (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidUnicode };\n"
          "        case RAIN_JERR_NUMBER:\n"
          "            return (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidNumber };\n"
          "        case RAIN_JERR_DEPTH:\n"
          "            return (Rain_JsonError){ .tag = RainTagG_JsonError_DepthLimit };\n"
          "        case RAIN_JERR_NOT_FOUND:\n"
          "            return (Rain_JsonError){ .tag = RainTagG_JsonError_NotFound };\n"
          "        case RAIN_JERR_BOUNDS:\n"
          "            return (Rain_JsonError){ .tag = RainTagG_JsonError_OutOfBounds };\n"
          "        case RAIN_JERR_TYPE:\n"
          "            return (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
          "        default:\n"
          "            return (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
          "    }\n}\n", o);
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
        fputs("    uint32_t je = rain_jenc_write_bytes(out, v);\n"
              "    if (je != RAIN_JERR_OK) { *eo = rain_je_from_u32(je); return false; }\n"
              "    return true;\n", o);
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
          "    if (v->len > 0u && v->entries) {\n"
          "        if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"json_map_sort\")) {\n"
          "            *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
          "        }\n"
          "        uint32_t *ix = (uint32_t *)rain_rt_malloc((size_t)v->len * sizeof(uint32_t));\n"
          "        if (!ix) {\n"
          "            *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
          "        }\n"
          "        uint32_t cnt = v->len;\n"
          "        for (uint32_t i = 0u; i < cnt; i++) ix[i] = i;\n"
          "        for (uint32_t g = cnt / 2u; g > 0u; g /= 2u) {\n"
          "            for (uint32_t i = g; i < cnt; i++) {\n"
          "                uint32_t t = ix[i], j = i;\n"
          "                while (j >= g && rain___trait_Ord_Bytes_cmp(\n"
          "                       &v->entries[t].key, &v->entries[ix[j - g]].key) < 0) {\n"
          "                    ix[j] = ix[j - g]; j -= g;\n                }\n"
          "                ix[j] = t;\n            }\n        }\n", o);
    fprintf(o, "        for (uint32_t k = 0u; k < cnt; k++) {\n"
               "            if (k > 0u && !rain_buf_push_byte(out, 44).is_ok) {\n"
               "                rain_rt_free(ix);\n"
               "                *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
               "                return false;\n            }\n"
               "            uint32_t je = rain_jenc_write_bytes(out, &v->entries[ix[k]].key);\n"
               "            if (je != RAIN_JERR_OK) {\n"
               "                rain_rt_free(ix); *eo = rain_je_from_u32(je); return false;\n"
               "            }\n"
               "            if (!rain_buf_push_byte(out, 58).is_ok) {\n"
               "                rain_rt_free(ix);\n"
               "                *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
               "                return false;\n            }\n"
               "            if (!rain_jenc_%s(&v->entries[ix[k]].val, out, eo)) {\n"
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
                   "        return false;\n    }\n    return true;\n",
                em, is_arr ? "data" : "items");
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
        if (sd->field_count == 0u) {
            fputs("    if (!rain_buf_append_raw(out, (const uint8_t *)\"{}\", 2u).is_ok) {\n"
                  "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom }; return false;\n"
                  "    }\n    return true;\n}\n", o);
            return;
        }
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            char fm[128], fn[96], hdr[128];
            c_mangle_name(sd->fields[f].type_ref, fm);
            c_safe_ident(sd->fields[f].name, fn);
            (void)snprintf(hdr, sizeof(hdr), "%s\\\"%s\\\":", f > 0u ? "," : "{",
                           sd->fields[f].name);
            uint32_t raw_len = (uint32_t)strlen(sd->fields[f].name) + 4u;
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

static bool emit_jdec_scalar(FILE *o, const TypeRef *ty, const char *ct) {
    if (strcmp(ty->name, "Bool") == 0) {
        fputs("    uint32_t je = 0u;\n"
              "    if (!rain_jcur_read_bool(c, out, &je)) {\n"
              "        *eo = rain_je_from_u32(je); return false;\n    }\n    return true;\n", o);
        return true;
    }
    if (strcmp(ty->name, "Bytes") == 0) {
        fputs("    uint32_t je = 0u;\n"
              "    if (!rain_jcur_read_bytes(c, out, &je)) {\n"
              "        *eo = rain_je_from_u32(je); return false;\n    }\n    return true;\n", o);
        return true;
    }
    if (strcmp(ty->name, "u64") == 0) {
        fputs("    uint32_t je = 0u;\n"
              "    if (!rain_jcur_read_u64(c, out, &je)) {\n"
              "        *eo = rain_je_from_u32(je); return false;\n    }\n    return true;\n", o);
        return true;
    }
    if (is_int_scalar_type(ty)) {
        fputs("    uint32_t je = 0u; int64_t iv = 0;\n"
              "    if (!rain_jcur_read_i64(c, &iv, &je)) {\n"
              "        *eo = rain_je_from_u32(je); return false;\n    }\n", o);
        if (strcmp(ty->name, "Int") != 0) {
            rain_i128 lo = 0, hi = 0;
            (void)type_int_bounds128(ty, &lo, &hi);
            fprintf(o, "    if (iv < %lldLL || iv > %lldLL) {\n"
                       "        *eo = (Rain_JsonError){"
                       " .tag = RainTagG_JsonError_InvalidNumber };\n"
                       "        return false;\n    }\n", (long long)lo, (long long)hi);
        }
        fprintf(o, "    *out = (%s)iv; return true;\n", ct);
        return true;
    }
    if (strcmp(ty->name, "f32") == 0 || strcmp(ty->name, "Float64") == 0) {
        const char *fn = strcmp(ty->name, "f32") == 0 ? "rain_jcur_read_f32" : "rain_jcur_read_f64";
        fprintf(o, "    uint32_t je = 0u;\n"
                   "    if (!%s(c, out, &je)) {\n"
                   "        *eo = rain_je_from_u32(je); return false;\n    }\n    return true;\n",
                fn);
        return true;
    }
    return false;
}

static void emit_jdec_map(FILE *o, const TypeRef *ty) {
    char vm[128], vct[128];
    c_mangle_name(ty->arg1, vm);
    c_type_name(ty->arg1, vct);
    fprintf(o, "    uint32_t je = 0u;\n"
               "    if (!rain_jcur_open(c, (uint8_t)'{', &je)) {\n"
               "        *eo = rain_je_from_u32(je); return false;\n    }\n"
               "    RainRes_Map_Bytes_%s_Int mr = rain_map_new_Bytes_%s(4);\n"
               "    if (!mr.is_ok) {\n"
               "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
               "        return false;\n    }\n"
               "    bool first = true;\n"
               "    for (;;) {\n"
               "        int32_t st = rain_jcur_next_elem(c, (uint8_t)'}', first, &je);\n"
               "        if (st < 0) {\n"
               "            rain_drop_Map_Bytes_%s(&mr.ok); *eo = rain_je_from_u32(je);\n"
               "            return false;\n        }\n"
               "        if (st == 0) break;\n        first = false;\n"
               "        Rain_Bytes kb;\n"
               "        if (!rain_jcur_read_obj_key_bytes(c, &kb, &je)) {\n"
               "            rain_drop_Map_Bytes_%s(&mr.ok); *eo = rain_je_from_u32(je);\n"
               "            return false;\n        }\n"
               "        if (!rain_jcur_expect(c, (uint8_t)':', &je)) {\n"
               "            rain_drop_Bytes(&kb); rain_drop_Map_Bytes_%s(&mr.ok);\n"
               "            *eo = rain_je_from_u32(je); return false;\n        }\n"
               "        %s vl; rain_mem_set(&vl, 0, sizeof(vl));\n"
               "        if (!rain_jdec_%s(c, &vl, eo)) {\n"
               "            rain_drop_Bytes(&kb); rain_drop_Map_Bytes_%s(&mr.ok);\n"
               "            return false;\n        }\n"
               "        RainRes_Bool_Int pr = rain_map_put_take_Bytes_%s(&mr.ok, &kb, vl);\n"
               "        rain_drop_Bytes(&kb);\n"
               "        if (!pr.is_ok || !pr.ok) {\n"
               "            rain_drop_Map_Bytes_%s(&mr.ok);\n"
               "            *eo = (Rain_JsonError){ .tag = !pr.is_ok ? RainTagG_JsonError_Oom :\n"
               "                RainTagG_JsonError_InvalidSyntax };\n"
               "            return false;\n        }\n    }\n"
               "    *out = mr.ok; return true;\n",
            vm, vm, vm, vm, vm, vct, vm, vm, vm, vm);
}

static void emit_jdec_array(FILE *o, const Program *prog, const TypeRef *ty) {
    char em[128];
    c_mangle_name(ty->arg0, em);
    uint32_t alen = array_type_len(ty);
    bool edrop = type_needs_drop(prog, ty->arg0, 0u);
    fprintf(o, "    uint32_t je = 0u;\n"
               "    if (!rain_jcur_open(c, (uint8_t)'[', &je)) {\n"
               "        *eo = rain_je_from_u32(je); return false;\n    }\n"
               "    rain_mem_set(out, 0, sizeof(*out));\n"
               "    uint32_t i = 0u; bool first = true;\n"
               "    for (;;) {\n"
               "        int32_t st = rain_jcur_next_elem(c, (uint8_t)']', first, &je);\n"
               "        if (st < 0) { *eo = rain_je_from_u32(je); goto fail; }\n"
               "        if (st == 0) break;\n        first = false;\n"
               "        if (i >= %uu) {\n"
               "            *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
               "            goto fail;\n        }\n"
               "        if (!rain_jdec_%s(c, &out->data[i], eo)) goto fail;\n"
               "        i += 1u;\n    }\n"
               "    if (i != %uu) {\n"
               "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
               "        goto fail;\n    }\n    return true;\nfail:\n", alen, em, alen);
    if (edrop) {
        fprintf(o, "    for (uint32_t j = i; j > 0u; j--) rain_drop_%s(&out->data[j - 1u]);\n", em);
    }
    fputs("    rain_mem_set(out, 0, sizeof(*out)); return false;\n", o);
}

static void emit_jdec_list(FILE *o, const TypeRef *ty) {
    char em[128];
    c_mangle_name(ty->arg0, em);
    fprintf(o, "    uint32_t je = 0u;\n"
               "    if (!rain_jcur_open(c, (uint8_t)'[', &je)) {\n"
               "        *eo = rain_je_from_u32(je); return false;\n    }\n"
               "    Rain_List_%s xs; rain_mem_set(&xs, 0, sizeof(xs));\n"
               "    bool first = true;\n"
               "    for (;;) {\n"
               "        int32_t st = rain_jcur_next_elem(c, (uint8_t)']', first, &je);\n"
               "        if (st < 0) {\n"
               "            rain_drop_List_%s(&xs); *eo = rain_je_from_u32(je); return false;\n"
               "        }\n        if (st == 0) break;\n        first = false;\n"
               "        if (xs.len >= xs.cap && !rain_list_grow_%s(&xs)) {\n"
               "            rain_drop_List_%s(&xs);\n"
               "            *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_Oom };\n"
               "            return false;\n        }\n"
               "        if (!rain_jdec_%s(c, &xs.items[xs.len], eo)) {\n"
               "            rain_drop_List_%s(&xs); return false;\n        }\n"
               "        xs.len += 1u;\n    }\n"
               "    *out = xs; return true;\n",
            em, em, em, em, em, em);
}

static bool emit_jdec_container(FILE *o, const Program *prog, const TypeRef *ty) {
    if (is_array_type(ty)) { emit_jdec_array(o, prog, ty); return true; }
    if (strcmp(ty->name, "List") == 0) { emit_jdec_list(o, ty); return true; }
    if (strcmp(ty->name, "Map") == 0) { emit_jdec_map(o, ty); return true; }
    return false;
}

static void emit_jdec_enum_tuple(FILE *o, const Program *prog, const VariantDef *vd,
                                 const char *vn) {
    fputs("        if (!rain_jcur_open(c, (uint8_t)'[', &je)) {\n"
          "            *eo = rain_je_from_u32(je); return false;\n        }\n", o);
    for (uint32_t f = 0u; f < vd->field_count; f++) {
        char fm[128];
        c_mangle_name(vd->fields[f], fm);
        fprintf(o, "        {\n"
                   "            int32_t as = rain_jcur_next_elem(c, (uint8_t)']', %s, &je);\n"
                   "            if (as <= 0 || !rain_jdec_%s(c, &out->u.%s._%u, eo)) {\n"
                   "                if (as < 0) *eo = rain_je_from_u32(je);\n"
                   "                else if (as == 0) *eo = (Rain_JsonError)"
                   "{ .tag = RainTagG_JsonError_InvalidType };\n",
                f == 0u ? "true" : "false", fm, vn, f);
        for (uint32_t j = f; j > 0u; j--) {
            if (!type_needs_drop(prog, vd->fields[j - 1u], 0u)) { continue; }
            char pm[128];
            c_mangle_name(vd->fields[j - 1u], pm);
            fprintf(o, "                rain_drop_%s(&out->u.%s._%u);\n", pm, vn, j - 1u);
        }
        fputs("                rain_mem_set(out, 0, sizeof(*out)); return false;\n"
              "            }\n        }\n", o);
    }
    fputs("        int32_t ae = rain_jcur_next_elem(c, (uint8_t)']', false, &je);\n"
          "        if (ae != 0) {\n"
          "            *eo = ae < 0 ? rain_je_from_u32(je) : (Rain_JsonError)"
          "{ .tag = RainTagG_JsonError_InvalidType };\n", o);
    for (uint32_t j = vd->field_count; j > 0u; j--) {
        if (!type_needs_drop(prog, vd->fields[j - 1u], 0u)) { continue; }
        char pm[128];
        c_mangle_name(vd->fields[j - 1u], pm);
        fprintf(o, "            rain_drop_%s(&out->u.%s._%u);\n", pm, vn, j - 1u);
    }
    fputs("            rain_mem_set(out, 0, sizeof(*out)); return false;\n        }\n", o);
}

static void emit_jdec_enum_variant(FILE *o, const Program *prog, const char *ename,
                                   const VariantDef *vd) {
    char vt[160], vn[96];
    c_enum_tag_ident(ename, vd->name, vt);
    c_safe_ident(vd->name, vn);
    uint32_t nl = (uint32_t)strlen(vd->name);
    fprintf(o, "    if (rk.len == %uu && rain_mem_cmp(rk.ptr, \"%s\", %uu) == 0) {\n"
               "        if (is_esc) rain_drop_Bytes(&ek);\n        out->tag = %s;\n",
            nl, vd->name, nl, vt);
    if (vd->field_count == 1u) {
        char fm[128];
        c_mangle_name(vd->fields[0], fm);
        fprintf(o, "        if (!rain_jdec_%s(c, &out->u.%s._0, eo)) {\n"
                   "            rain_mem_set(out, 0, sizeof(*out)); return false;\n        }\n",
                fm, vn);
    } else {
        emit_jdec_enum_tuple(o, prog, vd, vn);
    }
    fputs("        int32_t oe = rain_jcur_next_elem(c, (uint8_t)'}', false, &je);\n"
          "        if (oe == 0) return true;\n"
          "        *eo = oe < 0 ? rain_je_from_u32(je) : (Rain_JsonError)"
          "{ .tag = RainTagG_JsonError_InvalidType };\n", o);
    for (uint32_t j = vd->field_count; j > 0u; j--) {
        if (!type_needs_drop(prog, vd->fields[j - 1u], 0u)) { continue; }
        char pm[128];
        c_mangle_name(vd->fields[j - 1u], pm);
        fprintf(o, "        rain_drop_%s(&out->u.%s._%u);\n", pm, vn, j - 1u);
    }
    fputs("        rain_mem_set(out, 0, sizeof(*out)); return false;\n    }\n", o);
}

static void emit_jdec_enum(FILE *o, const Program *prog, const EnumDef *ed) {
    fputs("    uint32_t je = 0u;\n    rain_jcur_skip_ws(c);\n"
          "    if (c->pos >= c->len) {\n"
          "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_UnexpectedEof };\n"
          "        return false;\n    }\n"
          "    rain_mem_set(out, 0, sizeof(*out));\n"
          "    uint8_t ch = c->p[c->pos];\n"
          "    if (ch == (uint8_t)'\"') {\n"
          "        Rain_Slice rk = { NULL, 0u }; Rain_Bytes ek; bool is_esc = false;\n"
          "        if (!rain_jcur_read_key(c, &rk, &ek, &is_esc, &je)) {\n"
          "            *eo = rain_je_from_u32(je); return false;\n        }\n", o);
    for (uint32_t k = 0u; k < ed->variant_count; k++) {
        const VariantDef *vd = &ed->variants[k];
        if (vd->field_count != 0u) { continue; }
        char vt[160];
        c_enum_tag_ident(ed->name, vd->name, vt);
        uint32_t nl = (uint32_t)strlen(vd->name);
        fprintf(o, "        if (rk.len == %uu && rain_mem_cmp(rk.ptr, \"%s\", %uu) == 0) {\n"
                   "            if (is_esc) rain_drop_Bytes(&ek);\n"
                   "            out->tag = %s; return true;\n        }\n",
                nl, vd->name, nl, vt);
    }
    fputs("        if (is_esc) rain_drop_Bytes(&ek);\n"
          "        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
          "        return false;\n    }\n"
          "    if (ch != (uint8_t)'{') {\n"
          "        *eo = rain_je_from_u32(rain_jcur_is_val_start(ch) ?\n"
          "            RAIN_JERR_TYPE : RAIN_JERR_SYNTAX);\n        return false;\n    }\n"
          "    if (!rain_jcur_open(c, (uint8_t)'{', &je)) {\n"
          "        *eo = rain_je_from_u32(je); return false;\n    }\n"
          "    int32_t st = rain_jcur_next_elem(c, (uint8_t)'}', true, &je);\n"
          "    if (st <= 0) {\n"
          "        *eo = st < 0 ? rain_je_from_u32(je) : (Rain_JsonError)"
          "{ .tag = RainTagG_JsonError_InvalidType };\n        return false;\n    }\n"
          "    Rain_Slice rk = { NULL, 0u }; Rain_Bytes ek; bool is_esc = false;\n"
          "    if (!rain_jcur_read_obj_key(c, &rk, &ek, &is_esc, &je)) {\n"
          "        *eo = rain_je_from_u32(je); return false;\n    }\n"
          "    if (!rain_jcur_expect(c, (uint8_t)':', &je)) {\n"
          "        if (is_esc) rain_drop_Bytes(&ek);\n"
          "        *eo = rain_je_from_u32(je); return false;\n    }\n", o);
    for (uint32_t k = 0u; k < ed->variant_count; k++) {
        if (ed->variants[k].field_count > 0u) {
            emit_jdec_enum_variant(o, prog, ed->name, &ed->variants[k]);
        }
    }
    fputs("    if (is_esc) rain_drop_Bytes(&ek);\n"
          "    *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidType };\n"
          "    return false;\n", o);
}

static void emit_jdec_struct_fields(FILE *o, const StructDef *sd) {
    bool use_mask = sd->field_count <= 64u;
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        char fm[128], fn[96];
        c_mangle_name(sd->fields[f].type_ref, fm);
        c_safe_ident(sd->fields[f].name, fn);
        uint32_t nl = (uint32_t)strlen(sd->fields[f].name);
        fprintf(o, "        %sif (rk.len == %uu && rain_mem_cmp(rk.ptr, \"%s\", %uu) == 0) {\n"
                   "            if (is_esc) rain_drop_Bytes(&ek);\n",
                f > 0u ? "else " : "", nl, sd->fields[f].name, nl);
        if (use_mask) {
            fprintf(o, "            if ((seen & (1ull << %uu)) != 0ull) {\n", f);
        } else {
            fprintf(o, "            if (seen[%uu]) {\n", f);
        }
        fputs("                *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_InvalidSyntax };\n"
              "                goto fail;\n            }\n", o);
        fprintf(o, "            if (!rain_jdec_%s(c, &out->%s, eo)) goto fail;\n", fm, fn);
        if (use_mask) {
            fprintf(o, "            seen |= (1ull << %uu);\n        }\n", f);
        } else {
            fprintf(o, "            seen[%uu] = true; seen_cnt += 1u;\n        }\n", f);
        }
    }
    fprintf(o, "        %s{\n"
               "            if (!has_uks) { rain_jkset_init(&uks); has_uks = true; }\n"
               "            if (!rain_jkset_insert(&uks, rk, ek, is_esc, &je) ||\n"
               "                !rain_jcur_skip_value(c, &je)) {\n"
               "                *eo = rain_je_from_u32(je); goto fail;\n            }\n        }\n",
            sd->field_count > 0u ? "else " : "");
}

static void emit_jdec_struct_fast(FILE *o, const StructDef *sd) {
    if (sd->field_count == 0u || sd->field_count > 32u) { return; }
    fputs("    do {\n", o);
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        char fm[128], fn[96], lit[128];
        c_mangle_name(sd->fields[f].type_ref, fm);
        c_safe_ident(sd->fields[f].name, fn);
        (void)snprintf(lit, sizeof(lit), "%s\\\"%s\\\":", f > 0u ? "," : "",
                       sd->fields[f].name);
        uint32_t ll = (uint32_t)strlen(sd->fields[f].name) + (f > 0u ? 4u : 3u);
        fprintf(o, "        if (c->pos + %uu > c->len ||\n"
                   "            rain_mem_cmp(c->p + c->pos, \"%s\", %uu) != 0) break;\n"
                   "        c->pos += %uu;\n"
                   "        if (!rain_jdec_%s(c, &out->%s, eo)) goto fail;\n"
                   "        seen |= (1ull << %uu);%s\n",
                ll, lit, ll, ll, fm, fn, f, f == 0u ? " first = false;" : "");
    }
    fputs("        if (c->pos < c->len && c->p[c->pos] == (uint8_t)'}') {\n"
          "            c->pos += 1u; c->depth -= 1u; return true;\n        }\n"
          "    } while (0);\n", o);
}

static void emit_jdec_struct(FILE *o, const Program *prog, const StructDef *sd) {
    bool use_mask = sd->field_count <= 64u;
    fputs("    uint32_t je = 0u;\n"
          "    if (!rain_jcur_open(c, (uint8_t)'{', &je)) {\n"
          "        *eo = rain_je_from_u32(je); return false;\n    }\n"
          "    rain_mem_set(out, 0, sizeof(*out));\n"
          "    RainJsonKeySet uks; bool has_uks = false;\n", o);
    if (sd->field_count > 0u && use_mask) {
        fputs("    uint64_t seen = 0ull;\n", o);
    } else if (sd->field_count > 64u) {
        fprintf(o, "    bool seen[%uu]; rain_mem_set(seen, 0, sizeof(seen));\n"
                   "    uint32_t seen_cnt = 0u;\n", sd->field_count);
    }
    fputs("    bool first = true;\n", o);
    emit_jdec_struct_fast(o, sd);
    fputs("    for (;;) {\n"
          "        int32_t st = rain_jcur_next_elem(c, (uint8_t)'}', first, &je);\n"
          "        if (st < 0) { *eo = rain_je_from_u32(je); goto fail; }\n"
          "        if (st == 0) break;\n        first = false;\n"
          "        Rain_Slice rk = { NULL, 0u }; Rain_Bytes ek; bool is_esc = false;\n"
          "        if (!rain_jcur_read_obj_key(c, &rk, &ek, &is_esc, &je)) {\n"
          "            *eo = rain_je_from_u32(je); goto fail;\n        }\n"
          "        if (!rain_jcur_expect(c, (uint8_t)':', &je)) {\n"
          "            if (is_esc) rain_drop_Bytes(&ek);\n"
          "            *eo = rain_je_from_u32(je); goto fail;\n        }\n", o);
    emit_jdec_struct_fields(o, sd);
    fputs("    }\n", o);
    if (sd->field_count > 0u && sd->field_count < 64u) {
        fprintf(o, "    if (seen != ((1ull << %uu) - 1ull)) {\n", sd->field_count);
    } else if (sd->field_count == 64u) {
        fputs("    if (seen != ~0ull) {\n", o);
    } else if (sd->field_count > 64u) {
        fprintf(o, "    if (seen_cnt != %uu) {\n", sd->field_count);
    }
    if (sd->field_count > 0u) {
        fputs("        *eo = (Rain_JsonError){ .tag = RainTagG_JsonError_NotFound };\n"
              "        goto fail;\n    }\n", o);
    }
    fputs("    if (has_uks) rain_jkset_free(&uks);\n    return true;\nfail:\n"
          "    if (has_uks) rain_jkset_free(&uks);\n", o);
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        if (!type_needs_drop(prog, sd->fields[f].type_ref, 0u)) { continue; }
        char pm[128], pn[96];
        c_mangle_name(sd->fields[f].type_ref, pm);
        c_safe_ident(sd->fields[f].name, pn);
        if (use_mask) {
            fprintf(o, "    if ((seen & (1ull << %uu)) != 0ull) rain_drop_%s(&out->%s);\n",
                    f, pm, pn);
        } else {
            fprintf(o, "    if (seen[%uu]) rain_drop_%s(&out->%s);\n", f, pm, pn);
        }
    }
    fputs("    rain_mem_set(out, 0, sizeof(*out));\n    return false;\n", o);
}

static void emit_jdec_body(FILE *o, const Program *prog, const TypeRef *ty,
                           const char *mn, const char *ct) {
    fprintf(o, "static bool rain_jdec_%s(RainJsonCur *c, %s *out, Rain_JsonError *eo) {\n",
            mn, ct);
    if (emit_jdec_scalar(o, ty, ct) || emit_jdec_container(o, prog, ty)) {
        fputs("}\n", o);
        return;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL) {
        emit_jdec_struct(o, prog, sd);
        fputs("}\n", o);
        return;
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    assert(ed != NULL);
    emit_jdec_enum(o, prog, ed);
    fputs("}\n", o);
}

static void emit_json_root_wrappers(FILE *o, const Program *prog, const JsonEmitList *jl) {
    for (uint32_t i = 0u; i < jl->count; i++) {
        const char *mn = jl->mangles[i];
        char ct[128];
        c_type_name(jl->types[i], ct);
        if ((jl->flags[i] & JFLAG_TO) != 0u) {
            fprintf(o, "static RainRes_Bytes_JsonError rain_json_to_%s(const %s *v) {\n"
                       "    RainRes_ByteBuf_Int br = rain_buf_new(256);\n"
                       "    if (!br.is_ok) return (RainRes_Bytes_JsonError){ .is_ok = false,"
                       " .err = { .tag = RainTagG_JsonError_Oom } };\n"
                       "    Rain_JsonError eo = { .tag = RainTagG_JsonError_Oom };\n"
                       "    if (!rain_jenc_%s(v, &br.ok, &eo)) {\n"
                       "        rain_buf_free(br.ok);\n"
                       "        return (RainRes_Bytes_JsonError){ .is_ok = false, .err = eo };\n"
                       "    }\n"
                       "    Rain_Bytes out;\n"
                       "    if (!rain_buf_into_bytes(&br.ok, &out)) {\n"
                       "        return (RainRes_Bytes_JsonError){ .is_ok = false,"
                       " .err = { .tag = RainTagG_JsonError_Oom } };\n    }\n"
                       "    return (RainRes_Bytes_JsonError){ .is_ok = true, .ok = out };\n}\n",
                    mn, ct, mn);
        }
        if ((jl->flags[i] & JFLAG_TO_BUF) != 0u) {
            fprintf(o, "static RainRes_Unit_JsonError rain_json_to_buf_%s(const %s *v,"
                       " Rain_ByteBuf *out) {\n"
                       "    uint32_t saved = out->len;\n"
                       "    Rain_JsonError eo = { .tag = RainTagG_JsonError_Oom };\n"
                       "    if (!rain_jenc_%s(v, out, &eo)) {\n"
                       "        out->len = saved;\n"
                       "        return (RainRes_Unit_JsonError){ .is_ok = false, .err = eo };\n"
                       "    }\n"
                       "    return (RainRes_Unit_JsonError){ .is_ok = true, .ok = 0 };\n}\n",
                    mn, ct, mn);
        }
        if ((jl->flags[i] & JFLAG_FROM) != 0u) {
            bool drop = type_needs_drop(prog, jl->types[i], 0u);
            fprintf(o, "static RainRes_%s_JsonError rain_json_from_%s(Rain_Slice s) {\n"
                       "    RainJsonCur cur = { .p = s.ptr, .len = s.len, .pos = 0u,"
                       " .depth = 0u };\n"
                       "    %s val; rain_mem_set(&val, 0, sizeof(val));\n"
                       "    Rain_JsonError eo = { .tag = RainTagG_JsonError_InvalidType };\n"
                       "    if (!rain_jdec_%s(&cur, &val, &eo)) {\n"
                       "        return (RainRes_%s_JsonError){ .is_ok = false, .err = eo };\n"
                       "    }\n"
                       "    rain_jcur_skip_ws(&cur);\n"
                       "    if (cur.pos != cur.len) {\n",
                    mn, mn, ct, mn, mn);
            if (drop) { fprintf(o, "        rain_drop_%s(&val);\n", mn); }
            fprintf(o, "        return (RainRes_%s_JsonError){ .is_ok = false,"
                       " .err = { .tag = RainTagG_JsonError_InvalidSyntax } };\n    }\n"
                       "    return (RainRes_%s_JsonError){ .is_ok = true, .ok = val };\n}\n",
                    mn, mn);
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
        emit_je_mapper(o);
        for (uint32_t i = 0u; i < jl.count; i++) {
            char ct[128];
            c_type_name(jl.types[i], ct);
            fprintf(o, "static bool rain_jenc_%s(const %s *v, Rain_ByteBuf *out,"
                       " Rain_JsonError *eo) __attribute__((unused));\n"
                       "static bool rain_jdec_%s(RainJsonCur *c, %s *out,"
                       " Rain_JsonError *eo) __attribute__((unused));\n",
                    jl.mangles[i], ct, jl.mangles[i], ct);
        }
        for (uint32_t i = 0u; i < jl.count; i++) {
            char ct[128];
            c_type_name(jl.types[i], ct);
            emit_jenc_body(o, prog, jl.types[i], jl.mangles[i], ct);
            emit_jdec_body(o, prog, jl.types[i], jl.mangles[i], ct);
        }
        emit_json_root_wrappers(o, prog, &jl);
        fputc('\n', o);
    }
    arena_release_top(arena, &sc);
}
