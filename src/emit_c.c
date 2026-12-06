#include "rainc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const Program *prog;
    FILE *out;
    int tmp_id;
    const FnDef *cur_fn;
    char managed_vars[16][64];
    char managed_closers[16][64];
    size_t managed_count;
} Emitter;

static void c_type_name(const TypeRef *ty, char buf[128]) {
    if (strcmp(ty->name, "Int") == 0) {
        strcpy(buf, "int64_t");
    } else if (strcmp(ty->name, "Bool") == 0) {
        strcpy(buf, "bool");
    } else if (strcmp(ty->name, "Unit") == 0) {
        strcpy(buf, "int");
    } else if (strcmp(ty->name, "Result") == 0 && ty->arg0 && ty->arg1) {
        char a0[64], a1[64];
        snprintf(a0, sizeof(a0), "%s", ty->arg0->name);
        snprintf(a1, sizeof(a1), "%s", ty->arg1->name);
        snprintf(buf, 128, "RainRes_%s_%s", a0, a1);
    } else {
        snprintf(buf, 128, "Rain_%s", ty->name);
    }
}

static bool is_ptr_param(const FnDef *fn, const char *name) {
    if (!fn) return false;
    for (size_t i = 0; i < fn->param_count; i++) {
        if (strcmp(fn->params[i].name, name) == 0) {
            return fn->params[i].mode == MODE_INOUT || fn->params[i].mode == MODE_READ;
        }
    }
    return false;
}

static const FnDef *find_fn_const(const Program *p, const char *name) {
    for (size_t i = 0; i < p->fn_count; i++) {
        if (strcmp(p->fns[i].name, name) == 0) return &p->fns[i];
    }
    return NULL;
}

static void emit_managed_cleanups(Emitter *em) {
    for (size_t i = em->managed_count; i > 0; i--) {
        fprintf(em->out, "    rain_%s(%s);\n", em->managed_closers[i - 1], em->managed_vars[i - 1]);
    }
}

