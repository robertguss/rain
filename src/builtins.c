#include "check_int.h"
#include <stdio.h>
#include <string.h>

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
    if (strcmp(name, "panic") == 0) {
        *out_ret = &TY_UNIT;
        *out_arity = 1u;
        *out_effs = EFF_PANIC;
        return true;
    }
    return false;
}

static TypeRef *check_test_builtin(Checker *ck, Expr *e, Env *env,
                                   TypeRef *ret_ty, uint32_t effs) {
    assert(ck != NULL);
    assert(e != NULL);
    if (ck->spawn_depth > 0u || ck->isolate_depth > 0u || ck->when_depth > 0u) {
        diag_add(ck->dl, ck->isolate_depth > 0u ? "R608" : "R605", e->line, e->col,
                 "cannot call expect/expect_eq directly inside spawn/when/isolate block",
                 "store or yield result and assert outside spawn/when/isolate");
    }
    if (ck->pending_linear_temps > 0u) {
        diag_add(ck->dl, "R201", e->line, e->col,
                 "temporary linear resource could leak on failed expect",
                 "bind linear resources to 'with ... close' or 'defer' first");
    }
    check_unconsumed_from(ck, env, 0u, e->line, "expect early failure");
    bool valid_ret = (ret_ty != NULL) && (strcmp(ret_ty->name, "Result") == 0) &&
                     (ret_ty->arg1 != NULL) && type_eq(ret_ty->arg1, &TY_INT);
    if (!valid_ret) {
        diag_add(ck->dl, "R306", e->line, e->col,
                 "expect/expect_eq only allowed in test blocks or Result(_, Int) functions",
                 "use expect/expect_eq inside a test \"...\" { ... } block");
    }
    if (strcmp(e->u.call.callee, "expect") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expect takes 1 Bool argument",
                     "call expect(cond)");
            return &TY_UNIT;
        }
        TypeRef *ct = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(ct, &TY_BOOL)) {
            diag_add(ck->dl, "R303", e->line, e->col, "expect requires Bool condition",
                     "pass a Bool expression");
        }
        return &TY_UNIT;
    }
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "expect_eq takes 2 Int arguments",
                 "call expect_eq(actual, expected)");
        return &TY_UNIT;
    }
    TypeRef *lt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *rt = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(lt, &TY_INT) || !type_eq(rt, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "expect_eq requires (Int, Int)",
                 "compare two Int expressions");
    }
    return &TY_UNIT;
}

static void check_map_err_callback_rules(Checker *ck, const Expr *e, Env *env,
                                         const TypeRef *rt, const TypeRef *ft, uint32_t effs) {
    const Expr *a1 = e->u.call.args[1].expr;
    const FnTypeSig *sig = ft->fn_sig;
    check_no_fn_escape(ck, sig->ret_type, "map_err return type", e->line, e->col);
    check_callback_return(sig->ret_type, ck->dl, e->line, e->col);
    if ((sig->effects & EFF_PANIC) != 0u) {
        if ((effs & EFF_PANIC) == 0u) {
            diag_add(ck->dl, "R501", e->line, e->col,
                     "map_err callback requires unhandled 'Panic' effect",
                     "add 'with Panic' or pass a panic-free callback");
        }
        check_unmanaged_linear_for_panic(ck, env, e->line);
    }
    if (ck->when_depth > 0u && a1->kind != EX_CLOSURE) {
        bool bad = true;
        if (a1->kind == EX_FN_REF) {
            const FnDef *ref = find_fn_def(ck->prog, a1->u.fn_ref.mod_name, a1->u.fn_ref.fn_name);
            bad = (ref == NULL || ref->uses_cown_sync);
        }
        if (bad) {
            diag_add(ck->dl, "R606", e->line, e->col,
                     "cannot invoke opaque or blocking callback inside when via map_err",
                     "use an inline non-blocking closure or call map_err outside when");
        }
    }
    ParamDef params[2];
    memset(params, 0, sizeof(params));
    params[0].mode = MODE_TAKE;
    params[0].type_ref = (TypeRef *)rt;
    params[1].mode = MODE_TAKE;
    params[1].type_ref = (TypeRef *)ft;
    FnDef synth;
    memset(&synth, 0, sizeof(synth));
    snprintf(synth.name, sizeof(synth.name), "map_err");
    synth.params = params;
    synth.param_count = 2u;
    synth.ret_type = sig->ret_type;
    check_call_closure_loans(ck, env, e, &synth, NULL);
}

