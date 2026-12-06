#include "rainc.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    const Program *prog;
    FILE *out;
    uint32_t tmp_id;
    const FnDef *cur_fn;
    char managed_vars[RAIN_MANAGED_COUNT_MAX][RAIN_IDENT_LEN_MAX];
    char managed_closers[RAIN_MANAGED_COUNT_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t managed_count;
} Emitter;

static void c_type_name(const TypeRef *ty, char buf[128]) {
    assert(ty != NULL);
    assert(buf != NULL);
    if (strcmp(ty->name, "Int") == 0) {
        strcpy(buf, "int64_t");
    } else if (strcmp(ty->name, "Bool") == 0) {
        strcpy(buf, "bool");
    } else if (strcmp(ty->name, "Unit") == 0) {
        strcpy(buf, "int");
    } else if (strcmp(ty->name, "Result") == 0 && ty->arg0 != NULL && ty->arg1 != NULL) {
        snprintf(buf, 128, "RainRes_%s_%s", ty->arg0->name, ty->arg1->name);
    } else {
        snprintf(buf, 128, "Rain_%s", ty->name);
    }
}

static bool is_ptr_param(const FnDef *fn, const char *name) {
    assert(name != NULL);
    if (fn == NULL) {
        return false;
    }
    for (uint32_t i = 0u; i < fn->param_count; i++) {
        if (strcmp(fn->params[i].name, name) == 0) {
            return fn->params[i].mode == MODE_INOUT || fn->params[i].mode == MODE_READ;
        }
    }
    return false;
}

static const FnDef *find_fn_const(const Program *prog, const char *name) {
    assert(prog != NULL);
    assert(name != NULL);
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (strcmp(prog->fns[i].name, name) == 0) {
            return &prog->fns[i];
        }
    }
    return NULL;
}

static void emit_managed_cleanups(Emitter *em) {
    assert(em != NULL);
    assert(em->managed_count <= RAIN_MANAGED_COUNT_MAX);
    for (uint32_t i = em->managed_count; i > 0u; i--) {
        fprintf(em->out, "    rain_%s(%s);\n",
                em->managed_closers[i - 1u], em->managed_vars[i - 1u]);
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

static void emit_expr_call(Emitter *em, const Expr *e, const char *ct,
                           const char *out_var) {
    FILE *o = em->out;
    if (strcmp(e->u.call.callee, "is_ok") == 0 && e->u.call.arg_count == 1u) {
        char a0[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, a0);
        fprintf(o, "    bool %s = (%s.is_ok);\n", out_var, a0);
        return;
    }
    if ((strcmp(e->u.call.callee, "unwrap_or") == 0 ||
         strcmp(e->u.call.callee, "unwrap_err_or") == 0) && e->u.call.arg_count == 2u) {
        char a0[RAIN_IDENT_LEN_MAX];
        char a1[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, a0);
        emit_expr(em, e->u.call.args[1].expr, a1);
        if (strcmp(e->u.call.callee, "unwrap_or") == 0) {
            fprintf(o, "    %s %s = (%s.is_ok ? %s.ok : %s);\n", ct, out_var, a0, a0, a1);
        } else {
            fprintf(o, "    %s %s = (!%s.is_ok ? %s.err : %s);\n", ct, out_var, a0, a0, a1);
        }
        return;
    }
    assert(e->u.call.arg_count <= RAIN_ARG_COUNT_MAX);
    char avars[RAIN_ARG_COUNT_MAX][RAIN_IDENT_LEN_MAX];
    const FnDef *fn = find_fn_const(em->prog, e->u.call.callee);
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        const CallArg *ca = &e->u.call.args[i];
        bool needs_ptr = fn != NULL &&
                         (fn->params[i].mode == MODE_INOUT || fn->params[i].mode == MODE_READ);
        if (needs_ptr && ca->expr->kind == EX_VAR) {
            if (is_ptr_param(em->cur_fn, ca->expr->u.var_name)) {
                snprintf(avars[i], RAIN_IDENT_LEN_MAX, "%s", ca->expr->u.var_name);
            } else {
                snprintf(avars[i], RAIN_IDENT_LEN_MAX, "&%s", ca->expr->u.var_name);
            }
        } else {
            emit_expr(em, ca->expr, avars[i]);
            if (needs_ptr) {
                char ptr_tmp[RAIN_IDENT_LEN_MAX];
                snprintf(ptr_tmp, sizeof(ptr_tmp), "&%s", avars[i]);
                strncpy(avars[i], ptr_tmp, RAIN_IDENT_LEN_MAX - 1u);
                avars[i][RAIN_IDENT_LEN_MAX - 1u] = '\0';
            }
        }
    }
    fprintf(o, "    %s %s = rain_%s(", ct, out_var, e->u.call.callee);
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        fprintf(o, "%s%s", i == 0u ? "" : ", ", avars[i]);
    }
    fprintf(o, ");\n");
}

