#include "check_int.h"
#include <stdio.h>
#include <string.h>

static bool cap_paths_overlap(const char *a, const char *b) {
    assert(a != NULL);
    assert(b != NULL);
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la == lb) { return strcmp(a, b) == 0; }
    if (la < lb) { return strncmp(a, b, la) == 0 && b[la] == '.'; }
    return strncmp(a, b, lb) == 0 && a[lb] == '.';
}

static bool cap_overlaps_list(char list[][128], uint32_t count, const char *target) {
    for (uint32_t i = 0u; i < count; i++) {
        if (cap_paths_overlap(list[i], target)) { return true; }
    }
    return false;
}

void check_no_fn_escape(Checker *ck, const TypeRef *ty, const char *where,
                        uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(where != NULL);
    if (ty == NULL || !type_has_fn(ck->prog, ty, 0u)) { return; }
    char msg[200];
    snprintf(msg, sizeof(msg),
             "non-escaping closure/fn value cannot escape via %s", where);
    diag_add(ck->dl, "R105", line, col, msg,
             "keep fn/closure values as local bindings or direct call arguments only");
}

void closure_check_take_outer(Checker *ck, const VarBind *bind, uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(bind != NULL);
    if (ck->closure_depth == 0u || bind->is_free) { return; }
    const ClosureFrame *cf = &ck->closure_stack[ck->closure_depth - 1u];
    if (bind->scope_depth < cf->min_scope) {
        char msg[200];
        snprintf(msg, sizeof(msg),
                 "cannot move (take) outer variable '%s' inside closure", bind->name);
        diag_add(ck->dl, "R203", line, col, msg,
                 "pass outer variable by 'read' or 'inout' instead of moving it");
    }
}

void closure_record_capture(Checker *ck, const Env *env, const VarBind *bind, bool is_mut,
                            uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(bind != NULL);
    if (ck->closure_depth == 0u) { return; }
    for (uint32_t f = 0u; f < ck->closure_depth; f++) {
        ClosureFrame *cf = &ck->closure_stack[f];
        if (bind->scope_depth >= cf->min_scope) { continue; }
        ClosureData *cd = cf->data;
        assert(cd != NULL);
        if (is_mut && !bind->is_mut && !(bind->is_param && bind->param_mode == MODE_INOUT)) {
            diag_add(ck->dl, "R302", line, col,
                     "cannot mutably capture immutable outer variable in closure",
                     "declare outer variable with 'var' or 'inout'");
        }
        if (is_mut && env != NULL) {
            check_owner_lock(ck, env, bind->name, false, false, line, col);
        }
        bool found = false;
        for (uint32_t i = 0u; i < cd->capture_count; i++) {
            if (strcmp(cd->captures[i].name, bind->name) == 0) {
                if (is_mut) { cd->captures[i].is_mut = true; }
                found = true;
                break;
            }
        }
        if (!found) {
            if (cd->capture_count >= RAIN_CLOSURE_CAP_MAX) {
                diag_add(ck->dl, "R003", line, col,
                         "closure exceeds maximum capture limit (16)",
                         "group captured state into a struct");
                return;
            }
            ClosureCapture *cc = &cd->captures[cd->capture_count++];
            memset(cc, 0, sizeof(*cc));
            strncpy(cc->name, bind->name, RAIN_IDENT_LEN_MAX - 1u);
            cc->type_ref = bind->type_ref;
            cc->is_mut = is_mut;
            cc->is_free = bind->is_free;
            cc->scope_depth = bind->scope_depth;
        }
    }
}

static TypeRef *build_fn_type_from_def(Checker *ck, const FnDef *fn) {
    assert(ck != NULL);
    assert(fn != NULL);
    TypeRef *ty = type_make(ck->arena, "@fn", NULL, NULL);
    FnTypeSig *sig = (FnTypeSig *)arena_alloc(ck->arena, sizeof(FnTypeSig));
    sig->param_count = fn->param_count;
    for (uint32_t i = 0u; i < fn->param_count; i++) {
        sig->param_modes[i] = fn->params[i].mode;
        sig->param_types[i] = fn->params[i].type_ref;
    }
    sig->ret_type = fn->ret_type;
    sig->effects = fn->effects & EFF_PANIC;
    ty->fn_sig = sig;
    return ty;
}

