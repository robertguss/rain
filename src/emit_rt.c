#include "rainc.h"
#include <string.h>

typedef struct {
    char mangle[128];
    char ctype[128];
    bool drop0;
    bool drop1;
    bool can_clone;
    bool try_clone;
    char m0[128];
    char m1[128];
} ResultDropInfo;

typedef struct {
    RainArena *arena;
    char (*results)[128];
    uint32_t result_count;
    uint32_t result_cap;
    ResultDropInfo *res_drops;
    uint32_t res_drop_count;
    uint32_t res_drop_cap;
    char (*res_fwds)[128];
    uint32_t res_fwd_count;
    uint32_t res_fwd_cap;
    char (*arenas)[128];
    const TypeRef **arena_types;
    uint32_t arena_count;
    uint32_t arena_cap;
    char (*pools)[128];
    const TypeRef **pool_types;
    uint32_t pool_count;
    uint32_t pool_cap;
    char (*lists)[128];
    const TypeRef **list_types;
    uint32_t list_count;
    uint32_t list_cap;
    char (*cowns)[128];
    const TypeRef **cown_types;
    uint32_t cown_count;
    uint32_t cown_cap;
    char (*fns)[128];
    const TypeRef **fn_types;
    bool *fn_done;
    uint32_t fn_count;
    uint32_t fn_cap;
    bool *s_done;
    bool *e_done;
    bool *arr_done;
    const Program *prog;
    MapSetTable *mst;
    DiagList *dl;
    FILE *out;
} TypeCollector;

static void z_escape(const char *s, char *out, size_t cap) {
    assert(s != NULL);
    assert(out != NULL);
    size_t w = 0u;
    for (size_t i = 0u; s[i] != '\0' && w + 3u < cap; i++) {
        if (s[i] == 'Z') {
            out[w++] = 'Z';
            out[w++] = 'Z';
        } else if (s[i] == '_') {
            out[w++] = 'Z';
            out[w++] = 'u';
        } else if (s[i] == '$') {
            out[w++] = 'Z';
            out[w++] = 'd';
        } else {
            out[w++] = s[i];
        }
    }
    out[w] = '\0';
}

static bool is_runtime_rain_type(const char *name) {
    static const char *const exact[] = {
        "Scope", "ScopeTask", "CapCtx", "WhenLockCtx", "CownHeader",
        "CleanupEntry", "CleanupFn", "IsolateFrame", "Unwind", "Worker",
        "SignalChannel", "MockEntry", "MockStore", "MockOpen", "Fiber",
        "FiberContext", "FiberRegs", "FiberStack", "FiberLocals", "FiberSlot",
        "FiberQueue", "FdWait", "FdWatch", "SignalFrame", "FpState", "ForeignEntryGuard"
    };
    static const char *const pfx[] = {
        "SpawnEnv_", "CownCell_", "List_", "Map_", "MapSlot_", "Set_", "SetSlot_",
        "Arena_", "FrozenArena_", "Pool_", "PoolHandle_", "Handle_", "Cown_", "Fn_", "Arr_"
    };
    for (size_t i = 0u; i < sizeof(exact) / sizeof(exact[0]); i++) {
        if (strcmp(name, exact[i]) == 0) { return true; }
    }
    for (size_t i = 0u; i < sizeof(pfx) / sizeof(pfx[0]); i++) {
        if (strncmp(name, pfx[i], strlen(pfx[i])) == 0) { return true; }
    }
    return false;
}

void c_sym_ident(const char *name, const char *std_pfx, const char *gen_pfx,
                 char *buf, size_t cap) {
    assert(name != NULL);
    assert(buf != NULL);
    bool rt_clash = strcmp(std_pfx, "Rain_") == 0 && is_runtime_rain_type(name);
    if (!rt_clash && strchr(name, '$') == NULL && strchr(name, 'Z') == NULL) {
        snprintf(buf, cap, "%s%s", std_pfx, name);
        return;
    }
    char esc[128];
    z_escape(name, esc, sizeof(esc));
    snprintf(buf, cap, "%s%s", gen_pfx, esc);
}

void c_enum_tag_ident(const char *enum_name, const char *var_name, char buf[160]) {
    assert(enum_name != NULL);
    assert(var_name != NULL);
    assert(buf != NULL);
    char ee[96];
    char ve[64];
    z_escape(enum_name, ee, sizeof(ee));
    z_escape(var_name, ve, sizeof(ve));
    snprintf(buf, 160, "RainTagG_%s_%s", ee, ve);
}

static bool is_c_reserved_word(const char *s) {
    static const char *const kw[] = {
        "auto", "break", "case", "char", "const", "continue", "default", "do",
        "double", "else", "enum", "extern", "float", "for", "goto", "if",
        "inline", "int", "long", "register", "restrict", "return", "short",
        "signed", "sizeof", "static", "struct", "switch", "typedef", "union",
        "unsigned", "void", "volatile", "while", "bool", "true", "false",
        "errno", "stdin", "stdout", "stderr", "main", "abort", "exit", "free",
        "malloc", "calloc", "realloc", "memcpy", "memset", "memcmp", "printf", "snprintf",
        "_Alignas", "_Alignof", "_Atomic", "_Bool", "_Complex", "_Generic",
        "_Imaginary", "_Noreturn", "_Static_assert", "_Thread_local"
    };
    for (size_t i = 0u; i < sizeof(kw) / sizeof(kw[0]); i++) {
        if (strcmp(s, kw[i]) == 0) {
            return true;
        }
    }
    return false;
}

bool is_c_reserved_export_name(const char *s) {
    assert(s != NULL);
    if (s[0] == '\0' || s[0] == '_' || is_c_reserved_word(s) ||
        strncmp(s, "rain_", 5u) == 0 || strncmp(s, "Rain_", 5u) == 0 ||
        strncmp(s, "RainG_", 6u) == 0 || strncmp(s, "RainRes_", 8u) == 0 ||
        strncmp(s, "RainTag", 7u) == 0 || strncmp(s, "rk_", 3u) == 0) {
        return true;
    }
    static const char *const cxx[] = {
        "alignas", "alignof", "class", "constexpr", "consteval", "constinit",
        "co_await", "co_return", "co_yield", "decltype", "delete", "explicit",
        "friend", "mutable", "namespace", "new", "noexcept", "nullptr",
        "operator", "private", "protected", "public", "reinterpret_cast",
        "static_assert", "static_cast", "template", "this", "thread_local",
        "throw", "try", "typeid", "typename", "using", "virtual", "wchar_t"
    };
    for (size_t i = 0u; i < sizeof(cxx) / sizeof(cxx[0]); i++) {
        if (strcmp(s, cxx[i]) == 0) { return true; }
    }
    return false;
}

void c_safe_ident(const char *name, char buf[96]) {
    assert(name != NULL);
    assert(buf != NULL);
    if (name[0] == '_' || strncmp(name, "rk_", 3u) == 0 || is_c_reserved_word(name)) {
        snprintf(buf, 96, "rk_%s", name);
    } else {
        snprintf(buf, 96, "%s", name);
    }
}

