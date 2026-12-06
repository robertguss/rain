#include "rainc.h"
#include <stdio.h>
#include <string.h>

const TraitDef *find_trait_def(const Program *prog, const char *name) {
    assert(prog != NULL);
    assert(name != NULL);
    for (uint32_t i = 0u; i < prog->trait_count; i++) {
        if (strcmp(prog->traits[i].name, name) == 0) {
            return &prog->traits[i];
        }
    }
    return NULL;
}

static bool is_builtin_trait_name(const char *name) {
    return strcmp(name, "Eq") == 0 || strcmp(name, "Hash") == 0 || strcmp(name, "Ord") == 0;
}

static bool is_builtin_trait_prim(const TypeRef *ty) {
    if (ty == NULL) { return false; }
    return strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Bool") == 0 ||
           strcmp(ty->name, "Bytes") == 0 || strcmp(ty->name, "Slice") == 0;
}

static bool is_builtin_trait_impl(const char *trait_name, const TypeRef *ty) {
    return is_builtin_trait_name(trait_name) && is_builtin_trait_prim(ty);
}

static const char *impl_type_tag(const TypeRef *ty, char buf[96]) {
    assert(ty != NULL);
    if (strcmp(ty->name, "Slice") == 0) {
        strcpy(buf, "Slice");
        return buf;
    }
    char raw[128];
    c_mangle_name(ty, raw);
    if (strlen(raw) < 32u) {
        strcpy(buf, raw);
        return buf;
    }
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0u; raw[i] != '\0'; i++) {
        h ^= (uint64_t)(uint8_t)raw[i];
        h *= 1099511628211ull;
    }
    snprintf(buf, 96, "%.18s_%08llx", raw, (unsigned long long)(h & 0xffffffffull));
    return buf;
}

void build_impl_fn_name(const char *trait_name, const TypeRef *target_ty,
                        const char *method_name, char out[RAIN_IDENT_LEN_MAX]) {
    assert(trait_name != NULL);
    assert(target_ty != NULL);
    assert(method_name != NULL);
    assert(out != NULL);
    char tag[96];
    (void)impl_type_tag(target_ty, tag);
    if (is_builtin_trait_impl(trait_name, target_ty)) {
        snprintf(out, RAIN_IDENT_LEN_MAX, "__trait_%s_%s_%s", trait_name, tag, method_name);
        return;
    }
    char full[256];
    snprintf(full, sizeof(full), "__impl_%s__%s__%s", trait_name, tag, method_name);
    if (strlen(full) < RAIN_IDENT_LEN_MAX) {
        strcpy(out, full);
        return;
    }
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0u; full[i] != '\0'; i++) {
        h ^= (uint64_t)(uint8_t)full[i];
        h *= 1099511628211ull;
    }
    snprintf(out, RAIN_IDENT_LEN_MAX, "__impl_%.20s_%08llx", method_name,
             (unsigned long long)(h & 0xffffffffull));
}

static bool impl_target_eq(const TypeRef *a, const TypeRef *b) {
    if (a == NULL || b == NULL) { return false; }
    if (strcmp(a->name, "Slice") == 0 && strcmp(b->name, "Slice") == 0) { return true; }
    return type_eq(a, b);
}

static const ImplDef *find_impl_def(const Program *prog, const char *trait_name,
                                    const TypeRef *ty) {
    assert(prog != NULL);
    assert(trait_name != NULL);
    if (ty == NULL) { return NULL; }
    for (uint32_t i = 0u; i < prog->impl_count; i++) {
        if (strcmp(prog->impls[i].trait_name, trait_name) == 0 &&
            impl_target_eq(prog->impls[i].target_type, ty)) {
            return &prog->impls[i];
        }
    }
    return NULL;
}