TypeRef *check_fn_ref_expr(Checker *ck, Expr *e, const FnDef *fn, uint32_t effs) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(fn != NULL);
    if (is_c_ffi_fn(ck->prog, fn)) {
        diag_add(ck->dl, "R502", e->line, e->col,
                 "cannot pass C-ABI extern fn directly as closure value",
                 "wrap the FFI call in an inline closure |...| { ... }");
    }
    if (fn->param_count > RAIN_FN_TYPE_PARAM_MAX) {
        diag_add(ck->dl, "R003", e->line, e->col,
                 "function has too many parameters for fn(...) value (max 8)",
                 "reduce parameters or group them into a struct");
        return &TY_UNIT;
    }
    uint32_t cap_effs = fn->effects & ~EFF_PANIC;
    if ((cap_effs & ~effs) != 0u) {
        char msg[180];
        snprintf(msg, sizeof(msg),
                 "function '%s' requires capability effect(s) not active at call site", fn->name);
        diag_add(ck->dl, "R501", e->line, e->col, msg,
                 "add required 'with ...' or wrap call in 'handle'");
    }
    const FnTypeSig *esig = ck->expected_fn_sig;
    if ((fn->effects & EFF_PANIC) != 0u && esig != NULL && (esig->effects & EFF_PANIC) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col,
                 "panic-capable function cannot be passed to panic-free fn(...) parameter",
                 "make function panic-free or annotate parameter with 'with Panic'");
    }
    e->kind = EX_FN_REF;
    memset(&e->u.fn_ref, 0, sizeof(e->u.fn_ref));
    strncpy(e->u.fn_ref.mod_name, fn->origin_module, RAIN_IDENT_LEN_MAX - 1u);
    strncpy(e->u.fn_ref.fn_name, fn->name, RAIN_IDENT_LEN_MAX - 1u);
    return build_fn_type_from_def(ck, fn);
}

static bool resolve_closure_params(Checker *ck, Expr *e, const FnTypeSig *esig,
                                   FnTypeSig *out_sig) {
    ClosureData *cd = e->u.closure;
    if (esig != NULL && cd->param_count != esig->param_count) {
        diag_add(ck->dl, "R309", e->line, e->col,
                 "closure parameter count mismatch",
                 "match expected fn(...) parameter count");
        return false;
    }
    out_sig->param_count = cd->param_count;
    for (uint32_t i = 0u; i < cd->param_count; i++) {
        ParamDef *pd = &cd->params[i];
        if (cd->param_has_type[i]) {
            check_decl_type_wf_in_fn(ck, pd->type_ref, pd->line);
            if (esig != NULL &&
                (pd->mode != esig->param_modes[i] ||
                 !type_eq(pd->type_ref, esig->param_types[i]))) {
                diag_add(ck->dl, "R303", pd->line, 1u,
                         "closure parameter type or mode mismatches expected fn signature",
                         "match expected parameter mode and type or omit annotation");
            }
        } else if (esig != NULL) {
            pd->mode = esig->param_modes[i];
            pd->type_ref = esig->param_types[i];
        } else {
            diag_add(ck->dl, "R303", pd->line, 1u,
                     "cannot infer closure parameter type without context",
                     "annotate parameter like |x: Int| or pass directly to a typed fn parameter");
            pd->type_ref = &TY_INT;
        }
        out_sig->param_modes[i] = pd->mode;
        out_sig->param_types[i] = pd->type_ref;
    }
    return true;
}

static TypeRef *resolve_closure_ret_and_effs(Checker *ck, Expr *e, const FnTypeSig *esig,
                                             uint32_t effs, FnTypeSig *out_sig,
                                             uint32_t *out_body_effs) {
    ClosureData *cd = e->u.closure;
    TypeRef *rt = &TY_UNIT;
    if (cd->ret_annot != NULL) {
        check_decl_type_wf_in_fn(ck, cd->ret_annot, e->line);
        check_no_fn_escape(ck, cd->ret_annot, "closure return type", e->line, e->col);
        rt = cd->ret_annot;
        if (esig != NULL && !type_assignable(rt, esig->ret_type)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "closure return type annotation mismatches expected fn signature",
                     "match expected return type");
        }
    } else if (esig != NULL) {
        rt = esig->ret_type;
    }
    bool decl_panic = (cd->eff_annot & EFF_PANIC) != 0u;
    bool exp_panic = (esig != NULL) && ((esig->effects & EFF_PANIC) != 0u);
    if (decl_panic && esig != NULL && !exp_panic) {
        diag_add(ck->dl, "R501", e->line, e->col,
                 "closure declares 'with Panic' but expected panic-free fn(...) parameter",
                 "remove 'with Panic' or annotate parameter with 'with Panic'");
    }
    uint32_t cap_annot = cd->eff_annot & ~EFF_PANIC;
    if ((cap_annot & ~effs) != 0u) {
        diag_add(ck->dl, "R501", e->line, e->col,
                 "closure requires capability effect(s) not active in enclosing scope",
                 "add 'with ...' on enclosing function or wrap in 'handle'");
    }
    bool allow_panic = decl_panic || exp_panic;
    out_sig->ret_type = rt;
    out_sig->effects = allow_panic ? EFF_PANIC : 0u;
    cd->resolved_ret = rt;
    cd->used_effects = (effs & ~EFF_PANIC) | (allow_panic ? EFF_PANIC : 0u);
    *out_body_effs = cd->used_effects;
    return rt;
}

