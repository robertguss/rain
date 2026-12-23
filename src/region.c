#include "rainc.h"
#include <string.h>

const StructDef *find_struct_def(const Program *prog, const char *name) {
    assert(prog != NULL);
    assert(name != NULL);
    const SymIndex *si = &prog->struct_idx;
    if (si->slots != NULL && si->cap > 0u && si->count == prog->struct_count) {
        uint32_t mask = si->cap - 1u;
        uint32_t pos = sym_hash_str(name) & mask;
        for (uint32_t step = 0u; step < si->cap; step++) {
            uint32_t cur = si->slots[pos];
            if (cur == 0u) { return NULL; }
            if (cur - 1u < prog->struct_count &&
                strcmp(prog->structs[cur - 1u].name, name) == 0) {
                return &prog->structs[cur - 1u];
            }
            pos = (pos + 1u) & mask;
        }
        return NULL;
    }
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
    const SymIndex *si = &prog->enum_idx;
    if (si->slots != NULL && si->cap > 0u && si->count == prog->enum_count) {
        uint32_t mask = si->cap - 1u;
        uint32_t pos = sym_hash_str(name) & mask;
        for (uint32_t step = 0u; step < si->cap; step++) {
            uint32_t cur = si->slots[pos];
            if (cur == 0u) { return NULL; }
            if (cur - 1u < prog->enum_count &&
                strcmp(prog->enums[cur - 1u].name, name) == 0) {
                return &prog->enums[cur - 1u];
            }
            pos = (pos + 1u) & mask;
        }
        return NULL;
    }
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
    const SymIndex *si = &prog->const_idx;
    if (si->slots != NULL && si->cap > 0u && si->count == prog->const_count) {
        uint32_t mask = si->cap - 1u;
        uint32_t pos = sym_hash_str(name) & mask;
        for (uint32_t step = 0u; step < si->cap; step++) {
            uint32_t cur = si->slots[pos];
            if (cur == 0u) { return NULL; }
            if (cur - 1u < prog->const_count &&
                strcmp(prog->consts[cur - 1u].name, name) == 0) {
                return &prog->consts[cur - 1u];
            }
            pos = (pos + 1u) & mask;
        }
        return NULL;
    }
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
    const SymIndex *si = &prog->fn_idx;
    if (si->slots != NULL && si->cap > 0u && si->count == prog->fn_count) {
        uint32_t mask = si->cap - 1u;
        uint32_t pos = sym_hash_str(name) & mask;
        for (uint32_t step = 0u; step < si->cap; step++) {
            uint32_t cur = si->slots[pos];
            if (cur == 0u) { return NULL; }
            if (cur - 1u < prog->fn_count) {
                const FnDef *fn = &prog->fns[cur - 1u];
                if (strcmp(fn->name, name) == 0 && strcmp(fn->origin_module, want_mod) == 0) {
                    return fn;
                }
            }
            pos = (pos + 1u) & mask;
        }
        return NULL;
    }
    for (uint32_t index = 0u; index < prog->fn_count; index++) {
        const FnDef *fn = &prog->fns[index];
        if (strcmp(fn->name, name) == 0 && strcmp(fn->origin_module, want_mod) == 0) {
            return fn;
        }
    }
    return NULL;
}