static TypeRef *check_map_err_builtin(Checker *ck, Expr *e, Env *env,
                                      TypeRef *ret_ty, uint32_t effs) {
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "map_err expects 2 arguments",
                 "call map_err(result, |e| { ... })");
        return &TY_UNIT;
    }
    TypeRef *rt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_TAKE);
    bool is_res = (strcmp(rt->name, "Result") == 0 && rt->arg0 != NULL && rt->arg1 != NULL);
    if (!is_res) {
        diag_add(ck->dl, "R303", e->line, e->col, "map_err first argument must be Result(T, E1)",
                 "pass a Result value");
    }
    FnTypeSig esig;
    memset(&esig, 0, sizeof(esig));
    esig.param_count = 1u;
    esig.param_modes[0] = MODE_TAKE;
    esig.param_types[0] = is_res ? rt->arg1 : &TY_INT;
    esig.ret_type = NULL;
    const FnTypeSig *saved_exp = ck->expected_fn_sig;
    uint32_t saved_pend = ck->pending_linear_temps;
    if (type_is_linear(ck->prog, rt, 0u)) { ck->pending_linear_temps += 1u; }
    ck->expected_fn_sig = is_res ? &esig : NULL;
    TypeRef *ft = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_TAKE);
    ck->expected_fn_sig = saved_exp;
    ck->pending_linear_temps = saved_pend;
    if (!is_res) { return rt; }
    if (!type_is_fn(ft) || ft->fn_sig->param_count != 1u ||
        ft->fn_sig->param_modes[0] != MODE_TAKE || !type_eq(ft->fn_sig->param_types[0], rt->arg1)) {
        diag_add(ck->dl, "R303", e->u.call.args[1].line, 1u,
                 "map_err second argument must be fn(E1) -> E2",
                 "pass a closure |e| { return ... } taking the Result error type");
        return rt;
    }
    check_map_err_callback_rules(ck, e, env, rt, ft, effs);
    return type_make(ck->arena, "Result", rt->arg0, ft->fn_sig->ret_type);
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
            char msg[160];
            snprintf(msg, sizeof(msg), "%s expects Bytes, got %s", name, at->name);
            const char *hint = strcmp(at->name, "Result") == 0
                                   ? "unwrap Result with 'try' or 'match' before passing Bytes"
                                   : "pass a Bytes argument";
            diag_add(ck->dl, "R303", e->line, e->col, msg, hint);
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
            char msg[180];
            snprintf(msg, sizeof(msg), "bytes_push_byte expects (Bytes, Int), got (%s, %s)",
                     bty->name, vty->name);
            const char *hint = strcmp(bty->name, "Result") == 0
                                   ? "unwrap Result with 'try' before mutating Bytes"
                                   : "pass (inout Bytes, Int)";
            diag_add(ck->dl, "R303", e->line, e->col, msg, hint);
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
    if (strcmp(name, "str_slice") == 0) {
        if (e->u.call.arg_count != 1u || e->u.call.args[0].expr->kind != EX_STR) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "str_slice expects a string literal argument",
                     "pass a string literal like str_slice(\"hello\")");
        } else {
            e->u.call.args[0].expr->resolved_type = &TY_BYTES;
        }
        return type_make(ck->arena, "Slice", type_make(ck->arena, "static", NULL, NULL), NULL);
    }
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
        diag_add(ck->dl, "R309", e->line, e->col, "slice comparison expects 2 Slice arguments",
                 "pass two slices");
        return &TY_BOOL;
    }
    TypeRef *a = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *b = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(a->name, "Slice") != 0 || strcmp(b->name, "Slice") != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "slice comparison expects (Slice, Slice)",
                 "pass two slices");
    }
    return &TY_BOOL;
}

