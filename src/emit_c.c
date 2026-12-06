#include "rainc.h"
#include <stdio.h>
#include <string.h>

typedef enum {
    MG_VAL = 0,
    MG_COWN,
    MG_CAP
} ManagedKind;

typedef struct {
    bool is_cown;
    char ctype[128];
    char closer[160];
} CleanupTramp;

enum {
    RAIN_TRAMP_MAX = 256u
};

typedef struct {
    const Program *prog;
    FILE *out;
    uint32_t tmp_id;
    const FnDef *cur_fn;
    char managed_vars[RAIN_MANAGED_COUNT_MAX][RAIN_IDENT_LEN_MAX];
    char managed_closers[RAIN_MANAGED_COUNT_MAX][160];
    ManagedKind managed_kind[RAIN_MANAGED_COUNT_MAX];
    uint32_t managed_cap_id[RAIN_MANAGED_COUNT_MAX];
    uint32_t managed_cu_mark[RAIN_MANAGED_COUNT_MAX];
    uint32_t managed_count;
    char ptr_locals[RAIN_SPAWN_CAP_MAX + RAIN_WHEN_COWN_MAX * 2][RAIN_IDENT_LEN_MAX];
    uint32_t ptr_local_count;
    uint32_t when_lock_ids[RAIN_MANAGED_COUNT_MAX];
    uint32_t when_lock_count;
    uint32_t when_arm_id;
    char when_yield_var[RAIN_IDENT_LEN_MAX];
    uint32_t when_saved_managed;
    uint32_t iso_id;
    char iso_yield_var[RAIN_IDENT_LEN_MAX];
    char iso_yield_ct[128];
    uint32_t iso_saved_managed;
    bool yield_to_isolate;
    uint32_t spawn_seq;
    CleanupTramp tramps[RAIN_TRAMP_MAX];
    uint32_t tramp_count;
} Emitter;

static bool is_ptr_var(const Emitter *em, const char *name) {
    assert(em != NULL);
    assert(name != NULL);
    for (uint32_t i = em->ptr_local_count; i > 0u; i--) {
        if (strcmp(em->ptr_locals[i - 1u], name) == 0) {
            return true;
        }
    }
    if (em->cur_fn == NULL) {
        return false;
    }
    for (uint32_t i = 0u; i < em->cur_fn->param_count; i++) {
        if (strcmp(em->cur_fn->params[i].name, name) == 0) {
            return em->cur_fn->params[i].mode == MODE_INOUT ||
                   em->cur_fn->params[i].mode == MODE_READ;
        }
    }
    return false;
}

static uint32_t find_or_add_tramp(Emitter *em, bool is_cown, const char *ctype,
                                  const char *closer) {
    for (uint32_t i = 0u; i < em->tramp_count; i++) {
        if (em->tramps[i].is_cown == is_cown &&
            strcmp(em->tramps[i].ctype, ctype) == 0 &&
            strcmp(em->tramps[i].closer, closer) == 0) {
            return i;
        }
    }
    assert(em->tramp_count < RAIN_TRAMP_MAX);
    uint32_t id = em->tramp_count++;
    em->tramps[id].is_cown = is_cown;
    strncpy(em->tramps[id].ctype, ctype, sizeof(em->tramps[id].ctype) - 1u);
    strncpy(em->tramps[id].closer, closer, sizeof(em->tramps[id].closer) - 1u);
    return id;
}

static void emit_managed_one(FILE *o, const Emitter *em, uint32_t idx) {
    fprintf(o, "    rain_cleanup_pop_to(_cm_%u);\n", em->managed_cu_mark[idx]);
    if (em->managed_kind[idx] == MG_CAP) {
        fprintf(o, "    g_rain_caps = _prev_caps_%u;\n", em->managed_cap_id[idx]);
    } else if (em->managed_kind[idx] == MG_COWN) {
        fprintf(o, "    (void)pthread_mutex_destroy(&%s.hdr.mu);\n", em->managed_vars[idx]);
        if (em->managed_closers[idx][0] != '\0') {
            fprintf(o, "    %s(%s.val);\n", em->managed_closers[idx], em->managed_vars[idx]);
        }
    } else {
        fprintf(o, "    %s(%s);\n", em->managed_closers[idx], em->managed_vars[idx]);
    }
}

static void emit_managed_cleanups(Emitter *em) {
    assert(em != NULL);
    assert(em->managed_count <= RAIN_MANAGED_COUNT_MAX);
    for (uint32_t i = em->when_lock_count; i > 0u; i--) {
        uint32_t lid = em->when_lock_ids[i - 1u];
        fprintf(em->out, "    rain_cleanup_pop_to(_wcm_%u);\n", lid);
        fprintf(em->out, "    rain_cown_release_all(_wl_%u, _wn_%u);\n", lid, lid);
    }
    for (uint32_t i = em->managed_count; i > 0u; i--) {
        emit_managed_one(em->out, em, i - 1u);
    }
}

static const char *binary_c_op(TokKind op) {
    switch (op) {
        case TK_PLUS: return "+";
        case TK_MINUS: return "-";
        case TK_STAR: return "*";
        case TK_SLASH: return "/";
        case TK_PERCENT: return "%";
        case TK_EQEQ: return "==";
        case TK_BANGEQ: return "!=";
        case TK_LT: return "<";
        case TK_GT: return ">";
        case TK_LE: return "<=";
        case TK_GE: return ">=";
        case TK_AND: return "&&";
        case TK_OR: return "||";
        default: assert(false); return "+";
    }
}

static void emit_expr(Emitter *em, const Expr *e, char out_var[RAIN_IDENT_LEN_MAX]);
static uint32_t decoded_str_len(const char *s, uint32_t raw_len);
static void emit_lvalue_ref(Emitter *em, const Expr *lhs, char out[256], bool *out_is_u8);

static StorageWidth emit_field_sw(const Program *prog, const Expr *fe) {
    if (fe == NULL || fe->kind != EX_FIELD || fe->u.field.base->resolved_type == NULL) {
        return SW_NONE;
    }
    const TypeRef *bt = fe->u.field.base->resolved_type;
    const StructDef *sd = find_struct_def(prog, bt->name);
    if (sd == NULL) { return SW_NONE; }
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (strcmp(sd->fields[i].name, fe->u.field.field_name) == 0) {
            return storage_width_by_name(sd->fields[i].type_ref->name);
        }
    }
    return SW_NONE;
}

static bool is_field_var_chain(const Program *prog, const Expr *e) {
    if (e == NULL) { return false; }
    if (e->kind == EX_VAR) { return !e->is_const_ref; }
    if (e->kind == EX_FIELD) {
        if (e->u.field.base->resolved_type != NULL &&
            strcmp(e->u.field.base->resolved_type->name, "WireView") == 0) {
            return false;
        }
        if (emit_field_sw(prog, e) != SW_NONE) { return false; }
        return is_field_var_chain(prog, e->u.field.base);
    }
    return false;
}

enum {
    RAIN_LREF_BUF = 264
};

static void emit_var_or_addr(Emitter *em, const Expr *arg_expr, char out[RAIN_LREF_BUF]) {
    if (arg_expr->kind == EX_VAR && !arg_expr->is_const_ref) {
        if (is_ptr_var(em, arg_expr->u.var_name)) {
            snprintf(out, RAIN_LREF_BUF, "%s", arg_expr->u.var_name);
        } else {
            snprintf(out, RAIN_LREF_BUF, "&%s", arg_expr->u.var_name);
        }
        return;
    }
    if (arg_expr->kind == EX_FIELD && is_field_var_chain(em->prog, arg_expr)) {
        char lref[256];
        bool u8 = false;
        emit_lvalue_ref(em, arg_expr, lref, &u8);
        snprintf(out, RAIN_LREF_BUF, "&(%s)", lref);
        return;
    }
    char tmp[RAIN_IDENT_LEN_MAX];
    emit_expr(em, arg_expr, tmp);
    snprintf(out, RAIN_LREF_BUF, "&%s", tmp);
}

static bool emit_call_expect_or_result(Emitter *em, const Expr *e, const char *ct,
                                       const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') {
        return false;
    }
    if (strcmp(c, "panic") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, a0);
        fprintf(o, "    rain_trap(%s);\n", a0);
        fprintf(o, "    int %s = 0;\n", out_var);
        return true;
    }
    if (strcmp(c, "str_slice") == 0) {
        const Expr *se = e->u.call.args[0].expr;
        uint32_t dlen = decoded_str_len(se->u.str_lit.bytes, se->u.str_lit.length);
        fprintf(o, "    Rain_Slice %s = { .ptr = (const uint8_t *)\"%.*s\", .len = %uu };\n",
                out_var, (int)se->u.str_lit.length, se->u.str_lit.bytes, dlen);
        return true;
    }
    if (strcmp(c, "expect") == 0 || strcmp(c, "expect_eq") == 0) {
        assert(em->cur_fn != NULL);
        char ret_ct[128];
        c_type_name(em->cur_fn->ret_type, ret_ct);
        if (strcmp(c, "expect") == 0) {
            char a0[RAIN_IDENT_LEN_MAX];
            emit_expr(em, e->u.call.args[0].expr, a0);
            fprintf(o, "    if (!(%s)) {\n", a0);
        } else {
            char a0[RAIN_IDENT_LEN_MAX];
            char a1[RAIN_IDENT_LEN_MAX];
            emit_expr(em, e->u.call.args[0].expr, a0);
            emit_expr(em, e->u.call.args[1].expr, a1);
            fprintf(o, "    if ((%s) != (%s)) {\n", a0, a1);
        }
        emit_managed_cleanups(em);
        fprintf(o, "        %s _fail = { .is_ok = false, .err = %uLL }; return _fail;\n    }\n",
                ret_ct, e->line);
        fprintf(o, "    int %s = 0;\n", out_var);
        return true;
    }
    if (strcmp(c, "is_ok") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, a0);
        fprintf(o, "    bool %s = (%s.is_ok);\n", out_var, a0);
        return true;
    }
    if (strcmp(c, "unwrap_or") == 0 || strcmp(c, "unwrap_err_or") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        char a1[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, a0);
        emit_expr(em, e->u.call.args[1].expr, a1);
        if (strcmp(c, "unwrap_or") == 0) {
            fprintf(o, "    %s %s = (%s.is_ok ? %s.ok : %s);\n", ct, out_var, a0, a0, a1);
        } else {
            fprintf(o, "    %s %s = (!%s.is_ok ? %s.err : %s);\n", ct, out_var, a0, a0, a1);
        }
        return true;
    }
    return false;
}