void resolve_trait_c_symbol(const Program *prog, const char *trait_name,
                            const TypeRef *target_ty, const char *method_name,
                            char out_sym[160]) {
    assert(prog != NULL);
    assert(trait_name != NULL);
    assert(target_ty != NULL);
    assert(method_name != NULL);
    assert(out_sym != NULL);
    char fn_name[RAIN_IDENT_LEN_MAX];
    build_impl_fn_name(trait_name, target_ty, method_name, fn_name);
    if (strncmp(fn_name, "__trait_", 8u) == 0) {
        snprintf(out_sym, 160, "rain_%s", fn_name);
        return;
    }
    const ImplDef *imp = find_impl_def(prog, trait_name, target_ty);
    const char *mod = (imp != NULL) ? imp->origin_module : prog->module_name;
    c_fn_symbol(prog, mod, fn_name, out_sym);
}

bool type_implements_trait(const Program *prog, const char *trait_name, const TypeRef *ty) {
    assert(prog != NULL);
    assert(trait_name != NULL);
    if (ty == NULL) { return false; }
    if (is_builtin_trait_impl(trait_name, ty)) { return true; }
    return find_impl_def(prog, trait_name, ty) != NULL;
}

static TraitDef make_builtin_trait(RainArena *arena, const char *tname, const char *mname,
                                   uint32_t pcnt, const char *ret_name) {
    TraitDef td;
    memset(&td, 0, sizeof(td));
    strncpy(td.name, tname, RAIN_IDENT_LEN_MAX - 1u);
    strcpy(td.origin_module, "__builtin__");
    td.is_pub = true;
    td.method_count = 1u;
    td.methods = (FnDef *)arena_alloc(arena, sizeof(FnDef));
    FnDef *m = &td.methods[0];
    strncpy(m->name, mname, RAIN_IDENT_LEN_MAX - 1u);
    m->is_pub = true;
    m->param_count = pcnt;
    m->params = (ParamDef *)arena_alloc(arena, sizeof(ParamDef) * (size_t)pcnt);
    for (uint32_t i = 0u; i < pcnt; i++) {
        m->params[i].name[0] = (char)('a' + (int)i);
        m->params[i].mode = MODE_READ;
        m->params[i].type_ref = type_make(arena, "Self", NULL, NULL);
    }
    m->ret_type = type_make(arena, ret_name, NULL, NULL);
    return td;
}

static void seed_builtin_traits(RainArena *arena, Program *prog) {
    assert(arena != NULL);
    assert(prog != NULL);
    TraitDef *buf = (TraitDef *)arena_alloc(arena, sizeof(TraitDef) * RAIN_TRAIT_COUNT_MAX);
    if (prog->trait_count > 0u) {
        memcpy(buf, prog->traits, sizeof(TraitDef) * (size_t)prog->trait_count);
    }
    prog->traits = buf;
    if (find_trait_def(prog, "Eq") == NULL && prog->trait_count < RAIN_TRAIT_COUNT_MAX) {
        prog->traits[prog->trait_count++] = make_builtin_trait(arena, "Eq", "eq", 2u, "Bool");
    }
    if (find_trait_def(prog, "Hash") == NULL && prog->trait_count < RAIN_TRAIT_COUNT_MAX) {
        prog->traits[prog->trait_count++] = make_builtin_trait(arena, "Hash", "hash", 1u, "Int");
    }
    if (find_trait_def(prog, "Ord") == NULL && prog->trait_count < RAIN_TRAIT_COUNT_MAX) {
        prog->traits[prog->trait_count++] = make_builtin_trait(arena, "Ord", "cmp", 2u, "Int");
    }
}

static TypeRef *subst_self_type(RainArena *arena, const TypeRef *ty, const TypeRef *self_ty,
                                uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    if (strcmp(ty->name, "Self") == 0 && ty->arg0 == NULL) {
        return type_make(arena, self_ty->name, self_ty->arg0, self_ty->arg1);
    }
    TypeRef *out = (TypeRef *)arena_alloc(arena, sizeof(TypeRef));
    strncpy(out->name, ty->name, RAIN_IDENT_LEN_MAX - 1u);
    uint32_t ac = type_arg_count(ty);
    for (uint32_t i = 0u; i < ac; i++) {
        type_set_arg(out, i, subst_self_type(arena, type_arg_at(ty, i), self_ty, depth + 1u));
    }
    return out;
}

