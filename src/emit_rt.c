#include "rainc.h"
#include <string.h>

typedef struct {
    char results[RAIN_RESULT_TYPE_MAX][128];
    uint32_t result_count;
    char arenas[RAIN_ARENA_TYPE_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t arena_count;
    char pools[RAIN_ARENA_TYPE_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t pool_count;
    char lists[RAIN_ARENA_TYPE_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t list_count;
    char cowns[RAIN_COWN_TYPE_MAX][128];
    const TypeRef *cown_types[RAIN_COWN_TYPE_MAX];
    uint32_t cown_count;
    bool s_done[RAIN_DECL_COUNT_MAX];
    bool e_done[RAIN_DECL_COUNT_MAX];
    const Program *prog;
    DiagList *dl;
    FILE *out;
} TypeCollector;

void c_mangle_name(const TypeRef *ty, char buf[128]) {
    assert(ty != NULL);
    assert(buf != NULL);
    if (strcmp(ty->name, "Slice") == 0) {
        strcpy(buf, "Slice");
    } else if (strcmp(ty->name, "WireView") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "WireView_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Arena") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Arena_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "FrozenArena") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "FrozenArena_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Pool") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Pool_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "PoolHandle") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "PoolHandle_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "List") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "List_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Handle") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Handle_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Cown") == 0 && ty->arg0 != NULL) {
        char a0[128];
        c_mangle_name(ty->arg0, a0);
        snprintf(buf, 128, "Cown_%s", a0);
    } else if (strcmp(ty->name, "Result") == 0 && ty->arg0 != NULL && ty->arg1 != NULL) {
        char a0[128];
        char a1[128];
        c_mangle_name(ty->arg0, a0);
        c_mangle_name(ty->arg1, a1);
        snprintf(buf, 128, "Res_%s_%s", a0, a1);
    } else {
        snprintf(buf, 128, "%s", ty->name);
    }
}

void c_type_name(const TypeRef *ty, char buf[128]) {
    assert(ty != NULL);
    assert(buf != NULL);
    if (strcmp(ty->name, "Int") == 0) {
        strcpy(buf, "int64_t");
    } else if (strcmp(ty->name, "Bool") == 0) {
        strcpy(buf, "bool");
    } else if (strcmp(ty->name, "Unit") == 0) {
        strcpy(buf, "int");
    } else if (strcmp(ty->name, "Bytes") == 0) {
        strcpy(buf, "Rain_Bytes");
    } else if (strcmp(ty->name, "Slice") == 0) {
        strcpy(buf, "Rain_Slice");
    } else if (strcmp(ty->name, "WireView") == 0) {
        strcpy(buf, "Rain_WireView");
    } else if (is_storage_width_type(ty)) {
        strcpy(buf, storage_width_c_type(storage_width_by_name(ty->name)));
    } else if (strcmp(ty->name, "Arena") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Rain_Arena_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "FrozenArena") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Rain_FrozenArena_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Pool") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Rain_Pool_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "PoolHandle") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Rain_PoolHandle_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "List") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Rain_List_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Handle") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Rain_Handle_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Cown") == 0 && ty->arg0 != NULL) {
        char a0[128];
        c_mangle_name(ty->arg0, a0);
        snprintf(buf, 128, "Rain_Cown_%s", a0);
    } else if (strcmp(ty->name, "Result") == 0 && ty->arg0 != NULL && ty->arg1 != NULL) {
        char a0[128];
        char a1[128];
        c_mangle_name(ty->arg0, a0);
        c_mangle_name(ty->arg1, a1);
        snprintf(buf, 128, "RainRes_%s_%s", a0, a1);
    } else {
        snprintf(buf, 128, "Rain_%s", ty->name);
    }
}

void c_fn_symbol(const Program *prog, const char *origin_mod, const char *name, char buf[160]) {
    assert(prog != NULL);
    assert(name != NULL);
    assert(buf != NULL);
    if (strcmp(name, "main") == 0 && (origin_mod == NULL || origin_mod[0] == '\0' ||
                                      strcmp(origin_mod, prog->module_name) == 0)) {
        strcpy(buf, "rain_main");
        return;
    }
    const char *mod = (origin_mod != NULL && origin_mod[0] != '\0') ? origin_mod
                                                                    : prog->module_name;
    if (mod[0] != '\0') {
        snprintf(buf, 160, "rain_%s_%s", mod, name);
    } else {
        snprintf(buf, 160, "rain_%s", name);
    }
}

static void emit_val_type_ready(TypeCollector *tc, const TypeRef *ty, uint32_t depth);

static void record_arena_elem(TypeCollector *tc, const char *elem_name) {
    assert(tc != NULL);
    assert(elem_name != NULL);
    for (uint32_t i = 0u; i < tc->arena_count; i++) {
        if (strcmp(tc->arenas[i], elem_name) == 0) {
            return;
        }
    }
    if (tc->arena_count >= RAIN_ARENA_TYPE_MAX) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many Arena element types", "keep <= 64");
        return;
    }
    strncpy(tc->arenas[tc->arena_count], elem_name, RAIN_IDENT_LEN_MAX - 1u);
    tc->arena_count += 1u;
}

static void emit_result_typedef(TypeCollector *tc, const TypeRef *ty) {
    if (ty == NULL || strcmp(ty->name, "Result") != 0 || ty->arg0 == NULL || ty->arg1 == NULL) {
        return;
    }
    emit_val_type_ready(tc, ty->arg0, 0u);
    emit_val_type_ready(tc, ty->arg1, 0u);
    char rname[128];
    c_type_name(ty, rname);
    for (uint32_t i = 0u; i < tc->result_count; i++) {
        if (strcmp(tc->results[i], rname) == 0) {
            return;
        }
    }
    if (tc->result_count >= RAIN_RESULT_TYPE_MAX) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many Result instantiations", "keep <= 128");
        return;
    }
    strcpy(tc->results[tc->result_count], rname);
    tc->result_count += 1u;
    char a0[128];
    char a1[128];
    c_type_name(ty->arg0, a0);
    c_type_name(ty->arg1, a1);
    fprintf(tc->out, "typedef struct { bool is_ok; %s ok; %s err; } %s;\n", a0, a1, rname);
}

static void record_cown_elem(TypeCollector *tc, const TypeRef *elem_ty) {
    assert(tc != NULL);
    assert(elem_ty != NULL);
    char m[128];
    c_mangle_name(elem_ty, m);
    for (uint32_t i = 0u; i < tc->cown_count; i++) {
        if (strcmp(tc->cowns[i], m) == 0) {
            return;
        }
    }
    if (tc->cown_count >= RAIN_COWN_TYPE_MAX) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many Cown element types", "keep <= 64");
        return;
    }
    snprintf(tc->cowns[tc->cown_count], sizeof(tc->cowns[0]), "%s", m);
    tc->cown_types[tc->cown_count] = elem_ty;
    tc->cown_count += 1u;
}

static void record_list_elem(TypeCollector *tc, const char *elem_name) {
    assert(tc != NULL);
    assert(elem_name != NULL);
    for (uint32_t i = 0u; i < tc->list_count; i++) {
        if (strcmp(tc->lists[i], elem_name) == 0) {
            return;
        }
    }
    if (tc->list_count >= RAIN_ARENA_TYPE_MAX) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many List element types", "keep <= 64");
        return;
    }
    strncpy(tc->lists[tc->list_count], elem_name, RAIN_IDENT_LEN_MAX - 1u);
    tc->list_count += 1u;
}

static void record_pool_elem(TypeCollector *tc, const char *elem_name) {
    assert(tc != NULL);
    assert(elem_name != NULL);
    for (uint32_t i = 0u; i < tc->pool_count; i++) {
        if (strcmp(tc->pools[i], elem_name) == 0) { return; }
    }
    if (tc->pool_count >= RAIN_ARENA_TYPE_MAX) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many Pool element types", "keep <= 64");
        return;
    }
    strncpy(tc->pools[tc->pool_count], elem_name, RAIN_IDENT_LEN_MAX - 1u);
    tc->pool_count += 1u;
}

static void scan_type_arenas(TypeCollector *tc, const TypeRef *ty) {
    if (ty == NULL) { return; }
    if ((strcmp(ty->name, "Arena") == 0 || strcmp(ty->name, "FrozenArena") == 0 ||
         strcmp(ty->name, "Handle") == 0) && ty->arg0 != NULL) {
        record_arena_elem(tc, ty->arg0->name);
    }
    if ((strcmp(ty->name, "Pool") == 0 || strcmp(ty->name, "PoolHandle") == 0) &&
        ty->arg0 != NULL) {
        record_pool_elem(tc, ty->arg0->name);
    }
    if (strcmp(ty->name, "List") == 0 && ty->arg0 != NULL) {
        record_list_elem(tc, ty->arg0->name);
    }
    if (strcmp(ty->name, "Cown") == 0 && ty->arg0 != NULL) {
        record_cown_elem(tc, ty->arg0);
    }
    scan_type_arenas(tc, ty->arg0);
    scan_type_arenas(tc, ty->arg1);
}

