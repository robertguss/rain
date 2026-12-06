#include "rainc.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    TypeRef *type_ref;
    uint32_t scope_depth;
    char owner_region_param[RAIN_IDENT_LEN_MAX];
    char borrows_owner[RAIN_IDENT_LEN_MAX];
    bool is_mut;
    bool is_linear;
    bool is_free;
    bool is_ptr_view;
    bool is_arena_handle;
    bool is_managed;
    ParamMode param_mode;
    bool is_param;
    bool moved;
    uint32_t moved_line;
} VarBind;

typedef struct {
    VarBind items[RAIN_ENV_COUNT_MAX];
    uint32_t count;
} Env;

typedef struct {
    RainArena *arena;
    Program *prog;
    DiagList *dl;
} Checker;

static TypeRef TY_INT = {"Int", NULL, NULL};
static TypeRef TY_BOOL = {"Bool", NULL, NULL};
static TypeRef TY_UNIT = {"Unit", NULL, NULL};
static TypeRef TY_BYTES = {"Bytes", NULL, NULL};
static TypeRef TY_RES_INT = {"Result", &TY_INT, &TY_INT};
static TypeRef TY_RES_UNIT = {"Result", &TY_UNIT, &TY_INT};

static VarBind *env_find(Env *env, const char *name) {
    assert(env != NULL);
    assert(name != NULL);
    for (uint32_t index = env->count; index > 0u; index--) {
        if (strcmp(env->items[index - 1u].name, name) == 0) {
            return &env->items[index - 1u];
        }
    }
    return NULL;
}

static void env_push(Checker *ck, Env *env, VarBind bind, uint32_t line) {
    assert(ck != NULL);
    assert(env != NULL);
    if (env->count < RAIN_ENV_COUNT_MAX) {
        env->items[env->count] = bind;
        env->count += 1u;
    } else {
        diag_add(ck->dl, "R003", line, 1u, "too many local bindings in scope",
                 "split function into smaller helpers");
    }
}

static void owner_region_for_var(const VarBind *bind, char out[RAIN_IDENT_LEN_MAX]) {
    assert(bind != NULL);
    assert(out != NULL);
    if (bind->owner_region_param[0] != '\0') {
        strncpy(out, bind->owner_region_param, RAIN_IDENT_LEN_MAX - 1u);
        out[RAIN_IDENT_LEN_MAX - 1u] = '\0';
        return;
    }
    snprintf(out, RAIN_IDENT_LEN_MAX, "@%s", bind->name);
}

static void resolve_borrow_owner(const Program *prog, const Env *env, const TypeRef *ty,
                                 char out[RAIN_IDENT_LEN_MAX]) {
    out[0] = '\0';
    const char *reg = type_extract_region(prog, ty, 0u);
    if (reg == NULL) {
        return;
    }
    if (reg[0] == '@') {
        strncpy(out, reg + 1, RAIN_IDENT_LEN_MAX - 1u);
        out[RAIN_IDENT_LEN_MAX - 1u] = '\0';
        return;
    }
    for (uint32_t i = 0u; i < env->count; i++) {
        if (strcmp(env->items[i].owner_region_param, reg) == 0) {
            strncpy(out, env->items[i].name, RAIN_IDENT_LEN_MAX - 1u);
            out[RAIN_IDENT_LEN_MAX - 1u] = '\0';
            return;
        }
    }
}

static void check_owner_lock(Checker *ck, const Env *env, const char *owner_name,
                             bool is_take, bool is_reassign, uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(env != NULL);
    assert(owner_name != NULL);
    for (uint32_t i = 0u; i < env->count; i++) {
        const VarBind *v = &env->items[i];
        if (v->moved || strcmp(v->borrows_owner, owner_name) != 0) {
            continue;
        }
        if (is_take && (v->is_ptr_view || v->is_arena_handle)) {
            char msg[200];
            snprintf(msg, sizeof(msg), "cannot move or free '%s' while borrowed by '%s'",
                     owner_name, v->name);
            diag_add(ck->dl, "R105", line, col, msg,
                     "finish using borrowed view/handle in an inner scope before moving");
        } else if (!is_take && v->is_ptr_view) {
            char msg[200];
            snprintf(msg, sizeof(msg), "cannot mutate '%s' while pointer view '%s' is live",
                     owner_name, v->name);
            diag_add(ck->dl, "R104", line, col, msg,
                     "restrict pointer views to a narrower scope before mutating owner");
        } else if (is_reassign && v->is_arena_handle) {
            char msg[200];
            snprintf(msg, sizeof(msg), "cannot reassign '%s' while arena handle '%s' is live",
                     owner_name, v->name);
            diag_add(ck->dl, "R105", line, col, msg,
                     "mutate arena via inout calls instead of replacing the arena binding");
        }
    }
}

static void check_unconsumed_from(Checker *ck, const Env *env, uint32_t start_index,
                                  uint32_t line, const char *ctx) {
    assert(ck != NULL);
    assert(env != NULL);
    assert(start_index <= env->count);
    for (uint32_t index = start_index; index < env->count; index++) {
        const VarBind *bind = &env->items[index];
        if (bind->is_linear && !bind->moved && !bind->is_managed) {
            char msg[200];
            char hint[200];
            snprintf(msg, sizeof(msg), "linear resource '%s' not consumed before %s",
                     bind->name, ctx);
            snprintf(hint, sizeof(hint),
                     "consume '%s' via take or use 'with var %s = ... close fn(take %s)'",
                     bind->name, bind->name, bind->name);
            diag_add(ck->dl, "R201", line, 1u, msg, hint);
        }
    }
}

static const char *expr_root_var(const Expr *expr) {
    if (expr == NULL) { return NULL; }
    if (expr->kind == EX_VAR) { return expr->u.var_name; }
    if (expr->kind == EX_FIELD) { return expr_root_var(expr->u.field.base); }
    return NULL;
}

static bool lookup_math_builtin(const char *name, TypeRef **out_ret,
                                uint32_t *out_arity, uint32_t *out_effs) {
    assert(name != NULL);
    if (strcmp(name, "print_int") == 0) {
        *out_ret = &TY_UNIT;
        *out_arity = 1u;
        *out_effs = 0u;
        return true;
    }
    if (strcmp(name, "div_checked") == 0 || strcmp(name, "div_floor") == 0 ||
        strcmp(name, "div_ceil") == 0 || strcmp(name, "div_exact") == 0 ||
        strcmp(name, "add_checked") == 0 || strcmp(name, "sub_checked") == 0 ||
        strcmp(name, "mul_checked") == 0) {
        *out_ret = &TY_RES_INT;
        *out_arity = 2u;
        *out_effs = 0u;
        return true;
    }
    if (strcmp(name, "div_unchecked") == 0) {
        *out_ret = &TY_INT;
        *out_arity = 2u;
        *out_effs = EFF_PANIC;
        return true;
    }
    return false;
}

static TypeRef *check_expr(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                           uint32_t effs, ParamMode expect_mode);