static bool emit_call_arena(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') {
        return false;
    }
    if (strcmp(c, "cown_new") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        char m[128];
        emit_expr(em, e->u.call.args[0].expr, a0);
        assert(e->resolved_type != NULL);
        assert(e->resolved_type->arg0 != NULL);
        c_mangle_name(e->resolved_type->arg0, m);
        fprintf(o, "    %s %s = rain_cown_new_%s(%s);\n", ct, out_var, m, a0);
        return true;
    }
    if (strcmp(c, "cown_id") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, a0);
        fprintf(o, "    int64_t %s = (int64_t)(uintptr_t)(%s);\n", out_var, a0);
        return true;
    }
    if (strcmp(c, "cown_read") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        char m[128];
        emit_expr(em, e->u.call.args[0].expr, a0);
        const TypeRef *cty = e->u.call.args[0].expr->resolved_type;
        assert(cty != NULL);
        assert(cty->arg0 != NULL);
        c_mangle_name(cty->arg0, m);
        fprintf(o, "    %s %s = rain_cown_read_%s(%s);\n", ct, out_var, m, a0);
        return true;
    }
    if (strcmp(c, "handle_id") == 0 || strcmp(c, "pool_handle_id") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, a0);
        fprintf(o, "    int64_t %s = (int64_t)%s.index;\n", out_var, a0);
        return true;
    }
    if (strcmp(c, "arena_new") == 0 || strcmp(c, "pool_new") == 0) {
        char cap_v[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[1].expr, cap_v);
        const char *tn = e->u.call.args[0].expr->u.type_arg_name;
        fprintf(o, "    %s %s = rain_%s_%s(%s);\n", ct, out_var, c, tn, cap_v);
        return true;
    }
    if (strcmp(c, "arena_free") == 0 || strcmp(c, "arena_len") == 0 ||
        strcmp(c, "arena_push") == 0 || strcmp(c, "arena_get") == 0 ||
        strcmp(c, "arena_set") == 0 || strcmp(c, "arena_remove") == 0 ||
        strcmp(c, "freeze") == 0 || strcmp(c, "frozen_free") == 0 ||
        strcmp(c, "frozen_len") == 0 || strcmp(c, "pool_free") == 0 ||
        strcmp(c, "pool_len") == 0 || strcmp(c, "pool_push") == 0 ||
        strcmp(c, "pool_get") == 0 || strcmp(c, "pool_set") == 0 ||
        strcmp(c, "pool_remove") == 0) {
        const TypeRef *aty = e->u.call.args[0].expr->resolved_type;
        assert(aty != NULL);
        assert(aty->arg0 != NULL);
        const char *tn = aty->arg0->name;
        char av[4][RAIN_LREF_BUF];
        bool by_val = strcmp(c, "arena_free") == 0 ||
                      strcmp(c, "frozen_free") == 0 || strcmp(c, "pool_free") == 0;
        if (by_val) {
            emit_expr(em, e->u.call.args[0].expr, av[0]);
        } else {
            emit_var_or_addr(em, e->u.call.args[0].expr, av[0]);
        }
        for (uint32_t i = 1u; i < e->u.call.arg_count; i++) {
            emit_expr(em, e->u.call.args[i].expr, av[i]);
        }
        fprintf(o, "    %s %s = rain_%s_%s(", ct, out_var, c, tn);
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            fprintf(o, "%s%s", i == 0u ? "" : ", ", av[i]);
        }
        fprintf(o, ");\n");
        return true;
    }
    return false;
}

static bool emit_call_wire(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "wire_size") == 0) {
        const StructDef *sd = find_struct_def(em->prog, e->u.call.args[0].expr->u.type_arg_name);
        uint32_t sz = wire_struct_byte_size(em->prog, sd, 0u);
        fprintf(o, "    int64_t %s = %uLL;\n", out_var, sz);
        return true;
    }
    if (strcmp(c, "wire_view") == 0) {
        char sv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[1].expr, sv);
        fprintf(o, "    Rain_WireView %s = { .ptr = %s.ptr };\n", out_var, sv);
        return true;
    }
    if (strcmp(c, "wire_view_checked") == 0 || strcmp(c, "wire_decode") == 0) {
        char sv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[1].expr, sv);
        const char *tn = e->u.call.args[0].expr->u.type_arg_name;
        fprintf(o, "    %s %s = rain_%s_%s(%s);\n", ct, out_var, c, tn, sv);
        return true;
    }
    if (strcmp(c, "wire_append") == 0) {
        char bp[RAIN_LREF_BUF];
        char vv[RAIN_IDENT_LEN_MAX];
        emit_var_or_addr(em, e->u.call.args[0].expr, bp);
        emit_expr(em, e->u.call.args[1].expr, vv);
        const char *tn = e->u.call.args[1].expr->resolved_type->name;
        fprintf(o, "    %s %s = rain_wire_append_%s(%s, %s);\n", ct, out_var, tn, bp, vv);
        return true;
    }
    if (strcmp(c, "wire_to_bytes") == 0) {
        char vv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, vv);
        const char *tn = e->u.call.args[0].expr->resolved_type->name;
        fprintf(o, "    %s %s = rain_wire_to_bytes_%s(%s);\n", ct, out_var, tn, vv);
        return true;
    }
    return false;
}

static bool emit_call_list(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "list_new") == 0) {
        char cap_v[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[1].expr, cap_v);
        const char *tn = e->u.call.args[0].expr->u.type_arg_name;
        fprintf(o, "    %s %s = rain_list_new_%s(%s);\n", ct, out_var, tn, cap_v);
        return true;
    }
    if (strcmp(c, "list_free") == 0 || strcmp(c, "list_len") == 0 ||
        strcmp(c, "list_cap") == 0 || strcmp(c, "list_clear") == 0 ||
        strcmp(c, "list_push") == 0 || strcmp(c, "list_get") == 0 ||
        strcmp(c, "list_set") == 0 || strcmp(c, "list_pop") == 0) {
        const TypeRef *lty = e->u.call.args[0].expr->resolved_type;
        assert(lty != NULL);
        assert(lty->arg0 != NULL);
        const char *tn = lty->arg0->name;
        char av[4][RAIN_LREF_BUF];
        if (strcmp(c, "list_free") == 0) {
            emit_expr(em, e->u.call.args[0].expr, av[0]);
        } else {
            emit_var_or_addr(em, e->u.call.args[0].expr, av[0]);
        }
        for (uint32_t i = 1u; i < e->u.call.arg_count; i++) {
            emit_expr(em, e->u.call.args[i].expr, av[i]);
        }
        fprintf(o, "    %s %s = rain_%s_%s(", ct, out_var, c, tn);
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            fprintf(o, "%s%s", i == 0u ? "" : ", ", av[i]);
        }
        fprintf(o, ");\n");
        return true;
    }
    return false;
}

static bool builtin_arg_needs_ptr(const char *callee, uint32_t index) {
    if (strcmp(callee, "file_write") == 0 || strcmp(callee, "env_mock_set") == 0 ||
        strcmp(callee, "buf_append_bytes") == 0 || strcmp(callee, "file_write_buf") == 0 ||
        strcmp(callee, "bytes_eq") == 0 || strcmp(callee, "bytes_append") == 0 ||
        strcmp(callee, "tcp_send") == 0 || strcmp(callee, "tcp_send_buf") == 0) {
        return index == 0u || index == 1u;
    }
    if (strcmp(callee, "slice_eq_bytes") == 0) {
        return index == 1u;
    }
    if (index != 0u) { return false; }
    return strcmp(callee, "bytes_len") == 0 || strcmp(callee, "bytes_print") == 0 ||
           strcmp(callee, "bytes_push_byte") == 0 || strcmp(callee, "bytes_slice") == 0 ||
           strcmp(callee, "bytes_byte_at") == 0 || strcmp(callee, "bytes_append_int") == 0 ||
           strcmp(callee, "buf_len") == 0 || strcmp(callee, "buf_cap") == 0 ||
           strcmp(callee, "buf_clear") == 0 || strcmp(callee, "buf_byte_at") == 0 ||
           strcmp(callee, "buf_push_byte") == 0 || strcmp(callee, "buf_append_slice") == 0 ||
           strcmp(callee, "buf_append_int") == 0 || strcmp(callee, "buf_slice") == 0 ||
           strcmp(callee, "file_read_buf") == 0 || strcmp(callee, "tcp_local_port") == 0 ||
           strcmp(callee, "tcp_accept") == 0 || strcmp(callee, "tcp_recv") == 0 ||
           strcmp(callee, "net_loopback_roundtrip") == 0 ||
           strcmp(callee, "tcp_echo_roundtrip") == 0 ||
           strcmp(callee, "file_read") == 0 || strcmp(callee, "file_sync") == 0 ||
           strcmp(callee, "env_get") == 0 || strcmp(callee, "stdio_write") == 0;
}

static void emit_expr_call(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    if (emit_call_expect_or_result(em, e, ct, out_var) ||
        emit_call_arena(em, e, ct, out_var) ||
        emit_call_wire(em, e, ct, out_var) ||
        emit_call_list(em, e, ct, out_var)) {
        return;
    }
    FILE *o = em->out;
    assert(e->u.call.arg_count <= RAIN_ARG_COUNT_MAX);
    char avars[RAIN_ARG_COUNT_MAX][RAIN_LREF_BUF];
    const FnDef *fn = find_fn_def(em->prog, e->u.call.callee_mod, e->u.call.callee);
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        const CallArg *ca = &e->u.call.args[i];
        bool needs_ptr = (fn != NULL && (fn->params[i].mode == MODE_INOUT ||
                                         fn->params[i].mode == MODE_READ)) ||
                         (fn == NULL && builtin_arg_needs_ptr(e->u.call.callee, i));
        if (needs_ptr) {
            emit_var_or_addr(em, ca->expr, avars[i]);
        } else {
            emit_expr(em, ca->expr, avars[i]);
        }
    }
    char sym[160];
    bool is_ffi = (fn != NULL && is_c_ffi_fn(em->prog, fn));
    if (is_ffi) {
        strncpy(sym, fn->name, sizeof(sym) - 1u);
        sym[sizeof(sym) - 1u] = '\0';
    } else if (fn != NULL) {
        c_fn_symbol(em->prog, fn->origin_module, fn->name, sym);
    } else {
        snprintf(sym, sizeof(sym), "rain_%s", e->u.call.callee);
    }
    fprintf(o, "    %s %s = %s(", ct, out_var, sym);
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        bool ffi_bytes = is_ffi && fn->params[i].mode == MODE_READ &&
                         strcmp(fn->params[i].type_ref->name, "Bytes") == 0;
        if (ffi_bytes) {
            fprintf(o, "%s(%s)->data, (%s)->len", i == 0u ? "" : ", ", avars[i], avars[i]);
        } else {
            fprintf(o, "%s%s", i == 0u ? "" : ", ", avars[i]);
        }
    }
    fprintf(o, ");\n");
}

