#include "check_int.h"
#include "builtin_reg.h"
#include <stdio.h>
#include <string.h>

static const char *effect_name_by_bit(uint32_t bit) {
    for (const RainEffect *e = RAIN_EFFECTS; e->name != NULL; e++) {
        if (e->bit == bit) { return e->name; }
    }
    return "Effect";
}

static bool builtin_arg_matches(const TypeRef *got, const TypeRef *want) {
    if (want == &TY_ANY_SLICE) { return strcmp(got->name, "Slice") == 0; }
    return type_eq(got, want);
}

static void check_table_builtin_effects(Checker *ck, const BuiltinSpec *spec, const Expr *e,
                                        Env *env, uint32_t effs) {
    if ((spec->flags & BF_BLOCKS_WHEN) != 0u) {
        ck_note_closure_eff(ck, 0u, true, false);
        if (ck->when_depth > 0u) {
            char msg[160];
            if (spec->effect != 0u) {
                snprintf(msg, sizeof(msg),
                         "cannot perform blocking %s call '%s' inside a 'when' block",
                         effect_name_by_bit(spec->effect), spec->name);
            } else {
                snprintf(msg, sizeof(msg), "cannot call '%s' inside a 'when' block", spec->name);
            }
            diag_add(ck->dl, "R606", e->line, e->col, msg, "perform OS I/O outside 'when' blocks");
        }
    }
    if (spec->effect != 0u) {
        ck_note_closure_eff(ck, spec->effect, false, false);
        if ((effs & spec->effect) == 0u) {
            const char *en = effect_name_by_bit(spec->effect);
            char msg[160], hint[160];
            snprintf(msg, sizeof(msg), "builtin '%s' requires '%s' effect", spec->name, en);
            snprintf(hint, sizeof(hint), "add 'with %s' or wrap in 'handle %s with ...'", en, en);
            diag_add(ck->dl, "R501", e->line, e->col, msg, hint);
        }
    }
    if ((spec->effect & EFF_PANIC) != 0u) {
        check_unmanaged_linear_for_panic(ck, env, e->line);
    }
}

static bool check_table_builtin(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                uint32_t effs, TypeRef **out_type) {
    const BuiltinSpec *spec = builtin_spec_find(e->u.call.callee);
    if (spec == NULL || (spec->flags & BF_POLY) != 0u) { return false; }
    check_table_builtin_effects(ck, spec, e, env, effs);
    *out_type = builtin_spec_result(ck->arena, spec);
    if (e->u.call.arg_count != spec->arity) {
        char msg[160];
        snprintf(msg, sizeof(msg), "'%s' expects %u argument(s)", spec->name, spec->arity);
        diag_add(ck->dl, "R309", e->line, e->col, msg, "match builtin argument count");
        return true;
    }
    for (uint32_t i = 0u; i < spec->arity; i++) {
        const CallArg *arg = &e->u.call.args[i];
        ParamMode mode = (ParamMode)spec->param_modes[i];
        const char *root = is_mut_place_expr(arg->expr, 0u) ? expr_root_var(arg->expr) : NULL;
        if (mode == MODE_INOUT && root == NULL) {
            diag_add(ck->dl, "R302", e->line, e->col, "inout argument must be a mutable var",
                     "bind value to 'var' or 'with var'");
        } else if (i == 0u && (spec->flags & BF_ALIAS_ARG1) != 0u && root != NULL) {
            check_expr_alias_owner(ck, env, root, e->u.call.args[1].expr, e->line);
        }
        TypeRef *want_arg = (spec->arg_types[i] != &TY_ANY_SLICE) ? spec->arg_types[i] : NULL;
        TypeRef *got = check_expr_expect(ck, arg->expr, env, ret_ty, effs, mode, want_arg);
        if (mode == MODE_INOUT && arg->expr->kind == EX_INDEX) {
            const TypeRef *ibt = arg->expr->u.index_expr.base->resolved_type;
            if (ibt == NULL || (!is_array_type(ibt) && strcmp(ibt->name, "List") != 0 &&
                                strcmp(ibt->name, "Arena") != 0)) {
                diag_add(ck->dl, "R302", arg->line, 1u,
                         "cannot pass indexed slot of this container as inout",
                         "pass inout only on var [T; N], List(T), or Arena(T) elements");
            }
        }
        if (!builtin_arg_matches(got, spec->arg_types[i])) {
            char want_s[96], got_s[96], msg[240];
            fmt_type_ref(spec->arg_types[i], want_s, sizeof(want_s));
            fmt_type_ref(got, got_s, sizeof(got_s));
            snprintf(msg, sizeof(msg), "'%s' arg %u mismatch: expected %s, got %s",
                     spec->name, i, want_s, got_s);
            const char *hint = strcmp(got->name, "Result") == 0
                                   ? "unwrap Result with 'try' or 'match' first"
                                   : "pass matching argument type";
            diag_add(ck->dl, "R303", arg->line, 1u, msg, hint);
        }
    }
    return true;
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
    check_unconsumed_err_from(ck, env, 0u, e->line, "expect early failure");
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
    Expr *a0 = e->u.call.args[0].expr;
    Expr *a1 = e->u.call.args[1].expr;
    TypeRef *lt = check_expr(ck, a0, env, ret_ty, effs, MODE_READ);
    TypeRef *rt = check_expr_expect(ck, a1, env, ret_ty, effs, MODE_READ,
                                    is_int_scalar_type(lt) ? lt : &TY_INT);
    if (!is_int_scalar_type(lt) || !type_eq(lt, rt)) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "expect_eq requires two matching integer expressions",
                 "compare two matching Int or exact-width integer expressions");
    }
    return &TY_UNIT;
}

