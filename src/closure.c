#include "check_int.h"
#include <stdio.h>
#include <string.h>

void ck_note_closure_eff(Checker *ck, uint32_t eff_mask, bool is_sync, bool is_scope) {
    assert(ck != NULL);
    for (uint32_t i = 0u; i < ck->closure_depth; i++) {
        ClosureFrame *cf = &ck->closure_stack[i];
        cf->actual_effects |= (eff_mask & ~cf->local_handled_effs);
        if (is_sync) { cf->actual_cown_sync = true; }
        if (is_scope) { cf->actual_uses_scope = true; }
    }
}

static void extract_fn_expr_caps(const Checker *ck, const Env *env, const Expr *e,
                                 uint32_t *out_effs, bool *out_sync, bool *out_scope,
                                 bool *out_may_cap) {
    *out_effs = 0u;
    *out_sync = false;
    *out_scope = false;
    *out_may_cap = false;
    if (e == NULL) { return; }
    if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        const ClosureData *cd = e->u.closure;
        *out_may_cap = (cd->capture_count > 0u);
        *out_effs = cd->actual_effects | cd->eff_annot;
        *out_sync = cd->actual_cown_sync || ((cd->actual_effects &
                    (EFF_NET | EFF_FILES | EFF_FFI | EFF_PROCESS)) != 0u);
        *out_scope = cd->actual_uses_scope;
        return;
    }
    if (e->kind == EX_FN_REF) {
        const FnDef *fn = find_fn_def(ck->prog, e->u.fn_ref.mod_name, e->u.fn_ref.fn_name);
        if (fn != NULL) {
            *out_effs = fn->effects;
            *out_sync = fn->uses_cown_sync || fn->param_sync_mask != 0u ||
                        ((fn->effects & (EFF_NET | EFF_FILES | EFF_FFI | EFF_PROCESS)) != 0u);
            *out_scope = fn->uses_scope;
        }
        return;
    }
    if (e->kind == EX_VAR && !e->is_const_ref) {
        const VarBind *vb = env_find((Env *)env, e->u.var_name);
        if (vb != NULL && type_is_fn(vb->type_ref)) {
            const FnTypeSig *vs = vb->type_ref->fn_sig;
            *out_may_cap = vb->fn_may_capture;
            *out_effs = vs->effects | vb->fn_hidden_effects;
            *out_sync = fn_sig_is_unsync(vs) || vb->fn_hidden_sync;
            *out_scope = vb->fn_hidden_scope;
            return;
        }
    }
    if (e->resolved_type != NULL && e->resolved_type->fn_sig != NULL) {
        *out_effs = e->resolved_type->fn_sig->effects;
        *out_sync = fn_sig_is_unsync(e->resolved_type->fn_sig);
    }
}

void check_storable_fn_expr(Checker *ck, const Env *env, const Expr *e,
                            const TypeRef *target_ty, const char *where,
                            uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(where != NULL);
    const TypeRef *ty = target_ty != NULL ? target_ty : (e != NULL ? e->resolved_type : NULL);
    if (ty == NULL || !type_is_fn(ty) || type_is_extern_c_fn(ty)) { return; }
    uint32_t used_effs = 0u;
    bool used_sync = false;
    bool used_scope = false;
    bool may_cap = false;
    extract_fn_expr_caps(ck, env, e, &used_effs, &used_sync, &used_scope, &may_cap);
    if (may_cap) {
        char msg[200];
        snprintf(msg, sizeof(msg),
                 "non-escaping closure/fn value cannot escape via %s", where);
        diag_add(ck->dl, "R105", line, col, msg,
                 "keep fn/closure values as local bindings or direct call arguments only");
        return;
    }
    const FnTypeSig *tsig = ty->fn_sig;
    uint32_t unlisted = used_effs & ~tsig->effects;
    if ((unlisted & EFF_FFI) != 0u) {
        diag_add(ck->dl, "R502", line, col,
                 "stored fn(...) pointer cannot smuggle unlisted 'Ffi' effect",
                 "annotate fn(...) type with 'with Ffi'");
    } else if (unlisted != 0u) {
        diag_add(ck->dl, "R501", line, col,
                 "stored fn(...) pointer cannot bind function or closure with unlisted effect(s)",
                 "annotate fn(...) type with 'with <Effect>' (or '+ <Effect>')");
    }
    if (!fn_sig_is_unsync(tsig) && e != NULL && e->kind == EX_FN_REF) {
        ((Expr *)e)->u.fn_ref.sync_required = true;
    }
    if (used_scope) {
        diag_add(ck->dl, "R608", line, col,
                 "cannot store task-spawning (scope/spawn) function in fn(...) pointer",
                 "keep parallel scope/spawn functions as direct calls");
    } else if (used_sync && !fn_sig_is_unsync(tsig)) {
        diag_add(ck->dl, "R606", line, col,
                 "sync fn(...) pointer cannot bind function/closure using 'when' or blocking I/O",
                 "annotate fn(...) type with blocking effect or 'with CownSync'");
    }
}