static void emit_expr(Emitter *em, const Expr *e, char out_var[64]) {
    FILE *o = em->out;
    int id = ++em->tmp_id;
    snprintf(out_var, 64, "_t%d", id);
    char ct[128];
    c_type_name(e->resolved_ty, ct);

    switch (e->kind) {
        case EX_INT:
            fprintf(o, "    int64_t %s = %lldLL;\n", out_var, (long long)e->u.int_val);
            return;
        case EX_BOOL:
            fprintf(o, "    bool %s = %s;\n", out_var, e->u.bool_val ? "true" : "false");
            return;
        case EX_VAR:
            if (is_ptr_param(em->cur_fn, e->u.var_name)) {
                fprintf(o, "    %s %s = (*%s);\n", ct, out_var, e->u.var_name);
            } else {
                fprintf(o, "    %s %s = %s;\n", ct, out_var, e->u.var_name);
            }
            return;
        case EX_FIELD: {
            char bv[64];
            emit_expr(em, e->u.field.base, bv);
            fprintf(o, "    %s %s = %s.%s;\n", ct, out_var, bv, e->u.field.field_name);
            return;
        }
        case EX_UNARY: {
            char ov[64];
            emit_expr(em, e->u.unary.operand, ov);
            if (e->u.unary.op == TK_NOT) {
                fprintf(o, "    bool %s = !(%s);\n", out_var, ov);
            } else {
                fprintf(o, "    int64_t %s = -(%s);\n", out_var, ov);
            }
            return;
        }
        case EX_BINARY: {
            char lv[64], rv[64];
            emit_expr(em, e->u.binary.lhs, lv);
            emit_expr(em, e->u.binary.rhs, rv);
            const char *op = "+";
            switch (e->u.binary.op) {
                case TK_PLUS: op = "+"; break;
                case TK_MINUS: op = "-"; break;
                case TK_STAR: op = "*"; break;
                case TK_SLASH: op = "/"; break;
                case TK_PERCENT: op = "%"; break;
                case TK_EQEQ: op = "=="; break;
                case TK_BANGEQ: op = "!="; break;
                case TK_LT: op = "<"; break;
                case TK_GT: op = ">"; break;
                case TK_LE: op = "<="; break;
                case TK_GE: op = ">="; break;
                case TK_AND: op = "&&"; break;
                case TK_OR: op = "||"; break;
                default: break;
            }
            fprintf(o, "    %s %s = (%s %s %s);\n", ct, out_var, lv, op, rv);
            return;
        }
        case EX_OK: {
            char iv[64];
            emit_expr(em, e->u.wrap.inner, iv);
            fprintf(o, "    %s %s = { .is_ok = true, .ok = %s };\n", ct, out_var, iv);
            return;
        }
        case EX_ERR: {
            char iv[64];
            emit_expr(em, e->u.wrap.inner, iv);
            fprintf(o, "    %s %s = { .is_ok = false, .err = %s };\n", ct, out_var, iv);
            return;
        }
        case EX_TRY: {
            char iv[64];
            emit_expr(em, e->u.wrap.inner, iv);
            char ret_ct[128];
            c_type_name(em->cur_fn->ret, ret_ct);
            fprintf(o, "    if (!%s.is_ok) {\n", iv);
            emit_managed_cleanups(em);
            fprintf(o, "        %s _err_ret = { .is_ok = false, .err = %s.err };\n", ret_ct, iv);
            fprintf(o, "        return _err_ret;\n");
            fprintf(o, "    }\n");
            fprintf(o, "    %s %s = %s.ok;\n", ct, out_var, iv);
            return;
        }
        case EX_STRUCT_LIT: {
            char fvars[32][64];
            for (size_t i = 0; i < e->u.slit.init_count; i++) {
                emit_expr(em, e->u.slit.inits[i].value, fvars[i]);
            }
            fprintf(o, "    %s %s = {", ct, out_var);
            for (size_t i = 0; i < e->u.slit.init_count; i++) {
                fprintf(o, "%s .%s = %s", i == 0 ? "" : ",", e->u.slit.inits[i].name, fvars[i]);
            }
            fprintf(o, " };\n");
            return;
        }
        case EX_CALL: {
            if (strcmp(e->u.call.callee, "is_ok") == 0 && e->u.call.arg_count == 1) {
                char a0[64];
                emit_expr(em, e->u.call.args[0].expr, a0);
                fprintf(o, "    bool %s = (%s.is_ok);\n", out_var, a0);
                return;
            }
            if (strcmp(e->u.call.callee, "unwrap_or") == 0 && e->u.call.arg_count == 2) {
                char a0[64], a1[64];
                emit_expr(em, e->u.call.args[0].expr, a0);
                emit_expr(em, e->u.call.args[1].expr, a1);
                fprintf(o, "    %s %s = (%s.is_ok ? %s.ok : %s);\n", ct, out_var, a0, a0, a1);
                return;
            }
            if (strcmp(e->u.call.callee, "unwrap_err_or") == 0 && e->u.call.arg_count == 2) {
                char a0[64], a1[64];
                emit_expr(em, e->u.call.args[0].expr, a0);
                emit_expr(em, e->u.call.args[1].expr, a1);
                fprintf(o, "    %s %s = (!%s.is_ok ? %s.err : %s);\n", ct, out_var, a0, a0, a1);
                return;
            }
            char avars[32][64];
            const FnDef *fn = find_fn_const(em->prog, e->u.call.callee);
            for (size_t i = 0; i < e->u.call.arg_count; i++) {
                const CallArg *ca = &e->u.call.args[i];
                if (fn && (fn->params[i].mode == MODE_INOUT || fn->params[i].mode == MODE_READ) &&
                    ca->expr->kind == EX_VAR) {
                    if (is_ptr_param(em->cur_fn, ca->expr->u.var_name)) {
                        snprintf(avars[i], 64, "%s", ca->expr->u.var_name);
                    } else {
                        snprintf(avars[i], 64, "&%s", ca->expr->u.var_name);
                    }
                } else {
                    emit_expr(em, ca->expr, avars[i]);
                    if (fn && (fn->params[i].mode == MODE_INOUT || fn->params[i].mode == MODE_READ)) {
                        char ptr_tmp[64];
                        snprintf(ptr_tmp, sizeof(ptr_tmp), "&%s", avars[i]);
                        strncpy(avars[i], ptr_tmp, 63);
                    }
                }
            }
            fprintf(o, "    %s %s = rain_%s(", ct, out_var, e->u.call.callee);
            for (size_t i = 0; i < e->u.call.arg_count; i++) {
                fprintf(o, "%s%s", i == 0 ? "" : ", ", avars[i]);
            }
            fprintf(o, ");\n");
            return;
        }
    }
}