static void check_map_err_callback_rules(Checker *ck, const Expr *e, Env *env,
                                         const TypeRef *rt, const TypeRef *ft, uint32_t effs) {
    const Expr *a1 = e->u.call.args[1].expr;
    const FnTypeSig *sig = ft->fn_sig;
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
    uint32_t err_before = ck->dl->count;
    TypeRef *rt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_TAKE);
    bool inner_errored = (ck->dl->count > err_before);
    bool is_res = (strcmp(rt->name, "Result") == 0 && rt->arg0 != NULL && rt->arg1 != NULL);
    bool is_te = e->u.call.is_try_else;
    if (!is_res && !is_te) {
        diag_add(ck->dl, "R303", e->line, e->col, "map_err first argument must be Result(T, E1)",
                 "pass a Result value");
    }
    FnTypeSig esig;
    memset(&esig, 0, sizeof(esig));
    esig.param_count = 1u;
    esig.param_modes[0] = MODE_TAKE;
    esig.param_types[0] = is_res ? rt->arg1 : &TY_UNIT;
    esig.ret_type = NULL;
    const FnTypeSig *saved_exp = ck->expected_fn_sig;
    uint32_t saved_pend = ck->pending_linear_temps;
    if (type_is_linear(ck->prog, rt, 0u)) { ck->pending_linear_temps += 1u; }
    ck->expected_fn_sig = (is_res || is_te || inner_errored) ? &esig : NULL;
    TypeRef *ft = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_TAKE);
    ck->expected_fn_sig = saved_exp;
    ck->pending_linear_temps = saved_pend;
    if (!is_res) {
        if (is_te && inner_errored && type_is_fn(ft) && ft->fn_sig->ret_type != NULL) {
            return type_make(ck->arena, "Result", &TY_UNIT, ft->fn_sig->ret_type);
        }
        return rt;
    }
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