static bool extract_slab_arg(Checker *ck, Expr *arg_expr, Env *env, TypeRef *ret_ty,
                             uint32_t effs, ParamMode mode, const char *want_type,
                             TypeRef **out_elem, char out_reg[RAIN_IDENT_LEN_MAX]) {
    if (mode == MODE_INOUT && arg_expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", arg_expr->line, arg_expr->col,
                 "inout arena/pool argument must be mutable variable", "declare with var");
    }
    TypeRef *aty = check_expr(ck, arg_expr, env, ret_ty, effs, mode);
    if (strcmp(aty->name, want_type) != 0 || aty->arg0 == NULL) {
        char msg[160];
        snprintf(msg, sizeof(msg), "expected %s(T) argument", want_type);
        diag_add(ck->dl, "R303", arg_expr->line, arg_expr->col, msg, "check argument type");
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

static void check_handle_matches_slab(Checker *ck, const TypeRef *hty, const char *hname,
                                      const TypeRef *elem_ty, const char *slab_reg,
                                      uint32_t line, uint32_t col) {
    if (strcmp(hty->name, hname) != 0 || hty->arg0 == NULL || hty->arg1 == NULL) {
        char msg[160];
        snprintf(msg, sizeof(msg), "expected %s(T, r) argument", hname);
        diag_add(ck->dl, "R303", line, col, msg, "pass a matching handle");
        return;
    }
    if (!type_eq(hty->arg0, elem_ty)) {
        diag_add(ck->dl, "R303", line, col, "handle element type does not match container element",
                 "use handle matching container element type");
        return;
    }
    if (strcmp(hty->arg1->name, slab_reg) != 0) {
        char msg[200];
        snprintf(msg, sizeof(msg),
                 "cross-arena/pool handle misuse: handle belongs to '%s', not '%s'",
                 hty->arg1->name, slab_reg);
        diag_add(ck->dl, "R109", line, col, msg,
                 "use a handle allocated from this exact Arena or Pool");
    }
}

static TypeRef *check_freeze_builtin(Checker *ck, Expr *e, Env *env,
                                     TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "freeze") == 0) {
        if (e->u.call.arg_count != 1u || e->u.call.args[0].expr->kind != EX_VAR) {
            diag_add(ck->dl, "R309", e->line, e->col, "freeze expects (take arena_var)",
                     "pass an Arena(T) variable to freeze(take a)");
            return type_make(ck->arena, "FrozenArena", &TY_INT, NULL);
        }
        Expr *a0 = e->u.call.args[0].expr;
        VarBind *vb = env_find(env, a0->u.var_name);
        if (vb == NULL || strcmp(vb->type_ref->name, "Arena") != 0 || vb->type_ref->arg0 == NULL) {
            diag_add(ck->dl, "R303", e->line, e->col, "freeze expects an Arena(T) variable",
                     "pass a monotonic Arena(T) variable");
            return type_make(ck->arena, "FrozenArena", &TY_INT, NULL);
        }
        if (e->u.call.args[0].mode != MODE_TAKE) {
            diag_add(ck->dl, "R309", e->line, e->col, "freeze requires 'take' argument mode",
                     "write freeze(take a)");
        }
        if (vb->is_param && vb->param_mode != MODE_TAKE) {
            diag_add(ck->dl, "R106", e->line, e->col, "cannot freeze borrowed Arena parameter",
                     "take ownership of Arena to freeze it");
        }
        if (vb->moved) {
            diag_add(ck->dl, "R206", e->line, e->col, "cannot freeze moved Arena",
                     "use live Arena");
        }
        if (vb->is_managed && !vb->managed_by_arena_free) {
            diag_add(ck->dl, "R205", e->line, e->col,
                     "cannot freeze Arena managed by with or custom defer closer",
                     "use 'defer arena_free(take a)' or unmanaged Arena before freeze(take a)");
        }
        if (vb->arena_removed) {
            diag_add(ck->dl, "R109", e->line, e->col,
                     "cannot freeze non-monotonic Arena after arena_remove",
                     "freeze only monotonic Arenas; use Pool(T) when removing slots");
        }
        check_var_access_barriers(ck, vb, MODE_TAKE, a0->line, a0->col);
        closure_check_take_outer(ck, env, vb, a0->line, a0->col);
        check_owner_lock(ck, env, vb->name, false, false, e->line, e->col);
        a0->resolved_type = vb->type_ref;
        vb->moved = true;
        vb->moved_line = e->line;
        char areg[RAIN_IDENT_LEN_MAX];
        owner_region_for_var(vb, areg);
        return type_make(ck->arena, "FrozenArena", vb->type_ref->arg0,
                         type_make(ck->arena, areg, NULL, NULL));
    }
    bool is_free = strcmp(c, "frozen_free") == 0;
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "expected 1 FrozenArena arg", "pass FrozenArena");
        return is_free ? &TY_UNIT : &TY_INT;
    }
    TypeRef *elem = NULL;
    char areg[RAIN_IDENT_LEN_MAX];
    (void)extract_slab_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                           is_free ? MODE_TAKE : MODE_READ, "FrozenArena", &elem, areg);
    return is_free ? &TY_UNIT : &TY_INT;
}