static void emit_expr_compound(Emitter *em, const Expr *e, const char *ct,
                               const char *out_var) {
    FILE *o = em->out;
    if (e->kind == EX_BINARY) {
        char lv[RAIN_IDENT_LEN_MAX];
        char rv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.binary.lhs, lv);
        emit_expr(em, e->u.binary.rhs, rv);
        fprintf(o, "    %s %s = (%s %s %s);\n", ct, out_var, lv, binary_c_op(e->u.binary.op), rv);
        return;
    }
    if (e->kind == EX_TRY) {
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
        char fvars[RAIN_FIELD_COUNT_MAX][RAIN_IDENT_LEN_MAX];
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            emit_expr(em, e->u.slit.inits[i].value, fvars[i]);
        }
        fprintf(o, "    %s %s = {", ct, out_var);
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            fprintf(o, "%s .%s = %s", i == 0u ? "" : ",", e->u.slit.inits[i].name, fvars[i]);
        }
        fprintf(o, " };\n");
        return;
    }
    emit_expr_call(em, e, ct, out_var);
}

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
            fprintf(o, "    int64_t %s = %lldLL;\n", out_var, (long long)e->u.int_value);
            return;
        case EX_BOOL:
            fprintf(o, "    bool %s = %s;\n", out_var, e->u.bool_value ? "true" : "false");
            return;
        case EX_VAR:
            if (is_ptr_param(em->cur_fn, e->u.var_name)) {
                fprintf(o, "    %s %s = (*%s);\n", ct, out_var, e->u.var_name);
            } else {
                fprintf(o, "    %s %s = %s;\n", ct, out_var, e->u.var_name);
            }
            return;
        case EX_FIELD: {
            char bv[RAIN_IDENT_LEN_MAX];
            emit_expr(em, e->u.field.base, bv);
            fprintf(o, "    %s %s = %s.%s;\n", ct, out_var, bv, e->u.field.field_name);
            return;
        }
        case EX_UNARY: {
            char ov[RAIN_IDENT_LEN_MAX];
            emit_expr(em, e->u.unary.operand, ov);
            const char *op = (e->u.unary.op == TK_NOT) ? "!" : "-";
            fprintf(o, "    %s %s = %s(%s);\n", ct, out_var, op, ov);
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
        case EX_BINARY:
        case EX_TRY:
        case EX_STRUCT_LIT:
        case EX_CALL:
            emit_expr_compound(em, e, ct, out_var);
            return;
    }
    assert(false);
}

static void emit_block(Emitter *em, Stmt *const *stmts, uint32_t count);

static void emit_stmt_control(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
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
        emit_expr(em, st->u.with_st.init, iv);
        c_type_name(st->u.with_st.inferred_type, ct);
        fprintf(o, "    {\n    %s %s = %s;\n", ct, st->u.with_st.name, iv);
        uint32_t idx = em->managed_count;
        em->managed_count += 1u;
        strncpy(em->managed_vars[idx], st->u.with_st.name, RAIN_IDENT_LEN_MAX - 1u);
        strncpy(em->managed_closers[idx], st->u.with_st.close_fn, RAIN_IDENT_LEN_MAX - 1u);
        emit_block(em, st->u.with_st.body, st->u.with_st.body_count);
        em->managed_count -= 1u;
        fprintf(o, "    rain_%s(%s);\n    }\n", st->u.with_st.close_fn, st->u.with_st.name);
        return;
    }
    fprintf(o, "    {\n");
    emit_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
    fprintf(o, "    }\n");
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
                    fprintf(o, "    %s %s = %s.%s;\n", fct, fb->bind_name, ev, fb->field_name);
                }
            }
            return;
        }
        case ST_ASSIGN: {
            char ev[RAIN_IDENT_LEN_MAX];
            emit_expr(em, st->u.assign_st.value, ev);
            if (is_ptr_param(em->cur_fn, st->u.assign_st.target)) {
                fprintf(o, "    (*%s) = %s;\n", st->u.assign_st.target, ev);
            } else {
                fprintf(o, "    %s = %s;\n", st->u.assign_st.target, ev);
            }
            return;
        }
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
        case ST_WITH:
        case ST_HANDLE:
            emit_stmt_control(em, st);
            return;
    }
    assert(false);
}

