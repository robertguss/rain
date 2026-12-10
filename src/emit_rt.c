#include "rainc.h"
#include <string.h>

typedef struct {
    char mangle[128];
    char ctype[128];
    bool drop0;
    bool drop1;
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
        "FiberQueue", "FdWait", "FdWatch", "SignalFrame", "FpState"
    };
    static const char *const pfx[] = {
        "SpawnEnv_", "CownCell_", "List_", "Map_", "MapSlot_", "Set_", "SetSlot_",
        "Arena_", "FrozenArena_", "Pool_", "PoolHandle_", "Handle_", "Cown_", "Fn_"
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
        "calloc", "realloc", "memcpy", "memset", "memcmp", "printf", "snprintf",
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

void c_mangle_name(const TypeRef *ty, char buf[128]) {
    assert(ty != NULL);
    assert(buf != NULL);
    if (ty->fn_sig != NULL) {
        uint64_t h = fn_sig_abi_hash(ty->fn_sig);
        snprintf(buf, 128, "Fn_%016llx", (unsigned long long)h);
        return;
    }
    if (strcmp(ty->name, "Slice") == 0) {
        strcpy(buf, "Slice");
        return;
    }
    const char *p1 = NULL;
    if (strcmp(ty->name, "WireView") == 0) { p1 = "WireView"; }
    else if (strcmp(ty->name, "Arena") == 0) { p1 = "Arena"; }
    else if (strcmp(ty->name, "FrozenArena") == 0) { p1 = "FrozenArena"; }
    else if (strcmp(ty->name, "Pool") == 0) { p1 = "Pool"; }
    else if (strcmp(ty->name, "PoolHandle") == 0) { p1 = "PoolHandle"; }
    else if (strcmp(ty->name, "List") == 0) { p1 = "List"; }
    else if (strcmp(ty->name, "Set") == 0) { p1 = "Set"; }
    else if (strcmp(ty->name, "Handle") == 0) { p1 = "Handle"; }
    else if (strcmp(ty->name, "Cown") == 0) { p1 = "Cown"; }
    if (p1 != NULL && ty->arg0 != NULL) {
        char a0[128];
        c_mangle_name(ty->arg0, a0);
        snprintf(buf, 128, "%s_%s", p1, a0);
        return;
    }
    if (strcmp(ty->name, "Map") == 0 && ty->arg0 != NULL && ty->arg1 != NULL) {
        char a0[128];
        char a1[128];
        c_mangle_name(ty->arg0, a0);
        c_mangle_name(ty->arg1, a1);
        snprintf(buf, 128, "Map_%s_%s", a0, a1);
        return;
    }
    if (strcmp(ty->name, "Result") == 0 && ty->arg0 != NULL && ty->arg1 != NULL) {
        char a0[128];
        char a1[128];
        c_mangle_name(ty->arg0, a0);
        c_mangle_name(ty->arg1, a1);
        snprintf(buf, 128, "Res_%s_%s", a0, a1);
        return;
    }
    if (strchr(ty->name, '$') == NULL && strchr(ty->name, '_') == NULL &&
        strchr(ty->name, 'Z') == NULL && strcmp(ty->name, "Res") != 0) {
        snprintf(buf, 128, "%s", ty->name);
        return;
    }
    char esc[112];
    z_escape(ty->name, esc, sizeof(esc));
    snprintf(buf, 128, "ZU%s", esc);
}

void c_type_name(const TypeRef *ty, char buf[128]) {
    assert(ty != NULL);
    assert(buf != NULL);
    if (ty->fn_sig != NULL) {
        char fm[128];
        c_mangle_name(ty, fm);
        snprintf(buf, 128, "Rain_%s", fm);
        return;
    }
    if (strcmp(ty->name, "Int") == 0) { strcpy(buf, "int64_t"); return; }
    if (strcmp(ty->name, "Float64") == 0) { strcpy(buf, "double"); return; }
    if (strcmp(ty->name, "Bool") == 0) { strcpy(buf, "bool"); return; }
    if (strcmp(ty->name, "Unit") == 0) { strcpy(buf, "int"); return; }
    if (strcmp(ty->name, "Bytes") == 0) { strcpy(buf, "Rain_Bytes"); return; }
    if (strcmp(ty->name, "Slice") == 0) { strcpy(buf, "Rain_Slice"); return; }
    if (strcmp(ty->name, "WireView") == 0) { strcpy(buf, "Rain_WireView"); return; }
    if (is_storage_width_type(ty)) {
        strcpy(buf, storage_width_c_type(storage_width_by_name(ty->name)));
        return;
    }
    const char *p1 = NULL;
    if (strcmp(ty->name, "Arena") == 0) { p1 = "Rain_Arena"; }
    else if (strcmp(ty->name, "FrozenArena") == 0) { p1 = "Rain_FrozenArena"; }
    else if (strcmp(ty->name, "Pool") == 0) { p1 = "Rain_Pool"; }
    else if (strcmp(ty->name, "PoolHandle") == 0) { p1 = "Rain_PoolHandle"; }
    else if (strcmp(ty->name, "List") == 0) { p1 = "Rain_List"; }
    else if (strcmp(ty->name, "Set") == 0) { p1 = "Rain_Set"; }
    else if (strcmp(ty->name, "Handle") == 0) { p1 = "Rain_Handle"; }
    else if (strcmp(ty->name, "Cown") == 0) { p1 = "Rain_Cown"; }
    if (p1 != NULL && ty->arg0 != NULL) {
        char a0[128];
        c_mangle_name(ty->arg0, a0);
        snprintf(buf, 128, "%s_%s", p1, a0);
        return;
    }
    if (strcmp(ty->name, "Map") == 0 && ty->arg0 != NULL && ty->arg1 != NULL) {
        char a0[128];
        char a1[128];
        c_mangle_name(ty->arg0, a0);
        c_mangle_name(ty->arg1, a1);
        snprintf(buf, 128, "Rain_Map_%s_%s", a0, a1);
        return;
    }
    if (strcmp(ty->name, "Result") == 0 && ty->arg0 != NULL && ty->arg1 != NULL) {
        char a0[128];
        char a1[128];
        c_mangle_name(ty->arg0, a0);
        c_mangle_name(ty->arg1, a1);
        snprintf(buf, 128, "RainRes_%s_%s", a0, a1);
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

static void scan_expr_types(TypeCollector *tc, const Expr *e, bool emit_res) {
    if (e == NULL) { return; }
    if (emit_res) { emit_result_typedef(tc, e->resolved_type); }
    else { scan_type_arenas(tc, e->resolved_type); }
    if (e->kind == EX_FIELD) { scan_expr_types(tc, e->u.field.base, emit_res); }
    else if (e->kind == EX_INDEX) {
        scan_expr_types(tc, e->u.index_expr.base, emit_res);
        scan_expr_types(tc, e->u.index_expr.index, emit_res);
    } else if (e->kind == EX_SUBSLICE) {
        scan_expr_types(tc, e->u.subslice.base, emit_res);
        scan_expr_types(tc, e->u.subslice.start, emit_res);
        scan_expr_types(tc, e->u.subslice.end, emit_res);
    } else if (e->kind == EX_UNARY) { scan_expr_types(tc, e->u.unary.operand, emit_res); }
    else if (e->kind == EX_BINARY) {
        scan_expr_types(tc, e->u.binary.lhs, emit_res);
        scan_expr_types(tc, e->u.binary.rhs, emit_res);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        scan_expr_types(tc, e->u.wrap.inner, emit_res);
    } else if (e->kind == EX_CALL) {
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
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            scan_block_types(tc, e->u.when_ex.arms[a].body,
                             e->u.when_ex.arms[a].body_count, emit_res);
        }
    } else if (e->kind == EX_ISOLATE) {
        scan_block_types(tc, e->u.isolate_ex.body, e->u.isolate_ex.body_count, emit_res);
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

static void scan_block_types(TypeCollector *tc, Stmt *const *stmts, uint32_t count, bool emit_res) {
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        if (st->kind == ST_LET) { scan_expr_types(tc, st->u.let_st.init, emit_res); }
        else if (st->kind == ST_UNPACK) { scan_expr_types(tc, st->u.unpack_st.init, emit_res); }
        else if (st->kind == ST_ASSIGN) {
            scan_expr_types(tc, st->u.assign_st.lhs, emit_res);
            scan_expr_types(tc, st->u.assign_st.value, emit_res);
        } else if (st->kind == ST_DISCARD) {
            scan_expr_types(tc, st->u.discard_st.value, emit_res);
        } else if (st->kind == ST_RETURN) { scan_expr_types(tc, st->u.ret_st.value, emit_res); }
        else if (st->kind == ST_CALL) { scan_expr_types(tc, st->u.call_st.call_expr, emit_res); }
        else if (st->kind == ST_IF) {
            scan_expr_types(tc, st->u.if_st.cond, emit_res);
            scan_block_types(tc, st->u.if_st.then_stmts, st->u.if_st.then_count, emit_res);
            scan_block_types(tc, st->u.if_st.else_stmts, st->u.if_st.else_count, emit_res);
        } else if (st->kind == ST_WHILE) {
            scan_expr_types(tc, st->u.while_st.cond, emit_res);
            scan_block_types(tc, st->u.while_st.body, st->u.while_st.body_count, emit_res);
        } else if (st->kind == ST_FOR_RANGE) {
            scan_expr_types(tc, st->u.for_range_st.start, emit_res);
            scan_expr_types(tc, st->u.for_range_st.end, emit_res);
            scan_block_types(tc, st->u.for_range_st.body, st->u.for_range_st.body_count, emit_res);
        } else if (st->kind == ST_FOR_EACH) {
            scan_expr_types(tc, st->u.for_each_st.iter, emit_res);
            scan_block_types(tc, st->u.for_each_st.body, st->u.for_each_st.body_count, emit_res);
        } else if (st->kind == ST_MATCH) {
            scan_expr_types(tc, st->u.match_st.scrutinee, emit_res);
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                scan_block_types(tc, st->u.match_st.arms[a].body,
                                 st->u.match_st.arms[a].body_count, emit_res);
            }
        } else if (st->kind == ST_WITH) {
            scan_expr_types(tc, st->u.with_st.init, emit_res);
            scan_block_types(tc, st->u.with_st.body, st->u.with_st.body_count, emit_res);
        } else if (st->kind == ST_WITH_COWN) {
            scan_expr_types(tc, st->u.with_cown_st.init, emit_res);
            if (!emit_res) { scan_type_arenas(tc, st->u.with_cown_st.cown_type); }
            scan_block_types(tc, st->u.with_cown_st.body, st->u.with_cown_st.body_count, emit_res);
        } else if (st->kind == ST_YIELD) {
            scan_expr_types(tc, st->u.yield_st.value, emit_res);
        } else if (st->kind == ST_WHEN) {
            for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
                scan_block_types(tc, st->u.when_st.arms[a].body,
                                 st->u.when_st.arms[a].body_count, emit_res);
            }
        } else if (st->kind == ST_SCOPE) {
            scan_block_types(tc, st->u.scope_st.body, st->u.scope_st.body_count, emit_res);
        } else if (st->kind == ST_SPAWN) {
            scan_block_types(tc, st->u.spawn_st->body, st->u.spawn_st->body_count, emit_res);
        } else if (st->kind == ST_HANDLE) {
            scan_block_types(tc, st->u.handle_st.body, st->u.handle_st.body_count, emit_res);
        }
    }
}

static void seed_builtin_results(TypeCollector *tc) {
    assert(tc != NULL);
    static const char *const k_builtin_res[] = {
        "RainRes_Int_Int", "RainRes_Float64_Int", "RainRes_Unit_Int",
        "RainRes_Slice_Int", "RainRes_Bytes_Int", "RainRes_Bool_Int",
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

static void emit_drop_clone_struct(FILE *o, const Program *prog, const StructDef *sd) {
    TypeRef st = {"", NULL, NULL, {NULL}, 0u, NULL};
    strncpy(st.name, sd->name, RAIN_IDENT_LEN_MAX - 1u);
    char mn[128];
    char ct[128];
    c_mangle_name(&st, mn);
    c_type_name(&st, ct);
    fprintf(o, "static inline void rain_drop_%s(%s *p) {\n", mn, ct);
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        if (!type_needs_drop(prog, sd->fields[f].type_ref, 0u)) { continue; }
        char fm[128];
        char fn[96];
        c_mangle_name(sd->fields[f].type_ref, fm);
        c_safe_ident(sd->fields[f].name, fn);
        fprintf(o, "    rain_drop_%s(&p->%s);\n", fm, fn);
    }
    fprintf(o, "}\nstatic inline bool rain_clone_try_%s(const %s *s, %s *o) {\n", mn, ct, ct);
    fprintf(o, "    *o = *s;\n");
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        if (!type_needs_drop(prog, sd->fields[f].type_ref, 0u)) { continue; }
        char fn[96];
        c_safe_ident(sd->fields[f].name, fn);
        fprintf(o, "    memset(&o->%s, 0, sizeof(o->%s));\n", fn, fn);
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
    fprintf(o, "static void rain_cu_drop_%s(void *p) { rain_drop_%s((%s *)p); }\n", mn, mn, ct);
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
        for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
            if (!type_needs_drop(prog, ed->variants[v].fields[f], 0u)) { continue; }
            char fm[128];
            c_mangle_name(ed->variants[v].fields[f], fm);
            fprintf(o, " rain_drop_%s(&p->u.%s._%u);", fm, vn, f);
        }
        fprintf(o, " break;\n");
    }
    fprintf(o, "        default: break;\n    }\n    memset(p, 0, sizeof(*p));\n}\n");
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
                fprintf(o, "            memset(&o->u.%s._%u, 0, sizeof(o->u.%s._%u));\n",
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
    fprintf(o, "static void rain_cu_drop_%s(void *p) { rain_drop_%s((%s *)p); }\n", mn, mn, ct);
}

static void emit_drop_clone_result(FILE *o, const ResultDropInfo *ri) {
    fprintf(o, "static inline void rain_drop_%s(%s *p) {\n", ri->mangle, ri->ctype);
    if (ri->drop0) { fprintf(o, "    if (p->is_ok) rain_drop_%s(&p->ok);\n", ri->m0); }
    if (ri->drop1) { fprintf(o, "    if (!p->is_ok) rain_drop_%s(&p->err);\n", ri->m1); }
    fprintf(o, "    memset(p, 0, sizeof(*p));\n}\n");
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
    fprintf(o, "static inline %s rain_clone_%s(const %s *s) {\n",
            ri->ctype, ri->mangle, ri->ctype);
    fprintf(o, "    %s o = *s;\n", ri->ctype);
    if (ri->drop0) { fprintf(o, "    if (s->is_ok) o.ok = rain_clone_%s(&s->ok);\n", ri->m0); }
    if (ri->drop1) { fprintf(o, "    if (!s->is_ok) o.err = rain_clone_%s(&s->err);\n", ri->m1); }
    fprintf(o, "    return o;\n}\n");
    fprintf(o, "static void rain_cu_drop_%s(void *p) { rain_drop_%s((%s *)p); }\n",
            ri->mangle, ri->mangle, ri->ctype);
}

static void emit_all_drop_and_clone_ops(FILE *o, const Program *prog, const TypeCollector *tc) {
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
        fprintf(o, "static inline bool rain_clone_try_%s(const %s *s, %s *o);\n", mn, ct, ct);
        fprintf(o, "static inline %s rain_clone_%s(const %s *s);\n", ct, mn, ct);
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
        fprintf(o, "static inline bool rain_clone_try_%s(const %s *s, %s *o);\n", mn, ct, ct);
        fprintf(o, "static inline %s rain_clone_%s(const %s *s);\n", ct, mn, ct);
    }
    for (uint32_t i = 0u; i < tc->res_drop_count; i++) {
        const ResultDropInfo *ri = &tc->res_drops[i];
        fprintf(o, "static inline void rain_drop_%s(%s *p);\n", ri->mangle, ri->ctype);
        fprintf(o, "static inline bool rain_clone_try_%s(const %s *s, %s *o);\n",
                ri->mangle, ri->ctype, ri->ctype);
        fprintf(o, "static inline %s rain_clone_%s(const %s *s);\n",
                ri->ctype, ri->mangle, ri->ctype);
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
}

static void emit_arena_mut_ops_for(FILE *o, const char *tn, const char *ct, bool drop) {
    fprintf(o, "static inline RainRes_%s_Int rain_arena_get_%s("
               "const Rain_Arena_%s *a, Rain_Handle_%s h) {\n", tn, tn, tn, tn);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen)\n");
    fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    if (drop) {
        fprintf(o, "    %s out; if (!rain_clone_try_%s(&a->items[h.index], &out))\n"
                   "        return (RainRes_%s_Int){ .is_ok = false, .err = 2 };\n"
                   "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n",
                ct, tn, tn, tn);
    } else {
        fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = a->items[h.index] };\n}\n",
                tn);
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
    fprintf(o, "    free(a.items); free(a.gens); free(a.alive); return 0;\n}\n");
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
    fprintf(o, "    Rain_Arena_%s a; memset(&a, 0, sizeof(a)); a.cap = (uint32_t)cap;\n", tn);
    fprintf(o, "    a.items = (%s *)calloc(a.cap, sizeof(%s));\n", ct, ct);
    fprintf(o, "    a.gens = (uint32_t *)calloc(a.cap, sizeof(uint32_t));\n");
    fprintf(o, "    a.alive = (bool *)calloc(a.cap, sizeof(bool));\n");
    fprintf(o, "    if (!a.items || !a.gens || !a.alive) {\n");
    fprintf(o, "        free(a.items); free(a.gens); free(a.alive);\n");
    fprintf(o, "        return (RainRes_Arena_%s_Int){ .is_ok = false, .err = 2 };\n    }\n", tn);
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_Arena_%s_Int){ .is_ok = true, .ok = a };\n}\n", tn);
    fprintf(o, "static inline int rain_arena_free_%s(Rain_Arena_%s a) {\n", tn, tn);
    if (drop) {
        fprintf(o, "    if (a.items && a.alive) { for (uint32_t i = 0u; i < a.len; i++)"
                   " if (a.alive[i]) rain_drop_%s(&a.items[i]); }\n", tn);
    }
    fprintf(o, "    if (a.items) rain_alloc_dec();\n");
    fprintf(o, "    free(a.items); free(a.gens); free(a.alive); return 0;\n}\n");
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
    emit_arena_mut_ops_for(o, tn, ct, drop);
}