static void emit_expr_binary(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    TokKind op = e->u.binary.op;
    if (op == TK_AND || op == TK_OR) {
        char lv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.binary.lhs, lv);
        fprintf(o, "    bool %s = %s;\n", out_var, op == TK_AND ? "false" : "true");
        fprintf(o, "    if (%s(%s)) {\n", op == TK_AND ? "" : "!", lv);
        char rv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.binary.rhs, rv);
        fprintf(o, "        %s = (%s);\n    }\n", out_var, rv);
        return;
    }
    char lv[RAIN_IDENT_LEN_MAX];
    char rv[RAIN_IDENT_LEN_MAX];
    emit_expr(em, e->u.binary.lhs, lv);
    emit_expr(em, e->u.binary.rhs, rv);
    if (op == TK_PLUS_WRAP) {
        fprintf(o, "    int64_t %s = (int64_t)((uint64_t)(%s) + (uint64_t)(%s));\n",
                out_var, lv, rv);
    } else if (op == TK_MINUS_WRAP) {
        fprintf(o, "    int64_t %s = (int64_t)((uint64_t)(%s) - (uint64_t)(%s));\n",
                out_var, lv, rv);
    } else if (op == TK_STAR_WRAP) {
        fprintf(o, "    int64_t %s = (int64_t)((uint64_t)(%s) * (uint64_t)(%s));\n",
                out_var, lv, rv);
    } else if (op == TK_AMP) {
        fprintf(o, "    int64_t %s = (int64_t)((uint64_t)(%s) & (uint64_t)(%s));\n",
                out_var, lv, rv);
    } else if (op == TK_PIPE) {
        fprintf(o, "    int64_t %s = (int64_t)((uint64_t)(%s) | (uint64_t)(%s));\n",
                out_var, lv, rv);
    } else if (op == TK_CARET) {
        fprintf(o, "    int64_t %s = (int64_t)((uint64_t)(%s) ^ (uint64_t)(%s));\n",
                out_var, lv, rv);
    } else if (op == TK_SHL) {
        fprintf(o, "    int64_t %s = rain_shl(%s, %s);\n", out_var, lv, rv);
    } else if (op == TK_SHR) {
        fprintf(o, "    int64_t %s = rain_shr(%s, %s);\n", out_var, lv, rv);
    } else if (op == TK_SLASH) {
        fprintf(o, "    int64_t %s = rain_div_unchecked(%s, %s);\n", out_var, lv, rv);
    } else if (op == TK_PERCENT) {
        fprintf(o, "    int64_t %s = rain_mod_trap(%s, %s);\n", out_var, lv, rv);
    } else if ((op == TK_PLUS || op == TK_MINUS || op == TK_STAR) &&
               !e->u.binary.arith_proved_safe) {
        const char *fn = (op == TK_PLUS) ? "rain_add_trap"
                       : (op == TK_MINUS) ? "rain_sub_trap" : "rain_mul_trap";
        fprintf(o, "    int64_t %s = %s(%s, %s);\n", out_var, fn, lv, rv);
    } else {
        fprintf(o, "    %s %s = (%s %s %s);\n", ct, out_var, lv, binary_c_op(op), rv);
    }
}

static void emit_expr_compound(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    if (e->kind == EX_BINARY) {
        emit_expr_binary(em, e, ct, out_var);
        return;
    }
    if (e->kind == EX_TRY) {
        assert(em->cur_fn != NULL);
        char iv[RAIN_IDENT_LEN_MAX];
        char ret_ct[128];
        emit_expr(em, e->u.wrap.inner, iv);
        c_type_name(em->cur_fn->ret_type, ret_ct);
        fprintf(o, "    if (!%s.is_ok) {\n", iv);
        emit_managed_cleanups(em);
        fprintf(o, "        %s _err_ret = { .is_ok = false, .err = %s.err };\n", ret_ct, iv);
        fprintf(o, "        return _err_ret;\n    }\n");
        fprintf(o, "    %s %s = %s.ok;\n", ct, out_var, iv);
        return;
    }
    if (e->kind == EX_STRUCT_LIT) {
        assert(e->u.slit.init_count <= RAIN_FIELD_COUNT_MAX);
        const StructDef *sd = find_struct_def(em->prog, e->u.slit.struct_name);
        char fvars[RAIN_FIELD_COUNT_MAX][RAIN_IDENT_LEN_MAX];
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            emit_expr(em, e->u.slit.inits[i].value, fvars[i]);
        }
        fprintf(o, "    %s %s = {", ct, out_var);
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            StorageWidth sw = SW_NONE;
            if (sd != NULL) {
                for (uint32_t j = 0u; j < sd->field_count; j++) {
                    if (strcmp(sd->fields[j].name, e->u.slit.inits[i].name) == 0) {
                        sw = storage_width_by_name(sd->fields[j].type_ref->name);
                        break;
                    }
                }
            }
            if (sw != SW_NONE) {
                fprintf(o, "%s .%s = (%s)(%s)", i == 0u ? "" : ",",
                        e->u.slit.inits[i].name, storage_width_c_type(sw), fvars[i]);
            } else {
                fprintf(o, "%s .%s = %s", i == 0u ? "" : ",", e->u.slit.inits[i].name, fvars[i]);
            }
        }
        fprintf(o, " };\n");
        return;
    }
    if (e->kind == EX_ENUM_LIT) {
        char av[RAIN_VARIANT_ARG_MAX][RAIN_IDENT_LEN_MAX];
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            emit_expr(em, e->u.elit.args[i], av[i]);
        }
        fprintf(o, "    %s %s = { .tag = RainTag_%s_%s",
                ct, out_var, e->u.elit.enum_name, e->u.elit.variant_name);
        if (e->u.elit.arg_count > 0u) {
            fprintf(o, ", .u.%s = {", e->u.elit.variant_name);
            for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
                fprintf(o, "%s ._%u = %s", i == 0u ? "" : ",", i, av[i]);
            }
            fprintf(o, " }");
        }
        fprintf(o, " };\n");
        return;
    }
    emit_expr_call(em, e, ct, out_var);
}

static uint32_t decoded_str_len(const char *s, uint32_t raw_len) {
    uint32_t n = 0u;
    for (uint32_t i = 0u; i < raw_len; i++) {
        if (s[i] == '\\' && i + 1u < raw_len) {
            i += 1u;
        }
        n += 1u;
    }
    return n;
}

static void emit_i64_lit(FILE *o, int64_t v) {
    assert(o != NULL);
    if (v == INT64_MIN) {
        fprintf(o, "INT64_MIN");
    } else {
        fprintf(o, "%lldLL", (long long)v);
    }
}

static void emit_const_value(Emitter *em, const ConstDef *cd, const char *ct, const char *out_var) {
    FILE *o = em->out;
    if (strcmp(cd->type_ref->name, "Int") == 0) {
        fprintf(o, "    int64_t %s = ", out_var);
        emit_i64_lit(o, cd->int_val);
        fprintf(o, ";\n");
    } else if (strcmp(cd->type_ref->name, "Bool") == 0) {
        fprintf(o, "    bool %s = %s;\n", out_var, cd->bool_val ? "true" : "false");
    } else if (cd->init->kind == EX_STR) {
        uint32_t dlen = decoded_str_len(cd->init->u.str_lit.bytes, cd->init->u.str_lit.length);
        fprintf(o, "    Rain_Bytes %s = rain_bytes_lit(\"%.*s\", %uu);\n",
                out_var, (int)cd->init->u.str_lit.length, cd->init->u.str_lit.bytes, dlen);
    } else if (cd->init->kind == EX_CALL && strcmp(cd->init->u.call.callee, "str_slice") == 0) {
        const Expr *se = cd->init->u.call.args[0].expr;
        uint32_t dlen = decoded_str_len(se->u.str_lit.bytes, se->u.str_lit.length);
        fprintf(o, "    Rain_Slice %s = { .ptr = (const uint8_t *)\"%.*s\", .len = %uu };\n",
                out_var, (int)se->u.str_lit.length, se->u.str_lit.bytes, dlen);
    } else {
        fprintf(o, "    %s %s = {0};\n", ct, out_var);
    }
}

static void emit_when_chain(Emitter *em, const WhenArm *arms, uint32_t arm_count,
                            bool has_retry, const char *yield_var, const char *yield_ct);

static void emit_expr_field_read(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    char bv[RAIN_IDENT_LEN_MAX];
    emit_expr(em, e->u.field.base, bv);
    const TypeRef *bt = e->u.field.base->resolved_type;
    if (bt != NULL && strcmp(bt->name, "WireView") == 0 && bt->arg0 != NULL) {
        const StructDef *sd = find_struct_def(em->prog, bt->arg0->name);
        uint32_t off = 0u;
        const FieldDef *fd = NULL;
        assert(sd != NULL);
        bool ok = wire_field_offset(em->prog, sd, e->u.field.field_name, &off, &fd);
        assert(ok && fd != NULL);
        (void)ok;
        StorageWidth sw = storage_width_by_name(fd->type_ref->name);
        const char *es = sd->wire_endian == WIRE_BE ? "be" : "le";
        if (sw == SW_U8) {
            fprintf(o, "    int64_t %s = (int64_t)%s.ptr[%uu];\n", out_var, bv, off);
        } else if (sw == SW_I8) {
            fprintf(o, "    int64_t %s = (int64_t)(int8_t)%s.ptr[%uu];\n", out_var, bv, off);
        } else if (sw == SW_U16) {
            fprintf(o, "    int64_t %s = (int64_t)rain_rd_u16_%s(%s.ptr + %uu);\n",
                    out_var, es, bv, off);
        } else if (sw == SW_I16) {
            fprintf(o, "    int64_t %s = (int64_t)(int16_t)rain_rd_u16_%s(%s.ptr + %uu);\n",
                    out_var, es, bv, off);
        } else if (sw == SW_U32) {
            fprintf(o, "    int64_t %s = (int64_t)rain_rd_u32_%s(%s.ptr + %uu);\n",
                    out_var, es, bv, off);
        } else if (sw == SW_I32) {
            fprintf(o, "    int64_t %s = (int64_t)(int32_t)rain_rd_u32_%s(%s.ptr + %uu);\n",
                    out_var, es, bv, off);
        } else if (sw == SW_I64) {
            fprintf(o, "    int64_t %s = (int64_t)rain_rd_u64_%s(%s.ptr + %uu);\n",
                    out_var, es, bv, off);
        } else {
            fprintf(o, "    Rain_WireView %s = { .ptr = %s.ptr + %uu };\n", out_var, bv, off);
        }
        return;
    }
    if (emit_field_sw(em->prog, e) != SW_NONE) {
        fprintf(o, "    int64_t %s = (int64_t)(%s.%s);\n", out_var, bv, e->u.field.field_name);
        return;
    }
    fprintf(o, "    %s %s = %s.%s;\n", ct, out_var, bv, e->u.field.field_name);
}

static void emit_expr_isolate(Emitter *em, const Expr *e, const char *ct, const char *out_var);

