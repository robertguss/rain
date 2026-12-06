#include "rainc.h"
#include <string.h>

typedef struct {
    char results[RAIN_RESULT_TYPE_MAX][128];
    uint32_t result_count;
    char arenas[RAIN_ARENA_TYPE_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t arena_count;
    char cowns[RAIN_COWN_TYPE_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t cown_count;
    FILE *out;
} TypeCollector;

static void c_mangle_name(const TypeRef *ty, char buf[128]) {
    assert(ty != NULL);
    assert(buf != NULL);
    if (strcmp(ty->name, "Slice") == 0) {
        strcpy(buf, "Slice");
    } else if (strcmp(ty->name, "Arena") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Arena_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Handle") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Handle_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Cown") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Cown_%s", ty->arg0->name);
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
    } else if (strcmp(ty->name, "Arena") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Rain_Arena_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Handle") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Rain_Handle_%s", ty->arg0->name);
    } else if (strcmp(ty->name, "Cown") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "Rain_Cown_%s", ty->arg0->name);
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

static void record_arena_elem(TypeCollector *tc, const char *elem_name) {
    assert(tc != NULL);
    assert(elem_name != NULL);
    for (uint32_t i = 0u; i < tc->arena_count; i++) {
        if (strcmp(tc->arenas[i], elem_name) == 0) {
            return;
        }
    }
    assert(tc->arena_count < RAIN_ARENA_TYPE_MAX);
    strncpy(tc->arenas[tc->arena_count], elem_name, RAIN_IDENT_LEN_MAX - 1u);
    tc->arena_count += 1u;
}

static void emit_result_typedef(TypeCollector *tc, const TypeRef *ty) {
    if (ty == NULL || strcmp(ty->name, "Result") != 0 || ty->arg0 == NULL || ty->arg1 == NULL) {
        return;
    }
    char rname[128];
    c_type_name(ty, rname);
    for (uint32_t i = 0u; i < tc->result_count; i++) {
        if (strcmp(tc->results[i], rname) == 0) {
            return;
        }
    }
    assert(tc->result_count < RAIN_RESULT_TYPE_MAX);
    strcpy(tc->results[tc->result_count], rname);
    tc->result_count += 1u;
    char a0[128];
    char a1[128];
    c_type_name(ty->arg0, a0);
    c_type_name(ty->arg1, a1);
    fprintf(tc->out, "typedef struct { bool is_ok; %s ok; %s err; } %s;\n", a0, a1, rname);
}

static void record_cown_elem(TypeCollector *tc, const char *elem_name) {
    assert(tc != NULL);
    assert(elem_name != NULL);
    for (uint32_t i = 0u; i < tc->cown_count; i++) {
        if (strcmp(tc->cowns[i], elem_name) == 0) {
            return;
        }
    }
    assert(tc->cown_count < RAIN_COWN_TYPE_MAX);
    strncpy(tc->cowns[tc->cown_count], elem_name, RAIN_IDENT_LEN_MAX - 1u);
    tc->cown_count += 1u;
}

static void scan_type_arenas(TypeCollector *tc, const TypeRef *ty) {
    if (ty == NULL) { return; }
    if ((strcmp(ty->name, "Arena") == 0 || strcmp(ty->name, "Handle") == 0) && ty->arg0 != NULL) {
        record_arena_elem(tc, ty->arg0->name);
    }
    if (strcmp(ty->name, "Cown") == 0 && ty->arg0 != NULL) {
        record_cown_elem(tc, ty->arg0->name);
    }
    scan_type_arenas(tc, ty->arg0);
    scan_type_arenas(tc, ty->arg1);
}

static void scan_expr_types(TypeCollector *tc, const Expr *e, bool emit_res) {
    if (e == NULL) { return; }
    if (emit_res) { emit_result_typedef(tc, e->resolved_type); }
    else { scan_type_arenas(tc, e->resolved_type); }
    if (e->kind == EX_FIELD) { scan_expr_types(tc, e->u.field.base, emit_res); }
    else if (e->kind == EX_UNARY) { scan_expr_types(tc, e->u.unary.operand, emit_res); }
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
    }
}