static uint64_t fnv1a_bytes(uint64_t h, const char *s) {
    for (size_t i = 0u; s[i] != '\0'; i++) {
        h ^= (uint64_t)(uint8_t)s[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t fn_sig_abi_hash(const FnTypeSig *sig) {
    assert(sig != NULL);
    uint64_t h = 14695981039346656037ULL;
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%u:", sig->param_count);
    h = fnv1a_bytes(h, tmp);
    for (uint32_t i = 0u; i < sig->param_count; i++) {
        const char *m = sig->param_modes[i] == MODE_READ
                            ? "r:"
                            : (sig->param_modes[i] == MODE_INOUT ? "m:" : "t:");
        h = fnv1a_bytes(h, m);
        c_mangle_name(sig->param_types[i], tmp);
        h = fnv1a_bytes(h, tmp);
        h = fnv1a_bytes(h, ",");
    }
    h = fnv1a_bytes(h, "->");
    c_mangle_name(sig->ret_type, tmp);
    h = fnv1a_bytes(h, tmp);
    return h;
}

static void format_mangle_1(char buf[128], const char *pfx, const char *a0) {
    int n = snprintf(buf, 128, "%s_%s", pfx, a0);
    if (n < 0 || n >= 96) {
        uint64_t h = fnv1a_bytes(fnv1a_bytes(14695981039346656037ULL, pfx), ":");
        h = fnv1a_bytes(h, a0);
        snprintf(buf, 128, "%s_H%016llx", pfx, (unsigned long long)h);
    }
}

static void format_mangle_2(char buf[128], const char *pfx, const char *a0, const char *a1) {
    int n = snprintf(buf, 128, "%s_%s_%s", pfx, a0, a1);
    if (n < 0 || n >= 96) {
        uint64_t h = fnv1a_bytes(fnv1a_bytes(14695981039346656037ULL, pfx), ":");
        h = fnv1a_bytes(fnv1a_bytes(h, a0), ":");
        h = fnv1a_bytes(h, a1);
        snprintf(buf, 128, "%s_H%016llx", pfx, (unsigned long long)h);
    }
}

static const char *mangle_prefix_1(const char *name) {
    if (strcmp(name, "WireView") == 0) { return "WireView"; }
    if (strcmp(name, "ExternPtr") == 0) { return "ExternPtr"; }
    if (strcmp(name, "Arena") == 0) { return "Arena"; }
    if (strcmp(name, "FrozenArena") == 0) { return "FrozenArena"; }
    if (strcmp(name, "Pool") == 0) { return "Pool"; }
    if (strcmp(name, "PoolHandle") == 0) { return "PoolHandle"; }
    if (strcmp(name, "List") == 0) { return "List"; }
    if (strcmp(name, "Set") == 0) { return "Set"; }
    if (strcmp(name, "Handle") == 0) { return "Handle"; }
    if (strcmp(name, "Cown") == 0) { return "Cown"; }
    return NULL;
}

void c_mangle_name(const TypeRef *ty, char buf[128]) {
    assert(ty != NULL);
    assert(buf != NULL);
    if (ty->fn_sig != NULL) {
        uint64_t h = fn_sig_abi_hash(ty->fn_sig);
        snprintf(buf, 128, "%s_%016llx",
                 ty->fn_sig->is_extern_c ? "CFn" : "Fn", (unsigned long long)h);
        return;
    }
    if (is_array_type(ty)) {
        char a0[128];
        c_mangle_name(ty->arg0, a0);
        uint32_t alen = array_type_len(ty);
        if (strlen(a0) > 80u) {
            uint64_t h = fnv1a_bytes(14695981039346656037ULL, a0);
            snprintf(buf, 128, "Arr_%u_H%016llx", alen, (unsigned long long)h);
        } else {
            snprintf(buf, 128, "Arr_%u_%s", alen, a0);
        }
        return;
    }
    if (strcmp(ty->name, "Slice") == 0) { strcpy(buf, "Slice"); return; }
    const char *p1 = mangle_prefix_1(ty->name);
    if (p1 != NULL && ty->arg0 != NULL) {
        char a0[128];
        c_mangle_name(ty->arg0, a0);
        format_mangle_1(buf, p1, a0);
        return;
    }
    if ((strcmp(ty->name, "Map") == 0 || strcmp(ty->name, "Result") == 0) &&
        ty->arg0 != NULL && ty->arg1 != NULL) {
        char a0[128], a1[128];
        c_mangle_name(ty->arg0, a0);
        c_mangle_name(ty->arg1, a1);
        format_mangle_2(buf, ty->name[0] == 'M' ? "Map" : "Res", a0, a1);
        return;
    }
    if (strchr(ty->name, '$') == NULL && strchr(ty->name, '_') == NULL &&
        strchr(ty->name, 'Z') == NULL && strcmp(ty->name, "Res") != 0 &&
        strlen(ty->name) < 96u) {
        snprintf(buf, 128, "%s", ty->name);
        return;
    }
    char esc[112];
    z_escape(ty->name, esc, sizeof(esc));
    if (strlen(esc) >= 92u) {
        uint64_t h = fnv1a_bytes(14695981039346656037ULL, ty->name);
        snprintf(buf, 128, "ZUH%016llx", (unsigned long long)h);
        return;
    }
    snprintf(buf, 128, "ZU%s", esc);
}

void c_type_name(const TypeRef *ty, char buf[128]) {
    assert(ty != NULL);
    assert(buf != NULL);
    if (ty->fn_sig != NULL || is_array_type(ty)) {
        char m[128];
        c_mangle_name(ty, m);
        snprintf(buf, 128, "Rain_%s", m);
        return;
    }
    if (strcmp(ty->name, "Int") == 0) { strcpy(buf, "int64_t"); return; }
    if (strcmp(ty->name, "Float64") == 0) { strcpy(buf, "double"); return; }
    if (strcmp(ty->name, "Bool") == 0) { strcpy(buf, "bool"); return; }
    if (strcmp(ty->name, "Unit") == 0) { strcpy(buf, "int"); return; }
    if (strcmp(ty->name, "Bytes") == 0) { strcpy(buf, "Rain_Bytes"); return; }
    if (strcmp(ty->name, "Slice") == 0) { strcpy(buf, "Rain_Slice"); return; }
    if (strcmp(ty->name, "WireView") == 0) { strcpy(buf, "Rain_WireView"); return; }
    if (strcmp(ty->name, "ExternPtr") == 0) { strcpy(buf, "Rain_ExternPtr"); return; }
    if (is_storage_width_type(ty)) {
        strcpy(buf, storage_width_c_type(storage_width_by_name(ty->name)));
        return;
    }
    if ((strcmp(ty->name, "Arena") == 0 || strcmp(ty->name, "FrozenArena") == 0 ||
         strcmp(ty->name, "Pool") == 0 || strcmp(ty->name, "PoolHandle") == 0 ||
         strcmp(ty->name, "List") == 0 || strcmp(ty->name, "Set") == 0 ||
         strcmp(ty->name, "Handle") == 0 || strcmp(ty->name, "Cown") == 0) &&
        ty->arg0 != NULL) {
        char m[128];
        c_mangle_name(ty, m);
        snprintf(buf, 128, "Rain_%s", m);
        return;
    }
    if (strcmp(ty->name, "Map") == 0 && ty->arg0 != NULL && ty->arg1 != NULL) {
        char m[128];
        c_mangle_name(ty, m);
        snprintf(buf, 128, "Rain_%s", m);
        return;
    }
    if (strcmp(ty->name, "Result") == 0 && ty->arg0 != NULL && ty->arg1 != NULL) {
        char m[128];
        c_mangle_name(ty, m);
        snprintf(buf, 128, "Rain%s", m);
        return;
    }
    c_sym_ident(ty->name, "Rain_", "RainG_", buf, 128);
}

void c_fn_symbol(const Program *prog, const char *origin_mod, const char *name, char buf[160]) {
    assert(prog != NULL);
    assert(name != NULL);
    assert(buf != NULL);
    if (strcmp(name, "main") == 0 && (origin_mod == NULL || origin_mod[0] == '\0' ||
                                      strcmp(origin_mod, prog->module_name) == 0)) {
        strcpy(buf, "rain_main");
        return;
    }
    const char *mod = (origin_mod != NULL && origin_mod[0] != '\0') ? origin_mod
                                                                    : prog->module_name;
    if (strchr(name, '$') == NULL && strchr(name, 'Z') == NULL &&
        strchr(mod, '_') == NULL && strchr(mod, 'Z') == NULL) {
        if (mod[0] != '\0') {
            snprintf(buf, 160, "rain_%s_%s", mod, name);
        } else {
            snprintf(buf, 160, "rain_%s", name);
        }
        return;
    }
    char me[64];
    char ne[96];
    z_escape(mod, me, sizeof(me));
    z_escape(name, ne, sizeof(ne));
    snprintf(buf, 160, "rainG_%s_%s", me, ne);
}

static void emit_val_type_ready(TypeCollector *tc, const TypeRef *ty, uint32_t depth);

static bool tc_grow_name_type(RainArena *arena, char (**names)[128], const TypeRef ***types,
                              uint32_t count, uint32_t *cap) {
    uint32_t cn = *cap;
    uint32_t ct = *cap;
    char (*nn)[128] = (char (*)[128])arena_grow_array(
        arena, *names, count, &cn, 128u, RAIN_TABLE_HARD_MAX);
    if (nn == NULL) { return false; }
    const TypeRef **nt = (const TypeRef **)arena_grow_array(
        arena, *types, count, &ct, sizeof(const TypeRef *), RAIN_TABLE_HARD_MAX);
    if (nt == NULL) { return false; }
    assert(cn == ct);
    *names = nn;
    *types = nt;
    *cap = cn;
    return true;
}

static bool has_res_fwd(const TypeCollector *tc, const char *rname) {
    for (uint32_t i = 0u; i < tc->res_fwd_count; i++) {
        if (strcmp(tc->res_fwds[i], rname) == 0) {
            return true;
        }
    }
    return false;
}

static void emit_result_fwd(TypeCollector *tc, const TypeRef *ty) {
    if (ty == NULL || strcmp(ty->name, "Result") != 0 || ty->arg0 == NULL || ty->arg1 == NULL) {
        return;
    }
    emit_result_fwd(tc, ty->arg0);
    emit_result_fwd(tc, ty->arg1);
    char rname[128];
    c_type_name(ty, rname);
    if (has_res_fwd(tc, rname)) { return; }
    if (tc->res_fwd_count >= tc->res_fwd_cap) {
        char (*next)[128] = (char (*)[128])arena_grow_array(
            tc->arena, tc->res_fwds, tc->res_fwd_count, &tc->res_fwd_cap,
            128u, RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return; }
        tc->res_fwds = next;
    }
    strcpy(tc->res_fwds[tc->res_fwd_count++], rname);
    fprintf(tc->out, "typedef struct %s %s;\n", rname, rname);
}

static void emit_result_typedef_depth(TypeCollector *tc, const TypeRef *ty, uint32_t depth) {
    if (ty == NULL || strcmp(ty->name, "Result") != 0 || ty->arg0 == NULL || ty->arg1 == NULL) {
        return;
    }
    emit_val_type_ready(tc, ty->arg0, depth + 1u);
    emit_val_type_ready(tc, ty->arg1, depth + 1u);
    char rname[128];
    c_type_name(ty, rname);
    for (uint32_t i = 0u; i < tc->result_count; i++) {
        if (strcmp(tc->results[i], rname) == 0) {
            return;
        }
    }
    if (tc->result_count >= tc->result_cap) {
        char (*next)[128] = (char (*)[128])arena_grow_array(
            tc->arena, tc->results, tc->result_count, &tc->result_cap,
            128u, RAIN_TABLE_HARD_MAX);
        if (next == NULL) {
            diag_add(tc->dl, "R003", 1u, 1u, "too many Result instantiations", "split module");
            return;
        }
        tc->results = next;
    }
    strcpy(tc->results[tc->result_count++], rname);
    bool d0 = type_needs_drop(tc->prog, ty->arg0, 0u);
    bool d1 = type_needs_drop(tc->prog, ty->arg1, 0u);
    if (d0 || d1) {
        if (tc->res_drop_count >= tc->res_drop_cap) {
            ResultDropInfo *nd = (ResultDropInfo *)arena_grow_array(
                tc->arena, tc->res_drops, tc->res_drop_count, &tc->res_drop_cap,
                sizeof(ResultDropInfo), RAIN_TABLE_HARD_MAX);
            if (nd != NULL) { tc->res_drops = nd; }
        }
        if (tc->res_drop_count < tc->res_drop_cap) {
            ResultDropInfo *ri = &tc->res_drops[tc->res_drop_count++];
            memset(ri, 0, sizeof(*ri));
            c_mangle_name(ty, ri->mangle);
            snprintf(ri->ctype, sizeof(ri->ctype), "%s", rname);
            ri->drop0 = d0;
            ri->drop1 = d1;
            ri->try_clone = !type_is_linear(tc->prog, ty, 0u);
            ri->can_clone = ri->try_clone && !type_has_owned_container(tc->prog, ty, 0u);
            if (d0) { c_mangle_name(ty->arg0, ri->m0); }
            if (d1) { c_mangle_name(ty->arg1, ri->m1); }
        }
    }
    char a0[128];
    char a1[128];
    c_type_name(ty->arg0, a0);
    c_type_name(ty->arg1, a1);
    if (has_res_fwd(tc, rname)) {
        fprintf(tc->out, "struct %s { bool is_ok; %s ok; %s err; };\n", rname, a0, a1);
    } else {
        fprintf(tc->out, "typedef struct %s { bool is_ok; %s ok; %s err; } %s;\n",
                rname, a0, a1, rname);
    }
}

static void emit_result_typedef(TypeCollector *tc, const TypeRef *ty) {
    emit_result_typedef_depth(tc, ty, 0u);
}

static void record_arena_elem(TypeCollector *tc, const TypeRef *elem_ty) {
    assert(tc != NULL);
    assert(elem_ty != NULL);
    char m[128];
    c_mangle_name(elem_ty, m);
    for (uint32_t i = 0u; i < tc->arena_count; i++) {
        if (strcmp(tc->arenas[i], m) == 0) { return; }
    }
    if (tc->arena_count >= tc->arena_cap &&
        !tc_grow_name_type(tc->arena, &tc->arenas, &tc->arena_types,
                           tc->arena_count, &tc->arena_cap)) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many Arena element types", "split module");
        return;
    }
    snprintf(tc->arenas[tc->arena_count], sizeof(tc->arenas[0]), "%s", m);
    tc->arena_types[tc->arena_count] = elem_ty;
    tc->arena_count += 1u;
}

static void record_cown_elem(TypeCollector *tc, const TypeRef *elem_ty) {
    assert(tc != NULL);
    assert(elem_ty != NULL);
    char m[128];
    c_mangle_name(elem_ty, m);
    for (uint32_t i = 0u; i < tc->cown_count; i++) {
        if (strcmp(tc->cowns[i], m) == 0) { return; }
    }
    if (tc->cown_count >= tc->cown_cap &&
        !tc_grow_name_type(tc->arena, &tc->cowns, &tc->cown_types,
                           tc->cown_count, &tc->cown_cap)) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many Cown element types", "split module");
        return;
    }
    snprintf(tc->cowns[tc->cown_count], sizeof(tc->cowns[0]), "%s", m);
    tc->cown_types[tc->cown_count] = elem_ty;
    tc->cown_count += 1u;
}

static void record_list_elem(TypeCollector *tc, const TypeRef *elem_ty) {
    assert(tc != NULL);
    assert(elem_ty != NULL);
    char m[128];
    c_mangle_name(elem_ty, m);
    for (uint32_t i = 0u; i < tc->list_count; i++) {
        if (strcmp(tc->lists[i], m) == 0) { return; }
    }
    if (tc->list_count >= tc->list_cap &&
        !tc_grow_name_type(tc->arena, &tc->lists, &tc->list_types,
                           tc->list_count, &tc->list_cap)) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many List element types", "split module");
        return;
    }
    snprintf(tc->lists[tc->list_count], sizeof(tc->lists[0]), "%s", m);
    tc->list_types[tc->list_count] = elem_ty;
    tc->list_count += 1u;
}

static void record_pool_elem(TypeCollector *tc, const TypeRef *elem_ty) {
    assert(tc != NULL);
    assert(elem_ty != NULL);
    char m[128];
    c_mangle_name(elem_ty, m);
    for (uint32_t i = 0u; i < tc->pool_count; i++) {
        if (strcmp(tc->pools[i], m) == 0) { return; }
    }
    if (tc->pool_count >= tc->pool_cap &&
        !tc_grow_name_type(tc->arena, &tc->pools, &tc->pool_types,
                           tc->pool_count, &tc->pool_cap)) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many Pool element types", "split module");
        return;
    }
    snprintf(tc->pools[tc->pool_count], sizeof(tc->pools[0]), "%s", m);
    tc->pool_types[tc->pool_count] = elem_ty;
    tc->pool_count += 1u;
}

void c_map_mangle_suffix(const TypeRef *kt, const TypeRef *vt, char buf[128]) {
    assert(kt != NULL);
    assert(vt != NULL);
    assert(buf != NULL);
    char km[128];
    char vm[128];
    c_mangle_name(kt, km);
    c_mangle_name(vt, vm);
    snprintf(buf, 128, "%s_%s", km, vm);
}

static void record_map_kv(TypeCollector *tc, const TypeRef *kt, const TypeRef *vt) {
    assert(tc != NULL);
    assert(tc->mst != NULL);
    record_list_elem(tc, kt);
    char mn[128];
    c_map_mangle_suffix(kt, vt, mn);
    MapSetTable *mst = tc->mst;
    for (uint32_t i = 0u; i < mst->map_count; i++) {
        if (strcmp(mst->map_mangles[i], mn) == 0) { return; }
    }
    if (mst->map_count >= mst->map_cap) {
        uint32_t cm = mst->map_cap;
        uint32_t ck = mst->map_cap;
        uint32_t cv = mst->map_cap;
        char (*nm)[128] = (char (*)[128])arena_grow_array(
            tc->arena, mst->map_mangles, mst->map_count, &cm, 128u, RAIN_TABLE_HARD_MAX);
        const TypeRef **nk = nm ? (const TypeRef **)arena_grow_array(
            tc->arena, mst->map_keys, mst->map_count, &ck,
            sizeof(const TypeRef *), RAIN_TABLE_HARD_MAX) : NULL;
        const TypeRef **nv = nk ? (const TypeRef **)arena_grow_array(
            tc->arena, mst->map_vals, mst->map_count, &cv,
            sizeof(const TypeRef *), RAIN_TABLE_HARD_MAX) : NULL;
        if (nv == NULL) {
            diag_add(tc->dl, "R003", 1u, 1u, "too many Map instantiations", "split module");
            return;
        }
        assert(cm == ck);
        assert(cm == cv);
        mst->map_mangles = nm;
        mst->map_keys = nk;
        mst->map_vals = nv;
        mst->map_cap = cm;
    }
    uint32_t idx = mst->map_count++;
    snprintf(mst->map_mangles[idx], sizeof(mst->map_mangles[0]), "%s", mn);
    mst->map_keys[idx] = kt;
    mst->map_vals[idx] = vt;
}

static void record_set_key(TypeCollector *tc, const TypeRef *kt) {
    assert(tc != NULL);
    assert(tc->mst != NULL);
    char km[128];
    c_mangle_name(kt, km);
    MapSetTable *mst = tc->mst;
    for (uint32_t i = 0u; i < mst->set_count; i++) {
        if (strcmp(mst->set_mangles[i], km) == 0) { return; }
    }
    if (mst->set_count >= mst->set_cap &&
        !tc_grow_name_type(tc->arena, &mst->set_mangles, &mst->set_keys,
                           mst->set_count, &mst->set_cap)) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many Set instantiations", "split module");
        return;
    }
    uint32_t idx = mst->set_count++;
    snprintf(mst->set_mangles[idx], sizeof(mst->set_mangles[0]), "%s", km);
    mst->set_keys[idx] = kt;
}

static void record_array_type(TypeCollector *tc, const TypeRef *ty) {
    assert(tc != NULL);
    assert(tc->mst != NULL);
    char am[128];
    c_mangle_name(ty, am);
    MapSetTable *mst = tc->mst;
    for (uint32_t i = 0u; i < mst->arr_count; i++) {
        if (strcmp(mst->arr_mangles[i], am) == 0) { return; }
    }
    if (mst->arr_count >= mst->arr_cap &&
        !tc_grow_name_type(tc->arena, &mst->arr_mangles, &mst->arr_types,
                           mst->arr_count, &mst->arr_cap)) {
        diag_add(tc->dl, "R003", 1u, 1u, "too many [T; N] array types", "split module");
        return;
    }
    uint32_t idx = mst->arr_count++;
    snprintf(mst->arr_mangles[idx], sizeof(mst->arr_mangles[0]), "%s", am);
    mst->arr_types[idx] = ty;
}