void closure_check_take_outer(Checker *ck, const Env *env, const VarBind *bind,
                              uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(bind != NULL);
    if (ck->closure_depth == 0u || bind->is_free) { return; }
    const ClosureFrame *cf = &ck->closure_stack[ck->closure_depth - 1u];
    if ((uint32_t)(bind - env->items) < cf->base_env) {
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
    assert(env != NULL);
    if (ck->closure_depth == 0u) { return; }
    for (uint32_t f = 0u; f < ck->closure_depth; f++) {
        ClosureFrame *cf = &ck->closure_stack[f];
        if ((uint32_t)(bind - env->items) >= cf->base_env) { continue; }
        ClosureData *cd = cf->data;
        assert(cd != NULL);
        if (is_mut && !bind->is_mut && !(bind->is_param && bind->param_mode == MODE_INOUT)) {
            diag_add(ck->dl, "R302", line, col,
                     "cannot mutably capture immutable outer variable in closure",
                     "declare outer variable with 'var' or 'inout'");
        }
        if (is_mut) {
            check_owner_lock(ck, env, bind->name, false, false, line, col);
        }
        bool found = false;
        for (uint32_t i = 0u; i < cd->capture_count; i++) {
            if (cd->captures[i].binding_index == (uint32_t)(bind - env->items)) {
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
            cc->binding_index = (uint32_t)(bind - env->items);
        }
    }
}

static TypeRef *build_fn_type_from_def(Checker *ck, const FnDef *fn, const FnTypeSig *esig) {
    assert(ck != NULL);
    assert(fn != NULL);
    if (fn->region_param_count != 0u) {
        diag_add(ck->dl, "R101", fn->line, 1u, "callback cannot bind function regions",
                 "call region-parameterized functions directly or wrap the call in a closure");
    } else {
        check_callback_return(fn->ret_type, ck->dl, fn->line, 1u);
    }
    TypeRef *ty = type_make(ck->arena, "@fn", NULL, NULL);
    FnTypeSig *sig = (FnTypeSig *)arena_alloc(ck->arena, sizeof(FnTypeSig));
    sig->param_count = fn->param_count;
    for (uint32_t i = 0u; i < fn->param_count; i++) {
        sig->param_modes[i] = fn->params[i].mode;
        sig->param_types[i] = fn->params[i].type_ref;
    }
    sig->ret_type = fn->ret_type;
    bool open_ret = (esig != NULL && esig->ret_type == NULL);
    if (esig != NULL && esig->is_extern_c) {
        sig->is_extern_c = true;
        sig->effects = 0u;
        sig->uses_cown_sync = false;
    } else if (esig != NULL && !open_ret) {
        sig->effects = (fn->effects & esig->effects) | (fn->effects & EFF_PANIC);
        sig->uses_cown_sync = esig->uses_cown_sync &&
                              (fn->uses_cown_sync || fn->param_sync_mask != 0u);
    } else {
        sig->effects = fn->effects;
        sig->uses_cown_sync = fn->uses_cown_sync || fn->param_sync_mask != 0u;
    }
    ty->fn_sig = sig;
    return ty;
}

static void validate_extern_c_fn_ref(Checker *ck, Expr *e, const FnDef *fn) {
    uint32_t bad_effs = fn->effects & ~EFF_PANIC;
    if ((bad_effs & EFF_FFI) != 0u && !is_c_ffi_fn(ck->prog, fn)) {
        diag_add(ck->dl, "R502", e->line, e->col,
                 "extern \"C\" callback cannot require 'Ffi' effect",
                 "keep C-to-Rain callbacks pure or Panic-only");
    } else if ((bad_effs & ~EFF_FFI) != 0u) {
        diag_add(ck->dl, "R501", e->line, e->col,
                 "extern \"C\" callback cannot require OS capability effects",
                 "keep C callbacks pure; foreign entry zeroes thread capabilities");
    }
    if (fn->uses_scope) {
        diag_add(ck->dl, "R608", e->line, e->col,
                 "extern \"C\" callback cannot launch scope/spawn tasks",
                 "keep parallel scope/spawn tasks outside C callbacks");
    } else if (fn->uses_cown_sync || fn->param_sync_mask != 0u) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "extern \"C\" callback cannot enter 'when' or perform blocking fiber I/O",
                 "foreign entry detaches fiber context; keep C callbacks synchronous");
    }
    e->u.fn_ref.is_extern_c = true;
    e->u.fn_ref.sync_required = true;
}

