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

static bool is_intrinsic_derive_trait(const char *name) {
    return strcmp(name, "Clone") == 0 || strcmp(name, "Json") == 0;
}

static bool is_builtin_trait_name(const char *name) {
    return strcmp(name, "Eq") == 0 || strcmp(name, "Hash") == 0 || strcmp(name, "Ord") == 0 ||
           is_intrinsic_derive_trait(name);
}

static bool is_builtin_trait_prim(const TypeRef *ty) {
    if (ty == NULL) { return false; }
    return strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Float64") == 0 ||
           strcmp(ty->name, "Bool") == 0 || strcmp(ty->name, "Bytes") == 0 ||
           strcmp(ty->name, "Slice") == 0 || is_storage_width_type(ty);
}

static bool type_implements_trait_d(const Program *prog, const char *trait_name,
                                    const TypeRef *ty, uint32_t depth);

static bool has_derive_name(const char derives[][RAIN_IDENT_LEN_MAX], uint32_t cnt,
                            const char *tr) {
    for (uint32_t i = 0u; i < cnt; i++) {
        if (strcmp(derives[i], tr) == 0) { return true; }
    }
    return false;
}

static bool is_builtin_clone_or_json(const Program *prog, const char *tr, const TypeRef *ty,
                                     uint32_t d) {
    bool is_cl = strcmp(tr, "Clone") == 0;
    if (strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Float64") == 0 ||
        strcmp(ty->name, "Bool") == 0 || strcmp(ty->name, "Bytes") == 0 ||
        is_storage_width_type(ty)) {
        return true;
    }
    if (is_cl && (strcmp(ty->name, "Unit") == 0 || strcmp(ty->name, "ByteBuf") == 0 ||
                  strcmp(ty->name, "Slice") == 0 || strcmp(ty->name, "Handle") == 0 ||
                  strcmp(ty->name, "PoolHandle") == 0 || strcmp(ty->name, "WireView") == 0 ||
                  strcmp(ty->name, "ExternPtr") == 0 || ty->fn_sig != NULL)) {
        return true;
    }
    if (is_array_type(ty) || strcmp(ty->name, "List") == 0 ||
        (is_cl && strcmp(ty->name, "Set") == 0)) {
        return prog == NULL || type_implements_trait_d(prog, tr, ty->arg0, d + 1u);
    }
    if (strcmp(ty->name, "Map") == 0) {
        if (!is_cl && (ty->arg0 == NULL || strcmp(ty->arg0->name, "Bytes") != 0)) {
            return false;
        }
        return prog == NULL ||
               (type_implements_trait_d(prog, tr, ty->arg0, d + 1u) &&
                type_implements_trait_d(prog, tr, ty->arg1, d + 1u));
    }
    if (is_cl && strcmp(ty->name, "Result") == 0) {
        return prog == NULL ||
               (type_implements_trait_d(prog, tr, ty->arg0, d + 1u) &&
                type_implements_trait_d(prog, tr, ty->arg1, d + 1u));
    }
    if (prog == NULL) { return false; }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL && has_derive_name(sd->derives, sd->derive_count, tr)) {
        if (sd->gen_base[0] == '\0') { return true; }
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            if (!type_implements_trait_d(prog, tr, sd->fields[f].type_ref, d + 1u)) {
                return false;
            }
        }
        return true;
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL && has_derive_name(ed->derives, ed->derive_count, tr)) {
        if (ed->gen_base[0] == '\0') { return true; }
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (!type_implements_trait_d(prog, tr, ed->variants[v].fields[f], d + 1u)) {
                    return false;
                }
            }
        }
        return true;
    }
    return false;
}