static TypeRef *check_arena_ops_basic(Checker *ck, Expr *e, Env *env,
                                      TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    bool is_pool = strncmp(name, "pool_", 5) == 0;
    const char *cname = is_pool ? "Pool" : "Arena";
    const char *hname = is_pool ? "PoolHandle" : "Handle";
    if (strcmp(name, "arena_new") == 0 || strcmp(name, "pool_new") == 0) {
        if (e->u.call.arg_count != 2u || e->u.call.args[0].expr->kind != EX_TYPE_ARG) {
            diag_add(ck->dl, "R309", e->line, e->col, "new expects (TypeName, cap)",
                     "pass element type name and Int capacity");
            return &TY_RES_INT;
        }
        Expr *ta = e->u.call.args[0].expr;
        TypeRef *elem = ta->type_arg_ref != NULL ? ta->type_arg_ref
                                                 : type_make(ck->arena, ta->u.type_arg_name,
                                                             NULL, NULL);
        ta->resolved_type = elem;
        TypeRef *cap_ty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(cap_ty, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "capacity must be Int", "pass Int");
        }
        if (type_forbidden_in_container(ck->prog, elem)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "Arena/Pool element cannot be linear or region-borrowed",
                     "store value or owned elements without regions in Arena/Pool");
        } else {
            check_decl_type_wf_in_fn(ck, elem, e->line);
        }
        TypeRef *cty = type_make(ck->arena, cname, elem, NULL);
        return type_make(ck->arena, "Result", cty, &TY_INT);
    }
    if (strcmp(name, "arena_free") == 0 || strcmp(name, "arena_len") == 0 ||
        strcmp(name, "pool_free") == 0 || strcmp(name, "pool_len") == 0) {
        bool is_free = strcmp(name, "arena_free") == 0 || strcmp(name, "pool_free") == 0;
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expected 1 container arg", "pass container");
            return is_free ? &TY_UNIT : &TY_INT;
        }
        TypeRef *elem = NULL;
        char areg[RAIN_IDENT_LEN_MAX];
        (void)extract_slab_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                               is_free ? MODE_TAKE : MODE_READ, cname, &elem, areg);
        return is_free ? &TY_UNIT : &TY_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "handle_id expects 1 handle", "pass handle");
        return &TY_INT;
    }
    TypeRef *ht = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(ht->name, hname) != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "wrong handle type for id", "pass handle");
    }
    return &TY_INT;
}

static TypeRef *check_arena_set_op(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                   uint32_t effs, const char *cname, const char *hname) {
    if (e->u.call.arg_count != 3u) {
        diag_add(ck->dl, "R309", e->line, e->col, "set expects (inout c, h, val)", "pass 3 args");
        return &TY_RES_UNIT;
    }
    TypeRef *elem = &TY_INT;
    char areg[RAIN_IDENT_LEN_MAX];
    (void)extract_slab_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_INOUT,
                           cname, &elem, areg);
    TypeRef *hty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    check_handle_matches_slab(ck, hty, hname, elem, areg, e->line, e->col);
    TypeRef *vty = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_TAKE);
    if (!type_eq(vty, elem)) {
        diag_add(ck->dl, "R303", e->line, e->col, "set element type mismatch", "match T");
    }
    return &TY_RES_UNIT;
}

