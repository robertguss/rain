#include "rainc.h"
#include <string.h>

const StructDef *find_struct_def(const Program *prog, const char *name) {
    assert(prog != NULL);
    assert(name != NULL);
    for (uint32_t index = 0u; index < prog->struct_count; index++) {
        if (strcmp(prog->structs[index].name, name) == 0) {
            return &prog->structs[index];
        }
    }
    return NULL;
}

const EnumDef *find_enum_def(const Program *prog, const char *name) {
    assert(prog != NULL);
    assert(name != NULL);
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        if (strcmp(prog->enums[i].name, name) == 0) {
            return &prog->enums[i];
        }
    }
    return NULL;
}

const ConstDef *find_const_def(const Program *prog, const char *name) {
    assert(prog != NULL);
    assert(name != NULL);
    for (uint32_t i = 0u; i < prog->const_count; i++) {
        if (strcmp(prog->consts[i].name, name) == 0) {
            return &prog->consts[i];
        }
    }
    return NULL;
}

const FnDef *find_fn_def(const Program *prog, const char *mod_name, const char *name) {
    assert(prog != NULL);
    assert(name != NULL);
    const char *want_mod = (mod_name != NULL && mod_name[0] != '\0') ? mod_name : prog->module_name;
    for (uint32_t index = 0u; index < prog->fn_count; index++) {
        const FnDef *fn = &prog->fns[index];
        if (strcmp(fn->name, name) == 0 && strcmp(fn->origin_module, want_mod) == 0) {
            return fn;
        }
    }
    return NULL;
}

bool program_has_import(const Program *prog, const char *mod_name) {
    assert(prog != NULL);
    assert(mod_name != NULL);
    if (strcmp(prog->module_name, mod_name) == 0) {
        return true;
    }
    for (uint32_t index = 0u; index < prog->import_count; index++) {
        if (strcmp(prog->imports[index], mod_name) == 0) {
            return true;
        }
    }
    return false;
}

uint32_t effect_bit_by_name(const char *name) {
    assert(name != NULL);
    if (strcmp(name, "Net") == 0) { return EFF_NET; }
    if (strcmp(name, "Alloc") == 0) { return EFF_ALLOC; }
    if (strcmp(name, "Panic") == 0) { return EFF_PANIC; }
    if (strcmp(name, "Files") == 0) { return EFF_FILES; }
    if (strcmp(name, "Clock") == 0) { return EFF_CLOCK; }
    if (strcmp(name, "Env") == 0) { return EFF_ENV; }
    if (strcmp(name, "Stdio") == 0) { return EFF_STDIO; }
    if (strcmp(name, "Ffi") == 0) { return EFF_FFI; }
    return 0u;
}

bool is_c_ffi_fn(const Program *prog, const FnDef *fn) {
    assert(prog != NULL);
    assert(fn != NULL);
    if (!fn->is_extern || (fn->effects & EFF_FFI) == 0u) {
        return false;
    }
    return fn->origin_module[0] == '\0' ||
           strcmp(fn->origin_module, prog->module_name) == 0;
}

bool type_eq(const TypeRef *a, const TypeRef *b) {
    if (a == NULL || b == NULL) { return false; }
    if (strcmp(a->name, b->name) != 0) { return false; }
    if ((a->arg0 == NULL) != (b->arg0 == NULL)) { return false; }
    if ((a->arg1 == NULL) != (b->arg1 == NULL)) { return false; }
    if (a->arg0 != NULL && !type_eq(a->arg0, b->arg0)) { return false; }
    if (a->arg1 != NULL && !type_eq(a->arg1, b->arg1)) { return false; }
    return true;
}

bool type_assignable(const TypeRef *got, const TypeRef *want) {
    if (type_eq(got, want)) { return true; }
    if (got == NULL || want == NULL) { return false; }
    if (strcmp(got->name, "Slice") == 0 && strcmp(want->name, "Slice") == 0 &&
        got->arg0 != NULL && strcmp(got->arg0->name, "static") == 0) {
        return true;
    }
    if (strcmp(got->name, "Cown") == 0 && strcmp(want->name, "Cown") == 0 &&
        type_eq(got->arg0, want->arg0) && want->arg1 == NULL) {
        return true;
    }
    if (strcmp(got->name, "Result") == 0 && strcmp(want->name, "Result") == 0) {
        return type_assignable(got->arg0, want->arg0) && type_assignable(got->arg1, want->arg1);
    }
    return false;
}