static void scan_block_types(TypeCollector *tc, Stmt *const *stmts, uint32_t count, bool emit_res);

static void scan_expr_types(TypeCollector *tc, const Expr *e, bool emit_res) {
    if (e == NULL) { return; }
    if (emit_res) { emit_result_typedef(tc, e->resolved_type); }
    else { scan_type_arenas(tc, e->resolved_type); }
    if (e->kind == EX_FIELD) { scan_expr_types(tc, e->u.field.base, emit_res); }
    else if (e->kind == EX_INDEX) {
        scan_expr_types(tc, e->u.index_expr.base, emit_res);
        scan_expr_types(tc, e->u.index_expr.index, emit_res);
    } else if (e->kind == EX_SUBSLICE) {
        scan_expr_types(tc, e->u.subslice.base, emit_res);
        scan_expr_types(tc, e->u.subslice.start, emit_res);
        scan_expr_types(tc, e->u.subslice.end, emit_res);
    } else if (e->kind == EX_UNARY) { scan_expr_types(tc, e->u.unary.operand, emit_res); }
    else if (e->kind == EX_BINARY) {
        scan_expr_types(tc, e->u.binary.lhs, emit_res);
        scan_expr_types(tc, e->u.binary.rhs, emit_res);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        scan_expr_types(tc, e->u.wrap.inner, emit_res);
    } else if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            scan_expr_types(tc, e->u.call.args[i].expr, emit_res);
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            scan_expr_types(tc, e->u.slit.inits[i].value, emit_res);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            scan_expr_types(tc, e->u.elit.args[i], emit_res);
        }
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            scan_block_types(tc, e->u.when_ex.arms[a].body,
                             e->u.when_ex.arms[a].body_count, emit_res);
        }
    } else if (e->kind == EX_ISOLATE) {
        scan_block_types(tc, e->u.isolate_ex.body, e->u.isolate_ex.body_count, emit_res);
    }
}

static void scan_block_types(TypeCollector *tc, Stmt *const *stmts, uint32_t count, bool emit_res) {
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        if (st->kind == ST_LET) { scan_expr_types(tc, st->u.let_st.init, emit_res); }
        else if (st->kind == ST_UNPACK) { scan_expr_types(tc, st->u.unpack_st.init, emit_res); }
        else if (st->kind == ST_ASSIGN) {
            scan_expr_types(tc, st->u.assign_st.lhs, emit_res);
            scan_expr_types(tc, st->u.assign_st.value, emit_res);
        } else if (st->kind == ST_DISCARD) {
            scan_expr_types(tc, st->u.discard_st.value, emit_res);
        }
        else if (st->kind == ST_RETURN) { scan_expr_types(tc, st->u.ret_st.value, emit_res); }
        else if (st->kind == ST_CALL) { scan_expr_types(tc, st->u.call_st.call_expr, emit_res); }
        else if (st->kind == ST_IF) {
            scan_expr_types(tc, st->u.if_st.cond, emit_res);
            scan_block_types(tc, st->u.if_st.then_stmts, st->u.if_st.then_count, emit_res);
            scan_block_types(tc, st->u.if_st.else_stmts, st->u.if_st.else_count, emit_res);
        } else if (st->kind == ST_WHILE) {
            scan_expr_types(tc, st->u.while_st.cond, emit_res);
            scan_block_types(tc, st->u.while_st.body, st->u.while_st.body_count, emit_res);
        } else if (st->kind == ST_MATCH) {
            scan_expr_types(tc, st->u.match_st.scrutinee, emit_res);
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                scan_block_types(tc, st->u.match_st.arms[a].body,
                                 st->u.match_st.arms[a].body_count, emit_res);
            }
        } else if (st->kind == ST_WITH) {
            scan_expr_types(tc, st->u.with_st.init, emit_res);
            scan_block_types(tc, st->u.with_st.body, st->u.with_st.body_count, emit_res);
        } else if (st->kind == ST_WITH_COWN) {
            scan_expr_types(tc, st->u.with_cown_st.init, emit_res);
            if (!emit_res) { scan_type_arenas(tc, st->u.with_cown_st.cown_type); }
            scan_block_types(tc, st->u.with_cown_st.body, st->u.with_cown_st.body_count, emit_res);
        } else if (st->kind == ST_YIELD) {
            scan_expr_types(tc, st->u.yield_st.value, emit_res);
        } else if (st->kind == ST_WHEN) {
            for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
                scan_block_types(tc, st->u.when_st.arms[a].body,
                                 st->u.when_st.arms[a].body_count, emit_res);
            }
        } else if (st->kind == ST_SCOPE) {
            for (uint32_t s = 0u; s < st->u.scope_st.spawn_count; s++) {
                scan_block_types(tc, st->u.scope_st.spawns[s].body,
                                 st->u.scope_st.spawns[s].body_count, emit_res);
            }
        } else if (st->kind == ST_HANDLE) {
            scan_block_types(tc, st->u.handle_st.body, st->u.handle_st.body_count, emit_res);
        }
    }
}

static void emit_isolate_runtime(FILE *o) {
    fprintf(o, "\nenum { RAIN_ISOLATE_MAX = 32u, RAIN_CLEANUP_MAX = 256u };\n");
    fprintf(o, "typedef void (*Rain_CleanupFn)(void *);\n");
    fprintf(o, "typedef struct { Rain_CleanupFn fn; void *ctx; } Rain_CleanupEntry;\n");
    fprintf(o, "typedef struct { jmp_buf jb; uint32_t cleanup_mark; int64_t trap_code; }"
               " Rain_IsolateFrame;\n");
    fprintf(o, "static _Thread_local Rain_CleanupEntry g_rain_cleanups[RAIN_CLEANUP_MAX];\n");
    fprintf(o, "static _Thread_local uint32_t g_rain_cleanup_top = 0u;\n");
    fprintf(o, "static _Thread_local Rain_IsolateFrame g_rain_isolates[RAIN_ISOLATE_MAX];\n");
    fprintf(o, "static _Thread_local uint32_t g_rain_isolate_top = 0u;\n");
    fprintf(o, "static inline uint32_t rain_cleanup_push(Rain_CleanupFn fn, void *ctx) {\n");
    fprintf(o, "    uint32_t m = g_rain_cleanup_top;\n");
    fprintf(o, "    if (g_rain_isolate_top > 0u) {\n");
    fprintf(o, "        if (m >= RAIN_CLEANUP_MAX) abort();\n");
    fprintf(o, "        g_rain_cleanups[m] = (Rain_CleanupEntry){ fn, ctx };\n");
    fprintf(o, "        g_rain_cleanup_top = m + 1u;\n    }\n    return m;\n}\n");
    fprintf(o, "static inline void rain_cleanup_pop_to(uint32_t mark) {\n");
    fprintf(o, "    if (g_rain_cleanup_top > mark) g_rain_cleanup_top = mark;\n}\n");
    fprintf(o, "static _Noreturn void rain_trap(int64_t code) {\n");
    fprintf(o, "    if (g_rain_isolate_top > 0u) {\n");
    fprintf(o, "        uint32_t idx = --g_rain_isolate_top;\n");
    fprintf(o, "        Rain_IsolateFrame *f = &g_rain_isolates[idx];\n");
    fprintf(o, "        f->trap_code = code;\n");
    fprintf(o, "        while (g_rain_cleanup_top > f->cleanup_mark) {\n");
    fprintf(o, "            g_rain_cleanup_top -= 1u;\n");
    fprintf(o, "            Rain_CleanupEntry ce = g_rain_cleanups[g_rain_cleanup_top];\n");
    fprintf(o, "            ce.fn(ce.ctx);\n        }\n");
    fprintf(o, "        longjmp(f->jb, 1);\n    }\n    abort();\n}\n");
    fprintf(o, "static inline int rain_panic(int64_t code) { rain_trap(code); }\n");
}