static void record_fn_type(TypeCollector *tc, const TypeRef *ty) {
    assert(tc != NULL);
    if (ty == NULL || ty->fn_sig == NULL) { return; }
    char fm[128];
    c_mangle_name(ty, fm);
    for (uint32_t i = 0u; i < tc->fn_count; i++) {
        if (strcmp(tc->fns[i], fm) == 0) { return; }
    }
    if (tc->fn_count >= tc->fn_cap) {
        uint32_t cf = tc->fn_cap;
        uint32_t ct = tc->fn_cap;
        uint32_t cd = tc->fn_cap;
        char (*nf)[128] = (char (*)[128])arena_grow_array(
            tc->arena, tc->fns, tc->fn_count, &cf, 128u, RAIN_TABLE_HARD_MAX);
        const TypeRef **nt = nf ? (const TypeRef **)arena_grow_array(
            tc->arena, tc->fn_types, tc->fn_count, &ct,
            sizeof(const TypeRef *), RAIN_TABLE_HARD_MAX) : NULL;
        bool *nd = nt ? (bool *)arena_grow_array(
            tc->arena, tc->fn_done, tc->fn_count, &cd,
            sizeof(bool), RAIN_TABLE_HARD_MAX) : NULL;
        if (nd == NULL) {
            diag_add(tc->dl, "R003", 1u, 1u, "too many distinct fn(...) types", "split module");
            return;
        }
        assert(cf == ct);
        assert(cf == cd);
        tc->fns = nf;
        tc->fn_types = nt;
        tc->fn_done = nd;
        tc->fn_cap = cf;
    }
    uint32_t idx = tc->fn_count++;
    snprintf(tc->fns[idx], sizeof(tc->fns[0]), "%s", fm);
    tc->fn_types[idx] = ty;
}

static void scan_type_arenas(TypeCollector *tc, const TypeRef *ty) {
    if (ty == NULL) { return; }
    if (ty->fn_sig != NULL) {
        for (uint32_t i = 0u; i < ty->fn_sig->param_count; i++) {
            scan_type_arenas(tc, ty->fn_sig->param_types[i]);
        }
        scan_type_arenas(tc, ty->fn_sig->ret_type);
        record_fn_type(tc, ty);
        return;
    }
    if (is_array_type(ty)) {
        scan_type_arenas(tc, ty->arg0);
        record_array_type(tc, ty);
        return;
    }
    scan_type_arenas(tc, ty->arg0);
    scan_type_arenas(tc, ty->arg1);
    if ((strcmp(ty->name, "Arena") == 0 || strcmp(ty->name, "FrozenArena") == 0 ||
         strcmp(ty->name, "Handle") == 0) && ty->arg0 != NULL) {
        record_arena_elem(tc, ty->arg0);
    }
    if ((strcmp(ty->name, "Pool") == 0 || strcmp(ty->name, "PoolHandle") == 0) &&
        ty->arg0 != NULL) {
        record_pool_elem(tc, ty->arg0);
    }
    if (strcmp(ty->name, "List") == 0 && ty->arg0 != NULL) {
        record_list_elem(tc, ty->arg0);
    }
    if (strcmp(ty->name, "Map") == 0 && ty->arg0 != NULL && ty->arg1 != NULL) {
        record_map_kv(tc, ty->arg0, ty->arg1);
    }
    if (strcmp(ty->name, "Set") == 0 && ty->arg0 != NULL) {
        record_set_key(tc, ty->arg0);
    }
    if (strcmp(ty->name, "Cown") == 0 && ty->arg0 != NULL) {
        record_cown_elem(tc, ty->arg0);
    }
}

static void scan_block_types(TypeCollector *tc, Stmt *const *stmts, uint32_t count, bool emit_res);

static void scan_expr_types(TypeCollector *tc, const Expr *e, bool emit_res);

static void scan_expr_types_compound(TypeCollector *tc, const Expr *e, bool emit_res) {
    if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            scan_expr_types(tc, e->u.call.args[i].expr, emit_res);
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            scan_expr_types(tc, e->u.slit.inits[i].value, emit_res);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            scan_expr_types(tc, e->u.elit.args[i], emit_res);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            scan_expr_types(tc, e->u.array_lit.elems[i], emit_res);
        }
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            scan_block_types(tc, e->u.when_ex.arms[a].body,
                             e->u.when_ex.arms[a].body_count, emit_res);
        }
    } else if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        const ClosureData *cd = e->u.closure;
        for (uint32_t i = 0u; i < cd->param_count; i++) {
            if (emit_res) { emit_result_typedef(tc, cd->params[i].type_ref); }
            else { scan_type_arenas(tc, cd->params[i].type_ref); }
        }
        if (emit_res) { emit_result_typedef(tc, cd->resolved_ret); }
        else { scan_type_arenas(tc, cd->resolved_ret); }
        scan_block_types(tc, cd->body, cd->body_count, emit_res);
    }
}

static void scan_expr_types(TypeCollector *tc, const Expr *e, bool emit_res) {
    if (e == NULL) { return; }
    if (emit_res) { emit_result_typedef(tc, e->resolved_type); }
    else { scan_type_arenas(tc, e->resolved_type); }
    switch (e->kind) {
        case EX_INT: case EX_FLOAT: case EX_BOOL: case EX_UNIT: case EX_STR:
        case EX_TYPE_ARG: case EX_VAR: case EX_FN_REF:
            return;
        case EX_FIELD: scan_expr_types(tc, e->u.field.base, emit_res); return;
        case EX_INDEX:
            scan_expr_types(tc, e->u.index_expr.base, emit_res);
            scan_expr_types(tc, e->u.index_expr.index, emit_res);
            return;
        case EX_SUBSLICE:
            scan_expr_types(tc, e->u.subslice.base, emit_res);
            scan_expr_types(tc, e->u.subslice.start, emit_res);
            scan_expr_types(tc, e->u.subslice.end, emit_res);
            return;
        case EX_UNARY: scan_expr_types(tc, e->u.unary.operand, emit_res); return;
        case EX_BINARY:
            scan_expr_types(tc, e->u.binary.lhs, emit_res);
            scan_expr_types(tc, e->u.binary.rhs, emit_res);
            return;
        case EX_TRY: case EX_OK: case EX_ERR:
            scan_expr_types(tc, e->u.wrap.inner, emit_res);
            return;
        case EX_ARRAY_REPEAT:
            scan_expr_types(tc, e->u.array_repeat.value, emit_res);
            scan_expr_types(tc, e->u.array_repeat.count_expr, emit_res);
            return;
        case EX_ISOLATE:
            scan_block_types(tc, e->u.isolate_ex.body, e->u.isolate_ex.body_count, emit_res);
            return;
        case EX_IF: case EX_MATCH:
            if (e->u.branch_stmt != NULL) {
                Stmt *bs = e->u.branch_stmt;
                scan_block_types(tc, &bs, 1u, emit_res);
            }
            return;
        case EX_CALL: case EX_STRUCT_LIT: case EX_ENUM_LIT:
        case EX_ARRAY_LIT: case EX_WHEN: case EX_CLOSURE:
            scan_expr_types_compound(tc, e, emit_res);
            return;
    }
}

static void scan_stmt_types(TypeCollector *tc, const Stmt *st, bool emit_res) {
    switch (st->kind) {
        case ST_LET:
            if (emit_res) { emit_result_typedef(tc, st->u.let_st.inferred_type); }
            else { scan_type_arenas(tc, st->u.let_st.inferred_type); }
            scan_expr_types(tc, st->u.let_st.init, emit_res);
            return;
        case ST_UNPACK: scan_expr_types(tc, st->u.unpack_st.init, emit_res); return;
        case ST_ASSIGN:
            scan_expr_types(tc, st->u.assign_st.lhs, emit_res);
            scan_expr_types(tc, st->u.assign_st.value, emit_res);
            return;
        case ST_DISCARD: scan_expr_types(tc, st->u.discard_st.value, emit_res); return;
        case ST_RETURN: scan_expr_types(tc, st->u.ret_st.value, emit_res); return;
        case ST_CALL: scan_expr_types(tc, st->u.call_st.call_expr, emit_res); return;
        case ST_YIELD: scan_expr_types(tc, st->u.yield_st.value, emit_res); return;
        case ST_BREAK: case ST_CONTINUE: case ST_DEFER: case ST_RETRY: return;
        case ST_IF:
            scan_expr_types(tc, st->u.if_st.cond, emit_res);
            scan_block_types(tc, st->u.if_st.then_stmts, st->u.if_st.then_count, emit_res);
            scan_block_types(tc, st->u.if_st.else_stmts, st->u.if_st.else_count, emit_res);
            return;
        case ST_WHILE:
            scan_expr_types(tc, st->u.while_st.cond, emit_res);
            scan_block_types(tc, st->u.while_st.body, st->u.while_st.body_count, emit_res);
            return;
        case ST_FOR_RANGE:
            scan_expr_types(tc, st->u.for_range_st.start, emit_res);
            scan_expr_types(tc, st->u.for_range_st.end, emit_res);
            scan_block_types(tc, st->u.for_range_st.body, st->u.for_range_st.body_count, emit_res);
            return;
        case ST_FOR_EACH:
            scan_expr_types(tc, st->u.for_each_st.iter, emit_res);
            scan_block_types(tc, st->u.for_each_st.body, st->u.for_each_st.body_count, emit_res);
            return;
        case ST_MATCH:
            scan_expr_types(tc, st->u.match_st.scrutinee, emit_res);
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                scan_block_types(tc, st->u.match_st.arms[a].body,
                                 st->u.match_st.arms[a].body_count, emit_res);
            }
            return;
        case ST_WITH:
            scan_expr_types(tc, st->u.with_st.init, emit_res);
            scan_block_types(tc, st->u.with_st.body, st->u.with_st.body_count, emit_res);
            return;
        case ST_WITH_COWN:
            scan_expr_types(tc, st->u.with_cown_st.init, emit_res);
            if (!emit_res) { scan_type_arenas(tc, st->u.with_cown_st.cown_type); }
            scan_block_types(tc, st->u.with_cown_st.body, st->u.with_cown_st.body_count, emit_res);
            return;
        case ST_WHEN:
            for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
                scan_block_types(tc, st->u.when_st.arms[a].body,
                                 st->u.when_st.arms[a].body_count, emit_res);
            }
            return;
        case ST_SCOPE:
            scan_block_types(tc, st->u.scope_st.body, st->u.scope_st.body_count, emit_res);
            return;
        case ST_SPAWN:
            scan_block_types(tc, st->u.spawn_st->body, st->u.spawn_st->body_count, emit_res);
            return;
        case ST_HANDLE:
            scan_block_types(tc, st->u.handle_st.body, st->u.handle_st.body_count, emit_res);
            return;
    }
}

static void scan_block_types(TypeCollector *tc, Stmt *const *stmts, uint32_t count, bool emit_res) {
    for (uint32_t i = 0u; i < count; i++) {
        scan_stmt_types(tc, stmts[i], emit_res);
    }
}

static void seed_builtin_results(TypeCollector *tc) {
    assert(tc != NULL);
    static const char *const k_builtin_res[] = {
        "RainRes_Int_Int", "RainRes_u64_Int", "RainRes_Float64_Int", "RainRes_f32_Int",
        "RainRes_Unit_Int", "RainRes_Slice_Int", "RainRes_Bytes_Int", "RainRes_Bool_Int",
        "RainRes_ByteBuf_Int", "RainRes_TcpListener_Int", "RainRes_TcpStream_Int",
        "RainRes_File_Int", "RainRes_UdpSocket_Int", "RainRes_UdpPacket_Int",
        "RainRes_Dir_Int", "RainRes_UnixListener_Int", "RainRes_UnixStream_Int",
        "RainRes_FileStat_Int", "RainRes_List_Bytes_Int",
    };
    const uint32_t n = (uint32_t)(sizeof(k_builtin_res) / sizeof(k_builtin_res[0]));
    while (tc->result_cap < n) {
        tc->results = (char (*)[128])arena_grow_array(
            tc->arena, tc->results, tc->result_count, &tc->result_cap, 128u, RAIN_TABLE_HARD_MAX);
        assert(tc->results != NULL);
    }
    while (tc->res_fwd_cap < n) {
        tc->res_fwds = (char (*)[128])arena_grow_array(
            tc->arena, tc->res_fwds, tc->res_fwd_count, &tc->res_fwd_cap,
            128u, RAIN_TABLE_HARD_MAX);
        assert(tc->res_fwds != NULL);
    }
    assert(tc->result_cap >= n);
    assert(tc->res_fwd_cap >= n);
    for (uint32_t i = 0u; i < n; i++) {
        strcpy(tc->results[tc->result_count++], k_builtin_res[i]);
        strcpy(tc->res_fwds[tc->res_fwd_count++], k_builtin_res[i]);
    }
}

static void emit_clone_struct(FILE *o, const Program *prog, const StructDef *sd,
                              const char *mn, const char *ct, bool emit_infallible) {
    fprintf(o, "static inline bool rain_clone_try_%s(const %s *s, %s *o) {\n", mn, ct, ct);
    fprintf(o, "    *o = *s;\n");
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        if (!type_needs_drop(prog, sd->fields[f].type_ref, 0u)) { continue; }
        char fn[96];
        c_safe_ident(sd->fields[f].name, fn);
        fprintf(o, "    rain_mem_set(&o->%s, 0, sizeof(o->%s));\n", fn, fn);
    }
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        if (!type_needs_drop(prog, sd->fields[f].type_ref, 0u)) { continue; }
        char fm[128];
        char fn[96];
        c_mangle_name(sd->fields[f].type_ref, fm);
        c_safe_ident(sd->fields[f].name, fn);
        fprintf(o, "    if (!rain_clone_try_%s(&s->%s, &o->%s)) {\n"
                   "        rain_drop_%s(o); return false;\n    }\n",
                fm, fn, fn, mn);
    }
    fprintf(o, "    return true;\n}\n");
    if (!emit_infallible) { return; }
    fprintf(o, "static inline %s rain_clone_%s(const %s *s) {\n", ct, mn, ct);
    fprintf(o, "    %s o = *s;\n", ct);
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        if (!type_needs_drop(prog, sd->fields[f].type_ref, 0u)) { continue; }
        char fm[128];
        char fn[96];
        c_mangle_name(sd->fields[f].type_ref, fm);
        c_safe_ident(sd->fields[f].name, fn);
        fprintf(o, "    o.%s = rain_clone_%s(&s->%s);\n", fn, fm, fn);
    }
    fprintf(o, "    return o;\n}\n");
}