bool is_owner_path_expr(const Expr *e, uint32_t depth) {
    if (e == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (e->kind == EX_VAR) { return true; }
    if (e->kind == EX_FIELD) { return is_owner_path_expr(e->u.field.base, depth + 1u); }
    return false;
}

bool is_mut_place_expr(const Expr *e, uint32_t depth) {
    if (e == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (e->kind == EX_VAR && !e->is_const_ref) { return true; }
    if (e->kind == EX_FIELD) { return is_mut_place_expr(e->u.field.base, depth + 1u); }
    if (e->kind == EX_INDEX) { return is_mut_place_expr(e->u.index_expr.base, depth + 1u); }
    return false;
}

static TypeRef *check_slice_view_builtin(Checker *ck, Expr *e, Env *env,
                                         TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    TypeRef *want_owner = strcmp(name, "buf_slice") == 0 ? &TY_BYTEBUF : &TY_BYTES;
    if (e->u.call.arg_count != 3u) {
        diag_add(ck->dl, "R309", e->line, e->col, "slice builtin expects 3 arguments",
                 "pass (read owner, start, len)");
        return type_make(ck->arena, "Result",
                         type_make(ck->arena, "Slice", type_make(ck->arena, "r", NULL, NULL), NULL),
                         &TY_INT);
    }
    TypeRef *bty = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *sty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *lty = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(bty, want_owner) || !type_eq(sty, &TY_INT) || !type_eq(lty, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "slice builtin expects (Bytes/ByteBuf, Int, Int)",
                 "check argument types");
    }
    char reg[RAIN_IDENT_LEN_MAX] = "@tmp";
    const Expr *a0 = e->u.call.args[0].expr;
    const char *root = is_owner_path_expr(a0, 0u) ? expr_root_var(a0) : NULL;
    if (root == NULL) {
        diag_add(ck->dl, "R101", e->line, e->col, "cannot slice temporary Bytes/ByteBuf expression",
                 "bind owner to a local variable first");
    } else {
        VarBind *vb = env_find(env, root);
        if (vb != NULL) { owner_region_for_var(vb, reg); }
    }
    TypeRef *slice_ty = type_make(ck->arena, "Slice", type_make(ck->arena, reg, NULL, NULL), NULL);
    return type_make(ck->arena, "Result", slice_ty, &TY_INT);
}

static TypeRef *check_str_slice_builtin(Checker *ck, Expr *e) {
    if (e->u.call.arg_count != 1u || e->u.call.args[0].expr->kind != EX_STR) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "str_slice expects a string literal argument",
                 "pass a string literal like str_slice(\"hello\")");
    } else {
        e->u.call.args[0].expr->resolved_type = &TY_BYTES;
    }
    return type_make(ck->arena, "Slice", type_make(ck->arena, "static", NULL, NULL), NULL);
}