static void emit_expr(Emitter *em, const Expr *e, char out_var[RAIN_IDENT_LEN_MAX]) {
    assert(em != NULL);
    assert(e != NULL);
    assert(e->resolved_type != NULL);
    FILE *o = em->out;
    em->tmp_id += 1u;
    snprintf(out_var, RAIN_IDENT_LEN_MAX, "_t%u", em->tmp_id);
    char ct[128];
    c_type_name(e->resolved_type, ct);
    switch (e->kind) {
        case EX_INT:
            fprintf(o, "    int64_t %s = ", out_var);
            emit_i64_lit(o, e->u.int_value);
            fprintf(o, ";\n");
            return;
        case EX_BOOL:
            fprintf(o, "    bool %s = %s;\n", out_var, e->u.bool_value ? "true" : "false");
            return;
        case EX_UNIT:
            fprintf(o, "    int %s = 0;\n", out_var);
            return;
        case EX_STR: {
            uint32_t dlen = decoded_str_len(e->u.str_lit.bytes, e->u.str_lit.length);
            fprintf(o, "    Rain_Bytes %s = rain_bytes_lit(\"%.*s\", %uu);\n",
                    out_var, (int)e->u.str_lit.length, e->u.str_lit.bytes, dlen);
            return;
        }
        case EX_TYPE_ARG: {
            const ConstDef *cd = find_const_def(em->prog, e->u.type_arg_name);
            assert(cd != NULL);
            emit_const_value(em, cd, ct, out_var);
            return;
        }
        case EX_VAR: {
            if (e->is_const_ref) {
                const ConstDef *cd = find_const_def(em->prog, e->u.var_name);
                assert(cd != NULL);
                emit_const_value(em, cd, ct, out_var);
                return;
            }
            if (is_ptr_var(em, e->u.var_name)) {
                fprintf(o, "    %s %s = (*%s);\n", ct, out_var, e->u.var_name);
            } else {
                fprintf(o, "    %s %s = %s;\n", ct, out_var, e->u.var_name);
            }
            return;
        }
        case EX_FIELD:
            emit_expr_field_read(em, e, ct, out_var);
            return;
        case EX_SUBSLICE: {
            char bp[RAIN_LREF_BUF];
            char sv[RAIN_IDENT_LEN_MAX];
            char ev[RAIN_IDENT_LEN_MAX];
            emit_var_or_addr(em, e->u.subslice.base, bp);
            emit_expr(em, e->u.subslice.start, sv);
            emit_expr(em, e->u.subslice.end, ev);
            const char *bname = e->u.subslice.base->resolved_type->name;
            const char *pfield = strcmp(bname, "Slice") == 0 ? "ptr" : "data";
            fprintf(o, "    Rain_Slice %s = { .ptr = (%s)->%s + (uint32_t)(%s), "
                       ".len = (uint32_t)((%s) - (%s)) };\n", out_var, bp, pfield, sv, ev, sv);
            return;
        }
        case EX_INDEX: {
            char bp[RAIN_IDENT_LEN_MAX];
            char iv[RAIN_IDENT_LEN_MAX];
            emit_var_or_addr(em, e->u.index_expr.base, bp);
            emit_expr(em, e->u.index_expr.index, iv);
            const char *bname = e->u.index_expr.base->resolved_type->name;
            if (strcmp(bname, "Slice") == 0) {
                fprintf(o, "    int64_t %s = (int64_t)(%s)->ptr[%s];\n", out_var, bp, iv);
            } else if (strcmp(bname, "List") == 0) {
                fprintf(o, "    %s %s = (%s)->items[%s];\n", ct, out_var, bp, iv);
            } else if (strcmp(bname, "Arena") == 0 || strcmp(bname, "FrozenArena") == 0) {
                fprintf(o, "    %s %s = (%s)->items[(%s).index];\n", ct, out_var, bp, iv);
            } else {
                fprintf(o, "    int64_t %s = (int64_t)(%s)->data[%s];\n", out_var, bp, iv);
            }
            return;
        }
        case EX_UNARY: {
            char ov[RAIN_IDENT_LEN_MAX];
            emit_expr(em, e->u.unary.operand, ov);
            if (e->u.unary.op == TK_NOT) {
                fprintf(o, "    bool %s = !(%s);\n", out_var, ov);
            } else if (e->u.unary.op == TK_TILDE) {
                fprintf(o, "    int64_t %s = (int64_t)(~(uint64_t)(%s));\n", out_var, ov);
            } else if (e->u.unary.neg_proved_safe) {
                fprintf(o, "    int64_t %s = -(%s);\n", out_var, ov);
            } else {
                fprintf(o, "    int64_t %s = rain_neg_trap(%s);\n", out_var, ov);
            }
            return;
        }
        case EX_OK:
        case EX_ERR: {
            char iv[RAIN_IDENT_LEN_MAX];
            emit_expr(em, e->u.wrap.inner, iv);
            const char *tag = (e->kind == EX_OK) ? "true" : "false";
            const char *fld = (e->kind == EX_OK) ? "ok" : "err";
            fprintf(o, "    %s %s = { .is_ok = %s, .%s = %s };\n", ct, out_var, tag, fld, iv);
            return;
        }
        case EX_WHEN:
            emit_when_chain(em, e->u.when_ex.arms, e->u.when_ex.arm_count,
                            e->u.when_ex.has_retry, out_var, ct);
            return;
        case EX_ISOLATE:
            emit_expr_isolate(em, e, ct, out_var);
            return;
        case EX_BINARY:
        case EX_TRY:
        case EX_STRUCT_LIT:
        case EX_ENUM_LIT:
        case EX_CALL:
            emit_expr_compound(em, e, ct, out_var);
            return;
    }
    assert(false);
}

static void emit_block(Emitter *em, Stmt *const *stmts, uint32_t count);

static void emit_when_arm_setup(Emitter *em, const WhenArm *arm, uint32_t lid, bool multi) {
    FILE *o = em->out;
    uint32_t cnt = arm->cown_count;
    assert(cnt > 0u);
    assert(cnt <= RAIN_WHEN_COWN_MAX);
    fprintf(o, "    {\n");
    for (uint32_t i = 0u; i < cnt; i++) {
        char en[128];
        c_mangle_name(arm->elem_types[i], en);
        const char *cn = arm->cowns[i];
        fprintf(o, is_ptr_var(em, cn) ? "    Rain_Cown_%s _wc_%u_%u = (*%s);\n"
                                      : "    Rain_Cown_%s _wc_%u_%u = %s;\n", en, lid, i, cn);
    }
    fprintf(o, "    Rain_CownHeader *_wh_%u[%u] = {", lid, cnt);
    for (uint32_t i = 0u; i < cnt; i++) {
        fprintf(o, "%s &_wc_%u_%u->hdr", i == 0u ? "" : ",", lid, i);
    }
    fprintf(o, " };\n    Rain_CownHeader *_wl_%u[%u] = {", lid, cnt);
    for (uint32_t i = 0u; i < cnt; i++) {
        fprintf(o, "%s &_wc_%u_%u->hdr", i == 0u ? "" : ",", lid, i);
    }
    fprintf(o, " };\n    bool _wm_%u[%u] = {", lid, cnt);
    for (uint32_t i = 0u; i < cnt; i++) {
        fprintf(o, "%s %s", i == 0u ? "" : ",", arm->is_read[i] ? "false" : "true");
    }
    fprintf(o, " };\n");
    fprintf(o, "    uint32_t _wn_%u = rain_cown_acquire_all(_wl_%u, %uu);\n", lid, lid, cnt);
    fprintf(o, "    Rain_WhenLockCtx _wctx_%u = { _wl_%u, _wn_%u };\n", lid, lid, lid);
    fprintf(o, "    uint32_t _wcm_%u = rain_cleanup_push(rain_cu_when, &_wctx_%u);\n", lid, lid);
    if (multi) { fprintf(o, "    bool _w_did_retry_%u = false;\n", lid); }
}

static void emit_when_arm_finish(FILE *o, uint32_t wid, uint32_t lid, uint32_t cnt, bool multi) {
    if (multi) {
        fprintf(o, "    if (_w_did_retry_%u) {\n", lid);
        fprintf(o, "        for (uint32_t _ri = 0u; _ri < %uu; _ri++) {\n", cnt);
        fprintf(o, "            _w_all_h_%u[_w_all_n_%u] = _wh_%u[_ri];\n", wid, wid, lid);
        fprintf(o, "            _w_all_v_%u[_w_all_n_%u] = atomic_load(&_wh_%u[_ri]->version);\n",
                wid, wid, lid);
        fprintf(o, "            _w_all_n_%u += 1u;\n        }\n", wid);
        fprintf(o, "        rain_cleanup_pop_to(_wcm_%u);\n", lid);
        fprintf(o, "        rain_cown_release_all(_wl_%u, _wn_%u);\n    } else {\n", lid, lid);
        fprintf(o, "        bool _wb_%u = rain_cown_bump_versions(_wh_%u, _wm_%u, %uu);\n",
                lid, lid, lid, cnt);
        fprintf(o, "        rain_cleanup_pop_to(_wcm_%u);\n", lid);
        fprintf(o, "        rain_cown_release_all(_wl_%u, _wn_%u);\n", lid, lid);
        fprintf(o, "        if (_wb_%u) rain_cown_broadcast_if_waiters();\n", lid);
        fprintf(o, "        break;\n    }\n");
    } else {
        fprintf(o, "    bool _wb_%u = rain_cown_bump_versions(_wh_%u, _wm_%u, %uu);\n",
                lid, lid, lid, cnt);
        fprintf(o, "    rain_cleanup_pop_to(_wcm_%u);\n", lid);
        fprintf(o, "    rain_cown_release_all(_wl_%u, _wn_%u);\n", lid, lid);
        fprintf(o, "    if (_wb_%u) rain_cown_broadcast_if_waiters();\n", lid);
    }
    fprintf(o, "    }\n");
}

static void emit_when_arm_body(Emitter *em, const WhenArm *arm, uint32_t wid,
                               uint32_t lid, bool multi_or_retry, const char *yield_var) {
    FILE *o = em->out;
    uint32_t cnt = arm->cown_count;
    assert(em->when_lock_count < RAIN_MANAGED_COUNT_MAX);
    emit_when_arm_setup(em, arm, lid, multi_or_retry);
    uint32_t saved_ptrs = em->ptr_local_count;
    uint32_t prev_arm = em->when_arm_id;
    uint32_t prev_mg = em->when_saved_managed;
    bool prev_yi = em->yield_to_isolate;
    char prev_yv[RAIN_IDENT_LEN_MAX];
    memcpy(prev_yv, em->when_yield_var, sizeof(prev_yv));
    em->when_lock_ids[em->when_lock_count++] = lid;
    em->when_arm_id = lid;
    em->when_saved_managed = em->managed_count;
    em->yield_to_isolate = false;
    snprintf(em->when_yield_var, RAIN_IDENT_LEN_MAX, "%s", yield_var != NULL ? yield_var : "");
    fprintf(o, "    {\n");
    for (uint32_t i = 0u; i < cnt; i++) {
        char ect[128];
        c_type_name(arm->elem_types[i], ect);
        const char *q = arm->is_read[i] ? "const " : "";
        fprintf(o, "    %s%s *%s = &_wc_%u_%u->val;\n", q, ect, arm->cowns[i], lid, i);
        assert(em->ptr_local_count < RAIN_SPAWN_CAP_MAX + RAIN_WHEN_COWN_MAX * 2u);
        strncpy(em->ptr_locals[em->ptr_local_count++], arm->cowns[i], RAIN_IDENT_LEN_MAX - 1u);
    }
    emit_block(em, arm->body, arm->body_count);
    fprintf(o, "    }\n");
    em->ptr_local_count = saved_ptrs;
    em->when_lock_count -= 1u;
    em->when_arm_id = prev_arm;
    em->when_saved_managed = prev_mg;
    em->yield_to_isolate = prev_yi;
    memcpy(em->when_yield_var, prev_yv, sizeof(prev_yv));
    if (multi_or_retry || yield_var != NULL) {
        fprintf(o, "    _rain_when_end_%u: ;\n", lid);
    }
    emit_when_arm_finish(o, wid, lid, cnt, multi_or_retry);
}