static void emit_block(Emitter *em, Stmt *const *stmts, size_t count) {
    FILE *o = em->out;
    for (size_t i = 0; i < count; i++) {
        const Stmt *st = stmts[i];
        switch (st->kind) {
            case ST_LET: {
                char ev[64];
                char ct[128];
                emit_expr(em, st->u.let_st.init, ev);
                c_type_name(st->u.let_st.inferred_ty, ct);
                fprintf(o, "    %s %s = %s;\n", ct, st->u.let_st.name, ev);
                break;
            }
            case ST_UNPACK: {
                char ev[64];
                emit_expr(em, st->u.unpack_st.init, ev);
                for (size_t bi = 0; bi < st->u.unpack_st.bind_count; bi++) {
                    const FieldBind *fb = &st->u.unpack_st.binds[bi];
                    if (fb->is_discard) {
                        fprintf(o, "    (void)%s.%s;\n", ev, fb->field_name);
                    } else {
                        char fct[128];
                        c_type_name(fb->field_ty, fct);
                        fprintf(o, "    %s %s = %s.%s;\n", fct, fb->bind_name, ev, fb->field_name);
                    }
                }
                break;
            }
            case ST_ASSIGN: {
                char ev[64];
                emit_expr(em, st->u.assign_st.value, ev);
                if (is_ptr_param(em->cur_fn, st->u.assign_st.target)) {
                    fprintf(o, "    (*%s) = %s;\n", st->u.assign_st.target, ev);
                } else {
                    fprintf(o, "    %s = %s;\n", st->u.assign_st.target, ev);
                }
                break;
            }
            case ST_DISCARD: {
                char ev[64];
                emit_expr(em, st->u.discard_st.value, ev);
                fprintf(o, "    (void)%s;\n", ev);
                break;
            }
            case ST_CALL: {
                char ev[64];
                emit_expr(em, st->u.call_st.call_expr, ev);
                fprintf(o, "    (void)%s;\n", ev);
                break;
            }
            case ST_RETURN: {
                char ev[64];
                emit_expr(em, st->u.ret_st.value, ev);
                emit_managed_cleanups(em);
                fprintf(o, "    return %s;\n", ev);
                break;
            }
            case ST_IF: {
                char cv[64];
                emit_expr(em, st->u.if_st.cond, cv);
                fprintf(o, "    if (%s) {\n", cv);
                emit_block(em, st->u.if_st.then_stmts, st->u.if_st.then_count);
                fprintf(o, "    }");
                if (st->u.if_st.else_count > 0) {
                    fprintf(o, " else {\n");
                    emit_block(em, st->u.if_st.else_stmts, st->u.if_st.else_count);
                    fprintf(o, "    }");
                }
                fprintf(o, "\n");
                break;
            }
            case ST_WHILE: {
                fprintf(o, "    for (;;) {\n");
                char cv[64];
                emit_expr(em, st->u.while_st.cond, cv);
                fprintf(o, "        if (!%s) break;\n", cv);
                emit_block(em, st->u.while_st.body, st->u.while_st.body_count);
                fprintf(o, "    }\n");
                break;
            }
            case ST_WITH: {
                char iv[64];
                char ct[128];
                emit_expr(em, st->u.with_st.init, iv);
                c_type_name(st->u.with_st.inferred_ty, ct);
                fprintf(o, "    {\n");
                fprintf(o, "    %s %s = %s;\n", ct, st->u.with_st.name, iv);
                size_t idx = em->managed_count++;
                strncpy(em->managed_vars[idx], st->u.with_st.name, 63);
                strncpy(em->managed_closers[idx], st->u.with_st.close_fn, 63);
                emit_block(em, st->u.with_st.body, st->u.with_st.body_count);
                em->managed_count--;
                fprintf(o, "    rain_%s(%s);\n", st->u.with_st.close_fn, st->u.with_st.name);
                fprintf(o, "    }\n");
                break;
            }
            case ST_HANDLE:
                fprintf(o, "    {\n");
                emit_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
                fprintf(o, "    }\n");
                break;
        }
    }
}

static void collect_result_type(const TypeRef *ty, char seen[32][128], size_t *scnt, FILE *o) {
    if (!ty || strcmp(ty->name, "Result") != 0 || !ty->arg0 || !ty->arg1) return;
    char rname[128];
    c_type_name(ty, rname);
    for (size_t i = 0; i < *scnt; i++) {
        if (strcmp(seen[i], rname) == 0) return;
    }
    if (*scnt < 32) {
        strcpy(seen[(*scnt)++], rname);
    }
    char a0[128], a1[128];
    c_type_name(ty->arg0, a0);
    c_type_name(ty->arg1, a1);
    fprintf(o, "typedef struct { bool is_ok; %s ok; %s err; } %s;\n", a0, a1, rname);
}