static bool target_origin_module(const Program *prog, const TypeRef *ty,
                                 char out_mod[RAIN_IDENT_LEN_MAX]) {
    out_mod[0] = '\0';
    if (ty == NULL) { return false; }
    if (is_builtin_trait_prim(ty) || strcmp(ty->name, "Unit") == 0 ||
        strcmp(ty->name, "ByteBuf") == 0 || strcmp(ty->name, "List") == 0 ||
        strcmp(ty->name, "Map") == 0 || strcmp(ty->name, "Set") == 0) {
        strcpy(out_mod, "__builtin__");
        return true;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL) {
        if (sd->type_param_count > 0u) { return false; }
        strncpy(out_mod, sd->origin_module, RAIN_IDENT_LEN_MAX - 1u);
        return true;
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        if (ed->type_param_count > 0u) { return false; }
        strncpy(out_mod, ed->origin_module, RAIN_IDENT_LEN_MAX - 1u);
        return true;
    }
    return false;
}

static bool method_sig_matches(RainArena *arena, const FnDef *tm, const FnDef *im,
                               const TypeRef *target_ty) {
    if (tm->param_count != im->param_count) { return false; }
    if ((im->effects & ~tm->effects) != 0u) { return false; }
    for (uint32_t p = 0u; p < tm->param_count; p++) {
        if (tm->params[p].mode != im->params[p].mode) { return false; }
        TypeRef *want = subst_self_type(arena, tm->params[p].type_ref, target_ty, 0u);
        if (!impl_target_eq(want, im->params[p].type_ref)) { return false; }
    }
    TypeRef *want_ret = subst_self_type(arena, tm->ret_type, target_ty, 0u);
    return impl_target_eq(want_ret, im->ret_type);
}

static void check_impl_methods_and_lower(RainArena *arena, Program *prog, const TraitDef *td,
                                         const ImplDef *imp, DiagList *dl) {
    for (uint32_t m = 0u; m < td->method_count; m++) {
        const FnDef *tm = &td->methods[m];
        const FnDef *found = NULL;
        for (uint32_t k = 0u; k < imp->method_count; k++) {
            if (strcmp(imp->methods[k].name, tm->name) == 0) {
                if (found != NULL) {
                    diag_add(dl, "R315", imp->methods[k].line, 1u,
                             "duplicate method in trait impl", "define each trait method once");
                }
                found = &imp->methods[k];
            }
        }
        if (found == NULL) {
            char msg[200];
            snprintf(msg, sizeof(msg), "impl %s for %s is missing required method '%s'",
                     td->name, imp->target_type->name, tm->name);
            diag_add(dl, "R315", imp->line, 1u, msg, "implement every method declared by trait");
            continue;
        }
        if (!method_sig_matches(arena, tm, found, imp->target_type)) {
            char msg[200];
            snprintf(msg, sizeof(msg),
                     "method '%s' signature in impl %s for %s does not match trait",
                     tm->name, td->name, imp->target_type->name);
            diag_add(dl, "R315", found->line, 1u, msg,
                     "match parameter modes, types (Self -> target), return type, and effects");
            continue;
        }
        if (prog->fn_count >= RAIN_DECL_COUNT_MAX) {
            diag_add(dl, "R003", found->line, 1u, "too many functions after impl lowering",
                     "split module");
            return;
        }
        FnDef lowered = *found;
        build_impl_fn_name(td->name, imp->target_type, tm->name, lowered.name);
        lowered.is_pub = true;
        strncpy(lowered.origin_module, imp->origin_module, RAIN_IDENT_LEN_MAX - 1u);
        lowered.is_extern = found->is_extern ||
                            strcmp(imp->origin_module, prog->module_name) != 0;
        prog->fns[prog->fn_count++] = lowered;
    }
    for (uint32_t k = 0u; k < imp->method_count; k++) {
        bool in_trait = false;
        for (uint32_t m = 0u; m < td->method_count; m++) {
            if (strcmp(td->methods[m].name, imp->methods[k].name) == 0) { in_trait = true; break; }
        }
        if (!in_trait) {
            diag_add(dl, "R315", imp->methods[k].line, 1u,
                     "impl method is not declared by trait", "remove extra method from impl");
        }
    }
}