static bool extract_slab_arg(Checker *ck, Expr *arg_expr, Env *env, TypeRef *ret_ty,
                             uint32_t effs, ParamMode mode, const char *want_type,
                             TypeRef **out_elem, char out_reg[RAIN_IDENT_LEN_MAX]) {
    if (mode == MODE_INOUT && !is_mut_place_expr(arg_expr, 0u)) {
        diag_add(ck->dl, "R302", arg_expr->line, arg_expr->col,
                 "inout arena/pool argument must be mutable variable or field path",
                 "declare root binding with var");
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
    if (is_owner_path_expr(arg_expr, 0u)) {
        const char *root = expr_root_var(arg_expr);
        VarBind *vb = root != NULL ? env_find(env, root) : NULL;
        if (vb != NULL) {
            slab_region_for_path(arg_expr, vb, strcmp(want_type, "Pool") == 0, out_reg);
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
        TypeRef *elem = (e->u.call.arg_count == 2u)
                            ? coerce_type_arg_expr(ck->arena, ck->prog,
                                                   e->u.call.args[0].expr, 0u)
                            : NULL;
        if (e->u.call.arg_count != 2u || elem == NULL) {
            diag_add(ck->dl, "R309", e->line, e->col, "new expects (TypeName, cap)",
                     "pass element type name and Int capacity");
            return &TY_RES_INT;
        }
        e->u.call.args[0].expr->resolved_type = elem;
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
    TypeRef *vty = check_expr_expect(ck, e->u.call.args[2].expr, env, ret_ty, effs,
                                     MODE_TAKE, elem);
    check_storable_fn_expr(ck, env, e->u.call.args[2].expr, elem, "slab set", e->line, e->col);
    if (!type_assignable(vty, elem)) {
        diag_add(ck->dl, "R303", e->line, e->col, "set element type mismatch", "match T");
    }
    return &TY_RES_UNIT;
}

static void check_arena_remove_target(Checker *ck, const Expr *arg0, Env *env,
                                      uint32_t line, uint32_t col) {
    if (!is_owner_path_expr(arg0, 0u)) { return; }
    const char *root = expr_root_var(arg0);
    VarBind *vb = root != NULL ? env_find(env, root) : NULL;
    if (vb == NULL) { return; }
    bool captured = ck->closure_depth != 0u &&
                    (uint32_t)(vb - env->items) <
                        ck->closure_stack[ck->closure_depth - 1u].base_env;
    if (vb->arena_infallible || vb->is_param || captured) {
        diag_add(ck->dl, "R109", line, col,
                 "cannot call arena_remove on monotonic or borrowed inout Arena",
                 "use Pool(T) when removing slots");
    }
    vb->arena_removed = true;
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
        TypeRef *vty = check_expr_expect(ck, e->u.call.args[1].expr, env, ret_ty, effs,
                                         MODE_TAKE, elem);
        check_storable_fn_expr(ck, env, e->u.call.args[1].expr, elem, "slab push",
                               e->line, e->col);
        if (!type_assignable(vty, elem)) {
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
        if (strcmp(name, "arena_remove") == 0) {
            check_arena_remove_target(ck, e->u.call.args[0].expr, env, e->line, e->col);
        }
        TypeRef *hty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        check_handle_matches_slab(ck, hty, hname, elem, areg, e->line, e->col);
        if (is_get && type_has_owned_container(ck->prog, elem, 0u)) {
            diag_add(ck->dl, "R106", e->line, e->col,
                     "cannot copy container-owning element out of Arena or Pool",
                     "borrow in place with 'read arena[h]' or 'inout arena[h]'");
        }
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

static TypeRef *check_array_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "array_len") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "array_len expects 1 array argument",
                     "call array_len(read arr)");
            return &TY_INT;
        }
        TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (!is_array_type(at)) {
            diag_add(ck->dl, "R303", e->line, e->col, "array_len expects [T; N] argument",
                     "pass a fixed-size [T; N] array");
        }
        return &TY_INT;
    }
    if (e->u.call.arg_count != 3u) {
        diag_add(ck->dl, "R309", e->line, e->col, "array_slice expects (read arr, start, len)",
                 "call array_slice(read arr, start, len)");
        return &TY_RES_INT;
    }
    Expr *a0 = e->u.call.args[0].expr;
    TypeRef *bty = check_expr(ck, a0, env, ret_ty, effs, MODE_READ);
    TypeRef *sty = check_expr_expect(ck, e->u.call.args[1].expr, env, ret_ty, effs,
                                     MODE_READ, &TY_INT);
    TypeRef *lty = check_expr_expect(ck, e->u.call.args[2].expr, env, ret_ty, effs,
                                     MODE_READ, &TY_INT);
    if (!is_array_type(bty) || strcmp(bty->arg0->name, "u8") != 0 ||
        !type_eq(sty, &TY_INT) || !type_eq(lty, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "array_slice expects (read [u8; N], Int, Int)",
                 "slice only [u8; N] byte arrays with Int start and length");
    }
    char reg[RAIN_IDENT_LEN_MAX] = "@tmp";
    if ((a0->kind == EX_VAR && a0->is_const_ref) ||
        (a0->kind == EX_TYPE_ARG && find_const_def(ck->prog, a0->u.type_arg_name) != NULL)) {
        strcpy(reg, "static");
    } else {
        const char *root = is_owner_path_expr(a0, 0u) ? expr_root_var(a0) : NULL;
        if (root == NULL) {
            diag_add(ck->dl, "R101", e->line, e->col, "cannot slice temporary [u8; N] expression",
                     "bind [u8; N] array to a local variable or const first");
        } else {
            VarBind *vb = env_find(env, root);
            if (vb != NULL) { owner_region_for_var(vb, reg); }
        }
    }
    TypeRef *sl = type_make(ck->arena, "Slice", type_make(ck->arena, reg, NULL, NULL), NULL);
    return type_make(ck->arena, "Result", sl, &TY_INT);
}