static void emit_drop_clone_struct(FILE *o, const Program *prog, const StructDef *sd) {
    TypeRef st = {"", NULL, NULL, {NULL}, 0u, NULL};
    strncpy(st.name, sd->name, RAIN_IDENT_LEN_MAX - 1u);
    char mn[128];
    char ct[128];
    c_mangle_name(&st, mn);
    c_type_name(&st, ct);
    fprintf(o, "static inline void rain_drop_%s(%s *p) {\n", mn, ct);
    for (uint32_t f = sd->field_count; f > 0u; f--) {
        const FieldDef *fd = &sd->fields[f - 1u];
        if (!type_needs_drop(prog, fd->type_ref, 0u)) { continue; }
        char fm[128];
        char fn[96];
        c_mangle_name(fd->type_ref, fm);
        c_safe_ident(fd->name, fn);
        fprintf(o, "    rain_drop_%s(&p->%s);\n", fm, fn);
    }
    fprintf(o, "    rain_mem_set(p, 0, sizeof(*p));\n}\n");
    if (!type_is_linear(prog, &st, 0u)) {
        emit_clone_struct(o, prog, sd, mn, ct, !type_has_owned_container(prog, &st, 0u));
    }
    fprintf(o, "static inline void rain_cu_drop_%s(void *p) { rain_drop_%s((%s *)p); }\n",
            mn, mn, ct);
}

static void emit_clone_enum(FILE *o, const Program *prog, const EnumDef *ed,
                            const char *mn, const char *ct, bool emit_infallible) {
    fprintf(o, "static inline bool rain_clone_try_%s(const %s *s, %s *o) {\n", mn, ct, ct);
    fprintf(o, "    *o = *s;\n    switch (s->tag) {\n");
    for (uint32_t v = 0u; v < ed->variant_count; v++) {
        char vt[160];
        char vn[96];
        c_enum_tag_ident(ed->name, ed->variants[v].name, vt);
        c_safe_ident(ed->variants[v].name, vn);
        fprintf(o, "        case %s: {\n", vt);
        for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
            if (type_needs_drop(prog, ed->variants[v].fields[f], 0u)) {
                fprintf(o, "            rain_mem_set(&o->u.%s._%u, 0, sizeof(o->u.%s._%u));\n",
                        vn, f, vn, f);
            }
        }
        for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
            if (!type_needs_drop(prog, ed->variants[v].fields[f], 0u)) { continue; }
            char fm[128];
            c_mangle_name(ed->variants[v].fields[f], fm);
            fprintf(o, "            if (!rain_clone_try_%s(&s->u.%s._%u, &o->u.%s._%u))"
                       " { rain_drop_%s(o); return false; }\n", fm, vn, f, vn, f, mn);
        }
        fprintf(o, "            break;\n        }\n");
    }
    fprintf(o, "        default: break;\n    }\n    return true;\n}\n");
    if (!emit_infallible) { return; }
    fprintf(o, "static inline %s rain_clone_%s(const %s *s) {\n", ct, mn, ct);
    fprintf(o, "    %s o = *s;\n    switch (s->tag) {\n", ct);
    for (uint32_t v = 0u; v < ed->variant_count; v++) {
        char vt[160];
        char vn[96];
        c_enum_tag_ident(ed->name, ed->variants[v].name, vt);
        c_safe_ident(ed->variants[v].name, vn);
        fprintf(o, "        case %s:", vt);
        for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
            if (!type_needs_drop(prog, ed->variants[v].fields[f], 0u)) { continue; }
            char fm[128];
            c_mangle_name(ed->variants[v].fields[f], fm);
            fprintf(o, " o.u.%s._%u = rain_clone_%s(&s->u.%s._%u);", vn, f, fm, vn, f);
        }
        fprintf(o, " break;\n");
    }
    fprintf(o, "        default: break;\n    }\n    return o;\n}\n");
}

static void emit_drop_clone_enum(FILE *o, const Program *prog, const EnumDef *ed) {
    TypeRef et = {"", NULL, NULL, {NULL}, 0u, NULL};
    strncpy(et.name, ed->name, RAIN_IDENT_LEN_MAX - 1u);
    char mn[128];
    char ct[128];
    c_mangle_name(&et, mn);
    c_type_name(&et, ct);
    fprintf(o, "static inline void rain_drop_%s(%s *p) {\n    switch (p->tag) {\n", mn, ct);
    for (uint32_t v = 0u; v < ed->variant_count; v++) {
        char vt[160];
        char vn[96];
        c_enum_tag_ident(ed->name, ed->variants[v].name, vt);
        c_safe_ident(ed->variants[v].name, vn);
        fprintf(o, "        case %s:", vt);
        for (uint32_t f = ed->variants[v].field_count; f > 0u; f--) {
            uint32_t fi = f - 1u;
            if (!type_needs_drop(prog, ed->variants[v].fields[fi], 0u)) { continue; }
            char fm[128];
            c_mangle_name(ed->variants[v].fields[fi], fm);
            fprintf(o, " rain_drop_%s(&p->u.%s._%u);", fm, vn, fi);
        }
        fprintf(o, " break;\n");
    }
    fprintf(o, "        default: break;\n    }\n    rain_mem_set(p, 0, sizeof(*p));\n}\n");
    if (!type_is_linear(prog, &et, 0u)) {
        emit_clone_enum(o, prog, ed, mn, ct, !type_has_owned_container(prog, &et, 0u));
    }
    fprintf(o, "static inline void rain_cu_drop_%s(void *p) { rain_drop_%s((%s *)p); }\n",
            mn, mn, ct);
}

static void emit_drop_clone_result(FILE *o, const ResultDropInfo *ri) {
    fprintf(o, "static inline void rain_drop_%s(%s *p) {\n", ri->mangle, ri->ctype);
    if (ri->drop0) { fprintf(o, "    if (p->is_ok) rain_drop_%s(&p->ok);\n", ri->m0); }
    if (ri->drop1) { fprintf(o, "    if (!p->is_ok) rain_drop_%s(&p->err);\n", ri->m1); }
    fprintf(o, "    rain_mem_set(p, 0, sizeof(*p));\n}\n");
    if (ri->try_clone) {
        fprintf(o, "static inline bool rain_clone_try_%s(const %s *s, %s *o) {\n",
                ri->mangle, ri->ctype, ri->ctype);
        fprintf(o, "    *o = *s;\n");
        if (ri->drop0) {
            fprintf(o, "    if (s->is_ok) return rain_clone_try_%s(&s->ok, &o->ok);\n", ri->m0);
        }
        if (ri->drop1) {
            fprintf(o, "    if (!s->is_ok) return rain_clone_try_%s(&s->err, &o->err);\n", ri->m1);
        }
        fprintf(o, "    return true;\n}\n");
    }
    if (ri->can_clone) {
        fprintf(o, "static inline %s rain_clone_%s(const %s *s) {\n",
                ri->ctype, ri->mangle, ri->ctype);
        fprintf(o, "    %s o = *s;\n", ri->ctype);
        if (ri->drop0) { fprintf(o, "    if (s->is_ok) o.ok = rain_clone_%s(&s->ok);\n", ri->m0); }
        if (ri->drop1) {
            fprintf(o, "    if (!s->is_ok) o.err = rain_clone_%s(&s->err);\n", ri->m1);
        }
        fprintf(o, "    return o;\n}\n");
    }
    fprintf(o, "static inline void rain_cu_drop_%s(void *p) { rain_drop_%s((%s *)p); }\n",
            ri->mangle, ri->mangle, ri->ctype);
}

static void emit_container_drop_fwds(FILE *o, const TypeCollector *tc) {
    for (uint32_t i = 0u; i < tc->list_count; i++) {
        const char *tn = tc->lists[i];
        if (strcmp(tn, "Bytes") == 0) { continue; }
        fprintf(o, "static inline void rain_drop_List_%s(Rain_List_%s *p);\n", tn, tn);
        fprintf(o, "static inline void rain_cu_drop_List_%s(void *p);\n", tn);
        if (!type_is_linear(tc->prog, tc->list_types[i], 0u)) {
            fprintf(o, "static inline bool rain_clone_try_List_%s("
                       "const Rain_List_%s *s, Rain_List_%s *o);\n", tn, tn, tn);
        }
    }
    for (uint32_t i = 0u; i < tc->mst->map_count; i++) {
        const char *mn = tc->mst->map_mangles[i];
        fprintf(o, "static inline void rain_drop_Map_%s(Rain_Map_%s *p);\n", mn, mn);
        fprintf(o, "static inline void rain_cu_drop_Map_%s(void *p);\n", mn);
        if (!type_is_linear(tc->prog, tc->mst->map_keys[i], 0u) &&
            !type_is_linear(tc->prog, tc->mst->map_vals[i], 0u)) {
            fprintf(o, "static inline bool rain_clone_try_Map_%s("
                       "const Rain_Map_%s *s, Rain_Map_%s *o);\n", mn, mn, mn);
        }
    }
    for (uint32_t i = 0u; i < tc->mst->set_count; i++) {
        const char *kn = tc->mst->set_mangles[i];
        fprintf(o, "static inline void rain_drop_Set_%s(Rain_Set_%s *p);\n", kn, kn);
        fprintf(o, "static inline void rain_cu_drop_Set_%s(void *p);\n", kn);
        if (!type_is_linear(tc->prog, tc->mst->set_keys[i], 0u)) {
            fprintf(o, "static inline bool rain_clone_try_Set_%s("
                       "const Rain_Set_%s *s, Rain_Set_%s *o);\n", kn, kn, kn);
        }
    }
    for (uint32_t i = 0u; i < tc->mst->arr_count; i++) {
        const TypeRef *aty = tc->mst->arr_types[i];
        if (!type_needs_drop(tc->prog, aty->arg0, 0u)) { continue; }
        const char *am = tc->mst->arr_mangles[i];
        fprintf(o, "static inline void rain_drop_%s(Rain_%s *p);\n", am, am);
        fprintf(o, "static inline void rain_cu_drop_%s(void *p);\n", am);
        if (!type_is_linear(tc->prog, aty->arg0, 0u)) {
            fprintf(o, "static inline bool rain_clone_try_%s(const Rain_%s *s, Rain_%s *o);\n",
                    am, am, am);
        }
    }
}

static void emit_array_drop_bodies(FILE *o, const Program *prog, const TypeCollector *tc) {
    for (uint32_t i = 0u; i < tc->mst->arr_count; i++) {
        const TypeRef *aty = tc->mst->arr_types[i];
        if (!type_needs_drop(prog, aty->arg0, 0u)) { continue; }
        const char *am = tc->mst->arr_mangles[i];
        char em[128];
        c_mangle_name(aty->arg0, em);
        uint32_t alen = array_type_len(aty);
        fprintf(o, "static inline void rain_drop_%s(Rain_%s *p) {\n"
                   "    for (uint32_t i = %uu; i > 0u; i--) rain_drop_%s(&p->data[i - 1u]);\n"
                   "    rain_mem_set(p, 0, sizeof(*p));\n}\n", am, am, alen, em);
        fprintf(o, "static inline void rain_cu_drop_%s(void *p) {\n"
                   "    rain_drop_%s((Rain_%s *)p);\n}\n", am, am, am);
        if (!type_is_linear(prog, aty->arg0, 0u)) {
            fprintf(o, "static inline bool rain_clone_try_%s(const Rain_%s *s, Rain_%s *o) {\n"
                       "    rain_mem_set(o, 0, sizeof(*o));\n"
                       "    for (uint32_t i = 0u; i < %uu; i++) {\n"
                       "        if (!rain_clone_try_%s(&s->data[i], &o->data[i])) {\n"
                       "            for (uint32_t j = i; j > 0u; j--) "
                       "rain_drop_%s(&o->data[j - 1u]);\n"
                       "            rain_mem_set(o, 0, sizeof(*o));\n"
                       "            return false;\n        }\n    }\n"
                       "    return true;\n}\n",
                    am, am, am, alen, em, em);
        }
    }
}

static void emit_all_drop_and_clone_ops(FILE *o, const Program *prog, const TypeCollector *tc) {
    emit_container_drop_fwds(o, tc);
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        if (prog->structs[i].type_param_count > 0u) { continue; }
        TypeRef st = {"", NULL, NULL, {NULL}, 0u, NULL};
        strncpy(st.name, prog->structs[i].name, RAIN_IDENT_LEN_MAX - 1u);
        if (!type_needs_drop(prog, &st, 0u)) { continue; }
        char mn[128];
        char ct[128];
        c_mangle_name(&st, mn);
        c_type_name(&st, ct);
        fprintf(o, "static inline void rain_drop_%s(%s *p);\n", mn, ct);
        if (!type_is_linear(prog, &st, 0u)) {
            fprintf(o, "static inline bool rain_clone_try_%s(const %s *s, %s *o);\n", mn, ct, ct);
            if (!type_has_owned_container(prog, &st, 0u)) {
                fprintf(o, "static inline %s rain_clone_%s(const %s *s);\n", ct, mn, ct);
            }
        }
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        if (prog->enums[i].type_param_count > 0u) { continue; }
        TypeRef et = {"", NULL, NULL, {NULL}, 0u, NULL};
        strncpy(et.name, prog->enums[i].name, RAIN_IDENT_LEN_MAX - 1u);
        if (!type_needs_drop(prog, &et, 0u)) { continue; }
        char mn[128];
        char ct[128];
        c_mangle_name(&et, mn);
        c_type_name(&et, ct);
        fprintf(o, "static inline void rain_drop_%s(%s *p);\n", mn, ct);
        if (!type_is_linear(prog, &et, 0u)) {
            fprintf(o, "static inline bool rain_clone_try_%s(const %s *s, %s *o);\n", mn, ct, ct);
            if (!type_has_owned_container(prog, &et, 0u)) {
                fprintf(o, "static inline %s rain_clone_%s(const %s *s);\n", ct, mn, ct);
            }
        }
    }
    for (uint32_t i = 0u; i < tc->res_drop_count; i++) {
        const ResultDropInfo *ri = &tc->res_drops[i];
        fprintf(o, "static inline void rain_drop_%s(%s *p);\n", ri->mangle, ri->ctype);
        if (ri->try_clone) {
            fprintf(o, "static inline bool rain_clone_try_%s(const %s *s, %s *o);\n",
                    ri->mangle, ri->ctype, ri->ctype);
        }
        if (ri->can_clone) {
            fprintf(o, "static inline %s rain_clone_%s(const %s *s);\n",
                    ri->ctype, ri->mangle, ri->ctype);
        }
    }
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        if (prog->structs[i].type_param_count > 0u) { continue; }
        TypeRef st = {"", NULL, NULL, {NULL}, 0u, NULL};
        strncpy(st.name, prog->structs[i].name, RAIN_IDENT_LEN_MAX - 1u);
        if (type_needs_drop(prog, &st, 0u)) {
            emit_drop_clone_struct(o, prog, &prog->structs[i]);
        }
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        if (prog->enums[i].type_param_count > 0u) { continue; }
        TypeRef et = {"", NULL, NULL, {NULL}, 0u, NULL};
        strncpy(et.name, prog->enums[i].name, RAIN_IDENT_LEN_MAX - 1u);
        if (type_needs_drop(prog, &et, 0u)) {
            emit_drop_clone_enum(o, prog, &prog->enums[i]);
        }
    }
    for (uint32_t i = 0u; i < tc->res_drop_count; i++) {
        emit_drop_clone_result(o, &tc->res_drops[i]);
    }
    emit_array_drop_bodies(o, prog, tc);
}