TypeRef *check_fn_ref_expr(Checker *ck, Expr *e, const FnDef *fn, uint32_t effs) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(fn != NULL);
    if (is_c_ffi_fn(ck->prog, fn)) {
        diag_add(ck->dl, "R502", e->line, e->col,
                 "cannot pass C-ABI extern fn directly as closure value",
                 "wrap the FFI call in a Rain fn or closure with 'with Ffi'");
    }
    if (fn->param_count > RAIN_FN_TYPE_PARAM_MAX) {
        diag_add(ck->dl, "R003", e->line, e->col,
                 "function has too many parameters for fn(...) value (max 8)",
                 "reduce parameters or group them into a struct");
        return &TY_UNIT;
    }
    if (ck->isolate_depth > 0u && fn->uses_scope) {
        diag_add(ck->dl, "R608", e->line, e->col, "task-launching callback inside isolate",
                 "keep scope/spawn functions outside isolate blocks");
    }
    const FnTypeSig *esig = ck->expected_fn_sig;
    bool is_ext_c = (esig != NULL && esig->is_extern_c);
    bool open_ret = (esig != NULL && esig->ret_type == NULL);
    uint32_t covered = (esig != NULL && !open_ret) ? esig->effects : 0u;
    uint32_t cap_effs = (fn->effects & ~EFF_PANIC) & ~covered;
    if (!is_ext_c && esig != NULL && (cap_effs & ~effs) != 0u) {
        char msg[180];
        snprintf(msg, sizeof(msg),
                 "function '%s' requires capability effect(s) not active or declared on fn(...)",
                 fn->name);
        diag_add(ck->dl, (cap_effs & EFF_FFI) != 0u ? "R502" : "R501", e->line, e->col, msg,
                 "add 'with ...' on fn(...) type or activate capability at call site");
    }
    if (!is_ext_c && (fn->effects & EFF_PANIC) != 0u && esig != NULL &&
        (open_ret ? (effs & EFF_PANIC) == 0u : (esig->effects & EFF_PANIC) == 0u)) {
        diag_add(ck->dl, "R501", e->line, e->col,
                 "panic-capable function cannot be passed to panic-free fn(...) type",
                 "make function panic-free or annotate fn(...) type with 'with Panic'");
    }
    e->kind = EX_FN_REF;
    memset(&e->u.fn_ref, 0, sizeof(e->u.fn_ref));
    strncpy(e->u.fn_ref.mod_name, fn->origin_module, RAIN_IDENT_LEN_MAX - 1u);
    strncpy(e->u.fn_ref.fn_name, fn->name, RAIN_IDENT_LEN_MAX - 1u);
    if (is_ext_c) {
        validate_extern_c_fn_ref(ck, e, fn);
    }
    return build_fn_type_from_def(ck, fn, esig);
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
    bool open_ret = (esig != NULL && esig->ret_type == NULL) ||
                    (esig == NULL && cd->is_expr_body);
    TypeRef *rt = open_ret ? NULL : &TY_UNIT;
    if (cd->ret_annot != NULL) {
        check_decl_type_wf_in_fn(ck, cd->ret_annot, e->line);
        rt = cd->ret_annot;
        if (esig != NULL && !open_ret && !type_assignable(rt, esig->ret_type)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "closure return type annotation mismatches expected fn signature",
                     "match expected return type");
        }
    } else if (esig != NULL && !open_ret) {
        rt = esig->ret_type;
    }
    uint32_t exp_effs = (esig != NULL && !open_ret) ? esig->effects : 0u;
    bool is_ext_c = (esig != NULL && esig->is_extern_c);
    bool decl_panic = (cd->eff_annot & EFF_PANIC) != 0u;
    bool exp_panic = (exp_effs & EFF_PANIC) != 0u;
    if (!is_ext_c && decl_panic && esig != NULL &&
        (open_ret ? (effs & EFF_PANIC) == 0u : !exp_panic)) {
        diag_add(ck->dl, "R501", e->line, e->col,
                 "closure declares 'with Panic' but expected panic-free fn(...) signature",
                 "remove 'with Panic' or annotate fn(...) type with 'with Panic'");
    }
    uint32_t cap_annot = cd->eff_annot & ~EFF_PANIC;
    if (is_ext_c && cap_annot != 0u) {
        diag_add(ck->dl, (cap_annot & EFF_FFI) != 0u ? "R502" : "R501", e->line, e->col,
                 "extern \"C\" callback closure cannot declare OS or Ffi capability effects",
                 "keep C callbacks pure or Panic-only");
    } else if (!is_ext_c && esig != NULL && !open_ret && ((cap_annot & ~exp_effs) & ~effs) != 0u) {
        diag_add(ck->dl, "R501", e->line, e->col,
                 "closure declares effect(s) not permitted by expected fn(...) or enclosing scope",
                 "annotate expected fn(...) type with 'with ...'");
    }
    bool allow_panic = is_ext_c || decl_panic || exp_panic;
    out_sig->ret_type = rt != NULL ? rt : &TY_UNIT;
    out_sig->is_extern_c = is_ext_c;
    out_sig->effects = is_ext_c ? 0u
                     : (esig != NULL && !open_ret)
                           ? ((cap_annot & exp_effs) | (allow_panic ? EFF_PANIC : 0u))
                           : (cap_annot | (allow_panic ? EFF_PANIC : 0u));
    out_sig->uses_cown_sync = (!is_ext_c && esig != NULL && !open_ret)
                                  ? esig->uses_cown_sync : false;
    cd->resolved_ret = out_sig->ret_type;
    cd->used_effects = is_ext_c ? EFF_PANIC
                                : ((effs & ~EFF_PANIC) | (exp_effs & ~EFF_PANIC) | cap_annot |
                                   (allow_panic ? EFF_PANIC : 0u));
    *out_body_effs = cd->used_effects;
    return rt;
}