static void emit_math_runtime(FILE *o) {
    fprintf(o, "\nstatic inline int rain_print_int(int64_t x) {\n");
    fprintf(o, "    printf(\"%%lld\\n\", (long long)x); return 0;\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_div_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    if (b == 0 || (a == INT64_MIN && b == -1))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = a / b };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_div_floor(int64_t a, int64_t b) {\n");
    fprintf(o, "    if (b == 0 || (a == INT64_MIN && b == -1))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    int64_t q = a / b; int64_t r = a %% b;\n");
    fprintf(o, "    if (r != 0 && ((r < 0) != (b < 0))) q -= 1;\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = q };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_div_ceil(int64_t a, int64_t b) {\n");
    fprintf(o, "    if (b == 0 || (a == INT64_MIN && b == -1))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    int64_t q = a / b; int64_t r = a %% b;\n");
    fprintf(o, "    if (r != 0 && ((r < 0) == (b < 0))) q += 1;\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = q };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_div_exact(int64_t a, int64_t b) {\n");
    fprintf(o, "    if (b == 0 || (a == INT64_MIN && b == -1))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    if (a %% b != 0) return (RainRes_Int_Int){ .is_ok = false, .err = 3 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = a / b };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_add_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0; if (__builtin_add_overflow(a, b, &r))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = r };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_sub_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0; if (__builtin_sub_overflow(a, b, &r))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = r };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_mul_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0; if (__builtin_mul_overflow(a, b, &r))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = r };\n}\n");
    fprintf(o, "static inline int64_t rain_div_unchecked(int64_t a, int64_t b) {\n");
    fprintf(o, "    if (b == 0 || (a == INT64_MIN && b == -1)) rain_trap(90LL);\n");
    fprintf(o, "    return a / b;\n}\n");
    fprintf(o, "static inline int64_t rain_mod_trap(int64_t a, int64_t b) {\n");
    fprintf(o, "    if (b == 0 || (a == INT64_MIN && b == -1)) rain_trap(90LL);\n");
    fprintf(o, "    return a %% b;\n}\n");
    fprintf(o, "static inline int64_t rain_add_trap(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0; if (__builtin_add_overflow(a, b, &r)) rain_trap(91LL);\n");
    fprintf(o, "    return r;\n}\n");
    fprintf(o, "static inline int64_t rain_sub_trap(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0; if (__builtin_sub_overflow(a, b, &r)) rain_trap(91LL);\n");
    fprintf(o, "    return r;\n}\n");
    fprintf(o, "static inline int64_t rain_mul_trap(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0; if (__builtin_mul_overflow(a, b, &r)) rain_trap(91LL);\n");
    fprintf(o, "    return r;\n}\n");
    fprintf(o, "static inline int64_t rain_neg_trap(int64_t a) {\n");
    fprintf(o, "    if (a == INT64_MIN) rain_trap(91LL); return -a;\n}\n");
    fprintf(o, "static inline int64_t rain_shl(int64_t a, int64_t b) {\n");
    fprintf(o, "    if (b < 0 || b >= 64) return 0;\n");
    fprintf(o, "    return (int64_t)((uint64_t)a << (uint32_t)b);\n}\n");
    fprintf(o, "static inline int64_t rain_shr(int64_t a, int64_t b) {\n");
    fprintf(o, "    if (b < 0 || b >= 64) return a < 0 ? -1 : 0;\n");
    fprintf(o, "    uint64_t u = (uint64_t)a >> (uint32_t)b;\n");
    fprintf(o, "    if (a < 0 && b > 0) u |= (~0ULL << (64u - (uint32_t)b));\n");
    fprintf(o, "    return (int64_t)u;\n}\n");
    fprintf(o, "static inline uint8_t rain_byte_trap(int64_t v) {\n");
    fprintf(o, "    if (v < 0 || v > 255) rain_trap(92LL); return (uint8_t)v;\n}\n");
}

static void emit_bytes_runtime(FILE *o) {
    fprintf(o, "\nstatic inline Rain_Bytes rain_bytes_lit(const char *s, uint32_t n) {\n");
    fprintf(o, "    Rain_Bytes b; memset(&b, 0, sizeof(b));\n");
    fprintf(o, "    if (n > 1024u) n = 1024u;\n");
    fprintf(o, "    if (n > 0u) memcpy(b.data, s, n);\n");
    fprintf(o, "    b.len = n; return b;\n}\n");
    fprintf(o, "static inline int64_t rain_bytes_len(const Rain_Bytes *b) {\n");
    fprintf(o, "    return (int64_t)b->len;\n}\n");
    fprintf(o, "static inline int rain_bytes_print(const Rain_Bytes *b) {\n");
    fprintf(o, "    fwrite(b->data, 1, b->len, stdout); putchar('\\n'); return 0;\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_bytes_push_byte(Rain_Bytes *b, int64_t v) {\n");
    fprintf(o, "    if (v < 0 || v > 255 || b->len >= 1024u)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    b->data[b->len++] = (uint8_t)v;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Slice_Int rain_bytes_slice("
               "const Rain_Bytes *b, int64_t s, int64_t n) {\n");
    fprintf(o, "    if (s < 0 || n < 0 || (uint64_t)s + (uint64_t)n > (uint64_t)b->len)\n");
    fprintf(o, "        return (RainRes_Slice_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Slice_Int){ .is_ok = true,\n");
    fprintf(o, "        .ok = { .ptr = b->data + (uint32_t)s, .len = (uint32_t)n } };\n}\n");
    fprintf(o, "static inline int64_t rain_slice_len(Rain_Slice s) { return (int64_t)s.len; }\n");
    fprintf(o, "static inline int rain_slice_print(Rain_Slice s) {\n");
    fprintf(o, "    fwrite(s.ptr, 1, s.len, stdout); putchar('\\n'); return 0;\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_slice_byte_at(Rain_Slice s, int64_t i) {\n");
    fprintf(o, "    if (i < 0 || (uint64_t)i >= (uint64_t)s.len)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)s.ptr[i] };\n}\n");
    fprintf(o, "static inline bool rain_slice_eq(Rain_Slice a, Rain_Slice b) {\n");
    fprintf(o, "    if (a.len != b.len) return false;\n");
    fprintf(o, "    return a.len == 0u || memcmp(a.ptr, b.ptr, a.len) == 0;\n}\n");
}

static void emit_arena_ops_for(FILE *o, const char *tn) {
    char ct[128];
    TypeRef et = {"", NULL, NULL, {NULL}, 0u};
    strncpy(et.name, tn, RAIN_IDENT_LEN_MAX - 1u);
    c_type_name(&et, ct);
    fprintf(o, "\nstatic inline RainRes_Arena_%s_Int rain_arena_new_%s(int64_t cap) {\n", tn, tn);
    fprintf(o, "    if (cap <= 0 || cap > 65536)\n");
    fprintf(o, "        return (RainRes_Arena_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"arena_new\"))\n");
    fprintf(o, "        return (RainRes_Arena_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    Rain_Arena_%s a; memset(&a, 0, sizeof(a)); a.cap = (uint32_t)cap;\n", tn);
    fprintf(o, "    a.items = (%s *)calloc(a.cap, sizeof(%s));\n", ct, ct);
    fprintf(o, "    a.gens = (uint32_t *)calloc(a.cap, sizeof(uint32_t));\n");
    fprintf(o, "    a.alive = (bool *)calloc(a.cap, sizeof(bool));\n");
    fprintf(o, "    if (!a.items || !a.gens || !a.alive) {\n");
    fprintf(o, "        free(a.items); free(a.gens); free(a.alive);\n");
    fprintf(o, "        return (RainRes_Arena_%s_Int){ .is_ok = false, .err = 2 };\n    }\n", tn);
    fprintf(o, "    return (RainRes_Arena_%s_Int){ .is_ok = true, .ok = a };\n}\n", tn);
    fprintf(o, "static inline int rain_arena_free_%s(Rain_Arena_%s a) {\n", tn, tn);
    fprintf(o, "    free(a.items); free(a.gens); free(a.alive); return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_arena_len_%s(const Rain_Arena_%s *a) {\n", tn, tn);
    fprintf(o, "    return (int64_t)a->alive_count;\n}\n");
    fprintf(o, "static inline RainRes_Handle_%s_Int rain_arena_push_%s("
               "Rain_Arena_%s *a, %s v) {\n", tn, tn, tn, ct);
    fprintf(o, "    uint32_t slot = a->cap;\n");
    fprintf(o, "    if (a->alive_count < a->len) {\n");
    fprintf(o, "        for (uint32_t i = 0u; i < a->len; i++)"
               " { if (!a->alive[i]) { slot = i; break; } }\n");
    fprintf(o, "    } else if (a->len < a->cap) { slot = a->len++; }\n");
    fprintf(o, "    if (slot >= a->cap)\n");
    fprintf(o, "        return (RainRes_Handle_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    if (a->gens[slot] == 0u) a->gens[slot] = 1u;\n");
    fprintf(o, "    a->items[slot] = v; a->alive[slot] = true; a->alive_count += 1u;\n");
    fprintf(o, "    return (RainRes_Handle_%s_Int){ .is_ok = true,\n", tn);
    fprintf(o, "        .ok = { .index = slot, .gen = a->gens[slot] } };\n}\n");
    fprintf(o, "static inline RainRes_%s_Int rain_arena_get_%s("
               "const Rain_Arena_%s *a, Rain_Handle_%s h) {\n", tn, tn, tn, tn);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen)\n");
    fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = a->items[h.index] };\n}\n", tn);
    fprintf(o, "static inline RainRes_Unit_Int rain_arena_set_%s("
               "Rain_Arena_%s *a, Rain_Handle_%s h, %s v) {\n", tn, tn, tn, ct);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    a->items[h.index] = v;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_arena_remove_%s("
               "Rain_Arena_%s *a, Rain_Handle_%s h) {\n", tn, tn, tn);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    a->alive[h.index] = false; a->gens[h.index] += 1u; a->alive_count -= 1u;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline Rain_FrozenArena_%s rain_freeze_%s("
               "Rain_Arena_%s *a) {\n", tn, tn, tn);
    fprintf(o, "    Rain_FrozenArena_%s f = *a;\n", tn);
    fprintf(o, "    a->items = NULL; a->gens = NULL; a->alive = NULL;\n");
    fprintf(o, "    a->len = 0u; a->alive_count = 0u; a->cap = 0u; return f;\n}\n");
    fprintf(o, "static inline int rain_frozen_free_%s(Rain_FrozenArena_%s a) {\n", tn, tn);
    fprintf(o, "    free(a.items); free(a.gens); free(a.alive); return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_frozen_len_%s("
               "const Rain_FrozenArena_%s *a) {\n", tn, tn);
    fprintf(o, "    return (int64_t)a->alive_count;\n}\n");
}