const FnDef *find_fn_by_name(const Program *prog, const char *name) {
    assert(prog != NULL);
    assert(name != NULL);
    const SymIndex *si = &prog->fn_idx;
    if (si->slots != NULL && si->cap > 0u && si->count == prog->fn_count) {
        uint32_t mask = si->cap - 1u;
        uint32_t pos = sym_hash_str(name) & mask;
        for (uint32_t step = 0u; step < si->cap; step++) {
            uint32_t cur = si->slots[pos];
            if (cur == 0u) { return NULL; }
            if (cur - 1u < prog->fn_count && strcmp(prog->fns[cur - 1u].name, name) == 0) {
                return &prog->fns[cur - 1u];
            }
            pos = (pos + 1u) & mask;
        }
        return NULL;
    }
    for (uint32_t index = 0u; index < prog->fn_count; index++) {
        if (strcmp(prog->fns[index].name, name) == 0) {
            return &prog->fns[index];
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

const RainEffect RAIN_EFFECTS[] = {
    {EFF_NET, "Net"}, {EFF_PANIC, "Panic"},
    {EFF_FILES, "Files"}, {EFF_CLOCK, "Clock"}, {EFF_ENV, "Env"},
    {EFF_STDIO, "Stdio"}, {EFF_FFI, "Ffi"}, {EFF_ENTROPY, "Entropy"},
    {EFF_PROCESS, "Process"}, {EFF_SIGNAL, "Signal"}, {0u, NULL}
};

uint32_t effect_bit_by_name(const char *name) {
    assert(name != NULL);
    for (const RainEffect *e = RAIN_EFFECTS; e->name != NULL; e++) {
        if (strcmp(name, e->name) == 0) { return e->bit; }
    }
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

uint32_t type_arg_count(const TypeRef *ty) {
    if (ty == NULL || ty->arg0 == NULL) { return 0u; }
    if (ty->arg1 == NULL) { return 1u; }
    return 2u + ty->extra_arg_count;
}

TypeRef *type_arg_at(const TypeRef *ty, uint32_t idx) {
    if (ty == NULL) { return NULL; }
    if (idx == 0u) { return ty->arg0; }
    if (idx == 1u) { return ty->arg1; }
    if (idx - 2u < ty->extra_arg_count) { return ty->extra_args[idx - 2u]; }
    return NULL;
}

void type_set_arg(TypeRef *ty, uint32_t idx, TypeRef *val) {
    assert(ty != NULL);
    assert(idx < RAIN_REGION_PARAM_MAX);
    if (idx == 0u) {
        ty->arg0 = val;
    } else if (idx == 1u) {
        ty->arg1 = val;
    } else {
        ty->extra_args[idx - 2u] = val;
        if (idx - 1u > ty->extra_arg_count) {
            ty->extra_arg_count = idx - 1u;
        }
    }
}

bool is_array_type(const TypeRef *ty) {
    return ty != NULL && ty->fn_sig == NULL && strcmp(ty->name, "__Array") == 0 &&
           ty->arg0 != NULL && ty->arg1 != NULL;
}

bool array_type_has_len(const TypeRef *ty, uint32_t *out_len) {
    if (!is_array_type(ty)) { return false; }
    const char *s = ty->arg1->name;
    if (s[0] < '0' || s[0] > '9') { return false; }
    uint64_t v = 0u;
    for (size_t i = 0u; s[i] != '\0'; i++) {
        if (s[i] < '0' || s[i] > '9') { return false; }
        v = v * 10u + (uint64_t)(s[i] - '0');
        if (v > (uint64_t)UINT32_MAX) { v = (uint64_t)UINT32_MAX; break; }
    }
    if (out_len != NULL) { *out_len = (uint32_t)v; }
    return true;
}

uint32_t array_type_len(const TypeRef *ty) {
    uint32_t n = 0u;
    return array_type_has_len(ty, &n) ? n : 0u;
}

TypeRef *type_make_array(RainArena *arena, TypeRef *elem, uint32_t len, bool has_len,
                         const char *len_const) {
    assert(arena != NULL);
    char lbuf[RAIN_IDENT_LEN_MAX];
    if (has_len) {
        snprintf(lbuf, sizeof(lbuf), "%u", len);
    } else if (len_const != NULL && len_const[0] != '\0') {
        strncpy(lbuf, len_const, sizeof(lbuf) - 1u);
        lbuf[sizeof(lbuf) - 1u] = '\0';
    } else {
        strcpy(lbuf, "0");
    }
    TypeRef *lty = (TypeRef *)arena_alloc(arena, sizeof(TypeRef));
    strncpy(lty->name, lbuf, RAIN_IDENT_LEN_MAX - 1u);
    return type_make(arena, "__Array", elem, lty);
}

static bool has_region_variable(const TypeRef *ty, uint32_t depth) {
    if (ty == NULL) { return false; }
    if (depth >= RAIN_AST_DEPTH_MAX) { return true; }
    if (ty->fn_sig != NULL) {
        for (uint32_t i = 0u; i < ty->fn_sig->param_count; i++) {
            if (has_region_variable(ty->fn_sig->param_types[i], depth + 1u)) { return true; }
        }
        return has_region_variable(ty->fn_sig->ret_type, depth + 1u);
    }
    if (is_array_type(ty)) { return has_region_variable(ty->arg0, depth + 1u); }
    if (is_storage_width_type(ty)) { return false; }
    char initial = ty->name[0];
    if (initial == '_' || (initial == '@' && !type_is_fn(ty)) ||
        (initial >= 'a' && initial <= 'z')) {
        return strcmp(ty->name, "static") != 0;
    }
    for (uint32_t i = 0u; i < type_arg_count(ty); i++) {
        if (has_region_variable(type_arg_at(ty, i), depth + 1u)) { return true; }
    }
    return false;
}

void check_callback_return(const TypeRef *ty, DiagList *dl, uint32_t line, uint32_t col) {
    assert(dl != NULL);
    if (has_region_variable(ty, 0u)) {
        diag_add(dl, "R101", line, col, "callback result cannot carry a non-static region",
                 "return owned data or use a direct call to a region-parameterized function");
    }
}

bool type_is_fn(const TypeRef *ty) {
    return ty != NULL && ty->fn_sig != NULL;
}

bool type_is_extern_c_fn(const TypeRef *ty) {
    return ty != NULL && ty->fn_sig != NULL && ty->fn_sig->is_extern_c;
}

bool fn_sig_is_unsync(const FnTypeSig *sig) {
    if (sig == NULL) { return false; }
    uint32_t blk = EFF_NET | EFF_FILES | EFF_FFI | EFF_PROCESS;
    return sig->uses_cown_sync || (sig->effects & blk) != 0u;
}

typedef struct {
    uint64_t structs[(RAIN_TABLE_HARD_MAX + 63u) / 64u];
    uint64_t enums[(RAIN_TABLE_HARD_MAX + 63u) / 64u];
} FnTypeSeen;

static bool mark_fn_type(uint64_t *bits, uint32_t index) {
    assert(index < RAIN_TABLE_HARD_MAX);
    uint64_t mask = UINT64_C(1) << (index % 64u);
    bool fresh = (bits[index / 64u] & mask) == 0u;
    bits[index / 64u] |= mask;
    return fresh;
}

static bool walk_fn_type(const Program *prog, const TypeRef *ty, uint32_t depth,
                         FnTypeSeen *seen) {
    if (ty == NULL) { return false; }
    if (depth >= RAIN_AST_DEPTH_MAX || type_is_fn(ty)) { return true; }
    for (uint32_t i = 0u; i < type_arg_count(ty); i++) {
        if (walk_fn_type(prog, type_arg_at(ty, i), depth + 1u, seen)) { return true; }
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        uint32_t idx = (uint32_t)(ed - prog->enums);
        if (!mark_fn_type(seen->enums, idx)) { return false; }
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (walk_fn_type(prog, ed->variants[v].fields[f], depth + 1u, seen)) {
                    return true;
                }
            }
        }
        return false;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd == NULL) { return false; }
    uint32_t idx = (uint32_t)(sd - prog->structs);
    if (!mark_fn_type(seen->structs, idx)) { return false; }
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (walk_fn_type(prog, sd->fields[i].type_ref, depth + 1u, seen)) { return true; }
    }
    return false;
}

bool type_has_fn(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL) { return false; }
    if (depth >= RAIN_AST_DEPTH_MAX || type_is_fn(ty)) { return true; }
    if (ty->arg0 == NULL && (strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Bool") == 0 ||
        strcmp(ty->name, "Float64") == 0 || strcmp(ty->name, "Unit") == 0 ||
        strcmp(ty->name, "Bytes") == 0 || strcmp(ty->name, "ByteBuf") == 0)) {
        return false;
    }
    FnTypeSeen seen;
    uint32_t sw = (prog->struct_count + 63u) / 64u;
    uint32_t ew = (prog->enum_count + 63u) / 64u;
    if (sw > 0u) { memset(seen.structs, 0, sizeof(uint64_t) * (size_t)sw); }
    if (ew > 0u) { memset(seen.enums, 0, sizeof(uint64_t) * (size_t)ew); }
    return walk_fn_type(prog, ty, depth, &seen);
}