static void validate_one_impl(RainArena *arena, Program *prog, uint32_t idx, DiagList *dl) {
    const ImplDef *imp = &prog->impls[idx];
    const TraitDef *td = find_trait_def(prog, imp->trait_name);
    if (td == NULL) {
        char msg[180];
        snprintf(msg, sizeof(msg), "unknown trait '%s' in impl", imp->trait_name);
        diag_add(dl, "R315", imp->line, 1u, msg, "declare trait or import its module");
        return;
    }
    if (is_storage_width_type(imp->target_type)) {
        diag_add(dl, "R303", imp->line, 1u,
                 "cannot implement trait for storage-only width type",
                 "implement traits for structs, enums, or Int");
        return;
    }
    if (is_builtin_trait_impl(imp->trait_name, imp->target_type)) {
        diag_add(dl, "R315", imp->line, 1u,
                 "coherence violation: built-in trait impl already exists for primitive type",
                 "use a wrapper struct to define custom trait behavior");
        return;
    }
    char tmod[RAIN_IDENT_LEN_MAX];
    if (!target_origin_module(prog, imp->target_type, tmod)) {
        diag_add(dl, "R315", imp->line, 1u,
                 "impl target must be a concrete declared type (blanket impls are forbidden)",
                 "implement traits for concrete struct or enum types");
        return;
    }
    bool local_trait = strcmp(td->origin_module, "__builtin__") != 0 &&
                       strcmp(td->origin_module, imp->origin_module) == 0;
    bool local_type = strcmp(tmod, "__builtin__") != 0 &&
                      strcmp(tmod, imp->origin_module) == 0;
    if (!local_trait && !local_type) {
        diag_add(dl, "R315", imp->line, 1u,
                 "orphan impl forbidden: neither trait nor target type is defined in this module",
                 "define impl in the module that declares the trait or target type");
        return;
    }
    for (uint32_t prev = 0u; prev < idx; prev++) {
        if (strcmp(prog->impls[prev].trait_name, imp->trait_name) == 0 &&
            impl_target_eq(prog->impls[prev].target_type, imp->target_type)) {
            diag_add(dl, "R315", imp->line, 1u,
                     "coherence violation: duplicate impl for same trait and type",
                     "keep at most one impl per (Trait, Type) pair");
            return;
        }
    }
    check_impl_methods_and_lower(arena, prog, td, imp, dl);
}

static bool type_param_has_bound(const FnDef *fn, const char *tp_name, const char *trait_name) {
    for (uint32_t i = 0u; i < fn->type_param_count; i++) {
        if (strcmp(fn->type_params[i], tp_name) != 0) { continue; }
        for (uint32_t b = 0u; b < fn->type_bound_count[i]; b++) {
            if (strcmp(fn->type_bounds[i][b], trait_name) == 0) { return true; }
        }
    }
    return false;
}

typedef struct {
    char var_name[64][RAIN_IDENT_LEN_MAX];
    char tp_name[64][RAIN_IDENT_LEN_MAX];
    char elem_tp[64][RAIN_IDENT_LEN_MAX];
    uint32_t count;
} GenVarScope;

static const char *lookup_tparam_name(const FnDef *fn, const char *name) {
    if (name == NULL) { return NULL; }
    for (uint32_t t = 0u; t < fn->type_param_count; t++) {
        if (strcmp(name, fn->type_params[t]) == 0) { return fn->type_params[t]; }
    }
    return NULL;
}