static void emit_pool_ops_for(FILE *o, const char *tn) {
    char ct[128];
    TypeRef et = {"", NULL, NULL, {NULL}, 0u};
    strncpy(et.name, tn, RAIN_IDENT_LEN_MAX - 1u);
    c_type_name(&et, ct);
    fprintf(o, "\nstatic inline RainRes_Pool_%s_Int rain_pool_new_%s(int64_t cap) {\n", tn, tn);
    fprintf(o, "    if (cap <= 0 || cap > 65536)\n");
    fprintf(o, "        return (RainRes_Pool_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"pool_new\"))\n");
    fprintf(o, "        return (RainRes_Pool_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    Rain_Pool_%s a; memset(&a, 0, sizeof(a)); a.cap = (uint32_t)cap;\n", tn);
    fprintf(o, "    a.items = (%s *)calloc(a.cap, sizeof(%s));\n", ct, ct);
    fprintf(o, "    a.gens = (uint32_t *)calloc(a.cap, sizeof(uint32_t));\n");
    fprintf(o, "    a.alive = (bool *)calloc(a.cap, sizeof(bool));\n");
    fprintf(o, "    if (!a.items || !a.gens || !a.alive) {\n");
    fprintf(o, "        free(a.items); free(a.gens); free(a.alive);\n");
    fprintf(o, "        return (RainRes_Pool_%s_Int){ .is_ok = false, .err = 2 };\n    }\n", tn);
    fprintf(o, "    return (RainRes_Pool_%s_Int){ .is_ok = true, .ok = a };\n}\n", tn);
    fprintf(o, "static inline int rain_pool_free_%s(Rain_Pool_%s a) {\n", tn, tn);
    fprintf(o, "    free(a.items); free(a.gens); free(a.alive); return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_pool_len_%s(const Rain_Pool_%s *a) {\n", tn, tn);
    fprintf(o, "    return (int64_t)a->alive_count;\n}\n");
    fprintf(o, "static inline RainRes_PoolHandle_%s_Int rain_pool_push_%s("
               "Rain_Pool_%s *a, %s v) {\n", tn, tn, tn, ct);
    fprintf(o, "    uint32_t slot = a->cap;\n");
    fprintf(o, "    if (a->alive_count < a->len) {\n");
    fprintf(o, "        for (uint32_t i = 0u; i < a->len; i++)"
               " { if (!a->alive[i]) { slot = i; break; } }\n");
    fprintf(o, "    } else if (a->len < a->cap) { slot = a->len++; }\n");
    fprintf(o, "    if (slot >= a->cap)\n");
    fprintf(o, "        return (RainRes_PoolHandle_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    if (a->gens[slot] == 0u) a->gens[slot] = 1u;\n");
    fprintf(o, "    a->items[slot] = v; a->alive[slot] = true; a->alive_count += 1u;\n");
    fprintf(o, "    return (RainRes_PoolHandle_%s_Int){ .is_ok = true,\n", tn);
    fprintf(o, "        .ok = { .index = slot, .gen = a->gens[slot] } };\n}\n");
    fprintf(o, "static inline RainRes_%s_Int rain_pool_get_%s("
               "const Rain_Pool_%s *a, Rain_PoolHandle_%s h) {\n", tn, tn, tn, tn);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen)\n");
    fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = a->items[h.index] };\n}\n", tn);
    fprintf(o, "static inline RainRes_Unit_Int rain_pool_set_%s("
               "Rain_Pool_%s *a, Rain_PoolHandle_%s h, %s v) {\n", tn, tn, tn, ct);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    a->items[h.index] = v;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_pool_remove_%s("
               "Rain_Pool_%s *a, Rain_PoolHandle_%s h) {\n", tn, tn, tn);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    a->alive[h.index] = false; a->gens[h.index] += 1u; a->alive_count -= 1u;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
}

static void emit_cown_wait_helpers(FILE *o) {
    fprintf(o, "static pthread_mutex_t g_rain_wait_mu = PTHREAD_MUTEX_INITIALIZER;\n");
    fprintf(o, "static pthread_cond_t g_rain_wait_cv = PTHREAD_COND_INITIALIZER;\n");
    fprintf(o, "static _Atomic uint32_t g_rain_waiters = 0u;\n");
    fprintf(o, "static inline void rain_cown_lock_one(Rain_CownHeader *h) {\n");
    fprintf(o, "    for (uint32_t s = 0u; s < 64u; s++) {\n");
    fprintf(o, "        if (pthread_mutex_trylock(&h->mu) == 0) return;\n    }\n");
    fprintf(o, "    (void)pthread_mutex_lock(&h->mu);\n}\n");
    fprintf(o, "static inline uint32_t rain_cown_acquire_all("
               "Rain_CownHeader **ptrs, uint32_t count) {\n");
    fprintf(o, "    rain_sim_sched_yield();\n");
    fprintf(o, "    for (uint32_t i = 1u; i < count; i++) {\n");
    fprintf(o, "        Rain_CownHeader *key = ptrs[i]; uint32_t j = i;\n");
    fprintf(o, "        while (j > 0u && (uintptr_t)ptrs[j - 1u] > (uintptr_t)key) {\n");
    fprintf(o, "            ptrs[j] = ptrs[j - 1u]; j -= 1u;\n        }\n");
    fprintf(o, "        ptrs[j] = key;\n    }\n");
    fprintf(o, "    uint32_t uniq = 0u;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < count; i++) {\n");
    fprintf(o, "        if (uniq == 0u || ptrs[i] != ptrs[uniq - 1u]) ptrs[uniq++] = ptrs[i];\n");
    fprintf(o, "    }\n");
    fprintf(o, "    for (uint32_t i = 0u; i < uniq; i++) rain_cown_lock_one(ptrs[i]);\n");
    fprintf(o, "    return uniq;\n}\n");
    fprintf(o, "static inline void rain_cown_release_all("
               "Rain_CownHeader **ptrs, uint32_t uniq) {\n");
    fprintf(o, "    for (uint32_t i = uniq; i > 0u; i--)\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&ptrs[i - 1u]->mu);\n");
    fprintf(o, "    rain_sim_sched_yield();\n}\n");
    fprintf(o, "typedef struct { Rain_CownHeader **ptrs; uint32_t uniq; } Rain_WhenLockCtx;\n");
    fprintf(o, "static void rain_cu_when(void *p) {\n");
    fprintf(o, "    Rain_WhenLockCtx *w = (Rain_WhenLockCtx *)p;\n");
    fprintf(o, "    rain_cown_release_all(w->ptrs, w->uniq);\n}\n");
    fprintf(o, "static inline bool rain_cown_bump_versions("
               "Rain_CownHeader **ptrs, const bool *is_mut, uint32_t count) {\n");
    fprintf(o, "    bool any = false;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < count; i++) {\n");
    fprintf(o, "        if (is_mut[i]) { atomic_fetch_add(&ptrs[i]->version, 1ull);"
               " any = true; }\n    }\n    return any;\n}\n");
    fprintf(o, "static inline void rain_cown_broadcast_if_waiters(void) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n    rain_sim_cown_wake(); return;\n#endif\n");
    fprintf(o, "    if (atomic_load(&g_rain_waiters) > 0u) {\n");
    fprintf(o, "        (void)pthread_mutex_lock(&g_rain_wait_mu);\n");
    fprintf(o, "        (void)pthread_cond_broadcast(&g_rain_wait_cv);\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_wait_mu);\n    }\n}\n");
    fprintf(o, "static inline void rain_cown_wait_versions("
               "Rain_CownHeader **ptrs, const uint64_t *snaps, uint32_t count) {\n");
    fprintf(o, "#ifdef RAIN_SIM_MODE\n"
               "    rain_sim_cown_wait(ptrs, snaps, count); return;\n#endif\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_wait_mu);\n");
    fprintf(o, "    atomic_fetch_add(&g_rain_waiters, 1u);\n");
    fprintf(o, "    bool changed = false;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < count; i++) {\n");
    fprintf(o, "        if (atomic_load(&ptrs[i]->version) != snaps[i]) {"
               " changed = true; break; }\n    }\n");
    fprintf(o, "    if (!changed) (void)pthread_cond_wait(&g_rain_wait_cv, &g_rain_wait_mu);\n");
    fprintf(o, "    atomic_fetch_sub(&g_rain_waiters, 1u);\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_wait_mu);\n}\n");
}