static void emit_arena_mut_ops_for(FILE *o, const char *tn, const char *ct,
                                   bool drop, bool can_clone) {
    if (!drop || can_clone) {
        fprintf(o, "static inline RainRes_%s_Int rain_arena_get_%s("
                   "const Rain_Arena_%s *a, Rain_Handle_%s h) {\n", tn, tn, tn, tn);
        fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] ||"
                   " a->gens[h.index] != h.gen)\n");
        fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
        if (drop) {
            fprintf(o, "    %s out; if (!rain_clone_try_%s(&a->items[h.index], &out))\n"
                       "        return (RainRes_%s_Int){ .is_ok = false, .err = 2 };\n"
                       "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n",
                    ct, tn, tn, tn);
        } else {
            fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true,"
                       " .ok = a->items[h.index] };\n}\n", tn);
        }
    }
    fprintf(o, "static inline RainRes_Unit_Int rain_arena_set_%s("
               "Rain_Arena_%s *a, Rain_Handle_%s h, %s v) {\n", tn, tn, tn, ct);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen) {\n");
    if (drop) { fprintf(o, "        rain_drop_%s(&v);\n", tn); }
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n    }\n");
    if (drop) { fprintf(o, "    rain_drop_%s(&a->items[h.index]);\n", tn); }
    fprintf(o, "    a->items[h.index] = v;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_arena_remove_%s("
               "Rain_Arena_%s *a, Rain_Handle_%s h) {\n", tn, tn, tn);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    if (drop) { fprintf(o, "    rain_drop_%s(&a->items[h.index]);\n", tn); }
    fprintf(o, "    a->alive[h.index] = false; a->gens[h.index] += 1u; a->alive_count -= 1u;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline Rain_FrozenArena_%s rain_freeze_%s("
               "Rain_Arena_%s *a) {\n", tn, tn, tn);
    fprintf(o, "    Rain_FrozenArena_%s f = *a;\n", tn);
    fprintf(o, "    a->items = NULL; a->gens = NULL; a->alive = NULL;\n");
    fprintf(o, "    a->len = 0u; a->alive_count = 0u; a->cap = 0u; return f;\n}\n");
    fprintf(o, "static inline int rain_frozen_free_%s(Rain_FrozenArena_%s a) {\n", tn, tn);
    if (drop) {
        fprintf(o, "    if (a.items && a.alive) { for (uint32_t i = 0u; i < a.len; i++)"
                   " if (a.alive[i]) rain_drop_%s(&a.items[i]); }\n", tn);
    }
    fprintf(o, "    if (a.items) rain_alloc_dec();\n");
    fprintf(o, "    rain_rt_free(a.items); rain_rt_free(a.gens); rain_rt_free(a.alive);"
               " return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_frozen_len_%s("
               "const Rain_FrozenArena_%s *a) {\n", tn, tn);
    fprintf(o, "    return (int64_t)a->alive_count;\n}\n");
}

static void emit_arena_ops_for(FILE *o, const Program *prog, const char *tn,
                               const TypeRef *elem_ty) {
    char ct[128];
    c_type_name(elem_ty, ct);
    bool drop = type_needs_drop(prog, elem_ty, 0u);
    fprintf(o, "\nstatic inline RainRes_Arena_%s_Int rain_arena_new_%s(int64_t cap) {\n", tn, tn);
    fprintf(o, "    if (cap <= 0 || cap > 65536)\n");
    fprintf(o, "        return (RainRes_Arena_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"arena_new\"))\n");
    fprintf(o, "        return (RainRes_Arena_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    Rain_Arena_%s a; rain_mem_set(&a, 0, sizeof(a)); a.cap = (uint32_t)cap;\n", tn);
    fprintf(o, "    a.items = (%s *)rain_rt_calloc(a.cap, sizeof(%s));\n", ct, ct);
    fprintf(o, "    a.gens = (uint32_t *)rain_rt_calloc(a.cap, sizeof(uint32_t));\n");
    fprintf(o, "    a.alive = (bool *)rain_rt_calloc(a.cap, sizeof(bool));\n");
    fprintf(o, "    if (!a.items || !a.gens || !a.alive) {\n");
    fprintf(o, "        rain_rt_free(a.items); rain_rt_free(a.gens); rain_rt_free(a.alive);\n");
    fprintf(o, "        return (RainRes_Arena_%s_Int){ .is_ok = false, .err = 2 };\n    }\n", tn);
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_Arena_%s_Int){ .is_ok = true, .ok = a };\n}\n", tn);
    fprintf(o, "static inline int rain_arena_free_%s(Rain_Arena_%s a) {\n", tn, tn);
    if (drop) {
        fprintf(o, "    if (a.items && a.alive) { for (uint32_t i = 0u; i < a.len; i++)"
                   " if (a.alive[i]) rain_drop_%s(&a.items[i]); }\n", tn);
    }
    fprintf(o, "    if (a.items) rain_alloc_dec();\n");
    fprintf(o, "    rain_rt_free(a.items); rain_rt_free(a.gens); rain_rt_free(a.alive);"
               " return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_arena_len_%s(const Rain_Arena_%s *a) {\n", tn, tn);
    fprintf(o, "    return (int64_t)a->alive_count;\n}\n");
    fprintf(o, "static inline RainRes_Handle_%s_Int rain_arena_push_%s("
               "Rain_Arena_%s *a, %s v) {\n", tn, tn, tn, ct);
    fprintf(o, "    uint32_t slot = a->cap;\n");
    fprintf(o, "    if (a->alive_count < a->len) {\n");
    fprintf(o, "        for (uint32_t i = 0u; i < a->len; i++)"
               " { if (!a->alive[i]) { slot = i; break; } }\n");
    fprintf(o, "    } else if (a->len < a->cap) { slot = a->len++; }\n");
    fprintf(o, "    if (slot >= a->cap) {\n");
    if (drop) { fprintf(o, "        rain_drop_%s(&v);\n", tn); }
    fprintf(o, "        return (RainRes_Handle_%s_Int){ .is_ok = false, .err = 2 };\n    }\n", tn);
    fprintf(o, "    if (a->gens[slot] == 0u) a->gens[slot] = 1u;\n");
    fprintf(o, "    a->items[slot] = v; a->alive[slot] = true; a->alive_count += 1u;\n");
    fprintf(o, "    return (RainRes_Handle_%s_Int){ .is_ok = true,\n", tn);
    fprintf(o, "        .ok = { .index = slot, .gen = a->gens[slot] } };\n}\n");
    bool can_clone = drop && !type_has_owned_container(prog, elem_ty, 0u);
    emit_arena_mut_ops_for(o, tn, ct, drop, can_clone);
}

static void emit_pool_mut_ops_for(FILE *o, const char *tn, const char *ct,
                                  bool drop, bool can_clone) {
    if (!drop || can_clone) {
        fprintf(o, "static inline RainRes_%s_Int rain_pool_get_%s("
                   "const Rain_Pool_%s *a, Rain_PoolHandle_%s h) {\n", tn, tn, tn, tn);
        fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] ||"
                   " a->gens[h.index] != h.gen)\n");
        fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
        if (drop) {
            fprintf(o, "    %s out; if (!rain_clone_try_%s(&a->items[h.index], &out))\n"
                       "        return (RainRes_%s_Int){ .is_ok = false, .err = 2 };\n"
                       "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n",
                    ct, tn, tn, tn);
        } else {
            fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true,"
                       " .ok = a->items[h.index] };\n}\n", tn);
        }
    }
    fprintf(o, "static inline RainRes_Unit_Int rain_pool_set_%s("
               "Rain_Pool_%s *a, Rain_PoolHandle_%s h, %s v) {\n", tn, tn, tn, ct);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen) {\n");
    if (drop) { fprintf(o, "        rain_drop_%s(&v);\n", tn); }
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n    }\n");
    if (drop) { fprintf(o, "    rain_drop_%s(&a->items[h.index]);\n", tn); }
    fprintf(o, "    a->items[h.index] = v;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_pool_remove_%s("
               "Rain_Pool_%s *a, Rain_PoolHandle_%s h) {\n", tn, tn, tn);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    if (drop) { fprintf(o, "    rain_drop_%s(&a->items[h.index]);\n", tn); }
    fprintf(o, "    a->alive[h.index] = false; a->gens[h.index] += 1u; a->alive_count -= 1u;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
}

static void emit_pool_ops_for(FILE *o, const Program *prog, const char *tn,
                              const TypeRef *elem_ty) {
    char ct[128];
    c_type_name(elem_ty, ct);
    bool drop = type_needs_drop(prog, elem_ty, 0u);
    fprintf(o, "\nstatic inline RainRes_Pool_%s_Int rain_pool_new_%s(int64_t cap) {\n", tn, tn);
    fprintf(o, "    if (cap <= 0 || cap > 65536)\n");
    fprintf(o, "        return (RainRes_Pool_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"pool_new\"))\n");
    fprintf(o, "        return (RainRes_Pool_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    Rain_Pool_%s a; rain_mem_set(&a, 0, sizeof(a)); a.cap = (uint32_t)cap;\n", tn);
    fprintf(o, "    a.items = (%s *)rain_rt_calloc(a.cap, sizeof(%s));\n", ct, ct);
    fprintf(o, "    a.gens = (uint32_t *)rain_rt_calloc(a.cap, sizeof(uint32_t));\n");
    fprintf(o, "    a.alive = (bool *)rain_rt_calloc(a.cap, sizeof(bool));\n");
    fprintf(o, "    if (!a.items || !a.gens || !a.alive) {\n");
    fprintf(o, "        rain_rt_free(a.items); rain_rt_free(a.gens); rain_rt_free(a.alive);\n");
    fprintf(o, "        return (RainRes_Pool_%s_Int){ .is_ok = false, .err = 2 };\n    }\n", tn);
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_Pool_%s_Int){ .is_ok = true, .ok = a };\n}\n", tn);
    fprintf(o, "static inline int rain_pool_free_%s(Rain_Pool_%s a) {\n", tn, tn);
    if (drop) {
        fprintf(o, "    if (a.items && a.alive) { for (uint32_t i = 0u; i < a.len; i++)"
                   " if (a.alive[i]) rain_drop_%s(&a.items[i]); }\n", tn);
    }
    fprintf(o, "    if (a.items) rain_alloc_dec();\n");
    fprintf(o, "    rain_rt_free(a.items); rain_rt_free(a.gens); rain_rt_free(a.alive);"
               " return 0;\n}\n");
    fprintf(o, "static inline int64_t rain_pool_len_%s(const Rain_Pool_%s *a) {\n", tn, tn);
    fprintf(o, "    return (int64_t)a->alive_count;\n}\n");
    fprintf(o, "static inline RainRes_PoolHandle_%s_Int rain_pool_push_%s("
               "Rain_Pool_%s *a, %s v) {\n", tn, tn, tn, ct);
    fprintf(o, "    uint32_t slot = a->cap;\n");
    fprintf(o, "    if (a->alive_count < a->len) {\n");
    fprintf(o, "        for (uint32_t i = 0u; i < a->len; i++)"
               " { if (!a->alive[i]) { slot = i; break; } }\n");
    fprintf(o, "    } else if (a->len < a->cap) { slot = a->len++; }\n");
    fprintf(o, "    if (slot >= a->cap) {\n");
    if (drop) { fprintf(o, "        rain_drop_%s(&v);\n", tn); }
    fprintf(o, "        return (RainRes_PoolHandle_%s_Int){ .is_ok = false, .err = 2 };\n"
               "    }\n", tn);
    fprintf(o, "    if (a->gens[slot] == 0u) a->gens[slot] = 1u;\n");
    fprintf(o, "    a->items[slot] = v; a->alive[slot] = true; a->alive_count += 1u;\n");
    fprintf(o, "    return (RainRes_PoolHandle_%s_Int){ .is_ok = true,\n", tn);
    fprintf(o, "        .ok = { .index = slot, .gen = a->gens[slot] } };\n}\n");
    bool can_clone = drop && !type_has_owned_container(prog, elem_ty, 0u);
    emit_pool_mut_ops_for(o, tn, ct, drop, can_clone);
}

static void emit_list_access_ops(FILE *o, const char *tn, const char *ct,
                                 bool drop, bool can_clone) {
    fprintf(o, "static inline RainRes_Unit_Int rain_list_swap_%s("
               "Rain_List_%s *xs, int64_t i, int64_t j) {\n", tn, tn);
    fprintf(o, "    if ((uint64_t)i >= xs->len || (uint64_t)j >= xs->len)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    %s tmp = xs->items[i]; xs->items[i] = xs->items[j]; xs->items[j] = tmp;\n", ct);
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_list_swap_u_%s("
               "Rain_List_%s *xs, int64_t i, int64_t j) {\n", tn, tn);
    fprintf(o, "    %s tmp = xs->items[i]; xs->items[i] = xs->items[j]; xs->items[j] = tmp;\n", ct);
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline void rain_list_cswap_u_%s("
               "Rain_List_%s *xs, int64_t i, int64_t j, bool cond) {\n", tn, tn);
    fprintf(o, "    %s a = xs->items[i]; %s b = xs->items[j];\n", ct, ct);
    fprintf(o, "    xs->items[i] = cond ? b : a; xs->items[j] = cond ? a : b;\n}\n");
    if (!drop || can_clone) {
        fprintf(o, "static inline RainRes_%s_Int rain_list_get_%s("
                   "const Rain_List_%s *xs, int64_t i) {\n", tn, tn, tn);
        fprintf(o, "    if (i < 0 || (uint64_t)i >= (uint64_t)xs->len)\n");
        fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
        if (drop) {
            fprintf(o, "    %s out; if (!rain_clone_try_%s(&xs->items[i], &out))\n"
                       "        return (RainRes_%s_Int){ .is_ok = false, .err = 2 };\n"
                       "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n",
                    ct, tn, tn, tn);
        } else {
            fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = xs->items[i] };\n}\n",
                    tn);
        }
    }
    fprintf(o, "static inline RainRes_Unit_Int rain_list_set_%s("
               "Rain_List_%s *xs, int64_t i, %s v) {\n", tn, tn, ct);
    fprintf(o, "    if (i < 0 || (uint64_t)i >= (uint64_t)xs->len) {\n");
    if (drop) { fprintf(o, "        rain_drop_%s(&v);\n", tn); }
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n    }\n");
    if (drop) { fprintf(o, "    rain_drop_%s(&xs->items[i]);\n", tn); }
    fprintf(o, "    xs->items[i] = v;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_%s_Int rain_list_pop_%s(Rain_List_%s *xs) {\n", tn, tn, tn);
    fprintf(o, "    if (xs->len == 0u)\n");
    fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    xs->len -= 1u;\n");
    fprintf(o, "    %s out = xs->items[xs->len];\n", ct);
    if (drop) { fprintf(o, "    rain_mem_set(&xs->items[xs->len], 0, sizeof(out));\n"); }
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n", tn);
}