static void gscope_add(GenVarScope *gs, const char *vn, const char *tp, const char *etp) {
    if (gs->count >= 64u) { return; }
    uint32_t idx = gs->count++;
    strncpy(gs->var_name[idx], vn, RAIN_IDENT_LEN_MAX - 1u);
    gs->var_name[idx][RAIN_IDENT_LEN_MAX - 1u] = '\0';
    strncpy(gs->tp_name[idx], tp != NULL ? tp : "", RAIN_IDENT_LEN_MAX - 1u);
    gs->tp_name[idx][RAIN_IDENT_LEN_MAX - 1u] = '\0';
    strncpy(gs->elem_tp[idx], etp != NULL ? etp : "", RAIN_IDENT_LEN_MAX - 1u);
    gs->elem_tp[idx][RAIN_IDENT_LEN_MAX - 1u] = '\0';
}

static const char *find_var_tparam(const FnDef *fn, const GenVarScope *gs, const Expr *e) {
    if (e == NULL) { return NULL; }
    if (e->kind == EX_VAR) {
        for (uint32_t i = gs->count; i > 0u; i--) {
            if (strcmp(gs->var_name[i - 1u], e->u.var_name) == 0) {
                return gs->tp_name[i - 1u][0] != '\0' ? gs->tp_name[i - 1u] : NULL;
            }
        }
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            if (strcmp(fn->params[p].name, e->u.var_name) == 0) {
                return lookup_tparam_name(fn, fn->params[p].type_ref->name);
            }
        }
    }
    if (e->kind == EX_INDEX && e->u.index_expr.base->kind == EX_VAR) {
        const char *bn = e->u.index_expr.base->u.var_name;
        for (uint32_t i = gs->count; i > 0u; i--) {
            if (strcmp(gs->var_name[i - 1u], bn) == 0) {
                return gs->elem_tp[i - 1u][0] != '\0' ? gs->elem_tp[i - 1u] : NULL;
            }
        }
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            if (strcmp(fn->params[p].name, bn) == 0 && fn->params[p].type_ref->arg0 != NULL) {
                return lookup_tparam_name(fn, fn->params[p].type_ref->arg0->name);
            }
        }
    }
    return NULL;
}

static void check_map_set_key_bound(const FnDef *fn, const char *tp, uint32_t line,
                                    uint32_t col, DiagList *dl) {
    if (tp == NULL) { return; }
    if (!type_param_has_bound(fn, tp, "Eq") || !type_param_has_bound(fn, tp, "Hash")) {
        char msg[200];
        snprintf(msg, sizeof(msg),
                 "Map/Set key type parameter '%s' requires 'Eq + Hash' trait bounds", tp);
        diag_add(dl, "R315", line, col, msg, "declare '[K: Eq + Hash]' on generic parameter");
    }
}

static void check_gen_call_bounds(const Program *prog, const FnDef *fn, const GenVarScope *gs,
                                  const Expr *e, DiagList *dl) {
    if (e->u.call.callee_mod[0] == '\0' &&
        (strcmp(e->u.call.callee, "map_new") == 0 || strcmp(e->u.call.callee, "set_new") == 0) &&
        e->u.call.arg_count >= 1u && e->u.call.args[0].expr->kind == EX_TYPE_ARG) {
        const char *tp = lookup_tparam_name(fn, e->u.call.args[0].expr->u.type_arg_name);
        check_map_set_key_bound(fn, tp, e->line, e->col, dl);
        return;
    }
    if (e->u.call.callee_mod[0] != '\0') {
        const TraitDef *td = find_trait_def(prog, e->u.call.callee_mod);
        if (td != NULL) {
            for (uint32_t a = 0u; a < e->u.call.arg_count; a++) {
                const char *tp = find_var_tparam(fn, gs, e->u.call.args[a].expr);
                if (tp != NULL && !type_param_has_bound(fn, tp, td->name)) {
                    char msg[200];
                    snprintf(msg, sizeof(msg),
                             "type parameter '%s' lacks required trait bound '%s'", tp, td->name);
                    diag_add(dl, "R315", e->line, e->col, msg,
                             "add trait bound '[T: Trait]' on generic parameter");
                }
            }
            return;
        }
    }
    const FnDef *callee = find_fn_def(prog, e->u.call.callee_mod, e->u.call.callee);
    if (callee == NULL || callee->type_param_count == 0u) { return; }
    for (uint32_t a = 0u; a < e->u.call.arg_count && a < callee->param_count; a++) {
        const char *tp = find_var_tparam(fn, gs, e->u.call.args[a].expr);
        if (tp == NULL) { continue; }
        const TypeRef *cpt = callee->params[a].type_ref;
        for (uint32_t ct = 0u; ct < callee->type_param_count; ct++) {
            if (strcmp(cpt->name, callee->type_params[ct]) != 0) { continue; }
            for (uint32_t b = 0u; b < callee->type_bound_count[ct]; b++) {
                const char *req = callee->type_bounds[ct][b];
                if (!type_param_has_bound(fn, tp, req)) {
                    char msg[200];
                    snprintf(msg, sizeof(msg),
                             "type parameter '%s' lacks trait bound '%s' required by '%s'",
                             tp, req, callee->name);
                    diag_add(dl, "R315", e->line, e->col, msg,
                             "propagate trait bound '[T: Trait]' to enclosing generic function");
                }
            }
        }
    }
}