static TypeRef *check_scalar_cast_builtin(Checker *ck, Expr *e, Env *env,
                                          TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (storage_width_by_name(c) != SW_NONE) {
        TypeRef *dst = type_make(ck->arena, c, NULL, NULL);
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "scalar width conversion expects 1 argument",
                     "pass 1 numeric scalar expression");
            return dst;
        }
        TypeRef *src = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (!is_numeric_scalar_type(src)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "scalar conversion requires an integer or float scalar",
                     "pass u8..u64, i8..i64, Int, f32, or f64");
        } else if (is_float_scalar_type(src) && is_int_scalar_type(dst)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "float-to-integer conversion may fail on NaN, Inf, or overflow",
                     "use cast_checked(TargetWidth, val) or float_to_int(val)");
        }
        return dst;
    }
    bool is_trunc = strcmp(c, "truncate") == 0;
    TypeRef *dst = (e->u.call.arg_count == 2u)
                       ? coerce_type_arg_expr(ck->arena, ck->prog, e->u.call.args[0].expr, 0u)
                       : NULL;
    if (e->u.call.arg_count != 2u || dst == NULL ||
        (is_trunc ? !is_int_scalar_type(dst) : !is_numeric_scalar_type(dst))) {
        diag_add(ck->dl, e->u.call.arg_count != 2u ? "R309" : "R303", e->line, e->col,
                 is_trunc ? "truncate expects (IntWidthType, int_expr)"
                          : "cast_checked expects (NumericType, numeric_expr)",
                 is_trunc ? "call truncate(u32, val) with integer target and source"
                          : "call cast_checked(u16, val) with numeric target and source");
        return is_trunc ? &TY_INT : &TY_RES_INT;
    }
    e->u.call.args[0].expr->resolved_type = dst;
    TypeRef *src = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (is_trunc ? !is_int_scalar_type(src) : !is_numeric_scalar_type(src)) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 is_trunc ? "truncate source must be an integer scalar"
                          : "cast_checked source must be a numeric scalar",
                 "pass an integer or float scalar expression");
    }
    return is_trunc ? dst : type_make(ck->arena, "Result", dst, &TY_INT);
}

static bool check_trait_prim_builtin(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                     uint32_t effs, TypeRef **out_type) {
    const char *c = e->u.call.callee;
    if (strncmp(c, "__trait_", 8) != 0) { return false; }
    bool is_eq = strncmp(c, "__trait_Eq_", 11) == 0;
    bool is_hash = strncmp(c, "__trait_Hash_", 13) == 0;
    bool is_ord = strncmp(c, "__trait_Ord_", 12) == 0;
    if (!is_eq && !is_hash && !is_ord) { return false; }
    const char *tr_name = is_eq ? "Eq" : (is_hash ? "Hash" : "Ord");
    const char *want_meth = is_eq ? "eq" : (is_hash ? "hash" : "cmp");
    const char *want_sfx = is_eq ? "_eq" : (is_hash ? "_hash" : "_cmp");
    size_t clen = strlen(c);
    size_t slen = strlen(want_sfx);
    if (clen <= slen || strcmp(c + clen - slen, want_sfx) != 0) { return false; }
    uint32_t arity = is_hash ? 1u : 2u;
    if (e->u.call.arg_count != arity) {
        diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for trait method",
                 "check trait method arity");
        *out_type = is_eq ? &TY_BOOL : &TY_INT;
        return true;
    }
    TypeRef *a0 = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    char expected_sym[RAIN_IDENT_LEN_MAX];
    build_impl_fn_name(tr_name, a0, want_meth, expected_sym);
    if (strcmp(expected_sym, c) != 0 || !type_implements_trait(ck->prog, tr_name, a0)) {
        diag_add(ck->dl, "R303", e->u.call.args[0].line, 1u,
                 "argument type mismatch for built-in trait method",
                 "pass matching argument types");
    }
    if (arity == 2u) {
        TypeRef *a1 = check_expr_expect(ck, e->u.call.args[1].expr, env, ret_ty, effs,
                                        MODE_READ, a0);
        bool ok_pair = (strcmp(a0->name, "Slice") == 0 && strcmp(a1->name, "Slice") == 0) ||
                       type_eq(a0, a1);
        if (!ok_pair) {
            diag_add(ck->dl, "R303", e->u.call.args[1].line, 1u,
                     "argument type mismatch for built-in trait method",
                     "pass matching argument types");
        }
    }
    *out_type = is_eq ? &TY_BOOL : &TY_INT;
    return true;
}