static bool run_closure_body(Checker *ck, ClosureData *cd, Env *cenv, TypeRef **rt,
                             uint32_t body_effs, uint32_t cscope, uint32_t base_env) {
    ClosureFrame *cf = &ck->closure_stack[ck->closure_depth++];
    memset(cf, 0, sizeof(*cf));
    cf->data = cd;
    cf->base_env = base_env;
    cf->outer_when_depth = ck->when_depth;
    cf->outer_spawn_depth = ck->spawn_depth;
    cf->outer_isolate_depth = ck->isolate_depth;
    YieldTarget saved_yt = ck->yield_target;
    uint32_t pending = ck->pending_linear_temps;
    bool mutated = ck->when_mutated;
    TypeRef **saved_inf = ck->infer_ret_slot;
    TypeRef *inf_ret = NULL;
    ck->pending_linear_temps = 0u;
    ck->yield_target = YIELD_NONE;
    ck->infer_ret_slot = (*rt == NULL) ? &inf_ret : NULL;
    bool ret = check_block(ck, cd->body, cd->body_count, cenv, *rt, body_effs, cscope + 1u);
    cd->actual_effects = cf->actual_effects | (cd->eff_annot & EFF_PANIC);
    cd->actual_cown_sync = cf->actual_cown_sync;
    cd->actual_uses_scope = cf->actual_uses_scope;
    ck->infer_ret_slot = saved_inf;
    ck->yield_target = saved_yt;
    ck->pending_linear_temps = pending;
    ck->when_mutated = mutated;
    ck->closure_depth -= 1u;
    if (*rt == NULL) { *rt = (inf_ret != NULL) ? inf_ret : &TY_UNIT; }
    return ret;
}