static TypeRef *check_arena_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    if (strcmp(name, "freeze") == 0 || strcmp(name, "frozen_free") == 0 ||
        strcmp(name, "frozen_len") == 0) {
        return check_freeze_builtin(ck, e, env, ret_ty, effs);
    }
    if (strcmp(name, "arena_new") == 0 || strcmp(name, "arena_free") == 0 ||
        strcmp(name, "arena_len") == 0 || strcmp(name, "handle_id") == 0 ||
        strcmp(name, "pool_new") == 0 || strcmp(name, "pool_free") == 0 ||
        strcmp(name, "pool_len") == 0 || strcmp(name, "pool_handle_id") == 0) {
        return check_arena_ops_basic(ck, e, env, ret_ty, effs);
    }
    bool is_pool = strncmp(name, "pool_", 5) == 0;
    const char *cname = is_pool ? "Pool" : "Arena";
    const char *hname = is_pool ? "PoolHandle" : "Handle";
    TypeRef *elem = &TY_INT;
    char areg[RAIN_IDENT_LEN_MAX];
    if (strcmp(name, "arena_push") == 0 || strcmp(name, "pool_push") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "push expects (inout c, val)", "pass 2 args");
            return &TY_RES_INT;
        }
        (void)extract_slab_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_INOUT,
                               cname, &elem, areg);
        TypeRef *vty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_TAKE);
        if (!type_eq(vty, elem)) {
            diag_add(ck->dl, "R303", e->line, e->col, "push element type mismatch", "match T");
        }
        TypeRef *hty = type_make(ck->arena, hname, elem, type_make(ck->arena, areg, NULL, NULL));
        return type_make(ck->arena, "Result", hty, &TY_INT);
    }
    if (strcmp(name, "arena_get") == 0 || strcmp(name, "arena_remove") == 0 ||
        strcmp(name, "pool_get") == 0 || strcmp(name, "pool_remove") == 0) {
        bool is_get = strcmp(name, "arena_get") == 0 || strcmp(name, "pool_get") == 0;
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expected (container, handle)",
                     "pass 2 args");
            return &TY_RES_INT;
        }
        (void)extract_slab_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                               is_get ? MODE_READ : MODE_INOUT, cname, &elem, areg);
        if (strcmp(name, "arena_remove") == 0 && e->u.call.args[0].expr->kind == EX_VAR) {
            VarBind *vb = env_find(env, e->u.call.args[0].expr->u.var_name);
            if (vb != NULL) {
                bool captured = ck->closure_depth != 0u && (uint32_t)(vb - env->items) <
                                ck->closure_stack[ck->closure_depth - 1u].base_env;
                if (vb->arena_infallible || vb->is_param || captured) {
                    diag_add(ck->dl, "R109", e->line, e->col,
                             "cannot call arena_remove on monotonic or borrowed inout Arena",
                             "use Pool(T) when removing slots");
                }
                vb->arena_removed = true;
            }
        }
        TypeRef *hty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        check_handle_matches_slab(ck, hty, hname, elem, areg, e->line, e->col);
        return is_get ? type_make(ck->arena, "Result", elem, &TY_INT) : &TY_RES_UNIT;
    }
    return check_arena_set_op(ck, e, env, ret_ty, effs, cname, hname);
}

static TypeRef *check_cown_builtin(Checker *ck, Expr *e, Env *env,
                                   TypeRef *ret_ty, uint32_t effs) {
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "cown op expects 1 Cown argument",
                 "pass a Cown(T)");
        return &TY_INT;
    }
    TypeRef *ct = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(ct->name, "Cown") != 0 || ct->arg0 == NULL) {
        diag_add(ck->dl, "R602", e->line, e->col, "expected Cown(T) argument", "pass a Cown");
        return &TY_INT;
    }
    if (strcmp(e->u.call.callee, "cown_read") == 0) {
        if (ck->when_depth > 0u) {
            diag_add(ck->dl, "R606", e->line, e->col,
                     "cannot call 'cown_read' inside a 'when' block (prevents ABBA deadlock)",
                     "include the cown in the enclosing when(...) clause instead");
        }
        if (!type_is_free(ck->prog, ct->arg0, 0u)) {
            diag_add(ck->dl, "R602", e->line, e->col,
                     "cown_read requires Cown(T) with Free payload",
                     "use when(c) to access non-Free cown payloads");
        }
        return ct->arg0;
    }
    return &TY_INT;
}

static TypeRef *check_net_builtin(Checker *ck, Expr *e, Env *env,
                                  TypeRef *ret_ty, uint32_t effs) {
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "cannot perform blocking Net I/O inside a 'when' block",
                 "perform network I/O outside 'when' blocks");
    }
    if ((effs & EFF_NET) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "net builtin requires unhandled 'Net' effect",
                 "add 'with Net' to function signature or wrap in 'handle Net with ...'");
    }
    if (strcmp(e->u.call.callee, "net_handler_kind") == 0) {
        if (e->u.call.arg_count != 0u) {
            diag_add(ck->dl, "R309", e->line, e->col, "net_handler_kind expects 0 arguments",
                     "call net_handler_kind()");
        }
        return &TY_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "net roundtrip expects 1 Bytes arg",
                 "pass read payload");
        return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
    }
    TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(at, &TY_BYTES)) {
        diag_add(ck->dl, "R303", e->line, e->col, "net roundtrip expects Bytes",
                 "pass a read Bytes argument");
    }
    return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
}