static void emit_cown_runtime(FILE *o, const TypeCollector *tc) {
    emit_cown_wait_helpers(o);
    for (uint32_t i = 0u; i < tc->cown_count; i++) {
        const char *tn = tc->cowns[i];
        char ct[128];
        c_type_name(tc->cown_types[i], ct);
        fprintf(o, "struct Rain_CownCell_%s { Rain_CownHeader hdr; %s val; };\n", tn, ct);
        fprintf(o, "static Rain_CownCell_%s g_rain_cown_pool_%s[1024];\n", tn, tn);
        fprintf(o, "static _Atomic uint32_t g_rain_cown_next_%s = 0u;\n", tn);
        fprintf(o, "static inline Rain_Cown_%s rain_cown_new_%s(%s v) {\n", tn, tn, ct);
        fprintf(o, "    uint32_t slot = atomic_fetch_add(&g_rain_cown_next_%s, 1u);\n", tn);
        fprintf(o, "    if (slot >= 1024u) abort();\n");
        fprintf(o, "    Rain_CownCell_%s *cell = &g_rain_cown_pool_%s[slot];\n", tn, tn);
        fprintf(o, "    (void)pthread_mutex_init(&cell->hdr.mu, NULL);\n");
        fprintf(o, "    atomic_init(&cell->hdr.version, 0ull);\n");
        fprintf(o, "    cell->val = v; return cell;\n}\n");
        fprintf(o, "static inline %s rain_cown_read_%s(Rain_Cown_%s c) {\n", ct, tn, tn);
        fprintf(o, "    rain_sim_sched_yield(); rain_cown_lock_one(&c->hdr); %s v = c->val;\n", ct);
        fprintf(o, "    (void)pthread_mutex_unlock(&c->hdr.mu); return v;\n}\n");
    }
}

static void emit_list_typedefs(FILE *o, const TypeCollector *tc) {
    for (uint32_t i = 0u; i < tc->list_count; i++) {
        const char *tn = tc->lists[i];
        char ct[128];
        TypeRef et = {"", NULL, NULL, {NULL}, 0u};
        strncpy(et.name, tn, RAIN_IDENT_LEN_MAX - 1u);
        c_type_name(&et, ct);
        fprintf(o, "typedef struct { %s *items; uint32_t len; uint32_t cap; } Rain_List_%s;\n",
                ct, tn);
    }
}

static void emit_list_and_sys_results(FILE *o, TypeCollector *tc) {
    (void)o;
    TypeRef ti = {"Int", NULL, NULL, {NULL}, 0u};
    TypeRef tbb = {"ByteBuf", NULL, NULL, {NULL}, 0u};
    TypeRef ttl = {"TcpListener", NULL, NULL, {NULL}, 0u};
    TypeRef tts = {"TcpStream", NULL, NULL, {NULL}, 0u};
    TypeRef trbb = {"Result", &tbb, &ti, {NULL}, 0u};
    TypeRef trtl = {"Result", &ttl, &ti, {NULL}, 0u};
    TypeRef trts = {"Result", &tts, &ti, {NULL}, 0u};
    emit_result_typedef(tc, &trbb);
    emit_result_typedef(tc, &trtl);
    emit_result_typedef(tc, &trts);
    for (uint32_t i = 0u; i < tc->list_count; i++) {
        TypeRef et = {"", NULL, NULL, {NULL}, 0u};
        strncpy(et.name, tc->lists[i], RAIN_IDENT_LEN_MAX - 1u);
        TypeRef lt = {"List", &et, NULL, {NULL}, 0u};
        TypeRef rl = {"Result", &lt, &ti, {NULL}, 0u};
        TypeRef re = {"Result", &et, &ti, {NULL}, 0u};
        emit_result_typedef(tc, &rl);
        emit_result_typedef(tc, &re);
    }
}

static void emit_slab_result_typedefs(TypeCollector *tc) {
    TypeRef ti = {"Int", NULL, NULL, {NULL}, 0u};
    for (uint32_t i = 0u; i < tc->arena_count; i++) {
        TypeRef et = {"", NULL, NULL, {NULL}, 0u};
        strncpy(et.name, tc->arenas[i], RAIN_IDENT_LEN_MAX - 1u);
        TypeRef at = {"Arena", &et, NULL, {NULL}, 0u};
        TypeRef ht = {"Handle", &et, NULL, {NULL}, 0u};
        TypeRef ra = {"Result", &at, &ti, {NULL}, 0u};
        TypeRef rh = {"Result", &ht, &ti, {NULL}, 0u};
        TypeRef re = {"Result", &et, &ti, {NULL}, 0u};
        emit_result_typedef(tc, &ra);
        emit_result_typedef(tc, &rh);
        emit_result_typedef(tc, &re);
    }
    for (uint32_t i = 0u; i < tc->pool_count; i++) {
        TypeRef et = {"", NULL, NULL, {NULL}, 0u};
        strncpy(et.name, tc->pools[i], RAIN_IDENT_LEN_MAX - 1u);
        TypeRef pt = {"Pool", &et, NULL, {NULL}, 0u};
        TypeRef ht = {"PoolHandle", &et, NULL, {NULL}, 0u};
        TypeRef rp = {"Result", &pt, &ti, {NULL}, 0u};
        TypeRef rh = {"Result", &ht, &ti, {NULL}, 0u};
        TypeRef re = {"Result", &et, &ti, {NULL}, 0u};
        emit_result_typedef(tc, &rp);
        emit_result_typedef(tc, &rh);
        emit_result_typedef(tc, &re);
    }
}

static void emit_enum_body(FILE *o, const EnumDef *ed) {
    fprintf(o, "struct Rain_%s {\n    RainTag_%s tag;\n    union {\n", ed->name, ed->name);
    for (uint32_t v = 0u; v < ed->variant_count; v++) {
        if (ed->variants[v].field_count == 0u) { continue; }
        fprintf(o, "        struct {");
        for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
            char fct[128];
            c_type_name(ed->variants[v].fields[f], fct);
            fprintf(o, " %s _%u;", fct, f);
        }
        fprintf(o, " } %s;\n", ed->variants[v].name);
    }
    fprintf(o, "        int _unit;\n    } u;\n};\n\n");
}

static void emit_val_type_ready(TypeCollector *tc, const TypeRef *ty, uint32_t depth) {
    if (ty == NULL || tc->prog == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (strcmp(ty->name, "Result") == 0) {
        emit_result_typedef(tc, ty);
        return;
    }
    for (uint32_t i = 0u; i < tc->prog->struct_count; i++) {
        const StructDef *sd = &tc->prog->structs[i];
        if (strcmp(sd->name, ty->name) == 0) {
            if (tc->s_done[i]) { return; }
            tc->s_done[i] = true;
            for (uint32_t f = 0u; f < sd->field_count; f++) {
                emit_val_type_ready(tc, sd->fields[f].type_ref, depth + 1u);
            }
            fprintf(tc->out, "struct Rain_%s {\n", sd->name);
            for (uint32_t f = 0u; f < sd->field_count; f++) {
                char fct[128];
                c_type_name(sd->fields[f].type_ref, fct);
                fprintf(tc->out, "    %s %s;\n", fct, sd->fields[f].name);
            }
            fprintf(tc->out, "};\n\n");
            return;
        }
    }
    for (uint32_t i = 0u; i < tc->prog->enum_count; i++) {
        const EnumDef *ed = &tc->prog->enums[i];
        if (strcmp(ed->name, ty->name) == 0) {
            if (tc->e_done[i]) { return; }
            tc->e_done[i] = true;
            for (uint32_t v = 0u; v < ed->variant_count; v++) {
                for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                    emit_val_type_ready(tc, ed->variants[v].fields[f], depth + 1u);
                }
            }
            emit_enum_body(tc->out, ed);
            return;
        }
    }
}