static bool is_builtin_trait_impl(const Program *prog, const char *trait_name,
                                  const TypeRef *ty, uint32_t depth) {
    if (!is_builtin_trait_name(trait_name) || ty == NULL || depth >= RAIN_AST_DEPTH_MAX) {
        return false;
    }
    if (is_intrinsic_derive_trait(trait_name)) {
        return is_builtin_clone_or_json(prog, trait_name, ty, depth);
    }
    if (is_builtin_trait_prim(ty)) { return true; }
    if (strcmp(ty->name, "ExternPtr") == 0 &&
        (strcmp(trait_name, "Eq") == 0 || strcmp(trait_name, "Hash") == 0)) {
        return true;
    }
    if (is_array_type(ty)) {
        if (prog == NULL) { return true; }
        return type_implements_trait_d(prog, trait_name, ty->arg0, depth + 1u);
    }
    return false;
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
    if (is_builtin_trait_impl(NULL, trait_name, target_ty, 0u)) {
        const char *btag = strcmp(target_ty->name, "ExternPtr") == 0 ? "ExternPtr" : tag;
        snprintf(out, RAIN_IDENT_LEN_MAX, "__trait_%s_%s_%s", trait_name, btag, method_name);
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

static bool impl_target_eq(const Program *prog, const TypeRef *a, const TypeRef *b) {
    if (a == NULL || b == NULL) { return false; }
    if (strcmp(a->name, "Slice") == 0 && strcmp(b->name, "Slice") == 0) { return true; }
    if (prog != NULL && strcmp(a->name, b->name) == 0) {
        const StructDef *sd = find_struct_def(prog, a->name);
        if (sd != NULL && sd->region_param_count > 0u && sd->type_param_count == 0u) {
            return true;
        }
    }
    return type_eq(a, b);
}

static const ImplDef *find_impl_def(const Program *prog, const char *trait_name,
                                    const TypeRef *ty) {
    assert(prog != NULL);
    assert(trait_name != NULL);
    if (ty == NULL) { return NULL; }
    for (uint32_t i = 0u; i < prog->impl_count; i++) {
        if (strcmp(prog->impls[i].trait_name, trait_name) == 0 &&
            impl_target_eq(prog, prog->impls[i].target_type, ty)) {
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

static bool type_implements_trait_d(const Program *prog, const char *trait_name,
                                    const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    assert(trait_name != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (is_builtin_trait_impl(prog, trait_name, ty, depth)) { return true; }
    return find_impl_def(prog, trait_name, ty) != NULL;
}

bool type_implements_trait(const Program *prog, const char *trait_name, const TypeRef *ty) {
    return type_implements_trait_d(prog, trait_name, ty, 0u);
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

static TraitDef make_marker_trait(const char *tname) {
    TraitDef td;
    memset(&td, 0, sizeof(td));
    strncpy(td.name, tname, RAIN_IDENT_LEN_MAX - 1u);
    strcpy(td.origin_module, "__builtin__");
    td.is_pub = true;
    return td;
}

static void seed_builtin_traits(RainArena *arena, Program *prog, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(dl != NULL);
    if (!prog_push_trait(arena, prog, make_builtin_trait(arena, "Eq", "eq", 2u, "Bool")) ||
        !prog_push_trait(arena, prog, make_builtin_trait(arena, "Hash", "hash", 1u, "Int")) ||
        !prog_push_trait(arena, prog, make_builtin_trait(arena, "Ord", "cmp", 2u, "Int")) ||
        !prog_push_trait(arena, prog, make_marker_trait("Clone")) ||
        !prog_push_trait(arena, prog, make_marker_trait("Json"))) {
        diag_add(dl, "R003", 1u, 1u,
                 "too many traits (no room for built-in Eq/Hash/Ord/Clone/Json)",
                 "reduce number of user trait declarations");
    }
}

static TypeRef *subst_self_type(RainArena *arena, const TypeRef *ty, const TypeRef *self_ty,
                                uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    if (strcmp(ty->name, "Self") == 0 && ty->arg0 == NULL) {
        TypeRef *cp = (TypeRef *)arena_alloc(arena, sizeof(TypeRef));
        *cp = *self_ty;
        return cp;
    }
    TypeRef *out = (TypeRef *)arena_alloc(arena, sizeof(TypeRef));
    strncpy(out->name, ty->name, RAIN_IDENT_LEN_MAX - 1u);
    if (ty->fn_sig != NULL) {
        FnTypeSig *sig = (FnTypeSig *)arena_alloc(arena, sizeof(FnTypeSig));
        *sig = *ty->fn_sig;
        for (uint32_t i = 0u; i < sig->param_count; i++) {
            sig->param_types[i] = subst_self_type(arena, sig->param_types[i], self_ty, depth + 1u);
        }
        sig->ret_type = subst_self_type(arena, sig->ret_type, self_ty, depth + 1u);
        out->fn_sig = sig;
    }
    uint32_t ac = type_arg_count(ty);
    for (uint32_t i = 0u; i < ac; i++) {
        type_set_arg(out, i, subst_self_type(arena, type_arg_at(ty, i), self_ty, depth + 1u));
    }
    return out;
}

static bool target_origin_module(const Program *prog, const TypeRef *ty,
                                 char out_mod[RAIN_IDENT_LEN_MAX], uint32_t depth) {
    out_mod[0] = '\0';
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    uint32_t ac = type_arg_count(ty);
    if (strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Bool") == 0 ||
        strcmp(ty->name, "Bytes") == 0 || strcmp(ty->name, "Unit") == 0 ||
        strcmp(ty->name, "ByteBuf") == 0 || strcmp(ty->name, "Float64") == 0 ||
        is_storage_width_type(ty)) {
        if (ac != 0u) { return false; }
        strcpy(out_mod, "__builtin__");
        return true;
    }
    if (is_array_type(ty)) {
        char sub[RAIN_IDENT_LEN_MAX];
        if (!target_origin_module(prog, ty->arg0, sub, depth + 1u)) { return false; }
        strcpy(out_mod, "__builtin__");
        return true;
    }
    if (strcmp(ty->name, "Slice") == 0 || strcmp(ty->name, "ExternPtr") == 0) {
        if (ac != 1u) { return false; }
        strcpy(out_mod, "__builtin__");
        return true;
    }
    if (strcmp(ty->name, "List") == 0 || strcmp(ty->name, "Set") == 0 ||
        strcmp(ty->name, "Map") == 0) {
        uint32_t need = strcmp(ty->name, "Map") == 0 ? 2u : 1u;
        char sub[RAIN_IDENT_LEN_MAX];
        if (ac != need || !target_origin_module(prog, ty->arg0, sub, depth + 1u)) {
            return false;
        }
        if (need == 2u && !target_origin_module(prog, ty->arg1, sub, depth + 1u)) {
            return false;
        }
        strcpy(out_mod, "__builtin__");
        return true;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL) {
        if (sd->type_param_count > 0u || ac != sd->region_param_count) { return false; }
        strncpy(out_mod, sd->origin_module, RAIN_IDENT_LEN_MAX - 1u);
        return true;
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        if (ed->type_param_count > 0u || ac != 0u) { return false; }
        strncpy(out_mod, ed->origin_module, RAIN_IDENT_LEN_MAX - 1u);
        return true;
    }
    return false;
}

static bool method_sig_matches(RainArena *arena, const Program *prog, const FnDef *tm,
                               const FnDef *im, const TypeRef *target_ty) {
    assert(arena != NULL);
    assert(tm != NULL);
    assert(im != NULL);
    uint32_t regions = im->is_derived ? type_arg_count(target_ty) : tm->region_param_count;
    if (tm->param_count != im->param_count || tm->type_param_count != 0u ||
        im->type_param_count != 0u || regions != im->region_param_count) {
        return false;
    }
    if ((im->effects & ~tm->effects) != 0u) { return false; }
    for (uint32_t p = 0u; p < tm->param_count; p++) {
        if (tm->params[p].mode != im->params[p].mode ||
            strcmp(tm->params[p].mode_region, im->params[p].mode_region) != 0) {
            return false;
        }
        TypeRef *want = subst_self_type(arena, tm->params[p].type_ref, target_ty, 0u);
        bool is_self = strcmp(tm->params[p].type_ref->name, "Self") == 0;
        bool ok = is_self ? impl_target_eq(prog, want, im->params[p].type_ref)
                          : type_eq(want, im->params[p].type_ref);
        if (!ok) { return false; }
    }
    TypeRef *want_ret = subst_self_type(arena, tm->ret_type, target_ty, 0u);
    bool ret_self = strcmp(tm->ret_type->name, "Self") == 0;
    return ret_self ? impl_target_eq(prog, want_ret, im->ret_type)
                    : type_eq(want_ret, im->ret_type);
}

static void check_impl_methods_and_lower(RainArena *arena, Program *prog, const TraitDef *td,
                                         const ImplDef *imp, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(td != NULL);
    assert(imp != NULL);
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
        if (!method_sig_matches(arena, prog, tm, found, imp->target_type)) {
            char msg[200];
            snprintf(msg, sizeof(msg),
                     "method '%s' signature in impl %s for %s does not match trait",
                     tm->name, td->name, imp->target_type->name);
            diag_add(dl, "R315", found->line, 1u, msg,
                     "match parameter modes, types (Self -> target), return type, and effects");
            continue;
        }
        FnDef lowered = *found;
        build_impl_fn_name(td->name, imp->target_type, tm->name, lowered.name);
        lowered.is_pub = true;
        strncpy(lowered.origin_module, imp->origin_module, RAIN_IDENT_LEN_MAX - 1u);
        lowered.is_extern = found->is_extern ||
                            strcmp(imp->origin_module, prog->module_name) != 0;
        if (!prog_push_fn(arena, prog, lowered)) {
            diag_add(dl, "R003", found->line, 1u, "too many functions after impl lowering",
                     "split module");
            return;
        }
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
    assert(arena != NULL);
    assert(prog != NULL);
    const ImplDef *imp = &prog->impls[idx];
    const TraitDef *td = find_trait_def(prog, imp->trait_name);
    if (td == NULL) {
        char msg[180];
        snprintf(msg, sizeof(msg), "unknown trait '%s' in impl", imp->trait_name);
        diag_add(dl, "R315", imp->line, 1u, msg, "declare trait or import its module");
        return;
    }
    if (is_intrinsic_derive_trait(imp->trait_name)) {
        if (imp->target_type != NULL && strncmp(imp->target_type->name, "__rain_gen_", 11u) == 0) {
            return;
        }
        diag_add(dl, "R315", imp->line, 1u,
                 "Clone and Json are compiler-intrinsic traits; manual impl blocks are forbidden",
                 "annotate your struct or enum with derive(Clone) / derive(Json)");
        return;
    }
    if (is_builtin_trait_impl(prog, imp->trait_name, imp->target_type, 0u)) {
        diag_add(dl, "R315", imp->line, 1u,
                 "coherence violation: built-in trait impl already exists for primitive type",
                 "use a wrapper struct to define custom trait behavior");
        return;
    }
    char tmod[RAIN_IDENT_LEN_MAX];
    if (!target_origin_module(prog, imp->target_type, tmod, 0u)) {
        diag_add(dl, "R315", imp->line, 1u,
                 "impl target must be a concrete declared type (blanket impls are forbidden)",
                 "implement traits for concrete struct or enum types");
        return;
    }
    bool local_trait = strcmp(td->origin_module, "__builtin__") != 0 &&
                       strcmp(td->origin_module, imp->origin_module) == 0;
    bool local_type = strcmp(tmod, "__builtin__") != 0 &&
                      strcmp(tmod, imp->origin_module) == 0;
    bool gen_derived = imp->method_count > 0u && imp->methods[0].is_derived &&
                       imp->methods[0].gen_base[0] != '\0';
    if (!local_trait && !local_type && !gen_derived) {
        diag_add(dl, "R315", imp->line, 1u,
                 "orphan impl forbidden: neither trait nor target type is defined in this module",
                 "define impl in the module that declares the trait or target type");
        return;
    }
    for (uint32_t prev = 0u; prev < idx; prev++) {
        if (strcmp(prog->impls[prev].trait_name, imp->trait_name) == 0 &&
            impl_target_eq(prog, prog->impls[prev].target_type, imp->target_type)) {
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
    const FnTypeSig *callback;
    char var_name[RAIN_IDENT_LEN_MAX];
    char tp_name[RAIN_IDENT_LEN_MAX];
    char elem_tp[RAIN_IDENT_LEN_MAX];
} GenVarEntry;

typedef struct {
    RainArena *arena;
    GenVarEntry *items;
    uint32_t count;
    uint32_t cap;
} GenVarScope;

static const char *lookup_tparam_name(const FnDef *fn, const char *name) {
    if (name == NULL) { return NULL; }
    for (uint32_t t = 0u; t < fn->type_param_count; t++) {
        if (strcmp(name, fn->type_params[t]) == 0) { return fn->type_params[t]; }
    }
    return NULL;
}

static void gscope_add(GenVarScope *gs, const char *vn, const char *tp, const char *etp) {
    assert(gs != NULL);
    assert(gs->arena != NULL);
    if (gs->count >= gs->cap) {
        GenVarEntry *next = (GenVarEntry *)arena_grow_array(
            gs->arena, gs->items, gs->count, &gs->cap,
            sizeof(GenVarEntry), RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return; }
        gs->items = next;
    }
    GenVarEntry *e = &gs->items[gs->count++];
    e->callback = NULL;
    strncpy(e->var_name, vn, RAIN_IDENT_LEN_MAX - 1u);
    e->var_name[RAIN_IDENT_LEN_MAX - 1u] = '\0';
    strncpy(e->tp_name, tp != NULL ? tp : "", RAIN_IDENT_LEN_MAX - 1u);
    e->tp_name[RAIN_IDENT_LEN_MAX - 1u] = '\0';
    strncpy(e->elem_tp, etp != NULL ? etp : "", RAIN_IDENT_LEN_MAX - 1u);
    e->elem_tp[RAIN_IDENT_LEN_MAX - 1u] = '\0';
}

static const char *find_var_elem_tparam(const FnDef *fn, const GenVarScope *gs, const Expr *e) {
    if (e != NULL && e->kind == EX_TRY) {
        const Expr *call = e->u.wrap.inner;
        if (call != NULL && call->kind == EX_CALL && call->u.call.callee_mod[0] == '\0' &&
            strcmp(call->u.call.callee, "list_new") == 0 && call->u.call.arg_count == 2u) {
            const Expr *arg = call->u.call.args[0].expr;
            if (arg->kind == EX_TYPE_ARG) { return lookup_tparam_name(fn, arg->u.type_arg_name); }
        }
    }
    if (e == NULL || e->kind != EX_VAR) { return NULL; }
    for (uint32_t i = gs->count; i > 0u; i--) {
        if (strcmp(gs->items[i - 1u].var_name, e->u.var_name) == 0) {
            return gs->items[i - 1u].elem_tp[0] != '\0' ? gs->items[i - 1u].elem_tp : NULL;
        }
    }
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        if (strcmp(fn->params[p].name, e->u.var_name) == 0 &&
            fn->params[p].type_ref->arg0 != NULL) {
            return lookup_tparam_name(fn, fn->params[p].type_ref->arg0->name);
        }
    }
    return NULL;
}

static const char *find_var_tparam(const FnDef *fn, const GenVarScope *gs, const Expr *e) {
    if (e == NULL) { return NULL; }
    if (e->kind == EX_VAR) {
        for (uint32_t i = gs->count; i > 0u; i--) {
            if (strcmp(gs->items[i - 1u].var_name, e->u.var_name) == 0) {
                return gs->items[i - 1u].tp_name[0] != '\0' ? gs->items[i - 1u].tp_name : NULL;
            }
        }
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            if (strcmp(fn->params[p].name, e->u.var_name) == 0) {
                return lookup_tparam_name(fn, fn->params[p].type_ref->name);
            }
        }
    }
    if (e->kind == EX_INDEX) {
        return find_var_elem_tparam(fn, gs, e->u.index_expr.base);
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

static void check_gen_type_key_bounds(const FnDef *fn, const TypeRef *ty, uint32_t line,
                                      uint32_t depth, DiagList *dl) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    if ((strcmp(ty->name, "Map") == 0 || strcmp(ty->name, "Set") == 0) && ty->arg0 != NULL) {
        const char *tp = lookup_tparam_name(fn, ty->arg0->name);
        check_map_set_key_bound(fn, tp, line, 1u, dl);
    }
    if (ty->fn_sig != NULL) {
        for (uint32_t i = 0u; i < ty->fn_sig->param_count; i++) {
            check_gen_type_key_bounds(fn, ty->fn_sig->param_types[i], line, depth + 1u, dl);
        }
        check_gen_type_key_bounds(fn, ty->fn_sig->ret_type, line, depth + 1u, dl);
    }
    uint32_t ac = type_arg_count(ty);
    for (uint32_t i = 0u; i < ac; i++) {
        check_gen_type_key_bounds(fn, type_arg_at(ty, i), line, depth + 1u, dl);
    }
}

static void require_callee_tparam_bounds(const FnDef *fn, const FnDef *callee,
                                         const char *caller_tp, const char *callee_tp_name,
                                         uint32_t line, uint32_t col, DiagList *dl) {
    if (caller_tp == NULL || callee_tp_name == NULL) { return; }
    for (uint32_t ct = 0u; ct < callee->type_param_count; ct++) {
        if (strcmp(callee_tp_name, callee->type_params[ct]) != 0) { continue; }
        for (uint32_t b = 0u; b < callee->type_bound_count[ct]; b++) {
            const char *req = callee->type_bounds[ct][b];
            if (!type_param_has_bound(fn, caller_tp, req)) {
                char msg[200];
                snprintf(msg, sizeof(msg),
                         "type parameter '%s' lacks trait bound '%s' required by '%s'",
                         caller_tp, req, callee->name);
                diag_add(dl, "R315", line, col, msg,
                         "propagate trait bound '[T: Trait]' to enclosing generic function");
            }
        }
    }
}

static const FnTypeSig *scoped_callback(const FnDef *fn, const GenVarScope *gs,
                                        const char *name) {
    for (uint32_t i = gs->count; i > 0u; i--) {
        if (strcmp(gs->items[i - 1u].var_name, name) == 0) { return gs->items[i - 1u].callback; }
    }
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        if (strcmp(fn->params[p].name, name) == 0) { return fn->params[p].type_ref->fn_sig; }
    }
    return NULL;
}

static void check_gen_call_bounds(const Program *prog, const FnDef *fn, const GenVarScope *gs,
                                  const Expr *e, DiagList *dl) {
    assert(prog != NULL);
    assert(fn != NULL);
    assert(e != NULL);
    if (e->u.call.callee_mod[0] == '\0' && scoped_callback(fn, gs, e->u.call.callee) != NULL) {
        return;
    }
    if (e->u.call.callee_mod[0] == '\0' &&
        (strcmp(e->u.call.callee, "map_new") == 0 || strcmp(e->u.call.callee, "set_new") == 0) &&
        e->u.call.arg_count >= 1u && e->u.call.args[0].expr->kind == EX_TYPE_ARG) {
        const char *tp = lookup_tparam_name(fn, e->u.call.args[0].expr->u.type_arg_name);
        check_map_set_key_bound(fn, tp, e->line, e->col, dl);
        return;
    }
    if (e->u.call.callee_mod[0] != '\0' &&
        find_fn_def(prog, e->u.call.callee_mod, e->u.call.callee) == NULL) {
        const TraitDef *td = find_trait_def(prog, e->u.call.callee_mod);
        if (td != NULL) {
            for (uint32_t a = 0u; a < e->u.call.arg_count; a++) {
                const Expr *ae = e->u.call.args[a].expr;
                const char *tp = (ae != NULL && ae->kind == EX_TYPE_ARG)
                                     ? lookup_tparam_name(fn, ae->u.type_arg_name)
                                     : find_var_tparam(fn, gs, ae);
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
        const TypeRef *cpt = callee->params[a].type_ref;
        const char *tp = find_var_tparam(fn, gs, e->u.call.args[a].expr);
        require_callee_tparam_bounds(fn, callee, tp, cpt->name, e->line, e->col, dl);
        if (cpt->arg0 != NULL) {
            const char *etp = find_var_elem_tparam(fn, gs, e->u.call.args[a].expr);
            require_callee_tparam_bounds(fn, callee, etp, cpt->arg0->name, e->line, e->col, dl);
        }
    }
}

static void scan_gen_bounds_block(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                  Stmt *const *stmts, uint32_t count, DiagList *dl);

typedef struct {
    const FnTypeSig *sig;
    const FnDef *callee;
    const Expr *call;
} GenClosureCtx;

static const char *context_tparam(const FnDef *fn, const GenVarScope *gs, const TypeRef *ty,
                                  GenClosureCtx ctx) {
    if (ty == NULL) { return NULL; }
    if (ctx.callee == NULL) { return lookup_tparam_name(fn, ty->name); }
    if (lookup_tparam_name(ctx.callee, ty->name) == NULL) { return NULL; }
    for (uint32_t i = 0u; i < ctx.callee->param_count && i < ctx.call->u.call.arg_count; i++) {
        const TypeRef *formal = ctx.callee->params[i].type_ref;
        const Expr *arg = ctx.call->u.call.args[i].expr;
        const char *tp = NULL;
        if (strcmp(formal->name, ty->name) == 0) { tp = find_var_tparam(fn, gs, arg); }
        if (formal->arg0 != NULL && strcmp(formal->arg0->name, ty->name) == 0) {
            tp = find_var_elem_tparam(fn, gs, arg);
        }
        if (tp != NULL) { return tp; }
    }
    return NULL;
}

static void scan_gen_closure(const Program *prog, const FnDef *fn, GenVarScope *gs,
                             const Expr *e, GenClosureCtx ctx, DiagList *dl) {
    const ClosureData *cd = e->u.closure;
    uint32_t mark = gs->count;
    const char *types[RAIN_FN_TYPE_PARAM_MAX] = {0};
    const char *elems[RAIN_FN_TYPE_PARAM_MAX] = {0};
    const FnTypeSig *callbacks[RAIN_FN_TYPE_PARAM_MAX] = {0};
    for (uint32_t i = 0u; i < cd->param_count; i++) {
        const TypeRef *ty = cd->params[i].type_ref;
        GenClosureCtx src = {0};
        if (ty == NULL && ctx.sig != NULL && i < ctx.sig->param_count) {
            ty = ctx.sig->param_types[i];
            src = ctx;
        } else {
            check_gen_type_key_bounds(fn, ty, cd->params[i].line, 0u, dl);
        }
        types[i] = context_tparam(fn, gs, ty, src);
        elems[i] = context_tparam(fn, gs, ty != NULL ? ty->arg0 : NULL, src);
        callbacks[i] = ty != NULL ? ty->fn_sig : NULL;
    }
    for (uint32_t i = 0u; i < cd->param_count; i++) {
        uint32_t idx = gs->count;
        gscope_add(gs, cd->params[i].name, types[i], elems[i]);
        if (idx < gs->count) { gs->items[idx].callback = callbacks[i]; }
    }
    check_gen_type_key_bounds(fn, cd->ret_annot, e->line, 0u, dl);
    scan_gen_bounds_block(prog, fn, gs, cd->body, cd->body_count, dl);
    gs->count = mark;
}

static void scan_gen_bounds_stmt(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                 const Stmt *st, DiagList *dl);

static void scan_gen_bounds_expr(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                 const Expr *e, DiagList *dl);

static void scan_gen_bounds_call(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                 const Expr *e, DiagList *dl) {
    check_gen_call_bounds(prog, fn, gs, e, dl);
    const char *mod = e->u.call.callee_mod;
    const char *name = e->u.call.callee;
    const FnTypeSig *local = mod[0] == '\0' ? scoped_callback(fn, gs, name) : NULL;
    const FnDef *callee = local == NULL ? find_fn_def(prog, mod, name) : NULL;
    for (uint32_t a = 0u; a < e->u.call.arg_count; a++) {
        const Expr *arg = e->u.call.args[a].expr;
        if (arg->kind != EX_CLOSURE) {
            scan_gen_bounds_expr(prog, fn, gs, arg, dl);
            continue;
        }
        const TypeRef *pt = NULL;
        if (local != NULL && a < local->param_count) { pt = local->param_types[a]; }
        if (callee != NULL && a < callee->param_count) { pt = callee->params[a].type_ref; }
        GenClosureCtx ctx = {pt != NULL ? pt->fn_sig : NULL, callee, e};
        scan_gen_closure(prog, fn, gs, arg, ctx, dl);
    }
}

static void scan_gen_bounds_expr(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                 const Expr *e, DiagList *dl) {
    assert(prog != NULL);
    assert(fn != NULL);
    if (e == NULL) { return; }
    switch (e->kind) {
        case EX_INT: case EX_FLOAT: case EX_BOOL: case EX_UNIT: case EX_STR:
        case EX_TYPE_ARG: case EX_VAR: case EX_FN_REF:
            return;
        case EX_CALL: scan_gen_bounds_call(prog, fn, gs, e, dl); return;
        case EX_CLOSURE: scan_gen_closure(prog, fn, gs, e, (GenClosureCtx){0}, dl); return;
        case EX_FIELD: scan_gen_bounds_expr(prog, fn, gs, e->u.field.base, dl); return;
        case EX_INDEX:
            scan_gen_bounds_expr(prog, fn, gs, e->u.index_expr.base, dl);
            scan_gen_bounds_expr(prog, fn, gs, e->u.index_expr.index, dl);
            return;
        case EX_SUBSLICE:
            scan_gen_bounds_expr(prog, fn, gs, e->u.subslice.base, dl);
            scan_gen_bounds_expr(prog, fn, gs, e->u.subslice.start, dl);
            scan_gen_bounds_expr(prog, fn, gs, e->u.subslice.end, dl);
            return;
        case EX_BINARY:
            scan_gen_bounds_expr(prog, fn, gs, e->u.binary.lhs, dl);
            scan_gen_bounds_expr(prog, fn, gs, e->u.binary.rhs, dl);
            return;
        case EX_UNARY: scan_gen_bounds_expr(prog, fn, gs, e->u.unary.operand, dl); return;
        case EX_TRY: case EX_OK: case EX_ERR:
            scan_gen_bounds_expr(prog, fn, gs, e->u.wrap.inner, dl);
            return;
        case EX_STRUCT_LIT:
            for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
                scan_gen_bounds_expr(prog, fn, gs, e->u.slit.inits[i].value, dl);
            }
            return;
        case EX_ENUM_LIT:
            for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
                scan_gen_bounds_expr(prog, fn, gs, e->u.elit.args[i], dl);
            }
            return;
        case EX_ARRAY_LIT:
            for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
                scan_gen_bounds_expr(prog, fn, gs, e->u.array_lit.elems[i], dl);
            }
            return;
        case EX_ARRAY_REPEAT:
            scan_gen_bounds_expr(prog, fn, gs, e->u.array_repeat.value, dl);
            scan_gen_bounds_expr(prog, fn, gs, e->u.array_repeat.count_expr, dl);
            return;
        case EX_ISOLATE:
            scan_gen_bounds_block(prog, fn, gs, e->u.isolate_ex.body,
                                  e->u.isolate_ex.body_count, dl);
            return;
        case EX_WHEN:
            for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
                scan_gen_bounds_block(prog, fn, gs, e->u.when_ex.arms[a].body,
                                      e->u.when_ex.arms[a].body_count, dl);
            }
            return;
        case EX_IF: case EX_MATCH:
            if (e->u.branch_stmt != NULL) {
                scan_gen_bounds_stmt(prog, fn, gs, e->u.branch_stmt, dl);
            }
            return;
    }
}

static void scan_gen_bounds_ctrl(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                 const Stmt *st, DiagList *dl) {
    if (st->kind == ST_MATCH) {
        scan_gen_bounds_expr(prog, fn, gs, st->u.match_st.scrutinee, dl);
        for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
            scan_gen_bounds_block(prog, fn, gs, st->u.match_st.arms[a].body,
                                  st->u.match_st.arms[a].body_count, dl);
        }
    } else if (st->kind == ST_WITH) {
        scan_gen_bounds_expr(prog, fn, gs, st->u.with_st.init, dl);
        uint32_t mark = gs->count;
        const char *tp = find_var_tparam(fn, gs, st->u.with_st.init);
        const char *elem = find_var_elem_tparam(fn, gs, st->u.with_st.init);
        gscope_add(gs, st->u.with_st.name, tp, elem);
        scan_gen_bounds_block(prog, fn, gs, st->u.with_st.body, st->u.with_st.body_count, dl);
        gs->count = mark;
    } else if (st->kind == ST_WITH_COWN) {
        scan_gen_bounds_expr(prog, fn, gs, st->u.with_cown_st.init, dl);
        scan_gen_bounds_block(prog, fn, gs, st->u.with_cown_st.body,
                              st->u.with_cown_st.body_count, dl);
    } else if (st->kind == ST_WHEN) {
        for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
            scan_gen_bounds_block(prog, fn, gs, st->u.when_st.arms[a].body,
                                  st->u.when_st.arms[a].body_count, dl);
        }
    } else if (st->kind == ST_SCOPE) {
        scan_gen_bounds_block(prog, fn, gs, st->u.scope_st.body, st->u.scope_st.body_count, dl);
    } else if (st->kind == ST_SPAWN) {
        scan_gen_bounds_block(prog, fn, gs, st->u.spawn_st->body, st->u.spawn_st->body_count, dl);
    } else if (st->kind == ST_HANDLE) {
        scan_gen_bounds_block(prog, fn, gs, st->u.handle_st.body, st->u.handle_st.body_count, dl);
    }
}

static void scan_gen_let(const Program *prog, const FnDef *fn, GenVarScope *gs,
                         const Stmt *st, DiagList *dl) {
    const Expr *init = st->u.let_st.init;
    const TypeRef *annot = st->u.let_st.annot_type;
    const FnTypeSig *sig = annot != NULL ? annot->fn_sig : NULL;
    if (init->kind == EX_CLOSURE) {
        scan_gen_closure(prog, fn, gs, init, (GenClosureCtx){.sig = sig}, dl);
    } else {
        scan_gen_bounds_expr(prog, fn, gs, init, dl);
    }
    if (sig == NULL && init->kind == EX_VAR) {
        sig = scoped_callback(fn, gs, init->u.var_name);
    }
    static const FnTypeSig unknown_sig = {0};
    if (sig == NULL && init->kind == EX_CLOSURE) { sig = &unknown_sig; }
    const char *tp = find_var_tparam(fn, gs, st->u.let_st.init);
    const char *etp = find_var_elem_tparam(fn, gs, st->u.let_st.init);
    if (st->u.let_st.annot_type != NULL) {
        check_gen_type_key_bounds(fn, st->u.let_st.annot_type, st->line, 0u, dl);
        if (tp == NULL) { tp = lookup_tparam_name(fn, st->u.let_st.annot_type->name); }
        if (etp == NULL && st->u.let_st.annot_type->arg0 != NULL) {
            etp = lookup_tparam_name(fn, st->u.let_st.annot_type->arg0->name);
        }
    }
    uint32_t idx = gs->count;
    gscope_add(gs, st->u.let_st.name, tp, etp);
    if (idx < gs->count) { gs->items[idx].callback = sig; }
}

static void scan_gen_bounds_stmt(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                 const Stmt *st, DiagList *dl) {
    assert(st != NULL);
    switch (st->kind) {
        case ST_LET: scan_gen_let(prog, fn, gs, st, dl); return;
        case ST_UNPACK: scan_gen_bounds_expr(prog, fn, gs, st->u.unpack_st.init, dl); return;
        case ST_ASSIGN:
            scan_gen_bounds_expr(prog, fn, gs, st->u.assign_st.lhs, dl);
            scan_gen_bounds_expr(prog, fn, gs, st->u.assign_st.value, dl);
            return;
        case ST_DISCARD: scan_gen_bounds_expr(prog, fn, gs, st->u.discard_st.value, dl); return;
        case ST_RETURN: scan_gen_bounds_expr(prog, fn, gs, st->u.ret_st.value, dl); return;
        case ST_CALL: scan_gen_bounds_expr(prog, fn, gs, st->u.call_st.call_expr, dl); return;
        case ST_YIELD: scan_gen_bounds_expr(prog, fn, gs, st->u.yield_st.value, dl); return;
        case ST_IF:
            scan_gen_bounds_expr(prog, fn, gs, st->u.if_st.cond, dl);
            scan_gen_bounds_block(prog, fn, gs, st->u.if_st.then_stmts,
                                  st->u.if_st.then_count, dl);
            scan_gen_bounds_block(prog, fn, gs, st->u.if_st.else_stmts,
                                  st->u.if_st.else_count, dl);
            return;
        case ST_WHILE:
            scan_gen_bounds_expr(prog, fn, gs, st->u.while_st.cond, dl);
            scan_gen_bounds_block(prog, fn, gs, st->u.while_st.body, st->u.while_st.body_count, dl);
            return;
        case ST_FOR_RANGE: {
            scan_gen_bounds_expr(prog, fn, gs, st->u.for_range_st.start, dl);
            scan_gen_bounds_expr(prog, fn, gs, st->u.for_range_st.end, dl);
            uint32_t mark = gs->count;
            gscope_add(gs, st->u.for_range_st.var_name, NULL, NULL);
            scan_gen_bounds_block(prog, fn, gs, st->u.for_range_st.body,
                                  st->u.for_range_st.body_count, dl);
            gs->count = mark;
            return;
        }
        case ST_FOR_EACH: {
            scan_gen_bounds_expr(prog, fn, gs, st->u.for_each_st.iter, dl);
            uint32_t mark = gs->count;
            const char *elem = find_var_elem_tparam(fn, gs, st->u.for_each_st.iter);
            if (st->u.for_each_st.has_index) {
                gscope_add(gs, st->u.for_each_st.index_name, NULL, NULL);
            }
            gscope_add(gs, st->u.for_each_st.item_name, elem, NULL);
            scan_gen_bounds_block(prog, fn, gs, st->u.for_each_st.body,
                                  st->u.for_each_st.body_count, dl);
            gs->count = mark;
            return;
        }
        case ST_BREAK: case ST_CONTINUE: case ST_DEFER: case ST_RETRY:
            return;
        case ST_MATCH: case ST_WITH: case ST_WITH_COWN: case ST_WHEN:
        case ST_SCOPE: case ST_SPAWN: case ST_HANDLE:
            scan_gen_bounds_ctrl(prog, fn, gs, st, dl);
            return;
    }
}

static void scan_gen_bounds_block(const Program *prog, const FnDef *fn, GenVarScope *gs,
                                  Stmt *const *stmts, uint32_t count, DiagList *dl) {
    assert(prog != NULL);
    assert(gs != NULL);
    uint32_t mark = gs->count;
    for (uint32_t i = 0u; i < count; i++) {
        scan_gen_bounds_stmt(prog, fn, gs, stmts[i], dl);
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
                         "declare trait or use built-in Eq, Hash, Ord, Clone, Json");
            }
        }
    }
}