static TypeRef *check_expr_var(Checker *ck, Expr *e, Env *env, ParamMode expect_mode) {
    VarBind *bind = env_find(env, e->u.var_name);
    if (bind == NULL) {
        char msg[160];
        snprintf(msg, sizeof(msg), "unknown variable '%s'", e->u.var_name);
        diag_add(ck->dl, "R301", e->line, e->col, msg, "declare variable with let or var first");
        return &TY_UNIT;
    }
    if (bind->moved) {
        char msg[160];
        snprintf(msg, sizeof(msg), "use of moved value '%s' (moved at line %u)",
                 bind->name, bind->moved_line);
        diag_add(ck->dl, "R206", e->line, e->col, msg, "pass with 'read'/'inout' instead");
    }
    if (expect_mode == MODE_INOUT) {
        if (!bind->is_mut && !(bind->is_param && bind->param_mode == MODE_INOUT)) {
            char msg[160];
            snprintf(msg, sizeof(msg), "cannot pass immutable '%s' as inout", bind->name);
            diag_add(ck->dl, "R302", e->line, e->col, msg, "declare with 'var' or 'with var'");
        }
        check_owner_lock(ck, env, bind->name, false, false, e->line, e->col);
    } else if (expect_mode == MODE_TAKE) {
        bool is_borrowed = bind->is_param &&
                           (bind->param_mode == MODE_READ || bind->param_mode == MODE_INOUT);
        if (is_borrowed && !bind->is_free) {
            char msg[160];
            snprintf(msg, sizeof(msg), "cannot move borrowed parameter '%s'", bind->name);
            diag_add(ck->dl, "R106", e->line, e->col, msg, "pass 'read'/'inout' or use 'take'");
        } else if (!bind->is_free) {
            check_owner_lock(ck, env, bind->name, true, false, e->line, e->col);
            bind->moved = true;
            bind->moved_line = e->line;
        }
    }
    return bind->type_ref;
}

static TypeRef *check_expr_field(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    TypeRef *base_ty = check_expr(ck, e->u.field.base, env, ret_ty, effs, MODE_READ);
    const StructDef *sd = find_struct_def(ck->prog, base_ty->name);
    if (sd == NULL) {
        diag_add(ck->dl, "R305", e->line, e->col, "field access on non-struct type",
                 "access fields only on structs");
        return &TY_UNIT;
    }
    for (uint32_t index = 0u; index < sd->field_count; index++) {
        if (strcmp(sd->fields[index].name, e->u.field.field_name) == 0) {
            TypeRef *fty = sd->fields[index].type_ref;
            if (sd->region_param_count > 0u && base_ty->arg0 != NULL) {
                RegionMap rmap;
                rmap.count = 0u;
                (void)region_map_bind(&rmap, sd->region_params[0], base_ty->arg0->name, NULL);
                return type_subst_region(ck->arena, fty, &rmap, 0u);
            }
            return fty;
        }
    }
    char msg[160];
    snprintf(msg, sizeof(msg), "struct '%s' has no field '%s'", sd->name, e->u.field.field_name);
    diag_add(ck->dl, "R305", e->line, e->col, msg, "check field name spelling");
    return &TY_UNIT;
}

static TypeRef *check_expr_binary(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    TypeRef *lt = check_expr(ck, e->u.binary.lhs, env, ret_ty, effs, MODE_READ);
    TypeRef *rt = check_expr(ck, e->u.binary.rhs, env, ret_ty, effs, MODE_READ);
    TokKind op = e->u.binary.op;
    if (op == TK_AND || op == TK_OR) {
        if (!type_eq(lt, &TY_BOOL) || !type_eq(rt, &TY_BOOL)) {
            diag_add(ck->dl, "R303", e->line, e->col, "boolean operator requires Bool operands",
                     "ensure both sides are Bool");
        }
        return &TY_BOOL;
    }
    if (op == TK_EQEQ || op == TK_BANGEQ || op == TK_LT || op == TK_GT ||
        op == TK_LE || op == TK_GE) {
        if (!type_eq(lt, rt)) {
            diag_add(ck->dl, "R303", e->line, e->col, "comparison operand type mismatch",
                     "compare values of identical type");
        }
        return &TY_BOOL;
    }
    if (!type_eq(lt, &TY_INT) || !type_eq(rt, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "arithmetic requires Int operands",
                 "ensure both sides are Int");
    }
    if ((op == TK_SLASH || op == TK_PERCENT) && (effs & EFF_PANIC) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "raw '/' or '%' requires 'with Panic'",
                 "use div_checked(a, b) or add 'with Panic' to function signature");
    }
    return &TY_INT;
}

static TypeRef *check_expr_try_wrap(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    TypeRef *it = check_expr(ck, e->u.wrap.inner, env, ret_ty, effs, MODE_TAKE);
    if (e->kind == EX_TRY) {
        if (strcmp(it->name, "Result") != 0 || it->arg0 == NULL || it->arg1 == NULL) {
            diag_add(ck->dl, "R306", e->line, e->col, "'try' requires Result(T, E)",
                     "apply try only to Result expressions");
            return &TY_UNIT;
        }
        if (strcmp(ret_ty->name, "Result") != 0 || ret_ty->arg1 == NULL) {
            diag_add(ck->dl, "R306", e->line, e->col, "'try' in function not returning Result",
                     "change return type to Result(T, E)");
        } else if (!type_eq(it->arg1, ret_ty->arg1)) {
            diag_add(ck->dl, "R306", e->line, e->col, "'try' error type mismatch",
                     "match function Result error type");
        }
        check_unconsumed_from(ck, env, 0u, e->line, "try early error return");
        return it->arg0;
    }
    if (strcmp(ret_ty->name, "Result") != 0 || ret_ty->arg0 == NULL || ret_ty->arg1 == NULL) {
        diag_add(ck->dl, "R306", e->line, e->col, "ok/err in function not returning Result",
                 "change return type to Result(T, E)");
        return ret_ty;
    }
    TypeRef *expected = (e->kind == EX_OK) ? ret_ty->arg0 : ret_ty->arg1;
    const char *got_reg = type_extract_region(ck->prog, it, 0u);
    if (got_reg != NULL && got_reg[0] == '@' && !type_eq(it, expected)) {
        char msg[180];
        snprintf(msg, sizeof(msg), "region escape: value borrows local '%s'", got_reg + 1);
        diag_add(ck->dl, "R101", e->line, e->col, msg,
                 "tie return value to a declared region parameter [r]");
        return ret_ty;
    }
    if (!type_eq(it, expected)) {
        char msg[160];
        snprintf(msg, sizeof(msg), "%s payload mismatch: expected %s, got %s",
                 e->kind == EX_OK ? "ok" : "err", expected->name, it->name);
        diag_add(ck->dl, "R303", e->line, e->col, msg, "match declared Result payload type");
    }
    return ret_ty;
}