static void emit_pool_mut_ops_for(FILE *o, const char *tn, const char *ct, bool drop) {
    fprintf(o, "static inline RainRes_%s_Int rain_pool_get_%s("
               "const Rain_Pool_%s *a, Rain_PoolHandle_%s h) {\n", tn, tn, tn, tn);
    fprintf(o, "    if (h.index >= a->cap || !a->alive[h.index] || a->gens[h.index] != h.gen)\n");
    fprintf(o, "        return (RainRes_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    if (drop) {
        fprintf(o, "    %s out; if (!rain_clone_try_%s(&a->items[h.index], &out))\n"
                   "        return (RainRes_%s_Int){ .is_ok = false, .err = 2 };\n"
                   "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n",
                ct, tn, tn, tn);
    } else {
        fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = a->items[h.index] };\n}\n",
                tn);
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
    fprintf(o, "    Rain_Pool_%s a; memset(&a, 0, sizeof(a)); a.cap = (uint32_t)cap;\n", tn);
    fprintf(o, "    a.items = (%s *)calloc(a.cap, sizeof(%s));\n", ct, ct);
    fprintf(o, "    a.gens = (uint32_t *)calloc(a.cap, sizeof(uint32_t));\n");
    fprintf(o, "    a.alive = (bool *)calloc(a.cap, sizeof(bool));\n");
    fprintf(o, "    if (!a.items || !a.gens || !a.alive) {\n");
    fprintf(o, "        free(a.items); free(a.gens); free(a.alive);\n");
    fprintf(o, "        return (RainRes_Pool_%s_Int){ .is_ok = false, .err = 2 };\n    }\n", tn);
    fprintf(o, "    rain_alloc_inc();\n");
    fprintf(o, "    return (RainRes_Pool_%s_Int){ .is_ok = true, .ok = a };\n}\n", tn);
    fprintf(o, "static inline int rain_pool_free_%s(Rain_Pool_%s a) {\n", tn, tn);
    if (drop) {
        fprintf(o, "    if (a.items && a.alive) { for (uint32_t i = 0u; i < a.len; i++)"
                   " if (a.alive[i]) rain_drop_%s(&a.items[i]); }\n", tn);
    }
    fprintf(o, "    if (a.items) rain_alloc_dec();\n");
    fprintf(o, "    free(a.items); free(a.gens); free(a.alive); return 0;\n}\n");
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
    emit_pool_mut_ops_for(o, tn, ct, drop);
}

