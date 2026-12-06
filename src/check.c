#include "rainc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    char name[64];
    TypeRef *ty;
    bool is_mut;
    bool is_linear;
    bool is_free;
    bool is_managed;
    ParamMode param_mode;
    bool is_param;
    bool moved;
    int moved_line;
} VarBind;

typedef struct {
    VarBind items[128];
    size_t count;
} Env;

typedef struct {
    Program *prog;
    DiagList *dl;
} Checker;

static TypeRef TY_INT = {"Int", NULL, NULL};
static TypeRef TY_BOOL = {"Bool", NULL, NULL};
static TypeRef TY_UNIT = {"Unit", NULL, NULL};
static TypeRef TY_RES_INT = {"Result", &TY_INT, &TY_INT};

static bool type_eq(const TypeRef *a, const TypeRef *b) {
    if (!a || !b) return false;
    if (strcmp(a->name, b->name) != 0) return false;
    if ((a->arg0 == NULL) != (b->arg0 == NULL)) return false;
    if ((a->arg1 == NULL) != (b->arg1 == NULL)) return false;
    if (a->arg0 && !type_eq(a->arg0, b->arg0)) return false;
    if (a->arg1 && !type_eq(a->arg1, b->arg1)) return false;
    return true;
}

static const StructDef *find_struct(const Program *p, const char *name) {
    for (size_t i = 0; i < p->struct_count; i++) {
        if (strcmp(p->structs[i].name, name) == 0) return &p->structs[i];
    }
    return NULL;
}

static const FnDef *find_fn(const Program *p, const char *name) {
    for (size_t i = 0; i < p->fn_count; i++) {
        if (strcmp(p->fns[i].name, name) == 0) return &p->fns[i];
    }
    return NULL;
}

static bool is_linear_type(const Program *p, const TypeRef *ty) {
    if (!ty) return false;
    if (strcmp(ty->name, "Result") == 0 && ty->arg0) {
        return is_linear_type(p, ty->arg0);
    }
    const StructDef *sd = find_struct(p, ty->name);
    if (!sd) return false;
    if (sd->kind == SK_LINEAR) return true;
    for (size_t i = 0; i < sd->field_count; i++) {
        if (is_linear_type(p, sd->fields[i].ty)) return true;
    }
    return false;
}

static bool is_free_type(const Program *p, const TypeRef *ty) {
    if (!ty) return true;
    if (strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Bool") == 0 || strcmp(ty->name, "Unit") == 0) {
        return true;
    }
    if (strcmp(ty->name, "Result") == 0) {
        return is_free_type(p, ty->arg0) && is_free_type(p, ty->arg1);
    }
    const StructDef *sd = find_struct(p, ty->name);
    if (!sd) return false;
    if (sd->kind != SK_VALUE) return false;
    for (size_t i = 0; i < sd->field_count; i++) {
        if (!is_free_type(p, sd->fields[i].ty)) return false;
    }
    return true;
}

static VarBind *env_find(Env *env, const char *name) {
    for (size_t i = env->count; i > 0; i--) {
        if (strcmp(env->items[i - 1].name, name) == 0) {
            return &env->items[i - 1];
        }
    }
    return NULL;
}

static void env_push(Env *env, VarBind b) {
    if (env->count < 128) {
        env->items[env->count++] = b;
    }
}

static void check_unconsumed_from(Checker *ck, const Env *env, size_t start_idx, int line, const char *ctx) {
    for (size_t i = start_idx; i < env->count; i++) {
        const VarBind *b = &env->items[i];
        if (b->is_linear && !b->moved && !b->is_managed) {
            char msg[200];
            char hint[200];
            snprintf(msg, sizeof(msg), "linear resource '%s' not consumed before %s", b->name, ctx);
            snprintf(hint, sizeof(hint), "consume '%s' via take or use 'with var %s = ... { ... } close close_fn(take %s)'", b->name, b->name, b->name);
            diag_add(ck->dl, "R201", line, 1, msg, hint);
        }
    }
}

static void check_unconsumed(Checker *ck, const Env *env, int line, const char *ctx) {
    check_unconsumed_from(ck, env, 0, line, ctx);
}

static const char *expr_root_var(const Expr *e) {
    if (!e) return NULL;
    if (e->kind == EX_VAR) return e->u.var_name;
    if (e->kind == EX_FIELD) return expr_root_var(e->u.field.base);
    return NULL;
}