TypeRef *type_make(RainArena *arena, const char *name, TypeRef *arg0, TypeRef *arg1) {
    assert(arena != NULL);
    assert(name != NULL);
    TypeRef *ty = (TypeRef *)arena_alloc(arena, sizeof(TypeRef));
    strncpy(ty->name, name, RAIN_IDENT_LEN_MAX - 1u);
    ty->arg0 = arg0;
    ty->arg1 = arg1;
    return ty;
}

bool type_is_linear(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (strcmp(ty->name, "Arena") == 0 || strcmp(ty->name, "FrozenArena") == 0 ||
        strcmp(ty->name, "Pool") == 0 || strcmp(ty->name, "List") == 0 ||
        strcmp(ty->name, "ByteBuf") == 0 || strcmp(ty->name, "TcpListener") == 0 ||
        strcmp(ty->name, "TcpStream") == 0) {
        return true;
    }
    if (strcmp(ty->name, "Result") == 0) {
        return type_is_linear(prog, ty->arg0, depth + 1u) ||
               type_is_linear(prog, ty->arg1, depth + 1u);
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (type_is_linear(prog, ed->variants[v].fields[f], depth + 1u)) {
                    return true;
                }
            }
        }
        return false;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd == NULL) { return false; }
    if (sd->kind == SK_LINEAR) { return true; }
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (type_is_linear(prog, sd->fields[i].type_ref, depth + 1u)) {
            return true;
        }
    }
    return false;
}

bool type_is_free(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return true; }
    if (strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Bool") == 0 ||
        strcmp(ty->name, "Unit") == 0 || strcmp(ty->name, "Slice") == 0 ||
        strcmp(ty->name, "Handle") == 0 || strcmp(ty->name, "PoolHandle") == 0 ||
        strcmp(ty->name, "Cown") == 0) {
        return true;
    }
    if (strcmp(ty->name, "Bytes") == 0 || strcmp(ty->name, "Arena") == 0 ||
        strcmp(ty->name, "FrozenArena") == 0 || strcmp(ty->name, "Pool") == 0 ||
        strcmp(ty->name, "List") == 0 || strcmp(ty->name, "ByteBuf") == 0 ||
        strcmp(ty->name, "TcpListener") == 0 || strcmp(ty->name, "TcpStream") == 0) {
        return false;
    }
    if (strcmp(ty->name, "Result") == 0) {
        return type_is_free(prog, ty->arg0, depth + 1u) &&
               type_is_free(prog, ty->arg1, depth + 1u);
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (!type_is_free(prog, ed->variants[v].fields[f], depth + 1u)) {
                    return false;
                }
            }
        }
        return true;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd == NULL) { return false; }
    bool free_kind = (sd->kind == SK_VALUE) || (sd->kind == SK_ARENA) ||
                     (sd->kind == SK_OWNED && sd->region_param_count > 0u);
    if (!free_kind) { return false; }
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (!type_is_free(prog, sd->fields[i].type_ref, depth + 1u)) {
            return false;
        }
    }
    return true;
}

bool type_has_ptr_view(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (strcmp(ty->name, "Slice") == 0) {
        return ty->arg0 == NULL || strcmp(ty->arg0->name, "static") != 0;
    }
    if (strcmp(ty->name, "Handle") == 0) { return false; }
    if (strcmp(ty->name, "Result") == 0) {
        return type_has_ptr_view(prog, ty->arg0, depth + 1u) ||
               type_has_ptr_view(prog, ty->arg1, depth + 1u);
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (type_has_ptr_view(prog, ed->variants[v].fields[f], depth + 1u)) {
                    return true;
                }
            }
        }
        return false;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd == NULL) { return false; }
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (type_has_ptr_view(prog, sd->fields[i].type_ref, depth + 1u)) {
            return true;
        }
    }
    return false;
}