TypeRef *check_expr_closure(Checker *ck, Expr *e, Env *env, uint32_t effs) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(e->u.closure != NULL);
    const FnTypeSig *esig = ck->expected_fn_sig;
    ck->expected_fn_sig = NULL;
    TypeRef *ty = type_make(ck->arena, "@fn", NULL, NULL);
    FnTypeSig *sig = (FnTypeSig *)arena_alloc(ck->arena, sizeof(FnTypeSig));
    ty->fn_sig = sig;
    ClosureData *cd = e->u.closure;
    cd->capture_count = 0u;
    if (!resolve_closure_params(ck, e, esig, sig)) {
        sig->ret_type = esig != NULL ? esig->ret_type : &TY_UNIT;
        cd->resolved_ret = sig->ret_type;
        return ty;
    }
    uint32_t body_effs = 0u;
    TypeRef *rt = resolve_closure_ret_and_effs(ck, e, esig, effs, sig, &body_effs);
    if (ck->closure_depth >= RAIN_AST_DEPTH_MAX) {
        diag_add(ck->dl, "R003", e->line, e->col, "closure nesting depth exceeded",
                 "reduce nested closure depth");
        return ty;
    }
    uint32_t outer_scope = env->count > 0u ? env->items[env->count - 1u].scope_depth : 0u;
    uint32_t cscope = outer_scope + 1u;
    Env *cenv = env_clone(ck, env);
    for (uint32_t i = 0u; i < cd->param_count; i++) {
        ParamDef *pd = &cd->params[i];
        VarBind b = make_local_bind(ck->prog, cenv, pd->name, pd->type_ref,
                                    pd->mode == MODE_INOUT, false, cscope);
        b.is_linear = (pd->mode == MODE_TAKE) && type_is_linear(ck->prog, pd->type_ref, 0u);
        b.is_param = true;
        b.param_mode = pd->mode;
        env_push(ck, cenv, b, pd->line);
    }
    ClosureFrame *cf = &ck->closure_stack[ck->closure_depth++];
    cf->data = cd;
    cf->min_scope = cscope;
    cf->base_env = env->count;
    cf->outer_effs = effs;
    cf->outer_when_depth = ck->when_depth;
    cf->outer_spawn_depth = ck->spawn_depth;
    cf->outer_isolate_depth = ck->isolate_depth;
    YieldTarget saved_yt = ck->yield_target;
    uint32_t saved_wd = ck->when_depth;
    uint32_t saved_sd = ck->spawn_depth;
    ck->yield_target = YIELD_NONE;
    bool ret = check_block(ck, cd->body, cd->body_count, cenv, rt, body_effs, cscope + 1u);
    ck->yield_target = saved_yt;
    ck->when_depth = saved_wd;
    ck->spawn_depth = saved_sd;
    ck->closure_depth -= 1u;
    if (!ret) {
        check_unconsumed_from(ck, cenv, env->count, e->line, "closure exit");
        if (!type_eq(rt, &TY_UNIT)) {
            diag_add(ck->dl, "R311", e->line, e->col,
                     "non-Unit closure may exit without returning a value",
                     "add an explicit return statement on all paths");
        }
    }
    return ty;
}