static bool fn_sig_eq(const FnTypeSig *a, const FnTypeSig *b, bool allow_sub_eff) {
    assert(a != NULL);
    assert(b != NULL);
    if (a->is_extern_c != b->is_extern_c) { return false; }
    if (a->param_count != b->param_count) { return false; }
    if (allow_sub_eff) {
        if ((a->effects & ~b->effects) != 0u) { return false; }
        if (fn_sig_is_unsync(a) && !fn_sig_is_unsync(b)) { return false; }
    } else if (a->effects != b->effects || a->uses_cown_sync != b->uses_cown_sync) {
        return false;
    }
    if (!type_eq(a->ret_type, b->ret_type)) { return false; }
    for (uint32_t i = 0u; i < a->param_count; i++) {
        if (a->param_modes[i] != b->param_modes[i]) { return false; }
        if (!type_eq(a->param_types[i], b->param_types[i])) { return false; }
    }
    return true;
}

bool type_eq(const TypeRef *a, const TypeRef *b) {
    if (a == NULL || b == NULL) { return false; }
    if (a->fn_sig != NULL || b->fn_sig != NULL) {
        return a->fn_sig != NULL && b->fn_sig != NULL &&
               fn_sig_eq(a->fn_sig, b->fn_sig, false);
    }
    if (strcmp(a->name, b->name) != 0) { return false; }
    uint32_t ca = type_arg_count(a);
    uint32_t cb = type_arg_count(b);
    if (ca != cb) { return false; }
    for (uint32_t i = 0u; i < ca; i++) {
        if (!type_eq(type_arg_at(a, i), type_arg_at(b, i))) { return false; }
    }
    return true;
}