static TypeRef *check_files_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "cannot perform blocking Files I/O inside a 'when' block",
                 "perform file I/O outside 'when' blocks");
    }
    if ((effs & EFF_FILES) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "file builtin requires unhandled 'Files' effect",
                 "add 'with Files' or wrap in 'handle Files with OsFiles / MockFiles'");
    }
    if (strcmp(e->u.call.callee, "file_sync") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "file_sync expects (read path)",
                     "pass 1 Bytes path argument");
            return &TY_RES_UNIT;
        }
        TypeRef *p = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(p, &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "file_sync expects Bytes path", "pass Bytes");
        }
        return &TY_RES_UNIT;
    }
    if (strcmp(e->u.call.callee, "file_write") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "file_write expects (read path, read data)",
                     "pass 2 Bytes arguments");
            return &TY_RES_INT;
        }
        TypeRef *p = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *d = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(p, &TY_BYTES) || !type_eq(d, &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "file_write expects (Bytes, Bytes)",
                     "pass Bytes path and Bytes content");
        }
        return &TY_RES_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "file_read expects (read path)",
                 "pass 1 Bytes argument");
        return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
    }
    TypeRef *p = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(p, &TY_BYTES)) {
        diag_add(ck->dl, "R303", e->line, e->col, "file_read expects Bytes path", "pass Bytes");
    }
    return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
}

static TypeRef *check_clock_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    if ((effs & EFF_CLOCK) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "clock builtin requires 'Clock' effect",
                 "add 'with Clock' or wrap in 'handle Clock with OsClock / MockClock'");
    }
    if (strcmp(e->u.call.callee, "clock_now_ms") == 0) {
        if (e->u.call.arg_count != 0u) {
            diag_add(ck->dl, "R309", e->line, e->col,
                     "clock_now_ms takes 0 args", "remove arg");
        }
        return &TY_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col,
                 "clock_tick takes 1 Int arg", "pass delta_ms");
        return &TY_UNIT;
    }
    TypeRef *dt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(dt, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "clock_tick expects Int", "pass Int");
    }
    return &TY_UNIT;
}

static TypeRef *check_env_stdio_builtin(Checker *ck, Expr *e, Env *env,
                                        TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "env_get") == 0 || strcmp(c, "env_mock_set") == 0) {
        if ((effs & EFF_ENV) == 0u) {
            diag_add(ck->dl, "R501", e->line, e->col, "env builtin requires 'Env' effect",
                     "add 'with Env' or wrap in 'handle Env with OsEnv / MockEnv'");
        }
        if (strcmp(c, "env_get") == 0) {
            if (e->u.call.arg_count != 1u) {
                diag_add(ck->dl, "R309", e->line, e->col,
                         "env_get takes 1 Bytes key", "pass key");
                return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
            }
            TypeRef *kt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
            if (!type_eq(kt, &TY_BYTES)) {
                diag_add(ck->dl, "R303", e->line, e->col, "env_get expects Bytes", "pass Bytes");
            }
            return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
        }
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col,
                     "env_mock_set takes (k, v)", "pass 2 Bytes");
            return &TY_UNIT;
        }
        TypeRef *kt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *vt = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(kt, &TY_BYTES) || !type_eq(vt, &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "env_mock_set expects (Bytes, Bytes)",
                     "pass Bytes");
        }
        return &TY_UNIT;
    }
    if ((effs & EFF_STDIO) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "stdio builtin requires 'Stdio' effect",
                 "add 'with Stdio' or wrap in 'handle Stdio with OsStdio / MockStdio'");
    }
    if (strcmp(c, "stdio_mock_len") == 0) {
        if (e->u.call.arg_count != 0u) {
            diag_add(ck->dl, "R309", e->line, e->col,
                     "stdio_mock_len takes 0 args", "remove arg");
        }
        return &TY_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "stdio_write takes 1 Bytes arg", "pass Bytes");
        return &TY_INT;
    }
    TypeRef *mt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(mt, &TY_BYTES)) {
        diag_add(ck->dl, "R303", e->line, e->col, "stdio_write expects Bytes", "pass Bytes");
    }
    return &TY_INT;
}