static void emit_slab_container_typedefs(FILE *o, const TypeCollector *tc) {
    for (uint32_t i = 0u; i < tc->arena_count; i++) {
        const char *tn = tc->arenas[i];
        char ct[128];
        TypeRef et = {"", NULL, NULL, {NULL}, 0u};
        strncpy(et.name, tn, RAIN_IDENT_LEN_MAX - 1u);
        c_type_name(&et, ct);
        fprintf(o, "typedef struct { uint32_t index; uint32_t gen; } Rain_Handle_%s;\n", tn);
        fprintf(o, "typedef struct { %s *items; uint32_t *gens; bool *alive;"
                   " uint32_t len; uint32_t alive_count; uint32_t cap; } Rain_Arena_%s;\n",
                ct, tn);
        fprintf(o, "typedef Rain_Arena_%s Rain_FrozenArena_%s;\n", tn, tn);
    }
    for (uint32_t i = 0u; i < tc->pool_count; i++) {
        const char *tn = tc->pools[i];
        char ct[128];
        TypeRef et = {"", NULL, NULL, {NULL}, 0u};
        strncpy(et.name, tn, RAIN_IDENT_LEN_MAX - 1u);
        c_type_name(&et, ct);
        fprintf(o, "typedef struct { uint32_t index; uint32_t gen; } Rain_PoolHandle_%s;\n", tn);
        fprintf(o, "typedef struct { %s *items; uint32_t *gens; bool *alive;"
                   " uint32_t len; uint32_t alive_count; uint32_t cap; } Rain_Pool_%s;\n",
                ct, tn);
    }
    emit_list_typedefs(o, tc);
}

static void emit_all_user_and_result_types(FILE *o, const Program *prog, TypeCollector *tc) {
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        TypeRef st = {"", NULL, NULL, {NULL}, 0u};
        strncpy(st.name, prog->structs[i].name, RAIN_IDENT_LEN_MAX - 1u);
        emit_val_type_ready(tc, &st, 0u);
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        TypeRef et = {"", NULL, NULL, {NULL}, 0u};
        strncpy(et.name, prog->enums[i].name, RAIN_IDENT_LEN_MAX - 1u);
        emit_val_type_ready(tc, &et, 0u);
    }
    TypeRef ti = {"Int", NULL, NULL, {NULL}, 0u};
    TypeRef tu = {"Unit", NULL, NULL, {NULL}, 0u};
    TypeRef ts = {"Slice", NULL, NULL, {NULL}, 0u};
    TypeRef tb = {"Bytes", NULL, NULL, {NULL}, 0u};
    TypeRef tri = {"Result", &ti, &ti, {NULL}, 0u};
    TypeRef tru = {"Result", &tu, &ti, {NULL}, 0u};
    TypeRef trs = {"Result", &ts, &ti, {NULL}, 0u};
    TypeRef trb = {"Result", &tb, &ti, {NULL}, 0u};
    emit_result_typedef(tc, &tri);
    emit_result_typedef(tc, &tru);
    emit_result_typedef(tc, &trs);
    emit_result_typedef(tc, &trb);
    emit_list_and_sys_results(o, tc);
    emit_slab_result_typedefs(tc);
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        if (prog->structs[i].wire_endian != WIRE_NONE) {
            TypeRef wt = {"", NULL, NULL, {NULL}, 0u};
            strncpy(wt.name, prog->structs[i].name, RAIN_IDENT_LEN_MAX - 1u);
            TypeRef rw = {"Result", &wt, &ti, {NULL}, 0u};
            TypeRef wv = {"WireView", &wt, NULL, {NULL}, 0u};
            TypeRef rwv = {"Result", &wv, &ti, {NULL}, 0u};
            emit_result_typedef(tc, &rw);
            emit_result_typedef(tc, &rwv);
        }
    }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        emit_result_typedef(tc, prog->fns[i].ret_type);
        for (uint32_t p = 0u; p < prog->fns[i].param_count; p++) {
            emit_result_typedef(tc, prog->fns[i].params[p].type_ref);
        }
        scan_block_types(tc, prog->fns[i].body, prog->fns[i].body_count, true);
    }
    for (uint32_t t = 0u; t < prog->test_count; t++) {
        scan_block_types(tc, prog->tests[t].body, prog->tests[t].body_count, true);
    }
    if (tc->cown_count > 0u) {
        emit_cown_runtime(o, tc);
    }
}

static void emit_user_fwd_and_collect(FILE *o, const Program *prog, TypeCollector *tc) {
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        fprintf(o, "typedef struct Rain_%s Rain_%s;\n",
                prog->structs[i].name, prog->structs[i].name);
        for (uint32_t f = 0u; f < prog->structs[i].field_count; f++) {
            scan_type_arenas(tc, prog->structs[i].fields[f].type_ref);
        }
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        fprintf(o, "typedef enum {");
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            fprintf(o, "%s RainTag_%s_%s = %u", v == 0u ? "" : ",",
                    ed->name, ed->variants[v].name, v);
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                scan_type_arenas(tc, ed->variants[v].fields[f]);
            }
        }
        fprintf(o, " } RainTag_%s;\n", ed->name);
        fprintf(o, "typedef struct Rain_%s Rain_%s;\n", ed->name, ed->name);
    }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        scan_type_arenas(tc, prog->fns[i].ret_type);
        for (uint32_t p = 0u; p < prog->fns[i].param_count; p++) {
            scan_type_arenas(tc, prog->fns[i].params[p].type_ref);
        }
        scan_block_types(tc, prog->fns[i].body, prog->fns[i].body_count, false);
    }
    for (uint32_t t = 0u; t < prog->test_count; t++) {
        scan_block_types(tc, prog->tests[t].body, prog->tests[t].body_count, false);
    }
    for (uint32_t i = 0u; i < tc->cown_count; i++) {
        const char *tn = tc->cowns[i];
        fprintf(o, "typedef struct Rain_CownCell_%s Rain_CownCell_%s;\n", tn, tn);
        fprintf(o, "typedef Rain_CownCell_%s *Rain_Cown_%s;\n", tn, tn);
    }
}

static void emit_wire_endian_helpers(FILE *o) {
    fprintf(o, "\nstatic inline uint16_t rain_rd_u16_le(const uint8_t *p) {\n");
    fprintf(o, "    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8u));\n}\n");
    fprintf(o, "static inline uint16_t rain_rd_u16_be(const uint8_t *p) {\n");
    fprintf(o, "    return (uint16_t)(((uint16_t)p[0] << 8u) | (uint16_t)p[1]);\n}\n");
    fprintf(o, "static inline uint32_t rain_rd_u32_le(const uint8_t *p) {\n");
    fprintf(o, "    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) |\n");
    fprintf(o, "           ((uint32_t)p[2] << 16u) | ((uint32_t)p[3] << 24u);\n}\n");
    fprintf(o, "static inline uint32_t rain_rd_u32_be(const uint8_t *p) {\n");
    fprintf(o, "    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |\n");
    fprintf(o, "           ((uint32_t)p[2] << 8u) | (uint32_t)p[3];\n}\n");
    fprintf(o, "static inline uint64_t rain_rd_u64_le(const uint8_t *p) {\n");
    fprintf(o, "    return (uint64_t)rain_rd_u32_le(p) |\n");
    fprintf(o, "           ((uint64_t)rain_rd_u32_le(p + 4u) << 32u);\n}\n");
    fprintf(o, "static inline uint64_t rain_rd_u64_be(const uint8_t *p) {\n");
    fprintf(o, "    return ((uint64_t)rain_rd_u32_be(p) << 32u) |\n");
    fprintf(o, "           (uint64_t)rain_rd_u32_be(p + 4u);\n}\n");
    fprintf(o, "static inline void rain_wr_u16_le(uint8_t *p, uint16_t v) {\n");
    fprintf(o, "    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8u);\n}\n");
    fprintf(o, "static inline void rain_wr_u16_be(uint8_t *p, uint16_t v) {\n");
    fprintf(o, "    p[0] = (uint8_t)(v >> 8u); p[1] = (uint8_t)v;\n}\n");
    fprintf(o, "static inline void rain_wr_u32_le(uint8_t *p, uint32_t v) {\n");
    fprintf(o, "    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8u);\n");
    fprintf(o, "    p[2] = (uint8_t)(v >> 16u); p[3] = (uint8_t)(v >> 24u);\n}\n");
    fprintf(o, "static inline void rain_wr_u32_be(uint8_t *p, uint32_t v) {\n");
    fprintf(o, "    p[0] = (uint8_t)(v >> 24u); p[1] = (uint8_t)(v >> 16u);\n");
    fprintf(o, "    p[2] = (uint8_t)(v >> 8u); p[3] = (uint8_t)v;\n}\n");
    fprintf(o, "static inline void rain_wr_u64_le(uint8_t *p, uint64_t v) {\n");
    fprintf(o, "    rain_wr_u32_le(p, (uint32_t)v);\n");
    fprintf(o, "    rain_wr_u32_le(p + 4u, (uint32_t)(v >> 32u));\n}\n");
    fprintf(o, "static inline void rain_wr_u64_be(uint8_t *p, uint64_t v) {\n");
    fprintf(o, "    rain_wr_u32_be(p, (uint32_t)(v >> 32u));\n");
    fprintf(o, "    rain_wr_u32_be(p + 4u, (uint32_t)v);\n}\n");
}