static bool check_clone_or_json_builtin(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                        uint32_t effs, TypeRef **out_type) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "__clone_free") == 0 || strcmp(c, "__clone_try") == 0) {
        TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (!type_implements_trait(ck->prog, "Clone", at)) {
            diag_add(ck->dl, "R315", e->line, e->col, "type does not implement Clone",
                     "add derive(Clone) on struct/enum");
        }
        *out_type = strcmp(c, "__clone_free") == 0 ? at : type_make(ck->arena, "Result", at,
                                                                    &TY_INT);
        return true;
    }
    if (strcmp(c, "__json_to") == 0) {
        TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (!type_implements_trait(ck->prog, "Json", at)) {
            diag_add(ck->dl, "R315", e->line, e->col, "type does not implement Json",
                     "add derive(Json) on struct/enum");
        }
        *out_type = type_make(ck->arena, "Result", &TY_BYTES,
                              type_make(ck->arena, "JsonError", NULL, NULL));
        return true;
    }
    if (strcmp(c, "__json_to_buf") == 0) {
        const CallArg *a0 = &e->u.call.args[0];
        const CallArg *a1 = &e->u.call.args[1];
        const char *root = is_mut_place_expr(a1->expr, 0u) ? expr_root_var(a1->expr) : NULL;
        if (root == NULL) {
            diag_add(ck->dl, "R302", e->line, e->col, "inout argument must be a mutable var",
                     "bind ByteBuf to 'var' or 'with var'");
        } else {
            check_expr_alias_owner(ck, env, root, a0->expr, e->line);
        }
        TypeRef *at = check_expr(ck, a0->expr, env, ret_ty, effs, MODE_READ);
        if (!type_implements_trait(ck->prog, "Json", at)) {
            diag_add(ck->dl, "R315", e->line, e->col, "type does not implement Json",
                     "add derive(Json) on struct/enum");
        }
        TypeRef *bt = check_expr(ck, a1->expr, env, ret_ty, effs, MODE_INOUT);
        if (strcmp(bt->name, "ByteBuf") != 0) {
            diag_add(ck->dl, "R303", a1->line, 1u,
                     "second argument to Json.to_json_buf must be ByteBuf",
                     "pass 'inout buf' where buf is a ByteBuf");
        }
        *out_type = type_make(ck->arena, "Result", &TY_UNIT,
                              type_make(ck->arena, "JsonError", NULL, NULL));
        return true;
    }
    if (strcmp(c, "__json_from") == 0) {
        TypeRef *tt = coerce_type_arg_expr(ck->arena, ck->prog, e->u.call.args[0].expr, 0u);
        if (tt == NULL) { tt = &TY_INT; }
        check_decl_type_wf_in_fn(ck, tt, e->line);
        TypeRef *st = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(st->name, "Slice") != 0) {
            diag_add(ck->dl, "R303", e->u.call.args[1].line, 1u,
                     "second argument to Json.from_json must be Slice(r)",
                     "pass a Slice(r) via bytes_slice / buf_slice / str_slice");
        }
        if (!type_implements_trait(ck->prog, "Json", tt)) {
            diag_add(ck->dl, "R315", e->line, e->col, "type does not implement Json",
                     "add derive(Json) on struct/enum");
        }
        *out_type = type_make(ck->arena, "Result", tt,
                              type_make(ck->arena, "JsonError", NULL, NULL));
        return true;
    }
    return false;
}