static bool is_builtin_fn(const char *name, TypeRef **out_ret, size_t *out_arity, uint32_t *out_effs) {
    if (strcmp(name, "print_int") == 0) {
        *out_ret = &TY_UNIT;
        *out_arity = 1;
        *out_effs = 0;
        return true;
    }
    if (strcmp(name, "div_checked") == 0 || strcmp(name, "add_checked") == 0 ||
        strcmp(name, "sub_checked") == 0 || strcmp(name, "mul_checked") == 0) {
        *out_ret = &TY_RES_INT;
        *out_arity = 2;
        *out_effs = 0;
        return true;
    }
    if (strcmp(name, "div_unchecked") == 0) {
        *out_ret = &TY_INT;
        *out_arity = 2;
        *out_effs = EFF_PANIC;
        return true;
    }
    return false;
}

static TypeRef *check_expr(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs, ParamMode expect_mode) {
    if (!e) return &TY_UNIT;
    switch (e->kind) {
        case EX_INT:
            e->resolved_ty = &TY_INT;
            return &TY_INT;
        case EX_BOOL:
            e->resolved_ty = &TY_BOOL;
            return &TY_BOOL;
        case EX_VAR: {
            VarBind *b = env_find(env, e->u.var_name);
            if (!b) {
                char msg[160];
                snprintf(msg, sizeof(msg), "unknown variable '%s'", e->u.var_name);
                diag_add(ck->dl, "R301", e->line, e->col, msg, "declare variable with let or var before use");
                e->resolved_ty = &TY_UNIT;
                return &TY_UNIT;
            }
            if (b->moved) {
                char msg[160];
                snprintf(msg, sizeof(msg), "use of moved value '%s' (moved at line %d)", b->name, b->moved_line);
                diag_add(ck->dl, "R206", e->line, e->col, msg, "pass with 'read'/'inout' instead of moving");
            }
            if (expect_mode == MODE_INOUT) {
                if (!b->is_mut && !(b->is_param && b->param_mode == MODE_INOUT)) {
                    char msg[160];
                    snprintf(msg, sizeof(msg), "cannot pass immutable '%s' as inout", b->name);
                    diag_add(ck->dl, "R302", e->line, e->col, msg, "declare with 'var' or 'with var'");
                }
            } else if (expect_mode == MODE_TAKE) {
                if (b->is_param && (b->param_mode == MODE_READ || b->param_mode == MODE_INOUT) && !b->is_free) {
                    char msg[160];
                    snprintf(msg, sizeof(msg), "cannot move borrowed parameter '%s'", b->name);
                    diag_add(ck->dl, "R106", e->line, e->col, msg, "pass with 'read'/'inout' or change parameter to 'take'");
                } else if (!b->is_free) {
                    b->moved = true;
                    b->moved_line = e->line;
                }
            }
            e->resolved_ty = b->ty;
            return b->ty;
        }
        case EX_FIELD: {
            TypeRef *bty = check_expr(ck, e->u.field.base, env, ret_ty, effs, MODE_READ);
            const StructDef *sd = find_struct(ck->prog, bty->name);
            if (!sd) {
                diag_add(ck->dl, "R305", e->line, e->col, "field access on non-struct type", "access fields only on structs");
                e->resolved_ty = &TY_UNIT;
                return &TY_UNIT;
            }
            for (size_t i = 0; i < sd->field_count; i++) {
                if (strcmp(sd->fields[i].name, e->u.field.field_name) == 0) {
                    e->resolved_ty = sd->fields[i].ty;
                    return sd->fields[i].ty;
                }
            }
            char msg[160];
            snprintf(msg, sizeof(msg), "struct '%s' has no field '%s'", sd->name, e->u.field.field_name);
            diag_add(ck->dl, "R305", e->line, e->col, msg, "check field name spelling");
            e->resolved_ty = &TY_UNIT;
            return &TY_UNIT;
        }
        case EX_UNARY: {
            TypeRef *op_ty = check_expr(ck, e->u.unary.operand, env, ret_ty, effs, MODE_READ);
            if (e->u.unary.op == TK_NOT) {
                if (!type_eq(op_ty, &TY_BOOL)) {
                    diag_add(ck->dl, "R303", e->line, e->col, "'not' requires Bool operand", "pass a Bool expression");
                }
                e->resolved_ty = &TY_BOOL;
                return &TY_BOOL;
            }
            if (!type_eq(op_ty, &TY_INT)) {
                diag_add(ck->dl, "R303", e->line, e->col, "unary '-' requires Int operand", "pass an Int expression");
            }
            e->resolved_ty = &TY_INT;
            return &TY_INT;
        }
        case EX_BINARY: {
            TypeRef *lt = check_expr(ck, e->u.binary.lhs, env, ret_ty, effs, MODE_READ);
            TypeRef *rt = check_expr(ck, e->u.binary.rhs, env, ret_ty, effs, MODE_READ);
            TokKind op = e->u.binary.op;
            if (op == TK_AND || op == TK_OR) {
                if (!type_eq(lt, &TY_BOOL) || !type_eq(rt, &TY_BOOL)) {
                    diag_add(ck->dl, "R303", e->line, e->col, "boolean operator requires Bool operands", "ensure both sides are Bool");
                }
                e->resolved_ty = &TY_BOOL;
                return &TY_BOOL;
            }
            if (op == TK_EQEQ || op == TK_BANGEQ || op == TK_LT || op == TK_GT || op == TK_LE || op == TK_GE) {
                if (!type_eq(lt, rt)) {
                    diag_add(ck->dl, "R303", e->line, e->col, "comparison operand type mismatch", "compare values of identical type");
                }
                e->resolved_ty = &TY_BOOL;
                return &TY_BOOL;
            }
            if (!type_eq(lt, &TY_INT) || !type_eq(rt, &TY_INT)) {
                diag_add(ck->dl, "R303", e->line, e->col, "arithmetic requires Int operands", "ensure both sides are Int");
            }
            if ((op == TK_SLASH || op == TK_PERCENT) && !(effs & EFF_PANIC)) {
                diag_add(ck->dl, "R501", e->line, e->col, "raw '/' or '%' can trap and requires 'with Panic'",
                         "use div_checked(a, b) or add 'with Panic' to function signature");
            }
            e->resolved_ty = &TY_INT;
            return &TY_INT;
        }
        case EX_TRY: {
            TypeRef *it = check_expr(ck, e->u.wrap.inner, env, ret_ty, effs, MODE_TAKE);
            if (strcmp(it->name, "Result") != 0 || !it->arg0 || !it->arg1) {
                diag_add(ck->dl, "R306", e->line, e->col, "'try' requires Result(T, E)", "apply try only to Result expressions");
                e->resolved_ty = &TY_UNIT;
                return &TY_UNIT;
            }
            if (strcmp(ret_ty->name, "Result") != 0 || !ret_ty->arg1) {
                diag_add(ck->dl, "R306", e->line, e->col, "'try' used in function not returning Result", "change return type to Result(T, E)");
            } else if (!type_eq(it->arg1, ret_ty->arg1)) {
                diag_add(ck->dl, "R306", e->line, e->col, "'try' error type does not match function Result error type", "convert or match the error type");
            }
            check_unconsumed(ck, env, e->line, "try early error return");
            e->resolved_ty = it->arg0;
            return it->arg0;
        }
        case EX_OK:
        case EX_ERR: {
            TypeRef *it = check_expr(ck, e->u.wrap.inner, env, ret_ty, effs, MODE_TAKE);
            if (strcmp(ret_ty->name, "Result") != 0 || !ret_ty->arg0 || !ret_ty->arg1) {
                diag_add(ck->dl, "R306", e->line, e->col, "ok/err used in function not returning Result", "change return type to Result(T, E)");
                e->resolved_ty = ret_ty;
                return ret_ty;
            }
            TypeRef *exp = (e->kind == EX_OK) ? ret_ty->arg0 : ret_ty->arg1;
            if (!type_eq(it, exp)) {
                char msg[160];
                snprintf(msg, sizeof(msg), "%s payload mismatch: expected %s, got %s", e->kind == EX_OK ? "ok" : "err", exp->name, it->name);
                diag_add(ck->dl, "R303", e->line, e->col, msg, "match declared Result payload type");
            }
            e->resolved_ty = ret_ty;
            return ret_ty;
        }
        case EX_STRUCT_LIT: {
            const StructDef *sd = find_struct(ck->prog, e->u.slit.struct_name);
            if (!sd) {
                char msg[160];
                snprintf(msg, sizeof(msg), "unknown struct '%s'", e->u.slit.struct_name);
                diag_add(ck->dl, "R307", e->line, e->col, msg, "declare struct before constructing it");
                e->resolved_ty = &TY_UNIT;
                return &TY_UNIT;
            }
            if (e->u.slit.init_count != sd->field_count) {
                diag_add(ck->dl, "R305", e->line, e->col, "struct literal field count mismatch", "initialize every struct field exactly once");
            }
            bool seen_field[64];
            memset(seen_field, 0, sizeof(seen_field));
            for (size_t i = 0; i < e->u.slit.init_count; i++) {
                const FieldInit *fi = &e->u.slit.inits[i];
                TypeRef *expected = NULL;
                for (size_t j = 0; j < sd->field_count; j++) {
                    if (strcmp(sd->fields[j].name, fi->name) == 0) {
                        expected = sd->fields[j].ty;
                        if (j < 64) {
                            if (seen_field[j]) {
                                diag_add(ck->dl, "R305", fi->line, 1, "duplicate field in struct literal", "initialize each struct field at most once");
                            }
                            seen_field[j] = true;
                        }
                        break;
                    }
                }
                TypeRef *got = check_expr(ck, fi->value, env, ret_ty, effs, MODE_TAKE);
                if (!expected) {
                    diag_add(ck->dl, "R305", fi->line, 1, "unknown field in struct literal", "check struct field names");
                } else if (!type_eq(got, expected)) {
                    diag_add(ck->dl, "R303", fi->line, 1, "struct field type mismatch", "pass matching field type");
                }
            }
            TypeRef *sty = (TypeRef *)calloc(1, sizeof(TypeRef));
            strncpy(sty->name, sd->name, 63);
            e->resolved_ty = sty;
            return sty;
        }
        case EX_CALL: {
            if (strcmp(e->u.call.callee, "is_ok") == 0) {
                if (e->u.call.arg_count != 1) {
                    diag_add(ck->dl, "R309", e->line, e->col, "is_ok expects 1 Result argument", "pass a Result(T, E)");
                    e->resolved_ty = &TY_BOOL;
                    return &TY_BOOL;
                }
                TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
                if (strcmp(at->name, "Result") != 0 || !at->arg0 || !at->arg1) {
                    diag_add(ck->dl, "R303", e->line, e->col, "is_ok expects Result(T, E)", "pass a Result value");
                }
                e->resolved_ty = &TY_BOOL;
                return &TY_BOOL;
            }
            if (strcmp(e->u.call.callee, "unwrap_or") == 0 || strcmp(e->u.call.callee, "unwrap_err_or") == 0) {
                bool want_err = strcmp(e->u.call.callee, "unwrap_err_or") == 0;
                if (e->u.call.arg_count != 2) {
                    diag_add(ck->dl, "R309", e->line, e->col, "unwrap_or expects 2 arguments (result, fallback)", "pass Result and fallback value");
                    e->resolved_ty = &TY_UNIT;
                    return &TY_UNIT;
                }
                TypeRef *rt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_TAKE);
                TypeRef *ft = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_TAKE);
                if (strcmp(rt->name, "Result") != 0 || !rt->arg0 || !rt->arg1) {
                    diag_add(ck->dl, "R303", e->line, e->col, "first argument must be Result(T, E)", "pass a Result value");
                    e->resolved_ty = ft;
                    return ft;
                }
                if (is_linear_type(ck->prog, rt->arg0) || is_linear_type(ck->prog, rt->arg1)) {
                    diag_add(ck->dl, "R201", e->line, e->col, "cannot unwrap_or a Result containing a linear type", "use try or consume linear payload explicitly");
                }
                TypeRef *exp = want_err ? rt->arg1 : rt->arg0;
                if (!type_eq(ft, exp)) {
                    diag_add(ck->dl, "R303", e->line, e->col, "fallback type does not match Result payload type", "pass a matching fallback value");
                }
                e->resolved_ty = exp;
                return exp;
            }
            TypeRef *bret = NULL;
            size_t barity = 0;
            uint32_t beffs = 0;
            if (is_builtin_fn(e->u.call.callee, &bret, &barity, &beffs)) {
                if ((beffs & ~effs) != 0) {
                    diag_add(ck->dl, "R501", e->line, e->col, "builtin call requires unhandled 'Panic' effect",
                             "use checked alternative (e.g. div_checked) or add 'with Panic'");
                }
                if (e->u.call.arg_count != barity) {
                    diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for builtin", "check builtin arity");
                }
                for (size_t i = 0; i < e->u.call.arg_count; i++) {
                    TypeRef *at = check_expr(ck, e->u.call.args[i].expr, env, ret_ty, effs, MODE_READ);
                    if (!type_eq(at, &TY_INT)) {
                        diag_add(ck->dl, "R303", e->u.call.args[i].line, 1, "builtin expects Int argument", "pass an Int");
                    }
                }
                e->resolved_ty = bret;
                return bret;
            }
            const FnDef *fn = find_fn(ck->prog, e->u.call.callee);
            if (!fn) {
                char msg[160];
                snprintf(msg, sizeof(msg), "unknown function '%s'", e->u.call.callee);
                diag_add(ck->dl, "R308", e->line, e->col, msg, "declare fn or extern fn before calling");
                e->resolved_ty = &TY_UNIT;
                return &TY_UNIT;
            }
            uint32_t missing = fn->effects & ~effs;
            if (missing != 0) {
                char msg[160];
                snprintf(msg, sizeof(msg), "call '%s' requires unhandled effect(s)", fn->name);
                diag_add(ck->dl, "R501", e->line, e->col, msg, "add 'with ...' to caller or wrap in 'handle'");
            }
            if (e->u.call.arg_count != fn->param_count) {
                diag_add(ck->dl, "R309", e->line, e->col, "argument count mismatch", "match callee parameter count");
                e->resolved_ty = fn->ret;
                return fn->ret;
            }
            const char *reads[32];
            size_t rcnt = 0;
            const char *writes[32];
            size_t wcnt = 0;
            for (size_t i = 0; i < fn->param_count; i++) {
                CallArg *arg = &e->u.call.args[i];
                const ParamDef *pd = &fn->params[i];
                if (arg->has_explicit_mode && arg->mode != pd->mode) {
                    diag_add(ck->dl, "R310", arg->line, 1, "argument mode does not match parameter mode", "use matching read/inout/take mode");
                }
                if (pd->mode == MODE_INOUT && arg->expr->kind != EX_VAR) {
                    diag_add(ck->dl, "R302", arg->line, 1, "inout argument must be a mutable variable", "bind value to a 'var' before passing inout");
                }
                const char *rv = expr_root_var(arg->expr);
                if (rv) {
                    if (pd->mode == MODE_INOUT) {
                        for (size_t j = 0; j < wcnt; j++) {
                            if (strcmp(writes[j], rv) == 0) {
                                diag_add(ck->dl, "R107", arg->line, 1, "aliasing conflict: overlapping inout arguments", "pass distinct variables to inout parameters");
                            }
                        }
                        for (size_t j = 0; j < rcnt; j++) {
                            if (strcmp(reads[j], rv) == 0) {
                                diag_add(ck->dl, "R107", arg->line, 1, "aliasing conflict: inout and read on same variable", "do not alias inout with read in one call");
                            }
                        }
                        if (wcnt < 32) writes[wcnt++] = rv;
                    } else if (pd->mode == MODE_READ) {
                        for (size_t j = 0; j < wcnt; j++) {
                            if (strcmp(writes[j], rv) == 0) {
                                diag_add(ck->dl, "R107", arg->line, 1, "aliasing conflict: read and inout on same variable", "do not alias read with inout in one call");
                            }
                        }
                        if (rcnt < 32) reads[rcnt++] = rv;
                    } else {
                        for (size_t j = 0; j < wcnt; j++) {
                            if (strcmp(writes[j], rv) == 0) {
                                diag_add(ck->dl, "R107", arg->line, 1, "cannot both borrow and take same variable", "separate borrow and move");
                            }
                        }
                        for (size_t j = 0; j < rcnt; j++) {
                            if (strcmp(reads[j], rv) == 0) {
                                diag_add(ck->dl, "R107", arg->line, 1, "cannot both read and take same variable", "separate read and move");
                            }
                        }
                    }
                }
                TypeRef *at = check_expr(ck, arg->expr, env, ret_ty, effs, pd->mode);
                if (!type_eq(at, pd->ty)) {
                    char msg[160];
                    snprintf(msg, sizeof(msg), "argument '%s' mismatch: expected %s, got %s", pd->name, pd->ty->name, at->name);
                    diag_add(ck->dl, "R303", arg->line, 1, msg, "pass argument of matching type");
                }
            }
            e->resolved_ty = fn->ret;
            return fn->ret;
        }
    }
    return &TY_UNIT;
}