static void emit_list_clone_for(FILE *o, const char *tn, const char *ct, bool drop) {
    fprintf(o, "static inline bool rain_clone_try_List_%s("
               "const Rain_List_%s *s, Rain_List_%s *o) {\n"
               "    uint32_t cap = s->len > 0u ? s->len : (s->cap > 0u ? s->cap : 4u);\n"
               "    RainRes_List_%s_Int r = rain_list_new_%s((int64_t)cap);\n"
               "    if (!r.is_ok) { rain_mem_set(o, 0, sizeof(*o)); return false; }\n",
            tn, tn, tn, tn, tn);
    if (drop) {
        fprintf(o, "    for (uint32_t i = 0u; i < s->len; i++) {\n"
                   "        if (!rain_clone_try_%s(&s->items[i], &r.ok.items[i])) {\n"
                   "            r.ok.len = i; rain_drop_List_%s(&r.ok);\n"
                   "            rain_mem_set(o, 0, sizeof(*o)); return false;\n        }\n    }\n",
                tn, tn);
    } else {
        fprintf(o, "    if (s->len > 0u) rain_mem_copy(r.ok.items, s->items,"
                   " (size_t)s->len * sizeof(%s));\n", ct);
    }
    fprintf(o, "    r.ok.len = s->len; *o = r.ok; return true;\n}\n");
}

static void emit_list_ops_for(FILE *o, const Program *prog, const char *tn,
                              const TypeRef *elem_ty) {
    assert(o != NULL);
    assert(prog != NULL);
    assert(tn != NULL);
    assert(elem_ty != NULL);
    if (strcmp(tn, "Bytes") == 0) { return; }
    char ct[128];
    c_type_name(elem_ty, ct);
    bool drop = type_needs_drop(prog, elem_ty, 0u);
    fprintf(o, "\nstatic inline RainRes_List_%s_Int rain_list_new_%s(int64_t cap) {\n", tn, tn);
    fprintf(o, "    if (cap <= 0 || cap > (int64_t)RAIN_LIST_MAX)\n");
    fprintf(o, "        return (RainRes_List_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    if ((uint64_t)cap > SIZE_MAX / sizeof(%s) ||\n", ct);
    fprintf(o, "        rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"list_new\"))\n");
    fprintf(o, "        return (RainRes_List_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    %s *p = (%s *)rain_rt_malloc((size_t)cap * sizeof(%s));\n", ct, ct, ct);
    fprintf(o, "    if (!p) return (RainRes_List_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_List_%s_Int){ .is_ok = true,\n", tn);
    fprintf(o, "        .ok = { .items = p, .len = 0u, .cap = (uint32_t)cap } };\n}\n");
    fprintf(o, "static inline int rain_list_free_%s(Rain_List_%s xs) {\n", tn, tn);
    if (drop) {
        fprintf(o, "    if (xs.items) { for (uint32_t i = 0u; i < xs.len; i++)"
                   " rain_drop_%s(&xs.items[i]); }\n", tn);
    }
    fprintf(o, "    if (xs.items) rain_alloc_dec();\n");
    fprintf(o, "    rain_rt_free(xs.items); return 0;\n}\n");
    fprintf(o, "static inline void rain_drop_List_%s(Rain_List_%s *p) {\n"
               "    (void)rain_list_free_%s(*p); rain_mem_set(p, 0, sizeof(*p));\n}\n", tn, tn, tn);
    fprintf(o, "static inline void rain_cu_drop_List_%s(void *p) {\n"
               "    rain_drop_List_%s((Rain_List_%s *)p);\n}\n", tn, tn, tn);
    if (!type_is_linear(prog, elem_ty, 0u)) {
        emit_list_clone_for(o, tn, ct, drop);
    }
    fprintf(o, "static inline int64_t rain_list_len_%s(const Rain_List_%s *xs) {\n", tn, tn);
    fprintf(o, "    return (int64_t)xs->len;\n}\n");
    fprintf(o, "static inline int64_t rain_list_cap_%s(const Rain_List_%s *xs) {\n", tn, tn);
    fprintf(o, "    return (int64_t)xs->cap;\n}\n");
    fprintf(o, "static inline int rain_list_clear_%s(Rain_List_%s *xs) {\n", tn, tn);
    if (drop) {
        fprintf(o, "    for (uint32_t i = 0u; i < xs->len; i++) rain_drop_%s(&xs->items[i]);\n",
                tn);
    }
    fprintf(o, "    xs->len = 0u; return 0;\n}\n");
    fprintf(o, "static __attribute__((unused, noinline)) bool rain_list_grow_%s(Rain_List_%s *xs)"
               " {\n", tn, tn);
    fprintf(o, "    uint64_t nc = xs->cap == 0u ? 8ull : (uint64_t)xs->cap * 2ull;\n");
    fprintf(o, "    if (nc > (uint64_t)RAIN_LIST_MAX) nc = (uint64_t)RAIN_LIST_MAX;\n");
    fprintf(o, "    if ((uint64_t)xs->len >= nc || nc > SIZE_MAX / sizeof(%s) ||\n", ct);
    fprintf(o, "        rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"list_grow\")) return false;\n");
    fprintf(o, "    bool was_null = (xs->items == NULL);\n");
    fprintf(o, "    %s *np = (%s *)rain_rt_realloc(xs->items, (size_t)nc * sizeof(%s));\n",
            ct, ct, ct);
    fprintf(o, "    if (!np) return false;\n");
    fprintf(o, "    if (was_null) rain_alloc_inc();\n");
    fprintf(o, "    xs->items = np; xs->cap = (uint32_t)nc; return true;\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_list_push_%s(Rain_List_%s *xs, %s v) {\n",
            tn, tn, ct);
    fprintf(o, "    if (xs->len >= xs->cap && !rain_list_grow_%s(xs)) {\n", tn);
    if (drop) { fprintf(o, "        rain_drop_%s(&v);\n", tn); }
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    uint32_t idx = xs->len++; xs->items[idx] = v;\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)idx };\n}\n");
    bool can_clone = drop && !type_has_owned_container(prog, elem_ty, 0u);
    emit_list_access_ops(o, tn, ct, drop, can_clone);
}

static void emit_cown_runtime(FILE *o, const TypeCollector *tc) {
    for (uint32_t i = 0u; i < tc->cown_count; i++) {
        const char *tn = tc->cowns[i];
        char ct[128];
        c_type_name(tc->cown_types[i], ct);
        fprintf(o, "struct Rain_CownCell_%s { Rain_CownHeader hdr; %s val; };\n", tn, ct);
        fprintf(o, "static inline %s rain_cown_read_%s(Rain_Cown_%s c) {\n", ct, tn, tn);
        fprintf(o, "    rain_sim_sched_yield(); rain_cown_lock_one(&c->hdr); %s v = c->val;\n", ct);
        fprintf(o, "    rain_cown_unlock_one(&c->hdr.mu); return v;\n}\n");
    }
}

static void emit_container_fwds(FILE *o, TypeCollector *tc) {
    for (uint32_t i = 0u; i < tc->list_count; i++) {
        const char *tn = tc->lists[i];
        if (strcmp(tn, "Bytes") == 0) { continue; }
        fprintf(o, "typedef struct Rain_List_%s Rain_List_%s;\n", tn, tn);
    }
    for (uint32_t i = 0u; i < tc->mst->map_count; i++) {
        const char *mn = tc->mst->map_mangles[i];
        fprintf(o, "typedef struct Rain_MapEntry_%s Rain_MapEntry_%s;\n", mn, mn);
        fprintf(o, "typedef struct { uint8_t *ctrl; uint32_t *idx;"
                   " Rain_MapEntry_%s *entries; RainSwissMeta *meta; uint32_t len;"
                   " uint32_t cap; uint32_t ecap; uint32_t used; uint64_t seed;"
                   " } Rain_Map_%s;\n", mn, mn);
    }
    for (uint32_t i = 0u; i < tc->mst->set_count; i++) {
        const char *kn = tc->mst->set_mangles[i];
        fprintf(o, "typedef struct Rain_SetEntry_%s Rain_SetEntry_%s;\n", kn, kn);
        fprintf(o, "typedef struct { uint8_t *ctrl; uint32_t *idx;"
                   " Rain_SetEntry_%s *entries; RainSwissMeta *meta; uint32_t len;"
                   " uint32_t cap; uint32_t ecap; uint32_t used; uint64_t seed;"
                   " } Rain_Set_%s;\n", kn, kn);
    }
}

static void emit_list_typedefs(FILE *o, TypeCollector *tc) {
    for (uint32_t i = 0u; i < tc->list_count; i++) {
        const char *tn = tc->lists[i];
        if (strcmp(tn, "Bytes") == 0) { continue; }
        char ct[128];
        emit_result_fwd(tc, tc->list_types[i]);
        c_type_name(tc->list_types[i], ct);
        fprintf(o, "struct Rain_List_%s { %s *items; uint32_t len; uint32_t cap; };\n",
                tn, ct);
    }
}

static void emit_list_and_sys_results(FILE *o, TypeCollector *tc) {
    (void)o;
    TypeRef ti = {"Int", NULL, NULL, {NULL}, 0u, NULL};
    for (uint32_t i = 0u; i < tc->list_count; i++) {
        TypeRef et = *tc->list_types[i];
        TypeRef lt = {"List", &et, NULL, {NULL}, 0u, NULL};
        TypeRef rl = {"Result", &lt, &ti, {NULL}, 0u, NULL};
        TypeRef re = {"Result", &et, &ti, {NULL}, 0u, NULL};
        emit_result_typedef(tc, &rl);
        emit_result_typedef(tc, &re);
    }
    for (uint32_t i = 0u; i < tc->mst->map_count; i++) {
        TypeRef kt = *tc->mst->map_keys[i];
        TypeRef vt = *tc->mst->map_vals[i];
        TypeRef mt = {"Map", &kt, &vt, {NULL}, 0u, NULL};
        TypeRef rm = {"Result", &mt, &ti, {NULL}, 0u, NULL};
        TypeRef rv = {"Result", &vt, &ti, {NULL}, 0u, NULL};
        emit_result_typedef(tc, &rm);
        emit_result_typedef(tc, &rv);
    }
    for (uint32_t i = 0u; i < tc->mst->set_count; i++) {
        TypeRef kt = *tc->mst->set_keys[i];
        TypeRef st = {"Set", &kt, NULL, {NULL}, 0u, NULL};
        TypeRef rs = {"Result", &st, &ti, {NULL}, 0u, NULL};
        emit_result_typedef(tc, &rs);
    }
}

static void emit_slab_result_typedefs(TypeCollector *tc) {
    TypeRef ti = {"Int", NULL, NULL, {NULL}, 0u, NULL};
    for (uint32_t i = 0u; i < tc->arena_count; i++) {
        TypeRef et = *tc->arena_types[i];
        TypeRef at = {"Arena", &et, NULL, {NULL}, 0u, NULL};
        TypeRef ht = {"Handle", &et, NULL, {NULL}, 0u, NULL};
        TypeRef ra = {"Result", &at, &ti, {NULL}, 0u, NULL};
        TypeRef rh = {"Result", &ht, &ti, {NULL}, 0u, NULL};
        TypeRef re = {"Result", &et, &ti, {NULL}, 0u, NULL};
        emit_result_typedef(tc, &ra);
        emit_result_typedef(tc, &rh);
        emit_result_typedef(tc, &re);
    }
    for (uint32_t i = 0u; i < tc->pool_count; i++) {
        TypeRef et = *tc->pool_types[i];
        TypeRef pt = {"Pool", &et, NULL, {NULL}, 0u, NULL};
        TypeRef ht = {"PoolHandle", &et, NULL, {NULL}, 0u, NULL};
        TypeRef rp = {"Result", &pt, &ti, {NULL}, 0u, NULL};
        TypeRef rh = {"Result", &ht, &ti, {NULL}, 0u, NULL};
        TypeRef re = {"Result", &et, &ti, {NULL}, 0u, NULL};
        emit_result_typedef(tc, &rp);
        emit_result_typedef(tc, &rh);
        emit_result_typedef(tc, &re);
    }
}

static void emit_enum_body(FILE *o, const EnumDef *ed) {
    char ec[128];
    char etc[128];
    c_sym_ident(ed->name, "Rain_", "RainG_", ec, sizeof(ec));
    c_sym_ident(ed->name, "RainTag_", "RainTagG_", etc, sizeof(etc));
    fprintf(o, "struct %s {\n    %s tag;\n    union {\n", ec, etc);
    for (uint32_t v = 0u; v < ed->variant_count; v++) {
        if (ed->variants[v].field_count == 0u) { continue; }
        char vn[96];
        c_safe_ident(ed->variants[v].name, vn);
        fprintf(o, "        struct {");
        for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
            char fct[128];
            c_type_name(ed->variants[v].fields[f], fct);
            fprintf(o, " %s _%u;", fct, f);
        }
        fprintf(o, " } %s;\n", vn);
    }
    fprintf(o, "        int _unit;\n    } u;\n};\n\n");
}

static void emit_fn_type_typedef(FILE *o, TypeCollector *tc, uint32_t idx, uint32_t depth);
static void emit_val_type_ready(TypeCollector *tc, const TypeRef *ty, uint32_t depth);