static void emit_list_access_ops(FILE *o, const char *tn, const char *ct, bool drop) {
    fprintf(o, "static inline RainRes_Unit_Int rain_list_swap_%s("
               "Rain_List_%s *xs, int64_t i, int64_t j) {\n", tn, tn);
    fprintf(o, "    if ((uint64_t)i >= xs->len || (uint64_t)j >= xs->len)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    %s tmp = xs->items[i]; xs->items[i] = xs->items[j]; xs->items[j] = tmp;\n", ct);
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_list_swap_unchecked_%s("
               "Rain_List_%s *xs, int64_t i, int64_t j) {\n", tn, tn);
    fprintf(o, "    %s tmp = xs->items[i]; xs->items[i] = xs->items[j]; xs->items[j] = tmp;\n", ct);
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_list_cswap_%s("
               "Rain_List_%s *xs, int64_t i, int64_t j, bool cond) {\n", tn, tn);
    fprintf(o, "    if ((uint64_t)i >= xs->len || (uint64_t)j >= xs->len)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    %s a = xs->items[i]; %s b = xs->items[j];\n", ct, ct);
    fprintf(o, "    xs->items[i] = cond ? b : a; xs->items[j] = cond ? a : b;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_list_cswap_unchecked_%s("
               "Rain_List_%s *xs, int64_t i, int64_t j, bool cond) {\n", tn, tn);
    fprintf(o, "    %s a = xs->items[i]; %s b = xs->items[j];\n", ct, ct);
    fprintf(o, "    xs->items[i] = cond ? b : a; xs->items[j] = cond ? a : b;\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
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
        fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = xs->items[i] };\n}\n", tn);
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
    if (drop) { fprintf(o, "    memset(&xs->items[xs->len], 0, sizeof(out));\n"); }
    fprintf(o, "    return (RainRes_%s_Int){ .is_ok = true, .ok = out };\n}\n", tn);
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
    fprintf(o, "    if (cap <= 0 || cap > 1048576)\n");
    fprintf(o, "        return (RainRes_List_%s_Int){ .is_ok = false, .err = 1 };\n", tn);
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"list_new\"))\n");
    fprintf(o, "        return (RainRes_List_%s_Int){ .is_ok = false, .err = 2 };\n", tn);
    fprintf(o, "    %s *p = (%s *)calloc((size_t)cap, sizeof(%s));\n", ct, ct, ct);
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
    fprintf(o, "    free(xs.items); return 0;\n}\n");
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
    fprintf(o, "static inline RainRes_Int_Int rain_list_push_%s(Rain_List_%s *xs, %s v) {\n",
            tn, tn, ct);
    fprintf(o, "    if (xs->len >= xs->cap) {\n");
    fprintf(o, "        uint64_t nc = xs->cap == 0u ? 8ull : (uint64_t)xs->cap * 2ull;\n");
    fprintf(o, "        if (nc > 1048576ull) nc = 1048576ull;\n");
    fprintf(o, "        if (xs->len >= nc || "
               "rain_sim_fault(RAIN_SIM_OOM, \"oom\", \"list_grow\")) {\n");
    if (drop) { fprintf(o, "            rain_drop_%s(&v);\n", tn); }
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n        }\n");
    fprintf(o, "        bool was_null = (xs->items == NULL);\n");
    fprintf(o, "        %s *np = (%s *)realloc(xs->items, (size_t)nc * sizeof(%s));\n", ct, ct, ct);
    fprintf(o, "        if (!np) {\n");
    if (drop) { fprintf(o, "            rain_drop_%s(&v);\n", tn); }
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n        }\n");
    fprintf(o, "        if (was_null) rain_alloc_inc();\n");
    fprintf(o, "        xs->items = np; xs->cap = (uint32_t)nc;\n    }\n");
    fprintf(o, "    uint32_t idx = xs->len++; xs->items[idx] = v;\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)idx };\n}\n");
    emit_list_access_ops(o, tn, ct, drop);
}