static bool check_block(Checker *ck, Stmt **stmts, size_t count, Env *env, TypeRef *ret_ty, uint32_t effs) {
    bool returned = false;
    for (size_t i = 0; i < count; i++) {
        if (returned) break;
        Stmt *st = stmts[i];
        switch (st->kind) {
            case ST_LET: {
                TypeRef *t = check_expr(ck, st->u.let_st.init, env, ret_ty, effs, MODE_TAKE);
                st->u.let_st.inferred_ty = t;
                VarBind b;
                memset(&b, 0, sizeof(b));
                strncpy(b.name, st->u.let_st.name, 63);
                b.ty = t;
                b.is_mut = st->u.let_st.is_mut;
                b.is_linear = is_linear_type(ck->prog, t);
                b.is_free = is_free_type(ck->prog, t);
                env_push(env, b);
                break;
            }
            case ST_UNPACK: {
                TypeRef *t = check_expr(ck, st->u.unpack_st.init, env, ret_ty, effs, MODE_TAKE);
                const StructDef *sd = find_struct(ck->prog, st->u.unpack_st.struct_name);
                if (!sd) {
                    diag_add(ck->dl, "R307", st->line, st->col, "unknown struct in destructuring let", "check struct name");
                    break;
                }
                if (strcmp(t->name, sd->name) != 0) {
                    diag_add(ck->dl, "R303", st->line, st->col, "destructuring struct type mismatch", "match pattern struct name to value type");
                    break;
                }
                if (st->u.unpack_st.bind_count != sd->field_count) {
                    diag_add(ck->dl, "R305", st->line, st->col, "destructuring field count mismatch", "bind or discard every field of the struct");
                }
                bool seen_f[64];
                memset(seen_f, 0, sizeof(seen_f));
                for (size_t bi = 0; bi < st->u.unpack_st.bind_count; bi++) {
                    FieldBind *fb = &st->u.unpack_st.binds[bi];
                    TypeRef *fty = NULL;
                    for (size_t fj = 0; fj < sd->field_count; fj++) {
                        if (strcmp(sd->fields[fj].name, fb->field_name) == 0) {
                            fty = sd->fields[fj].ty;
                            if (fj < 64) {
                                if (seen_f[fj]) {
                                    diag_add(ck->dl, "R305", fb->line, 1, "duplicate field in destructuring let", "bind each field at most once");
                                }
                                seen_f[fj] = true;
                            }
                            break;
                        }
                    }
                    if (!fty) {
                        diag_add(ck->dl, "R305", fb->line, 1, "unknown field in destructuring let", "check struct field names");
                        continue;
                    }
                    fb->field_ty = fty;
                    if (fb->is_discard) {
                        if (is_linear_type(ck->prog, fty)) {
                            diag_add(ck->dl, "R201", fb->line, 1, "cannot discard linear field with '_'", "bind the linear field and consume it explicitly");
                        }
                    } else {
                        VarBind b;
                        memset(&b, 0, sizeof(b));
                        strncpy(b.name, fb->bind_name, 63);
                        b.ty = fty;
                        b.is_mut = false;
                        b.is_linear = is_linear_type(ck->prog, fty);
                        b.is_free = is_free_type(ck->prog, fty);
                        env_push(env, b);
                    }
                }
                break;
            }
            case ST_ASSIGN: {
                VarBind *b = env_find(env, st->u.assign_st.target);
                if (!b) {
                    diag_add(ck->dl, "R301", st->line, st->col, "assignment to unknown variable", "declare with 'var' first");
                    break;
                }
                if (!b->is_mut && !(b->is_param && b->param_mode == MODE_INOUT)) {
                    diag_add(ck->dl, "R302", st->line, st->col, "cannot assign to immutable binding", "declare binding with 'var'");
                }
                if (b->is_linear && !b->moved) {
                    diag_add(ck->dl, "R202", st->line, st->col, "cannot overwrite unconsumed linear value", "consume linear value before reassigning");
                }
                TypeRef *t = check_expr(ck, st->u.assign_st.value, env, ret_ty, effs, MODE_TAKE);
                if (!type_eq(t, b->ty)) {
                    diag_add(ck->dl, "R303", st->line, st->col, "assignment type mismatch", "assign value of identical type");
                }
                b->moved = false;
                break;
            }
            case ST_DISCARD: {
                TypeRef *t = check_expr(ck, st->u.discard_st.value, env, ret_ty, effs, MODE_TAKE);
                if (is_linear_type(ck->prog, t)) {
                    diag_add(ck->dl, "R201", st->line, st->col, "cannot discard linear value with '_ ='", "consume linear value explicitly");
                }
                break;
            }
            case ST_RETURN: {
                TypeRef *t = check_expr(ck, st->u.ret_st.value, env, ret_ty, effs, MODE_TAKE);
                if (!type_eq(t, ret_ty)) {
                    char msg[160];
                    snprintf(msg, sizeof(msg), "return type mismatch: expected %s, got %s", ret_ty->name, t->name);
                    diag_add(ck->dl, "R303", st->line, st->col, msg, "match function return type");
                }
                check_unconsumed(ck, env, st->line, "return");
                returned = true;
                break;
            }
            case ST_CALL: {
                TypeRef *t = check_expr(ck, st->u.call_st.call_expr, env, ret_ty, effs, MODE_TAKE);
                if (is_linear_type(ck->prog, t)) {
                    diag_add(ck->dl, "R201", st->line, st->col, "discarded linear return value", "bind to variable or wrap in 'with ... close'");
                } else if (strcmp(t->name, "Result") == 0) {
                    diag_add(ck->dl, "R207", st->line, st->col, "unused Result value (must_use)", "unwrap with 'try', bind with 'let', or explicitly discard with '_ ='");
                }
                break;
            }
            case ST_IF: {
                TypeRef *ct = check_expr(ck, st->u.if_st.cond, env, ret_ty, effs, MODE_READ);
                if (!type_eq(ct, &TY_BOOL)) {
                    diag_add(ck->dl, "R304", st->line, st->col, "if condition must be Bool", "use a boolean expression");
                }
                Env tenv = *env;
                Env eenv = *env;
                bool tret = check_block(ck, st->u.if_st.then_stmts, st->u.if_st.then_count, &tenv, ret_ty, effs);
                if (!tret) check_unconsumed_from(ck, &tenv, env->count, st->line, "if block exit");
                bool eret = st->u.if_st.else_count > 0
                    ? check_block(ck, st->u.if_st.else_stmts, st->u.if_st.else_count, &eenv, ret_ty, effs)
                    : false;
                if (!eret && st->u.if_st.else_count > 0) check_unconsumed_from(ck, &eenv, env->count, st->line, "else block exit");
                for (size_t k = 0; k < env->count; k++) {
                    if (!tret && !eret) {
                        if (env->items[k].is_linear && tenv.items[k].moved != eenv.items[k].moved) {
                            diag_add(ck->dl, "R203", st->line, st->col, "linear value consumed inconsistently across if/else",
                                     "consume the linear value in both branches or neither");
                        }
                        env->items[k].moved = tenv.items[k].moved || eenv.items[k].moved;
                    } else if (tret && !eret) {
                        env->items[k] = eenv.items[k];
                    } else if (eret && !tret) {
                        env->items[k] = tenv.items[k];
                    }
                }
                if (tret && eret) returned = true;
                break;
            }
            case ST_WHILE: {
                TypeRef *ct = check_expr(ck, st->u.while_st.cond, env, ret_ty, effs, MODE_READ);
                if (!type_eq(ct, &TY_BOOL)) {
                    diag_add(ck->dl, "R304", st->line, st->col, "while condition must be Bool", "use a boolean expression");
                }
                Env lenv = *env;
                bool lret = check_block(ck, st->u.while_st.body, st->u.while_st.body_count, &lenv, ret_ty, effs);
                if (!lret) check_unconsumed_from(ck, &lenv, env->count, st->line, "while block exit");
                for (size_t k = 0; k < env->count; k++) {
                    if (!env->items[k].moved && lenv.items[k].moved && !env->items[k].is_free) {
                        diag_add(ck->dl, "R208", st->line, st->col, "cannot move outer non-Free variable inside while loop",
                                 "borrow with 'read'/'inout' inside loops");
                    }
                }
                break;
            }
            case ST_WITH: {
                TypeRef *t = check_expr(ck, st->u.with_st.init, env, ret_ty, effs, MODE_TAKE);
                st->u.with_st.inferred_ty = t;
                if (strcmp(st->u.with_st.close_arg, st->u.with_st.name) != 0) {
                    diag_add(ck->dl, "R204", st->line, st->col, "close must consume the with-bound variable", "pass the with-bound variable to close");
                }
                const FnDef *cfn = find_fn(ck->prog, st->u.with_st.close_fn);
                if (!cfn || cfn->param_count != 1 || cfn->params[0].mode != MODE_TAKE || !type_eq(cfn->params[0].ty, t)) {
                    diag_add(ck->dl, "R204", st->line, st->col, "invalid close function for with block",
                             "close function must take 1 'take' parameter of the resource type");
                } else if ((cfn->effects & ~effs) != 0) {
                    diag_add(ck->dl, "R501", st->line, st->col, "close function requires unhandled effect(s)",
                             "add required effect(s) to caller or wrap in 'handle'");
                }
                Env ienv = *env;
                size_t res_idx = ienv.count;
                VarBind b;
                memset(&b, 0, sizeof(b));
                strncpy(b.name, st->u.with_st.name, 63);
                b.ty = t;
                b.is_mut = st->u.with_st.is_mut;
                b.is_linear = is_linear_type(ck->prog, t);
                b.is_free = is_free_type(ck->prog, t);
                b.is_managed = true;
                env_push(&ienv, b);
                bool bret = check_block(ck, st->u.with_st.body, st->u.with_st.body_count, &ienv, ret_ty, effs);
                if (!bret) check_unconsumed_from(ck, &ienv, res_idx + 1, st->line, "with block exit");
                if (ienv.items[res_idx].moved) {
                    diag_add(ck->dl, "R205", st->line, st->col, "with-managed resource was already consumed inside block",
                             "let the close clause consume the resource automatically");
                }
                for (size_t k = 0; k < env->count; k++) {
                    env->items[k] = ienv.items[k];
                }
                if (bret) returned = true;
                break;
            }
            case ST_HANDLE: {
                uint32_t added = 0;
                if (strcmp(st->u.handle_st.effect, "Net") == 0) added = EFF_NET;
                else if (strcmp(st->u.handle_st.effect, "Alloc") == 0) added = EFF_ALLOC;
                else if (strcmp(st->u.handle_st.effect, "Panic") == 0) added = EFF_PANIC;
                Env henv = *env;
                bool hret = check_block(ck, st->u.handle_st.body, st->u.handle_st.body_count, &henv, ret_ty, effs | added);
                if (!hret) check_unconsumed_from(ck, &henv, env->count, st->line, "handle block exit");
                for (size_t k = 0; k < env->count; k++) {
                    env->items[k] = henv.items[k];
                }
                if (hret) returned = true;
                break;
            }
        }
    }
    return returned;
}