static void finalize_extern_c_closure(Checker *ck, const Expr *e, ClosureData *cd) {
    cd->is_extern_c = true;
    if (cd->capture_count > 0u) {
        diag_add(ck->dl, "R105", e->line, e->col,
                 "extern \"C\" callback closure cannot capture outer variables",
                 "pass state explicitly via an ExternPtr(Tag) user_data parameter");
    }
    if (cd->actual_uses_scope) {
        diag_add(ck->dl, "R608", e->line, e->col,
                 "extern \"C\" callback cannot launch scope/spawn tasks",
                 "keep parallel scope/spawn tasks outside C callbacks");
    } else if (cd->actual_cown_sync) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "extern \"C\" callback cannot enter 'when' or perform blocking fiber I/O",
                 "foreign entry detaches fiber context; keep C callbacks synchronous");
    }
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
        sig->ret_type = (esig != NULL && esig->ret_type != NULL) ? esig->ret_type : &TY_UNIT;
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
    uint32_t outer_scope = ck->block_depth ? ck->block_stack[ck->block_depth - 1u].scope_depth : 0u;
    uint32_t cscope = outer_scope + 1u;
    Env *cenv = env_clone(ck, env);
    for (uint32_t i = 0u; i < cd->param_count; i++) {
        ParamDef *pd = &cd->params[i];
        VarBind b = make_local_bind(ck, cenv, pd->name, pd->type_ref,
                                    pd->mode == MODE_INOUT, false, cscope);
        b.is_linear = (pd->mode == MODE_TAKE) && type_is_linear(ck->prog, pd->type_ref, 0u);
        b.is_param = true;
        b.param_mode = pd->mode;
        env_push(ck, cenv, b, pd->line);
    }
    bool ret = run_closure_body(ck, cd, cenv, &rt, body_effs, cscope, env->count);
    sig->ret_type = rt;
    cd->resolved_ret = rt;
    if (!ret) {
        check_unconsumed_from(ck, cenv, env->count, e->line, "closure exit");
        if (!type_eq(rt, &TY_UNIT)) {
            diag_add(ck->dl, "R311", e->line, e->col,
                     "non-Unit closure may exit without returning a value",
                     "add an explicit return statement on all paths");
        }
    }
    for (uint32_t i = 0u; i < env->count; i++) {
        merge_loans(&ck->env_arena, &env->items[i].loans, &cenv->items[i].loans);
        merge_arena_monotonic(ck, &env->items[i], cenv->items[i].arena_removed,
                              cenv->items[i].arena_infallible, e->line, e->col);
    }
    if (esig != NULL && esig->is_extern_c) {
        finalize_extern_c_closure(ck, e, cd);
    }
    return ty;
}