static void scan_gen_bounds_block(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                  Stmt *const *stmts, uint32_t count, DiagList *dl);

static void scan_gen_bounds_expr(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                 const Expr *e, DiagList *dl) {
    if (e == NULL) { return; }
    if (e->kind == EX_CALL) {
        check_gen_call_bounds(prog, fn, gs, e, dl);
        for (uint32_t a = 0u; a < e->u.call.arg_count; a++) {
            scan_gen_bounds_expr(prog, fn, gs, e->u.call.args[a].expr, dl);
        }
    } else if (e->kind == EX_BINARY) {
        scan_gen_bounds_expr(prog, fn, gs, e->u.binary.lhs, dl);
        scan_gen_bounds_expr(prog, fn, gs, e->u.binary.rhs, dl);
    } else if (e->kind == EX_UNARY) {
        scan_gen_bounds_expr(prog, fn, gs, e->u.unary.operand, dl);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        scan_gen_bounds_expr(prog, fn, gs, e->u.wrap.inner, dl);
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            scan_gen_bounds_expr(prog, fn, gs, e->u.slit.inits[i].value, dl);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            scan_gen_bounds_expr(prog, fn, gs, e->u.elit.args[i], dl);
        }
    } else if (e->kind == EX_ISOLATE) {
        scan_gen_bounds_block(prog, fn, gs, e->u.isolate_ex.body, e->u.isolate_ex.body_count, dl);
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            scan_gen_bounds_block(prog, fn, gs, e->u.when_ex.arms[a].body,
                                  e->u.when_ex.arms[a].body_count, dl);
        }
    }
}