static void emit_struct_type_ready(TypeCollector *tc, const StructDef *sd,
                                   uint32_t idx, uint32_t depth) {
    if (tc->s_done[idx]) { return; }
    tc->s_done[idx] = true;
    if (sd->kind == SK_EXTERN && sd->field_count == 0u) { return; }
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        emit_val_type_ready(tc, sd->fields[f].type_ref, depth + 1u);
    }
    char sc[128];
    c_sym_ident(sd->name, "Rain_", "RainG_", sc, sizeof(sc));
    fprintf(tc->out, "struct %s {\n", sc);
    if (sd->field_count == 0u) { fprintf(tc->out, "    uint8_t _empty;\n"); }
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        char fct[128], fn[96];
        c_type_name(sd->fields[f].type_ref, fct);
        c_safe_ident(sd->fields[f].name, fn);
        fprintf(tc->out, "    %s %s;\n", fct, fn);
    }
    fprintf(tc->out, "};\n\n");
}

static void emit_val_type_ready(TypeCollector *tc, const TypeRef *ty, uint32_t depth) {
    if (ty == NULL || tc->prog == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (ty->fn_sig != NULL) {
        char fm[128];
        c_mangle_name(ty, fm);
        for (uint32_t i = 0u; i < tc->fn_count; i++) {
            if (strcmp(tc->fns[i], fm) == 0) {
                emit_fn_type_typedef(tc->out, tc, i, depth + 1u);
                return;
            }
        }
        return;
    }
    if (is_array_type(ty)) {
        char am[128];
        c_mangle_name(ty, am);
        for (uint32_t i = 0u; i < tc->mst->arr_count; i++) {
            if (strcmp(tc->mst->arr_mangles[i], am) == 0) {
                if (tc->arr_done[i]) { return; }
                tc->arr_done[i] = true;
                emit_val_type_ready(tc, ty->arg0, depth + 1u);
                char ect[128];
                c_type_name(ty->arg0, ect);
                fprintf(tc->out, "struct Rain_%s { %s data[%uu]; };\n",
                        am, ect, array_type_len(ty));
                return;
            }
        }
        return;
    }
    if (strcmp(ty->name, "Result") == 0) {
        emit_result_typedef_depth(tc, ty, depth);
        return;
    }
    for (uint32_t i = 0u; i < tc->prog->struct_count; i++) {
        const StructDef *sd = &tc->prog->structs[i];
        if (strcmp(sd->name, ty->name) == 0) {
            emit_struct_type_ready(tc, sd, i, depth);
            return;
        }
    }
    for (uint32_t i = 0u; i < tc->prog->enum_count; i++) {
        const EnumDef *ed = &tc->prog->enums[i];
        if (strcmp(ed->name, ty->name) == 0) {
            if (tc->e_done[i]) { return; }
            tc->e_done[i] = true;
            for (uint32_t v = 0u; v < ed->variant_count; v++) {
                for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                    emit_val_type_ready(tc, ed->variants[v].fields[f], depth + 1u);
                }
            }
            emit_enum_body(tc->out, ed);
            return;
        }
    }
}

static void emit_slab_container_typedefs(FILE *o, TypeCollector *tc) {
    emit_container_fwds(o, tc);
    for (uint32_t i = 0u; i < tc->arena_count; i++) {
        const char *tn = tc->arenas[i];
        char ct[128];
        emit_result_fwd(tc, tc->arena_types[i]);
        c_type_name(tc->arena_types[i], ct);
        fprintf(o, "typedef struct { uint32_t index; uint32_t gen; } Rain_Handle_%s;\n", tn);
        fprintf(o, "typedef struct { %s *items; uint32_t *gens; bool *alive;"
                   " uint32_t len; uint32_t alive_count; uint32_t cap; } Rain_Arena_%s;\n",
                ct, tn);
        fprintf(o, "typedef Rain_Arena_%s Rain_FrozenArena_%s;\n", tn, tn);
    }
    for (uint32_t i = 0u; i < tc->pool_count; i++) {
        const char *tn = tc->pools[i];
        char ct[128];
        emit_result_fwd(tc, tc->pool_types[i]);
        c_type_name(tc->pool_types[i], ct);
        fprintf(o, "typedef struct { uint32_t index; uint32_t gen; } Rain_PoolHandle_%s;\n", tn);
        fprintf(o, "typedef struct { %s *items; uint32_t *gens; bool *alive;"
                   " uint32_t len; uint32_t alive_count; uint32_t cap; } Rain_Pool_%s;\n",
                ct, tn);
    }
    emit_list_typedefs(o, tc);
}

static void emit_dep_fn_type(FILE *o, TypeCollector *tc, const TypeRef *dep, uint32_t depth) {
    if (dep == NULL || dep->fn_sig == NULL) { return; }
    char pm[128];
    c_mangle_name(dep, pm);
    for (uint32_t k = 0u; k < tc->fn_count; k++) {
        if (strcmp(tc->fns[k], pm) == 0) {
            emit_fn_type_typedef(o, tc, k, depth + 1u);
        }
    }
}

static void emit_fn_type_typedef(FILE *o, TypeCollector *tc, uint32_t idx, uint32_t depth) {
    if (tc->fn_done[idx] || depth >= 16u) { return; }
    tc->fn_done[idx] = true;
    const TypeRef *ty = tc->fn_types[idx];
    assert(ty != NULL);
    assert(ty->fn_sig != NULL);
    const FnTypeSig *sig = ty->fn_sig;
    for (uint32_t p = 0u; p < sig->param_count; p++) {
        emit_dep_fn_type(o, tc, sig->param_types[p], depth);
        if (!sig->is_extern_c) { emit_result_fwd(tc, sig->param_types[p]); }
    }
    emit_dep_fn_type(o, tc, sig->ret_type, depth);
    if (!sig->is_extern_c) { emit_result_fwd(tc, sig->ret_type); }
    char rct[128];
    if (sig->is_extern_c && strcmp(sig->ret_type->name, "Unit") == 0) {
        strcpy(rct, "void");
    } else {
        c_type_name(sig->ret_type, rct);
    }
    if (sig->is_extern_c) {
        fprintf(o, "typedef %s (*Rain_%s)(", rct, tc->fns[idx]);
        if (sig->param_count == 0u) {
            fprintf(o, "void");
        } else {
            for (uint32_t p = 0u; p < sig->param_count; p++) {
                const char *sep = p == 0u ? "" : ", ";
                char pct[128];
                c_type_name(sig->param_types[p], pct);
                if (sig->param_modes[p] == MODE_READ) { fprintf(o, "%sconst %s *", sep, pct); }
                else if (sig->param_modes[p] == MODE_INOUT) { fprintf(o, "%s%s *", sep, pct); }
                else { fprintf(o, "%s%s", sep, pct); }
            }
        }
        fprintf(o, ");\n");
        return;
    }
    fprintf(o, "struct Rain_%s { %s (*fn)(void *_ctx", tc->fns[idx], rct);
    for (uint32_t p = 0u; p < sig->param_count; p++) {
        char pct[128];
        c_type_name(sig->param_types[p], pct);
        if (sig->param_modes[p] == MODE_READ) { fprintf(o, ", const %s *", pct); }
        else if (sig->param_modes[p] == MODE_INOUT) { fprintf(o, ", %s *", pct); }
        else { fprintf(o, ", %s", pct); }
    }
    fprintf(o, "); void *ctx; };\n");
}

static void emit_all_user_and_result_types(FILE *o, const Program *prog, TypeCollector *tc) {
    for (uint32_t i = 0u; i < tc->fn_count; i++) {
        emit_fn_type_typedef(o, tc, i, 0u);
    }
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        if (prog->structs[i].type_param_count > 0u) { continue; }
        TypeRef st = {"", NULL, NULL, {NULL}, 0u, NULL};
        strncpy(st.name, prog->structs[i].name, RAIN_IDENT_LEN_MAX - 1u);
        emit_val_type_ready(tc, &st, 0u);
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        if (prog->enums[i].type_param_count > 0u) { continue; }
        TypeRef et = {"", NULL, NULL, {NULL}, 0u, NULL};
        strncpy(et.name, prog->enums[i].name, RAIN_IDENT_LEN_MAX - 1u);
        emit_val_type_ready(tc, &et, 0u);
    }
    for (uint32_t i = 0u; i < tc->mst->arr_count; i++) {
        emit_val_type_ready(tc, tc->mst->arr_types[i], 0u);
    }
    TypeRef ti = {"Int", NULL, NULL, {NULL}, 0u, NULL};
    emit_list_and_sys_results(o, tc);
    emit_slab_result_typedefs(tc);
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        if (prog->structs[i].wire_endian != WIRE_NONE &&
            prog->structs[i].type_param_count == 0u) {
            TypeRef wt = {"", NULL, NULL, {NULL}, 0u, NULL};
            strncpy(wt.name, prog->structs[i].name, RAIN_IDENT_LEN_MAX - 1u);
            TypeRef rw = {"Result", &wt, &ti, {NULL}, 0u, NULL};
            TypeRef wv = {"WireView", &wt, NULL, {NULL}, 0u, NULL};
            TypeRef rwv = {"Result", &wv, &ti, {NULL}, 0u, NULL};
            emit_result_typedef(tc, &rw);
            emit_result_typedef(tc, &rwv);
        }
    }
    for (uint32_t i = 0u; i < prog->const_count; i++) {
        scan_type_arenas(tc, prog->consts[i].type_ref);
        scan_expr_types(tc, prog->consts[i].init, false);
    }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (prog->fns[i].type_param_count > 0u) { continue; }
        emit_result_typedef(tc, prog->fns[i].ret_type);
        for (uint32_t p = 0u; p < prog->fns[i].param_count; p++) {
            emit_result_typedef(tc, prog->fns[i].params[p].type_ref);
        }
        scan_block_types(tc, prog->fns[i].body, prog->fns[i].body_count, true);
    }
    for (uint32_t t = 0u; t < prog->test_count; t++) {
        scan_block_types(tc, prog->tests[t].body, prog->tests[t].body_count, true);
    }
    if (tc->cown_count > 0u) {
        for (uint32_t i = 0u; i < tc->cown_count; i++) {
            emit_val_type_ready(tc, tc->cown_types[i], 0u);
        }
        emit_cown_runtime(o, tc);
    }
    for (uint32_t i = 0u; i < tc->fn_count; i++) {
        emit_fn_type_typedef(o, tc, i, 0u);
        const FnTypeSig *sig = tc->fn_types[i]->fn_sig;
        for (uint32_t p = 0u; p < sig->param_count; p++) {
            emit_result_typedef(tc, sig->param_types[p]);
        }
        emit_result_typedef(tc, sig->ret_type);
    }
}

static void emit_user_fwd_and_collect(FILE *o, const Program *prog, TypeCollector *tc) {
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        if (prog->structs[i].type_param_count > 0u) { continue; }
        char sc[128];
        c_sym_ident(prog->structs[i].name, "Rain_", "RainG_", sc, sizeof(sc));
        fprintf(o, "typedef struct %s %s;\n", sc, sc);
        for (uint32_t f = 0u; f < prog->structs[i].field_count; f++) {
            scan_type_arenas(tc, prog->structs[i].fields[f].type_ref);
        }
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        if (ed->type_param_count > 0u) { continue; }
        char ec[128];
        char etc[128];
        c_sym_ident(ed->name, "Rain_", "RainG_", ec, sizeof(ec));
        c_sym_ident(ed->name, "RainTag_", "RainTagG_", etc, sizeof(etc));
        fprintf(o, "typedef enum {");
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            char vt[160];
            c_enum_tag_ident(ed->name, ed->variants[v].name, vt);
            fprintf(o, "%s %s = %u", v == 0u ? "" : ",", vt, v);
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                scan_type_arenas(tc, ed->variants[v].fields[f]);
            }
        }
        fprintf(o, " } %s;\ntypedef struct %s %s;\n", etc, ec, ec);
    }
    for (uint32_t i = 0u; i < prog->const_count; i++) {
        scan_type_arenas(tc, prog->consts[i].type_ref);
        scan_expr_types(tc, prog->consts[i].init, false);
    }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (prog->fns[i].type_param_count > 0u) { continue; }
        scan_type_arenas(tc, prog->fns[i].ret_type);
        for (uint32_t p = 0u; p < prog->fns[i].param_count; p++) {
            scan_type_arenas(tc, prog->fns[i].params[p].type_ref);
        }
        scan_block_types(tc, prog->fns[i].body, prog->fns[i].body_count, false);
    }
    for (uint32_t t = 0u; t < prog->test_count; t++) {
        scan_block_types(tc, prog->tests[t].body, prog->tests[t].body_count, false);
    }
    for (uint32_t i = 0u; i < tc->cown_count; i++) {
        const char *tn = tc->cowns[i];
        fprintf(o, "typedef struct Rain_CownCell_%s Rain_CownCell_%s;\n", tn, tn);
        fprintf(o, "typedef Rain_CownCell_%s *Rain_Cown_%s;\n", tn, tn);
    }
    if (tc->mst->arr_count > 0u) {
        tc->arr_done = (bool *)arena_alloc(tc->arena, sizeof(bool) * (size_t)tc->mst->arr_count);
        memset(tc->arr_done, 0, sizeof(bool) * (size_t)tc->mst->arr_count);
        for (uint32_t i = 0u; i < tc->mst->arr_count; i++) {
            const char *am = tc->mst->arr_mangles[i];
            fprintf(o, "typedef struct Rain_%s Rain_%s;\n", am, am);
        }
    }
    for (uint32_t i = 0u; i < tc->fn_count; i++) {
        if (tc->fn_types[i]->fn_sig->is_extern_c) {
            emit_fn_type_typedef(o, tc, i, 0u);
        } else {
            fprintf(o, "typedef struct Rain_%s Rain_%s;\n", tc->fns[i], tc->fns[i]);
        }
    }
}

static uint32_t wire_field_bytes(const Program *prog, const TypeRef *ft) {
    uint32_t sz = 0u;
    (void)wire_type_byte_size(prog, ft, 0u, &sz);
    return sz;
}