static uint32_t wire_field_bytes(const Program *prog, const TypeRef *ft) {
    StorageWidth sw = storage_width_by_name(ft->name);
    if (sw != SW_NONE) { return storage_width_bytes(sw); }
    return wire_struct_byte_size(prog, find_struct_def(prog, ft->name), 0u);
}

static void emit_wire_enc_dec(FILE *o, const Program *prog, const StructDef *sd) {
    const char *nm = sd->name;
    const char *es = sd->wire_endian == WIRE_BE ? "be" : "le";
    fprintf(o, "\nstatic inline void rain_wire_enc_%s(uint8_t *dst, Rain_%s v) {\n", nm, nm);
    uint32_t off = 0u;
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        const FieldDef *fd = &sd->fields[i];
        StorageWidth sw = storage_width_by_name(fd->type_ref->name);
        if (sw == SW_U8 || sw == SW_I8) {
            fprintf(o, "    dst[%uu] = (uint8_t)v.%s;\n", off, fd->name);
        } else if (sw == SW_U16 || sw == SW_I16) {
            fprintf(o, "    rain_wr_u16_%s(dst + %uu, (uint16_t)v.%s);\n", es, off, fd->name);
        } else if (sw == SW_U32 || sw == SW_I32) {
            fprintf(o, "    rain_wr_u32_%s(dst + %uu, (uint32_t)v.%s);\n", es, off, fd->name);
        } else if (sw == SW_I64) {
            fprintf(o, "    rain_wr_u64_%s(dst + %uu, (uint64_t)v.%s);\n", es, off, fd->name);
        } else {
            fprintf(o, "    rain_wire_enc_%s(dst + %uu, v.%s);\n",
                    fd->type_ref->name, off, fd->name);
        }
        off += wire_field_bytes(prog, fd->type_ref);
    }
    fprintf(o, "}\nstatic inline Rain_%s rain_wire_dec_raw_%s(const uint8_t *src) {\n", nm, nm);
    fprintf(o, "    Rain_%s v; memset(&v, 0, sizeof(v));\n", nm);
    off = 0u;
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        const FieldDef *fd = &sd->fields[i];
        StorageWidth sw = storage_width_by_name(fd->type_ref->name);
        if (sw == SW_U8) { fprintf(o, "    v.%s = src[%uu];\n", fd->name, off); }
        else if (sw == SW_I8) { fprintf(o, "    v.%s = (int8_t)src[%uu];\n", fd->name, off); }
        else if (sw == SW_U16) {
            fprintf(o, "    v.%s = rain_rd_u16_%s(src + %uu);\n", fd->name, es, off);
        } else if (sw == SW_I16) {
            fprintf(o, "    v.%s = (int16_t)rain_rd_u16_%s(src + %uu);\n", fd->name, es, off);
        } else if (sw == SW_U32) {
            fprintf(o, "    v.%s = rain_rd_u32_%s(src + %uu);\n", fd->name, es, off);
        } else if (sw == SW_I32) {
            fprintf(o, "    v.%s = (int32_t)rain_rd_u32_%s(src + %uu);\n", fd->name, es, off);
        } else if (sw == SW_I64) {
            fprintf(o, "    v.%s = (int64_t)rain_rd_u64_%s(src + %uu);\n", fd->name, es, off);
        } else {
            fprintf(o, "    v.%s = rain_wire_dec_raw_%s(src + %uu);\n",
                    fd->name, fd->type_ref->name, off);
        }
        off += wire_field_bytes(prog, fd->type_ref);
    }
    fprintf(o, "    return v;\n}\n");
}

static void emit_wire_struct_ops_one(FILE *o, const Program *prog, const StructDef *sd) {
    const char *nm = sd->name;
    uint32_t total = wire_struct_byte_size(prog, sd, 0u);
    emit_wire_enc_dec(o, prog, sd);
    fprintf(o, "static inline RainRes_%s_Int rain_wire_decode_%s(Rain_Slice s) {\n", nm, nm);
    fprintf(o, "    if (s.len < %uu) return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n",
            total, nm);
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = rain_wire_dec_raw_%s(s.ptr) };\n"
               "}\n", nm, nm);
    fprintf(o, "static inline RainRes_WireView_%s_Int rain_wire_view_checked_%s(Rain_Slice s) {\n",
            nm, nm);
    fprintf(o, "    if (s.len < %uu)\n        return (RainRes_WireView_%s_Int)"
               "{ .is_ok = false, .err = 1 };\n", total, nm);
    fprintf(o, "    return (RainRes_WireView_%s_Int){ .is_ok = true, .ok = { .ptr = s.ptr } };\n"
               "}\n", nm);
    fprintf(o, "static inline RainRes_Unit_Int rain_wire_append_%s("
               "Rain_ByteBuf *b, Rain_%s v) {\n", nm, nm);
    fprintf(o, "    if (!rain_buf_grow(b, %uu))\n        return (RainRes_Unit_Int)"
               "{ .is_ok = false, .err = 2 };\n", total);
    fprintf(o, "    rain_wire_enc_%s(b->data + b->len, v); b->len += %uu;\n", nm, total);
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_wire_to_bytes_%s(Rain_%s v) {\n", nm, nm);
    fprintf(o, "    if (%uu > 1024u) return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n",
            total);
    fprintf(o, "    Rain_Bytes b; memset(&b, 0, sizeof(b));\n");
    fprintf(o, "    rain_wire_enc_%s(b.data, v); b.len = %uu;\n", nm, total);
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = b };\n}\n");
}

static void emit_all_wire_ops(FILE *o, const Program *prog, bool done[], uint32_t idx, uint32_t d) {
    if (done[idx] || d >= 16u) { return; }
    const StructDef *sd = &prog->structs[idx];
    if (sd->wire_endian == WIRE_NONE) { return; }
    done[idx] = true;
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        const TypeRef *ft = sd->fields[f].type_ref;
        if (!is_storage_width_type(ft)) {
            for (uint32_t j = 0u; j < prog->struct_count; j++) {
                if (strcmp(prog->structs[j].name, ft->name) == 0) {
                    emit_all_wire_ops(o, prog, done, j, d + 1u);
                }
            }
        }
    }
    emit_wire_struct_ops_one(o, prog, sd);
}

void emit_runtime_preamble(FILE *o, const Program *prog, DiagList *dl) {
    assert(o != NULL);
    assert(prog != NULL);
    assert(dl != NULL);
    fprintf(o, "#include <stdbool.h>\n#include <stdint.h>\n#include <stdio.h>\n");
    fprintf(o, "#include <stdlib.h>\n#include <string.h>\n#include <limits.h>\n"
               "#include <setjmp.h>\n");
    fprintf(o, "#include <pthread.h>\n#include <sched.h>\n#include <stdatomic.h>\n"
               "#include <time.h>\n");
    fprintf(o, "#include <fcntl.h>\n#include <unistd.h>\n#include <sys/socket.h>\n");
    fprintf(o, "#include <netinet/in.h>\n#include <arpa/inet.h>\n");
    fprintf(o, "#ifdef __APPLE__\n#include <sys/event.h>\n#endif\n\n");
    fprintf(o, "typedef struct { pthread_mutex_t mu; _Atomic uint64_t version; }"
               " Rain_CownHeader;\n");
    emit_sim_core_runtime(o);
    emit_isolate_runtime(o);
    fprintf(o, "typedef struct { uint8_t data[1024]; uint32_t len; } Rain_Bytes;\n");
    fprintf(o, "typedef struct { const uint8_t *ptr; uint32_t len; } Rain_Slice;\n");
    fprintf(o, "typedef struct { const uint8_t *ptr; } Rain_WireView;\n");
    fprintf(o, "typedef struct { uint8_t *data; uint32_t len; uint32_t cap; } Rain_ByteBuf;\n");
    fprintf(o, "typedef struct { int fd; uint16_t port; } Rain_TcpListener;\n");
    fprintf(o, "typedef struct { int fd; } Rain_TcpStream;\n\n");
    TypeCollector tc;
    memset(&tc, 0, sizeof(tc));
    tc.prog = prog;
    tc.dl = dl;
    tc.out = o;
    emit_user_fwd_and_collect(o, prog, &tc);
    emit_slab_container_typedefs(o, &tc);
    emit_all_user_and_result_types(o, prog, &tc);
    emit_math_runtime(o);
    emit_bytes_runtime(o);
    emit_wire_endian_helpers(o);
    emit_sim_io_runtime(o);
    emit_cap_runtime(o);
    emit_sys_runtime(o);
    bool wire_done[RAIN_DECL_COUNT_MAX];
    memset(wire_done, 0, sizeof(wire_done));
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        emit_all_wire_ops(o, prog, wire_done, i, 0u);
    }
    for (uint32_t i = 0u; i < tc.arena_count; i++) {
        emit_arena_ops_for(o, tc.arenas[i]);
    }
    for (uint32_t i = 0u; i < tc.pool_count; i++) {
        emit_pool_ops_for(o, tc.pools[i]);
    }
    for (uint32_t i = 0u; i < tc.list_count; i++) {
        emit_list_ops_for(o, tc.lists[i]);
    }
    fprintf(o, "\n");
}