static TypeRef *check_expr_struct_lit(Checker *ck, Expr *e, Env *env,
                                      TypeRef *ret_ty, uint32_t effs) {
    const StructDef *sd = find_struct_def(ck->prog, e->u.slit.struct_name);
    if (sd == NULL) {
        char msg[160];
        snprintf(msg, sizeof(msg), "unknown struct '%s'", e->u.slit.struct_name);
        diag_add(ck->dl, "R307", e->line, e->col, msg, "declare struct before constructing it");
        return &TY_UNIT;
    }
    if (e->u.slit.init_count != sd->field_count) {
        diag_add(ck->dl, "R305", e->line, e->col, "struct literal field count mismatch",
                 "initialize every struct field exactly once");
    }
    bool seen[RAIN_FIELD_COUNT_MAX];
    memset(seen, 0, sizeof(seen));
    RegionMap rmap;
    rmap.count = 0u;
    for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
        const FieldInit *fi = &e->u.slit.inits[i];
        TypeRef *expected = NULL;
        for (uint32_t j = 0u; j < sd->field_count; j++) {
            if (strcmp(sd->fields[j].name, fi->name) == 0) {
                expected = sd->fields[j].type_ref;
                if (seen[j]) {
                    diag_add(ck->dl, "R305", fi->line, 1u, "duplicate field in struct literal",
                             "initialize each struct field once");
                }
                seen[j] = true;
                break;
            }
        }
        TypeRef *got = check_expr(ck, fi->value, env, ret_ty, effs, MODE_TAKE);
        if (expected == NULL) {
            diag_add(ck->dl, "R305", fi->line, 1u, "unknown field in struct literal",
                     "check struct field names");
            continue;
        }
        const char *freg = type_extract_region(ck->prog, expected, 0u);
        const char *areg = type_extract_region(ck->prog, got, 0u);
        if (freg != NULL && areg != NULL && sd->region_param_count > 0u) {
            char prev[RAIN_IDENT_LEN_MAX];
            if (!region_map_bind(&rmap, freg, areg, prev)) {
                char msg[180];
                snprintf(msg, sizeof(msg), "region mismatch in '%s': '%s' vs '%s'",
                         sd->name, prev, areg);
                diag_add(ck->dl, "R108", fi->line, 1u, msg,
                         "construct view fields from the same owning buffer/region");
                continue;
            }
        }
        TypeRef *inst = type_subst_region(ck->arena, expected, &rmap, 0u);
        if (!type_eq(got, inst)) {
            diag_add(ck->dl, "R303", fi->line, 1u, "struct field type mismatch",
                     "pass matching field type");
        }
    }
    TypeRef *reg_arg = NULL;
    if (sd->region_param_count > 0u) {
        const char *bound = region_map_lookup(&rmap, sd->region_params[0]);
        reg_arg = type_make(ck->arena, bound != NULL ? bound : sd->region_params[0], NULL, NULL);
    }
    return type_make(ck->arena, sd->name, reg_arg, NULL);
}

static bool name_in_list(const char *const *list, uint32_t count, const char *target) {
    for (uint32_t index = 0u; index < count; index++) {
        if (strcmp(list[index], target) == 0) {
            return true;
        }
    }
    return false;
}

static void check_call_alias(Checker *ck, ParamMode mode, const char *root_var, uint32_t line,
                             const char **reads, uint32_t *rcnt,
                             const char **writes, uint32_t *wcnt) {
    if (root_var == NULL) {
        return;
    }
    if (mode == MODE_INOUT) {
        if (name_in_list(writes, *wcnt, root_var)) {
            diag_add(ck->dl, "R107", line, 1u, "aliasing conflict: overlapping inout arguments",
                     "pass distinct variables to inout parameters");
        }
        if (name_in_list(reads, *rcnt, root_var)) {
            diag_add(ck->dl, "R107", line, 1u, "aliasing conflict: inout and read on same var",
                     "do not alias inout with read in one call");
        }
        if (*wcnt < RAIN_ARG_COUNT_MAX) {
            writes[(*wcnt)++] = root_var;
        }
    } else if (mode == MODE_READ) {
        if (name_in_list(writes, *wcnt, root_var)) {
            diag_add(ck->dl, "R107", line, 1u, "aliasing conflict: read and inout on same var",
                     "do not alias read with inout in one call");
        }
        if (*rcnt < RAIN_ARG_COUNT_MAX) {
            reads[(*rcnt)++] = root_var;
        }
    } else {
        if (name_in_list(writes, *wcnt, root_var) || name_in_list(reads, *rcnt, root_var)) {
            diag_add(ck->dl, "R107", line, 1u, "cannot borrow and take same variable in one call",
                     "separate borrow and move into distinct statements");
        }
    }
}

static TypeRef *check_result_builtin(Checker *ck, Expr *e, Env *env,
                                     TypeRef *ret_ty, uint32_t effs) {
    if (strcmp(e->u.call.callee, "is_ok") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "is_ok expects 1 Result argument",
                     "pass a Result(T, E)");
            return &TY_BOOL;
        }
        TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(at->name, "Result") != 0 || at->arg0 == NULL || at->arg1 == NULL) {
            diag_add(ck->dl, "R303", e->line, e->col, "is_ok expects Result(T, E)",
                     "pass a Result value");
        }
        return &TY_BOOL;
    }
    bool want_err = strcmp(e->u.call.callee, "unwrap_err_or") == 0;
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "unwrap_or expects 2 arguments",
                 "pass Result and fallback value");
        return &TY_UNIT;
    }
    TypeRef *rt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_TAKE);
    TypeRef *ft = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_TAKE);
    if (strcmp(rt->name, "Result") != 0 || rt->arg0 == NULL || rt->arg1 == NULL) {
        diag_add(ck->dl, "R303", e->line, e->col, "first argument must be Result(T, E)",
                 "pass a Result value");
        return ft;
    }
    if (type_is_linear(ck->prog, rt->arg0, 0u) || type_is_linear(ck->prog, rt->arg1, 0u)) {
        diag_add(ck->dl, "R201", e->line, e->col, "cannot unwrap_or Result with linear payload",
                 "use try or consume linear payload explicitly");
    }
    TypeRef *exp = want_err ? rt->arg1 : rt->arg0;
    if (!type_eq(ft, exp)) {
        diag_add(ck->dl, "R303", e->line, e->col, "fallback type mismatches Result payload",
                 "pass a matching fallback value");
    }
    return exp;
}