static void emit_when_chain(Emitter *em, const WhenArm *arms, uint32_t arm_count,
                            bool has_retry, const char *yield_var, const char *yield_ct) {
    FILE *o = em->out;
    uint32_t wid = ++em->tmp_id;
    bool multi = arm_count > 1u || has_retry;
    uint32_t max_w = RAIN_WHEN_ARM_MAX * RAIN_WHEN_COWN_MAX;
    if (yield_var != NULL) {
        fprintf(o, "    %s %s; memset(&%s, 0, sizeof(%s));\n",
                yield_ct, yield_var, yield_var, yield_var);
    }
    if (!multi) {
        emit_when_arm_body(em, &arms[0], wid, ++em->tmp_id, false, yield_var);
        return;
    }
    fprintf(o, "    for (;;) {\n");
    fprintf(o, "    Rain_CownHeader *_w_all_h_%u[%u];\n", wid, max_w);
    fprintf(o, "    uint64_t _w_all_v_%u[%u];\n", wid, max_w);
    fprintf(o, "    uint32_t _w_all_n_%u = 0u;\n", wid);
    for (uint32_t a = 0u; a < arm_count; a++) {
        emit_when_arm_body(em, &arms[a], wid, ++em->tmp_id, true, yield_var);
    }
    fprintf(o, "    rain_cown_wait_versions(_w_all_h_%u, _w_all_v_%u, _w_all_n_%u);\n",
            wid, wid, wid);
    fprintf(o, "    }\n");
}

static void emit_expr_isolate(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    uint32_t iid = ++em->tmp_id;
    fprintf(o, "    %s %s; memset(&%s, 0, sizeof(%s));\n", ct, out_var, out_var, out_var);
    fprintf(o, "    {\n    uint32_t _iso_i_%u = g_rain_isolate_top++;\n", iid);
    fprintf(o, "    if (_iso_i_%u >= RAIN_ISOLATE_MAX) abort();\n", iid);
    fprintf(o, "    g_rain_isolates[_iso_i_%u].cleanup_mark = g_rain_cleanup_top;\n", iid);
    fprintf(o, "    g_rain_isolates[_iso_i_%u].trap_code = 0LL;\n", iid);
    fprintf(o, "    if (setjmp(g_rain_isolates[_iso_i_%u].jb) == 0) {\n", iid);
    uint32_t p_id = em->iso_id;
    uint32_t p_mg = em->iso_saved_managed;
    bool p_yi = em->yield_to_isolate;
    char p_yv[RAIN_IDENT_LEN_MAX];
    char p_yc[128];
    memcpy(p_yv, em->iso_yield_var, sizeof(p_yv));
    memcpy(p_yc, em->iso_yield_ct, sizeof(p_yc));
    em->iso_id = iid;
    em->iso_saved_managed = em->managed_count;
    em->yield_to_isolate = true;
    snprintf(em->iso_yield_var, sizeof(em->iso_yield_var), "%s", out_var);
    snprintf(em->iso_yield_ct, sizeof(em->iso_yield_ct), "%s", ct);
    emit_block(em, e->u.isolate_ex.body, e->u.isolate_ex.body_count);
    em->iso_id = p_id;
    em->iso_saved_managed = p_mg;
    em->yield_to_isolate = p_yi;
    memcpy(em->iso_yield_var, p_yv, sizeof(p_yv));
    memcpy(em->iso_yield_ct, p_yc, sizeof(p_yc));
    fprintf(o, "    } else {\n");
    fprintf(o, "        %s = (%s){ .is_ok = false, .err = "
               "g_rain_isolates[_iso_i_%u].trap_code };\n", out_var, ct, iid);
    fprintf(o, "    }\n    if (0) goto _rain_iso_end_%u;\n    _rain_iso_end_%u: ;\n    }\n",
            iid, iid);
}

static void emit_stmt_when(Emitter *em, const Stmt *st) {
    emit_when_chain(em, st->u.when_st.arms, st->u.when_st.arm_count,
                    st->u.when_st.has_retry, NULL, NULL);
}

static void emit_stmt_scope(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    uint32_t scnt = st->u.scope_st.spawn_count;
    assert(scnt <= RAIN_SCOPE_SPAWN_MAX);
    if (scnt == 0u) {
        return;
    }
    uint32_t sid = ++em->tmp_id;
    fprintf(o, "    {\n");
    for (uint32_t s = 0u; s < scnt; s++) {
        const SpawnBlock *sb = &st->u.scope_st.spawns[s];
        fprintf(o, "    Rain_SpawnEnv_%u _senv_%u_%u = { ._caps = g_rain_caps",
                sb->emit_id, sid, s);
        for (uint32_t c = 0u; c < sb->capture_count; c++) {
            const SpawnCapture *cap = &sb->captures[c];
            if (is_ptr_var(em, cap->name)) {
                fprintf(o, ", .%s = %s", cap->name, cap->name);
            } else {
                fprintf(o, ", .%s = &%s", cap->name, cap->name);
            }
        }
        fprintf(o, " };\n");
    }
    fprintf(o, "    void *(*_sfns_%u[%u])(void *) = {", sid, scnt);
    for (uint32_t s = 0u; s < scnt; s++) {
        fprintf(o, "%s rain_spawn_fn_%u", s == 0u ? "" : ",", st->u.scope_st.spawns[s].emit_id);
    }
    fprintf(o, " };\n    void *_sargs_%u[%u] = {", sid, scnt);
    for (uint32_t s = 0u; s < scnt; s++) {
        fprintf(o, "%s &_senv_%u_%u", s == 0u ? "" : ",", sid, s);
    }
    fprintf(o, " };\n    rain_scope_run(_sfns_%u, _sargs_%u, %uu);\n    }\n", sid, sid, scnt);
}

static void emit_stmt_handle(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    const char *eff = st->u.handle_st.effect;
    const char *hnd = st->u.handle_st.handler;
    const char *field = NULL;
    const char *tag = "RAIN_CAP_MOCK";
    if (strcmp(eff, "Net") == 0) {
        field = "net_h";
        if (strcmp(hnd, "Blocking") == 0) { tag = "RAIN_CAP_OS"; }
        else if (strcmp(hnd, "IoUring") == 0) { tag = "RAIN_CAP_EVENT"; }
    } else if (strcmp(eff, "Files") == 0) {
        field = "files_h";
        if (strcmp(hnd, "OsFiles") == 0) { tag = "RAIN_CAP_OS"; }
    } else if (strcmp(eff, "Clock") == 0) {
        field = "clock_h";
        if (strcmp(hnd, "OsClock") == 0) { tag = "RAIN_CAP_OS"; }
    } else if (strcmp(eff, "Env") == 0) {
        field = "env_h";
        if (strcmp(hnd, "OsEnv") == 0) { tag = "RAIN_CAP_OS"; }
    } else if (strcmp(eff, "Stdio") == 0) {
        field = "stdio_h";
        if (strcmp(hnd, "OsStdio") == 0) { tag = "RAIN_CAP_OS"; }
    }
    if (field != NULL) {
        assert(em->managed_count < RAIN_MANAGED_COUNT_MAX);
        uint32_t hid = ++em->tmp_id;
        fprintf(o, "    {\n    Rain_CapCtx _prev_caps_%u = g_rain_caps;\n", hid);
        fprintf(o, "    uint32_t _cm_%u = rain_cleanup_push(rain_cu_cap, &_prev_caps_%u);\n",
                hid, hid);
        fprintf(o, "    g_rain_caps.%s = %s;\n", field, tag);
        uint32_t idx = em->managed_count++;
        em->managed_kind[idx] = MG_CAP;
        em->managed_cap_id[idx] = hid;
        em->managed_cu_mark[idx] = hid;
        emit_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
        em->managed_count -= 1u;
        emit_managed_one(o, em, idx);
        fprintf(o, "    }\n");
        return;
    }
    fprintf(o, "    {\n");
    emit_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
    fprintf(o, "    }\n");
}

static void resolve_closer_sym(const Program *prog, const char *cmod, const char *cfn,
                               const TypeRef *arg_ty, char closer[160]) {
    if (cmod[0] == '\0') {
        if (strcmp(cfn, "arena_free") == 0) {
            assert(arg_ty->arg0 != NULL);
            snprintf(closer, 160, "rain_arena_free_%s", arg_ty->arg0->name);
            return;
        }
        if (strcmp(cfn, "frozen_free") == 0) {
            assert(arg_ty->arg0 != NULL);
            snprintf(closer, 160, "rain_frozen_free_%s", arg_ty->arg0->name);
            return;
        }
        if (strcmp(cfn, "pool_free") == 0) {
            assert(arg_ty->arg0 != NULL);
            snprintf(closer, 160, "rain_pool_free_%s", arg_ty->arg0->name);
            return;
        }
        if (strcmp(cfn, "list_free") == 0) {
            assert(arg_ty->arg0 != NULL);
            snprintf(closer, 160, "rain_list_free_%s", arg_ty->arg0->name);
            return;
        }
        if (strcmp(cfn, "buf_free") == 0 || strcmp(cfn, "tcp_close_listener") == 0 ||
            strcmp(cfn, "tcp_close_stream") == 0) {
            snprintf(closer, 160, "rain_%s", cfn);
            return;
        }
    }
    c_fn_symbol(prog, cmod, cfn, closer);
}

static void emit_lvalue_ref(Emitter *em, const Expr *lhs, char out[256], bool *out_is_u8) {
    *out_is_u8 = false;
    if (lhs->kind == EX_VAR) {
        if (is_ptr_var(em, lhs->u.var_name)) {
            snprintf(out, 256, "(*%s)", lhs->u.var_name);
        } else {
            snprintf(out, 256, "%s", lhs->u.var_name);
        }
        return;
    }
    if (lhs->kind == EX_FIELD) {
        char base[256];
        bool u8 = false;
        emit_lvalue_ref(em, lhs->u.field.base, base, &u8);
        snprintf(out, 256, "(%s).%s", base, lhs->u.field.field_name);
        return;
    }
    char base[256];
    bool u8 = false;
    emit_lvalue_ref(em, lhs->u.index_expr.base, base, &u8);
    char iv[RAIN_IDENT_LEN_MAX];
    emit_expr(em, lhs->u.index_expr.index, iv);
    const char *bn = lhs->u.index_expr.base->resolved_type->name;
    if (strcmp(bn, "List") == 0) {
        snprintf(out, 256, "(%s).items[%s]", base, iv);
    } else if (strcmp(bn, "Arena") == 0) {
        snprintf(out, 256, "(%s).items[(%s).index]", base, iv);
    } else {
        *out_is_u8 = true;
        snprintf(out, 256, "(%s).data[%s]", base, iv);
    }
}