static void emit_block(Emitter *em, Stmt *const *stmts, uint32_t count) {
    assert(em != NULL);
    for (uint32_t index = 0u; index < count; index++) {
        emit_stmt(em, stmts[index]);
    }
}

static void collect_result_type(const TypeRef *ty, char seen[RAIN_RESULT_TYPE_MAX][128],
                                uint32_t *seen_count, FILE *o) {
    if (ty == NULL || strcmp(ty->name, "Result") != 0 || ty->arg0 == NULL || ty->arg1 == NULL) {
        return;
    }
    char rname[128];
    c_type_name(ty, rname);
    for (uint32_t i = 0u; i < *seen_count; i++) {
        if (strcmp(seen[i], rname) == 0) {
            return;
        }
    }
    assert(*seen_count < RAIN_RESULT_TYPE_MAX);
    strcpy(seen[*seen_count], rname);
    *seen_count += 1u;
    char a0[128];
    char a1[128];
    c_type_name(ty->arg0, a0);
    c_type_name(ty->arg1, a1);
    fprintf(o, "typedef struct { bool is_ok; %s ok; %s err; } %s;\n", a0, a1, rname);
}

static void emit_fn_sig(FILE *o, const FnDef *fn) {
    assert(fn != NULL);
    char rct[128];
    c_type_name(fn->ret_type, rct);
    fprintf(o, "%s rain_%s(", rct, fn->name);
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

static void emit_runtime_preamble(FILE *o, const Program *prog) {
    fprintf(o, "#include <stdbool.h>\n#include <stdint.h>\n");
    fprintf(o, "#include <stdio.h>\n#include <limits.h>\n\n");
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
    char seen_res[RAIN_RESULT_TYPE_MAX][128];
    uint32_t seen_cnt = 0u;
    TypeRef ti = {"Int", NULL, NULL};
    TypeRef tres_i = {"Result", &ti, &ti};
    collect_result_type(&tres_i, seen_res, &seen_cnt, o);
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        collect_result_type(prog->fns[i].ret_type, seen_res, &seen_cnt, o);
        for (uint32_t p = 0u; p < prog->fns[i].param_count; p++) {
            collect_result_type(prog->fns[i].params[p].type_ref, seen_res, &seen_cnt, o);
        }
    }
    fprintf(o, "\nstatic inline int rain_print_int(int64_t x) {\n");
    fprintf(o, "    printf(\"%%lld\\n\", (long long)x); return 0;\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_div_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    if (b == 0 || (a == INT64_MIN && b == -1))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = a / b };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_add_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0;\n");
    fprintf(o, "    if (__builtin_add_overflow(a, b, &r))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = r };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_sub_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0;\n");
    fprintf(o, "    if (__builtin_sub_overflow(a, b, &r))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = r };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_mul_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0;\n");
    fprintf(o, "    if (__builtin_mul_overflow(a, b, &r))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = r };\n}\n");
    fprintf(o, "static inline int64_t rain_div_unchecked(int64_t a, int64_t b) {\n");
    fprintf(o, "    return a / b;\n}\n\n");
}

bool emit_c17(const Program *prog, const char *out_path, DiagList *dl) {
    assert(prog != NULL);
    assert(out_path != NULL);
    assert(dl != NULL);
    FILE *o = fopen(out_path, "wb");
    if (o == NULL) {
        diag_add(dl, "R901", 1u, 1u, "cannot open output C file", "check output path");
        return false;
    }
    emit_runtime_preamble(o, prog);
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_extern) {
            fprintf(o, "static ");
            emit_fn_sig(o, &prog->fns[i]);
            fprintf(o, ";\n");
        }
    }
    fprintf(o, "\n");
    Emitter em;
    memset(&em, 0, sizeof(em));
    em.prog = prog;
    em.out = o;
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (prog->fns[i].is_extern) {
            continue;
        }
        em.cur_fn = &prog->fns[i];
        em.managed_count = 0u;
        fprintf(o, "static ");
        emit_fn_sig(o, &prog->fns[i]);
        fprintf(o, " {\n");
        emit_block(&em, prog->fns[i].body, prog->fns[i].body_count);
        assert(em.managed_count == 0u);
        if (strcmp(prog->fns[i].ret_type->name, "Unit") == 0) {
            fprintf(o, "    return 0;\n");
        }
        fprintf(o, "}\n\n");
    }
    const FnDef *mfn = find_fn_const(prog, "main");
    if (mfn != NULL) {
        if (strcmp(mfn->ret_type->name, "Int") == 0) {
            fprintf(o, "int main(void) { return (int)rain_main(); }\n");
        } else {
            fprintf(o, "int main(void) { (void)rain_main(); return 0; }\n");
        }
    }
    fclose(o);
    return true;
}