static void validate_user_traits(const Program *prog, DiagList *dl) {
    for (uint32_t i = 0u; i < prog->trait_count; i++) {
        const TraitDef *td = &prog->traits[i];
        if (is_builtin_trait_name(td->name)) {
            diag_add(dl, "R315", td->line, 1u,
                     "cannot redeclare built-in trait Eq, Hash, Ord, Clone, or Json",
                     "use derive(...) or implement Eq/Hash/Ord directly");
        }
        for (uint32_t j = 0u; j < i; j++) {
            if (strcmp(td->name, prog->traits[j].name) == 0) {
                diag_add(dl, "R315", td->line, 1u,
                         "duplicate trait declaration", "keep trait names unique");
            }
        }
        for (uint32_t m = 0u; m < td->method_count; m++) {
            for (uint32_t k = 0u; k < m; k++) {
                if (strcmp(td->methods[m].name, td->methods[k].name) == 0) {
                    diag_add(dl, "R315", td->methods[m].line, 1u,
                             "duplicate method name in trait declaration",
                             "keep trait method names unique");
                }
            }
        }
    }
}

static void validate_derive_list(const char derives[][RAIN_IDENT_LEN_MAX], uint32_t dcnt,
                                 bool forbid_kind, uint32_t line, DiagList *dl) {
    if (dcnt == 0u) { return; }
    if (forbid_kind) {
        diag_add(dl, "R315", line, 1u, "cannot derive traits on linear or arena struct",
                 "remove derive(...) or use struct / value struct / wire struct");
    }
    for (uint32_t i = 0u; i < dcnt; i++) {
        if (!is_builtin_trait_name(derives[i])) {
            char msg[180];
            snprintf(msg, sizeof(msg), "cannot derive unsupported trait '%s'", derives[i]);
            diag_add(dl, "R315", line, 1u, msg,
                     "derive supports Eq, Hash, Ord, Clone, and Json");
        }
        for (uint32_t j = 0u; j < i; j++) {
            if (strcmp(derives[i], derives[j]) == 0) {
                diag_add(dl, "R315", line, 1u, "duplicate trait in derive(...)",
                         "list each derived trait at most once");
            }
        }
    }
}