static TypeRef *check_bytes_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    if (strcmp(name, "bytes_len") == 0 || strcmp(name, "bytes_print") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expected 1 Bytes argument", "pass read buf");
            return strcmp(name, "bytes_len") == 0 ? &TY_INT : &TY_UNIT;
        }
        TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(at, &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "expected Bytes argument", "pass Bytes");
        }
        return strcmp(name, "bytes_len") == 0 ? &TY_INT : &TY_UNIT;
    }
    if (strcmp(name, "bytes_push_byte") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "bytes_push_byte expects 2 args",
                     "pass (inout buf, byte)");
            return &TY_RES_UNIT;
        }
        if (e->u.call.args[0].expr->kind != EX_VAR) {
            diag_add(ck->dl, "R302", e->line, e->col, "inout argument must be mutable var",
                     "bind Bytes to a var");
        }
        TypeRef *bty = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_INOUT);
        TypeRef *vty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(bty, &TY_BYTES) || !type_eq(vty, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "bytes_push_byte expects (Bytes, Int)",
                     "check argument types");
        }
        return &TY_RES_UNIT;
    }
    if (e->u.call.arg_count != 3u) {
        diag_add(ck->dl, "R309", e->line, e->col, "bytes_slice expects 3 arguments",
                 "pass (read buf, start, len)");
        return type_make(ck->arena, "Result",
                         type_make(ck->arena, "Slice", type_make(ck->arena, "r", NULL, NULL), NULL),
                         &TY_INT);
    }
    TypeRef *bty = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *sty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *lty = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(bty, &TY_BYTES) || !type_eq(sty, &TY_INT) || !type_eq(lty, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "bytes_slice expects (Bytes, Int, Int)",
                 "check argument types");
    }
    char reg[RAIN_IDENT_LEN_MAX] = "@tmp";
    if (e->u.call.args[0].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R101", e->line, e->col, "cannot slice temporary Bytes expression",
                 "bind Bytes to a local variable first");
    } else {
        VarBind *vb = env_find(env, e->u.call.args[0].expr->u.var_name);
        if (vb != NULL) {
            owner_region_for_var(vb, reg);
        }
    }
    TypeRef *slice_ty = type_make(ck->arena, "Slice", type_make(ck->arena, reg, NULL, NULL), NULL);
    return type_make(ck->arena, "Result", slice_ty, &TY_INT);
}

static TypeRef *check_slice_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    if (strcmp(name, "slice_len") == 0 || strcmp(name, "slice_print") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expected 1 Slice argument", "pass Slice");
            return strcmp(name, "slice_len") == 0 ? &TY_INT : &TY_UNIT;
        }
        TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(at->name, "Slice") != 0) {
            diag_add(ck->dl, "R303", e->line, e->col, "expected Slice argument", "pass Slice(r)");
        }
        return strcmp(name, "slice_len") == 0 ? &TY_INT : &TY_UNIT;
    }
    if (strcmp(name, "slice_byte_at") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "slice_byte_at expects 2 arguments",
                     "pass (slice, index)");
            return &TY_RES_INT;
        }
        TypeRef *st = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *it = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(st->name, "Slice") != 0 || !type_eq(it, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "slice_byte_at expects (Slice, Int)",
                     "check argument types");
        }
        return &TY_RES_INT;
    }
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "slice_eq expects 2 Slice arguments",
                 "pass two slices");
        return &TY_BOOL;
    }
    TypeRef *a = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *b = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(a->name, "Slice") != 0 || strcmp(b->name, "Slice") != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "slice_eq expects (Slice, Slice)",
                 "pass two slices");
    }
    return &TY_BOOL;
}

static bool extract_arena_arg(Checker *ck, Expr *arg_expr, Env *env, TypeRef *ret_ty,
                              uint32_t effs, ParamMode mode, TypeRef **out_elem,
                              char out_reg[RAIN_IDENT_LEN_MAX]) {
    if (mode == MODE_INOUT && arg_expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", arg_expr->line, arg_expr->col,
                 "inout arena argument must be mutable variable", "declare arena with var");
    }
    TypeRef *aty = check_expr(ck, arg_expr, env, ret_ty, effs, mode);
    if (strcmp(aty->name, "Arena") != 0 || aty->arg0 == NULL) {
        diag_add(ck->dl, "R303", arg_expr->line, arg_expr->col, "expected Arena(T) argument",
                 "pass an Arena(T) variable");
        *out_elem = &TY_INT;
        strncpy(out_reg, "@err", RAIN_IDENT_LEN_MAX - 1u);
        return false;
    }
    *out_elem = aty->arg0;
    if (arg_expr->kind == EX_VAR) {
        VarBind *vb = env_find(env, arg_expr->u.var_name);
        if (vb != NULL) {
            owner_region_for_var(vb, out_reg);
            return true;
        }
    }
    strncpy(out_reg, "@tmp", RAIN_IDENT_LEN_MAX - 1u);
    return true;
}

static void check_handle_matches_arena(Checker *ck, const TypeRef *hty, const TypeRef *elem_ty,
                                       const char *arena_reg, uint32_t line, uint32_t col) {
    if (strcmp(hty->name, "Handle") != 0 || hty->arg0 == NULL || hty->arg1 == NULL) {
        diag_add(ck->dl, "R303", line, col, "expected Handle(T, r) argument",
                 "pass an arena Handle");
        return;
    }
    if (!type_eq(hty->arg0, elem_ty)) {
        diag_add(ck->dl, "R303", line, col, "handle element type does not match arena element type",
                 "use Handle matching Arena(T)");
        return;
    }
    if (strcmp(hty->arg1->name, arena_reg) != 0) {
        char msg[200];
        snprintf(msg, sizeof(msg),
                 "cross-arena handle misuse: handle belongs to '%s', not '%s'",
                 hty->arg1->name, arena_reg);
        diag_add(ck->dl, "R109", line, col, msg,
                 "use a Handle allocated from this exact Arena");
    }
}

static TypeRef *check_arena_ops_basic(Checker *ck, Expr *e, Env *env,
                                      TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    if (strcmp(name, "arena_new") == 0) {
        if (e->u.call.arg_count != 2u || e->u.call.args[0].expr->kind != EX_TYPE_ARG) {
            diag_add(ck->dl, "R309", e->line, e->col, "arena_new expects (TypeName, cap)",
                     "call arena_new(Node, 64)");
            return &TY_RES_INT;
        }
        const char *tname = e->u.call.args[0].expr->u.type_arg_name;
        e->u.call.args[0].expr->resolved_type = type_make(ck->arena, tname, NULL, NULL);
        TypeRef *cap_ty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(cap_ty, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "arena_new capacity must be Int",
                     "pass an Int capacity");
        }
        TypeRef *elem = type_make(ck->arena, tname, NULL, NULL);
        TypeRef *arena_ty = type_make(ck->arena, "Arena", elem, NULL);
        return type_make(ck->arena, "Result", arena_ty, &TY_INT);
    }
    if (strcmp(name, "arena_free") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "arena_free expects 1 Arena", "pass take a");
            return &TY_UNIT;
        }
        TypeRef *elem = NULL;
        char areg[RAIN_IDENT_LEN_MAX];
        (void)extract_arena_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_TAKE,
                                &elem, areg);
        return &TY_UNIT;
    }
    if (strcmp(name, "arena_len") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "arena_len expects 1 Arena", "pass read a");
            return &TY_INT;
        }
        TypeRef *elem = NULL;
        char areg[RAIN_IDENT_LEN_MAX];
        (void)extract_arena_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ,
                                &elem, areg);
        return &TY_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "handle_id expects 1 Handle", "pass Handle");
        return &TY_INT;
    }
    TypeRef *ht = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(ht->name, "Handle") != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "handle_id expects Handle(T, r)", "pass Handle");
    }
    return &TY_INT;
}