bool type_assignable(const TypeRef *got, const TypeRef *want) {
    if (type_eq(got, want)) { return true; }
    if (got == NULL || want == NULL) { return false; }
    if (got->fn_sig != NULL && want->fn_sig != NULL) {
        return fn_sig_eq(got->fn_sig, want->fn_sig, true);
    }
    if (strcmp(got->name, "Slice") == 0 && strcmp(want->name, "Slice") == 0 &&
        got->arg0 != NULL && strcmp(got->arg0->name, "static") == 0) {
        return true;
    }
    if (strcmp(got->name, "WireView") == 0 && strcmp(want->name, "WireView") == 0 &&
        type_eq(got->arg0, want->arg0) && got->arg1 != NULL &&
        strcmp(got->arg1->name, "static") == 0) {
        return true;
    }
    if (strcmp(got->name, "Cown") == 0 && strcmp(want->name, "Cown") == 0 &&
        type_eq(got->arg0, want->arg0) && want->arg1 == NULL) {
        return true;
    }
    if (strcmp(got->name, "Result") == 0 && strcmp(want->name, "Result") == 0) {
        return type_assignable(got->arg0, want->arg0) && type_assignable(got->arg1, want->arg1);
    }
    if (strcmp(got->name, want->name) == 0) {
        uint32_t cg = type_arg_count(got);
        uint32_t cw = type_arg_count(want);
        if (cg > 0u && cg == cw) {
            for (uint32_t i = 0u; i < cg; i++) {
                const TypeRef *ga = type_arg_at(got, i);
                const TypeRef *wa = type_arg_at(want, i);
                bool static_reg = ga != NULL && wa != NULL && ga->arg0 == NULL &&
                                  wa->arg0 == NULL && strcmp(ga->name, "static") == 0;
                if (!type_eq(ga, wa) && !static_reg) { return false; }
            }
            return true;
        }
    }
    return false;
}