void validate_all_derives_syntax(const Program *prog, DiagList *dl) {
    assert(prog != NULL);
    assert(dl != NULL);
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        if (sd->kind == SK_EXTERN && sd->field_count == 0u && sd->derive_count > 0u) {
            diag_add(dl, "R315", sd->line, 1u,
                     "cannot derive traits on empty opaque extern struct",
                     "ExternPtr(Tag) implements Eq, Hash, and Clone automatically");
            continue;
        }
        bool bad = (sd->kind == SK_LINEAR || sd->kind == SK_ARENA);
        validate_derive_list(sd->derives, sd->derive_count, bad, sd->line, dl);
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        validate_derive_list(ed->derives, ed->derive_count, false, ed->line, dl);
    }
}

static ImplDef make_derived_impl_def(RainArena *arena, const char *tr_name, const char *ty_name,
                                     const char *origin_mod, const char *gen_base, uint32_t line,
                                     const StructDef *sd) {
    ImplDef imp;
    memset(&imp, 0, sizeof(imp));
    strncpy(imp.trait_name, tr_name, RAIN_IDENT_LEN_MAX - 1u);
    strncpy(imp.origin_module, origin_mod, RAIN_IDENT_LEN_MAX - 1u);
    imp.target_type = type_make(arena, ty_name, NULL, NULL);
    imp.method_count = 1u;
    imp.methods = (FnDef *)arena_alloc(arena, sizeof(FnDef));
    imp.line = line;
    FnDef *m = &imp.methods[0];
    if (sd != NULL) {
        m->region_param_count = sd->region_param_count;
        m->generic_param_count = sd->region_param_count;
        for (uint32_t i = 0u; i < sd->region_param_count; i++) {
            strcpy(m->region_params[i], sd->region_params[i]);
            type_set_arg(imp.target_type, i, type_make(arena, sd->region_params[i], NULL, NULL));
        }
    }
    bool is_hash = strcmp(tr_name, "Hash") == 0;
    bool is_eq = strcmp(tr_name, "Eq") == 0;
    strcpy(m->name, is_eq ? "eq" : (is_hash ? "hash" : "cmp"));
    strncpy(m->origin_module, origin_mod, RAIN_IDENT_LEN_MAX - 1u);
    if (gen_base != NULL) { strncpy(m->gen_base, gen_base, RAIN_IDENT_LEN_MAX - 1u); }
    m->is_pub = true;
    m->is_derived = true;
    strncpy(m->derived_trait, tr_name, RAIN_IDENT_LEN_MAX - 1u);
    strncpy(m->derived_target, ty_name, RAIN_IDENT_LEN_MAX - 1u);
    m->param_count = is_hash ? 1u : 2u;
    m->params = (ParamDef *)arena_alloc(arena, sizeof(ParamDef) * (size_t)m->param_count);
    for (uint32_t p = 0u; p < m->param_count; p++) {
        m->params[p].name[0] = (char)('a' + (int)p);
        m->params[p].mode = MODE_READ;
        m->params[p].type_ref = imp.target_type;
        m->params[p].line = line;
    }
    m->ret_type = type_make(arena, is_eq ? "Bool" : "Int", NULL, NULL);
    m->line = line;
    return imp;
}