static void ensure_loan_words(RainArena *arena, ClosureLoans *loans, uint32_t need) {
    assert(arena != NULL);
    assert(loans != NULL);
    if (loans->words >= need) { return; }
    uint32_t max_w = (RAIN_TABLE_HARD_MAX + 63u) / 64u;
    uint32_t nw = loans->words == 0u ? 2u : loans->words;
    while (nw < need && nw < max_w) {
        nw = nw > max_w / 2u ? max_w : nw * 2u;
    }
    assert(nw >= need);
    uint64_t *nr = (uint64_t *)arena_alloc(arena, sizeof(uint64_t) * (size_t)nw);
    uint64_t *nwr = (uint64_t *)arena_alloc(arena, sizeof(uint64_t) * (size_t)nw);
    memset(nr, 0, sizeof(uint64_t) * (size_t)nw);
    memset(nwr, 0, sizeof(uint64_t) * (size_t)nw);
    if (loans->words > 0u) {
        memcpy(nr, loans->read, sizeof(uint64_t) * (size_t)loans->words);
        memcpy(nwr, loans->write, sizeof(uint64_t) * (size_t)loans->words);
    }
    loans->read = nr;
    loans->write = nwr;
    loans->words = nw;
}

ClosureLoans clone_loans(RainArena *arena, const ClosureLoans *src) {
    assert(arena != NULL);
    assert(src != NULL);
    ClosureLoans out = {NULL, NULL, 0u, src->unknown};
    if (src->words > 0u) {
        out.read = (uint64_t *)arena_alloc(arena, sizeof(uint64_t) * (size_t)src->words);
        out.write = (uint64_t *)arena_alloc(arena, sizeof(uint64_t) * (size_t)src->words);
        memcpy(out.read, src->read, sizeof(uint64_t) * (size_t)src->words);
        memcpy(out.write, src->write, sizeof(uint64_t) * (size_t)src->words);
        out.words = src->words;
    }
    return out;
}

bool closure_has_loan(const ClosureLoans *loans, uint32_t idx, bool mut_only) {
    assert(loans != NULL);
    uint32_t w = idx / 64u;
    if (w >= loans->words) { return false; }
    uint64_t bits = loans->write[w];
    if (!mut_only) { bits |= loans->read[w]; }
    return (bits & (UINT64_C(1) << (idx % 64u))) != 0u;
}

void mark_loan(RainArena *arena, ClosureLoans *loans, uint32_t idx, bool mut) {
    assert(arena != NULL);
    assert(loans != NULL);
    assert(idx < RAIN_TABLE_HARD_MAX);
    uint32_t w = idx / 64u;
    ensure_loan_words(arena, loans, w + 1u);
    uint64_t *bits = mut ? loans->write : loans->read;
    bits[w] |= UINT64_C(1) << (idx % 64u);
}

void merge_loans(RainArena *arena, ClosureLoans *out, const ClosureLoans *in) {
    assert(arena != NULL);
    assert(out != NULL);
    assert(in != NULL);
    out->unknown |= in->unknown;
    if (in->words == 0u) { return; }
    ensure_loan_words(arena, out, in->words);
    for (uint32_t i = 0u; i < in->words; i++) {
        out->read[i] |= in->read[i];
        out->write[i] |= in->write[i];
    }
}

bool has_known_loans(const ClosureLoans *loans) {
    assert(loans != NULL);
    for (uint32_t i = 0u; i < loans->words; i++) {
        if (loans->read[i] || loans->write[i]) { return true; }
    }
    return false;
}

ClosureLoans closure_expr_loans(Checker *ck, const Env *env, const Expr *e) {
    assert(ck != NULL);
    ClosureLoans loans = {0};
    if (e->kind == EX_VAR || (e->kind == EX_CALL && e->u.call.is_closure_call)) {
        const char *name = e->kind == EX_VAR ? e->u.var_name : e->u.call.callee;
        const VarBind *v = env_find((Env *)env, name);
        if (v != NULL && type_is_fn(v->type_ref)) {
            loans = clone_loans(&ck->env_arena, &v->loans);
            loans.unknown |= v->fn_may_capture && v->is_param;
        }
    } else if (e->kind == EX_CLOSURE) {
        const ClosureData *cd = e->u.closure;
        for (uint32_t i = 0u; i < cd->capture_count; i++) {
            const ClosureCapture *cc = &cd->captures[i];
            assert(cc->binding_index < env->count);
            const VarBind *v = &env->items[cc->binding_index];
            mark_loan(&ck->env_arena, &loans, cc->binding_index, cc->is_mut);
            loans.unknown |= type_is_fn(v->type_ref) && v->fn_may_capture && v->is_param;
            merge_loans(&ck->env_arena, &loans, &v->loans);
        }
    }
    return loans;
}