TypeRef *type_make(RainArena *arena, const char *name, TypeRef *arg0, TypeRef *arg1) {
    assert(arena != NULL);
    assert(name != NULL);
    const char *canon = name;
    if (arg0 == NULL && arg1 == NULL) {
        if (strcmp(name, "i64") == 0) { canon = "Int"; }
        else if (strcmp(name, "f64") == 0) { canon = "Float64"; }
    }
    TypeRef *ty = (TypeRef *)arena_alloc(arena, sizeof(TypeRef));
    strncpy(ty->name, canon, RAIN_IDENT_LEN_MAX - 1u);
    ty->arg0 = arg0;
    ty->arg1 = arg1;
    return ty;
}

bool type_is_linear(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (is_array_type(ty)) { return type_is_linear(prog, ty->arg0, depth + 1u); }
    if (strcmp(ty->name, "Arena") == 0 || strcmp(ty->name, "FrozenArena") == 0 ||
        strcmp(ty->name, "Pool") == 0 || strcmp(ty->name, "TcpListener") == 0 ||
        strcmp(ty->name, "TcpStream") == 0 || strcmp(ty->name, "File") == 0 ||
        strcmp(ty->name, "UdpSocket") == 0 || strcmp(ty->name, "Dir") == 0 ||
        strcmp(ty->name, "UnixListener") == 0 || strcmp(ty->name, "UnixStream") == 0) {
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
    if (ty->fn_sig != NULL) { return true; }
    if (is_array_type(ty)) { return type_is_free(prog, ty->arg0, depth + 1u); }
    if (strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Float64") == 0 ||
        strcmp(ty->name, "Bool") == 0 ||
        strcmp(ty->name, "Unit") == 0 || strcmp(ty->name, "Slice") == 0 ||
        strcmp(ty->name, "WireView") == 0 || strcmp(ty->name, "ExternPtr") == 0 ||
        is_storage_width_type(ty) ||
        strcmp(ty->name, "Handle") == 0 || strcmp(ty->name, "PoolHandle") == 0 ||
        strcmp(ty->name, "Cown") == 0 || strcmp(ty->name, "UdpPacket") == 0 ||
        strcmp(ty->name, "FileStat") == 0) {
        return true;
    }
    if (strcmp(ty->name, "Bytes") == 0 || strcmp(ty->name, "Arena") == 0 ||
        strcmp(ty->name, "FrozenArena") == 0 || strcmp(ty->name, "Pool") == 0 ||
        strcmp(ty->name, "List") == 0 || strcmp(ty->name, "Map") == 0 ||
        strcmp(ty->name, "Set") == 0 || strcmp(ty->name, "ByteBuf") == 0 ||
        strcmp(ty->name, "TcpListener") == 0 || strcmp(ty->name, "TcpStream") == 0 ||
        strcmp(ty->name, "File") == 0 || strcmp(ty->name, "UdpSocket") == 0 ||
        strcmp(ty->name, "Dir") == 0 || strcmp(ty->name, "UnixListener") == 0 ||
        strcmp(ty->name, "UnixStream") == 0) {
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
                     (sd->kind == SK_EXTERN) || (sd->wire_endian != WIRE_NONE) ||
                     (sd->kind == SK_OWNED && sd->region_param_count > 0u);
    if (!free_kind) { return false; }
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (!type_is_free(prog, sd->fields[i].type_ref, depth + 1u)) {
            return false;
        }
    }
    return true;
}

bool type_needs_drop(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (ty->fn_sig != NULL) { return false; }
    if (is_array_type(ty)) { return type_needs_drop(prog, ty->arg0, depth + 1u); }
    if (strcmp(ty->name, "Bytes") == 0 || strcmp(ty->name, "List") == 0 ||
        strcmp(ty->name, "Map") == 0 || strcmp(ty->name, "Set") == 0 ||
        strcmp(ty->name, "ByteBuf") == 0) {
        return true;
    }
    if (strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Float64") == 0 ||
        strcmp(ty->name, "Bool") == 0 ||
        strcmp(ty->name, "Unit") == 0 || strcmp(ty->name, "Slice") == 0 ||
        strcmp(ty->name, "WireView") == 0 || strcmp(ty->name, "ExternPtr") == 0 ||
        is_storage_width_type(ty) ||
        strcmp(ty->name, "Handle") == 0 || strcmp(ty->name, "PoolHandle") == 0 ||
        strcmp(ty->name, "Cown") == 0 || strcmp(ty->name, "Arena") == 0 ||
        strcmp(ty->name, "FrozenArena") == 0 || strcmp(ty->name, "Pool") == 0 ||
        strcmp(ty->name, "TcpListener") == 0 || strcmp(ty->name, "TcpStream") == 0 ||
        strcmp(ty->name, "File") == 0 || strcmp(ty->name, "UdpSocket") == 0 ||
        strcmp(ty->name, "UdpPacket") == 0 || strcmp(ty->name, "Dir") == 0 ||
        strcmp(ty->name, "UnixListener") == 0 || strcmp(ty->name, "UnixStream") == 0 ||
        strcmp(ty->name, "FileStat") == 0) {
        return false;
    }
    if (strcmp(ty->name, "Result") == 0) {
        return type_needs_drop(prog, ty->arg0, depth + 1u) ||
               type_needs_drop(prog, ty->arg1, depth + 1u);
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (type_needs_drop(prog, ed->variants[v].fields[f], depth + 1u)) {
                    return true;
                }
            }
        }
        return false;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd == NULL || sd->wire_endian != WIRE_NONE || sd->kind == SK_LINEAR ||
        sd->kind == SK_EXTERN) {
        return false;
    }
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (type_needs_drop(prog, sd->fields[i].type_ref, depth + 1u)) {
            return true;
        }
    }
    return false;
}