static bool derived_struct_fields_ok(const Program *prog, const StructDef *sd,
                                     const char *tr_name, bool strict, DiagList *dl) {
    bool ok = true;
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        const TypeRef *wt = sd->fields[f].type_ref;
        if (!type_implements_trait(prog, tr_name, wt)) {
            if (strict) {
                char msg[220];
                snprintf(msg, sizeof(msg),
                         "cannot derive '%s' for '%s': field '%s' of type '%s' lacks '%s'",
                         tr_name, sd->name, sd->fields[f].name, wt->name, tr_name);
                diag_add(dl, "R315", sd->line, 1u, msg,
                         "derive or implement the trait on every field type");
            }
            ok = false;
        }
    }
    return ok;
}

static bool derived_enum_fields_ok(const Program *prog, const EnumDef *ed,
                                   const char *tr_name, bool strict, DiagList *dl) {
    bool ok = true;
    for (uint32_t v = 0u; v < ed->variant_count; v++) {
        for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
            const TypeRef *wt = ed->variants[v].fields[f];
            if (!type_implements_trait(prog, tr_name, wt)) {
                if (strict) {
                    char msg[220];
                    snprintf(msg, sizeof(msg),
                             "cannot derive '%s' for '%s': variant '%s' payload '%s' lacks '%s'",
                             tr_name, ed->name, ed->variants[v].name, wt->name, tr_name);
                    diag_add(dl, "R315", ed->line, 1u, msg,
                             "derive or implement the trait on every variant payload type");
                }
                ok = false;
            }
        }
    }
    return ok;
}