static void scan_gen_bounds_block(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                  Stmt *const *stmts, uint32_t count, DiagList *dl) {
    uint32_t mark = gs->count;
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        if (st->kind == ST_LET) {
            scan_gen_bounds_expr(prog, fn, gs, st->u.let_st.init, dl);
            const char *tp = find_var_tparam(fn, gs, st->u.let_st.init);
            const char *etp = NULL;
            if (st->u.let_st.annot_type != NULL) {
                if (tp == NULL) { tp = lookup_tparam_name(fn, st->u.let_st.annot_type->name); }
                if (st->u.let_st.annot_type->arg0 != NULL) {
                    etp = lookup_tparam_name(fn, st->u.let_st.annot_type->arg0->name);
                }
            }
            if (tp != NULL || etp != NULL) { gscope_add(gs, st->u.let_st.name, tp, etp); }
        } else if (st->kind == ST_ASSIGN) {
            scan_gen_bounds_expr(prog, fn, gs, st->u.assign_st.value, dl);
        } else if (st->kind == ST_DISCARD) {
            scan_gen_bounds_expr(prog, fn, gs, st->u.discard_st.value, dl);
        } else if (st->kind == ST_RETURN) {
            scan_gen_bounds_expr(prog, fn, gs, st->u.ret_st.value, dl);
        } else if (st->kind == ST_CALL) {
            scan_gen_bounds_expr(prog, fn, gs, st->u.call_st.call_expr, dl);
        } else if (st->kind == ST_YIELD) {
            scan_gen_bounds_expr(prog, fn, gs, st->u.yield_st.value, dl);
        } else if (st->kind == ST_IF) {
            scan_gen_bounds_expr(prog, fn, gs, st->u.if_st.cond, dl);
            scan_gen_bounds_block(prog, fn, gs, st->u.if_st.then_stmts, st->u.if_st.then_count, dl);
            scan_gen_bounds_block(prog, fn, gs, st->u.if_st.else_stmts, st->u.if_st.else_count, dl);
        } else if (st->kind == ST_WHILE) {
            scan_gen_bounds_expr(prog, fn, gs, st->u.while_st.cond, dl);
            scan_gen_bounds_block(prog, fn, gs, st->u.while_st.body, st->u.while_st.body_count, dl);
        } else if (st->kind == ST_MATCH) {
            scan_gen_bounds_expr(prog, fn, gs, st->u.match_st.scrutinee, dl);
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                scan_gen_bounds_block(prog, fn, gs, st->u.match_st.arms[a].body,
                                      st->u.match_st.arms[a].body_count, dl);
            }
        } else if (st->kind == ST_WITH) {
            scan_gen_bounds_expr(prog, fn, gs, st->u.with_st.init, dl);
            scan_gen_bounds_block(prog, fn, gs, st->u.with_st.body, st->u.with_st.body_count, dl);
        } else if (st->kind == ST_HANDLE) {
            scan_gen_bounds_block(prog, fn, gs, st->u.handle_st.body, st->u.handle_st.body_count,
                                  dl);
        }
    }
    gs->count = mark;
}

static void check_decl_trait_bounds(const Program *prog,
                                    const char bounds[][RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX],
                                    const uint32_t bcounts[], uint32_t tcount,
                                    uint32_t line, DiagList *dl) {
    for (uint32_t t = 0u; t < tcount; t++) {
        for (uint32_t b = 0u; b < bcounts[t]; b++) {
            if (find_trait_def(prog, bounds[t][b]) == NULL) {
                diag_add(dl, "R315", line, 1u,
                         "unknown trait in generic type parameter bound",
                         "declare trait or use built-in Eq, Hash, Ord");
            }
        }
    }
}

void seed_and_validate_traits(RainArena *arena, Program *prog, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(dl != NULL);
    for (uint32_t i = 0u; i < prog->trait_count; i++) {
        for (uint32_t j = 0u; j < i; j++) {
            if (strcmp(prog->traits[i].name, prog->traits[j].name) == 0) {
                diag_add(dl, "R315", prog->traits[i].line, 1u,
                         "duplicate trait declaration", "keep trait names unique");
            }
        }
    }
    seed_builtin_traits(arena, prog);
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        check_decl_trait_bounds(prog, sd->type_bounds, sd->type_bound_count,
                                sd->type_param_count, sd->line, dl);
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        check_decl_trait_bounds(prog, ed->type_bounds, ed->type_bound_count,
                                ed->type_param_count, ed->line, dl);
    }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        check_decl_trait_bounds(prog, fn->type_bounds, fn->type_bound_count,
                                fn->type_param_count, fn->line, dl);
        if (fn->type_param_count > 0u && !fn->is_extern) {
            GenVarScope gs;
            memset(&gs, 0, sizeof(gs));
            scan_gen_bounds_block(prog, fn, &gs, fn->body, fn->body_count, dl);
        }
    }
    for (uint32_t i = 0u; i < prog->impl_count; i++) {
        validate_one_impl(arena, prog, i, dl);
    }
}