bool type_has_arena_handle(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (strcmp(ty->name, "Handle") == 0 || strcmp(ty->name, "PoolHandle") == 0) { return true; }
    if (strcmp(ty->name, "Slice") == 0) { return false; }
    if (strcmp(ty->name, "Result") == 0) {
        return type_has_arena_handle(prog, ty->arg0, depth + 1u) ||
               type_has_arena_handle(prog, ty->arg1, depth + 1u);
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (type_has_arena_handle(prog, ed->variants[v].fields[f], depth + 1u)) {
                    return true;
                }
            }
        }
        return false;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd == NULL) { return false; }
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (type_has_arena_handle(prog, sd->fields[i].type_ref, depth + 1u)) {
            return true;
        }
    }
    return false;
}

bool type_has_cown(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (strcmp(ty->name, "Cown") == 0) { return true; }
    if (type_has_cown(prog, ty->arg0, depth + 1u) || type_has_cown(prog, ty->arg1, depth + 1u)) {
        return true;
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (type_has_cown(prog, ed->variants[v].fields[f], depth + 1u)) {
                    return true;
                }
            }
        }
        return false;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd == NULL) { return false; }
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (type_has_cown(prog, sd->fields[i].type_ref, depth + 1u)) { return true; }
    }
    return false;
}

bool type_forbidden_in_container(const Program *prog, const TypeRef *ty) {
    assert(prog != NULL);
    if (ty == NULL) { return true; }
    if (type_is_linear(prog, ty, 0u) || type_has_ptr_view(prog, ty, 0u) ||
        type_has_arena_handle(prog, ty, 0u) || type_extract_region(prog, ty, 0u) != NULL) {
        return true;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    return sd != NULL && sd->region_param_count > 0u;
}

const char *type_extract_region(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    if (strcmp(ty->name, "Slice") == 0 && ty->arg0 != NULL) {
        if (strcmp(ty->arg0->name, "static") == 0) { return NULL; }
        return ty->arg0->name;
    }
    if ((strcmp(ty->name, "Handle") == 0 || strcmp(ty->name, "PoolHandle") == 0 ||
         strcmp(ty->name, "Cown") == 0) && ty->arg1 != NULL) {
        return ty->arg1->name;
    }
    if (strcmp(ty->name, "Result") == 0) {
        const char *r0 = type_extract_region(prog, ty->arg0, depth + 1u);
        if (r0 != NULL) { return r0; }
        return type_extract_region(prog, ty->arg1, depth + 1u);
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL && sd->region_param_count > 0u && ty->arg0 != NULL) {
        return ty->arg0->name;
    }
    return NULL;
}

const char *region_map_lookup(const RegionMap *rmap, const char *formal) {
    assert(rmap != NULL);
    assert(formal != NULL);
    for (uint32_t i = 0u; i < rmap->count; i++) {
        if (strcmp(rmap->formal[i], formal) == 0) {
            return rmap->actual[i];
        }
    }
    return NULL;
}

bool region_map_bind(RegionMap *rmap, const char *formal, const char *actual,
                     char conflict_prev[RAIN_IDENT_LEN_MAX]) {
    assert(rmap != NULL);
    assert(formal != NULL);
    assert(actual != NULL);
    const char *existing = region_map_lookup(rmap, formal);
    if (existing != NULL) {
        if (strcmp(existing, actual) == 0) {
            return true;
        }
        if (conflict_prev != NULL) {
            strncpy(conflict_prev, existing, RAIN_IDENT_LEN_MAX - 1u);
            conflict_prev[RAIN_IDENT_LEN_MAX - 1u] = '\0';
        }
        return false;
    }
    assert(rmap->count < RAIN_REGION_PARAM_MAX);
    strncpy(rmap->formal[rmap->count], formal, RAIN_IDENT_LEN_MAX - 1u);
    strncpy(rmap->actual[rmap->count], actual, RAIN_IDENT_LEN_MAX - 1u);
    rmap->count += 1u;
    return true;
}

TypeRef *type_subst_region(RainArena *arena, const TypeRef *ty, const RegionMap *rmap,
                           uint32_t depth) {
    assert(arena != NULL);
    assert(rmap != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    const char *mapped = region_map_lookup(rmap, ty->name);
    if (mapped != NULL && ty->arg0 == NULL && ty->arg1 == NULL) {
        return type_make(arena, mapped, NULL, NULL);
    }
    TypeRef *a0 = type_subst_region(arena, ty->arg0, rmap, depth + 1u);
    TypeRef *a1 = type_subst_region(arena, ty->arg1, rmap, depth + 1u);
    return type_make(arena, ty->name, a0, a1);
}