void synthesize_derived_for_struct(RainArena *arena, Program *prog, const StructDef *sd,
                                   bool strict_fields, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(sd != NULL);
    if (sd->derive_count == 0u || sd->type_param_count > 0u) { return; }
    if (!strict_fields && sd->gen_base[0] == '\0') { return; }
    TypeRef self_ty = {"", NULL, NULL, {NULL}, 0u, NULL};
    strncpy(self_ty.name, sd->name, RAIN_IDENT_LEN_MAX - 1u);
    for (uint32_t d = 0u; d < sd->derive_count; d++) {
        const char *tr = sd->derives[d];
        if (!is_builtin_trait_name(tr) || is_intrinsic_derive_trait(tr)) { continue; }
        if (!strict_fields && find_impl_def(prog, tr, &self_ty) != NULL) { continue; }
        if (!derived_struct_fields_ok(prog, sd, tr, strict_fields, dl)) { continue; }
        const char *om = strict_fields ? sd->origin_module : prog->module_name;
        const char *gb = strict_fields ? "" : sd->gen_base;
        ImplDef imp = make_derived_impl_def(arena, tr, sd->name, om, gb, sd->line, sd);
        uint32_t idx = prog->impl_count;
        if (!prog_push_impl(arena, prog, imp)) {
            diag_add(dl, "R003", sd->line, 1u, "too many impls after derive", "split module");
            return;
        }
        if (!strict_fields) { validate_one_impl(arena, prog, idx, dl); }
    }
}