static void emit_wire_enc_field_val(FILE *o, const Program *prog, const TypeRef *ft,
                                    bool is_be, const char *dst_expr, const char *val_expr,
                                    uint32_t depth) {
    const char *es = is_be ? "be" : "le";
    StorageWidth sw = wire_field_storage_width(ft);
    if (sw == SW_U8 || sw == SW_I8) {
        fprintf(o, "    (%s)[0] = (uint8_t)(%s);\n", dst_expr, val_expr);
    } else if (sw == SW_U16 || sw == SW_I16) {
        fprintf(o, "    rain_wr_u16_%s(%s, (uint16_t)(%s));\n", es, dst_expr, val_expr);
    } else if (sw == SW_U32 || sw == SW_I32) {
        fprintf(o, "    rain_wr_u32_%s(%s, (uint32_t)(%s));\n", es, dst_expr, val_expr);
    } else if (sw == SW_U64 || sw == SW_I64) {
        fprintf(o, "    rain_wr_u64_%s(%s, (uint64_t)(%s));\n", es, dst_expr, val_expr);
    } else if (sw == SW_F32) {
        fprintf(o, "    rain_wr_f32_%s(%s, %s);\n", es, dst_expr, val_expr);
    } else if (sw == SW_F64) {
        fprintf(o, "    rain_wr_f64_%s(%s, %s);\n", es, dst_expr, val_expr);
    } else if (is_array_type(ft)) {
        uint32_t alen = array_type_len(ft);
        uint32_t esz = wire_field_bytes(prog, ft->arg0);
        char sub_dst[160], sub_val[160];
        fprintf(o, "    for (uint32_t _wi%u = 0u; _wi%u < %uu; _wi%u++) {\n",
                depth, depth, alen, depth);
        snprintf(sub_dst, sizeof(sub_dst), "(%s) + _wi%u * %uu", dst_expr, depth, esz);
        snprintf(sub_val, sizeof(sub_val), "(%s).data[_wi%u]", val_expr, depth);
        emit_wire_enc_field_val(o, prog, ft->arg0, is_be, sub_dst, sub_val, depth + 1u);
        fprintf(o, "    }\n");
    } else {
        char fwm[128];
        c_mangle_name(ft, fwm);
        fprintf(o, "    rain_wire_enc_%s(%s, %s);\n", fwm, dst_expr, val_expr);
    }
}

static void emit_wire_dec_depth(FILE *o, const Program *prog, const TypeRef *ft,
                                bool is_be, const char *src_expr, const char *lhs_expr,
                                uint32_t depth) {
    const char *es = is_be ? "be" : "le";
    StorageWidth sw = wire_field_storage_width(ft);
    if (sw == SW_U8) { fprintf(o, "    %s = (%s)[0];\n", lhs_expr, src_expr); }
    else if (sw == SW_I8) { fprintf(o, "    %s = (int8_t)(%s)[0];\n", lhs_expr, src_expr); }
    else if (sw == SW_U16) {
        fprintf(o, "    %s = rain_rd_u16_%s(%s);\n", lhs_expr, es, src_expr);
    } else if (sw == SW_I16) {
        fprintf(o, "    %s = (int16_t)rain_rd_u16_%s(%s);\n", lhs_expr, es, src_expr);
    } else if (sw == SW_U32) {
        fprintf(o, "    %s = rain_rd_u32_%s(%s);\n", lhs_expr, es, src_expr);
    } else if (sw == SW_I32) {
        fprintf(o, "    %s = (int32_t)rain_rd_u32_%s(%s);\n", lhs_expr, es, src_expr);
    } else if (sw == SW_U64) {
        fprintf(o, "    %s = rain_rd_u64_%s(%s);\n", lhs_expr, es, src_expr);
    } else if (sw == SW_I64) {
        fprintf(o, "    %s = (int64_t)rain_rd_u64_%s(%s);\n", lhs_expr, es, src_expr);
    } else if (sw == SW_F32) {
        fprintf(o, "    %s = rain_rd_f32_%s(%s);\n", lhs_expr, es, src_expr);
    } else if (sw == SW_F64) {
        fprintf(o, "    %s = rain_rd_f64_%s(%s);\n", lhs_expr, es, src_expr);
    } else if (is_array_type(ft)) {
        uint32_t alen = array_type_len(ft);
        uint32_t esz = wire_field_bytes(prog, ft->arg0);
        char sub_src[160], sub_lhs[160];
        fprintf(o, "    for (uint32_t _wd%u = 0u; _wd%u < %uu; _wd%u++) {\n",
                depth, depth, alen, depth);
        snprintf(sub_src, sizeof(sub_src), "(%s) + _wd%u * %uu", src_expr, depth, esz);
        snprintf(sub_lhs, sizeof(sub_lhs), "(%s).data[_wd%u]", lhs_expr, depth);
        emit_wire_dec_depth(o, prog, ft->arg0, is_be, sub_src, sub_lhs, depth + 1u);
        fprintf(o, "    }\n");
    } else {
        char fwm[128];
        c_mangle_name(ft, fwm);
        fprintf(o, "    %s = rain_wire_dec_raw_%s(%s);\n", lhs_expr, fwm, src_expr);
    }
}

void emit_wire_decode_field_val(FILE *o, const Program *prog, const TypeRef *ft,
                                bool is_be, const char *src_expr, const char *lhs_expr) {
    emit_wire_dec_depth(o, prog, ft, is_be, src_expr, lhs_expr, 0u);
}

static void emit_wire_enc_dec(FILE *o, const Program *prog, const StructDef *sd,
                              const char *wm, const char *ct) {
    bool is_be = sd->wire_endian == WIRE_BE;
    fprintf(o, "\nstatic inline void rain_wire_enc_%s(uint8_t *dst, %s v) {\n", wm, ct);
    uint32_t off = 0u;
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        const FieldDef *fd = &sd->fields[i];
        char fn[96], de[64], ve[128];
        c_safe_ident(fd->name, fn);
        snprintf(de, sizeof(de), "dst + %uu", off);
        snprintf(ve, sizeof(ve), "v.%s", fn);
        emit_wire_enc_field_val(o, prog, fd->type_ref, is_be, de, ve, 0u);
        off += wire_field_bytes(prog, fd->type_ref);
    }
    fprintf(o, "}\nstatic inline %s rain_wire_dec_raw_%s(const uint8_t *src) {\n", ct, wm);
    fprintf(o, "    %s v; rain_mem_set(&v, 0, sizeof(v));\n", ct);
    off = 0u;
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        const FieldDef *fd = &sd->fields[i];
        char fn[96], se[64], le[128];
        c_safe_ident(fd->name, fn);
        snprintf(se, sizeof(se), "src + %uu", off);
        snprintf(le, sizeof(le), "v.%s", fn);
        emit_wire_dec_depth(o, prog, fd->type_ref, is_be, se, le, 0u);
        off += wire_field_bytes(prog, fd->type_ref);
    }
    fprintf(o, "    return v;\n}\n");
}

static void emit_wire_struct_ops_one(FILE *o, const Program *prog, const StructDef *sd) {
    TypeRef wt = {"", NULL, NULL, {NULL}, 0u, NULL};
    strncpy(wt.name, sd->name, RAIN_IDENT_LEN_MAX - 1u);
    char wm[128];
    char ct[128];
    c_mangle_name(&wt, wm);
    c_type_name(&wt, ct);
    uint32_t total = wire_struct_byte_size(prog, sd, 0u);
    emit_wire_enc_dec(o, prog, sd, wm, ct);
    fprintf(o, "static inline RainRes_%s_Int rain_wire_decode_%s(Rain_Slice s) {\n", wm, wm);
    fprintf(o, "    if (s.len < %uu) return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n",
            total, wm);
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = rain_wire_dec_raw_%s(s.ptr) };\n"
               "}\n", wm, wm);
    fprintf(o, "static inline RainRes_WireView_%s_Int rain_wire_view_checked_%s(Rain_Slice s) {\n",
            wm, wm);
    fprintf(o, "    if (s.len < %uu)\n        return (RainRes_WireView_%s_Int)"
               "{ .is_ok = false, .err = 1 };\n", total, wm);
    fprintf(o, "    return (RainRes_WireView_%s_Int){ .is_ok = true, .ok = { .ptr = s.ptr } };\n"
               "}\n", wm);
    fprintf(o, "static inline RainRes_Unit_Int rain_wire_append_%s("
               "Rain_ByteBuf *b, %s v) {\n", wm, ct);
    fprintf(o, "    if (!rain_buf_grow(b, %uu))\n        return (RainRes_Unit_Int)"
               "{ .is_ok = false, .err = 2 };\n", total);
    fprintf(o, "    rain_wire_enc_%s(b->data + b->len, v); b->len += %uu;\n", wm, total);
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_wire_to_bytes_%s(%s v) {\n", wm, ct);
    fprintf(o, "    Rain_Bytes b; rain_mem_set(&b, 0, sizeof(b));\n");
    fprintf(o, "    if (!rain_bytes_reserve(&b, %uu))\n"
               "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n", total);
    fprintf(o, "    uint8_t *p = rain_bytes_mut_ptr(&b); rain_wire_enc_%s(p, v);\n", wm);
    fprintf(o, "    p[%uu] = 0u;\n", total);
    fprintf(o, "    if (b.tag == RAIN_BYTES_HEAP_TAG) b.u.heap.len = %uu;\n"
               "    else b.tag = (uint8_t)%uu;\n", total, total);
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = b };\n}\n");
}

static void emit_all_wire_ops(FILE *o, const Program *prog, bool done[], uint32_t idx, uint32_t d) {
    if (done[idx] || d >= RAIN_WIRE_DEPTH_MAX) { return; }
    const StructDef *sd = &prog->structs[idx];
    if (sd->wire_endian == WIRE_NONE || sd->type_param_count > 0u) { return; }
    done[idx] = true;
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        const TypeRef *ft = sd->fields[f].type_ref;
        while (is_array_type(ft)) { ft = ft->arg0; }
        if (wire_field_storage_width(ft) == SW_NONE) {
            for (uint32_t j = 0u; j < prog->struct_count; j++) {
                if (strcmp(prog->structs[j].name, ft->name) == 0) {
                    emit_all_wire_ops(o, prog, done, j, d + 1u);
                }
            }
        }
    }
    emit_wire_struct_ops_one(o, prog, sd);
}

void emit_runtime_preamble(RainArena *arena, FILE *o, const Program *prog,
                           MapSetTable *mst, DiagList *dl) {
    assert(arena != NULL);
    assert(o != NULL);
    assert(prog != NULL);
    assert(mst != NULL);
    assert(dl != NULL);
    fputs("#include \"rain_rt.h\"\n\n", o);
    TypeCollector tc;
    memset(&tc, 0, sizeof(tc));
    tc.arena = arena;
    tc.prog = prog;
    tc.mst = mst;
    tc.dl = dl;
    tc.out = o;
    seed_builtin_results(&tc);
    if (prog->struct_count > 0u) {
        tc.s_done = (bool *)arena_alloc(arena, sizeof(bool) * (size_t)prog->struct_count);
        memset(tc.s_done, 0, sizeof(bool) * (size_t)prog->struct_count);
    }
    if (prog->enum_count > 0u) {
        tc.e_done = (bool *)arena_alloc(arena, sizeof(bool) * (size_t)prog->enum_count);
        memset(tc.e_done, 0, sizeof(bool) * (size_t)prog->enum_count);
    }
    emit_user_fwd_and_collect(o, prog, &tc);
    emit_slab_container_typedefs(o, &tc);
    emit_all_user_and_result_types(o, prog, &tc);
    emit_all_drop_and_clone_ops(o, prog, &tc);
    if (prog->struct_count > 0u) {
        bool *wire_done = (bool *)arena_alloc(arena, sizeof(bool) * (size_t)prog->struct_count);
        memset(wire_done, 0, sizeof(bool) * (size_t)prog->struct_count);
        for (uint32_t i = 0u; i < prog->struct_count; i++) {
            emit_all_wire_ops(o, prog, wire_done, i, 0u);
        }
    }
    for (uint32_t i = 0u; i < tc.arena_count; i++) {
        emit_arena_ops_for(o, prog, tc.arenas[i], tc.arena_types[i]);
    }
    for (uint32_t i = 0u; i < tc.pool_count; i++) {
        emit_pool_ops_for(o, prog, tc.pools[i], tc.pool_types[i]);
    }
    for (uint32_t i = 0u; i < tc.list_count; i++) {
        emit_list_ops_for(o, prog, tc.lists[i], tc.list_types[i]);
    }
    fprintf(o, "\n");
}

void emit_all_array_trait_ops(FILE *o, const Program *prog, const MapSetTable *mst) {
    assert(o != NULL);
    assert(prog != NULL);
    assert(mst != NULL);
    for (uint32_t i = 0u; i < mst->arr_count; i++) {
        const TypeRef *aty = mst->arr_types[i];
        const TypeRef *ety = aty->arg0;
        uint32_t alen = array_type_len(aty);
        char act[128], sym[160], esym[160];
        c_type_name(aty, act);
        if (type_implements_trait(prog, "Eq", aty)) {
            resolve_trait_c_symbol(prog, "Eq", aty, "eq", sym);
            resolve_trait_c_symbol(prog, "Eq", ety, "eq", esym);
            fprintf(o, "static inline bool %s(const %s *a, const %s *b) {\n"
                       "    for (uint32_t i = 0u; i < %uu; i++) {\n"
                       "        if (!%s(&a->data[i], &b->data[i])) return false;\n    }\n"
                       "    return true;\n}\n", sym, act, act, alen, esym);
        }
        if (type_implements_trait(prog, "Hash", aty)) {
            resolve_trait_c_symbol(prog, "Hash", aty, "hash", sym);
            resolve_trait_c_symbol(prog, "Hash", ety, "hash", esym);
            fprintf(o, "static inline int64_t %s(const %s *a) {\n"
                       "    uint64_t h = 14695981039346656037ull;\n"
                       "    for (uint32_t i = 0u; i < %uu; i++) {\n"
                       "        h = rain_mix_u64(h ^ (uint64_t)%s(&a->data[i]));\n    }\n"
                       "    return (int64_t)h;\n}\n", sym, act, alen, esym);
        }
        if (type_implements_trait(prog, "Ord", aty)) {
            resolve_trait_c_symbol(prog, "Ord", aty, "cmp", sym);
            resolve_trait_c_symbol(prog, "Ord", ety, "cmp", esym);
            fprintf(o, "static inline int64_t %s(const %s *a, const %s *b) {\n"
                       "    for (uint32_t i = 0u; i < %uu; i++) {\n"
                       "        int64_t c = %s(&a->data[i], &b->data[i]);\n"
                       "        if (c != 0LL) return c;\n    }\n"
                       "    return 0LL;\n}\n", sym, act, act, alen, esym);
        }
    }
}