bool check_type_param_bounds(const Program *prog,
                             const char tparams[][RAIN_IDENT_LEN_MAX],
                             const char tbounds[][RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX],
                             const uint32_t tbcounts[], uint32_t tcount,
                             TypeRef *const *actuals, uint32_t line, DiagList *dl) {
    assert(prog != NULL);
    assert(dl != NULL);
    bool ok = true;
    for (uint32_t i = 0u; i < tcount; i++) {
        for (uint32_t b = 0u; b < tbcounts[i]; b++) {
            const char *tr = tbounds[i][b];
            if (!type_implements_trait(prog, tr, actuals[i])) {
                char msg[220];
                snprintf(msg, sizeof(msg),
                         "type '%s' does not implement trait '%s' required by '%s'",
                         actuals[i] != NULL ? actuals[i]->name : "?", tr, tparams[i]);
                diag_add(dl, "R315", line, 1u, msg,
                         "add 'impl Trait for Type { ... }' to satisfy bound");
                ok = false;
            }
        }
    }
    return ok;
}

static bool type_mentions_self(const TypeRef *ty) {
    if (ty == NULL) { return false; }
    if (strcmp(ty->name, "Self") == 0) { return true; }
    uint32_t ac = type_arg_count(ty);
    for (uint32_t i = 0u; i < ac; i++) {
        if (type_mentions_self(type_arg_at(ty, i))) { return true; }
    }
    return false;
}

bool resolve_trait_call(RainArena *arena, const Program *prog, const TraitDef *td,
                        Expr *call_expr, TypeRef *const *atys, TypeRef *exp_ty,
                        DiagList *dl, TypeRef **out_ret) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(td != NULL);
    assert(call_expr != NULL);
    const FnDef *tm = NULL;
    for (uint32_t m = 0u; m < td->method_count; m++) {
        if (strcmp(td->methods[m].name, call_expr->u.call.callee) == 0) {
            tm = &td->methods[m];
            break;
        }
    }
    if (tm == NULL) {
        char msg[180];
        snprintf(msg, sizeof(msg), "trait '%s' has no method '%s'",
                 td->name, call_expr->u.call.callee);
        diag_add(dl, "R315", call_expr->line, call_expr->col, msg,
                 "call a method declared in the trait");
        return false;
    }
    TypeRef *self_ty = NULL;
    for (uint32_t p = 0u; p < tm->param_count && p < call_expr->u.call.arg_count; p++) {
        if (strcmp(tm->params[p].type_ref->name, "Self") == 0 && atys[p] != NULL) {
            self_ty = atys[p];
            break;
        }
    }
    if (self_ty == NULL && type_mentions_self(tm->ret_type) && exp_ty != NULL) {
        self_ty = exp_ty;
    }
    if (self_ty == NULL) {
        diag_add(dl, "R315", call_expr->line, call_expr->col,
                 "cannot infer Self type for trait method call",
                 "pass an argument of concrete type or annotate result type");
        return false;
    }
    if (!type_implements_trait(prog, td->name, self_ty)) {
        char msg[200];
        snprintf(msg, sizeof(msg), "type '%s' does not implement trait '%s'",
                 self_ty->name, td->name);
        diag_add(dl, "R315", call_expr->line, call_expr->col, msg,
                 "add 'impl Trait for Type { ... }' before calling trait method");
        return false;
    }
    char sym[RAIN_IDENT_LEN_MAX];
    build_impl_fn_name(td->name, self_ty, tm->name, sym);
    if (is_builtin_trait_impl(td->name, self_ty)) {
        call_expr->u.call.callee_mod[0] = '\0';
        strcpy(call_expr->u.call.callee, sym);
    } else {
        const ImplDef *imp = find_impl_def(prog, td->name, self_ty);
        assert(imp != NULL);
        if (strcmp(imp->origin_module, prog->module_name) == 0) {
            call_expr->u.call.callee_mod[0] = '\0';
        } else {
            strcpy(call_expr->u.call.callee_mod, imp->origin_module);
        }
        strcpy(call_expr->u.call.callee, sym);
    }
    *out_ret = subst_self_type(arena, tm->ret_type, self_ty, 0u);
    return true;
}