void synthesize_derived_for_enum(RainArena *arena, Program *prog, const EnumDef *ed,
                                 bool strict_fields, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(ed != NULL);
    if (ed->derive_count == 0u || ed->type_param_count > 0u) { return; }
    if (!strict_fields && ed->gen_base[0] == '\0') { return; }
    TypeRef self_ty = {"", NULL, NULL, {NULL}, 0u, NULL};
    strncpy(self_ty.name, ed->name, RAIN_IDENT_LEN_MAX - 1u);
    for (uint32_t d = 0u; d < ed->derive_count; d++) {
        const char *tr = ed->derives[d];
        if (!is_builtin_trait_name(tr) || is_intrinsic_derive_trait(tr)) { continue; }
        if (!strict_fields && find_impl_def(prog, tr, &self_ty) != NULL) { continue; }
        if (!derived_enum_fields_ok(prog, ed, tr, strict_fields, dl)) { continue; }
        const char *om = strict_fields ? ed->origin_module : prog->module_name;
        const char *gb = strict_fields ? "" : ed->gen_base;
        ImplDef imp = make_derived_impl_def(arena, tr, ed->name, om, gb, ed->line, NULL);
        uint32_t idx = prog->impl_count;
        if (!prog_push_impl(arena, prog, imp)) {
            diag_add(dl, "R003", ed->line, 1u, "too many impls after derive", "split module");
            return;
        }
        if (!strict_fields) { validate_one_impl(arena, prog, idx, dl); }
    }
}