static bool check_cap_builtins(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                               uint32_t effs, TypeRef **out_type) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "net_handler_kind") == 0 || strcmp(c, "net_loopback_roundtrip") == 0 ||
        strcmp(c, "tcp_echo_roundtrip") == 0) {
        *out_type = check_net_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "file_write") == 0 || strcmp(c, "file_read") == 0 ||
        strcmp(c, "file_sync") == 0) {
        *out_type = check_files_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "clock_now_ms") == 0 || strcmp(c, "clock_tick") == 0) {
        *out_type = check_clock_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "process_id") == 0) {
        if ((effs & EFF_ENV) == 0u) {
            diag_add(ck->dl, "R501", e->line, e->col, "process_id requires 'Env'",
                     "use an Env handler or declare the Env effect");
        }
        if (e->u.call.arg_count != 0u) {
            diag_add(ck->dl, "R309", e->line, e->col, "process_id takes no arguments",
                     "remove the arguments");
        }
        *out_type = &TY_INT;
        return true;
    }
    if (strcmp(c, "env_get") == 0 || strcmp(c, "env_mock_set") == 0 ||
        strcmp(c, "stdio_write") == 0 || strcmp(c, "stdio_mock_len") == 0) {
        *out_type = check_env_stdio_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    return false;
}

static bool is_slab_builtin_name(const char *c) {
    return strcmp(c, "arena_new") == 0 || strcmp(c, "arena_free") == 0 ||
           strcmp(c, "arena_len") == 0 || strcmp(c, "arena_push") == 0 ||
           strcmp(c, "arena_get") == 0 || strcmp(c, "arena_set") == 0 ||
           strcmp(c, "arena_remove") == 0 || strcmp(c, "handle_id") == 0 ||
           strcmp(c, "freeze") == 0 || strcmp(c, "frozen_free") == 0 ||
           strcmp(c, "frozen_len") == 0 || strcmp(c, "pool_new") == 0 ||
           strcmp(c, "pool_free") == 0 || strcmp(c, "pool_len") == 0 ||
           strcmp(c, "pool_push") == 0 || strcmp(c, "pool_get") == 0 ||
           strcmp(c, "pool_set") == 0 || strcmp(c, "pool_remove") == 0 ||
           strcmp(c, "pool_handle_id") == 0;
}

static bool check_float_builtin(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                uint32_t effs, TypeRef **out_type) {
    const char *c = e->u.call.callee;
    TypeRef *want_arg = &TY_FLOAT64;
    TypeRef *ret = NULL;
    uint32_t arity = 1u;
    if (strcmp(c, "int_to_float") == 0 || strcmp(c, "float_from_bits") == 0) {
        want_arg = &TY_INT;
        ret = &TY_FLOAT64;
    } else if (strcmp(c, "float_to_int") == 0) {
        ret = &TY_RES_INT;
    } else if (strcmp(c, "float_is_nan") == 0 || strcmp(c, "float_is_finite") == 0) {
        ret = &TY_BOOL;
    } else if (strcmp(c, "float_to_bits") == 0) {
        ret = &TY_INT;
    } else if (strcmp(c, "print_float") == 0) {
        ret = &TY_UNIT;
    } else if (strcmp(c, "float_abs") == 0 || strcmp(c, "float_sqrt") == 0 ||
               strcmp(c, "float_floor") == 0 || strcmp(c, "float_ceil") == 0 ||
               strcmp(c, "float_trunc") == 0) {
        ret = &TY_FLOAT64;
    } else if (strcmp(c, "float_min") == 0 || strcmp(c, "float_max") == 0) {
        ret = &TY_FLOAT64;
        arity = 2u;
    } else if (strcmp(c, "float_fma") == 0) {
        ret = &TY_FLOAT64;
        arity = 3u;
    } else {
        return false;
    }
    if (e->u.call.arg_count != arity) {
        diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for float builtin",
                 "check float builtin arity");
    }
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        TypeRef *at = check_expr(ck, e->u.call.args[i].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(at, want_arg)) {
            diag_add(ck->dl, "R303", e->u.call.args[i].line, 1u,
                     "argument type mismatch for float builtin",
                     "pass Float64 (or Int for int_to_float/float_from_bits)");
        }
    }
    *out_type = ret;
    return true;
}