static TypeRef *check_arena_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    if (strcmp(name, "arena_new") == 0 || strcmp(name, "arena_free") == 0 ||
        strcmp(name, "arena_len") == 0 || strcmp(name, "handle_id") == 0) {
        return check_arena_ops_basic(ck, e, env, ret_ty, effs);
    }
    TypeRef *elem = &TY_INT;
    char areg[RAIN_IDENT_LEN_MAX];
    if (strcmp(name, "arena_push") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "arena_push expects (inout a, val)",
                     "pass arena and element");
            return &TY_RES_INT;
        }
        (void)extract_arena_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_INOUT,
                                &elem, areg);
        TypeRef *vty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_TAKE);
        if (!type_eq(vty, elem)) {
            diag_add(ck->dl, "R303", e->line, e->col, "arena_push element type mismatch",
                     "match Arena(T) element type");
        }
        TypeRef *hty = type_make(ck->arena, "Handle", elem, type_make(ck->arena, areg, NULL, NULL));
        return type_make(ck->arena, "Result", hty, &TY_INT);
    }
    if (strcmp(name, "arena_get") == 0 || strcmp(name, "arena_remove") == 0) {
        ParamMode amode = (strcmp(name, "arena_get") == 0) ? MODE_READ : MODE_INOUT;
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expected (arena, handle)", "pass 2 args");
            return &TY_RES_INT;
        }
        (void)extract_arena_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs, amode, &elem, areg);
        TypeRef *hty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        check_handle_matches_arena(ck, hty, elem, areg, e->line, e->col);
        return (amode == MODE_READ) ? type_make(ck->arena, "Result", elem, &TY_INT) : &TY_RES_UNIT;
    }
    if (e->u.call.arg_count != 3u) {
        diag_add(ck->dl, "R309", e->line, e->col, "arena_set expects (inout a, h, val)",
                 "pass 3 args");
        return &TY_RES_UNIT;
    }
    (void)extract_arena_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_INOUT, &elem, areg);
    TypeRef *hty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    check_handle_matches_arena(ck, hty, elem, areg, e->line, e->col);
    TypeRef *vty = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_TAKE);
    if (!type_eq(vty, elem)) {
        diag_add(ck->dl, "R303", e->line, e->col, "arena_set element type mismatch",
                 "match Arena(T) element type");
    }
    return &TY_RES_UNIT;
}

static TypeRef *check_math_builtin(Checker *ck, Expr *e, Env *env,
                                   TypeRef *ret_ty, uint32_t effs,
                                   TypeRef *bret, uint32_t barity, uint32_t beffs) {
    if ((beffs & ~effs) != 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "builtin requires unhandled 'Panic' effect",
                 "use checked alternative (e.g. div_checked) or add 'with Panic'");
    }
    if (e->u.call.arg_count != barity) {
        diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for builtin",
                 "check builtin arity");
    }
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        TypeRef *at = check_expr(ck, e->u.call.args[i].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(at, &TY_INT)) {
            diag_add(ck->dl, "R303", e->u.call.args[i].line, 1u, "builtin expects Int",
                     "pass an Int");
        }
    }
    return bret;
}

static bool bind_user_call_region(Checker *ck, const FnDef *fn, const ParamDef *pd,
                                  const CallArg *arg, const TypeRef *at, Env *env,
                                  RegionMap *rmap) {
    char prev[RAIN_IDENT_LEN_MAX];
    if (pd->mode_region[0] != '\0') {
        if (arg->expr->kind != EX_VAR) {
            diag_add(ck->dl, "R101", arg->line, 1u, "region-bound argument must be a variable",
                     "bind value to a local variable first");
            return false;
        }
        VarBind *vb = env_find(env, arg->expr->u.var_name);
        if (vb != NULL) {
            char actual[RAIN_IDENT_LEN_MAX];
            owner_region_for_var(vb, actual);
            if (!region_map_bind(rmap, pd->mode_region, actual, prev)) {
                diag_add(ck->dl, "R108", arg->line, 1u, "region unification conflict on owner",
                         "pass arguments belonging to the same region");
                return false;
            }
        }
    }
    const char *freg = type_extract_region(ck->prog, pd->type_ref, 0u);
    const char *areg = type_extract_region(ck->prog, at, 0u);
    if (freg != NULL && areg != NULL && fn->region_param_count > 0u) {
        if (!region_map_bind(rmap, freg, areg, prev)) {
            bool is_h = type_has_arena_handle(ck->prog, pd->type_ref, 0u);
            const char *code = is_h ? "R109" : "R108";
            char msg[200];
            snprintf(msg, sizeof(msg), "region mismatch: expected '%s', got '%s'", prev, areg);
            diag_add(ck->dl, code, arg->line, 1u, msg,
                     "use views/handles originating from the same owner/arena");
            return false;
        }
    }
    return true;
}

static TypeRef *check_user_call(Checker *ck, Expr *e, const FnDef *fn, Env *env,
                                TypeRef *ret_ty, uint32_t effs) {
    if ((fn->effects & ~effs) != 0u) {
        char msg[160];
        snprintf(msg, sizeof(msg), "call '%s' requires unhandled effect(s)", fn->name);
        diag_add(ck->dl, "R501", e->line, e->col, msg, "add 'with ...' or wrap in 'handle'");
    }
    if (e->u.call.arg_count != fn->param_count) {
        diag_add(ck->dl, "R309", e->line, e->col, "argument count mismatch",
                 "match callee parameter count");
        return fn->ret_type;
    }
    const char *reads[RAIN_ARG_COUNT_MAX];
    const char *writes[RAIN_ARG_COUNT_MAX];
    uint32_t rcnt = 0u;
    uint32_t wcnt = 0u;
    RegionMap rmap;
    rmap.count = 0u;
    for (uint32_t i = 0u; i < fn->param_count; i++) {
        CallArg *arg = &e->u.call.args[i];
        const ParamDef *pd = &fn->params[i];
        if (arg->has_explicit_mode && arg->mode != pd->mode) {
            diag_add(ck->dl, "R310", arg->line, 1u, "argument mode mismatches parameter mode",
                     "use matching read/inout/take mode");
        }
        if (pd->mode == MODE_INOUT && arg->expr->kind != EX_VAR) {
            diag_add(ck->dl, "R302", arg->line, 1u, "inout argument must be a mutable variable",
                     "bind value to a 'var' before passing inout");
        }
        check_call_alias(ck, pd->mode, expr_root_var(arg->expr), arg->line,
                         reads, &rcnt, writes, &wcnt);
        TypeRef *at = check_expr(ck, arg->expr, env, ret_ty, effs, pd->mode);
        if (!bind_user_call_region(ck, fn, pd, arg, at, env, &rmap)) {
            continue;
        }
        TypeRef *expected = type_subst_region(ck->arena, pd->type_ref, &rmap, 0u);
        if (!type_eq(at, expected)) {
            char msg[160];
            snprintf(msg, sizeof(msg), "argument '%s' mismatch: expected %s, got %s",
                     pd->name, expected->name, at->name);
            diag_add(ck->dl, "R303", arg->line, 1u, msg, "pass argument of matching type");
        }
    }
    return type_subst_region(ck->arena, fn->ret_type, &rmap, 0u);
}