static void scan_block_types(TypeCollector *tc, Stmt *const *stmts, uint32_t count, bool emit_res) {
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        if (st->kind == ST_LET) { scan_expr_types(tc, st->u.let_st.init, emit_res); }
        else if (st->kind == ST_UNPACK) { scan_expr_types(tc, st->u.unpack_st.init, emit_res); }
        else if (st->kind == ST_ASSIGN) { scan_expr_types(tc, st->u.assign_st.value, emit_res); }
        else if (st->kind == ST_DISCARD) { scan_expr_types(tc, st->u.discard_st.value, emit_res); }
        else if (st->kind == ST_RETURN) { scan_expr_types(tc, st->u.ret_st.value, emit_res); }
        else if (st->kind == ST_CALL) { scan_expr_types(tc, st->u.call_st.call_expr, emit_res); }
        else if (st->kind == ST_IF) {
            scan_expr_types(tc, st->u.if_st.cond, emit_res);
            scan_block_types(tc, st->u.if_st.then_stmts, st->u.if_st.then_count, emit_res);
            scan_block_types(tc, st->u.if_st.else_stmts, st->u.if_st.else_count, emit_res);
        } else if (st->kind == ST_WHILE) {
            scan_expr_types(tc, st->u.while_st.cond, emit_res);
            scan_block_types(tc, st->u.while_st.body, st->u.while_st.body_count, emit_res);
        } else if (st->kind == ST_WITH) {
            scan_expr_types(tc, st->u.with_st.init, emit_res);
            scan_block_types(tc, st->u.with_st.body, st->u.with_st.body_count, emit_res);
        } else if (st->kind == ST_WHEN) {
            scan_block_types(tc, st->u.when_st.body, st->u.when_st.body_count, emit_res);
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
    fprintf(o, "    return a / b;\n}\n");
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
    TypeRef et = {"", NULL, NULL};
    strncpy(et.name, tn, RAIN_IDENT_LEN_MAX - 1u);
    c_type_name(&et, ct);
    fprintf(o, "\nstatic inline RainRes_Arena_%s_Int rain_arena_new_%s(int64_t cap) {\n", tn, tn);
    fprintf(o, "    if (cap <= 0 || cap > 65536)\n");
    fprintf(o, "        return (RainRes_Arena_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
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
    fprintf(o, "    if (a->len < a->cap) { slot = a->len++; }\n");
    fprintf(o, "    else { for (uint32_t i = 0u; i < a->cap; i++)"
               " { if (!a->alive[i]) { slot = i; break; } } }\n");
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
}

static void emit_cown_runtime(FILE *o, const TypeCollector *tc) {
    fprintf(o, "\ntypedef struct { pthread_mutex_t mu; } Rain_CownHeader;\n");
    fprintf(o, "static inline void rain_cown_lock_one(Rain_CownHeader *h) {\n");
    fprintf(o, "    for (uint32_t s = 0u; s < 64u; s++) {\n");
    fprintf(o, "        if (pthread_mutex_trylock(&h->mu) == 0) return;\n    }\n");
    fprintf(o, "    (void)pthread_mutex_lock(&h->mu);\n}\n");
    fprintf(o, "static inline uint32_t rain_cown_acquire_all("
               "Rain_CownHeader **ptrs, uint32_t count) {\n");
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
    fprintf(o, "        (void)pthread_mutex_unlock(&ptrs[i - 1u]->mu);\n}\n");
    for (uint32_t i = 0u; i < tc->cown_count; i++) {
        const char *tn = tc->cowns[i];
        char ct[128];
        TypeRef et = {"", NULL, NULL};
        strncpy(et.name, tn, RAIN_IDENT_LEN_MAX - 1u);
        c_type_name(&et, ct);
        fprintf(o, "typedef struct Rain_CownCell_%s { Rain_CownHeader hdr; %s val; } "
                   "Rain_CownCell_%s;\n", tn, ct, tn);
        fprintf(o, "typedef Rain_CownCell_%s *Rain_Cown_%s;\n", tn, tn);
        fprintf(o, "static Rain_CownCell_%s g_rain_cown_pool_%s[1024];\n", tn, tn);
        fprintf(o, "static _Atomic uint32_t g_rain_cown_next_%s = 0u;\n", tn);
        fprintf(o, "static inline Rain_Cown_%s rain_cown_new_%s(%s v) {\n", tn, tn, ct);
        fprintf(o, "    uint32_t slot = atomic_fetch_add(&g_rain_cown_next_%s, 1u);\n", tn);
        fprintf(o, "    if (slot >= 1024u) abort();\n");
        fprintf(o, "    Rain_CownCell_%s *cell = &g_rain_cown_pool_%s[slot];\n", tn, tn);
        fprintf(o, "    (void)pthread_mutex_init(&cell->hdr.mu, NULL);\n");
        fprintf(o, "    cell->val = v; return cell;\n}\n");
    }
}

static void emit_net_runtime(FILE *o) {
    fprintf(o, "\nenum { RAIN_NET_NONE = 0, RAIN_NET_BLOCKING = 1, "
               "RAIN_NET_IOURING = 2, RAIN_NET_MOCKNET = 3 };\n");
    fprintf(o, "static _Thread_local int g_rain_net_handler = RAIN_NET_NONE;\n");
    fprintf(o, "static inline int64_t rain_net_handler_kind(void) {\n");
    fprintf(o, "    return (int64_t)g_rain_net_handler;\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_net_roundtrip_blocking("
               "const Rain_Bytes *in) {\n");
    fprintf(o, "    int fds[2] = {-1, -1};\n");
    fprintf(o, "    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    ssize_t wr = write(fds[0], in->data, in->len);\n");
    fprintf(o, "    if (wr < 0 || (uint32_t)wr != in->len) {\n");
    fprintf(o, "        close(fds[0]); close(fds[1]);\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    Rain_Bytes out; memset(&out, 0, sizeof(out));\n");
    fprintf(o, "    uint32_t got = 0u;\n");
    fprintf(o, "    while (got < in->len) {\n");
    fprintf(o, "        ssize_t n = read(fds[1], out.data + got, in->len - got);\n");
    fprintf(o, "        if (n <= 0) { close(fds[0]); close(fds[1]);\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = false, .err = 3 }; }\n");
    fprintf(o, "        got += (uint32_t)n;\n    }\n");
    fprintf(o, "    out.len = got; close(fds[0]); close(fds[1]);\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_net_roundtrip_evented("
               "const Rain_Bytes *in) {\n");
    fprintf(o, "    int fds[2] = {-1, -1};\n");
    fprintf(o, "    if (socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    (void)fcntl(fds[0], F_SETFL, O_NONBLOCK);\n");
    fprintf(o, "    (void)fcntl(fds[1], F_SETFL, O_NONBLOCK);\n");
    fprintf(o, "    ssize_t wr = write(fds[0], in->data, in->len);\n");
    fprintf(o, "    if (wr < 0 || (uint32_t)wr != in->len) {\n");
    fprintf(o, "        close(fds[0]); close(fds[1]);\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    Rain_Bytes out; memset(&out, 0, sizeof(out));\n");
    fprintf(o, "#ifdef __APPLE__\n");
    fprintf(o, "    int kq = kqueue();\n");
    fprintf(o, "    if (kq < 0) { close(fds[0]); close(fds[1]);\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 4 }; }\n");
    fprintf(o, "    struct kevent ev; EV_SET(&ev, fds[1], EVFILT_READ, EV_ADD | EV_ONESHOT, "
               "0, 0, NULL);\n");
    fprintf(o, "    struct kevent out_ev; (void)kevent(kq, &ev, 1, &out_ev, 1, NULL);\n");
    fprintf(o, "    close(kq);\n");
    fprintf(o, "#endif\n");
    fprintf(o, "    uint32_t got = 0u;\n");
    fprintf(o, "    while (got < in->len) {\n");
    fprintf(o, "        ssize_t n = read(fds[1], out.data + got, in->len - got);\n");
    fprintf(o, "        if (n <= 0) { close(fds[0]); close(fds[1]);\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = false, .err = 3 }; }\n");
    fprintf(o, "        got += (uint32_t)n;\n    }\n");
    fprintf(o, "    out.len = got; close(fds[0]); close(fds[1]);\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_net_loopback_roundtrip("
               "const Rain_Bytes *in) {\n");
    fprintf(o, "    if (g_rain_net_handler == RAIN_NET_MOCKNET)\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = true, .ok = *in };\n");
    fprintf(o, "    if (g_rain_net_handler == RAIN_NET_IOURING)\n");
    fprintf(o, "        return rain_net_roundtrip_evented(in);\n");
    fprintf(o, "    if (g_rain_net_handler == RAIN_NET_BLOCKING)\n");
    fprintf(o, "        return rain_net_roundtrip_blocking(in);\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = false, .err = 9 };\n}\n");
}

static void emit_arena_and_result_decls(FILE *o, const Program *prog, TypeCollector *tc) {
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
    for (uint32_t i = 0u; i < tc->arena_count; i++) {
        const char *tn = tc->arenas[i];
        char ct[128];
        TypeRef et = {"", NULL, NULL};
        strncpy(et.name, tn, RAIN_IDENT_LEN_MAX - 1u);
        c_type_name(&et, ct);
        fprintf(o, "typedef struct { uint32_t index; uint32_t gen; } Rain_Handle_%s;\n", tn);
        fprintf(o, "typedef struct { %s *items; uint32_t *gens; bool *alive;"
                   " uint32_t len; uint32_t alive_count; uint32_t cap; } Rain_Arena_%s;\n",
                ct, tn);
    }
    if (tc->cown_count > 0u) {
        emit_cown_runtime(o, tc);
    }
    TypeRef ti = {"Int", NULL, NULL};
    TypeRef tu = {"Unit", NULL, NULL};
    TypeRef ts = {"Slice", NULL, NULL};
    TypeRef tb = {"Bytes", NULL, NULL};
    TypeRef tri = {"Result", &ti, &ti};
    TypeRef tru = {"Result", &tu, &ti};
    TypeRef trs = {"Result", &ts, &ti};
    TypeRef trb = {"Result", &tb, &ti};
    emit_result_typedef(tc, &tri);
    emit_result_typedef(tc, &tru);
    emit_result_typedef(tc, &trs);
    emit_result_typedef(tc, &trb);
    for (uint32_t i = 0u; i < tc->arena_count; i++) {
        TypeRef et = {"", NULL, NULL};
        strncpy(et.name, tc->arenas[i], RAIN_IDENT_LEN_MAX - 1u);
        TypeRef at = {"Arena", &et, NULL};
        TypeRef ht = {"Handle", &et, NULL};
        TypeRef ra = {"Result", &at, &ti};
        TypeRef rh = {"Result", &ht, &ti};
        TypeRef re = {"Result", &et, &ti};
        emit_result_typedef(tc, &ra);
        emit_result_typedef(tc, &rh);
        emit_result_typedef(tc, &re);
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
}

void emit_runtime_preamble(FILE *o, const Program *prog) {
    assert(o != NULL);
    assert(prog != NULL);
    fprintf(o, "#include <stdbool.h>\n#include <stdint.h>\n#include <stdio.h>\n");
    fprintf(o, "#include <stdlib.h>\n#include <string.h>\n#include <limits.h>\n");
    fprintf(o, "#include <pthread.h>\n#include <stdatomic.h>\n");
    fprintf(o, "#include <fcntl.h>\n#include <unistd.h>\n#include <sys/socket.h>\n");
    fprintf(o, "#ifdef __APPLE__\n#include <sys/event.h>\n#endif\n\n");
    fprintf(o, "typedef struct { uint8_t data[1024]; uint32_t len; } Rain_Bytes;\n");
    fprintf(o, "typedef struct { const uint8_t *ptr; uint32_t len; } Rain_Slice;\n\n");
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        fprintf(o, "typedef struct {\n");
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            char fct[128];
            c_type_name(sd->fields[f].type_ref, fct);
            fprintf(o, "    %s %s;\n", fct, sd->fields[f].name);
        }
        fprintf(o, "} Rain_%s;\n\n", sd->name);
    }
    TypeCollector tc;
    memset(&tc, 0, sizeof(tc));
    tc.out = o;
    emit_arena_and_result_decls(o, prog, &tc);
    emit_math_runtime(o);
    emit_bytes_runtime(o);
    emit_net_runtime(o);
    for (uint32_t i = 0u; i < tc.arena_count; i++) {
        emit_arena_ops_for(o, tc.arenas[i]);
    }
    fprintf(o, "\n");
}

static void emit_rain_type(FILE *o, const TypeRef *ty) {
    assert(ty != NULL);
    fprintf(o, "%s", ty->name);
    if (ty->arg0 != NULL) {
        fprintf(o, "(");
        emit_rain_type(o, ty->arg0);
        if (ty->arg1 != NULL) {
            fprintf(o, ", ");
            emit_rain_type(o, ty->arg1);
        }
        fprintf(o, ")");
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
    if (fn->effects != 0u) {
        fprintf(o, " with ");
        bool first = true;
        if ((fn->effects & EFF_NET) != 0u) { fprintf(o, "Net"); first = false; }
        if ((fn->effects & EFF_ALLOC) != 0u) {
            fprintf(o, "%sAlloc", first ? "" : ", ");
            first = false;
        }
        if ((fn->effects & EFF_PANIC) != 0u) { fprintf(o, "%sPanic", first ? "" : ", "); }
    }
    fprintf(o, "\n");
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
        const char *k = (sd->kind == SK_VALUE) ? "value "
                      : (sd->kind == SK_LINEAR) ? "linear "
                      : (sd->kind == SK_ARENA) ? "arena " : "";
        fprintf(o, "pub %sstruct %s", k, sd->name);
        if (sd->region_param_count > 0u) {
            fprintf(o, "[%s]", sd->region_params[0]);
        }
        fprintf(o, " {\n");
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            fprintf(o, "    %s: ", sd->fields[f].name);
            emit_rain_type(o, sd->fields[f].type_ref);
            fprintf(o, "%s\n", (f + 1u < sd->field_count) ? "," : "");
        }
        fprintf(o, "}\n");
    }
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