static bool check_trait_prim_builtin(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                     uint32_t effs, TypeRef **out_type) {
    const char *c = e->u.call.callee;
    if (strncmp(c, "__trait_", 8) != 0) { return false; }
    bool is_eq = strncmp(c, "__trait_Eq_", 11) == 0;
    bool is_hash = strncmp(c, "__trait_Hash_", 13) == 0;
    bool is_ord = strncmp(c, "__trait_Ord_", 12) == 0;
    if (!is_eq && !is_hash && !is_ord) { return false; }
    const char *rest = is_eq ? c + 11 : (is_hash ? c + 13 : c + 12);
    const char *want_ty = strncmp(rest, "Int_", 4) == 0 ? "Int"
                        : strncmp(rest, "Float64_", 8) == 0 ? "Float64"
                        : strncmp(rest, "Bool_", 5) == 0 ? "Bool"
                        : strncmp(rest, "Bytes_", 6) == 0 ? "Bytes"
                        : strncmp(rest, "Slice_", 6) == 0 ? "Slice" : NULL;
    if (want_ty == NULL) { return false; }
    const char *meth = rest + strlen(want_ty) + 1u;
    const char *want_meth = is_eq ? "eq" : (is_hash ? "hash" : "cmp");
    if (strcmp(meth, want_meth) != 0) { return false; }
    uint32_t arity = is_hash ? 1u : 2u;
    if (e->u.call.arg_count != arity) {
        diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for trait method",
                 "check trait method arity");
    }
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        TypeRef *at = check_expr(ck, e->u.call.args[i].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(at->name, want_ty) != 0) {
            diag_add(ck->dl, "R303", e->u.call.args[i].line, 1u,
                     "argument type mismatch for built-in trait method",
                     "pass matching argument types");
        }
    }
    *out_type = is_eq ? &TY_BOOL : &TY_INT;
    return true;
}

static bool check_builtin_dispatch(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                   uint32_t effs, TypeRef **out_type) {
    if (check_trait_prim_builtin(ck, e, env, ret_ty, effs, out_type) ||
        check_float_builtin(ck, e, env, ret_ty, effs, out_type)) {
        return true;
    }
    const char *c = e->u.call.callee;
    if (strcmp(c, "expect") == 0 || strcmp(c, "expect_eq") == 0) {
        *out_type = check_test_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "cown_id") == 0 || strcmp(c, "cown_read") == 0) {
        *out_type = check_cown_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (check_cap_builtins(ck, e, env, ret_ty, effs, out_type) ||
        check_sys_builtin_call(ck, e, env, ret_ty, effs, out_type)) {
        return true;
    }
    if (strcmp(c, "map_err") == 0) {
        *out_type = check_map_err_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "is_ok") == 0 || strcmp(c, "unwrap_or") == 0 || strcmp(c, "unwrap_err_or") == 0) {
        *out_type = check_result_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "bytes_len") == 0 || strcmp(c, "bytes_print") == 0 ||
        strcmp(c, "bytes_push_byte") == 0 || strcmp(c, "bytes_slice") == 0) {
        *out_type = check_bytes_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "str_slice") == 0 || strcmp(c, "slice_len") == 0 ||
        strcmp(c, "slice_print") == 0 || strcmp(c, "slice_byte_at") == 0 ||
        strcmp(c, "slice_eq") == 0 || strcmp(c, "slice_ct_eq") == 0) {
        *out_type = check_slice_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (is_slab_builtin_name(c)) {
        *out_type = check_arena_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    TypeRef *bret = NULL;
    uint32_t barity = 0u;
    uint32_t beffs = 0u;
    if (lookup_math_builtin(c, &bret, &barity, &beffs)) {
        if ((beffs & ~effs) != 0u) {
            diag_add(ck->dl, "R501", e->line, e->col, "builtin requires unhandled 'Panic' effect",
                     "use checked alternative (e.g. div_checked) or add 'with Panic'");
        }
        if ((beffs & EFF_PANIC) != 0u) {
            check_unmanaged_linear_for_panic(ck, env, e->line);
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
        *out_type = bret;
        return true;
    }
    return false;
}

bool check_builtin_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                        uint32_t effs, TypeRef **out_type) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(out_type != NULL);
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (!check_builtin_dispatch(ck, e, env, ret_ty, effs, out_type)) {
        return false;
    }
    check_builtin_arg_modes(ck, e);
    check_call_args_cross_conflict(ck, env, e, NULL);
    return true;
}