static TypeRef *check_expr_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "is_ok") == 0 || strcmp(c, "unwrap_or") == 0 || strcmp(c, "unwrap_err_or") == 0) {
        return check_result_builtin(ck, e, env, ret_ty, effs);
    }
    if (strcmp(c, "bytes_len") == 0 || strcmp(c, "bytes_print") == 0 ||
        strcmp(c, "bytes_push_byte") == 0 || strcmp(c, "bytes_slice") == 0) {
        return check_bytes_builtin(ck, e, env, ret_ty, effs);
    }
    if (strcmp(c, "slice_len") == 0 || strcmp(c, "slice_print") == 0 ||
        strcmp(c, "slice_byte_at") == 0 || strcmp(c, "slice_eq") == 0) {
        return check_slice_builtin(ck, e, env, ret_ty, effs);
    }
    if (strcmp(c, "arena_new") == 0 || strcmp(c, "arena_free") == 0 ||
        strcmp(c, "arena_len") == 0 || strcmp(c, "arena_push") == 0 ||
        strcmp(c, "arena_get") == 0 || strcmp(c, "arena_set") == 0 ||
        strcmp(c, "arena_remove") == 0 || strcmp(c, "handle_id") == 0) {
        return check_arena_builtin(ck, e, env, ret_ty, effs);
    }
    TypeRef *bret = NULL;
    uint32_t barity = 0u;
    uint32_t beffs = 0u;
    if (lookup_math_builtin(c, &bret, &barity, &beffs)) {
        return check_math_builtin(ck, e, env, ret_ty, effs, bret, barity, beffs);
    }
    const FnDef *fn = find_fn_def(ck->prog, c);
    if (fn == NULL) {
        char msg[160];
        snprintf(msg, sizeof(msg), "unknown function '%s'", c);
        diag_add(ck->dl, "R308", e->line, e->col, msg, "declare fn or extern fn before calling");
        return &TY_UNIT;
    }
    return check_user_call(ck, e, fn, env, ret_ty, effs);
}

static TypeRef *check_expr(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                           uint32_t effs, ParamMode expect_mode) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(env != NULL);
    TypeRef *res = &TY_UNIT;
    switch (e->kind) {
        case EX_INT: res = &TY_INT; break;
        case EX_BOOL: res = &TY_BOOL; break;
        case EX_STR: res = &TY_BYTES; break;
        case EX_TYPE_ARG:
            diag_add(ck->dl, "R301", e->line, e->col, "unexpected type name in value expression",
                     "type names may only be passed to arena_new(Type, cap)");
            res = &TY_UNIT;
            break;
        case EX_VAR: res = check_expr_var(ck, e, env, expect_mode); break;
        case EX_FIELD: res = check_expr_field(ck, e, env, ret_ty, effs); break;
        case EX_UNARY: {
            TypeRef *op_ty = check_expr(ck, e->u.unary.operand, env, ret_ty, effs, MODE_READ);
            if (e->u.unary.op == TK_NOT) {
                if (!type_eq(op_ty, &TY_BOOL)) {
                    diag_add(ck->dl, "R303", e->line, e->col, "'not' requires Bool",
                             "pass a Bool expression");
                }
                res = &TY_BOOL;
            } else {
                if (!type_eq(op_ty, &TY_INT)) {
                    diag_add(ck->dl, "R303", e->line, e->col, "unary '-' requires Int",
                             "pass an Int expression");
                }
                res = &TY_INT;
            }
            break;
        }
        case EX_BINARY: res = check_expr_binary(ck, e, env, ret_ty, effs); break;
        case EX_TRY:
        case EX_OK:
        case EX_ERR: res = check_expr_try_wrap(ck, e, env, ret_ty, effs); break;
        case EX_STRUCT_LIT: res = check_expr_struct_lit(ck, e, env, ret_ty, effs); break;
        case EX_CALL: res = check_expr_call(ck, e, env, ret_ty, effs); break;
    }
    assert(res != NULL);
    e->resolved_type = res;
    return res;
}

static VarBind make_local_bind(const Program *prog, const Env *env, const char *name,
                               TypeRef *ty, bool is_mut, bool is_managed, uint32_t scope_depth) {
    VarBind b;
    memset(&b, 0, sizeof(b));
    strncpy(b.name, name, RAIN_IDENT_LEN_MAX - 1u);
    b.type_ref = ty;
    b.scope_depth = scope_depth;
    b.is_mut = is_mut;
    b.is_linear = type_is_linear(prog, ty, 0u);
    b.is_free = type_is_free(prog, ty, 0u);
    b.is_ptr_view = type_has_ptr_view(prog, ty, 0u);
    b.is_arena_handle = type_has_arena_handle(prog, ty, 0u);
    b.is_managed = is_managed;
    resolve_borrow_owner(prog, env, ty, b.borrows_owner);
    return b;
}

static bool check_block(Checker *ck, Stmt **stmts, uint32_t count, Env *env,
                        TypeRef *ret_ty, uint32_t effs, uint32_t scope_depth);

static void check_stmt_unpack(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                              uint32_t effs, uint32_t scope_depth) {
    TypeRef *t = check_expr(ck, st->u.unpack_st.init, env, ret_ty, effs, MODE_TAKE);
    const StructDef *sd = find_struct_def(ck->prog, st->u.unpack_st.struct_name);
    if (sd == NULL) {
        diag_add(ck->dl, "R307", st->line, st->col, "unknown struct in destructuring let",
                 "check struct name");
        return;
    }
    if (strcmp(t->name, sd->name) != 0) {
        diag_add(ck->dl, "R303", st->line, st->col, "destructuring struct type mismatch",
                 "match pattern struct name to value type");
        return;
    }
    if (st->u.unpack_st.bind_count != sd->field_count) {
        diag_add(ck->dl, "R305", st->line, st->col, "destructuring field count mismatch",
                 "bind or discard every field of the struct");
    }
    bool seen[RAIN_FIELD_COUNT_MAX];
    memset(seen, 0, sizeof(seen));
    for (uint32_t bi = 0u; bi < st->u.unpack_st.bind_count; bi++) {
        FieldBind *fb = &st->u.unpack_st.binds[bi];
        TypeRef *fty = NULL;
        for (uint32_t fj = 0u; fj < sd->field_count; fj++) {
            if (strcmp(sd->fields[fj].name, fb->field_name) == 0) {
                fty = sd->fields[fj].type_ref;
                if (seen[fj]) {
                    diag_add(ck->dl, "R305", fb->line, 1u, "duplicate destructured field",
                             "bind each field at most once");
                }
                seen[fj] = true;
                break;
            }
        }
        if (fty == NULL) {
            diag_add(ck->dl, "R305", fb->line, 1u, "unknown field in destructuring let",
                     "check struct field names");
            continue;
        }
        if (sd->region_param_count > 0u && t->arg0 != NULL) {
            RegionMap rmap;
            rmap.count = 0u;
            (void)region_map_bind(&rmap, sd->region_params[0], t->arg0->name, NULL);
            fty = type_subst_region(ck->arena, fty, &rmap, 0u);
        }
        fb->field_type = fty;
        if (fb->is_discard) {
            if (type_is_linear(ck->prog, fty, 0u)) {
                diag_add(ck->dl, "R201", fb->line, 1u, "cannot discard linear field with '_'",
                         "bind the linear field and consume it explicitly");
            }
        } else {
            VarBind b = make_local_bind(ck->prog, env, fb->bind_name, fty, false, false,
                                        scope_depth);
            env_push(ck, env, b, fb->line);
        }
    }
}