static void emit_stmt_assign_v02(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    char rv[RAIN_IDENT_LEN_MAX];
    emit_expr(em, st->u.assign_st.value, rv);
    char lref[256];
    bool is_u8 = false;
    emit_lvalue_ref(em, st->u.assign_st.lhs, lref, &is_u8);
    StorageWidth lsw = emit_field_sw(em->prog, st->u.assign_st.lhs);
    TokKind op = st->u.assign_st.op;
    if (op == TK_EQ) {
        if (is_u8) {
            if (st->u.assign_st.arith_proved_safe) {
                fprintf(o, "    %s = (uint8_t)(%s);\n", lref, rv);
            } else {
                fprintf(o, "    %s = rain_byte_trap(%s);\n", lref, rv);
            }
        } else if (lsw != SW_NONE) {
            fprintf(o, "    %s = (%s)(%s);\n", lref, storage_width_c_type(lsw), rv);
        } else {
            fprintf(o, "    %s = %s;\n", lref, rv);
        }
        return;
    }
    const char *cur = lref;
    char tmp[RAIN_IDENT_LEN_MAX];
    if (is_u8 || lsw != SW_NONE) {
        snprintf(tmp, sizeof(tmp), "_lv%u", ++em->tmp_id);
        fprintf(o, "    int64_t %s = (int64_t)(%s);\n", tmp, lref);
        cur = tmp;
    }
    char nv[RAIN_IDENT_LEN_MAX];
    snprintf(nv, sizeof(nv), "_av%u", ++em->tmp_id);
    if (op == TK_PLUS_WRAP_EQ) {
        fprintf(o, "    int64_t %s = (int64_t)((uint64_t)(%s) + (uint64_t)(%s));\n", nv, cur, rv);
    } else if (op == TK_MINUS_WRAP_EQ) {
        fprintf(o, "    int64_t %s = (int64_t)((uint64_t)(%s) - (uint64_t)(%s));\n", nv, cur, rv);
    } else if (st->u.assign_st.arith_proved_safe) {
        fprintf(o, "    int64_t %s = ((%s) %s (%s));\n",
                nv, cur, op == TK_PLUSEQ ? "+" : "-", rv);
    } else {
        fprintf(o, "    int64_t %s = %s(%s, %s);\n",
                nv, op == TK_PLUSEQ ? "rain_add_trap" : "rain_sub_trap", cur, rv);
    }
    if (is_u8) {
        bool wrap_op = (op == TK_PLUS_WRAP_EQ || op == TK_MINUS_WRAP_EQ);
        if (wrap_op || st->u.assign_st.arith_proved_safe) {
            fprintf(o, "    %s = (uint8_t)(%s);\n", lref, nv);
        } else {
            fprintf(o, "    %s = rain_byte_trap(%s);\n", lref, nv);
        }
    } else if (lsw != SW_NONE) {
        fprintf(o, "    %s = (%s)(%s);\n", lref, storage_width_c_type(lsw), nv);
    } else {
        fprintf(o, "    %s = %s;\n", lref, nv);
    }
}

static void emit_stmt_match(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    char sv[RAIN_IDENT_LEN_MAX];
    emit_expr(em, st->u.match_st.scrutinee, sv);
    bool has_wild = false;
    fprintf(o, "    {\n");
    for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
        const MatchArm *arm = &st->u.match_st.arms[i];
        const char *pfx = (i == 0u) ? "if" : "else if";
        if (arm->kind == PAT_WILD) {
            has_wild = true;
            fprintf(o, "    %s {\n", i == 0u ? "if (true)" : "else");
        } else if (arm->kind == PAT_INT) {
            fprintf(o, "    %s (%s == ", pfx, sv);
            emit_i64_lit(o, arm->int_val);
            fprintf(o, ") {\n");
        } else if (arm->kind == PAT_BOOL) {
            fprintf(o, "    %s (%s == %s) {\n", pfx, sv, arm->bool_val ? "true" : "false");
        } else if (arm->kind == PAT_OK || arm->kind == PAT_ERR) {
            fprintf(o, "    %s (%s%s.is_ok) {\n", pfx, arm->kind == PAT_OK ? "" : "!", sv);
            if (!arm->is_discard[0]) {
                char ct[128];
                c_type_name(arm->bind_types[0], ct);
                fprintf(o, "        %s %s = %s.%s;\n", ct, arm->binds[0], sv,
                        arm->kind == PAT_OK ? "ok" : "err");
            }
        } else {
            fprintf(o, "    %s (%s.tag == RainTag_%s_%s) {\n",
                    pfx, sv, arm->enum_name, arm->variant_name);
            for (uint32_t b = 0u; b < arm->bind_count; b++) {
                if (!arm->is_discard[b]) {
                    char ct[128];
                    c_type_name(arm->bind_types[b], ct);
                    fprintf(o, "        %s %s = %s.u.%s._%u;\n",
                            ct, arm->binds[b], sv, arm->variant_name, b);
                }
            }
        }
        emit_block(em, arm->body, arm->body_count);
        fprintf(o, "    }\n");
    }
    if (!has_wild && st->u.match_st.arm_count > 0u) {
        fprintf(o, "    else { __builtin_unreachable(); }\n");
    }
    fprintf(o, "    }\n");
}

static void emit_stmt_with_cown(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    assert(em->managed_count < RAIN_MANAGED_COUNT_MAX);
    char iv[RAIN_IDENT_LEN_MAX];
    char m[128];
    char cell_name[RAIN_IDENT_LEN_MAX];
    char closer[160] = "";
    uint32_t cid = ++em->tmp_id;
    emit_expr(em, st->u.with_cown_st.init, iv);
    c_mangle_name(st->u.with_cown_st.payload_type, m);
    snprintf(cell_name, sizeof(cell_name), "_cc_%u", cid);
    if (st->u.with_cown_st.has_close) {
        resolve_closer_sym(em->prog, st->u.with_cown_st.close_mod,
                           st->u.with_cown_st.close_fn,
                           st->u.with_cown_st.payload_type, closer);
    }
    fprintf(o, "    {\n    Rain_CownCell_%s %s;\n", m, cell_name);
    fprintf(o, "    (void)pthread_mutex_init(&%s.hdr.mu, NULL);\n", cell_name);
    fprintf(o, "    atomic_init(&%s.hdr.version, 0ull);\n", cell_name);
    fprintf(o, "    %s.val = %s;\n", cell_name, iv);
    fprintf(o, "    Rain_Cown_%s %s = &%s;\n", m, st->u.with_cown_st.name, cell_name);
    uint32_t tid = find_or_add_tramp(em, true, m, closer);
    uint32_t cm = ++em->tmp_id;
    fprintf(o, "    uint32_t _cm_%u = rain_cleanup_push(rain_cu_t_%u, &%s);\n",
            cm, tid, cell_name);
    uint32_t idx = em->managed_count++;
    strncpy(em->managed_vars[idx], cell_name, RAIN_IDENT_LEN_MAX - 1u);
    strncpy(em->managed_closers[idx], closer, sizeof(em->managed_closers[idx]) - 1u);
    em->managed_kind[idx] = MG_COWN;
    em->managed_cu_mark[idx] = cm;
    emit_block(em, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
    em->managed_count -= 1u;
    emit_managed_one(o, em, idx);
    fprintf(o, "    }\n");
}

static void emit_stmt_control(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    if (st->kind == ST_WHEN) { emit_stmt_when(em, st); return; }
    if (st->kind == ST_SCOPE) { emit_stmt_scope(em, st); return; }
    if (st->kind == ST_HANDLE) { emit_stmt_handle(em, st); return; }
    if (st->kind == ST_MATCH) { emit_stmt_match(em, st); return; }
    if (st->kind == ST_WITH_COWN) { emit_stmt_with_cown(em, st); return; }
    if (st->kind == ST_DEFER) {
        assert(em->managed_count < RAIN_MANAGED_COUNT_MAX);
        char closer[160];
        char dct[128];
        resolve_closer_sym(em->prog, st->u.defer_st.close_mod, st->u.defer_st.close_fn,
                           st->u.defer_st.arg_type, closer);
        c_type_name(st->u.defer_st.arg_type, dct);
        uint32_t tid = find_or_add_tramp(em, false, dct, closer);
        uint32_t cm = ++em->tmp_id;
        fprintf(o, "    uint32_t _cm_%u = rain_cleanup_push(rain_cu_t_%u, &%s);\n",
                cm, tid, st->u.defer_st.close_arg);
        uint32_t idx = em->managed_count++;
        strncpy(em->managed_vars[idx], st->u.defer_st.close_arg, RAIN_IDENT_LEN_MAX - 1u);
        strncpy(em->managed_closers[idx], closer, sizeof(em->managed_closers[idx]) - 1u);
        em->managed_kind[idx] = MG_VAL;
        em->managed_cu_mark[idx] = cm;
        return;
    }
    if (st->kind == ST_RETRY) {
        for (uint32_t i = em->managed_count; i > em->when_saved_managed; i--) {
            emit_managed_one(o, em, i - 1u);
        }
        fprintf(o, "    _w_did_retry_%u = true; goto _rain_when_end_%u;\n",
                em->when_arm_id, em->when_arm_id);
        return;
    }
    if (st->kind == ST_YIELD) {
        char yv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, st->u.yield_st.value, yv);
        if (em->yield_to_isolate) {
            fprintf(o, "    %s = (%s){ .is_ok = true, .ok = %s };\n",
                    em->iso_yield_var, em->iso_yield_ct, yv);
            for (uint32_t i = em->managed_count; i > em->iso_saved_managed; i--) {
                emit_managed_one(o, em, i - 1u);
            }
            fprintf(o, "    g_rain_isolate_top -= 1u;\n");
            fprintf(o, "    goto _rain_iso_end_%u;\n", em->iso_id);
        } else {
            fprintf(o, "    %s = %s;\n", em->when_yield_var, yv);
            for (uint32_t i = em->managed_count; i > em->when_saved_managed; i--) {
                emit_managed_one(o, em, i - 1u);
            }
            fprintf(o, "    goto _rain_when_end_%u;\n", em->when_arm_id);
        }
        return;
    }
    if (st->kind == ST_IF) {
        char cv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, st->u.if_st.cond, cv);
        fprintf(o, "    if (%s) {\n", cv);
        emit_block(em, st->u.if_st.then_stmts, st->u.if_st.then_count);
        fprintf(o, "    }");
        if (st->u.if_st.else_count > 0u) {
            fprintf(o, " else {\n");
            emit_block(em, st->u.if_st.else_stmts, st->u.if_st.else_count);
            fprintf(o, "    }");
        }
        fprintf(o, "\n");
        return;
    }
    if (st->kind == ST_WHILE) {
        fprintf(o, "    for (;;) {\n");
        char cv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, st->u.while_st.cond, cv);
        fprintf(o, "        if (!%s) break;\n", cv);
        emit_block(em, st->u.while_st.body, st->u.while_st.body_count);
        fprintf(o, "    }\n");
        return;
    }
    if (st->kind == ST_WITH) {
        assert(em->managed_count < RAIN_MANAGED_COUNT_MAX);
        char iv[RAIN_IDENT_LEN_MAX];
        char ct[128];
        char closer[160];
        emit_expr(em, st->u.with_st.init, iv);
        c_type_name(st->u.with_st.inferred_type, ct);
        resolve_closer_sym(em->prog, st->u.with_st.close_mod, st->u.with_st.close_fn,
                           st->u.with_st.inferred_type, closer);
        uint32_t tid = find_or_add_tramp(em, false, ct, closer);
        uint32_t cm = ++em->tmp_id;
        fprintf(o, "    {\n    %s %s = %s;\n", ct, st->u.with_st.name, iv);
        fprintf(o, "    uint32_t _cm_%u = rain_cleanup_push(rain_cu_t_%u, &%s);\n",
                cm, tid, st->u.with_st.name);
        uint32_t idx = em->managed_count++;
        strncpy(em->managed_vars[idx], st->u.with_st.name, RAIN_IDENT_LEN_MAX - 1u);
        strncpy(em->managed_closers[idx], closer, sizeof(em->managed_closers[idx]) - 1u);
        em->managed_kind[idx] = MG_VAL;
        em->managed_cu_mark[idx] = cm;
        emit_block(em, st->u.with_st.body, st->u.with_st.body_count);
        em->managed_count -= 1u;
        emit_managed_one(o, em, idx);
        fprintf(o, "    }\n");
        return;
    }
    assert(false);
}