static void check_closure_call_arg(Checker *ck, const FnTypeSig *sig, uint32_t idx, CallArg *arg,
                                   Env *env, TypeRef *ret_ty, uint32_t effs,
                                   char reads[][128], uint32_t *rcnt,
                                   char writes[][128], uint32_t *wcnt) {
    ParamMode pm = sig->param_modes[idx];
    TypeRef *pt = sig->param_types[idx];
    if (arg->has_explicit_mode && arg->mode != pm) {
        diag_add(ck->dl, "R310", arg->line, 1u, "argument mode mismatches closure parameter mode",
                 "use matching read/inout/take mode");
    }
    bool is_lval = (arg->expr->kind == EX_VAR || arg->expr->kind == EX_FIELD) &&
                   expr_root_var(arg->expr) != NULL;
    if (pm == MODE_INOUT && !is_lval) {
        diag_add(ck->dl, "R302", arg->line, 1u,
                 "inout argument must be a mutable variable or field path",
                 "bind value to a 'var' before passing inout");
    }
    const FnTypeSig *saved_exp = ck->expected_fn_sig;
    ck->expected_fn_sig = (pt != NULL) ? pt->fn_sig : NULL;
    TypeRef *at = check_expr(ck, arg->expr, env, ret_ty, effs, pm);
    ck->expected_fn_sig = saved_exp;
    if (pm == MODE_TAKE && type_is_linear(ck->prog, at, 0u)) {
        ck->pending_linear_temps += 1u;
    }
    bool free_copy = (pm == MODE_TAKE && type_is_free(ck->prog, pt, 0u));
    if (!free_copy && expr_root_var(arg->expr) != NULL) {
        const char *rv = expr_root_var(arg->expr);
        if (pm == MODE_INOUT || pm == MODE_TAKE) {
            if (cap_overlaps_list(writes, *wcnt, rv) || cap_overlaps_list(reads, *rcnt, rv)) {
                diag_add(ck->dl, "R107", arg->line, 1u, "aliasing conflict in closure call",
                         "avoid passing overlapping mutable/read arguments");
            }
            if (*wcnt < RAIN_ARG_COUNT_MAX) { snprintf(writes[(*wcnt)++], 128, "%s", rv); }
        } else {
            if (cap_overlaps_list(writes, *wcnt, rv)) {
                diag_add(ck->dl, "R107", arg->line, 1u, "aliasing conflict in closure call",
                         "avoid aliasing read and inout arguments");
            }
            if (*rcnt < RAIN_ARG_COUNT_MAX) { snprintf(reads[(*rcnt)++], 128, "%s", rv); }
        }
    }
    check_closure_arg_aliases(ck, env, arg->expr, reads, rcnt, writes, wcnt);
    bool ok = (pm == MODE_INOUT) ? type_eq(at, pt) : type_assignable(at, pt);
    if (!ok) {
        char ebuf[96], abuf[96], msg[256];
        fmt_type_ref(pt, ebuf, sizeof(ebuf));
        fmt_type_ref(at, abuf, sizeof(abuf));
        snprintf(msg, sizeof(msg), "closure argument %u mismatch: expected %s, got %s",
                 idx, ebuf, abuf);
        diag_add(ck->dl, "R303", arg->line, arg->expr->col > 0u ? arg->expr->col : 1u, msg,
                 "pass argument matching closure parameter type");
    }
}

TypeRef *check_closure_call(Checker *ck, Expr *e, const VarBind *vb, Env *env,
                            TypeRef *ret_ty, uint32_t effs) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(vb != NULL);
    assert(vb->type_ref != NULL);
    assert(vb->type_ref->fn_sig != NULL);
    const FnTypeSig *sig = vb->type_ref->fn_sig;
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "cannot invoke closure inside 'when' block",
                 "invoke closures outside 'when' blocks to preserve deadlock freedom");
    }
    if (ck->isolate_depth > 0u && vb->scope_depth < ck->isolate_min_scope) {
        diag_add(ck->dl, "R608", e->line, e->col,
                 "cannot invoke outer closure inside 'isolate' block",
                 "only closures defined inside isolate may be called inside isolate");
    }
    closure_record_capture(ck, env, vb, false, e->line, e->col);
    if ((sig->effects & EFF_PANIC) != 0u) {
        check_unmanaged_linear_for_panic(ck, env, e->line);
        if ((effs & EFF_PANIC) == 0u) {
            diag_add(ck->dl, "R501", e->line, e->col,
                     "calling panic-capable closure requires 'with Panic' or 'isolate'",
                     "add 'with Panic' or wrap call in 'isolate { ... }'");
        }
    }
    e->u.call.is_closure_call = true;
    e->u.call.closure_type = vb->type_ref;
    if (e->u.call.arg_count != sig->param_count) {
        diag_add(ck->dl, "R309", e->line, e->col, "closure call argument count mismatch",
                 "match closure parameter count");
        return sig->ret_type;
    }
    char reads[RAIN_ARG_COUNT_MAX][128];
    char writes[RAIN_ARG_COUNT_MAX][128];
    uint32_t rcnt = 0u;
    uint32_t wcnt = 0u;
    if (vb->closure_src != NULL) {
        const ClosureData *cd = vb->closure_src;
        for (uint32_t i = 0u; i < cd->capture_count; i++) {
            if (cd->captures[i].is_mut && wcnt < RAIN_ARG_COUNT_MAX) {
                snprintf(writes[wcnt++], 128, "%s", cd->captures[i].name);
            } else if (!cd->captures[i].is_mut && rcnt < RAIN_ARG_COUNT_MAX) {
                snprintf(reads[rcnt++], 128, "%s", cd->captures[i].name);
            }
        }
    }
    uint32_t saved_pend = ck->pending_linear_temps;
    for (uint32_t i = 0u; i < sig->param_count; i++) {
        check_closure_call_arg(ck, sig, i, &e->u.call.args[i], env, ret_ty, effs,
                               reads, &rcnt, writes, &wcnt);
    }
    ck->pending_linear_temps = saved_pend;
    return sig->ret_type;
}