void synthesize_derived_impls(RainArena *arena, Program *prog, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(dl != NULL);
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        if (sd->type_param_count > 0u || sd->derive_count == 0u) { continue; }
        for (uint32_t d = 0u; d < sd->derive_count; d++) {
            if (!is_builtin_trait_name(sd->derives[d]) ||
                is_intrinsic_derive_trait(sd->derives[d])) {
                continue;
            }
            ImplDef imp = make_derived_impl_def(
                arena, sd->derives[d], sd->name, sd->origin_module, "", sd->line, sd);
            if (!prog_push_impl(arena, prog, imp)) {
                diag_add(dl, "R003", sd->line, 1u, "too many impls after derive", "split module");
                return;
            }
        }
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        if (ed->type_param_count > 0u || ed->derive_count == 0u) { continue; }
        if (strcmp(ed->origin_module, prog->module_name) != 0) { continue; }
        for (uint32_t d = 0u; d < ed->derive_count; d++) {
            if (!is_builtin_trait_name(ed->derives[d]) ||
                is_intrinsic_derive_trait(ed->derives[d])) {
                continue;
            }
            ImplDef imp = make_derived_impl_def(
                arena, ed->derives[d], ed->name, ed->origin_module, "", ed->line, NULL);
            if (!prog_push_impl(arena, prog, imp)) {
                diag_add(dl, "R003", ed->line, 1u, "too many impls after derive", "split module");
                return;
            }
        }
    }
}

void validate_concrete_derive_fields(RainArena *arena, const Program *prog, DiagList *dl) {
    (void)arena;
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        if (sd->gen_base[0] != '\0' || sd->derive_count == 0u) { continue; }
        if (strcmp(sd->origin_module, prog->module_name) != 0) { continue; }
        for (uint32_t d = 0u; d < sd->derive_count; d++) {
            if (is_builtin_trait_name(sd->derives[d])) {
                (void)derived_struct_fields_ok(prog, sd, sd->derives[d], true, dl);
            }
        }
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        if (ed->gen_base[0] != '\0' || ed->derive_count == 0u) { continue; }
        if (strcmp(ed->origin_module, prog->module_name) != 0) { continue; }
        for (uint32_t d = 0u; d < ed->derive_count; d++) {
            if (is_builtin_trait_name(ed->derives[d])) {
                (void)derived_enum_fields_ok(prog, ed, ed->derives[d], true, dl);
            }
        }
    }
}

void seed_and_validate_traits(RainArena *arena, Program *prog, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(dl != NULL);
    validate_user_traits(prog, dl);
    validate_all_derives_syntax(prog, dl);
    seed_builtin_traits(arena, prog, dl);
    synthesize_derived_impls(arena, prog, dl);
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
        if (strncmp(fn->name, "__impl_", 7u) == 0 || strncmp(fn->name, "__trait_", 8u) == 0) {
            diag_add(dl, "R315", fn->line, 1u,
                     "reserved '__impl_'/'__trait_' function name prefix",
                     "rename user function to avoid internal trait symbol prefix");
        }
        check_decl_trait_bounds(prog, fn->type_bounds, fn->type_bound_count,
                                fn->type_param_count, fn->line, dl);
        if (fn->type_param_count > 0u && !fn->is_extern) {
            for (uint32_t p = 0u; p < fn->param_count; p++) {
                check_gen_type_key_bounds(fn, fn->params[p].type_ref, fn->params[p].line, 0u, dl);
            }
            check_gen_type_key_bounds(fn, fn->ret_type, fn->line, 0u, dl);
            GenVarScope gs;
            memset(&gs, 0, sizeof(gs));
            gs.arena = arena;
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

static TypeRef *extract_self_from_pat(const TypeRef *pat, TypeRef *conc, uint32_t depth) {
    if (pat == NULL || conc == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    if (strcmp(pat->name, "Self") == 0 && pat->arg0 == NULL) { return conc; }
    if (strcmp(pat->name, conc->name) != 0) { return NULL; }
    if (pat->fn_sig != NULL && conc->fn_sig != NULL &&
        pat->fn_sig->param_count == conc->fn_sig->param_count) {
        for (uint32_t i = 0u; i < pat->fn_sig->param_count; i++) {
            TypeRef *hit = extract_self_from_pat(pat->fn_sig->param_types[i],
                                                 conc->fn_sig->param_types[i], depth + 1u);
            if (hit != NULL) { return hit; }
        }
        return extract_self_from_pat(pat->fn_sig->ret_type, conc->fn_sig->ret_type, depth + 1u);
    }
    uint32_t ac = type_arg_count(pat);
    uint32_t cc = type_arg_count(conc);
    uint32_t n = ac < cc ? ac : cc;
    for (uint32_t i = 0u; i < n; i++) {
        TypeRef *hit = extract_self_from_pat(type_arg_at(pat, i), type_arg_at(conc, i), depth + 1u);
        if (hit != NULL) { return hit; }
    }
    return NULL;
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
        self_ty = extract_self_from_pat(tm->params[p].type_ref, atys[p], 0u);
        if (self_ty != NULL) { break; }
    }
    if (self_ty == NULL && exp_ty != NULL) {
        self_ty = extract_self_from_pat(tm->ret_type, exp_ty, 0u);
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
    if (is_builtin_trait_impl(prog, td->name, self_ty, 0u)) {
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

void seed_placeholder_trait_impl(RainArena *arena, Program *prog, const char *trait_name,
                                 TypeRef *target_ty, uint32_t line, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(trait_name != NULL);
    assert(target_ty != NULL);
    const TraitDef *td = find_trait_def(prog, trait_name);
    if (td == NULL || type_implements_trait(prog, trait_name, target_ty)) { return; }
    ImplDef imp;
    memset(&imp, 0, sizeof(imp));
    strncpy(imp.trait_name, trait_name, RAIN_IDENT_LEN_MAX - 1u);
    strncpy(imp.origin_module, prog->module_name, RAIN_IDENT_LEN_MAX - 1u);
    imp.target_type = target_ty;
    imp.line = line;
    if (!prog_push_impl(arena, prog, imp)) {
        diag_add(dl, "R003", line, 1u, "too many impls during template check", "split module");
        return;
    }
    for (uint32_t m = 0u; m < td->method_count; m++) {
        const FnDef *tm = &td->methods[m];
        FnDef fn = *tm;
        build_impl_fn_name(td->name, target_ty, tm->name, fn.name);
        strncpy(fn.origin_module, prog->module_name, RAIN_IDENT_LEN_MAX - 1u);
        fn.is_pub = false;
        fn.is_extern = true;
        fn.type_param_count = 0u;
        fn.generic_param_count = tm->region_param_count;
        if (tm->param_count > 0u) {
            fn.params = (ParamDef *)arena_alloc(arena, sizeof(ParamDef) * (size_t)tm->param_count);
            for (uint32_t p = 0u; p < tm->param_count; p++) {
                fn.params[p] = tm->params[p];
                fn.params[p].type_ref = subst_self_type(arena, tm->params[p].type_ref,
                                                        target_ty, 0u);
            }
        }
        fn.ret_type = subst_self_type(arena, tm->ret_type, target_ty, 0u);
        if (!prog_push_fn(arena, prog, fn)) {
            diag_add(dl, "R003", line, 1u, "too many functions during template check",
                     "split module");
            return;
        }
    }
}