static void emit_stmt(Emitter *em, const Stmt *st) {
    assert(st != NULL);
    FILE *o = em->out;
    switch (st->kind) {
        case ST_LET: {
            char ev[RAIN_IDENT_LEN_MAX];
            char ct[128];
            emit_expr(em, st->u.let_st.init, ev);
            c_type_name(st->u.let_st.inferred_type, ct);
            fprintf(o, "    %s %s = %s;\n", ct, st->u.let_st.name, ev);
            return;
        }
        case ST_UNPACK: {
            char ev[RAIN_IDENT_LEN_MAX];
            emit_expr(em, st->u.unpack_st.init, ev);
            for (uint32_t i = 0u; i < st->u.unpack_st.bind_count; i++) {
                const FieldBind *fb = &st->u.unpack_st.binds[i];
                if (fb->is_discard) {
                    fprintf(o, "    (void)%s.%s;\n", ev, fb->field_name);
                } else {
                    char fct[128];
                    c_type_name(fb->field_type, fct);
                    if (strcmp(fb->field_type->name, "Int") == 0) {
                        fprintf(o, "    int64_t %s = (int64_t)(%s.%s);\n",
                                fb->bind_name, ev, fb->field_name);
                    } else {
                        fprintf(o, "    %s %s = %s.%s;\n", fct, fb->bind_name, ev, fb->field_name);
                    }
                }
            }
            return;
        }
        case ST_ASSIGN:
            emit_stmt_assign_v02(em, st);
            return;
        case ST_DISCARD:
        case ST_CALL: {
            const Expr *ex = (st->kind == ST_DISCARD) ? st->u.discard_st.value
                                                      : st->u.call_st.call_expr;
            char ev[RAIN_IDENT_LEN_MAX];
            emit_expr(em, ex, ev);
            fprintf(o, "    (void)%s;\n", ev);
            return;
        }
        case ST_RETURN: {
            char ev[RAIN_IDENT_LEN_MAX];
            emit_expr(em, st->u.ret_st.value, ev);
            emit_managed_cleanups(em);
            fprintf(o, "    return %s;\n", ev);
            return;
        }
        case ST_IF:
        case ST_WHILE:
        case ST_MATCH:
        case ST_WITH:
        case ST_WITH_COWN:
        case ST_DEFER:
        case ST_WHEN:
        case ST_RETRY:
        case ST_YIELD:
        case ST_SCOPE:
        case ST_HANDLE:
            emit_stmt_control(em, st);
            return;
    }
    assert(false);
}

static void emit_block(Emitter *em, Stmt *const *stmts, uint32_t count) {
    assert(em != NULL);
    uint32_t saved_managed = em->managed_count;
    uint32_t live_n = 0u;
    for (uint32_t index = 0u; index < count; index++) {
        if (stmts[index]->is_dead) { break; }
        emit_stmt(em, stmts[index]);
        live_n = index + 1u;
    }
    const Stmt *last = live_n > 0u ? stmts[live_n - 1u] : NULL;
    bool ended_panic = last != NULL && last->kind == ST_CALL &&
                       last->u.call_st.call_expr->kind == EX_CALL &&
                       last->u.call_st.call_expr->u.call.callee_mod[0] == '\0' &&
                       strcmp(last->u.call_st.call_expr->u.call.callee, "panic") == 0;
    bool ended_jump = last != NULL &&
        (last->kind == ST_RETURN || last->kind == ST_RETRY ||
         last->kind == ST_YIELD || ended_panic);
    while (em->managed_count > saved_managed) {
        em->managed_count -= 1u;
        if (!ended_jump) {
            emit_managed_one(em->out, em, em->managed_count);
        }
    }
}

static void emit_ffi_sig(FILE *o, const FnDef *fn) {
    assert(fn != NULL);
    char rct[128];
    c_type_name(fn->ret_type, rct);
    fprintf(o, "%s %s(", rct, fn->name);
    if (fn->param_count == 0u) {
        fprintf(o, "void");
    } else {
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            const ParamDef *pd = &fn->params[p];
            const char *sep = (p == 0u) ? "" : ", ";
            if (pd->mode == MODE_READ && strcmp(pd->type_ref->name, "Bytes") == 0) {
                fprintf(o, "%sconst uint8_t *%s_ptr, uint32_t %s_len", sep, pd->name, pd->name);
                continue;
            }
            char pct[128];
            c_type_name(pd->type_ref, pct);
            if (pd->mode == MODE_READ) {
                fprintf(o, "%sconst %s *%s", sep, pct, pd->name);
            } else if (pd->mode == MODE_INOUT) {
                fprintf(o, "%s%s *%s", sep, pct, pd->name);
            } else {
                fprintf(o, "%s%s %s", sep, pct, pd->name);
            }
        }
    }
    fprintf(o, ")");
}

static void emit_fn_sig(FILE *o, const Program *prog, const FnDef *fn) {
    assert(fn != NULL);
    char rct[128];
    char sym[160];
    c_type_name(fn->ret_type, rct);
    c_fn_symbol(prog, fn->origin_module, fn->name, sym);
    fprintf(o, "%s %s(", rct, sym);
    if (fn->param_count == 0u) {
        fprintf(o, "void");
    } else {
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            char pct[128];
            c_type_name(fn->params[p].type_ref, pct);
            const char *sep = (p == 0u) ? "" : ", ";
            if (fn->params[p].mode == MODE_READ) {
                fprintf(o, "%sconst %s *%s", sep, pct, fn->params[p].name);
            } else if (fn->params[p].mode == MODE_INOUT) {
                fprintf(o, "%s%s *%s", sep, pct, fn->params[p].name);
            } else {
                fprintf(o, "%s%s %s", sep, pct, fn->params[p].name);
            }
        }
    }
    fprintf(o, ")");
}

static void emit_test_runner(Emitter *em, const Program *prog) {
    FILE *o = em->out;
    TypeRef tu = {"Unit", NULL, NULL, {NULL}, 0u};
    TypeRef ti = {"Int", NULL, NULL, {NULL}, 0u};
    TypeRef tres = {"Result", &tu, &ti, {NULL}, 0u};
    FnDef synth;
    memset(&synth, 0, sizeof(synth));
    synth.ret_type = &tres;
    for (uint32_t i = 0u; i < prog->test_count; i++) {
        em->cur_fn = &synth;
        em->managed_count = 0u;
        fprintf(o, "static RainRes_Unit_Int rain_test_%u(void) {\n", i);
        emit_block(em, prog->tests[i].body, prog->tests[i].body_count);
        assert(em->managed_count == 0u);
        fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n\n");
    }
    fprintf(o, "int main(void) {\n");
    fprintf(o, "    uint32_t passed = 0u; uint32_t failed = 0u;\n");
    fprintf(o, "    printf(\"{\\\"module\\\":\\\"%s\\\",\\\"tests\\\":[\");\n", prog->module_name);
    for (uint32_t i = 0u; i < prog->test_count; i++) {
        fprintf(o, "    {\n        RainRes_Unit_Int r = rain_test_%u();\n", i);
        fprintf(o, "        if (r.is_ok) passed += 1u; else failed += 1u;\n");
        fprintf(o, "        printf(\"%s{\\\"name\\\":\\\"%s\\\",\\\"ok\\\":%%s,"
                   "\\\"code\\\":%%lld}\",\n"
                   "               r.is_ok ? \"true\" : \"false\","
                   " r.is_ok ? 0LL : (long long)r.err);\n    }\n",
                i == 0u ? "" : ",", prog->tests[i].name);
    }
    fprintf(o, "    printf(\"],\\\"ok\\\":%%s,\\\"passed\\\":%%u,\\\"failed\\\":%%u}\\n\","
               " failed == 0u ? \"true\" : \"false\", passed, failed);\n");
    fprintf(o, "    return failed == 0u ? 0 : 1;\n}\n");
}