static void check_cap_alias_one(Checker *ck, const char *name, bool is_mut,
                                uint32_t line, uint32_t col,
                                char reads[][128], uint32_t *rcnt,
                                char writes[][128], uint32_t *wcnt) {
    if (is_mut) {
        if (cap_overlaps_list(writes, *wcnt, name) || cap_overlaps_list(reads, *rcnt, name)) {
            char msg[200];
            snprintf(msg, sizeof(msg),
                     "aliasing conflict: closure mutably captures '%s' used by another argument",
                     name);
            diag_add(ck->dl, "R107", line, col, msg,
                     "avoid passing a variable alongside a closure that mutates it");
        }
        if (*wcnt < RAIN_ARG_COUNT_MAX) { snprintf(writes[(*wcnt)++], 128, "%s", name); }
        return;
    }
    if (cap_overlaps_list(writes, *wcnt, name)) {
        char msg[200];
        snprintf(msg, sizeof(msg),
                 "aliasing conflict: closure captures '%s' mutated by another argument", name);
        diag_add(ck->dl, "R107", line, col, msg,
                 "avoid passing inout of a variable captured by a closure in the same call");
    }
    if (*rcnt < RAIN_ARG_COUNT_MAX) { snprintf(reads[(*rcnt)++], 128, "%s", name); }
}

void check_closure_arg_aliases(Checker *ck, const Env *env, const Expr *e,
                               char reads[][128], uint32_t *rcnt,
                               char writes[][128], uint32_t *wcnt) {
    assert(ck != NULL);
    assert(env != NULL);
    if (e == NULL) { return; }
    if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        const ClosureData *cd = e->u.closure;
        for (uint32_t i = 0u; i < cd->capture_count; i++) {
            check_cap_alias_one(ck, cd->captures[i].name, cd->captures[i].is_mut,
                                e->line, e->col, reads, rcnt, writes, wcnt);
        }
        return;
    }
    if (e->kind == EX_VAR) {
        const VarBind *vb = env_find((Env *)env, e->u.var_name);
        if (vb != NULL && vb->closure_src != NULL) {
            const ClosureData *cd = vb->closure_src;
            for (uint32_t i = 0u; i < cd->capture_count; i++) {
                check_cap_alias_one(ck, cd->captures[i].name, cd->captures[i].is_mut,
                                    e->line, e->col, reads, rcnt, writes, wcnt);
            }
        }
    }
}

void attach_closure_borrows(Checker *ck, VarBind *bind, const Expr *init) {
    assert(ck != NULL);
    assert(bind != NULL);
    if (init == NULL || init->kind != EX_CLOSURE || init->u.closure == NULL) { return; }
    bind->is_closure_val = true;
    bind->is_ptr_view = true;
    bind->closure_src = init->u.closure;
    const ClosureData *cd = init->u.closure;
    for (uint32_t i = 0u; i < cd->capture_count; i++) {
        add_borrow_owner(bind->borrows_owners, &bind->borrows_owner_count, cd->captures[i].name);
    }
}

void check_closure_mut_borrow_read(Checker *ck, const Env *env, const char *name,
                                   uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(env != NULL);
    if (name == NULL || name[0] == '\0' || ck->closure_depth > 0u) { return; }
    for (uint32_t i = 0u; i < env->count; i++) {
        const VarBind *vb = &env->items[i];
        if (vb->closure_src == NULL || vb->moved || !var_used_later(ck, vb)) { continue; }
        const ClosureData *cd = vb->closure_src;
        for (uint32_t m = 0u; m < cd->capture_count; m++) {
            if (cd->captures[m].is_mut && strcmp(cd->captures[m].name, name) == 0) {
                char msg[200];
                snprintf(msg, sizeof(msg),
                         "cannot read '%s' while closure '%s' holds a mutable capture of it",
                         name, vb->name);
                diag_add(ck->dl, "R107", line, col, msg,
                         "finish using closure before reading its mutably captured variable");
                return;
            }
        }
    }
}