static bool check_stmt_if(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                          uint32_t effs, uint32_t scope_depth) {
    TypeRef *ct = check_expr(ck, st->u.if_st.cond, env, ret_ty, effs, MODE_READ);
    if (!type_eq(ct, &TY_BOOL)) {
        diag_add(ck->dl, "R304", st->line, st->col, "if condition must be Bool",
                 "use a boolean expression");
    }
    Env tenv = *env;
    Env eenv = *env;
    bool tret = check_block(ck, st->u.if_st.then_stmts, st->u.if_st.then_count,
                            &tenv, ret_ty, effs, scope_depth + 1u);
    if (!tret) {
        check_unconsumed_from(ck, &tenv, env->count, st->line, "if block exit");
    }
    bool eret = st->u.if_st.else_count > 0u
        ? check_block(ck, st->u.if_st.else_stmts, st->u.if_st.else_count,
                      &eenv, ret_ty, effs, scope_depth + 1u)
        : false;
    if (!eret && st->u.if_st.else_count > 0u) {
        check_unconsumed_from(ck, &eenv, env->count, st->line, "else block exit");
    }
    for (uint32_t k = 0u; k < env->count; k++) {
        if (!tret && !eret) {
            if (env->items[k].is_linear && tenv.items[k].moved != eenv.items[k].moved) {
                diag_add(ck->dl, "R203", st->line, st->col,
                         "linear value consumed inconsistently across if/else",
                         "consume the linear value in both branches or neither");
            }
            env->items[k].moved = tenv.items[k].moved || eenv.items[k].moved;
        } else if (tret && !eret) {
            env->items[k] = eenv.items[k];
        } else if (eret && !tret) {
            env->items[k] = tenv.items[k];
        }
    }
    return tret && eret;
}

static bool check_stmt_with(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                            uint32_t effs, uint32_t scope_depth) {
    TypeRef *t = check_expr(ck, st->u.with_st.init, env, ret_ty, effs, MODE_TAKE);
    st->u.with_st.inferred_type = t;
    if (strcmp(st->u.with_st.close_arg, st->u.with_st.name) != 0) {
        diag_add(ck->dl, "R204", st->line, st->col, "close must consume the with-bound variable",
                 "pass the with-bound variable to close");
    }
    bool is_arena_free = (strcmp(st->u.with_st.close_fn, "arena_free") == 0) &&
                         (strcmp(t->name, "Arena") == 0);
    if (!is_arena_free) {
        const FnDef *cfn = find_fn_def(ck->prog, st->u.with_st.close_fn);
        bool valid = cfn != NULL && cfn->param_count == 1u &&
                     cfn->params[0].mode == MODE_TAKE && type_eq(cfn->params[0].type_ref, t);
        if (!valid) {
            diag_add(ck->dl, "R204", st->line, st->col, "invalid close function for with block",
                     "close function must take 1 'take' parameter of the resource type");
        } else if ((cfn->effects & ~effs) != 0u) {
            diag_add(ck->dl, "R501", st->line, st->col, "close fn requires unhandled effect(s)",
                     "add required effect(s) to caller or wrap in 'handle'");
        }
    }
    Env ienv = *env;
    uint32_t res_index = ienv.count;
    VarBind b = make_local_bind(ck->prog, &ienv, st->u.with_st.name, t,
                                st->u.with_st.is_mut, true, scope_depth + 1u);
    env_push(ck, &ienv, b, st->line);
    bool bret = check_block(ck, st->u.with_st.body, st->u.with_st.body_count,
                            &ienv, ret_ty, effs, scope_depth + 1u);
    if (!bret && res_index + 1u <= ienv.count) {
        check_unconsumed_from(ck, &ienv, res_index + 1u, st->line, "with block exit");
    }
    if (res_index < ienv.count && ienv.items[res_index].moved) {
        diag_add(ck->dl, "R205", st->line, st->col,
                 "with-managed resource was already consumed inside block",
                 "let the close clause consume the resource automatically");
    }
    for (uint32_t k = 0u; k < env->count; k++) {
        env->items[k] = ienv.items[k];
    }
    return bret;
}

static bool check_stmt_control(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                               uint32_t effs, uint32_t scope_depth) {
    if (st->kind == ST_IF) {
        return check_stmt_if(ck, st, env, ret_ty, effs, scope_depth);
    }
    if (st->kind == ST_WITH) {
        return check_stmt_with(ck, st, env, ret_ty, effs, scope_depth);
    }
    if (st->kind == ST_WHILE) {
        TypeRef *ct = check_expr(ck, st->u.while_st.cond, env, ret_ty, effs, MODE_READ);
        if (!type_eq(ct, &TY_BOOL)) {
            diag_add(ck->dl, "R304", st->line, st->col, "while condition must be Bool",
                     "use a boolean expression");
        }
        Env lenv = *env;
        bool lret = check_block(ck, st->u.while_st.body, st->u.while_st.body_count,
                                &lenv, ret_ty, effs, scope_depth + 1u);
        if (!lret) {
            check_unconsumed_from(ck, &lenv, env->count, st->line, "while block exit");
        }
        for (uint32_t k = 0u; k < env->count; k++) {
            if (!env->items[k].moved && lenv.items[k].moved && !env->items[k].is_free) {
                diag_add(ck->dl, "R208", st->line, st->col,
                         "cannot move outer non-Free variable inside while loop",
                         "borrow with 'read'/'inout' inside loops");
            }
        }
        return false;
    }
    uint32_t added = 0u;
    if (strcmp(st->u.handle_st.effect, "Net") == 0) { added = EFF_NET; }
    else if (strcmp(st->u.handle_st.effect, "Alloc") == 0) { added = EFF_ALLOC; }
    else if (strcmp(st->u.handle_st.effect, "Panic") == 0) { added = EFF_PANIC; }
    Env henv = *env;
    bool hret = check_block(ck, st->u.handle_st.body, st->u.handle_st.body_count,
                            &henv, ret_ty, effs | added, scope_depth + 1u);
    if (!hret) {
        check_unconsumed_from(ck, &henv, env->count, st->line, "handle block exit");
    }
    for (uint32_t k = 0u; k < env->count; k++) {
        env->items[k] = henv.items[k];
    }
    return hret;
}