void attach_binding_loans(Checker *ck, VarBind *bind, const Env *env, const Expr *init) {
    assert(ck != NULL);
    assert(bind != NULL);
    if (!type_is_fn(bind->type_ref)) {
        if (init->kind == EX_VAR) {
            const VarBind *src = env_find((Env *)env, init->u.var_name);
            bool plain_copy = src != NULL && src->is_free &&
                              !type_has_ptr_view(ck->prog, src->type_ref, 0u) &&
                              !type_has_any_region(ck->prog, src->type_ref);
            if (src != NULL && !plain_copy) {
                bind->loans = clone_loans(&ck->env_arena, &src->loans);
            }
        } else if (init == ck->last_branch_expr) {
            merge_loans(&ck->env_arena, &bind->loans, &ck->last_branch_loans);
        }
        return;
    }
    bind->loans = closure_expr_loans(ck, env, init);
    bind->is_ptr_view |= has_known_loans(&bind->loans);
    uint32_t heff = 0u;
    bool hsync = false;
    bool hscope = false;
    bool mcap = false;
    extract_fn_expr_caps(ck, env, init, &heff, &hsync, &hscope, &mcap);
    bind->fn_may_capture = mcap;
    bind->fn_hidden_effects = heff;
    bind->fn_hidden_sync = hsync;
    bind->fn_hidden_scope = hscope;
}

static bool loans_conflict(const ClosureLoans *a, const ClosureLoans *b) {
    uint32_t n = a->words < b->words ? a->words : b->words;
    for (uint32_t i = 0u; i < n; i++) {
        if ((a->write[i] & (b->read[i] | b->write[i])) ||
            (a->read[i] & b->write[i])) { return true; }
    }
    return false;
}

static ClosureLoans argument_loans(Checker *ck, const Env *env, const Expr *expr,
                                   const ParamDef *pd) {
    ClosureLoans out = {0};
    if (pd->mode == MODE_TAKE && type_is_free(ck->prog, pd->type_ref, 0u) &&
        !type_has_ptr_view(ck->prog, pd->type_ref, 0u)) { return out; }
    const char *root = expr_root_var(expr);
    const VarBind *v = root == NULL ? NULL : env_find((Env *)env, root);
    if (v != NULL) {
        mark_loan(&ck->env_arena, &out, (uint32_t)(v - env->items), pd->mode != MODE_READ);
        if (!type_is_fn(v->type_ref)) { merge_loans(&ck->env_arena, &out, &v->loans); }
    } else if (expr->resolved_type != NULL) {
        out = resolve_borrow_owners(ck, env, expr->resolved_type);
    }
    return out;
}