static TypeRef *check_extern_ffi_builtin(Checker *ck, Expr *e, Env *env,
                                         TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "extern FFI builtin expects 1 argument",
                 "pass 1 argument");
        return (strcmp(c, "extern_ptr_is_null") == 0 || strcmp(c, "extern_fn_is_null") == 0)
                   ? &TY_BOOL : &TY_INT;
    }
    if (strcmp(c, "extern_ptr_null") == 0) {
        TypeRef *tag = coerce_type_arg_expr(ck->arena, ck->prog, e->u.call.args[0].expr, 0u);
        if (tag == NULL || tag->fn_sig != NULL || is_array_type(tag) ||
            type_arg_count(tag) != 0u) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "extern_ptr_null expects a struct Tag type name",
                     "call extern_ptr_null(MyExternTag)");
            return &TY_INT;
        }
        TypeRef *pty = type_make(ck->arena, "ExternPtr", tag, NULL);
        check_decl_type_wf_in_fn(ck, pty, e->line);
        e->u.call.args[0].expr->resolved_type = pty;
        return pty;
    }
    if (strcmp(c, "extern_ptr_is_null") == 0) {
        TypeRef *pt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(pt->name, "ExternPtr") != 0 || type_arg_count(pt) != 1u) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "extern_ptr_is_null expects an ExternPtr(Tag) argument",
                     "pass an ExternPtr(Tag) value");
        }
        return &TY_BOOL;
    }
    if (strcmp(c, "extern_fn_null") == 0) {
        TypeRef *fty = coerce_type_arg_expr(ck->arena, ck->prog, e->u.call.args[0].expr, 0u);
        if (fty == NULL || !type_is_extern_c_fn(fty)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "extern_fn_null expects an extern \"C\" fn(...) -> Ret type",
                     "call extern_fn_null(extern \"C\" fn(...) -> Ret)");
            return &TY_INT;
        }
        check_decl_type_wf_in_fn(ck, fty, e->line);
        e->u.call.args[0].expr->resolved_type = fty;
        return fty;
    }
    TypeRef *ft = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (!type_is_extern_c_fn(ft)) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "extern_fn_is_null expects an extern \"C\" fn(...) value",
                 "pass an extern \"C\" fn(...) pointer");
    }
    return &TY_BOOL;
}

static bool check_builtin_dispatch(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                   uint32_t effs, TypeRef **out_type) {
    if (check_clone_or_json_builtin(ck, e, env, ret_ty, effs, out_type) ||
        check_trait_prim_builtin(ck, e, env, ret_ty, effs, out_type) ||
        check_table_builtin(ck, e, env, ret_ty, effs, out_type)) {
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
    if (check_container_builtin_call(ck, e, env, ret_ty, effs, out_type)) {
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
    if (strcmp(c, "bytes_slice") == 0 || strcmp(c, "buf_slice") == 0) {
        *out_type = check_slice_view_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "str_slice") == 0) {
        *out_type = check_str_slice_builtin(ck, e);
        return true;
    }
    if (strcmp(c, "array_len") == 0 || strcmp(c, "array_slice") == 0) {
        *out_type = check_array_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (storage_width_by_name(c) != SW_NONE || strcmp(c, "cast_checked") == 0 ||
        strcmp(c, "truncate") == 0) {
        *out_type = check_scalar_cast_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (is_slab_builtin_name(c)) {
        *out_type = check_arena_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "extern_ptr_null") == 0 || strcmp(c, "extern_ptr_is_null") == 0 ||
        strcmp(c, "extern_fn_null") == 0 || strcmp(c, "extern_fn_is_null") == 0) {
        *out_type = check_extern_ffi_builtin(ck, e, env, ret_ty, effs);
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