static void check_stmt_assign(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty, uint32_t effs) {
    VarBind *b = env_find(env, st->u.assign_st.target);
    if (b == NULL) {
        diag_add(ck->dl, "R301", st->line, st->col, "assignment to unknown variable",
                 "declare with 'var' first");
        return;
    }
    if (!b->is_mut && !(b->is_param && b->param_mode == MODE_INOUT)) {
        diag_add(ck->dl, "R302", st->line, st->col, "cannot assign to immutable binding",
                 "declare binding with 'var'");
    }
    if (b->is_linear && !b->moved) {
        diag_add(ck->dl, "R202", st->line, st->col, "cannot overwrite unconsumed linear",
                 "consume linear value before reassigning");
    }
    check_owner_lock(ck, env, b->name, false, true, st->line, st->col);
    TypeRef *t = check_expr(ck, st->u.assign_st.value, env, ret_ty, effs, MODE_TAKE);
    char new_owner[RAIN_IDENT_LEN_MAX];
    resolve_borrow_owner(ck->prog, env, t, new_owner);
    if (new_owner[0] != '\0') {
        VarBind *ob = env_find(env, new_owner);
        if (ob != NULL && ob->scope_depth > b->scope_depth) {
            diag_add(ck->dl, "R101", st->line, st->col,
                     "region escape: borrowed value outlives its owner",
                     "keep view/handle within owner's lexical block");
            return;
        }
    }
    if (!type_eq(t, b->type_ref)) {
        diag_add(ck->dl, "R303", st->line, st->col, "assignment type mismatch",
                 "assign value of identical type");
    }
    b->moved = false;
}

static bool check_stmt(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                       uint32_t effs, uint32_t scope_depth) {
    assert(st != NULL);
    switch (st->kind) {
        case ST_LET: {
            TypeRef *t = check_expr(ck, st->u.let_st.init, env, ret_ty, effs, MODE_TAKE);
            st->u.let_st.inferred_type = t;
            VarBind b = make_local_bind(ck->prog, env, st->u.let_st.name, t,
                                        st->u.let_st.is_mut, false, scope_depth);
            env_push(ck, env, b, st->line);
            return false;
        }
        case ST_UNPACK: check_stmt_unpack(ck, st, env, ret_ty, effs, scope_depth); return false;
        case ST_ASSIGN: check_stmt_assign(ck, st, env, ret_ty, effs); return false;
        case ST_DISCARD: {
            TypeRef *t = check_expr(ck, st->u.discard_st.value, env, ret_ty, effs, MODE_TAKE);
            if (type_is_linear(ck->prog, t, 0u)) {
                diag_add(ck->dl, "R201", st->line, st->col, "cannot discard linear value",
                         "consume linear value explicitly");
            }
            return false;
        }
        case ST_RETURN: {
            TypeRef *t = check_expr(ck, st->u.ret_st.value, env, ret_ty, effs, MODE_TAKE);
            const char *ret_reg = type_extract_region(ck->prog, t, 0u);
            if (ret_reg != NULL && ret_reg[0] == '@') {
                char msg[180];
                snprintf(msg, sizeof(msg), "region escape: cannot return value borrowing '%s'",
                         ret_reg + 1);
                diag_add(ck->dl, "R101", st->line, st->col, msg,
                         "return owned value or tie to a declared region parameter [r]");
            } else if (!type_eq(t, ret_ty)) {
                char msg[160];
                snprintf(msg, sizeof(msg), "return mismatch: expected %s, got %s",
                         ret_ty->name, t->name);
                diag_add(ck->dl, "R303", st->line, st->col, msg, "match function return type");
            }
            check_unconsumed_from(ck, env, 0u, st->line, "return");
            return true;
        }
        case ST_CALL: {
            TypeRef *t = check_expr(ck, st->u.call_st.call_expr, env, ret_ty, effs, MODE_TAKE);
            if (type_is_linear(ck->prog, t, 0u)) {
                diag_add(ck->dl, "R201", st->line, st->col, "discarded linear return value",
                         "bind to variable or wrap in 'with ... close'");
            } else if (strcmp(t->name, "Result") == 0) {
                diag_add(ck->dl, "R207", st->line, st->col, "unused Result value (must_use)",
                         "unwrap with 'try', bind with 'let', or discard with '_ ='");
            }
            return false;
        }
        case ST_IF:
        case ST_WHILE:
        case ST_WITH:
        case ST_HANDLE: return check_stmt_control(ck, st, env, ret_ty, effs, scope_depth);
    }
    return false;
}

static bool check_block(Checker *ck, Stmt **stmts, uint32_t count, Env *env,
                        TypeRef *ret_ty, uint32_t effs, uint32_t scope_depth) {
    assert(ck != NULL);
    assert(env != NULL);
    bool returned = false;
    for (uint32_t index = 0u; index < count; index++) {
        if (returned) {
            break;
        }
        returned = check_stmt(ck, stmts[index], env, ret_ty, effs, scope_depth);
    }
    return returned;
}

void check_program(RainArena *arena, Program *prog, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(dl != NULL);
    Checker ck = {arena, prog, dl};
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        FnDef *fn = &prog->fns[i];
        if (fn->is_extern) {
            continue;
        }
        Env env;
        env.count = 0u;
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            VarBind b;
            memset(&b, 0, sizeof(b));
            strncpy(b.name, fn->params[p].name, RAIN_IDENT_LEN_MAX - 1u);
            b.type_ref = fn->params[p].type_ref;
            b.scope_depth = 0u;
            strncpy(b.owner_region_param, fn->params[p].mode_region, RAIN_IDENT_LEN_MAX - 1u);
            b.is_mut = (fn->params[p].mode == MODE_INOUT);
            b.is_linear = (fn->params[p].mode == MODE_TAKE) &&
                          type_is_linear(prog, fn->params[p].type_ref, 0u);
            b.is_free = type_is_free(prog, fn->params[p].type_ref, 0u);
            b.is_ptr_view = type_has_ptr_view(prog, fn->params[p].type_ref, 0u);
            b.is_arena_handle = type_has_arena_handle(prog, fn->params[p].type_ref, 0u);
            b.param_mode = fn->params[p].mode;
            b.is_param = true;
            resolve_borrow_owner(prog, &env, b.type_ref, b.borrows_owner);
            env_push(&ck, &env, b, fn->params[p].line);
        }
        bool ret = check_block(&ck, fn->body, fn->body_count, &env,
                               fn->ret_type, fn->effects, 1u);
        if (!ret) {
            check_unconsumed_from(&ck, &env, 0u, fn->line, "function exit");
            if (!type_eq(fn->ret_type, &TY_UNIT)) {
                diag_add(dl, "R311", fn->line, 1u,
                         "non-Unit function may exit without returning a value",
                         "add an explicit return statement on all paths");
            }
        }
    }
}