static void emit_rain_type(FILE *o, const TypeRef *ty) {
    assert(ty != NULL);
    fprintf(o, "%s", ty->name);
    uint32_t ac = type_arg_count(ty);
    if (ac > 0u) {
        fprintf(o, "(");
        for (uint32_t k = 0u; k < ac; k++) {
            if (k > 0u) { fprintf(o, ", "); }
            emit_rain_type(o, type_arg_at(ty, k));
        }
        fprintf(o, ")");
    }
}

static void emit_iface_effects(FILE *o, uint32_t effs) {
    static const struct { uint32_t bit; const char *name; } map[] = {
        {EFF_NET, "Net"}, {EFF_ALLOC, "Alloc"}, {EFF_PANIC, "Panic"},
        {EFF_FILES, "Files"}, {EFF_CLOCK, "Clock"}, {EFF_ENV, "Env"},
        {EFF_STDIO, "Stdio"}, {EFF_FFI, "Ffi"}
    };
    if (effs == 0u) {
        return;
    }
    fprintf(o, " with ");
    bool first = true;
    for (size_t i = 0u; i < sizeof(map) / sizeof(map[0]); i++) {
        if ((effs & map[i].bit) != 0u) {
            fprintf(o, "%s%s", first ? "" : ", ", map[i].name);
            first = false;
        }
    }
}

static void emit_iface_fn(FILE *o, const FnDef *fn) {
    fprintf(o, "extern fn %s", fn->name);
    if (fn->region_param_count > 0u) {
        fprintf(o, "[");
        for (uint32_t r = 0u; r < fn->region_param_count; r++) {
            fprintf(o, "%s%s", r == 0u ? "" : ", ", fn->region_params[r]);
        }
        fprintf(o, "]");
    }
    fprintf(o, "(");
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        const ParamDef *pd = &fn->params[p];
        fprintf(o, "%s%s: ", p == 0u ? "" : ", ", pd->name);
        if (pd->mode == MODE_READ) { fprintf(o, "read"); }
        else if (pd->mode == MODE_INOUT) { fprintf(o, "inout"); }
        else { fprintf(o, "take"); }
        if (pd->mode_region[0] != '\0') { fprintf(o, "[%s]", pd->mode_region); }
        fprintf(o, " ");
        emit_rain_type(o, pd->type_ref);
    }
    fprintf(o, ") -> ");
    emit_rain_type(o, fn->ret_type);
    emit_iface_effects(o, fn->effects);
    fprintf(o, "\n");
}

static void emit_iface_enums_consts(FILE *o, const Program *prog) {
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        if (!ed->is_pub || strcmp(ed->origin_module, prog->module_name) != 0) { continue; }
        fprintf(o, "pub enum %s", ed->name);
        if (ed->type_param_count > 0u) {
            fprintf(o, "[");
            for (uint32_t t = 0u; t < ed->type_param_count; t++) {
                fprintf(o, "%s%s", t == 0u ? "" : ", ", ed->type_params[t]);
            }
            fprintf(o, "]");
        }
        fprintf(o, " {\n");
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            fprintf(o, "    %s", ed->variants[v].name);
            if (ed->variants[v].field_count > 0u) {
                fprintf(o, "(");
                for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                    if (f > 0u) { fprintf(o, ", "); }
                    emit_rain_type(o, ed->variants[v].fields[f]);
                }
                fprintf(o, ")");
            }
            fprintf(o, "%s\n", (v + 1u < ed->variant_count) ? "," : "");
        }
        fprintf(o, "}\n");
    }
    for (uint32_t i = 0u; i < prog->const_count; i++) {
        const ConstDef *cd = &prog->consts[i];
        if (!cd->is_pub || strcmp(cd->origin_module, prog->module_name) != 0) { continue; }
        if (strcmp(cd->type_ref->name, "Int") == 0) {
            if (cd->int_val == INT64_MIN) {
                fprintf(o, "pub const %s: Int = (-9223372036854775807 - 1)\n", cd->name);
            } else {
                fprintf(o, "pub const %s: Int = %lld\n", cd->name, (long long)cd->int_val);
            }
        } else if (strcmp(cd->type_ref->name, "Bool") == 0) {
            fprintf(o, "pub const %s: Bool = %s\n", cd->name, cd->bool_val ? "true" : "false");
        } else if (strcmp(cd->type_ref->name, "Bytes") == 0 &&
                   cd->init != NULL && cd->init->kind == EX_STR) {
            fprintf(o, "pub const %s: Bytes = \"%.*s\"\n", cd->name,
                    (int)cd->init->u.str_lit.length, cd->init->u.str_lit.bytes);
        } else if (strcmp(cd->type_ref->name, "Slice") == 0 &&
                   cd->init != NULL && cd->init->kind == EX_CALL &&
                   cd->init->u.call.arg_count == 1u &&
                   cd->init->u.call.args[0].expr->kind == EX_STR) {
            const Expr *se = cd->init->u.call.args[0].expr;
            fprintf(o, "pub const %s: Slice(static) = str_slice(\"%.*s\")\n", cd->name,
                    (int)se->u.str_lit.length, se->u.str_lit.bytes);
        }
    }
}

bool emit_iface(const Program *prog, const char *out_path, DiagList *dl) {
    assert(prog != NULL);
    assert(dl != NULL);
    FILE *o = (out_path != NULL) ? fopen(out_path, "wb") : stdout;
    if (o == NULL) {
        diag_add(dl, "R901", 1u, 1u, "cannot open output interface file", "check output path");
        return false;
    }
    if (prog->module_name[0] != '\0') {
        fprintf(o, "module %s\n", prog->module_name);
    }
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        if (!sd->is_pub || strcmp(sd->origin_module, prog->module_name) != 0) {
            continue;
        }
        const char *k = (sd->wire_endian == WIRE_LE) ? "wire(le) "
                      : (sd->wire_endian == WIRE_BE) ? "wire(be) "
                      : (sd->kind == SK_VALUE) ? "value "
                      : (sd->kind == SK_LINEAR) ? "linear "
                      : (sd->kind == SK_ARENA) ? "arena " : "";
        fprintf(o, "pub %sstruct %s", k, sd->name);
        if (sd->type_param_count > 0u || sd->region_param_count > 0u) {
            fprintf(o, "[");
            uint32_t emitted = 0u;
            for (uint32_t t = 0u; t < sd->type_param_count; t++) {
                fprintf(o, "%s%s", emitted++ == 0u ? "" : ", ", sd->type_params[t]);
            }
            for (uint32_t r = 0u; r < sd->region_param_count; r++) {
                fprintf(o, "%s%s", emitted++ == 0u ? "" : ", ", sd->region_params[r]);
            }
            fprintf(o, "]");
        }
        fprintf(o, " {\n");
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            fprintf(o, "    %s: ", sd->fields[f].name);
            emit_rain_type(o, sd->fields[f].type_ref);
            fprintf(o, "%s\n", (f + 1u < sd->field_count) ? "," : "");
        }
        fprintf(o, "}\n");
    }
    emit_iface_enums_consts(o, prog);
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (!fn->is_pub || fn->is_extern || strcmp(fn->name, "main") == 0 ||
            strcmp(fn->origin_module, prog->module_name) != 0) {
            continue;
        }
        emit_iface_fn(o, fn);
    }
    if (out_path != NULL) {
        fclose(o);
    }
    return true;
}