void check_call_closure_loans(Checker *ck, Env *env, const Expr *e, const FnDef *fn,
                              const VarBind *callee) {
    bool has_callback = callee != NULL;
    for (uint32_t i = 0u; !has_callback && i < fn->param_count; i++) {
        has_callback = type_is_fn(fn->params[i].type_ref);
    }
    if (!has_callback) { return; }
    ClosureLoans captures = {0};
    ClosureLoans args = {0};
    if (callee != NULL) {
        captures = clone_loans(&ck->env_arena, &callee->loans);
        captures.unknown |= callee->fn_may_capture && callee->is_param;
    }
    bool scoped = false;
    for (uint32_t i = 0u; i < fn->param_count; i++) {
        const Expr *arg = e->u.call.args[i].expr;
        if (arg->resolved_type == NULL) { continue; }
        const TypeRef *ty = arg->resolved_type;
        if (strcmp(ty->name, "Cown") == 0 && ty->arg1 != NULL) { scoped = true; }
        ClosureLoans own = argument_loans(ck, env, arg, &fn->params[i]);
        ClosureLoans hidden = {0};
        if (type_is_fn(ty)) { hidden = closure_expr_loans(ck, env, arg); }
        if (loans_conflict(&captures, &own) || loans_conflict(&captures, &hidden) ||
            loans_conflict(&args, &hidden)) {
            diag_add(ck->dl, "R107", arg->line, arg->col, "conflicting callback capture",
                     "pass disjoint captures and mutable arguments");
        }
        merge_loans(&ck->env_arena, &args, &own);
        merge_loans(&ck->env_arena, &captures, &hidden);
    }
    for (uint32_t i = 0u; i < env->count; i++) {
        if (!closure_has_loan(&captures, i, false)) { continue; }
        const VarBind *v = &env->items[i];
        bool mut = closure_has_loan(&captures, i, true);
        check_scope_parent_access(ck, v, mut ? MODE_INOUT : MODE_READ, e->line, e->col);
        if (mut) { clear_var_cown_neqs(env, v->name); }
        if (scoped && ((mut && type_has_cown(ck->prog, v->type_ref, 0u)) ||
                       (strcmp(v->type_ref->name, "Cown") == 0 &&
                        type_has_cown(ck->prog, v->type_ref->arg0, 0u)))) {
            diag_add(ck->dl, "R101", e->line, e->col, "scoped cown may escape through a capture",
                     "keep scoped cowns local to the owning block");
            break;
        }
    }
    if (scoped && captures.unknown) {
        diag_add(ck->dl, "R101", e->line, e->col, "unknown callback may store a scoped cown",
                 "keep scoped cowns local to the owning block");
    }
}

TypeRef *check_closure_call(Checker *ck, Expr *e, const VarBind *vb, Env *env,
                            TypeRef *ret_ty, uint32_t effs) {
    assert(vb != NULL);
    assert(type_is_fn(vb->type_ref));
    check_var_access_barriers(ck, vb, MODE_READ, e->line, e->col);
    closure_record_capture(ck, env, vb, false, e->line, e->col);
    const FnTypeSig *sig = vb->type_ref->fn_sig;
    ParamDef params[RAIN_FN_TYPE_PARAM_MAX] = {0};
    FnDef fn = {0};
    snprintf(fn.name, sizeof(fn.name), "%s", vb->name);
    fn.params = params;
    fn.param_count = sig->param_count;
    fn.ret_type = sig->ret_type;
    fn.effects = sig->effects | vb->fn_hidden_effects;
    fn.uses_cown_sync = (vb->is_param && vb->fn_may_capture) ||
                        fn_sig_is_unsync(sig) || vb->fn_hidden_sync;
    fn.uses_scope = (vb->is_param && vb->fn_may_capture) || vb->fn_hidden_scope;
    if (sig->is_extern_c) {
        fn.effects |= EFF_FFI;
        fn.uses_cown_sync = true;
    }
    for (uint32_t i = 0u; i < sig->param_count; i++) {
        snprintf(params[i].name, sizeof(params[i].name), "arg%u", i + 1u);
        params[i].mode = sig->param_modes[i];
        params[i].type_ref = sig->param_types[i];
        if (i < 64u && type_is_fn(sig->param_types[i])) {
            fn.param_escape_mask |= (UINT64_C(1) << i);
        }
    }
    e->u.call.is_closure_call = true;
    e->u.call.closure_is_unsync = fn.uses_cown_sync;
    e->u.call.closure_type = vb->type_ref;
    return check_user_call(ck, e, &fn, env, ret_ty, effs, vb);
}

void check_closure_mut_borrow_read(Checker *ck, const Env *env, const char *name,
                                   uint32_t line, uint32_t col) {
    assert(ck != NULL);
    const VarBind *owner = env_find((Env *)env, name);
    if (owner == NULL) { return; }
    uint32_t idx = (uint32_t)(owner - env->items);
    for (uint32_t i = 0u; i < env->count; i++) {
        const VarBind *v = &env->items[i];
        if (v->moved || !closure_has_loan(&v->loans, idx, true)) { continue; }
        if (!var_used_later(ck, v)) { continue; }
        diag_add(ck->dl, "R107", line, col, "cannot read a live callback's mutable capture",
                 "finish using the callback before reading its capture");
        return;
    }
}