static void emit_fn_sig(FILE *o, const FnDef *fn) {
    char rct[128];
    c_type_name(fn->ret, rct);
    fprintf(o, "%s rain_%s(", rct, fn->name);
    if (fn->param_count == 0) {
        fprintf(o, "void");
    } else {
        for (size_t p = 0; p < fn->param_count; p++) {
            char pct[128];
            c_type_name(fn->params[p].ty, pct);
            if (fn->params[p].mode == MODE_READ) {
                fprintf(o, "%sconst %s *%s", p == 0 ? "" : ", ", pct, fn->params[p].name);
            } else if (fn->params[p].mode == MODE_INOUT) {
                fprintf(o, "%s%s *%s", p == 0 ? "" : ", ", pct, fn->params[p].name);
            } else {
                fprintf(o, "%s%s %s", p == 0 ? "" : ", ", pct, fn->params[p].name);
            }
        }
    }
    fprintf(o, ")");
}

bool emit_c17(const Program *prog, const char *out_path, DiagList *dl) {
    FILE *o = fopen(out_path, "wb");
    if (!o) {
        diag_add(dl, "R901", 1, 1, "cannot open output C file", "check output path permissions");
        return false;
    }
    fprintf(o, "#include <stdbool.h>\n#include <stdint.h>\n#include <stdio.h>\n#include <limits.h>\n\n");
    for (size_t i = 0; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        fprintf(o, "typedef struct {\n");
        for (size_t f = 0; f < sd->field_count; f++) {
            char fct[128];
            c_type_name(sd->fields[f].ty, fct);
            fprintf(o, "    %s %s;\n", fct, sd->fields[f].name);
        }
        fprintf(o, "} Rain_%s;\n\n", sd->name);
    }

    char seen_res[32][128];
    size_t seen_cnt = 0;
    TypeRef ti = {"Int", NULL, NULL};
    TypeRef tres_i = {"Result", &ti, &ti};
    collect_result_type(&tres_i, seen_res, &seen_cnt, o);
    for (size_t i = 0; i < prog->fn_count; i++) {
        collect_result_type(prog->fns[i].ret, seen_res, &seen_cnt, o);
        for (size_t p = 0; p < prog->fns[i].param_count; p++) {
            collect_result_type(prog->fns[i].params[p].ty, seen_res, &seen_cnt, o);
        }
    }

    fprintf(o, "\nstatic inline int rain_print_int(int64_t x) { printf(\"%%lld\\n\", (long long)x); return 0; }\n");
    fprintf(o, "static inline RainRes_Int_Int rain_div_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    if (b == 0 || (a == INT64_MIN && b == -1)) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = a / b };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_add_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0; if (__builtin_add_overflow(a, b, &r)) return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = r };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_sub_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0; if (__builtin_sub_overflow(a, b, &r)) return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = r };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_mul_checked(int64_t a, int64_t b) {\n");
    fprintf(o, "    int64_t r = 0; if (__builtin_mul_overflow(a, b, &r)) return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = r };\n}\n");
    fprintf(o, "static inline int64_t rain_div_unchecked(int64_t a, int64_t b) { return a / b; }\n\n");

    for (size_t i = 0; i < prog->fn_count; i++) {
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
    for (size_t i = 0; i < prog->fn_count; i++) {
        if (prog->fns[i].is_extern) continue;
        em.cur_fn = &prog->fns[i];
        em.managed_count = 0;
        fprintf(o, "static ");
        emit_fn_sig(o, &prog->fns[i]);
        fprintf(o, " {\n");
        emit_block(&em, prog->fns[i].body, prog->fns[i].body_count);
        if (strcmp(prog->fns[i].ret->name, "Unit") == 0) {
            fprintf(o, "    return 0;\n");
        }
        fprintf(o, "}\n\n");
    }

    const FnDef *mfn = find_fn_const(prog, "main");
    if (mfn) {
        if (strcmp(mfn->ret->name, "Int") == 0) {
            fprintf(o, "int main(void) { return (int)rain_main(); }\n");
        } else {
            fprintf(o, "int main(void) { (void)rain_main(); return 0; }\n");
        }
    }
    fclose(o);
    return true;
}