static void emit_spawn_helpers_in_block(Emitter *em, Stmt *const *stmts, uint32_t count) {
    FILE *o = em->out;
    for (uint32_t i = 0u; i < count; i++) {
        Stmt *st = stmts[i];
        if (st->is_dead) { break; }
        if (st->kind == ST_IF) {
            emit_spawn_helpers_in_block(em, st->u.if_st.then_stmts, st->u.if_st.then_count);
            emit_spawn_helpers_in_block(em, st->u.if_st.else_stmts, st->u.if_st.else_count);
        } else if (st->kind == ST_WHILE) {
            emit_spawn_helpers_in_block(em, st->u.while_st.body, st->u.while_st.body_count);
        } else if (st->kind == ST_MATCH) {
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                emit_spawn_helpers_in_block(em, st->u.match_st.arms[a].body,
                                            st->u.match_st.arms[a].body_count);
            }
        } else if (st->kind == ST_WITH) {
            emit_spawn_helpers_in_block(em, st->u.with_st.body, st->u.with_st.body_count);
        } else if (st->kind == ST_WITH_COWN) {
            emit_spawn_helpers_in_block(em, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
        } else if (st->kind == ST_WHEN) {
            for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
                emit_spawn_helpers_in_block(em, st->u.when_st.arms[a].body,
                                            st->u.when_st.arms[a].body_count);
            }
        } else if (st->kind == ST_HANDLE) {
            emit_spawn_helpers_in_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
        } else if (st->kind == ST_SCOPE) {
            for (uint32_t s = 0u; s < st->u.scope_st.spawn_count; s++) {
                SpawnBlock *sb = &st->u.scope_st.spawns[s];
                emit_spawn_helpers_in_block(em, sb->body, sb->body_count);
                sb->emit_id = em->spawn_seq++;
                fprintf(o, "typedef struct {\n    Rain_CapCtx _caps;\n");
                for (uint32_t c = 0u; c < sb->capture_count; c++) {
                    char ct[128];
                    c_type_name(sb->captures[c].resolved_type, ct);
                    const char *q = sb->captures[c].is_mut ? "" : "const ";
                    fprintf(o, "    %s%s *%s;\n", q, ct, sb->captures[c].name);
                }
                fprintf(o, "} Rain_SpawnEnv_%u;\n\n", sb->emit_id);
                fprintf(o, "static void *rain_spawn_fn_%u(void *_raw) {\n", sb->emit_id);
                fprintf(o, "    Rain_SpawnEnv_%u *_env = (Rain_SpawnEnv_%u *)_raw;\n",
                        sb->emit_id, sb->emit_id);
                fprintf(o, "    g_rain_caps = _env->_caps;\n");
                const FnDef *saved_fn = em->cur_fn;
                uint32_t saved_ptrs = em->ptr_local_count;
                em->cur_fn = NULL;
                em->ptr_local_count = 0u;
                for (uint32_t c = 0u; c < sb->capture_count; c++) {
                    char ct[128];
                    c_type_name(sb->captures[c].resolved_type, ct);
                    const char *q = sb->captures[c].is_mut ? "" : "const ";
                    const char *nm = sb->captures[c].name;
                    fprintf(o, "    %s%s *%s = _env->%s;\n", q, ct, nm, nm);
                    strncpy(em->ptr_locals[em->ptr_local_count++], nm, RAIN_IDENT_LEN_MAX - 1u);
                }
                emit_block(em, sb->body, sb->body_count);
                em->ptr_local_count = saved_ptrs;
                em->cur_fn = saved_fn;
                fprintf(o, "    return NULL;\n}\n\n");
            }
        }
    }
}

static void collect_tramps_block(Emitter *em, Stmt *const *stmts, uint32_t count);

static void collect_tramps_expr(Emitter *em, const Expr *e) {
    if (e == NULL) { return; }
    if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            collect_tramps_block(em, e->u.when_ex.arms[a].body, e->u.when_ex.arms[a].body_count);
        }
    } else if (e->kind == EX_ISOLATE) {
        collect_tramps_block(em, e->u.isolate_ex.body, e->u.isolate_ex.body_count);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        collect_tramps_expr(em, e->u.wrap.inner);
    } else if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            collect_tramps_expr(em, e->u.call.args[i].expr);
        }
    }
}

static void collect_tramps_block(Emitter *em, Stmt *const *stmts, uint32_t count) {
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        if (st->is_dead) { break; }
        if (st->kind == ST_LET) { collect_tramps_expr(em, st->u.let_st.init); }
        else if (st->kind == ST_ASSIGN) { collect_tramps_expr(em, st->u.assign_st.value); }
        else if (st->kind == ST_DISCARD) { collect_tramps_expr(em, st->u.discard_st.value); }
        else if (st->kind == ST_RETURN) { collect_tramps_expr(em, st->u.ret_st.value); }
        else if (st->kind == ST_YIELD) { collect_tramps_expr(em, st->u.yield_st.value); }
        else if (st->kind == ST_IF) {
            collect_tramps_block(em, st->u.if_st.then_stmts, st->u.if_st.then_count);
            collect_tramps_block(em, st->u.if_st.else_stmts, st->u.if_st.else_count);
        } else if (st->kind == ST_WHILE) {
            collect_tramps_block(em, st->u.while_st.body, st->u.while_st.body_count);
        } else if (st->kind == ST_MATCH) {
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                collect_tramps_block(em, st->u.match_st.arms[a].body,
                                     st->u.match_st.arms[a].body_count);
            }
        } else if (st->kind == ST_HANDLE) {
            collect_tramps_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
        } else if (st->kind == ST_WHEN) {
            for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
                collect_tramps_block(em, st->u.when_st.arms[a].body,
                                     st->u.when_st.arms[a].body_count);
            }
        } else if (st->kind == ST_SCOPE) {
            for (uint32_t s = 0u; s < st->u.scope_st.spawn_count; s++) {
                collect_tramps_block(em, st->u.scope_st.spawns[s].body,
                                     st->u.scope_st.spawns[s].body_count);
            }
        } else if (st->kind == ST_WITH) {
            char ct[128];
            char cl[160];
            c_type_name(st->u.with_st.inferred_type, ct);
            resolve_closer_sym(em->prog, st->u.with_st.close_mod, st->u.with_st.close_fn,
                               st->u.with_st.inferred_type, cl);
            (void)find_or_add_tramp(em, false, ct, cl);
            collect_tramps_expr(em, st->u.with_st.init);
            collect_tramps_block(em, st->u.with_st.body, st->u.with_st.body_count);
        } else if (st->kind == ST_DEFER) {
            char ct[128];
            char cl[160];
            c_type_name(st->u.defer_st.arg_type, ct);
            resolve_closer_sym(em->prog, st->u.defer_st.close_mod, st->u.defer_st.close_fn,
                               st->u.defer_st.arg_type, cl);
            (void)find_or_add_tramp(em, false, ct, cl);
        } else if (st->kind == ST_WITH_COWN) {
            char m[128];
            char cl[160] = "";
            c_mangle_name(st->u.with_cown_st.payload_type, m);
            if (st->u.with_cown_st.has_close) {
                resolve_closer_sym(em->prog, st->u.with_cown_st.close_mod,
                                   st->u.with_cown_st.close_fn,
                                   st->u.with_cown_st.payload_type, cl);
            }
            (void)find_or_add_tramp(em, true, m, cl);
            collect_tramps_expr(em, st->u.with_cown_st.init);
            collect_tramps_block(em, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
        }
    }
}

static void emit_all_cleanup_trampolines(Emitter *em, const Program *prog, EmitMode mode) {
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_extern) {
            collect_tramps_block(em, prog->fns[i].body, prog->fns[i].body_count);
        }
    }
    if (mode == EMIT_TEST) {
        for (uint32_t t = 0u; t < prog->test_count; t++) {
            collect_tramps_block(em, prog->tests[t].body, prog->tests[t].body_count);
        }
    }
    for (uint32_t i = 0u; i < em->tramp_count; i++) {
        const CleanupTramp *tr = &em->tramps[i];
        if (tr->is_cown) {
            fprintf(em->out, "static void rain_cu_t_%u(void *p) {\n", i);
            fprintf(em->out, "    Rain_CownCell_%s *c = (Rain_CownCell_%s *)p;\n",
                    tr->ctype, tr->ctype);
            fprintf(em->out, "    (void)pthread_mutex_destroy(&c->hdr.mu);\n");
            if (tr->closer[0] != '\0') {
                fprintf(em->out, "    (void)%s(c->val);\n", tr->closer);
            }
            fprintf(em->out, "}\n");
        } else {
            fprintf(em->out, "static void rain_cu_t_%u(void *p) { (void)%s(*(%s *)p); }\n",
                    i, tr->closer, tr->ctype);
        }
    }
    if (em->tramp_count > 0u) { fprintf(em->out, "\n"); }
}

static void emit_all_spawn_helpers(Emitter *em, const Program *prog, EmitMode mode) {
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_extern) {
            emit_spawn_helpers_in_block(em, prog->fns[i].body, prog->fns[i].body_count);
        }
    }
    if (mode == EMIT_TEST) {
        for (uint32_t t = 0u; t < prog->test_count; t++) {
            emit_spawn_helpers_in_block(em, prog->tests[t].body, prog->tests[t].body_count);
        }
    }
}

static void emit_user_fn_def(Emitter *em, const FnDef *fn) {
    assert(em != NULL);
    assert(fn != NULL);
    FILE *o = em->out;
    em->cur_fn = fn;
    em->managed_count = 0u;
    bool exported = fn->is_pub && strcmp(fn->name, "main") != 0;
    fprintf(o, "%s", exported ? "" : "static ");
    emit_fn_sig(o, em->prog, fn);
    fprintf(o, " {\n");
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        fprintf(o, "    (void)%s;\n", fn->params[p].name);
    }
    emit_block(em, fn->body, fn->body_count);
    assert(em->managed_count == 0u);
    if (strcmp(fn->ret_type->name, "Unit") == 0) {
        fprintf(o, "    return 0;\n");
    }
    fprintf(o, "}\n\n");
}

bool emit_c17(const Program *prog, const char *out_path, EmitMode mode, DiagList *dl) {
    assert(prog != NULL);
    assert(out_path != NULL);
    assert(dl != NULL);
    FILE *o = fopen(out_path, "wb");
    if (o == NULL) {
        diag_add(dl, "R901", 1u, 1u, "cannot open output C file", "check output path");
        return false;
    }
    emit_runtime_preamble(o, prog, dl);
    if (dl->count > 0u) {
        fclose(o);
        return false;
    }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        bool is_imported = fn->is_extern && fn->origin_module[0] != '\0' &&
                           strcmp(fn->origin_module, prog->module_name) != 0;
        if (is_imported) {
            fprintf(o, "extern ");
            emit_fn_sig(o, prog, fn);
            fprintf(o, ";\n");
        } else if (is_c_ffi_fn(prog, fn)) {
            fprintf(o, "extern ");
            emit_ffi_sig(o, fn);
            fprintf(o, ";\n");
        } else if (!fn->is_extern) {
            bool exported = fn->is_pub && strcmp(fn->name, "main") != 0;
            fprintf(o, "%s", exported ? "" : "static ");
            emit_fn_sig(o, prog, fn);
            fprintf(o, ";\n");
        }
    }
    fprintf(o, "\n");
    Emitter em;
    memset(&em, 0, sizeof(em));
    em.prog = prog;
    em.out = o;
    emit_all_cleanup_trampolines(&em, prog, mode);
    emit_all_spawn_helpers(&em, prog, mode);
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_extern) {
            emit_user_fn_def(&em, &prog->fns[i]);
        }
    }
    if (mode == EMIT_TEST) {
        emit_test_runner(&em, prog);
    } else if (mode == EMIT_BIN) {
        const FnDef *mfn = find_fn_def(prog, "", "main");
        if (mfn != NULL) {
            if (strcmp(mfn->ret_type->name, "Int") == 0) {
                fprintf(o, "int main(int argc, char **argv) { g_rain_argc = argc; "
                           "g_rain_argv = argv; return (int)rain_main(); }\n");
            } else {
                fprintf(o, "int main(int argc, char **argv) { g_rain_argc = argc; "
                           "g_rain_argv = argv; (void)rain_main(); return 0; }\n");
            }
        }
    }
    fclose(o);
    return true;
}