static void emit_cown_runtime(FILE *o, const TypeCollector *tc) {
    for (uint32_t i = 0u; i < tc->cown_count; i++) {
        const char *tn = tc->cowns[i];
        char ct[128];
        c_type_name(tc->cown_types[i], ct);
        fprintf(o, "struct Rain_CownCell_%s { Rain_CownHeader hdr; %s val; };\n", tn, ct);
        fprintf(o, "static inline %s rain_cown_read_%s(Rain_Cown_%s c) {\n", ct, tn, tn);
        fprintf(o, "    rain_sim_sched_yield(); rain_cown_lock_one(&c->hdr); %s v = c->val;\n", ct);
        fprintf(o, "    (void)pthread_mutex_unlock(&c->hdr.mu); return v;\n}\n");
    }
}

static void emit_list_typedefs(FILE *o, TypeCollector *tc) {
    for (uint32_t i = 0u; i < tc->list_count; i++) {
        const char *tn = tc->lists[i];
        if (strcmp(tn, "Bytes") == 0) { continue; }
        char ct[128];
        emit_result_fwd(tc, tc->list_types[i]);
        c_type_name(tc->list_types[i], ct);
        fprintf(o, "typedef struct { %s *items; uint32_t len; uint32_t cap; } Rain_List_%s;\n",
                ct, tn);
    }
    for (uint32_t i = 0u; i < tc->mst->map_count; i++) {
        const char *mn = tc->mst->map_mangles[i];
        fprintf(o, "typedef struct Rain_MapSlot_%s Rain_MapSlot_%s;\n", mn, mn);
        fprintf(o, "typedef struct { uint8_t *ctrl; Rain_MapSlot_%s *slots; uint32_t len;"
                   " uint32_t cap; uint32_t growth_left; uint64_t seed; } Rain_Map_%s;\n", mn, mn);
    }
    for (uint32_t i = 0u; i < tc->mst->set_count; i++) {
        const char *kn = tc->mst->set_mangles[i];
        fprintf(o, "typedef struct Rain_SetSlot_%s Rain_SetSlot_%s;\n", kn, kn);
        fprintf(o, "typedef struct { uint8_t *ctrl; Rain_SetSlot_%s *slots; uint32_t len;"
                   " uint32_t cap; uint32_t growth_left; uint64_t seed; } Rain_Set_%s;\n", kn, kn);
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

static void emit_val_type_ready(TypeCollector *tc, const TypeRef *ty, uint32_t depth) {
    if (ty == NULL || tc->prog == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (strcmp(ty->name, "Result") == 0) {
        emit_result_typedef_depth(tc, ty, depth);
        return;
    }
    for (uint32_t i = 0u; i < tc->prog->struct_count; i++) {
        const StructDef *sd = &tc->prog->structs[i];
        if (strcmp(sd->name, ty->name) == 0) {
            if (tc->s_done[i]) { return; }
            tc->s_done[i] = true;
            for (uint32_t f = 0u; f < sd->field_count; f++) {
                emit_val_type_ready(tc, sd->fields[f].type_ref, depth + 1u);
            }
            char sc[128];
            c_sym_ident(sd->name, "Rain_", "RainG_", sc, sizeof(sc));
            fprintf(tc->out, "struct %s {\n", sc);
            if (sd->field_count == 0u) {
                fprintf(tc->out, "    uint8_t _empty;\n");
            }
            for (uint32_t f = 0u; f < sd->field_count; f++) {
                char fct[128];
                char fn[96];
                c_type_name(sd->fields[f].type_ref, fct);
                c_safe_ident(sd->fields[f].name, fn);
                fprintf(tc->out, "    %s %s;\n", fct, fn);
            }
            fprintf(tc->out, "};\n\n");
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

static void emit_fn_type_typedef(FILE *o, TypeCollector *tc, uint32_t idx, uint32_t depth) {
    if (tc->fn_done[idx] || depth >= 16u) { return; }
    tc->fn_done[idx] = true;
    const TypeRef *ty = tc->fn_types[idx];
    assert(ty != NULL);
    assert(ty->fn_sig != NULL);
    const FnTypeSig *sig = ty->fn_sig;
    for (uint32_t p = 0u; p < sig->param_count; p++) {
        if (sig->param_types[p]->fn_sig != NULL) {
            char pm[128];
            c_mangle_name(sig->param_types[p], pm);
            for (uint32_t k = 0u; k < tc->fn_count; k++) {
                if (strcmp(tc->fns[k], pm) == 0) {
                    emit_fn_type_typedef(o, tc, k, depth + 1u);
                }
            }
        }
        emit_result_typedef(tc, sig->param_types[p]);
    }
    emit_result_typedef(tc, sig->ret_type);
    char rct[128];
    c_type_name(sig->ret_type, rct);
    fprintf(o, "typedef struct { %s (*fn)(void *_ctx", rct);
    for (uint32_t p = 0u; p < sig->param_count; p++) {
        char pct[128];
        c_type_name(sig->param_types[p], pct);
        if (sig->param_modes[p] == MODE_READ) { fprintf(o, ", const %s *", pct); }
        else if (sig->param_modes[p] == MODE_INOUT) { fprintf(o, ", %s *", pct); }
        else { fprintf(o, ", %s", pct); }
    }
    fprintf(o, "); void *ctx; } Rain_%s;\n", tc->fns[idx]);
}

static void emit_all_user_and_result_types(FILE *o, const Program *prog, TypeCollector *tc) {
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
}

static uint32_t wire_field_bytes(const Program *prog, const TypeRef *ft) {
    StorageWidth sw = storage_width_by_name(ft->name);
    if (sw != SW_NONE) { return storage_width_bytes(sw); }
    return wire_struct_byte_size(prog, find_struct_def(prog, ft->name), 0u);
}

static void emit_wire_enc_dec(FILE *o, const Program *prog, const StructDef *sd,
                              const char *wm, const char *ct) {
    const char *es = sd->wire_endian == WIRE_BE ? "be" : "le";
    fprintf(o, "\nstatic inline void rain_wire_enc_%s(uint8_t *dst, %s v) {\n", wm, ct);
    uint32_t off = 0u;
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        const FieldDef *fd = &sd->fields[i];
        char fn[96];
        c_safe_ident(fd->name, fn);
        StorageWidth sw = storage_width_by_name(fd->type_ref->name);
        if (sw == SW_U8 || sw == SW_I8) {
            fprintf(o, "    dst[%uu] = (uint8_t)v.%s;\n", off, fn);
        } else if (sw == SW_U16 || sw == SW_I16) {
            fprintf(o, "    rain_wr_u16_%s(dst + %uu, (uint16_t)v.%s);\n", es, off, fn);
        } else if (sw == SW_U32 || sw == SW_I32) {
            fprintf(o, "    rain_wr_u32_%s(dst + %uu, (uint32_t)v.%s);\n", es, off, fn);
        } else if (sw == SW_I64) {
            fprintf(o, "    rain_wr_u64_%s(dst + %uu, (uint64_t)v.%s);\n", es, off, fn);
        } else if (sw == SW_F32) {
            fprintf(o, "    rain_wr_f32_%s(dst + %uu, v.%s);\n", es, off, fn);
        } else if (sw == SW_F64) {
            fprintf(o, "    rain_wr_f64_%s(dst + %uu, v.%s);\n", es, off, fn);
        } else {
            char fwm[128];
            c_mangle_name(fd->type_ref, fwm);
            fprintf(o, "    rain_wire_enc_%s(dst + %uu, v.%s);\n", fwm, off, fn);
        }
        off += wire_field_bytes(prog, fd->type_ref);
    }
    fprintf(o, "}\nstatic inline %s rain_wire_dec_raw_%s(const uint8_t *src) {\n", ct, wm);
    fprintf(o, "    %s v; memset(&v, 0, sizeof(v));\n", ct);
    off = 0u;
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        const FieldDef *fd = &sd->fields[i];
        char fn[96];
        c_safe_ident(fd->name, fn);
        StorageWidth sw = storage_width_by_name(fd->type_ref->name);
        if (sw == SW_U8) { fprintf(o, "    v.%s = src[%uu];\n", fn, off); }
        else if (sw == SW_I8) { fprintf(o, "    v.%s = (int8_t)src[%uu];\n", fn, off); }
        else if (sw == SW_U16) {
            fprintf(o, "    v.%s = rain_rd_u16_%s(src + %uu);\n", fn, es, off);
        }
        else if (sw == SW_I16) {
            fprintf(o, "    v.%s = (int16_t)rain_rd_u16_%s(src + %uu);\n", fn, es, off);
        } else if (sw == SW_U32) {
            fprintf(o, "    v.%s = rain_rd_u32_%s(src + %uu);\n", fn, es, off);
        } else if (sw == SW_I32) {
            fprintf(o, "    v.%s = (int32_t)rain_rd_u32_%s(src + %uu);\n", fn, es, off);
        } else if (sw == SW_I64) {
            fprintf(o, "    v.%s = (int64_t)rain_rd_u64_%s(src + %uu);\n", fn, es, off);
        } else if (sw == SW_F32) {
            fprintf(o, "    v.%s = rain_rd_f32_%s(src + %uu);\n", fn, es, off);
        } else if (sw == SW_F64) {
            fprintf(o, "    v.%s = rain_rd_f64_%s(src + %uu);\n", fn, es, off);
        } else {
            char fwm[128];
            c_mangle_name(fd->type_ref, fwm);
            fprintf(o, "    v.%s = rain_wire_dec_raw_%s(src + %uu);\n", fn, fwm, off);
        }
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
    fprintf(o, "    Rain_Bytes b; memset(&b, 0, sizeof(b));\n");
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
        if (!is_storage_width_type(ft)) {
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

static void emit_rain_type(FILE *o, const TypeRef *ty) {
    assert(ty != NULL);
    if (ty->fn_sig != NULL) {
        const FnTypeSig *sig = ty->fn_sig;
        fprintf(o, "fn(");
        for (uint32_t k = 0u; k < sig->param_count; k++) {
            if (k > 0u) { fprintf(o, ", "); }
            if (sig->param_modes[k] == MODE_READ) { fprintf(o, "read "); }
            else if (sig->param_modes[k] == MODE_INOUT) { fprintf(o, "inout "); }
            emit_rain_type(o, sig->param_types[k]);
        }
        fprintf(o, ") -> ");
        emit_rain_type(o, sig->ret_type);
        if ((sig->effects & EFF_PANIC) != 0u) { fprintf(o, " with Panic"); }
        return;
    }
    fprintf(o, "%s", ty->name);
    uint32_t ac = type_arg_count(ty);
    if (ac > 0u) {
        fprintf(o, "(");
        for (uint32_t k = 0u; k < ac; k++) {
            if (k > 0u) { fprintf(o, ", "); }
            emit_rain_type(o, type_arg_at(ty, k));
        }
        fprintf(o, ")");
    }
}

static void emit_iface_effects(FILE *o, const FnDef *fn) {
    if (fn->effects == 0u && !fn->uses_cown_sync && !fn->uses_scope) {
        return;
    }
    fprintf(o, " with ");
    bool first = true;
    for (const RainEffect *e = RAIN_EFFECTS; e->name != NULL; e++) {
        if ((fn->effects & e->bit) != 0u) {
            fprintf(o, "%s%s", first ? "" : ", ", e->name);
            first = false;
        }
    }
    if (fn->uses_cown_sync) {
        fprintf(o, "%sCownSync", first ? "" : ", ");
        first = false;
    }
    if (fn->uses_scope) {
        fprintf(o, "%sTaskScope", first ? "" : ", ");
    }
}

static void emit_iface_fn(FILE *o, const FnDef *fn) {
    if (fn->type_param_count > 0u && fn->src_start != NULL && fn->src_end != NULL) {
        size_t slen = (size_t)(fn->src_end - fn->src_start);
        fprintf(o, "pub %.*s\n", (int)slen, fn->src_start);
        return;
    }
    fprintf(o, "extern fn %s", fn->name);
    if (fn->region_param_count > 0u) {
        fprintf(o, "[");
        for (uint32_t r = 0u; r < fn->region_param_count; r++) {
            fprintf(o, "%s%s", r == 0u ? "" : ", ", fn->region_params[r]);
        }
        fprintf(o, "]");
    }
    fprintf(o, "(");
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        const ParamDef *pd = &fn->params[p];
        fprintf(o, "%s%s: ", p == 0u ? "" : ", ", pd->name);
        if (pd->mode == MODE_READ) { fprintf(o, "read"); }
        else if (pd->mode == MODE_INOUT) { fprintf(o, "inout"); }
        else { fprintf(o, "take"); }
        if (pd->mode_region[0] != '\0') { fprintf(o, "[%s]", pd->mode_region); }
        fprintf(o, " ");
        emit_rain_type(o, pd->type_ref);
    }
    fprintf(o, ") -> ");
    emit_rain_type(o, fn->ret_type);
    emit_iface_effects(o, fn);
    fprintf(o, "\n");
}

static void emit_iface_bounds(FILE *o, const char bounds[][RAIN_IDENT_LEN_MAX], uint32_t cnt) {
    if (cnt == 0u) { return; }
    fprintf(o, ": ");
    for (uint32_t b = 0u; b < cnt; b++) {
        fprintf(o, "%s%s", b == 0u ? "" : " + ", bounds[b]);
    }
}

static void emit_iface_derive_prefix(FILE *o, const char derives[][RAIN_IDENT_LEN_MAX],
                                     uint32_t dcnt) {
    if (dcnt == 0u) { return; }
    fprintf(o, "derive(");
    for (uint32_t i = 0u; i < dcnt; i++) {
        fprintf(o, "%s%s", i == 0u ? "" : ", ", derives[i]);
    }
    fprintf(o, ") ");
}

static void emit_iface_str_lit(FILE *o, const char *bytes, uint32_t length) {
    fputc('"', o);
    for (uint32_t i = 0u; i < length; i++) {
        unsigned char c = (unsigned char)bytes[i];
        if (c == '\\') { fputs("\\\\", o); }
        else if (c == '"') { fputs("\\\"", o); }
        else if (c == '\n') { fputs("\\n", o); }
        else if (c == '\r') { fputs("\\r", o); }
        else if (c == '\t') { fputs("\\t", o); }
        else if (c == '\0') { fputs("\\0", o); }
        else { fputc((int)c, o); }
    }
    fputc('"', o);
}

static void emit_iface_enums_consts(FILE *o, const Program *prog, bool lines) {
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        if (!ed->is_pub || strcmp(ed->origin_module, prog->module_name) != 0) { continue; }
        if (lines) { fprintf(o, "@%u\n", ed->line); }
        if (ed->type_param_count > 0u) {
            emit_iface_derive_prefix(o, ed->derives, ed->derive_count);
        }
        fprintf(o, "pub enum %s", ed->name);
        if (ed->type_param_count > 0u) {
            fprintf(o, "[");
            for (uint32_t t = 0u; t < ed->type_param_count; t++) {
                fprintf(o, "%s%s", t == 0u ? "" : ", ", ed->type_params[t]);
                emit_iface_bounds(o, ed->type_bounds[t], ed->type_bound_count[t]);
            }
            fprintf(o, "]");
        }
        fprintf(o, " {\n");
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            fprintf(o, "    %s", ed->variants[v].name);
            if (ed->variants[v].field_count > 0u) {
                fprintf(o, "(");
                for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                    if (f > 0u) { fprintf(o, ", "); }
                    emit_rain_type(o, ed->variants[v].fields[f]);
                }
                fprintf(o, ")");
            }
            fprintf(o, "%s\n", (v + 1u < ed->variant_count) ? "," : "");
        }
        fprintf(o, "}\n");
    }
    for (uint32_t i = 0u; i < prog->const_count; i++) {
        const ConstDef *cd = &prog->consts[i];
        if (!cd->is_pub || strcmp(cd->origin_module, prog->module_name) != 0) { continue; }
        if (lines) { fprintf(o, "@%u\n", cd->line); }
        if (strcmp(cd->type_ref->name, "Int") == 0) {
            if (cd->int_val == INT64_MIN) {
                fprintf(o, "pub const %s: Int = (-9223372036854775807 - 1)\n", cd->name);
            } else {
                fprintf(o, "pub const %s: Int = %lld\n", cd->name, (long long)cd->int_val);
            }
        } else if (strcmp(cd->type_ref->name, "Float64") == 0) {
            char fb[64];
            snprintf(fb, sizeof(fb), "%.17g", cd->float_val);
            bool has_dot = strchr(fb, '.') != NULL || strchr(fb, 'e') != NULL ||
                           strchr(fb, 'E') != NULL;
            fprintf(o, "pub const %s: Float64 = %s%s\n", cd->name, fb, has_dot ? "" : ".0");
        } else if (strcmp(cd->type_ref->name, "Bool") == 0) {
            fprintf(o, "pub const %s: Bool = %s\n", cd->name, cd->bool_val ? "true" : "false");
        } else if (strcmp(cd->type_ref->name, "Bytes") == 0 &&
                   cd->init != NULL && cd->init->kind == EX_STR) {
            fprintf(o, "pub const %s: Bytes = ", cd->name);
            emit_iface_str_lit(o, cd->init->u.str_lit.bytes, cd->init->u.str_lit.length);
            fputc('\n', o);
        } else if (strcmp(cd->type_ref->name, "Slice") == 0 &&
                   cd->init != NULL && cd->init->kind == EX_CALL &&
                   cd->init->u.call.arg_count == 1u &&
                   cd->init->u.call.args[0].expr->kind == EX_STR) {
            const Expr *se = cd->init->u.call.args[0].expr;
            fprintf(o, "pub const %s: Slice(static) = str_slice(", cd->name);
            emit_iface_str_lit(o, se->u.str_lit.bytes, se->u.str_lit.length);
            fputs(")\n", o);
        }
    }
}

static void emit_iface_struct_params(FILE *o, const StructDef *sd) {
    if (sd->generic_param_count > 0u) {
        fprintf(o, "[");
        uint32_t ti = 0u;
        uint32_t ri = 0u;
        for (uint32_t g = 0u; g < sd->generic_param_count; g++) {
            if (sd->generic_is_type[g]) {
                uint32_t idx = ti++;
                fprintf(o, "%s%s", g == 0u ? "" : ", ", sd->type_params[idx]);
                emit_iface_bounds(o, sd->type_bounds[idx], sd->type_bound_count[idx]);
            } else {
                fprintf(o, "%s%s", g == 0u ? "" : ", ", sd->region_params[ri++]);
            }
        }
        fprintf(o, "]");
    } else if (sd->type_param_count > 0u || sd->region_param_count > 0u) {
        fprintf(o, "[");
        uint32_t emitted = 0u;
        for (uint32_t t = 0u; t < sd->type_param_count; t++) {
            fprintf(o, "%s%s", emitted++ == 0u ? "" : ", ", sd->type_params[t]);
            emit_iface_bounds(o, sd->type_bounds[t], sd->type_bound_count[t]);
        }
        for (uint32_t r = 0u; r < sd->region_param_count; r++) {
            fprintf(o, "%s%s", emitted++ == 0u ? "" : ", ", sd->region_params[r]);
        }
        fprintf(o, "]");
    }
}

static bool iface_type_is_visible(const Program *prog, const TypeRef *ty, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL && !sd->is_pub && strcmp(sd->origin_module, prog->module_name) == 0) {
        return false;
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL && !ed->is_pub && strcmp(ed->origin_module, prog->module_name) == 0) {
        return false;
    }
    uint32_t ac = type_arg_count(ty);
    for (uint32_t i = 0u; i < ac; i++) {
        if (!iface_type_is_visible(prog, type_arg_at(ty, i), depth + 1u)) { return false; }
    }
    return true;
}

static bool iface_impl_is_exportable(const Program *prog, const ImplDef *id) {
    if (strcmp(id->origin_module, prog->module_name) != 0) { return false; }
    const TraitDef *td = find_trait_def(prog, id->trait_name);
    if (td != NULL && !td->is_pub && strcmp(td->origin_module, prog->module_name) == 0) {
        return false;
    }
    return iface_type_is_visible(prog, id->target_type, 0u);
}

static void emit_iface_derived_impls(FILE *o, const Program *prog) {
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        if (!sd->is_pub || sd->type_param_count > 0u || sd->region_param_count > 0u ||
            strcmp(sd->origin_module, prog->module_name) != 0) { continue; }
        for (uint32_t d = 0u; d < sd->derive_count; d++) {
            const char *tr = sd->derives[d];
            if (strcmp(tr, "Eq") == 0) {
                fprintf(o, "impl Eq for %s {\n    extern fn eq(a: read %s, b: read %s) -> Bool\n"
                           "}\n", sd->name, sd->name, sd->name);
            } else if (strcmp(tr, "Hash") == 0) {
                fprintf(o, "impl Hash for %s {\n    extern fn hash(a: read %s) -> Int\n}\n",
                        sd->name, sd->name);
            } else if (strcmp(tr, "Ord") == 0) {
                fprintf(o, "impl Ord for %s {\n    extern fn cmp(a: read %s, b: read %s) -> Int\n"
                           "}\n", sd->name, sd->name, sd->name);
            }
        }
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        if (!ed->is_pub || ed->type_param_count > 0u ||
            strcmp(ed->origin_module, prog->module_name) != 0) { continue; }
        for (uint32_t d = 0u; d < ed->derive_count; d++) {
            const char *tr = ed->derives[d];
            if (strcmp(tr, "Eq") == 0) {
                fprintf(o, "impl Eq for %s {\n    extern fn eq(a: read %s, b: read %s) -> Bool\n"
                           "}\n", ed->name, ed->name, ed->name);
            } else if (strcmp(tr, "Hash") == 0) {
                fprintf(o, "impl Hash for %s {\n    extern fn hash(a: read %s) -> Int\n}\n",
                        ed->name, ed->name);
            } else if (strcmp(tr, "Ord") == 0) {
                fprintf(o, "impl Ord for %s {\n    extern fn cmp(a: read %s, b: read %s) -> Int\n"
                           "}\n", ed->name, ed->name, ed->name);
            }
        }
    }
}

static void emit_iface_traits_impls(FILE *o, const Program *prog, bool lines) {
    for (uint32_t i = 0u; i < prog->trait_count; i++) {
        const TraitDef *td = &prog->traits[i];
        if (!td->is_pub || td->origin_module[0] == '\0' ||
            strcmp(td->origin_module, prog->module_name) != 0) {
            continue;
        }
        if (lines) { fprintf(o, "@%u\n", td->line); }
        fprintf(o, "pub trait %s {\n", td->name);
        for (uint32_t m = 0u; m < td->method_count; m++) {
            const FnDef *fn = &td->methods[m];
            fprintf(o, "    fn %s", fn->name);
            if (fn->region_param_count > 0u) {
                fprintf(o, "[");
                for (uint32_t r = 0u; r < fn->region_param_count; r++) {
                    fprintf(o, "%s%s", r == 0u ? "" : ", ", fn->region_params[r]);
                }
                fprintf(o, "]");
            }
            fprintf(o, "(");
            for (uint32_t p = 0u; p < fn->param_count; p++) {
                const ParamDef *pd = &fn->params[p];
                const char *ms = pd->mode == MODE_READ ? "read"
                               : (pd->mode == MODE_INOUT ? "inout" : "take");
                fprintf(o, "%s%s: %s", p == 0u ? "" : ", ", pd->name, ms);
                if (pd->mode_region[0] != '\0') { fprintf(o, "[%s]", pd->mode_region); }
                fprintf(o, " ");
                emit_rain_type(o, pd->type_ref);
            }
            fprintf(o, ") -> ");
            emit_rain_type(o, fn->ret_type);
            emit_iface_effects(o, fn);
            fprintf(o, "\n");
        }
        fprintf(o, "}\n");
    }
    emit_iface_derived_impls(o, prog);
    for (uint32_t i = 0u; i < prog->impl_count; i++) {
        const ImplDef *id = &prog->impls[i];
        if (!iface_impl_is_exportable(prog, id)) { continue; }
        fprintf(o, "impl %s for ", id->trait_name);
        emit_rain_type(o, id->target_type);
        fprintf(o, " {\n");
        for (uint32_t m = 0u; m < id->method_count; m++) {
            fprintf(o, "    ");
            emit_iface_fn(o, &id->methods[m]);
        }
        fprintf(o, "}\n");
    }
}

bool emit_iface(const Program *prog, const char *out_path, const char *debug_path, DiagList *dl) {
    assert(prog != NULL);
    assert(dl != NULL);
    FILE *o = (out_path != NULL) ? fopen(out_path, "wb") : stdout;
    if (o == NULL) {
        diag_add(dl, "R901", 1u, 1u, "cannot open output interface file", "check output path");
        return false;
    }
    bool lines = debug_path != NULL;
    if (lines) { fprintf(o, "@%zu\n%s\n@1\n", strlen(debug_path), debug_path); }
    if (prog->module_name[0] != '\0') {
        fprintf(o, "module %s\n", prog->module_name);
    }
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        if (!sd->is_pub || strcmp(sd->origin_module, prog->module_name) != 0) { continue; }
        if (lines) { fprintf(o, "@%u\n", sd->line); }
        if (sd->type_param_count > 0u || sd->region_param_count > 0u) {
            emit_iface_derive_prefix(o, sd->derives, sd->derive_count);
        }
        const char *k = (sd->wire_endian == WIRE_LE) ? "wire(le) "
                      : (sd->wire_endian == WIRE_BE) ? "wire(be) "
                      : (sd->kind == SK_VALUE) ? "value "
                      : (sd->kind == SK_LINEAR) ? "linear "
                      : (sd->kind == SK_ARENA) ? "arena " : "";
        fprintf(o, "pub %sstruct %s", k, sd->name);
        emit_iface_struct_params(o, sd);
        fprintf(o, " {\n");
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            fprintf(o, "    %s: ", sd->fields[f].name);
            emit_rain_type(o, sd->fields[f].type_ref);
            fprintf(o, "%s\n", (f + 1u < sd->field_count) ? "," : "");
        }
        fprintf(o, "}\n");
    }
    emit_iface_enums_consts(o, prog, lines);
    emit_iface_traits_impls(o, prog, lines);
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (!fn->is_pub || fn->is_extern || fn->gen_base[0] != '\0' ||
            strncmp(fn->name, "__impl_", 7u) == 0 ||
            strcmp(fn->name, "main") == 0 || strcmp(fn->origin_module, prog->module_name) != 0) {
            continue;
        }
        if (lines) { fprintf(o, "@%u\n", fn->line); }
        emit_iface_fn(o, fn);
    }
    if (out_path != NULL) { fclose(o); }
    return true;
}