void check_program(Program *prog, DiagList *dl) {
    Checker ck = {prog, dl};
    for (size_t i = 0; i < prog->fn_count; i++) {
        FnDef *fn = &prog->fns[i];
        if (fn->is_extern) continue;
        Env env;
        env.count = 0;
        for (size_t p = 0; p < fn->param_count; p++) {
            VarBind b;
            memset(&b, 0, sizeof(b));
            strncpy(b.name, fn->params[p].name, 63);
            b.ty = fn->params[p].ty;
            b.is_mut = (fn->params[p].mode == MODE_INOUT);
            b.is_linear = (fn->params[p].mode == MODE_TAKE) && is_linear_type(prog, fn->params[p].ty);
            b.is_free = is_free_type(prog, fn->params[p].ty);
            b.param_mode = fn->params[p].mode;
            b.is_param = true;
            env_push(&env, b);
        }
        bool ret = check_block(&ck, fn->body, fn->body_count, &env, fn->ret, fn->effects);
        if (!ret) {
            check_unconsumed(&ck, &env, fn->line, "function exit");
            if (!type_eq(fn->ret, &TY_UNIT)) {
                diag_add(dl, "R311", fn->line, 1, "non-Unit function may exit without returning a value",
                         "add an explicit return statement on all paths");
            }
        }
    }
}