bool type_has_owned_container(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX || ty->fn_sig != NULL) { return false; }
    if (is_array_type(ty)) {
        return type_needs_drop(prog, ty->arg0, depth + 1u) ||
               type_has_owned_container(prog, ty->arg0, depth + 1u);
    }
    if (strcmp(ty->name, "List") == 0 || strcmp(ty->name, "Map") == 0 ||
        strcmp(ty->name, "Set") == 0 || strcmp(ty->name, "ByteBuf") == 0) {
        return true;
    }
    if (strcmp(ty->name, "Result") == 0) {
        return type_has_owned_container(prog, ty->arg0, depth + 1u) ||
               type_has_owned_container(prog, ty->arg1, depth + 1u);
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (type_has_owned_container(prog, ed->variants[v].fields[f], depth + 1u)) {
                    return true;
                }
            }
        }
        return false;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd == NULL || sd->wire_endian != WIRE_NONE) { return false; }
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (type_has_owned_container(prog, sd->fields[i].type_ref, depth + 1u)) { return true; }
    }
    return false;
}

bool type_has_ptr_view(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (is_array_type(ty)) { return type_has_ptr_view(prog, ty->arg0, depth + 1u); }
    if (strcmp(ty->name, "Slice") == 0) {
        return ty->arg0 == NULL || strcmp(ty->arg0->name, "static") != 0;
    }
    if (strcmp(ty->name, "WireView") == 0) {
        return ty->arg1 == NULL || strcmp(ty->arg1->name, "static") != 0;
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
    if (is_array_type(ty)) { return type_has_arena_handle(prog, ty->arg0, depth + 1u); }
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
    if (strcmp(ty->name, "ExternPtr") == 0) { return false; }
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

static bool match_region(const TypeRef *reg, RegionPredicate pred, void *ctx) {
    if (reg == NULL || strcmp(reg->name, "static") == 0) { return false; }
    return pred == NULL || pred(ctx, reg->name);
}

bool type_matches_region(const Program *prog, const TypeRef *ty, RegionPredicate pred,
                         void *ctx, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL) { return false; }
    if (depth >= RAIN_AST_DEPTH_MAX) { return true; }
    if (ty->fn_sig != NULL) {
        for (uint32_t i = 0u; i < ty->fn_sig->param_count; i++) {
            if (type_matches_region(prog, ty->fn_sig->param_types[i], pred, ctx, depth + 1u)) {
                return true;
            }
        }
        return type_matches_region(prog, ty->fn_sig->ret_type, pred, ctx, depth + 1u);
    }
    if (is_array_type(ty)) { return type_matches_region(prog, ty->arg0, pred, ctx, depth + 1u); }
    if (strcmp(ty->name, "Slice") == 0) { return match_region(ty->arg0, pred, ctx); }
    if ((strcmp(ty->name, "Handle") == 0 || strcmp(ty->name, "PoolHandle") == 0 ||
         strcmp(ty->name, "WireView") == 0 || strcmp(ty->name, "Cown") == 0) &&
        ty->arg1 != NULL) {
        return match_region(ty->arg1, pred, ctx) ||
               type_matches_region(prog, ty->arg0, pred, ctx, depth + 1u);
    }
    if (strcmp(ty->name, "Result") == 0) {
        return type_matches_region(prog, ty->arg0, pred, ctx, depth + 1u) ||
               type_matches_region(prog, ty->arg1, pred, ctx, depth + 1u);
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL && sd->region_param_count > 0u) {
        for (uint32_t i = 0u; i < type_arg_count(ty); i++) {
            if (match_region(type_arg_at(ty, i), pred, ctx)) { return true; }
        }
    }
    return false;
}

const char *type_find_local_region(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    if (ty->fn_sig != NULL) {
        for (uint32_t i = 0u; i < ty->fn_sig->param_count; i++) {
            const char *rp = type_find_local_region(prog, ty->fn_sig->param_types[i], depth + 1u);
            if (rp != NULL) { return rp; }
        }
        return type_find_local_region(prog, ty->fn_sig->ret_type, depth + 1u);
    }
    if (is_array_type(ty)) { return type_find_local_region(prog, ty->arg0, depth + 1u); }
    if (strcmp(ty->name, "Slice") == 0 && ty->arg0 != NULL) {
        return ty->arg0->name[0] == '@' ? ty->arg0->name : NULL;
    }
    if ((strcmp(ty->name, "Handle") == 0 || strcmp(ty->name, "PoolHandle") == 0 ||
         strcmp(ty->name, "WireView") == 0 || strcmp(ty->name, "Cown") == 0) &&
        ty->arg1 != NULL) {
        if (ty->arg1->name[0] == '@') { return ty->arg1->name; }
        return type_find_local_region(prog, ty->arg0, depth + 1u);
    }
    if (strcmp(ty->name, "Result") == 0) {
        const char *r0 = type_find_local_region(prog, ty->arg0, depth + 1u);
        return r0 != NULL ? r0 : type_find_local_region(prog, ty->arg1, depth + 1u);
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL && sd->region_param_count > 0u) {
        uint32_t ac = type_arg_count(ty);
        for (uint32_t i = 0u; i < ac; i++) {
            const TypeRef *ak = type_arg_at(ty, i);
            if (ak != NULL && ak->name[0] == '@') { return ak->name; }
        }
    }
    return NULL;
}

bool type_has_any_region(const Program *prog, const TypeRef *ty) {
    assert(prog != NULL);
    return type_matches_region(prog, ty, NULL, NULL, 0u);
}

bool type_forbidden_in_container(const Program *prog, const TypeRef *ty) {
    assert(prog != NULL);
    if (ty == NULL) { return true; }
    if (type_is_linear(prog, ty, 0u) || type_has_ptr_view(prog, ty, 0u) ||
        type_has_arena_handle(prog, ty, 0u) || type_has_any_region(prog, ty)) {
        return true;
    }
    if (is_array_type(ty)) { return type_forbidden_in_container(prog, ty->arg0); }
    const StructDef *sd = find_struct_def(prog, ty->name);
    return sd != NULL && sd->region_param_count > 0u;
}

const char *type_extract_region(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    if (is_array_type(ty)) { return type_extract_region(prog, ty->arg0, depth + 1u); }
    if (strcmp(ty->name, "Slice") == 0 && ty->arg0 != NULL) {
        if (strcmp(ty->arg0->name, "static") == 0) { return NULL; }
        return ty->arg0->name;
    }
    if ((strcmp(ty->name, "Handle") == 0 || strcmp(ty->name, "PoolHandle") == 0 ||
         strcmp(ty->name, "WireView") == 0 || strcmp(ty->name, "Cown") == 0) &&
        ty->arg1 != NULL) {
        if (strcmp(ty->arg1->name, "static") == 0) { return NULL; }
        return ty->arg1->name;
    }
    if (strcmp(ty->name, "Result") == 0) {
        const char *r0 = type_extract_region(prog, ty->arg0, depth + 1u);
        if (r0 != NULL) { return r0; }
        return type_extract_region(prog, ty->arg1, depth + 1u);
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL && sd->region_param_count > 0u) {
        const char *loc = type_find_local_region(prog, ty, depth);
        if (loc != NULL) { return loc; }
        if (ty->arg0 != NULL && strcmp(ty->arg0->name, "static") != 0) { return ty->arg0->name; }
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
    if (rmap->count >= RAIN_REGION_PARAM_MAX) {
        return false;
    }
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
    if (ty->fn_sig != NULL) {
        TypeRef *out = type_make(arena, "@fn", NULL, NULL);
        FnTypeSig *ns = (FnTypeSig *)arena_alloc(arena, sizeof(FnTypeSig));
        *ns = *ty->fn_sig;
        for (uint32_t i = 0u; i < ns->param_count; i++) {
            ns->param_types[i] = type_subst_region(arena, ty->fn_sig->param_types[i],
                                                   rmap, depth + 1u);
        }
        ns->ret_type = type_subst_region(arena, ty->fn_sig->ret_type, rmap, depth + 1u);
        out->fn_sig = ns;
        return out;
    }
    if (is_array_type(ty)) {
        TypeRef *elem = type_subst_region(arena, ty->arg0, rmap, depth + 1u);
        return type_make(arena, "__Array", elem, ty->arg1);
    }
    const char *mapped = region_map_lookup(rmap, ty->name);
    if (mapped != NULL && ty->arg0 == NULL && ty->arg1 == NULL) {
        return type_make(arena, mapped, NULL, NULL);
    }
    TypeRef *a0 = type_subst_region(arena, ty->arg0, rmap, depth + 1u);
    TypeRef *a1 = type_subst_region(arena, ty->arg1, rmap, depth + 1u);
    TypeRef *out = type_make(arena, ty->name, a0, a1);
    for (uint32_t i = 0u; i < ty->extra_arg_count; i++) {
        out->extra_args[i] = type_subst_region(arena, ty->extra_args[i], rmap, depth + 1u);
    }
    out->extra_arg_count = ty->extra_arg_count;
    return out;
}
