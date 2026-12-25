#include "rainc.h"
#include "builtin_reg.h"
#include <stdio.h>
#include <string.h>

typedef enum {
    MG_VAL = 0,
    MG_COWN,
    MG_CAP,
    MG_DROP
} ManagedKind;

typedef struct {
    bool is_cown;
    char ctype[128];
    char closer[160];
} CleanupTramp;

enum {
    RAIN_CLOSURE_SPEC_MAX = 64u,
    RAIN_LREF_BUF = 512
};

typedef struct {
    char var[96];
    char closer[160];
    ManagedKind kind;
    bool is_errdefer;
    uint32_t arm_id;
    uint32_t cap_id;
    uint32_t cu_mark;
    uint32_t tramp_id;
} ManagedSlot;

typedef struct {
    const FnDef *callee;
    const Expr *call;
    uint64_t arguments;
    uint32_t id;
} ClosureSpec;

typedef struct {
    const char *name;
    char ident[96];
    bool is_ptr;
    uint32_t errdefer_arm_id;
} LocalBinding;

typedef enum {
    EY_WHEN = 0,
    EY_ISO,
    EY_BRANCH
} EmitYieldMode;

typedef struct {
    RainArena *arena;
    const Program *prog;
    DiagList *dl;
    FILE *out;
    uint32_t tmp_id;
    const FnDef *cur_fn;
    ManagedSlot *managed;
    uint32_t managed_count;
    uint32_t managed_cap;
    LocalBinding *locals;
    uint32_t local_count;
    uint32_t local_cap;
    uint32_t *when_lock_ids;
    bool *when_lock_single;
    uint32_t when_lock_count;
    uint32_t when_lock_cap;
    uint32_t when_arm_id;
    char when_yield_var[RAIN_IDENT_LEN_MAX];
    uint32_t when_saved_managed;
    uint32_t iso_id;
    char iso_yield_var[RAIN_IDENT_LEN_MAX];
    char iso_yield_ct[128];
    uint32_t iso_saved_managed;
    uint32_t branch_id;
    char branch_yield_var[RAIN_IDENT_LEN_MAX];
    uint32_t branch_saved_managed;
    EmitYieldMode yield_mode;
    uint32_t loop_managed_base[RAIN_AST_DEPTH_MAX];
    uint32_t loop_ids[RAIN_AST_DEPTH_MAX];
    uint32_t loop_depth;
    uint32_t spawn_seq;
    uint32_t scope_id;
    uint32_t closure_seq;
    ClosureSpec closure_specs[RAIN_CLOSURE_SPEC_MAX];
    uint32_t closure_spec_count;
    const ClosureSpec *closure_spec;
    const char *src_path;
    bool emit_lines;
    CleanupTramp *tramps;
    uint32_t tramp_count;
    uint32_t tramp_cap;
} Emitter;

static const ClosureSpec *find_closure_spec(const Emitter *em, const Expr *e) {
    for (uint32_t i = 0u; i < em->closure_spec_count; i++) {
        if (em->closure_specs[i].call == e) { return &em->closure_specs[i]; }
    }
    return NULL;
}

static bool closure_spec_has(const ClosureSpec *spec, uint32_t index) {
    assert(index < RAIN_ARG_COUNT_MAX);
    return spec != NULL && ((spec->arguments >> index) & UINT64_C(1)) != 0u;
}

static void emit_line_directive(Emitter *em, uint32_t line) {
    if (!em->emit_lines || em->src_path == NULL || line == 0u) {
        return;
    }
    fprintf(em->out, "#line %u \"", line);
    for (const char *p = em->src_path; *p != '\0'; p++) {
        if ((unsigned char)*p < 32u) {
            fprintf(em->out, "\\%03o", (unsigned)(unsigned char)*p);
            continue;
        }
        if (*p == '\\' || *p == '"') { fputc('\\', em->out); }
        fputc(*p, em->out);
    }
    fprintf(em->out, "\"\n");
}

static const LocalBinding *lookup_local(const Emitter *em, const char *name) {
    for (uint32_t i = em->local_count; i > 0u; i--) {
        if (strcmp(em->locals[i - 1u].name, name) == 0) { return &em->locals[i - 1u]; }
    }
    return NULL;
}

static void push_local_slot(Emitter *em, const char *name, const char *ident, bool is_ptr) {
    assert(em != NULL);
    if (em->local_count >= em->local_cap) {
        LocalBinding *next = (LocalBinding *)arena_grow_array(
            em->arena, em->locals, em->local_count, &em->local_cap,
            sizeof(LocalBinding), RAIN_TABLE_HARD_MAX);
        assert(next != NULL);
        em->locals = next;
    }
    LocalBinding *b = &em->locals[em->local_count++];
    b->name = name;
    b->is_ptr = is_ptr;
    b->errdefer_arm_id = 0u;
    snprintf(b->ident, sizeof(b->ident), "%s", ident);
}

static LocalBinding *resolve_local_mut(Emitter *em, const char *name) {
    for (uint32_t i = em->local_count; i > 0u; i--) {
        if (strcmp(em->locals[i - 1u].name, name) == 0) { return &em->locals[i - 1u]; }
    }
    assert(false);
    return NULL;
}

static void bind_local(Emitter *em, const char *name, bool is_ptr, char ident[96]) {
    assert(em != NULL);
    if (lookup_local(em, name) == NULL) { c_safe_ident(name, ident); }
    else { snprintf(ident, 96, "rk_bind_%u", ++em->tmp_id); }
    push_local_slot(em, name, ident, is_ptr);
}

static const LocalBinding *resolve_local(const Emitter *em, const char *name) {
    const LocalBinding *b = lookup_local(em, name);
    assert(b != NULL);
    return b;
}

static uint32_t find_or_add_tramp(Emitter *em, bool is_cown, const char *ctype,
                                  const char *closer) {
    for (uint32_t i = 0u; i < em->tramp_count; i++) {
        if (em->tramps[i].is_cown == is_cown &&
            strcmp(em->tramps[i].ctype, ctype) == 0 &&
            strcmp(em->tramps[i].closer, closer) == 0) {
            return i;
        }
    }
    if (em->tramp_count >= em->tramp_cap) {
        CleanupTramp *next = (CleanupTramp *)arena_grow_array(
            em->arena, em->tramps, em->tramp_count, &em->tramp_cap,
            sizeof(CleanupTramp), RAIN_TABLE_HARD_MAX);
        if (next == NULL) {
            if (em->dl != NULL && em->dl->count == 0u) {
                diag_add(em->dl, "R003", 1u, 1u, "too many distinct cleanup trampolines in module",
                         "reduce distinct managed resource closer types");
            }
            return 0u;
        }
        em->tramps = next;
    }
    uint32_t id = em->tramp_count++;
    em->tramps[id].is_cown = is_cown;
    strncpy(em->tramps[id].ctype, ctype, sizeof(em->tramps[id].ctype) - 1u);
    strncpy(em->tramps[id].closer, closer, sizeof(em->tramps[id].closer) - 1u);
    return id;
}

static uint32_t claim_managed_slot(Emitter *em, uint32_t line) {
    if (em->managed_count >= em->managed_cap) {
        ManagedSlot *next = (ManagedSlot *)arena_grow_array(
            em->arena, em->managed, em->managed_count, &em->managed_cap,
            sizeof(ManagedSlot), RAIN_TABLE_HARD_MAX);
        if (next == NULL) {
            if (em->dl != NULL && em->dl->count == 0u) {
                diag_add(em->dl, "R003", line, 1u,
                         "too many active managed cleanups/drops in function",
                         "split function into smaller helpers");
            }
            return UINT32_MAX;
        }
        em->managed = next;
    }
    uint32_t idx = em->managed_count++;
    memset(&em->managed[idx], 0, sizeof(em->managed[idx]));
    return idx;
}

static void emit_managed_one_mode(FILE *o, const Emitter *em, uint32_t idx, bool is_err_exit) {
    const ManagedSlot *ms = &em->managed[idx];
    fprintf(o, "    rain_cleanup_pop_to(rk_cleanup_mark_%u);\n", ms->cu_mark);
    if (ms->is_errdefer) {
        if (is_err_exit) {
            fprintf(o, "    if (_ed_arm_%u) { _ed_arm_%u = false; rain_cu_t_%u(&%s); }\n",
                    ms->arm_id, ms->arm_id, ms->tramp_id, ms->var);
        }
        return;
    }
    if (ms->kind == MG_CAP) {
        fprintf(o, "    g_rain_caps = _prev_caps_%u;\n", ms->cap_id);
    } else if (ms->kind == MG_DROP) {
        fprintf(o, "    %s(&%s);\n", ms->closer, ms->var);
    } else if (ms->kind == MG_COWN) {
        fprintf(o, "    rain_cown_hdr_destroy(&%s.hdr.mu);\n", ms->var);
        if (ms->closer[0] != '\0') {
            if (strncmp(ms->closer, "rain_drop_", 10u) == 0) {
                fprintf(o, "    %s(&%s.val);\n", ms->closer, ms->var);
            } else {
                fprintf(o, "    %s(%s.val);\n", ms->closer, ms->var);
            }
        }
    } else {
        fprintf(o, "    rain_cu_t_%u(&%s);\n", ms->tramp_id, ms->var);
    }
}

static void emit_managed_one(FILE *o, const Emitter *em, uint32_t idx) {
    emit_managed_one_mode(o, em, idx, false);
}

static uint32_t push_drop_managed(Emitter *em, const char *cvar, const TypeRef *ty) {
    if (!type_needs_drop(em->prog, ty, 0u)) { return 0u; }
    uint32_t idx = claim_managed_slot(em, 1u);
    if (idx == UINT32_MAX) { return em->managed_count; }
    char mn[128];
    c_mangle_name(ty, mn);
    uint32_t cm = ++em->tmp_id;
    fprintf(em->out, "    uint32_t rk_cleanup_mark_%u = rain_cleanup_push(rain_cu_drop_%s, &%s);\n",
            cm, mn, cvar);
    ManagedSlot *ms = &em->managed[idx];
    snprintf(ms->var, sizeof(ms->var), "%s", cvar);
    snprintf(ms->closer, sizeof(ms->closer), "rain_drop_%s", mn);
    ms->kind = MG_DROP;
    ms->cu_mark = cm;
    return em->managed_count;
}

static void pop_managed_to(Emitter *em, uint32_t target) {
    while (em->managed_count > target) {
        em->managed_count -= 1u;
        emit_managed_one(em->out, em, em->managed_count);
    }
}

static void emit_managed_down_to(Emitter *em, uint32_t target) {
    for (uint32_t i = em->managed_count; i > target; i--) {
        emit_managed_one(em->out, em, i - 1u);
    }
}

static void emit_managed_cleanups_mode(Emitter *em, bool is_err_exit) {
    assert(em != NULL);
    assert(em->managed_count <= em->managed_cap);
    for (uint32_t i = em->when_lock_count; i > 0u; i--) {
        uint32_t lid = em->when_lock_ids[i - 1u];
        fprintf(em->out, "    rain_cleanup_pop_to(_wcm_%u);\n", lid);
        if (em->when_lock_single[i - 1u]) {
            fprintf(em->out, "    rain_cown_unlock_one_hdr(_wh1_%u);\n", lid);
        } else {
            fprintf(em->out, "    rain_cown_release_all(_wl_%u, _wn_%u);\n", lid, lid);
        }
    }
    for (uint32_t i = em->managed_count; i > 0u; i--) {
        emit_managed_one_mode(em->out, em, i - 1u, is_err_exit);
    }
}

static const char *binary_c_op(TokKind op) {
    switch (op) {
        case TK_PLUS: return "+";
        case TK_MINUS: return "-";
        case TK_STAR: return "*";
        case TK_SLASH: return "/";
        case TK_PERCENT: return "%";
        case TK_EQEQ: return "==";
        case TK_BANGEQ: return "!=";
        case TK_LT: return "<";
        case TK_GT: return ">";
        case TK_LE: return "<=";
        case TK_GE: return ">=";
        case TK_AND: return "&&";
        case TK_OR: return "||";
        default: assert(false); return "+";
    }
}

static uint8_t decode_rain_byte(const char *s, uint32_t len, uint32_t *idx) {
    uint32_t i = *idx;
    if (s[i] == '\\' && i + 1u < len) {
        char e = s[i + 1u];
        *idx = i + 2u;
        if (e == 'n') { return (uint8_t)'\n'; }
        if (e == 'r') { return (uint8_t)'\r'; }
        if (e == 't') { return (uint8_t)'\t'; }
        if (e == '\\') { return (uint8_t)'\\'; }
        if (e == '"') { return (uint8_t)'"'; }
        if (e == '0') { return 0u; }
        return (uint8_t)e;
    }
    *idx = i + 1u;
    return (uint8_t)s[i];
}

static uint32_t emit_c_str_lit(FILE *o, const char *s, uint32_t raw_len) {
    assert(o != NULL);
    fputc('"', o);
    uint32_t i = 0u;
    uint32_t n = 0u;
    while (i < raw_len) {
        uint8_t b = decode_rain_byte(s, raw_len, &i);
        n += 1u;
        if (b == '\\') { fputs("\\\\", o); }
        else if (b == '"') { fputs("\\\"", o); }
        else if (b == '\n') { fputs("\\n", o); }
        else if (b == '\r') { fputs("\\r", o); }
        else if (b == '\t') { fputs("\\t", o); }
        else if (b < 0x20u || b >= 0x7fu || b == '?') { fprintf(o, "\\%03o", (unsigned)b); }
        else { fputc((int)b, o); }
    }
    fputc('"', o);
    return n;
}

static void emit_typed_int_c_lit(FILE *o, const TypeRef *ty, rain_i128 v) {
    assert(o != NULL);
    StorageWidth sw = wire_field_storage_width(ty);
    switch (sw) {
        case SW_U8:  fprintf(o, "(uint8_t)%uu", (unsigned)(uint8_t)v); return;
        case SW_U16: fprintf(o, "(uint16_t)%uu", (unsigned)(uint16_t)v); return;
        case SW_U32: fprintf(o, "%uu", (unsigned)(uint32_t)v); return;
        case SW_U64: fprintf(o, "%lluULL", (unsigned long long)(uint64_t)v); return;
        case SW_I8:  fprintf(o, "(int8_t)%d", (int)(int8_t)v); return;
        case SW_I16: fprintf(o, "(int16_t)%d", (int)(int16_t)v); return;
        case SW_I32:
            if (v == -2147483648LL) { fputs("INT32_MIN", o); }
            else { fprintf(o, "(int32_t)%d", (int)(int32_t)v); }
            return;
        default:
            if (v == (rain_i128)INT64_MIN) { fputs("INT64_MIN", o); }
            else { fprintf(o, "%lldLL", (long long)(int64_t)v); }
            return;
    }
}

static const char *int_unsigned_c_type(const TypeRef *ty) {
    switch (int_scalar_bits(ty)) {
        case 8u:  return "uint8_t";
        case 16u: return "uint16_t";
        case 32u: return "uint32_t";
        default:  return "uint64_t";
    }
}

static const char *signed_min_c_macro(const TypeRef *ty) {
    switch (int_scalar_bits(ty)) {
        case 8u:  return "INT8_MIN";
        case 16u: return "INT16_MIN";
        case 32u: return "INT32_MIN";
        default:  return "INT64_MIN";
    }
}

static void emit_const_array_c_val(FILE *o, const Program *prog, const Expr *el,
                                   const TypeRef *ty) {
    if (is_int_scalar_type(ty)) {
        rain_i128 iv = 0;
        (void)eval_const_int_typed(prog, el, ty, &iv);
        emit_typed_int_c_lit(o, ty, iv);
    } else if (is_float_scalar_type(ty)) {
        double fv = 0.0;
        (void)eval_const_float(prog, el, &fv);
        if (strcmp(ty->name, "f32") == 0) { fprintf(o, "%af", (double)(float)fv); }
        else { fprintf(o, "%a", fv); }
    } else if (strcmp(ty->name, "Bool") == 0) {
        bool bv = (el->kind == EX_BOOL) ? el->u.bool_value : false;
        if (el->kind == EX_TYPE_ARG || el->kind == EX_VAR) {
            const char *nm = (el->kind == EX_TYPE_ARG) ? el->u.type_arg_name : el->u.var_name;
            const ConstDef *sub = find_const_def(prog, nm);
            if (sub != NULL) { bv = sub->bool_val; }
        }
        fputs(bv ? "true" : "false", o);
    } else if (is_array_type(ty)) {
        if (el->kind == EX_TYPE_ARG || el->kind == EX_VAR) {
            const char *nm = (el->kind == EX_TYPE_ARG) ? el->u.type_arg_name : el->u.var_name;
            const ConstDef *sub = find_const_def(prog, nm);
            if (sub != NULL && sub->init != NULL) {
                emit_const_array_c_val(o, prog, sub->init, ty);
                return;
            }
        }
        uint32_t alen = array_type_len(ty);
        fputs("{ .data = { ", o);
        for (uint32_t k = 0u; k < alen; k++) {
            if (k > 0u) { fputs(", ", o); }
            const Expr *item = (el->kind == EX_ARRAY_REPEAT) ? el->u.array_repeat.value
                                                             : el->u.array_lit.elems[k];
            emit_const_array_c_val(o, prog, item, ty->arg0);
        }
        fputs(" } }", o);
    }
}

static void emit_array_constants(FILE *o, const Program *prog) {
    for (uint32_t i = 0u; i < prog->const_count; i++) {
        const ConstDef *cd = &prog->consts[i];
        if (!is_array_type(cd->type_ref) || cd->init == NULL) { continue; }
        char ct[128];
        c_type_name(cd->type_ref, ct);
        fprintf(o, "static const %s rk_arr_const_%u = ", ct, i);
        emit_const_array_c_val(o, prog, cd->init, cd->type_ref);
        fputs(";\n", o);
    }
}

static void emit_bytes_constants(FILE *o, const Program *prog) {
    enum { inline_max = 23u };
    fprintf(o, "_Static_assert(RAIN_BYTES_SSO_MAX == %uu, \"Bytes constant layout\");\n",
            inline_max);
    for (uint32_t i = 0u; i < prog->const_count; i++) {
        const ConstDef *cd = &prog->consts[i];
        if (strcmp(cd->type_ref->name, "Bytes") != 0) { continue; }
        assert(cd->init->kind == EX_STR);
        const char *raw = cd->init->u.str_lit.bytes;
        uint32_t size = cd->init->u.str_lit.length;
        uint32_t len = 0u;
        for (uint32_t j = 0u; j < size; len++) { (void)decode_rain_byte(raw, size, &j); }
        fprintf(o, "static const Rain_Bytes rk_const_%u = { ", i);
        if (len <= inline_max) {
            fprintf(o, ".u.inl = ");
            emit_c_str_lit(o, raw, size);
            fprintf(o, ", .tag = %uu };\n", len);
        } else {
            fprintf(o, ".u.heap = { .ptr = (uint8_t *)");
            emit_c_str_lit(o, raw, size);
            fprintf(o, ", .len = %uu, .cap = %uu }, .tag = RAIN_BYTES_HEAP_TAG };\n", len, len);
        }
    }
}

static void emit_raw_c_str(FILE *o, const char *s, uint32_t raw_len, bool escaped) {
    assert(o != NULL);
    fputc('"', o);
    uint32_t i = 0u;
    while (i < raw_len) {
        uint8_t b = escaped ? decode_rain_byte(s, raw_len, &i) : (uint8_t)s[i++];
        if (b == '\\') { fputs("\\\\", o); }
        else if (b == '"') { fputs("\\\"", o); }
        else if (b == '\n') { fputs("\\n", o); }
        else if (b == '\r') { fputs("\\r", o); }
        else if (b == '\t') { fputs("\\t", o); }
        else if (b < 0x20u || b >= 0x7fu || b == '?') { fprintf(o, "\\%03o", (unsigned)b); }
        else { fputc((int)b, o); }
    }
    fputc('"', o);
}

static void emit_json_c_str(FILE *o, const char *s, uint32_t raw_len, bool escaped) {
    assert(o != NULL);
    fputc('"', o);
    uint32_t i = 0u;
    while (i < raw_len) {
        uint8_t b = escaped ? decode_rain_byte(s, raw_len, &i) : (uint8_t)s[i++];
        if (b == '"') { fputs("\\\\\\\"", o); }
        else if (b == '\\') { fputs("\\\\\\\\", o); }
        else if (b == '\n') { fputs("\\\\n", o); }
        else if (b == '\r') { fputs("\\\\r", o); }
        else if (b == '\t') { fputs("\\\\t", o); }
        else if (b < 0x20u || b == 0x7fu) { fprintf(o, "\\\\u%04x", (unsigned)b); }
        else if (b == '?') { fprintf(o, "\\%03o", (unsigned)b); }
        else { fputc((int)b, o); }
    }
    fputc('"', o);
}

static void emit_expr(Emitter *em, const Expr *e, char out_var[RAIN_IDENT_LEN_MAX]);
static void emit_lvalue_ref(Emitter *em, const Expr *lhs, char out[RAIN_LREF_BUF],
                            bool *out_is_u8);

static bool is_lvalue_addr_expr(const Program *prog, const Expr *e) {
    if (e == NULL) { return false; }
    if (e->kind == EX_VAR) { return !e->is_const_ref; }
    if (e->kind == EX_INDEX) {
        const TypeRef *bt = e->u.index_expr.base->resolved_type;
        if (bt == NULL) { return false; }
        if (!is_array_type(bt) && strcmp(bt->name, "List") != 0 &&
            strcmp(bt->name, "Arena") != 0 && strcmp(bt->name, "FrozenArena") != 0) {
            return false;
        }
        return is_lvalue_addr_expr(prog, e->u.index_expr.base);
    }
    if (e->kind == EX_FIELD) {
        if (e->u.field.base->resolved_type != NULL &&
            strcmp(e->u.field.base->resolved_type->name, "WireView") == 0) {
            return false;
        }
        return is_lvalue_addr_expr(prog, e->u.field.base);
    }
    return false;
}

static void emit_var_or_addr(Emitter *em, const Expr *arg_expr, char out[RAIN_LREF_BUF]) {
    if ((arg_expr->is_const_ref || arg_expr->kind == EX_TYPE_ARG) &&
        (strcmp(arg_expr->resolved_type->name, "Bytes") == 0 ||
         is_array_type(arg_expr->resolved_type))) {
        const char *name = arg_expr->kind == EX_VAR ? arg_expr->u.var_name :
                                                      arg_expr->u.type_arg_name;
        const ConstDef *cd = find_const_def(em->prog, name);
        assert(cd != NULL);
        const char *pfx = is_array_type(arg_expr->resolved_type) ? "&rk_arr_const_" : "&rk_const_";
        snprintf(out, RAIN_LREF_BUF, "%s%u", pfx, (uint32_t)(cd - em->prog->consts));
        return;
    }
    if (arg_expr->kind == EX_VAR && !arg_expr->is_const_ref) {
        const LocalBinding *b = resolve_local(em, arg_expr->u.var_name);
        const char *vn = b->ident;
        if (b->is_ptr) {
            snprintf(out, RAIN_LREF_BUF, "%s", vn);
        } else {
            snprintf(out, RAIN_LREF_BUF, "&%s", vn);
        }
        return;
    }
    if ((arg_expr->kind == EX_FIELD || arg_expr->kind == EX_INDEX) &&
        is_lvalue_addr_expr(em->prog, arg_expr)) {
        char lref[RAIN_LREF_BUF];
        bool u8 = false;
        emit_lvalue_ref(em, arg_expr, lref, &u8);
        snprintf(out, RAIN_LREF_BUF, "&(%s)", lref);
        return;
    }
    char tmp[RAIN_IDENT_LEN_MAX];
    emit_expr(em, arg_expr, tmp);
    if (arg_expr->resolved_type != NULL && type_needs_drop(em->prog, arg_expr->resolved_type, 0u)) {
        push_drop_managed(em, tmp, arg_expr->resolved_type);
    }
    snprintf(out, RAIN_LREF_BUF, "&%s", tmp);
}

static uint32_t stage_operand(Emitter *em, const Expr *e, bool later, char *value) {
    emit_expr(em, e, value);
    return later ? push_drop_managed(em, value, e->resolved_type) : 0u;
}

static void transfer_operand(Emitter *em, uint32_t guard, const TypeRef *ty, char *value) {
    if (guard == 0u) { return; }
    assert(guard <= em->managed_count);
    assert(strcmp(em->managed[guard - 1u].var, value) == 0);
    if (guard == em->managed_count) {
        uint32_t cm = em->managed[--em->managed_count].cu_mark;
        fprintf(em->out, "    rain_cleanup_pop_to(rk_cleanup_mark_%u);\n", cm);
    } else {
        char ct[128];
        c_type_name(ty, ct);
        uint32_t id = ++em->tmp_id;
        fprintf(em->out, "    %s _t%u = %s; rain_mem_set(&%s, 0, sizeof(%s));\n", ct, id,
                value, value, value);
        snprintf(value, RAIN_IDENT_LEN_MAX, "_t%u", id);
    }
}

static void emit_capture_frame(Emitter *em, const ClosureData *cd, char env[RAIN_LREF_BUF]);

static void emit_call_map_access(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const Expr *me = e->u.call.args[0].expr;
    const Expr *ke = e->u.call.args[1].expr;
    const Expr *fe = e->u.call.args[2].expr;
    const TypeRef *mty = me->resolved_type;
    assert(mty != NULL);
    assert(mty->arg0 != NULL);
    assert(mty->arg1 != NULL);
    char sfx[128];
    char mv[RAIN_LREF_BUF];
    char kv[RAIN_LREF_BUF];
    char fvar[RAIN_IDENT_LEN_MAX] = "";
    c_map_mangle_suffix(mty->arg0, mty->arg1, sfx);
    emit_var_or_addr(em, me, mv);
    emit_var_or_addr(em, ke, kv);
    bool direct_clos = (fe->kind == EX_CLOSURE);
    if (!direct_clos) { emit_expr(em, fe, fvar); }
    uint32_t pid = ++em->tmp_id;
    fprintf(o, "    %s %s = {0};\n", ct, out_var);
    fprintf(o, "    RainTableProbe _mp_%u = rain_map_probe_%s(%s, %s);\n", pid, sfx, mv, kv);
    fprintf(o, "    if (!_mp_%u.found) {\n", pid);
    fprintf(o, "        %s.is_ok = false; %s.err = 1;\n", out_var, out_var);
    fprintf(o, "    } else {\n        %s.is_ok = true;\n", out_var);
    if (direct_clos) {
        char cenv[RAIN_LREF_BUF];
        emit_capture_frame(em, fe->u.closure, cenv);
        fprintf(o, "        %s.ok = rain_clos_%u(%s, &(%s)->entries[_mp_%u.idx].val);\n",
                out_var, fe->u.closure->emit_id, cenv, mv, pid);
    } else {
        fprintf(o, "        %s.ok = (%s).fn((%s).ctx, &(%s)->entries[_mp_%u.idx].val);\n",
                out_var, fvar, fvar, mv, pid);
    }
    fprintf(o, "    }\n");
}

static void emit_call_map_err(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const Expr *a0e = e->u.call.args[0].expr;
    const Expr *a1e = e->u.call.args[1].expr;
    char a0[RAIN_IDENT_LEN_MAX];
    char fvar[RAIN_IDENT_LEN_MAX] = "";
    bool direct_clos = (a1e->kind == EX_CLOSURE);
    bool direct_fn = (a1e->kind == EX_FN_REF);
    if (!direct_clos && !direct_fn) {
        uint32_t guard = stage_operand(em, a0e, true, a0);
        emit_expr(em, a1e, fvar);
        transfer_operand(em, guard, a0e->resolved_type, a0);
    } else {
        emit_expr(em, a0e, a0);
    }
    fprintf(o, "    %s %s = {0};\n", ct, out_var);
    fprintf(o, "    if (%s.is_ok) {\n", a0);
    fprintf(o, "        %s.is_ok = true;\n        %s.ok = %s.ok;\n", out_var, out_var, a0);
    fprintf(o, "    } else {\n        %s.is_ok = false;\n", out_var);
    if (direct_clos) {
        char cenv[RAIN_LREF_BUF];
        emit_capture_frame(em, a1e->u.closure, cenv);
        fprintf(o, "        %s.err = rain_clos_%u(%s, %s.err);\n",
                out_var, a1e->u.closure->emit_id, cenv, a0);
    } else if (direct_fn) {
        char sym[160];
        c_fn_symbol(em->prog, a1e->u.fn_ref.mod_name, a1e->u.fn_ref.fn_name, sym);
        fprintf(o, "        %s.err = %s(%s.err);\n", out_var, sym, a0);
    } else {
        fprintf(o, "        %s.err = (%s).fn((%s).ctx, %s.err);\n", out_var, fvar, fvar, a0);
    }
    fprintf(o, "    }\n");
}

static void emit_call_unwrap_or(Emitter *em, const Expr *e, const char *ct,
                                const char *out_var, bool is_ok_u) {
    FILE *o = em->out;
    char a0[RAIN_IDENT_LEN_MAX];
    char a1[RAIN_IDENT_LEN_MAX];
    const TypeRef *rty = e->u.call.args[0].expr->resolved_type;
    uint32_t guard = stage_operand(em, e->u.call.args[0].expr, true, a0);
    emit_expr(em, e->u.call.args[1].expr, a1);
    transfer_operand(em, guard, rty, a0);
    bool d_def = type_needs_drop(em->prog, e->resolved_type, 0u);
    bool d_other = rty != NULL &&
        type_needs_drop(em->prog, is_ok_u ? rty->arg1 : rty->arg0, 0u);
    fprintf(o, "    %s %s;\n", ct, out_var);
    fprintf(o, "    if (%s%s.is_ok) {\n        %s = %s.%s;\n",
            is_ok_u ? "" : "!", a0, out_var, a0, is_ok_u ? "ok" : "err");
    if (d_def) {
        char m[128];
        c_mangle_name(e->resolved_type, m);
        fprintf(o, "        rain_drop_%s(&%s);\n", m, a1);
    }
    fprintf(o, "    } else {\n        %s = %s;\n", out_var, a1);
    if (d_other) {
        char m[128];
        c_mangle_name(is_ok_u ? rty->arg1 : rty->arg0, m);
        fprintf(o, "        rain_drop_%s(&%s.%s);\n", m, a0, is_ok_u ? "err" : "ok");
    }
    fprintf(o, "    }\n");
}

static bool emit_call_expect_or_result(Emitter *em, const Expr *e, const char *ct,
                                       const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "panic") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, a0);
        fprintf(o, "    rain_trap(%s);\n    int %s = 0;\n", a0, out_var);
        return true;
    }
    if (strcmp(c, "str_slice") == 0) {
        const Expr *se = e->u.call.args[0].expr;
        fprintf(o, "    Rain_Slice %s = { .ptr = (const uint8_t *)", out_var);
        uint32_t dlen = emit_c_str_lit(o, se->u.str_lit.bytes, se->u.str_lit.length);
        fprintf(o, ", .len = %uu };\n", dlen);
        return true;
    }
    if (strcmp(c, "expect") == 0 || strcmp(c, "expect_eq") == 0) {
        assert(em->cur_fn != NULL);
        char ret_ct[128];
        c_type_name(em->cur_fn->ret_type, ret_ct);
        if (strcmp(c, "expect") == 0) {
            char a0[RAIN_IDENT_LEN_MAX];
            emit_expr(em, e->u.call.args[0].expr, a0);
            fprintf(o, "    if (!(%s)) {\n", a0);
            fprintf(o, "        g_rain_test_fail_line = %uLL; g_rain_test_has_eq = false;\n",
                    e->line);
        } else {
            char a0[RAIN_IDENT_LEN_MAX];
            char a1[RAIN_IDENT_LEN_MAX];
            emit_expr(em, e->u.call.args[0].expr, a0);
            emit_expr(em, e->u.call.args[1].expr, a1);
            bool is_u = is_unsigned_int_type(e->u.call.args[0].expr->resolved_type);
            fprintf(o, "    if ((%s) != (%s)) {\n", a0, a1);
            fprintf(o, "        g_rain_test_fail_line = %uLL; g_rain_test_got = (int64_t)(%s); "
                       "g_rain_test_exp = (int64_t)(%s); g_rain_test_has_eq = true; "
                       "g_rain_test_eq_unsigned = %s;\n",
                    e->line, a0, a1, is_u ? "true" : "false");
        }
        emit_managed_cleanups_mode(em, true);
        fprintf(o, "        %s _fail = { .is_ok = false, .err = %uLL }; return _fail;\n    }\n",
                ret_ct, e->line);
        fprintf(o, "    int %s = 0;\n", out_var);
        return true;
    }
    if (strcmp(c, "is_ok") == 0) {
        char a0[RAIN_LREF_BUF];
        emit_var_or_addr(em, e->u.call.args[0].expr, a0);
        fprintf(o, "    bool %s = ((%s)->is_ok);\n", out_var, a0);
        return true;
    }
    if (strcmp(c, "map_with") == 0 || strcmp(c, "map_modify") == 0) {
        emit_call_map_access(em, e, ct, out_var);
        return true;
    }
    if (strcmp(c, "map_err") == 0) {
        emit_call_map_err(em, e, ct, out_var);
        return true;
    }
    if (strcmp(c, "unwrap_or") == 0 || strcmp(c, "unwrap_err_or") == 0) {
        emit_call_unwrap_or(em, e, ct, out_var, strcmp(c, "unwrap_or") == 0);
        return true;
    }
    return false;
}

static bool emit_call_cown(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "cown_id") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, a0);
        fprintf(o, "    int64_t %s = (int64_t)(%s)->hdr.cid;\n", out_var, a0);
        return true;
    }
    if (strcmp(c, "cown_read") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        char m[128];
        emit_expr(em, e->u.call.args[0].expr, a0);
        const TypeRef *cty = e->u.call.args[0].expr->resolved_type;
        assert(cty != NULL);
        assert(cty->arg0 != NULL);
        c_mangle_name(cty->arg0, m);
        fprintf(o, "    %s %s = rain_cown_read_%s(%s);\n", ct, out_var, m, a0);
        return true;
    }
    if (strcmp(c, "handle_id") == 0 || strcmp(c, "pool_handle_id") == 0) {
        char a0[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, a0);
        fprintf(o, "    int64_t %s = (int64_t)%s.index;\n", out_var, a0);
        return true;
    }
    return false;
}

static bool emit_call_arena(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    if (emit_call_cown(em, e, ct, out_var)) { return true; }
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "arena_new") == 0 || strcmp(c, "pool_new") == 0) {
        char cap_v[RAIN_IDENT_LEN_MAX];
        char tn[128];
        emit_expr(em, e->u.call.args[1].expr, cap_v);
        const TypeRef *ety = e->u.call.args[0].expr->type_arg_ref;
        assert(ety != NULL);
        c_mangle_name(ety, tn);
        fprintf(o, "    %s %s = rain_%s_%s(%s);\n", ct, out_var, c, tn, cap_v);
        return true;
    }
    if (strcmp(c, "arena_free") == 0 || strcmp(c, "arena_len") == 0 ||
        strcmp(c, "arena_push") == 0 || strcmp(c, "arena_get") == 0 ||
        strcmp(c, "arena_set") == 0 || strcmp(c, "arena_remove") == 0 ||
        strcmp(c, "freeze") == 0 || strcmp(c, "frozen_free") == 0 ||
        strcmp(c, "frozen_len") == 0 || strcmp(c, "pool_free") == 0 ||
        strcmp(c, "pool_len") == 0 || strcmp(c, "pool_push") == 0 ||
        strcmp(c, "pool_get") == 0 || strcmp(c, "pool_set") == 0 ||
        strcmp(c, "pool_remove") == 0) {
        const TypeRef *aty = e->u.call.args[0].expr->resolved_type;
        assert(aty != NULL);
        assert(aty->arg0 != NULL);
        char tn[128];
        c_mangle_name(aty->arg0, tn);
        char av[4][RAIN_LREF_BUF];
        bool by_val = strcmp(c, "arena_free") == 0 ||
                      strcmp(c, "frozen_free") == 0 || strcmp(c, "pool_free") == 0;
        if (by_val) { emit_expr(em, e->u.call.args[0].expr, av[0]); }
        else { emit_var_or_addr(em, e->u.call.args[0].expr, av[0]); }
        for (uint32_t i = 1u; i < e->u.call.arg_count; i++) {
            emit_expr(em, e->u.call.args[i].expr, av[i]);
        }
        const char *fn_name = (strcmp(c, "list_swap") == 0 && e->u.call.swap_bounds_proved)
            ? "list_swap_u" : c;
        fprintf(o, "    %s %s = rain_%s_%s(", ct, out_var, fn_name, tn);
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            fprintf(o, "%s%s", i == 0u ? "" : ", ", av[i]);
        }
        fprintf(o, ");\n");
        return true;
    }
    return false;
}

static bool emit_call_wire(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "wire_size") == 0) {
        const TypeRef *wty = e->u.call.args[0].expr->type_arg_ref;
        const char *wn = (wty != NULL) ? wty->name : e->u.call.args[0].expr->u.type_arg_name;
        const StructDef *sd = find_struct_def(em->prog, wn);
        uint32_t sz = wire_struct_byte_size(em->prog, sd, 0u);
        fprintf(o, "    int64_t %s = %uLL;\n", out_var, sz);
        return true;
    }
    if (strcmp(c, "wire_view") == 0) {
        char sv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[1].expr, sv);
        fprintf(o, "    Rain_WireView %s = { .ptr = %s.ptr };\n", out_var, sv);
        return true;
    }
    if (strcmp(c, "wire_view_checked") == 0 || strcmp(c, "wire_decode") == 0) {
        char sv[RAIN_IDENT_LEN_MAX];
        char wm[128];
        emit_expr(em, e->u.call.args[1].expr, sv);
        const TypeRef *wty = e->u.call.args[0].expr->type_arg_ref;
        assert(wty != NULL);
        c_mangle_name(wty, wm);
        fprintf(o, "    %s %s = rain_%s_%s(%s);\n", ct, out_var, c, wm, sv);
        return true;
    }
    if (strcmp(c, "wire_append") == 0) {
        char bp[RAIN_LREF_BUF];
        char vv[RAIN_IDENT_LEN_MAX];
        char wm[128];
        emit_var_or_addr(em, e->u.call.args[0].expr, bp);
        emit_expr(em, e->u.call.args[1].expr, vv);
        c_mangle_name(e->u.call.args[1].expr->resolved_type, wm);
        fprintf(o, "    %s %s = rain_wire_append_%s(%s, %s);\n", ct, out_var, wm, bp, vv);
        return true;
    }
    if (strcmp(c, "wire_to_bytes") == 0) {
        char vv[RAIN_IDENT_LEN_MAX];
        char wm[128];
        emit_expr(em, e->u.call.args[0].expr, vv);
        c_mangle_name(e->u.call.args[0].expr->resolved_type, wm);
        fprintf(o, "    %s %s = rain_wire_to_bytes_%s(%s);\n", ct, out_var, wm, vv);
        return true;
    }
    return false;
}

static bool emit_call_map_set(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "map_new") == 0) {
        char cap_v[RAIN_IDENT_LEN_MAX];
        char sfx[128];
        emit_expr(em, e->u.call.args[2].expr, cap_v);
        c_map_mangle_suffix(e->u.call.args[0].expr->resolved_type,
                            e->u.call.args[1].expr->resolved_type, sfx);
        fprintf(o, "    %s %s = rain_map_new_%s(%s);\n", ct, out_var, sfx, cap_v);
        return true;
    }
    if (strcmp(c, "set_new") == 0) {
        char cap_v[RAIN_IDENT_LEN_MAX];
        char km[128];
        emit_expr(em, e->u.call.args[1].expr, cap_v);
        c_mangle_name(e->u.call.args[0].expr->resolved_type, km);
        fprintf(o, "    %s %s = rain_set_new_%s(%s);\n", ct, out_var, km, cap_v);
        return true;
    }
    bool is_map = strcmp(c, "map_free") == 0 || strcmp(c, "map_len") == 0 ||
                  strcmp(c, "map_cap") == 0 || strcmp(c, "map_clear") == 0 ||
                  strcmp(c, "map_keys") == 0 || strcmp(c, "map_put") == 0 ||
                  strcmp(c, "map_get") == 0 || strcmp(c, "map_has") == 0 ||
                  strcmp(c, "map_get_slice") == 0 || strcmp(c, "map_get_view") == 0 ||
                  strcmp(c, "map_has_slice") == 0 || strcmp(c, "map_remove") == 0;
    bool is_set = strcmp(c, "set_free") == 0 || strcmp(c, "set_len") == 0 ||
                  strcmp(c, "set_cap") == 0 || strcmp(c, "set_clear") == 0 ||
                  strcmp(c, "set_add") == 0 || strcmp(c, "set_has") == 0 ||
                  strcmp(c, "set_has_slice") == 0 || strcmp(c, "set_remove") == 0;
    if (!is_map && !is_set) { return false; }
    const TypeRef *cty = e->u.call.args[0].expr->resolved_type;
    assert(cty != NULL);
    assert(cty->arg0 != NULL);
    char sfx[128];
    if (is_map) {
        c_map_mangle_suffix(cty->arg0, cty->arg1, sfx);
    } else {
        c_mangle_name(cty->arg0, sfx);
    }
    bool take_put = strcmp(c, "map_put") == 0 && e->u.call.arg_count == 3u &&
                    (e->u.call.args[2].mode == MODE_TAKE ||
                     type_has_owned_container(em->prog, cty->arg1, 0u));
    char av[4][RAIN_LREF_BUF];
    if (strcmp(c, "map_free") == 0 || strcmp(c, "set_free") == 0) {
        emit_expr(em, e->u.call.args[0].expr, av[0]);
    } else {
        emit_var_or_addr(em, e->u.call.args[0].expr, av[0]);
    }
    for (uint32_t i = 1u; i < e->u.call.arg_count; i++) {
        if (take_put && i == 2u) {
            emit_expr(em, e->u.call.args[i].expr, av[i]);
        } else {
            emit_var_or_addr(em, e->u.call.args[i].expr, av[i]);
        }
    }
    const char *op = take_put ? "map_put_take" : c;
    fprintf(o, "    %s %s = rain_%s_%s(", ct, out_var, op, sfx);
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        fprintf(o, "%s%s", i == 0u ? "" : ", ", av[i]);
    }
    fprintf(o, ");\n");
    return true;
}

static void emit_cast_checked_int(Emitter *em, const TypeRef *src_ty, const TypeRef *dst_ty,
                                  const char *xv, const char *ct, const char *dct,
                                  const char *out_var) {
    FILE *o = em->out;
    rain_i128 slo = 0, shi = 0, lo = 0, hi = 0;
    (void)type_int_bounds128(src_ty, &slo, &shi);
    (void)type_int_bounds128(dst_ty, &lo, &hi);
    if (slo >= lo && shi <= hi) {
        fprintf(o, "    %s %s = { .is_ok = true, .ok = (%s)(%s) };\n", ct, out_var, dct, xv);
        return;
    }
    uint32_t id = ++em->tmp_id;
    if (slo >= lo) {
        fprintf(o, "    uint64_t _cv_%u = (uint64_t)(%s);\n", id, xv);
        fprintf(o, "    %s %s = (_cv_%u > %lluULL)"
                   " ? (%s){ .is_ok = false, .err = 1 }"
                   " : (%s){ .is_ok = true, .ok = (%s)_cv_%u };\n",
                ct, out_var, id, (unsigned long long)(uint64_t)hi, ct, ct, dct, id);
    } else if (shi <= hi) {
        fprintf(o, "    int64_t _cv_%u = (int64_t)(%s);\n", id, xv);
        fprintf(o, "    %s %s = (_cv_%u < %lldLL)"
                   " ? (%s){ .is_ok = false, .err = 1 }"
                   " : (%s){ .is_ok = true, .ok = (%s)(uint64_t)_cv_%u };\n",
                ct, out_var, id, (long long)(int64_t)lo, ct, ct, dct, id);
    } else {
        fprintf(o, "    int64_t _cv_%u = (int64_t)(%s);\n", id, xv);
        fprintf(o, "    %s %s = (_cv_%u < %lldLL || _cv_%u > %lldLL)"
                   " ? (%s){ .is_ok = false, .err = 1 }"
                   " : (%s){ .is_ok = true, .ok = (%s)_cv_%u };\n",
                ct, out_var, id, (long long)(int64_t)lo, id, (long long)(int64_t)hi,
                ct, ct, dct, id);
    }
}

static void emit_cast_checked_op(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const Expr *src_e = e->u.call.args[1].expr;
    const TypeRef *src_ty = src_e->resolved_type;
    const TypeRef *dst_ty = e->resolved_type->arg0;
    char xv[RAIN_IDENT_LEN_MAX], dct[128];
    emit_expr(em, src_e, xv);
    c_type_name(dst_ty, dct);
    if (is_float_scalar_type(dst_ty)) {
        if (strcmp(dst_ty->name, "f32") == 0 && strcmp(src_ty->name, "Float64") == 0) {
            fprintf(o, "    %s %s = (rain_float_is_finite(%s) && "
                       "!rain_f32_is_finite((float)(%s)))\n"
                       "        ? (%s){ .is_ok = false, .err = 1 }\n"
                       "        : (%s){ .is_ok = true, .ok = rain_f32_canon((float)(%s)) };\n",
                    ct, out_var, xv, xv, ct, ct, xv);
        } else if (strcmp(dst_ty->name, "f32") == 0) {
            fprintf(o, "    %s %s = { .is_ok = true, .ok = rain_f32_canon((float)(%s)) };\n",
                    ct, out_var, xv);
        } else {
            fprintf(o, "    %s %s = { .is_ok = true, .ok = rain_float_canon((double)(%s)) };\n",
                    ct, out_var, xv);
        }
        return;
    }
    if (is_float_scalar_type(src_ty)) {
        uint32_t id = ++em->tmp_id;
        fprintf(o, "    double _tx_%u = rain_float_trunc((double)(%s));\n", id, xv);
        if (strcmp(dst_ty->name, "u64") == 0) {
            fprintf(o, "    %s %s = (!rain_float_is_finite(_tx_%u) || _tx_%u < 0.0 || "
                       "_tx_%u >= 18446744073709551616.0)\n"
                       "        ? (%s){ .is_ok = false, .err = 1 }\n"
                       "        : (%s){ .is_ok = true, .ok = (uint64_t)_tx_%u };\n",
                    ct, out_var, id, id, id, ct, ct, id);
        } else if (strcmp(dst_ty->name, "Int") == 0) {
            fprintf(o, "    %s %s = (!rain_float_is_finite(_tx_%u) || "
                       "_tx_%u < -9223372036854775808.0 || "
                       "_tx_%u >= 9223372036854775808.0)\n"
                       "        ? (%s){ .is_ok = false, .err = 1 }\n"
                       "        : (%s){ .is_ok = true, .ok = (int64_t)_tx_%u };\n",
                    ct, out_var, id, id, id, ct, ct, id);
        } else {
            rain_i128 lo = 0, hi = 0;
            (void)type_int_bounds128(dst_ty, &lo, &hi);
            fprintf(o, "    %s %s = (!rain_float_is_finite(_tx_%u) || "
                       "_tx_%u < %lld.0 || _tx_%u > %lld.0)\n"
                       "        ? (%s){ .is_ok = false, .err = 1 }\n"
                       "        : (%s){ .is_ok = true, .ok = (%s)_tx_%u };\n",
                    ct, out_var, id, id, (long long)lo, id, (long long)hi, ct, ct, dct, id);
        }
        return;
    }
    emit_cast_checked_int(em, src_ty, dst_ty, xv, ct, dct, out_var);
}

static bool emit_call_scalar_or_array(Emitter *em, const Expr *e, const char *ct,
                                      const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "array_len") == 0) {
        char ap[RAIN_LREF_BUF];
        emit_var_or_addr(em, e->u.call.args[0].expr, ap);
        uint32_t alen = array_type_len(e->u.call.args[0].expr->resolved_type);
        fprintf(o, "    (void)(%s);\n    int64_t %s = %uLL;\n", ap, out_var, alen);
        return true;
    }
    if (strcmp(c, "array_slice") == 0) {
        char ap[RAIN_LREF_BUF], sv[RAIN_IDENT_LEN_MAX], nv[RAIN_IDENT_LEN_MAX];
        emit_var_or_addr(em, e->u.call.args[0].expr, ap);
        emit_expr(em, e->u.call.args[1].expr, sv);
        emit_expr(em, e->u.call.args[2].expr, nv);
        uint32_t alen = array_type_len(e->u.call.args[0].expr->resolved_type);
        fprintf(o, "    RainRes_Slice_Int %s = rain_raw_slice((%s)->data, %uu, %s, %s);\n",
                out_var, ap, alen, sv, nv);
        return true;
    }
    if (storage_width_by_name(c) != SW_NONE) {
        char xv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, xv);
        if (strcmp(e->resolved_type->name, "f32") == 0) {
            fprintf(o, "    float %s = rain_f32_canon((float)(%s));\n", out_var, xv);
        } else if (strcmp(e->resolved_type->name, "Float64") == 0) {
            fprintf(o, "    double %s = rain_float_canon((double)(%s));\n", out_var, xv);
        } else {
            fprintf(o, "    %s %s = (%s)(%s);\n", ct, out_var, ct, xv);
        }
        return true;
    }
    if (strcmp(c, "truncate") == 0) {
        char xv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[1].expr, xv);
        const char *uct = int_unsigned_c_type(e->resolved_type);
        fprintf(o, "    %s %s = (%s)(%s)(uint64_t)(%s);\n", ct, out_var, ct, uct, xv);
        return true;
    }
    if (strcmp(c, "cast_checked") == 0) {
        emit_cast_checked_op(em, e, ct, out_var);
        return true;
    }
    return false;
}

static bool emit_call_list(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "list_new") == 0) {
        char cap_v[RAIN_IDENT_LEN_MAX];
        char tn[128];
        emit_expr(em, e->u.call.args[1].expr, cap_v);
        const TypeRef *ety = e->u.call.args[0].expr->type_arg_ref;
        assert(ety != NULL);
        c_mangle_name(ety, tn);
        fprintf(o, "    %s %s = rain_list_new_%s(%s);\n", ct, out_var, tn, cap_v);
        return true;
    }
    if (strcmp(c, "list_free") == 0 || strcmp(c, "list_len") == 0 ||
        strcmp(c, "list_cap") == 0 || strcmp(c, "list_clear") == 0 ||
        strcmp(c, "list_push") == 0 || strcmp(c, "list_get") == 0 ||
        strcmp(c, "list_set") == 0 || strcmp(c, "list_swap") == 0 || strcmp(c, "list_pop") == 0) {
        const TypeRef *lty = e->u.call.args[0].expr->resolved_type;
        assert(lty != NULL);
        assert(lty->arg0 != NULL);
        char tn[128];
        c_mangle_name(lty->arg0, tn);
        char av[4][RAIN_LREF_BUF];
        if (strcmp(c, "list_free") == 0) {
            emit_expr(em, e->u.call.args[0].expr, av[0]);
        } else {
            emit_var_or_addr(em, e->u.call.args[0].expr, av[0]);
        }
        for (uint32_t i = 1u; i < e->u.call.arg_count; i++) {
            emit_expr(em, e->u.call.args[i].expr, av[i]);
        }
        const char *fn_name = (strcmp(c, "list_swap") == 0 && e->u.call.swap_bounds_proved)
            ? "list_swap_u" : c;
        fprintf(o, "    %s %s = rain_%s_%s(", ct, out_var, fn_name, tn);
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            fprintf(o, "%s%s", i == 0u ? "" : ", ", av[i]);
        }
        fprintf(o, ");\n");
        return true;
    }
    return false;
}

static bool builtin_arg_needs_ptr(const char *callee, uint32_t index) {
    if (strncmp(callee, "__trait_", 8) == 0) { return true; }
    const BuiltinSpec *spec = builtin_spec_find(callee);
    return spec != NULL && builtin_spec_arg_needs_ptr(spec, index);
}

static bool emit_closure_call_head(Emitter *em, const Expr *e, const char *ct,
                                    const char *out_var) {
    const LocalBinding *b = resolve_local(em, e->u.call.callee);
    const ClosureSpec *spec = em->closure_spec;
    uint32_t index = (uint32_t)(b - em->locals);
    if (spec != NULL && index < spec->callee->param_count && closure_spec_has(spec, index)) {
        const Expr *target = spec->call->u.call.args[index].expr;
        if (target->kind == EX_FN_REF) {
            char sym[160];
            c_fn_symbol(em->prog, target->u.fn_ref.mod_name, target->u.fn_ref.fn_name, sym);
            fprintf(em->out, "    %s %s = %s(", ct, out_var, sym);
            return false;
        }
        assert(target->kind == EX_CLOSURE);
        fprintf(em->out, "    %s %s = rain_clos_%u(rk_closure_env_%u",
                ct, out_var, target->u.closure->emit_id, index);
        return true;
    }
    char cref[128];
    if (b->is_ptr) { snprintf(cref, sizeof(cref), "(*%s)", b->ident); }
    else { snprintf(cref, sizeof(cref), "%s", b->ident); }
    fprintf(em->out, "    %s %s = (%s).fn((%s).ctx", ct, out_var, cref, cref);
    return true;
}

static void emit_extern_c_fn_call(Emitter *em, const Expr *e, const FnTypeSig *sig,
                                  const char *ct, const char *out_var,
                                  char avars[][RAIN_LREF_BUF]) {
    FILE *o = em->out;
    const LocalBinding *b = resolve_local(em, e->u.call.callee);
    char cref[128];
    if (b->is_ptr) { snprintf(cref, sizeof(cref), "(*%s)", b->ident); }
    else { snprintf(cref, sizeof(cref), "%s", b->ident); }
    uint32_t fp_id = ++em->tmp_id;
    bool is_void = strcmp(sig->ret_type->name, "Unit") == 0;
    fprintf(o, "    if ((%s) == NULL) rain_trap(93LL);\n", cref);
    fprintf(o, "    Rain_FpState _fp_%u = rain_fp_save();\n", fp_id);
    if (is_void) {
        fprintf(o, "    (%s)(", cref);
    } else {
        fprintf(o, "    %s %s = (%s)(", ct, out_var, cref);
    }
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        fprintf(o, "%s%s", i > 0u ? ", " : "", avars[i]);
    }
    fprintf(o, ");\n");
    if (is_void) { fprintf(o, "    %s %s = 0;\n", ct, out_var); }
    fprintf(o, "    rain_fp_restore(_fp_%u);\n", fp_id);
    if (strcmp(sig->ret_type->name, "Float64") == 0) {
        fprintf(o, "    %s = rain_float_canon(%s);\n", out_var, out_var);
    } else if (strcmp(sig->ret_type->name, "f32") == 0) {
        fprintf(o, "    %s = rain_f32_canon(%s);\n", out_var, out_var);
    }
}

static bool emit_call_closure(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    if (!e->u.call.is_closure_call) { return false; }
    assert(e->u.call.closure_type != NULL);
    assert(e->u.call.closure_type->fn_sig != NULL);
    const FnTypeSig *sig = e->u.call.closure_type->fn_sig;
    FILE *o = em->out;
    char avars[RAIN_ARG_COUNT_MAX][RAIN_LREF_BUF];
    uint32_t guards[RAIN_ARG_COUNT_MAX] = {0};
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        const CallArg *ca = &e->u.call.args[i];
        bool needs_ptr = (sig->param_modes[i] == MODE_INOUT || sig->param_modes[i] == MODE_READ);
        if (needs_ptr) {
            emit_var_or_addr(em, ca->expr, avars[i]);
        } else {
            guards[i] = stage_operand(em, ca->expr, i + 1u < e->u.call.arg_count, avars[i]);
        }
    }
    for (uint32_t i = e->u.call.arg_count; i > 0u; i--) {
        const Expr *arg = e->u.call.args[i - 1u].expr;
        transfer_operand(em, guards[i - 1u], arg->resolved_type, avars[i - 1u]);
    }
    if (sig->is_extern_c) {
        emit_extern_c_fn_call(em, e, sig, ct, out_var, avars);
        return true;
    }
    bool has_env = emit_closure_call_head(em, e, ct, out_var);
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        fprintf(o, "%s%s", has_env || i > 0u ? ", " : "", avars[i]);
    }
    fprintf(o, ");\n");
    return true;
}

static void emit_capture_frame(Emitter *em, const ClosureData *cd, char env[RAIN_LREF_BUF]);

static bool is_ffi_bytebuf_param(const FnDef *fn, uint32_t idx) {
    assert(fn != NULL);
    assert(idx < fn->param_count);
    return fn->params[idx].mode == MODE_INOUT &&
           strcmp(fn->params[idx].type_ref->name, "ByteBuf") == 0;
}

static void emit_ffi_buf_prep(Emitter *em, const Expr *e, const FnDef *fn,
                              char avars[][RAIN_LREF_BUF], uint32_t *buf_ids) {
    assert(em != NULL);
    assert(e != NULL);
    assert(fn != NULL);
    FILE *o = em->out;
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        if (!is_ffi_bytebuf_param(fn, i)) { continue; }
        uint32_t id = ++em->tmp_id;
        buf_ids[i] = id;
        fprintf(o, "    Rain_ByteBuf *_fb_%u = %s;\n", id, avars[i]);
        fprintf(o, "    RAIN_CORE_ASSERT(_fb_%u != NULL);\n", id);
        fprintf(o, "    RAIN_CORE_ASSERT(_fb_%u->len <= _fb_%u->cap);\n", id, id);
        fprintf(o, "    uint32_t _fc_%u = _fb_%u->cap - _fb_%u->len;\n", id, id, id);
        fprintf(o, "    uint8_t *_fd_%u = _fb_%u->data != NULL ? "
                   "(_fb_%u->data + _fb_%u->len) : NULL;\n", id, id, id, id);
        fprintf(o, "    uint32_t _fl_%u = 0u;\n", id);
    }
}

static void emit_call_invoke(Emitter *em, const Expr *e, const FnDef *fn, const char *ct,
                             const char *out_var, const char *sym,
                             char avars[][RAIN_LREF_BUF], bool is_ffi) {
    assert(em != NULL);
    assert(e != NULL);
    assert(sym != NULL);
    if (is_ffi) { assert(fn != NULL); }
    FILE *o = em->out;
    uint32_t buf_ids[RAIN_ARG_COUNT_MAX] = {0};
    uint32_t fp_id = 0u;
    if (is_ffi) {
        emit_ffi_buf_prep(em, e, fn, avars, buf_ids);
        fp_id = ++em->tmp_id;
        fprintf(o, "    Rain_FpState _fp_%u = rain_fp_save();\n", fp_id);
    }
    bool ffi_void = is_ffi && strcmp(fn->ret_type->name, "Unit") == 0;
    if (ffi_void) {
        fprintf(o, "    %s(", sym);
    } else {
        fprintf(o, "    %s %s = %s(", ct, out_var, sym);
    }
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        const char *sep = i == 0u ? "" : ", ";
        bool ffi_bytes = is_ffi && fn->params[i].mode == MODE_READ &&
                         strcmp(fn->params[i].type_ref->name, "Bytes") == 0;
        bool ffi_slice = is_ffi && fn->params[i].mode == MODE_TAKE &&
                         strcmp(fn->params[i].type_ref->name, "Slice") == 0;
        if (buf_ids[i] != 0u) {
            fprintf(o, "%s_fd_%u, _fc_%u, &_fl_%u", sep, buf_ids[i], buf_ids[i], buf_ids[i]);
        } else if (ffi_bytes) {
            fprintf(o, "%srain_bytes_ptr(%s), rain_bytes_raw_len(%s)", sep, avars[i], avars[i]);
        } else if (ffi_slice) {
            fprintf(o, "%s(%s).ptr, (%s).len", sep, avars[i], avars[i]);
        } else {
            fprintf(o, "%s%s", sep, avars[i]);
        }
    }
    fprintf(o, ");\n");
    if (ffi_void) { fprintf(o, "    %s %s = 0;\n", ct, out_var); }
    if (is_ffi) {
        fprintf(o, "    rain_fp_restore(_fp_%u);\n", fp_id);
        if (strcmp(fn->ret_type->name, "Float64") == 0) {
            fprintf(o, "    %s = rain_float_canon(%s);\n", out_var, out_var);
        } else if (strcmp(fn->ret_type->name, "f32") == 0) {
            fprintf(o, "    %s = rain_f32_canon(%s);\n", out_var, out_var);
        }
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            if (buf_ids[i] == 0u) { continue; }
            uint32_t id = buf_ids[i];
            fprintf(o, "    if (_fl_%u > _fc_%u) rain_core_abort();\n", id, id);
            fprintf(o, "    _fb_%u->len += _fl_%u;\n", id, id);
        }
    }
}

static bool emit_call_clone_or_json(Emitter *em, const Expr *e, const char *ct,
                                    const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "__clone_free") == 0) {
        char av[RAIN_LREF_BUF];
        emit_var_or_addr(em, e->u.call.args[0].expr, av);
        fprintf(o, "    %s %s = *(%s);\n", ct, out_var, av);
        return true;
    }
    if (strcmp(c, "__clone_try") == 0) {
        char av[RAIN_LREF_BUF], mn[128];
        const TypeRef *aty = e->u.call.args[0].expr->resolved_type;
        emit_var_or_addr(em, e->u.call.args[0].expr, av);
        if (!type_needs_drop(em->prog, aty, 0u)) {
            fprintf(o, "    %s %s = { .is_ok = true, .ok = *(%s) };\n", ct, out_var, av);
        } else {
            c_mangle_name(aty, mn);
            fprintf(o, "    %s %s; rain_mem_set(&%s, 0, sizeof(%s));\n"
                       "    if (rain_clone_try_%s(%s, &%s.ok)) %s.is_ok = true;"
                       " else %s.err = 2;\n",
                    ct, out_var, out_var, out_var, mn, av, out_var, out_var, out_var);
        }
        return true;
    }
    if (strcmp(c, "__json_to") == 0) {
        char av[RAIN_LREF_BUF], mn[128];
        emit_var_or_addr(em, e->u.call.args[0].expr, av);
        c_mangle_name(e->u.call.args[0].expr->resolved_type, mn);
        fprintf(o, "    %s %s = rain_json_to_%s(%s);\n", ct, out_var, mn, av);
        return true;
    }
    if (strcmp(c, "__json_to_buf") == 0) {
        char av[RAIN_LREF_BUF], bv[RAIN_LREF_BUF], mn[128];
        emit_var_or_addr(em, e->u.call.args[0].expr, av);
        emit_var_or_addr(em, e->u.call.args[1].expr, bv);
        c_mangle_name(e->u.call.args[0].expr->resolved_type, mn);
        fprintf(o, "    %s %s = rain_json_to_buf_%s(%s, %s);\n", ct, out_var, mn, av, bv);
        return true;
    }
    if (strcmp(c, "__json_from") == 0) {
        char sv[RAIN_IDENT_LEN_MAX], mn[128];
        emit_expr(em, e->u.call.args[1].expr, sv);
        c_mangle_name(e->u.call.args[0].expr->type_arg_ref, mn);
        fprintf(o, "    %s %s = rain_json_from_%s(%s);\n", ct, out_var, mn, sv);
        return true;
    }
    return false;
}

static bool emit_call_extern_ffi_builtin(Emitter *em, const Expr *e, const char *ct,
                                         const char *out_var) {
    FILE *o = em->out;
    const char *c = e->u.call.callee;
    if (e->u.call.callee_mod[0] != '\0') { return false; }
    if (strcmp(c, "extern_ptr_null") == 0 || strcmp(c, "extern_fn_null") == 0) {
        fprintf(o, "    %s %s = NULL;\n", ct, out_var);
        return true;
    }
    if (strcmp(c, "extern_ptr_is_null") == 0 || strcmp(c, "extern_fn_is_null") == 0) {
        char pv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.call.args[0].expr, pv);
        fprintf(o, "    bool %s = (%s == NULL);\n", out_var, pv);
        return true;
    }
    return false;
}

static void emit_expr_call(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    if (emit_call_closure(em, e, ct, out_var) ||
        emit_call_extern_ffi_builtin(em, e, ct, out_var) ||
        emit_call_clone_or_json(em, e, ct, out_var) ||
        emit_call_expect_or_result(em, e, ct, out_var) ||
        emit_call_scalar_or_array(em, e, ct, out_var) ||
        emit_call_arena(em, e, ct, out_var) ||
        emit_call_wire(em, e, ct, out_var) ||
        emit_call_map_set(em, e, ct, out_var) ||
        emit_call_list(em, e, ct, out_var)) {
        return;
    }
    assert(e->u.call.arg_count <= RAIN_ARG_COUNT_MAX);
    char avars[RAIN_ARG_COUNT_MAX][RAIN_LREF_BUF];
    uint32_t guards[RAIN_ARG_COUNT_MAX] = {0};
    const ClosureSpec *spec = find_closure_spec(em, e);
    const FnDef *fn = spec != NULL ? spec->callee :
                      find_fn_def(em->prog, e->u.call.callee_mod, e->u.call.callee);
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        const CallArg *ca = &e->u.call.args[i];
        bool needs_ptr = (fn != NULL && (fn->params[i].mode == MODE_INOUT ||
                                         fn->params[i].mode == MODE_READ)) ||
                         (fn == NULL && builtin_arg_needs_ptr(e->u.call.callee, i));
        if (closure_spec_has(spec, i)) {
            const ClosureData *cd = ca->expr->kind == EX_CLOSURE ? ca->expr->u.closure : NULL;
            emit_capture_frame(em, cd, avars[i]);
        } else if (needs_ptr) {
            emit_var_or_addr(em, ca->expr, avars[i]);
        } else {
            guards[i] = stage_operand(em, ca->expr, i + 1u < e->u.call.arg_count, avars[i]);
        }
    }
    for (uint32_t i = e->u.call.arg_count; i > 0u; i--) {
        const Expr *arg = e->u.call.args[i - 1u].expr;
        transfer_operand(em, guards[i - 1u], arg->resolved_type, avars[i - 1u]);
    }
    char sym[160];
    bool is_ffi = (fn != NULL && is_c_ffi_fn(em->prog, fn));
    if (spec != NULL) {
        snprintf(sym, sizeof(sym), "rain_closure__clos_%u", spec->id);
    } else if (is_ffi) {
        strncpy(sym, fn->name, sizeof(sym) - 1u);
        sym[sizeof(sym) - 1u] = '\0';
    } else if (fn != NULL) {
        c_fn_symbol(em->prog, fn->origin_module, fn->name, sym);
    } else {
        snprintf(sym, sizeof(sym), "rain_%s", e->u.call.callee);
    }
    emit_call_invoke(em, e, fn, ct, out_var, sym, avars, is_ffi);
}

static void emit_expr_binary_int(FILE *o, const Expr *e, const TypeRef *lty,
                                 const char *ct, const char *out_var,
                                 const char *lv, const char *rv) {
    TokKind op = e->u.binary.op;
    const char *uct = int_unsigned_c_type(lty);
    uint32_t bits = int_scalar_bits(lty);
    if (op == TK_PLUS_WRAP || op == TK_MINUS_WRAP || op == TK_STAR_WRAP ||
        op == TK_AMP || op == TK_PIPE || op == TK_CARET) {
        const char *cop = (op == TK_PLUS_WRAP) ? "+" : (op == TK_MINUS_WRAP) ? "-"
                        : (op == TK_STAR_WRAP) ? "*" : (op == TK_AMP) ? "&"
                        : (op == TK_PIPE) ? "|" : "^";
        fprintf(o, "    %s %s = (%s)(%s)((uint64_t)(%s)(%s) %s (uint64_t)(%s)(%s));\n",
                ct, out_var, ct, uct, uct, lv, cop, uct, rv);
        return;
    }
    if (op == TK_SHL) {
        if (strcmp(lty->name, "Int") == 0) {
            fprintf(o, "    int64_t %s = rain_shl(%s, (int64_t)(%s));\n", out_var, lv, rv);
        } else {
            fprintf(o, "    %s %s = (%s)(%s)((uint64_t)(%s)(%s) << "
                       "((uint32_t)(uint64_t)(%s) & %uu));\n",
                    ct, out_var, ct, uct, uct, lv, rv, bits - 1u);
        }
        return;
    }
    if (op == TK_SHR) {
        if (strcmp(lty->name, "Int") == 0) {
            fprintf(o, "    int64_t %s = rain_shr(%s, (int64_t)(%s));\n", out_var, lv, rv);
        } else if (is_unsigned_int_type(lty)) {
            fprintf(o, "    %s %s = (%s)((uint64_t)(%s) >> ((uint32_t)(uint64_t)(%s) & %uu));\n",
                    ct, out_var, ct, lv, rv, bits - 1u);
        } else {
            fprintf(o, "    %s %s = (%s)rain_shr((int64_t)(%s), "
                       "(int64_t)((uint32_t)(uint64_t)(%s) & %uu));\n",
                    ct, out_var, ct, lv, rv, bits - 1u);
        }
        return;
    }
    if (op == TK_SLASH || op == TK_PERCENT) {
        const char *cop = (op == TK_SLASH) ? "/" : "%";
        if (is_unsigned_int_type(lty)) {
            fprintf(o, "    if ((%s) == 0u) rain_trap(90LL);\n"
                       "    %s %s = (%s)((uint64_t)(%s) %s (uint64_t)(%s));\n",
                    rv, ct, out_var, ct, lv, cop, rv);
        } else {
            fprintf(o, "    if ((%s) == 0 || ((%s) == %s && (%s) == -1)) rain_trap(90LL);\n"
                       "    %s %s = (%s)((int64_t)(%s) %s (int64_t)(%s));\n",
                    rv, lv, signed_min_c_macro(lty), rv, ct, out_var, ct, lv, cop, rv);
        }
        return;
    }
    if ((op == TK_PLUS || op == TK_MINUS || op == TK_STAR) && !e->u.binary.arith_proved_safe) {
        const char *bfn = (op == TK_PLUS) ? "__builtin_add_overflow"
                        : (op == TK_MINUS) ? "__builtin_sub_overflow"
                        : (bits == 64u) ? (is_unsigned_int_type(lty) ? "rain_u64_mul_ovf"
                                                                     : "rain_i64_mul_ovf")
                                        : "__builtin_mul_overflow";
        fprintf(o, "    %s %s = 0;\n    if (%s(%s, %s, &%s)) rain_trap(91LL);\n",
                ct, out_var, bfn, lv, rv, out_var);
        return;
    }
    if (op == TK_PLUS || op == TK_MINUS || op == TK_STAR) {
        fprintf(o, "    %s %s = (%s)(%s)((uint64_t)(%s)(%s) %s (uint64_t)(%s)(%s));\n",
                ct, out_var, ct, uct, uct, lv, binary_c_op(op), uct, rv);
        return;
    }
    fprintf(o, "    %s %s = (%s %s %s);\n", ct, out_var, lv, binary_c_op(op), rv);
}

static void emit_expr_binary(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    TokKind op = e->u.binary.op;
    if (op == TK_AND || op == TK_OR) {
        char lv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.binary.lhs, lv);
        fprintf(o, "    bool %s = %s;\n", out_var, op == TK_AND ? "false" : "true");
        fprintf(o, "    if (%s(%s)) {\n", op == TK_AND ? "" : "!", lv);
        uint32_t r_mark = em->managed_count;
        char rv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.binary.rhs, rv);
        fprintf(o, "        %s = (%s);\n", out_var, rv);
        pop_managed_to(em, r_mark);
        fprintf(o, "    }\n");
        return;
    }
    char lv[RAIN_IDENT_LEN_MAX];
    char rv[RAIN_IDENT_LEN_MAX];
    emit_expr(em, e->u.binary.lhs, lv);
    emit_expr(em, e->u.binary.rhs, rv);
    const TypeRef *lty = e->u.binary.lhs->resolved_type;
    if (is_float_scalar_type(lty) || op == TK_EQEQ || op == TK_BANGEQ ||
        op == TK_LT || op == TK_GT || op == TK_LE || op == TK_GE) {
        fprintf(o, "    %s %s = (%s %s %s);\n", ct, out_var, lv, binary_c_op(op), rv);
        return;
    }
    emit_expr_binary_int(o, e, lty, ct, out_var, lv, rv);
}

static void emit_struct_literal(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    assert(e->u.slit.init_count <= RAIN_FIELD_COUNT_MAX);
    char fvars[RAIN_FIELD_COUNT_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t guards[RAIN_FIELD_COUNT_MAX];
    for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
        const Expr *v = e->u.slit.inits[i].value;
        guards[i] = stage_operand(em, v, i + 1u < e->u.slit.init_count, fvars[i]);
    }
    for (uint32_t n = e->u.slit.init_count; n > 0u; n--) {
        uint32_t i = n - 1u;
        transfer_operand(em, guards[i], e->u.slit.inits[i].value->resolved_type, fvars[i]);
    }
    fprintf(o, "    %s %s = {", ct, out_var);
    if (e->u.slit.init_count == 0u) { fprintf(o, " 0"); }
    for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
        char fn[96];
        c_safe_ident(e->u.slit.inits[i].name, fn);
        fprintf(o, "%s .%s = %s", i == 0u ? "" : ",", fn, fvars[i]);
    }
    fprintf(o, " };\n");
}

static void emit_array_literal(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    uint32_t cnt = e->u.array_lit.count;
    bool needs_guard = cnt > 1u && type_needs_drop(em->prog, e->resolved_type, 0u);
    fprintf(o, "    %s %s; rain_mem_set(&%s, 0, sizeof(%s));\n", ct, out_var, out_var, out_var);
    uint32_t guard = needs_guard ? push_drop_managed(em, out_var, e->resolved_type) : 0u;
    for (uint32_t i = 0u; i < cnt; i++) {
        char ev[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.array_lit.elems[i], ev);
        fprintf(o, "    %s.data[%uu] = %s;\n", out_var, i, ev);
    }
    if (guard != 0u) {
        assert(guard == em->managed_count);
        uint32_t cm = em->managed[--em->managed_count].cu_mark;
        fprintf(o, "    rain_cleanup_pop_to(rk_cleanup_mark_%u);\n", cm);
    }
}

static void emit_array_repeat(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    char vv[RAIN_IDENT_LEN_MAX];
    emit_expr(em, e->u.array_repeat.value, vv);
    uint32_t cnt = array_type_len(e->resolved_type);
    fprintf(o, "    %s %s;\n", ct, out_var);
    if (cnt == 1u) {
        fprintf(o, "    %s.data[0] = %s;\n", out_var, vv);
    } else {
        uint32_t id = ++em->tmp_id;
        fprintf(o, "    for (uint32_t _ri_%u = 0u; _ri_%u < %uu; _ri_%u++)"
                   " { %s.data[_ri_%u] = %s; }\n", id, id, cnt, id, out_var, id, vv);
    }
}

static void emit_enum_literal(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    char av[RAIN_VARIANT_ARG_MAX][RAIN_IDENT_LEN_MAX];
    char vt[160];
    char vn[96];
    uint32_t guards[RAIN_VARIANT_ARG_MAX];
    for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
        const Expr *v = e->u.elit.args[i];
        guards[i] = stage_operand(em, v, i + 1u < e->u.elit.arg_count, av[i]);
    }
    for (uint32_t n = e->u.elit.arg_count; n > 0u; n--) {
        uint32_t i = n - 1u;
        transfer_operand(em, guards[i], e->u.elit.args[i]->resolved_type, av[i]);
    }
    c_enum_tag_ident(e->u.elit.enum_name, e->u.elit.variant_name, vt);
    c_safe_ident(e->u.elit.variant_name, vn);
    fprintf(o, "    %s %s = { .tag = %s", ct, out_var, vt);
    if (e->u.elit.arg_count > 0u) {
        fprintf(o, ", .u.%s = {", vn);
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            fprintf(o, "%s ._%u = %s", i == 0u ? "" : ",", i, av[i]);
        }
        fprintf(o, " }");
    }
    fprintf(o, " };\n");
}

static void emit_expr_closure(Emitter *em, const Expr *e, const char *ct, const char *out_var);

static void emit_expr_compound(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    if (e->kind == EX_BINARY) { emit_expr_binary(em, e, ct, out_var); return; }
    if (e->kind == EX_TRY) {
        assert(em->cur_fn != NULL);
        char iv[RAIN_IDENT_LEN_MAX];
        char ret_ct[128];
        emit_expr(em, e->u.wrap.inner, iv);
        c_type_name(em->cur_fn->ret_type, ret_ct);
        fprintf(o, "    if (!%s.is_ok) {\n", iv);
        emit_managed_cleanups_mode(em, true);
        fprintf(o, "        %s _err_ret = { .is_ok = false, .err = %s.err };\n", ret_ct, iv);
        fprintf(o, "        return _err_ret;\n    }\n    %s %s = %s.ok;\n", ct, out_var, iv);
        return;
    }
    if (e->kind == EX_STRUCT_LIT) { emit_struct_literal(em, e, ct, out_var); return; }
    if (e->kind == EX_ENUM_LIT) { emit_enum_literal(em, e, ct, out_var); return; }
    if (e->kind == EX_ARRAY_LIT) { emit_array_literal(em, e, ct, out_var); return; }
    if (e->kind == EX_ARRAY_REPEAT) { emit_array_repeat(em, e, ct, out_var); return; }
    if (e->kind == EX_CLOSURE) { emit_expr_closure(em, e, ct, out_var); return; }
    if (e->kind == EX_FN_REF) {
        if (e->u.fn_ref.is_extern_c) {
            fprintf(o, "    %s %s = rain_c_tramp_%u;\n", ct, out_var, e->u.fn_ref.c_tramp_id);
        } else {
            fprintf(o, "    %s %s = { .fn = rain_fnwrap_%u, .ctx = NULL };\n",
                    ct, out_var, e->u.fn_ref.emit_id);
        }
        return;
    }
    emit_expr_call(em, e, ct, out_var);
}

static void emit_const_value(Emitter *em, const ConstDef *cd, const char *ct, const char *out_var) {
    FILE *o = em->out;
    if (is_int_scalar_type(cd->type_ref)) {
        fprintf(o, "    %s %s = ", ct, out_var);
        emit_typed_int_c_lit(o, cd->type_ref, cd->int_val);
        fprintf(o, ";\n");
    } else if (strcmp(cd->type_ref->name, "f32") == 0) {
        float fv = (float)cd->float_val;
        uint32_t bits = 0u;
        memcpy(&bits, &fv, 4u);
        fprintf(o, "    float %s = rain_f32_from_bits(0x%08xu);\n", out_var, bits);
    } else if (strcmp(cd->type_ref->name, "Float64") == 0) {
        uint64_t bits = 0ull;
        memcpy(&bits, &cd->float_val, 8u);
        fprintf(o, "    double %s = rain_float_from_bits((int64_t)0x%016llxULL);\n",
                out_var, (unsigned long long)bits);
    } else if (strcmp(cd->type_ref->name, "Bool") == 0) {
        fprintf(o, "    bool %s = %s;\n", out_var, cd->bool_val ? "true" : "false");
    } else if (is_array_type(cd->type_ref)) {
        uint32_t index = (uint32_t)(cd - em->prog->consts);
        fprintf(o, "    %s %s = rk_arr_const_%u;\n", ct, out_var, index);
    } else if (cd->init->kind == EX_STR) {
        uint32_t index = (uint32_t)(cd - em->prog->consts);
        fprintf(o, "    Rain_Bytes %s = rain_clone_Bytes(&rk_const_%u);\n", out_var, index);
    } else if (cd->init->kind == EX_CALL && strcmp(cd->init->u.call.callee, "str_slice") == 0) {
        const Expr *se = cd->init->u.call.args[0].expr;
        fprintf(o, "    Rain_Slice %s = { .ptr = (const uint8_t *)", out_var);
        uint32_t dlen = emit_c_str_lit(o, se->u.str_lit.bytes, se->u.str_lit.length);
        fprintf(o, ", .len = %uu };\n", dlen);
    } else {
        fprintf(o, "    %s %s = {0};\n", ct, out_var);
    }
}

static void emit_when_chain(Emitter *em, const WhenArm *arms, uint32_t arm_count,
                            bool has_retry, const char *yield_var, const char *yield_ct);

static void emit_wireview_field_read(FILE *o, const Program *prog, const TypeRef *bt,
                                     const char *fname, const char *bv,
                                     const char *ct, const char *out_var) {
    const StructDef *sd = find_struct_def(prog, bt->arg0->name);
    uint32_t off = 0u;
    const FieldDef *fd = NULL;
    assert(sd != NULL);
    bool ok = wire_field_offset(prog, sd, fname, &off, &fd);
    assert(ok);
    assert(fd != NULL);
    (void)ok;
    const StructDef *sub = find_struct_def(prog, fd->type_ref->name);
    if (!is_array_type(fd->type_ref) && wire_field_storage_width(fd->type_ref) == SW_NONE &&
        sub != NULL && sub->wire_endian != WIRE_NONE) {
        fprintf(o, "    Rain_WireView %s = { .ptr = %s.ptr + %uu };\n", out_var, bv, off);
        return;
    }
    char src_e[128];
    snprintf(src_e, sizeof(src_e), "%s.ptr + %uu", bv, off);
    fprintf(o, "    %s %s; rain_mem_set(&%s, 0, sizeof(%s));\n", ct, out_var, out_var, out_var);
    emit_wire_decode_field_val(o, prog, fd->type_ref, sd->wire_endian == WIRE_BE, src_e, out_var);
}

static void emit_expr_field_read(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    const TypeRef *bt = e->u.field.base->resolved_type;
    if (bt != NULL && strcmp(bt->name, "WireView") == 0 && bt->arg0 != NULL) {
        char bv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, e->u.field.base, bv);
        emit_wireview_field_read(o, em->prog, bt, e->u.field.field_name, bv, ct, out_var);
        return;
    }
    char bp[RAIN_LREF_BUF];
    emit_var_or_addr(em, e->u.field.base, bp);
    char fn[96];
    c_safe_ident(e->u.field.field_name, fn);
    if (type_needs_drop(em->prog, e->resolved_type, 0u)) {
        char fm[128];
        c_mangle_name(e->resolved_type, fm);
        fprintf(o, "    %s %s = rain_clone_%s(&((%s)->%s));\n", ct, out_var, fm, bp, fn);
        return;
    }
    fprintf(o, "    %s %s = (%s)->%s;\n", ct, out_var, bp, fn);
}

static void emit_expr_index(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    char bp[RAIN_LREF_BUF];
    char iv[RAIN_IDENT_LEN_MAX];
    emit_var_or_addr(em, e->u.index_expr.base, bp);
    emit_expr(em, e->u.index_expr.index, iv);
    const char *bname = e->u.index_expr.base->resolved_type->name;
    if (strcmp(bname, "Slice") == 0) {
        fprintf(o, "    int64_t %s = (int64_t)(%s)->ptr[%s];\n", out_var, bp, iv);
    } else if (strcmp(bname, "Bytes") == 0) {
        fprintf(o, "    int64_t %s = (int64_t)rain_bytes_ptr(%s)[%s];\n", out_var, bp, iv);
    } else if (strcmp(bname, "List") == 0) {
        if (type_needs_drop(em->prog, e->resolved_type, 0u)) {
            char m[128];
            c_mangle_name(e->resolved_type, m);
            fprintf(o, "    %s %s = rain_clone_%s(&(%s)->items[%s]);\n", ct, out_var, m, bp, iv);
        } else {
            fprintf(o, "    %s %s = (%s)->items[%s];\n", ct, out_var, bp, iv);
        }
    } else if (strcmp(bname, "Arena") == 0 || strcmp(bname, "FrozenArena") == 0) {
        if (type_needs_drop(em->prog, e->resolved_type, 0u)) {
            char m[128];
            c_mangle_name(e->resolved_type, m);
            fprintf(o, "    %s %s = rain_clone_%s(&(%s)->items[(%s).index]);\n",
                    ct, out_var, m, bp, iv);
        } else {
            fprintf(o, "    %s %s = (%s)->items[(%s).index];\n", ct, out_var, bp, iv);
        }
    } else if (is_array_type(e->u.index_expr.base->resolved_type)) {
        fprintf(o, "    %s %s = (%s)->data[%s];\n", ct, out_var, bp, iv);
    } else {
        fprintf(o, "    int64_t %s = (int64_t)(%s)->data[%s];\n", out_var, bp, iv);
    }
}

static void emit_expr_access(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    if (e->kind == EX_VAR) {
        if (e->is_const_ref) {
            const ConstDef *cd = find_const_def(em->prog, e->u.var_name);
            assert(cd != NULL);
            emit_const_value(em, cd, ct, out_var);
            return;
        }
        const LocalBinding *b = resolve_local(em, e->u.var_name);
        const char *vn = b->ident;
        if (b->is_ptr) {
            if (type_needs_drop(em->prog, e->resolved_type, 0u)) {
                char m[128];
                c_mangle_name(e->resolved_type, m);
                fprintf(o, "    %s %s = rain_clone_%s(%s);\n", ct, out_var, m, vn);
            } else {
                fprintf(o, "    %s %s = (*%s);\n", ct, out_var, vn);
            }
        } else {
            fprintf(o, "    %s %s = %s;\n", ct, out_var, vn);
            if (b->errdefer_arm_id != 0u) {
                fprintf(o, "    _ed_arm_%u = false;\n", b->errdefer_arm_id);
            }
            if (type_needs_drop(em->prog, e->resolved_type, 0u)) {
                fprintf(o, "    rain_mem_set(&%s, 0, sizeof(%s));\n", vn, vn);
            }
        }
        return;
    }
    if (e->kind == EX_FIELD) { emit_expr_field_read(em, e, ct, out_var); return; }
    if (e->kind == EX_SUBSLICE) {
        char bp[RAIN_LREF_BUF];
        char sv[RAIN_IDENT_LEN_MAX];
        char ev[RAIN_IDENT_LEN_MAX];
        emit_var_or_addr(em, e->u.subslice.base, bp);
        emit_expr(em, e->u.subslice.start, sv);
        emit_expr(em, e->u.subslice.end, ev);
        const char *bname = e->u.subslice.base->resolved_type->name;
        if (strcmp(bname, "Bytes") == 0) {
            fprintf(o, "    Rain_Slice %s = { .ptr = rain_bytes_ptr(%s) + (uint32_t)(%s), "
                       ".len = (uint32_t)((%s) - (%s)) };\n", out_var, bp, sv, ev, sv);
        } else {
            const char *pfield = strcmp(bname, "Slice") == 0 ? "ptr" : "data";
            fprintf(o, "    Rain_Slice %s = { .ptr = (%s)->%s + (uint32_t)(%s), "
                       ".len = (uint32_t)((%s) - (%s)) };\n", out_var, bp, pfield, sv, ev, sv);
        }
        return;
    }
    emit_expr_index(em, e, ct, out_var);
}

static void emit_expr_isolate(Emitter *em, const Expr *e, const char *ct, const char *out_var);

static void emit_expr_unary(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    if (e->u.unary.op == TK_MINUS && e->u.unary.operand->kind == EX_INT &&
        is_int_scalar_type(e->resolved_type)) {
        rain_i128 val = -(rain_i128)e->u.unary.operand->u.int_value;
        fprintf(o, "    %s %s = ", ct, out_var);
        emit_typed_int_c_lit(o, e->resolved_type, val);
        fprintf(o, ";\n");
        return;
    }
    char ov[RAIN_IDENT_LEN_MAX];
    emit_expr(em, e->u.unary.operand, ov);
    if (e->u.unary.op == TK_NOT) {
        fprintf(o, "    bool %s = !(%s);\n", out_var, ov);
    } else if (e->u.unary.op == TK_TILDE) {
        const char *uct = int_unsigned_c_type(e->resolved_type);
        fprintf(o, "    %s %s = (%s)(~(%s)(%s));\n", ct, out_var, ct, uct, ov);
    } else if (is_float_scalar_type(e->resolved_type)) {
        fprintf(o, "    %s %s = -(%s);\n", ct, out_var, ov);
    } else if (e->u.unary.neg_proved_safe) {
        const char *uct = int_unsigned_c_type(e->resolved_type);
        fprintf(o, "    %s %s = (%s)(0u - (%s)(%s));\n", ct, out_var, ct, uct, ov);
    } else {
        fprintf(o, "    %s %s = 0;\n    if (__builtin_sub_overflow((%s)0, %s, &%s))"
                   " rain_trap(91LL);\n", ct, out_var, ct, ov, out_var);
    }
}

static void emit_capture_frame(Emitter *em, const ClosureData *cd, char env[RAIN_LREF_BUF]) {
    if (cd == NULL || cd->capture_count == 0u) {
        strcpy(env, "NULL");
        return;
    }
    FILE *o = em->out;
    uint32_t cid = ++em->tmp_id;
    fprintf(o, "    RainClosCtx_%u _cctx_%u = {", cd->emit_id, cid);
    for (uint32_t i = 0u; i < cd->capture_count; i++) {
        const LocalBinding *b = resolve_local(em, cd->captures[i].name);
        fprintf(o, "%s .c_%u = %s%s", i == 0u ? "" : ",", i,
                b->is_ptr ? "" : "&", b->ident);
    }
    fprintf(o, " };\n");
    snprintf(env, RAIN_LREF_BUF, "&_cctx_%u", cid);
}

static void emit_expr_closure(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    const ClosureData *cd = e->u.closure;
    assert(cd != NULL);
    if (cd->is_extern_c) {
        fprintf(em->out, "    %s %s = rain_c_tramp_%u;\n", ct, out_var, cd->c_tramp_id);
        return;
    }
    char env[RAIN_LREF_BUF];
    emit_capture_frame(em, cd, env);
    fprintf(em->out, "    %s %s = { .fn = rain_clos_%u, .ctx = %s };\n",
            ct, out_var, cd->emit_id, env);
}

static void emit_expr_lit(FILE *o, const Expr *e, const char *ct, const char *out_var) {
    if (e->kind == EX_INT) {
        fprintf(o, "    %s %s = ", ct, out_var);
        emit_typed_int_c_lit(o, e->resolved_type, (rain_i128)e->u.int_value);
        fprintf(o, ";\n");
    } else if (e->kind == EX_FLOAT) {
        if (strcmp(e->resolved_type->name, "f32") == 0) {
            float fv = (float)e->u.float_value;
            uint32_t bits = 0u;
            memcpy(&bits, &fv, 4u);
            fprintf(o, "    float %s = rain_f32_from_bits(0x%08xu);\n", out_var, bits);
        } else {
            uint64_t bits = 0ull;
            memcpy(&bits, &e->u.float_value, 8u);
            fprintf(o, "    double %s = rain_float_from_bits((int64_t)0x%016llxULL);\n",
                    out_var, (unsigned long long)bits);
        }
    } else if (e->kind == EX_BOOL) {
        fprintf(o, "    bool %s = %s;\n", out_var, e->u.bool_value ? "true" : "false");
    } else if (e->kind == EX_UNIT) {
        fprintf(o, "    int %s = 0;\n", out_var);
    } else {
        fprintf(o, "    Rain_Bytes %s = rain_bytes_lit(", out_var);
        uint32_t dlen = emit_c_str_lit(o, e->u.str_lit.bytes, e->u.str_lit.length);
        fprintf(o, ", %uu);\n", dlen);
    }
}

static void emit_expr_branch(Emitter *em, const Expr *e, const char *ct, const char *out_var);

static void emit_expr(Emitter *em, const Expr *e, char out_var[RAIN_IDENT_LEN_MAX]) {
    assert(em != NULL);
    assert(e != NULL);
    assert(e->resolved_type != NULL);
    FILE *o = em->out;
    snprintf(out_var, RAIN_IDENT_LEN_MAX, "_t%u", ++em->tmp_id);
    char ct[128];
    c_type_name(e->resolved_type, ct);
    switch (e->kind) {
        case EX_INT: case EX_FLOAT: case EX_BOOL: case EX_UNIT: case EX_STR:
            emit_expr_lit(o, e, ct, out_var);
            return;
        case EX_TYPE_ARG: {
            const ConstDef *cd = find_const_def(em->prog, e->u.type_arg_name);
            assert(cd != NULL);
            emit_const_value(em, cd, ct, out_var);
            return;
        }
        case EX_VAR: case EX_FIELD: case EX_SUBSLICE: case EX_INDEX:
            emit_expr_access(em, e, ct, out_var);
            return;
        case EX_UNARY:
            emit_expr_unary(em, e, ct, out_var);
            return;
        case EX_OK: case EX_ERR: {
            char iv[RAIN_IDENT_LEN_MAX];
            emit_expr(em, e->u.wrap.inner, iv);
            const char *tag = (e->kind == EX_OK) ? "true" : "false";
            const char *fld = (e->kind == EX_OK) ? "ok" : "err";
            fprintf(o, "    %s %s = { .is_ok = %s, .%s = %s };\n", ct, out_var, tag, fld, iv);
            return;
        }
        case EX_WHEN:
            emit_when_chain(em, e->u.when_ex.arms, e->u.when_ex.arm_count,
                            e->u.when_ex.has_retry, out_var, ct);
            return;
        case EX_ISOLATE:
            emit_expr_isolate(em, e, ct, out_var);
            return;
        case EX_IF: case EX_MATCH:
            emit_expr_branch(em, e, ct, out_var);
            return;
        case EX_BINARY: case EX_TRY: case EX_STRUCT_LIT: case EX_ENUM_LIT:
        case EX_ARRAY_LIT: case EX_ARRAY_REPEAT:
        case EX_CALL: case EX_CLOSURE: case EX_FN_REF:
            emit_expr_compound(em, e, ct, out_var);
            return;
    }
    assert(false);
}

static void emit_block(Emitter *em, Stmt *const *stmts, uint32_t count);
static bool block_ended_jump(Stmt *const *stmts, uint32_t count);

static void emit_when_arm_setup(Emitter *em, const WhenArm *arm, uint32_t lid, bool multi) {
    FILE *o = em->out;
    uint32_t cnt = arm->cown_count;
    assert(cnt > 0u);
    assert(cnt <= RAIN_WHEN_COWN_MAX);
    fprintf(o, "    {\n");
    for (uint32_t i = 0u; i < cnt; i++) {
        char en[128];
        c_mangle_name(arm->elem_types[i], en);
        const LocalBinding *b = resolve_local(em, arm->cowns[i]);
        fprintf(o, b->is_ptr ? "    Rain_Cown_%s _wc_%u_%u = (*%s);\n"
                                                 : "    Rain_Cown_%s _wc_%u_%u = %s;\n",
                en, lid, i, b->ident);
    }
    if (cnt == 1u && !multi) {
        fprintf(o, "    Rain_CownHeader *_wh1_%u = &_wc_%u_0->hdr;\n", lid, lid);
        fprintf(o, "    rain_cown_acquire_one(_wh1_%u);\n", lid);
        fprintf(o, "    uint32_t _wcm_%u = rain_cleanup_push(rain_cu_when_one, _wh1_%u);\n",
                lid, lid);
        return;
    }
    fprintf(o, "    Rain_CownHeader *_wh_%u[%u] = {", lid, cnt);
    for (uint32_t i = 0u; i < cnt; i++) {
        fprintf(o, "%s &_wc_%u_%u->hdr", i == 0u ? "" : ",", lid, i);
    }
    fprintf(o, " };\n    Rain_CownHeader *_wl_%u[%u] = {", lid, cnt);
    for (uint32_t i = 0u; i < cnt; i++) {
        fprintf(o, "%s &_wc_%u_%u->hdr", i == 0u ? "" : ",", lid, i);
    }
    fprintf(o, " };\n    bool _wm_%u[%u] = {", lid, cnt);
    for (uint32_t i = 0u; i < cnt; i++) {
        fprintf(o, "%s %s", i == 0u ? "" : ",", arm->is_read[i] ? "false" : "true");
    }
    fprintf(o, " };\n");
    fprintf(o, "    uint32_t _wn_%u = rain_cown_acquire_all(_wl_%u, %uu);\n", lid, lid, cnt);
    fprintf(o, "    Rain_WhenLockCtx _wctx_%u = { _wl_%u, _wn_%u };\n", lid, lid, lid);
    fprintf(o, "    uint32_t _wcm_%u = rain_cleanup_push(rain_cu_when, &_wctx_%u);\n", lid, lid);
    if (multi) { fprintf(o, "    bool _w_did_retry_%u = false;\n", lid); }
}

static void emit_when_arm_finish(FILE *o, uint32_t wid, uint32_t lid, const WhenArm *arm,
                                 bool multi) {
    uint32_t cnt = arm->cown_count;
    if (cnt == 1u && !multi) {
        fprintf(o, "    rain_cleanup_pop_to(_wcm_%u);\n", lid);
        fprintf(o, "    rain_cown_release_one(_wh1_%u, %s);\n    }\n",
                lid, arm->is_read[0] ? "false" : "true");
        return;
    }
    if (multi) {
        fprintf(o, "    if (_w_did_retry_%u) {\n", lid);
        fprintf(o, "        for (uint32_t _ri = 0u; _ri < %uu; _ri++) {\n", cnt);
        fprintf(o, "            _w_all_h_%u[_w_all_n_%u] = _wh_%u[_ri];\n", wid, wid, lid);
        fprintf(o, "            _w_all_v_%u[_w_all_n_%u] = atomic_load(&_wh_%u[_ri]->version);\n",
                wid, wid, lid);
        fprintf(o, "            _w_all_n_%u += 1u;\n        }\n", wid);
        fprintf(o, "        rain_cleanup_pop_to(_wcm_%u);\n", lid);
        fprintf(o, "        rain_cown_release_all(_wl_%u, _wn_%u);\n    } else {\n", lid, lid);
        fprintf(o, "        bool _wb_%u = rain_cown_bump_versions(_wh_%u, _wm_%u, %uu);\n",
                lid, lid, lid, cnt);
        fprintf(o, "        rain_cleanup_pop_to(_wcm_%u);\n", lid);
        fprintf(o, "        rain_cown_release_all(_wl_%u, _wn_%u);\n", lid, lid);
        fprintf(o, "        if (_wb_%u) rain_cown_broadcast_if_waiters();\n", lid);
        fprintf(o, "        break;\n    }\n");
    } else {
        fprintf(o, "    bool _wb_%u = rain_cown_bump_versions(_wh_%u, _wm_%u, %uu);\n",
                lid, lid, lid, cnt);
        fprintf(o, "    rain_cleanup_pop_to(_wcm_%u);\n", lid);
        fprintf(o, "    rain_cown_release_all(_wl_%u, _wn_%u);\n", lid, lid);
        fprintf(o, "    if (_wb_%u) rain_cown_broadcast_if_waiters();\n", lid);
    }
    fprintf(o, "    }\n");
}

static void emit_when_arm_body(Emitter *em, const WhenArm *arm, uint32_t wid,
                               uint32_t lid, bool multi_or_retry, const char *yield_var) {
    FILE *o = em->out;
    uint32_t cnt = arm->cown_count;
    bool is_single = cnt == 1u && !multi_or_retry;
    if (em->when_lock_count >= em->when_lock_cap) {
        uint32_t old_cap = em->when_lock_cap;
        uint32_t *next = (uint32_t *)arena_grow_array(
            em->arena, em->when_lock_ids, em->when_lock_count, &em->when_lock_cap,
            sizeof(uint32_t), RAIN_TABLE_HARD_MAX);
        assert(next != NULL);
        em->when_lock_ids = next;
        bool *next_s = (bool *)arena_grow_array(
            em->arena, em->when_lock_single, em->when_lock_count, &old_cap,
            sizeof(bool), RAIN_TABLE_HARD_MAX);
        assert(next_s != NULL);
        em->when_lock_single = next_s;
    }
    emit_when_arm_setup(em, arm, lid, multi_or_retry);
    uint32_t saved_locals = em->local_count;
    uint32_t prev_arm = em->when_arm_id;
    uint32_t prev_mg = em->when_saved_managed;
    EmitYieldMode prev_ym = em->yield_mode;
    char prev_yv[RAIN_IDENT_LEN_MAX];
    memcpy(prev_yv, em->when_yield_var, sizeof(prev_yv));
    em->when_lock_ids[em->when_lock_count] = lid;
    em->when_lock_single[em->when_lock_count++] = is_single;
    em->when_arm_id = lid;
    em->when_saved_managed = em->managed_count;
    em->yield_mode = EY_WHEN;
    snprintf(em->when_yield_var, RAIN_IDENT_LEN_MAX, "%s", yield_var != NULL ? yield_var : "");
    fprintf(o, "    {\n");
    for (uint32_t i = 0u; i < cnt; i++) {
        char ect[128];
        char cn[96];
        c_type_name(arm->elem_types[i], ect);
        bind_local(em, arm->cowns[i], true, cn);
        const char *q = arm->is_read[i] ? "const " : "";
        fprintf(o, "    %s%s *%s = &_wc_%u_%u->val;\n", q, ect, cn, lid, i);
    }
    emit_block(em, arm->body, arm->body_count);
    fprintf(o, "    }\n");
    em->local_count = saved_locals;
    em->when_lock_count -= 1u;
    em->when_arm_id = prev_arm;
    em->when_saved_managed = prev_mg;
    em->yield_mode = prev_ym;
    memcpy(em->when_yield_var, prev_yv, sizeof(prev_yv));
    if (multi_or_retry || yield_var != NULL) {
        fprintf(o, "    _rain_when_end_%u: ;\n", lid);
    }
    emit_when_arm_finish(o, wid, lid, arm, multi_or_retry);
}

static void emit_when_chain(Emitter *em, const WhenArm *arms, uint32_t arm_count,
                            bool has_retry, const char *yield_var, const char *yield_ct) {
    FILE *o = em->out;
    uint32_t wid = ++em->tmp_id;
    bool multi = arm_count > 1u || has_retry;
    uint32_t max_w = RAIN_WHEN_ARM_MAX * RAIN_WHEN_COWN_MAX;
    if (yield_var != NULL) {
        fprintf(o, "    %s %s; rain_mem_set(&%s, 0, sizeof(%s));\n",
                yield_ct, yield_var, yield_var, yield_var);
    }
    if (!multi) {
        emit_when_arm_body(em, &arms[0], wid, ++em->tmp_id, false, yield_var);
        return;
    }
    fprintf(o, "    for (;;) {\n");
    fprintf(o, "    Rain_CownHeader *_w_all_h_%u[%u];\n", wid, max_w);
    fprintf(o, "    uint64_t _w_all_v_%u[%u];\n", wid, max_w);
    fprintf(o, "    uint32_t _w_all_n_%u = 0u;\n", wid);
    for (uint32_t a = 0u; a < arm_count; a++) {
        emit_when_arm_body(em, &arms[a], wid, ++em->tmp_id, true, yield_var);
    }
    fprintf(o, "    rain_cown_wait_versions(_w_all_h_%u, _w_all_v_%u, _w_all_n_%u);\n",
            wid, wid, wid);
    fprintf(o, "    }\n");
}

static void emit_expr_isolate(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    uint32_t iid = ++em->tmp_id;
    fprintf(o, "    %s %s; rain_mem_set(&%s, 0, sizeof(%s));\n", ct, out_var, out_var, out_var);
    fprintf(o, "    {\n    uint32_t _iso_i_%u = g_rain_isolate_top++;\n", iid);
    fprintf(o, "    if (_iso_i_%u >= RAIN_ISOLATE_MAX) rain_core_abort();\n", iid);
    fprintf(o, "    g_rain_isolates[_iso_i_%u].cleanup_mark = g_rain_cleanup_top;\n", iid);
    fprintf(o, "    g_rain_isolates[_iso_i_%u].trap_code = 0LL;\n", iid);
    fprintf(o, "    g_rain_isolates[_iso_i_%u].unwinding = false;\n", iid);
    fprintf(o, "    if (RAIN_ISO_SETJMP(g_rain_isolates[_iso_i_%u].jb) == 0) {\n", iid);
    uint32_t p_id = em->iso_id;
    uint32_t p_mg = em->iso_saved_managed;
    EmitYieldMode p_ym = em->yield_mode;
    char p_yv[RAIN_IDENT_LEN_MAX];
    char p_yc[128];
    memcpy(p_yv, em->iso_yield_var, sizeof(p_yv));
    memcpy(p_yc, em->iso_yield_ct, sizeof(p_yc));
    em->iso_id = iid;
    em->iso_saved_managed = em->managed_count;
    em->yield_mode = EY_ISO;
    snprintf(em->iso_yield_var, sizeof(em->iso_yield_var), "%s", out_var);
    snprintf(em->iso_yield_ct, sizeof(em->iso_yield_ct), "%s", ct);
    emit_block(em, e->u.isolate_ex.body, e->u.isolate_ex.body_count);
    em->iso_id = p_id;
    em->iso_saved_managed = p_mg;
    em->yield_mode = p_ym;
    memcpy(em->iso_yield_var, p_yv, sizeof(p_yv));
    memcpy(em->iso_yield_ct, p_yc, sizeof(p_yc));
    fprintf(o, "    } else {\n");
    fprintf(o, "        %s = (%s){ .is_ok = false, .err = "
               "g_rain_isolates[_iso_i_%u].trap_code };\n", out_var, ct, iid);
    fprintf(o, "    }\n    if (0) goto _rain_iso_end_%u;\n    _rain_iso_end_%u: ;\n    }\n",
            iid, iid);
}

static void emit_expr_branch(Emitter *em, const Expr *e, const char *ct, const char *out_var) {
    FILE *o = em->out;
    uint32_t bid = ++em->tmp_id;
    fprintf(o, "    %s %s; rain_mem_set(&%s, 0, sizeof(%s));\n", ct, out_var, out_var, out_var);
    uint32_t p_id = em->branch_id;
    uint32_t p_mg = em->branch_saved_managed;
    EmitYieldMode p_ym = em->yield_mode;
    char p_yv[RAIN_IDENT_LEN_MAX];
    memcpy(p_yv, em->branch_yield_var, sizeof(p_yv));
    em->branch_id = bid;
    em->branch_saved_managed = em->managed_count;
    em->yield_mode = EY_BRANCH;
    snprintf(em->branch_yield_var, sizeof(em->branch_yield_var), "%s", out_var);
    Stmt *bs = e->u.branch_stmt;
    if (bs != NULL) { emit_block(em, &bs, 1u); }
    em->branch_id = p_id;
    em->branch_saved_managed = p_mg;
    em->yield_mode = p_ym;
    memcpy(em->branch_yield_var, p_yv, sizeof(p_yv));
    fprintf(o, "    if (0) goto _rain_br_end_%u;\n    _rain_br_end_%u: ;\n", bid, bid);
}

static void emit_stmt_when(Emitter *em, const Stmt *st) {
    emit_when_chain(em, st->u.when_st.arms, st->u.when_st.arm_count,
                    st->u.when_st.has_retry, NULL, NULL);
}

static void emit_spawn_env(Emitter *em, const SpawnBlock *sb, uint32_t slot) {
    FILE *o = em->out;
    fprintf(o, "    Rain_SpawnEnv_%u rk_spawn_env_%u = { ._caps = g_rain_caps", sb->emit_id, slot);
    for (uint32_t c = 0u; c < sb->capture_count; c++) {
        const SpawnCapture *cap = &sb->captures[c];
        char cn[96];
        c_safe_ident(cap->name, cn);
        const LocalBinding *b = resolve_local(em, cap->name);
        bool value = cap->is_take || cap->is_copy;
        const char *prefix = value ? (b->is_ptr ? "*" : "") : (b->is_ptr ? "" : "&");
        fprintf(o, ", .%s = %s%s", cn, prefix, b->ident);
    }
    fprintf(o, " };\n");
    for (uint32_t c = 0u; c < sb->capture_count; c++) {
        const SpawnCapture *cap = &sb->captures[c];
        if (!cap->is_take) { continue; }
        const LocalBinding *b = resolve_local(em, cap->name);
        if (b->errdefer_arm_id != 0u) {
            fprintf(o, "    _ed_arm_%u = false;\n", b->errdefer_arm_id);
        }
        char ct[128];
        c_type_name(cap->resolved_type, ct);
        fprintf(o, "    %s%s = (%s){0};\n", b->is_ptr ? "*" : "", b->ident, ct);
    }
}

static void emit_stmt_spawn(Emitter *em, const SpawnBlock *sb) {
    assert(em->scope_id > 0u);
    uint32_t id = ++em->tmp_id;
    fprintf(em->out, "    {\n");
    emit_spawn_env(em, sb, id);
    fprintf(em->out, "    rain_spawn_launch(&rk_scope_%u, rain_spawn_fn_%u, "
                     "&rk_spawn_env_%u, sizeof(rk_spawn_env_%u));\n    }\n",
            em->scope_id, sb->emit_id, id, id);
}

static void emit_stmt_scope(Emitter *em, const Stmt *st) {
    uint32_t sid = ++em->tmp_id;
    uint32_t previous = em->scope_id;
    uint32_t base = claim_managed_slot(em, st->line);
    if (base == UINT32_MAX) { return; }
    fprintf(em->out, "    {\n    Rain_Scope rk_scope_%u = { .fibers = "
                     "rain_fiber_active() || g_rain_caps.net_h == RAIN_CAP_EVENT };\n", sid);
    fprintf(em->out, "    uint32_t rk_cleanup_mark_%u = rain_cleanup_push(rain_scope_join, "
                     "&rk_scope_%u);\n",
            sid, sid);
    ManagedSlot *ms = &em->managed[base];
    ms->kind = MG_DROP;
    ms->cu_mark = sid;
    snprintf(ms->closer, sizeof(ms->closer), "rain_scope_join");
    snprintf(ms->var, sizeof(ms->var), "rk_scope_%u", sid);
    em->scope_id = sid;
    emit_block(em, st->u.scope_st.body, st->u.scope_st.body_count);
    if (block_ended_jump(st->u.scope_st.body, st->u.scope_st.body_count)) {
        em->managed_count = base;
    } else {
        pop_managed_to(em, base);
    }
    em->scope_id = previous;
    fprintf(em->out, "    }\n");
}

static void emit_stmt_handle_signal(Emitter *em, const Stmt *st, bool is_os) {
    FILE *o = em->out;
    uint32_t idx = claim_managed_slot(em, st->line);
    if (idx == UINT32_MAX) { return; }
    uint32_t hid = ++em->tmp_id;
    fprintf(o, "    {\n    Rain_SignalFrame _sig_f_%u;\n", hid);
    fprintf(o, "    rain_signal_scope_enter(&_sig_f_%u, %s);\n", hid, is_os ? "true" : "false");
    fprintf(o, "    uint32_t rk_cleanup_mark_%u = "
               "rain_cleanup_push(rain_signal_scope_exit, &_sig_f_%u);\n", hid, hid);
    ManagedSlot *ms = &em->managed[idx];
    ms->kind = MG_DROP;
    ms->cu_mark = hid;
    snprintf(ms->closer, sizeof(ms->closer), "rain_signal_scope_exit");
    snprintf(ms->var, sizeof(ms->var), "_sig_f_%u", hid);
    emit_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
    if (block_ended_jump(st->u.handle_st.body, st->u.handle_st.body_count)) {
        em->managed_count = idx;
    } else {
        pop_managed_to(em, idx);
    }
    fprintf(o, "    }\n");
}

static void emit_stmt_handle(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    const char *eff = st->u.handle_st.effect;
    const char *hnd = st->u.handle_st.handler;
    if (strcmp(eff, "Signal") == 0) {
        emit_stmt_handle_signal(em, st, strcmp(hnd, "OsSignal") == 0);
        return;
    }
    const char *field = NULL;
    const char *tag = "RAIN_CAP_MOCK";
    if (strcmp(eff, "Net") == 0) {
        field = "net_h";
        if (strcmp(hnd, "Blocking") == 0) { tag = "RAIN_CAP_OS"; }
        else if (strcmp(hnd, "Evented") == 0) { tag = "RAIN_CAP_EVENT"; }
    } else if (strcmp(eff, "Files") == 0) {
        field = "files_h";
        if (strcmp(hnd, "OsFiles") == 0) { tag = "RAIN_CAP_OS"; }
    } else if (strcmp(eff, "Clock") == 0) {
        field = "clock_h";
        if (strcmp(hnd, "OsClock") == 0) { tag = "RAIN_CAP_OS"; }
    } else if (strcmp(eff, "Env") == 0) {
        field = "env_h";
        if (strcmp(hnd, "OsEnv") == 0) { tag = "RAIN_CAP_OS"; }
    } else if (strcmp(eff, "Stdio") == 0) {
        field = "stdio_h";
        if (strcmp(hnd, "OsStdio") == 0) { tag = "RAIN_CAP_OS"; }
    } else if (strcmp(eff, "Entropy") == 0) {
        field = "entropy_h";
        if (strcmp(hnd, "OsEntropy") == 0) { tag = "RAIN_CAP_OS"; }
    } else if (strcmp(eff, "Process") == 0) {
        field = "process_h";
        if (strcmp(hnd, "OsProcess") == 0) { tag = "RAIN_CAP_OS"; }
    }
    if (field != NULL) {
        uint32_t idx = claim_managed_slot(em, st->line);
        if (idx == UINT32_MAX) { return; }
        uint32_t hid = ++em->tmp_id;
        fprintf(o, "    {\n    Rain_CapCtx _prev_caps_%u = g_rain_caps;\n", hid);
        fprintf(o, "    uint32_t rk_cleanup_mark_%u = "
                   "rain_cleanup_push(rain_cu_cap, &_prev_caps_%u);\n",
                hid, hid);
        fprintf(o, "    g_rain_caps.%s = %s;\n", field, tag);
        ManagedSlot *ms = &em->managed[idx];
        ms->kind = MG_CAP;
        ms->cap_id = hid;
        ms->cu_mark = hid;
        emit_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
        em->managed_count -= 1u;
        emit_managed_one(o, em, idx);
        fprintf(o, "    }\n");
        return;
    }
    fprintf(o, "    {\n");
    emit_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
    fprintf(o, "    }\n");
}

static void resolve_closer_sym(const Program *prog, const char *cmod, const char *cfn,
                               const TypeRef *arg_ty, char closer[160]) {
    if (cmod[0] == '\0') {
        if (strcmp(cfn, "map_free") == 0) {
            assert(arg_ty != NULL);
            assert(arg_ty->arg0 != NULL);
            assert(arg_ty->arg1 != NULL);
            char sfx[128];
            c_map_mangle_suffix(arg_ty->arg0, arg_ty->arg1, sfx);
            snprintf(closer, 160, "rain_map_free_%s", sfx);
            return;
        }
        if (strcmp(cfn, "arena_free") == 0 || strcmp(cfn, "frozen_free") == 0 ||
            strcmp(cfn, "pool_free") == 0 || strcmp(cfn, "list_free") == 0 ||
            strcmp(cfn, "set_free") == 0) {
            assert(arg_ty != NULL);
            assert(arg_ty->arg0 != NULL);
            char tn[128];
            c_mangle_name(arg_ty->arg0, tn);
            snprintf(closer, 160, "rain_%s_%s", cfn, tn);
            return;
        }
        if (strcmp(cfn, "buf_free") == 0 || strcmp(cfn, "tcp_close_listener") == 0 ||
            strcmp(cfn, "tcp_close_stream") == 0 || strcmp(cfn, "file_close") == 0 ||
            strcmp(cfn, "udp_close") == 0 || strcmp(cfn, "dir_close") == 0 ||
            strcmp(cfn, "unix_close_listener") == 0 || strcmp(cfn, "unix_close_stream") == 0) {
            snprintf(closer, 160, "rain_%s", cfn);
            return;
        }
    }
    c_fn_symbol(prog, cmod, cfn, closer);
}

static void emit_lvalue_ref(Emitter *em, const Expr *lhs, char out[RAIN_LREF_BUF],
                            bool *out_is_u8) {
    *out_is_u8 = false;
    if (lhs->kind == EX_VAR) {
        const LocalBinding *b = resolve_local(em, lhs->u.var_name);
        const char *vn = b->ident;
        if (b->is_ptr) {
            snprintf(out, RAIN_LREF_BUF, "(*%s)", vn);
        } else {
            snprintf(out, RAIN_LREF_BUF, "%s", vn);
        }
        return;
    }
    if (lhs->kind == EX_FIELD) {
        char base[RAIN_LREF_BUF];
        char fn[96];
        bool u8 = false;
        emit_lvalue_ref(em, lhs->u.field.base, base, &u8);
        c_safe_ident(lhs->u.field.field_name, fn);
        snprintf(out, RAIN_LREF_BUF, "(%s).%s", base, fn);
        return;
    }
    char base[RAIN_LREF_BUF];
    bool u8 = false;
    emit_lvalue_ref(em, lhs->u.index_expr.base, base, &u8);
    char iv[RAIN_IDENT_LEN_MAX];
    emit_expr(em, lhs->u.index_expr.index, iv);
    const TypeRef *bty = lhs->u.index_expr.base->resolved_type;
    const char *bn = bty->name;
    if (strcmp(bn, "List") == 0) {
        snprintf(out, RAIN_LREF_BUF, "(%s).items[%s]", base, iv);
    } else if (strcmp(bn, "Arena") == 0 || strcmp(bn, "FrozenArena") == 0) {
        snprintf(out, RAIN_LREF_BUF, "(%s).items[(%s).index]", base, iv);
    } else if (is_array_type(bty)) {
        snprintf(out, RAIN_LREF_BUF, "(%s).data[%s]", base, iv);
    } else if (strcmp(bn, "Bytes") == 0) {
        *out_is_u8 = true;
        snprintf(out, RAIN_LREF_BUF, "rain_bytes_mut_ptr(&(%s))[%s]", base, iv);
    } else {
        *out_is_u8 = true;
        snprintf(out, RAIN_LREF_BUF, "(%s).data[%s]", base, iv);
    }
}

static void emit_assign_direct(Emitter *em, const Stmt *st, const char *lref,
                               bool is_u8, const char *rv) {
    FILE *o = em->out;
    if (is_u8) {
        if (st->u.assign_st.arith_proved_safe) {
            fprintf(o, "    %s = (uint8_t)(%s);\n", lref, rv);
        } else {
            fprintf(o, "    %s = rain_byte_trap(%s);\n", lref, rv);
        }
        return;
    }
    if (type_needs_drop(em->prog, st->u.assign_st.lhs->resolved_type, 0u)) {
        char lm[128];
        c_mangle_name(st->u.assign_st.lhs->resolved_type, lm);
        fprintf(o, "    rain_drop_%s(&(%s));\n", lm, lref);
    }
    fprintf(o, "    %s = %s;\n", lref, rv);
}

static void emit_stmt_assign_v02(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    uint32_t tmark = em->managed_count;
    char rv[RAIN_IDENT_LEN_MAX];
    emit_expr(em, st->u.assign_st.value, rv);
    char lref[RAIN_LREF_BUF];
    bool is_u8 = false;
    emit_lvalue_ref(em, st->u.assign_st.lhs, lref, &is_u8);
    TokKind op = st->u.assign_st.op;
    if (op == TK_EQ) {
        emit_assign_direct(em, st, lref, is_u8, rv);
        pop_managed_to(em, tmark);
        return;
    }
    const TypeRef *lty = st->u.assign_st.lhs->resolved_type;
    if (is_float_scalar_type(lty)) {
        char lct[128], nv[RAIN_IDENT_LEN_MAX];
        c_type_name(lty, lct);
        snprintf(nv, sizeof(nv), "_av%u", ++em->tmp_id);
        fprintf(o, "    %s %s = (%s)((%s) %s (%s));\n    %s = %s;\n",
                lct, nv, lct, lref, op == TK_PLUSEQ ? "+" : "-", rv, lref, nv);
        pop_managed_to(em, tmark);
        return;
    }
    if (is_u8) {
        char tmp[RAIN_IDENT_LEN_MAX], nv[RAIN_IDENT_LEN_MAX];
        snprintf(tmp, sizeof(tmp), "_lv%u", ++em->tmp_id);
        snprintf(nv, sizeof(nv), "_av%u", ++em->tmp_id);
        fprintf(o, "    int64_t %s = (int64_t)(%s);\n", tmp, lref);
        bool wrap = (op == TK_PLUS_WRAP_EQ || op == TK_MINUS_WRAP_EQ);
        bool plus = (op == TK_PLUSEQ || op == TK_PLUS_WRAP_EQ);
        if (wrap || st->u.assign_st.arith_proved_safe) {
            fprintf(o, "    int64_t %s = (int64_t)((uint64_t)(%s) %s (uint64_t)(%s));\n",
                    nv, tmp, plus ? "+" : "-", rv);
            fprintf(o, "    %s = (uint8_t)(%s);\n", lref, nv);
        } else {
            fprintf(o, "    int64_t %s = %s(%s, %s);\n    %s = rain_byte_trap(%s);\n",
                    nv, plus ? "rain_add_trap" : "rain_sub_trap", tmp, rv, lref, nv);
        }
        pop_managed_to(em, tmark);
        return;
    }
    char lct[128], nv[RAIN_IDENT_LEN_MAX];
    c_type_name(lty, lct);
    const char *uct = int_unsigned_c_type(lty);
    snprintf(nv, sizeof(nv), "_av%u", ++em->tmp_id);
    bool wrap = (op == TK_PLUS_WRAP_EQ || op == TK_MINUS_WRAP_EQ);
    bool plus = (op == TK_PLUSEQ || op == TK_PLUS_WRAP_EQ);
    if (wrap || st->u.assign_st.arith_proved_safe) {
        fprintf(o, "    %s %s = (%s)(%s)((uint64_t)(%s)(%s) %s (uint64_t)(%s)(%s));\n",
                lct, nv, lct, uct, uct, lref, plus ? "+" : "-", uct, rv);
    } else {
        const char *bfn = plus ? "__builtin_add_overflow" : "__builtin_sub_overflow";
        fprintf(o, "    %s %s = 0;\n    if (%s(%s, %s, &%s)) rain_trap(91LL);\n",
                lct, nv, bfn, lref, rv, nv);
    }
    fprintf(o, "    %s = %s;\n", lref, nv);
    pop_managed_to(em, tmark);
}

static bool block_ended_jump(Stmt *const *stmts, uint32_t count) {
    const Stmt *last = NULL;
    for (uint32_t i = 0u; i < count; i++) {
        if (stmts[i]->is_dead) { break; }
        last = stmts[i];
    }
    if (last == NULL) { return false; }
    return last->kind == ST_RETURN || last->kind == ST_BREAK ||
           last->kind == ST_CONTINUE || last->kind == ST_RETRY || last->kind == ST_YIELD;
}

static void emit_match_arm_bind_read(Emitter *em, const MatchArm *arm, const char *sp) {
    FILE *o = em->out;
    if (arm->kind == PAT_OK || arm->kind == PAT_ERR) {
        if (arm->is_discard[0]) { return; }
        const char *fld = arm->kind == PAT_OK ? "ok" : "err";
        char ct[128];
        char bn[96];
        c_type_name(arm->bind_types[0], ct);
        bool is_ptr = !type_is_free(em->prog, arm->bind_types[0], 0u);
        bind_local(em, arm->binds[0], is_ptr, bn);
        if (is_ptr) {
            fprintf(o, "        const %s *%s = &((%s)->%s);\n", ct, bn, sp, fld);
        } else {
            fprintf(o, "        %s %s = (%s)->%s;\n", ct, bn, sp, fld);
        }
        return;
    }
    char vn[96];
    c_safe_ident(arm->variant_name, vn);
    for (uint32_t b = 0u; b < arm->bind_count; b++) {
        if (arm->is_discard[b]) { continue; }
        char ct[128];
        char bn[96];
        c_type_name(arm->bind_types[b], ct);
        bool is_ptr = !type_is_free(em->prog, arm->bind_types[b], 0u);
        bind_local(em, arm->binds[b], is_ptr, bn);
        if (is_ptr) {
            fprintf(o, "        const %s *%s = &((%s)->u.%s._%u);\n", ct, bn, sp, vn, b);
        } else {
            fprintf(o, "        %s %s = (%s)->u.%s._%u;\n", ct, bn, sp, vn, b);
        }
    }
}

static void emit_match_arm_bind(Emitter *em, const MatchArm *arm, const char *sv, bool is_read) {
    if (is_read) { emit_match_arm_bind_read(em, arm, sv); return; }
    FILE *o = em->out;
    if (arm->kind == PAT_OK || arm->kind == PAT_ERR) {
        const char *fld = arm->kind == PAT_OK ? "ok" : "err";
        if (!arm->is_discard[0]) {
            char ct[128];
            char bn[96];
            c_type_name(arm->bind_types[0], ct);
            bind_local(em, arm->binds[0], false, bn);
            fprintf(o, "        %s %s = %s.%s;\n", ct, bn, sv, fld);
            push_drop_managed(em, bn, arm->bind_types[0]);
        } else if (type_needs_drop(em->prog, arm->bind_types[0], 0u)) {
            char bm[128];
            c_mangle_name(arm->bind_types[0], bm);
            fprintf(o, "        rain_drop_%s(&%s.%s);\n", bm, sv, fld);
        }
        return;
    }
    char vn[96];
    c_safe_ident(arm->variant_name, vn);
    for (uint32_t b = 0u; b < arm->bind_count; b++) {
        if (!arm->is_discard[b]) {
            char ct[128];
            char bn[96];
            c_type_name(arm->bind_types[b], ct);
            bind_local(em, arm->binds[b], false, bn);
            fprintf(o, "        %s %s = %s.u.%s._%u;\n", ct, bn, sv, vn, b);
            push_drop_managed(em, bn, arm->bind_types[b]);
        } else if (type_needs_drop(em->prog, arm->bind_types[b], 0u)) {
            char bm[128];
            c_mangle_name(arm->bind_types[b], bm);
            fprintf(o, "        rain_drop_%s(&%s.u.%s._%u);\n", bm, sv, vn, b);
        }
    }
}

static void emit_match_arm_head(Emitter *em, const MatchArm *arm, const TypeRef *sty,
                                const char *sv, bool is_read, uint32_t i) {
    FILE *o = em->out;
    const char *pfx = (i == 0u) ? "if" : "else if";
    if (arm->kind == PAT_WILD) {
        fprintf(o, "    %s {\n", i == 0u ? "if (true)" : "else");
        if (!is_read && type_needs_drop(em->prog, sty, 0u)) {
            char sm[128];
            c_mangle_name(sty, sm);
            fprintf(o, "        rain_drop_%s(&%s);\n", sm, sv);
        }
    } else if (arm->kind == PAT_INT) {
        fprintf(o, is_read ? "    %s (*(%s) == " : "    %s (%s == ", pfx, sv);
        emit_typed_int_c_lit(o, sty, arm->int_val);
        fprintf(o, ") {\n");
    } else if (arm->kind == PAT_BOOL) {
        fprintf(o, is_read ? "    %s (*(%s) == %s) {\n" : "    %s (%s == %s) {\n",
                pfx, sv, arm->bool_val ? "true" : "false");
    } else if (arm->kind == PAT_OK || arm->kind == PAT_ERR) {
        const char *neg = arm->kind == PAT_OK ? "" : "!";
        fprintf(o, is_read ? "    %s (%s(%s)->is_ok) {\n" : "    %s (%s%s.is_ok) {\n",
                pfx, neg, sv);
        emit_match_arm_bind(em, arm, sv, is_read);
    } else {
        char vt[160];
        c_enum_tag_ident(arm->enum_name, arm->variant_name, vt);
        fprintf(o, is_read ? "    %s ((%s)->tag == %s) {\n" : "    %s (%s.tag == %s) {\n",
                pfx, sv, vt);
        emit_match_arm_bind(em, arm, sv, is_read);
    }
}

static void emit_stmt_match(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    uint32_t tmark = em->managed_count;
    bool is_read = st->u.match_st.is_read;
    char sv[RAIN_LREF_BUF];
    if (is_read) {
        emit_var_or_addr(em, st->u.match_st.scrutinee, sv);
    } else {
        emit_expr(em, st->u.match_st.scrutinee, sv);
        pop_managed_to(em, tmark);
    }
    const TypeRef *sty = st->u.match_st.scrutinee->resolved_type;
    bool has_wild = false;
    bool all_jump = st->u.match_st.arm_count > 0u;
    fprintf(o, "    {\n");
    for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
        const MatchArm *arm = &st->u.match_st.arms[i];
        uint32_t amark = em->managed_count;
        uint32_t lmark = em->local_count;
        if (arm->kind == PAT_WILD) { has_wild = true; }
        emit_match_arm_head(em, arm, sty, sv, is_read, i);
        emit_block(em, arm->body, arm->body_count);
        em->local_count = lmark;
        bool jumped = block_ended_jump(arm->body, arm->body_count);
        if (!jumped) { all_jump = false; }
        if (jumped) { em->managed_count = amark; }
        else { pop_managed_to(em, amark); }
        fprintf(o, "    }\n");
    }
    if (!has_wild && st->u.match_st.arm_count > 0u) {
        fprintf(o, "    else { __builtin_unreachable(); }\n");
    }
    fprintf(o, "    }\n");
    if (is_read) {
        if (all_jump) { em->managed_count = tmark; }
        else { pop_managed_to(em, tmark); }
    }
}

static void emit_stmt_with_cown(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    char iv[RAIN_IDENT_LEN_MAX];
    char m[128];
    char cell_name[RAIN_IDENT_LEN_MAX];
    char closer[160] = "";
    char vn[96];
    uint32_t cid = ++em->tmp_id;
    uint32_t tmark = em->managed_count;
    emit_expr(em, st->u.with_cown_st.init, iv);
    pop_managed_to(em, tmark);
    uint32_t idx = claim_managed_slot(em, st->line);
    if (idx == UINT32_MAX) { return; }
    c_mangle_name(st->u.with_cown_st.payload_type, m);
    bind_local(em, st->u.with_cown_st.name, false, vn);
    snprintf(cell_name, sizeof(cell_name), "_cc_%u", cid);
    if (st->u.with_cown_st.has_close) {
        resolve_closer_sym(em->prog, st->u.with_cown_st.close_mod,
                           st->u.with_cown_st.close_fn,
                           st->u.with_cown_st.payload_type, closer);
    } else if (type_needs_drop(em->prog, st->u.with_cown_st.payload_type, 0u)) {
        snprintf(closer, sizeof(closer), "rain_drop_%s", m);
    }
    fprintf(o, "    {\n    Rain_CownCell_%s %s;\n", m, cell_name);
    fprintf(o, "    rain_cown_hdr_init(&%s.hdr.mu);\n", cell_name);
    fprintf(o, "    atomic_init(&%s.hdr.version, 0ull);\n", cell_name);
    fprintf(o, "    %s.hdr.cid = atomic_fetch_add(&g_rain_cown_seq, 1ull);\n", cell_name);
    fprintf(o, "    %s.val = %s;\n", cell_name, iv);
    fprintf(o, "    Rain_Cown_%s %s = &%s;\n", m, vn, cell_name);
    uint32_t tid = find_or_add_tramp(em, true, m, closer);
    uint32_t cm = ++em->tmp_id;
    fprintf(o, "    uint32_t rk_cleanup_mark_%u = rain_cleanup_push(rain_cu_t_%u, &%s);\n",
            cm, tid, cell_name);
    ManagedSlot *ms = &em->managed[idx];
    strncpy(ms->var, cell_name, sizeof(ms->var) - 1u);
    strncpy(ms->closer, closer, sizeof(ms->closer) - 1u);
    ms->kind = MG_COWN;
    ms->cu_mark = cm;
    emit_block(em, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
    em->managed_count -= 1u;
    emit_managed_one(o, em, idx);
    fprintf(o, "    }\n");
}

static void emit_stmt_with(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    char iv[RAIN_IDENT_LEN_MAX];
    char ct[128];
    char closer[160];
    char vn[96];
    uint32_t tmark = em->managed_count;
    emit_expr(em, st->u.with_st.init, iv);
    pop_managed_to(em, tmark);
    uint32_t idx = claim_managed_slot(em, st->line);
    if (idx == UINT32_MAX) { return; }
    c_type_name(st->u.with_st.inferred_type, ct);
    bind_local(em, st->u.with_st.name, false, vn);
    resolve_closer_sym(em->prog, st->u.with_st.close_mod, st->u.with_st.close_fn,
                       st->u.with_st.inferred_type, closer);
    uint32_t tid = find_or_add_tramp(em, false, ct, closer);
    uint32_t cm = ++em->tmp_id;
    fprintf(o, "    {\n    %s %s = %s;\n", ct, vn, iv);
    fprintf(o, "    uint32_t rk_cleanup_mark_%u = rain_cleanup_push(rain_cu_t_%u, &%s);\n",
            cm, tid, vn);
    ManagedSlot *ms = &em->managed[idx];
    strncpy(ms->var, vn, sizeof(ms->var) - 1u);
    strncpy(ms->closer, closer, sizeof(ms->closer) - 1u);
    ms->kind = MG_VAL;
    ms->cu_mark = cm;
    ms->tramp_id = tid;
    emit_block(em, st->u.with_st.body, st->u.with_st.body_count);
    em->managed_count -= 1u;
    emit_managed_one(o, em, idx);
    fprintf(o, "    }\n");
}

static void emit_stmt_for_range(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    uint32_t tmark = em->managed_count;
    char sv[RAIN_IDENT_LEN_MAX];
    char ev[RAIN_IDENT_LEN_MAX];
    emit_expr(em, st->u.for_range_st.start, sv);
    emit_expr(em, st->u.for_range_st.end, ev);
    pop_managed_to(em, tmark);
    uint32_t lid = ++em->tmp_id;
    char vn[96];
    bind_local(em, st->u.for_range_st.var_name, false, vn);
    assert(em->loop_depth < RAIN_AST_DEPTH_MAX);
    em->loop_managed_base[em->loop_depth] = em->managed_count;
    em->loop_ids[em->loop_depth] = lid;
    em->loop_depth += 1u;
    fprintf(o, "    for (int64_t %s = %s, _fe_%u = %s; %s < _fe_%u; ) {\n",
            vn, sv, lid, ev, vn, lid);
    fprintf(o, "        {\n");
    emit_block(em, st->u.for_range_st.body, st->u.for_range_st.body_count);
    fprintf(o, "        }\n");
    fprintf(o, "        if (0) goto _rain_loop_cnt_%u;\n", lid);
    fprintf(o, "        _rain_loop_cnt_%u: ;\n", lid);
    fprintf(o, "        %s = (int64_t)((uint64_t)%s + 1ull);\n    }\n", vn, vn);
    fprintf(o, "    if (0) goto _rain_loop_brk_%u;\n    _rain_loop_brk_%u: ;\n", lid, lid);
    em->loop_depth -= 1u;
}

static void emit_stmt_for_each(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    uint32_t tmark = em->managed_count;
    char bp[RAIN_LREF_BUF];
    emit_var_or_addr(em, st->u.for_each_st.iter, bp);
    const TypeRef *ity = st->u.for_each_st.iter_type;
    const TypeRef *ety = st->u.for_each_st.item_type;
    uint32_t lid = ++em->tmp_id;
    char ict[128];
    c_type_name(ity, ict);
    fprintf(o, "    {\n    const %s *_fb_%u = (%s);\n", ict, lid, bp);
    if (strcmp(ity->name, "Bytes") == 0) {
        fprintf(o, "    uint32_t _fl_%u = rain_bytes_raw_len(_fb_%u);\n", lid, lid);
    } else if (is_array_type(ity)) {
        fprintf(o, "    uint32_t _fl_%u = %uu;\n", lid, array_type_len(ity));
    } else {
        fprintf(o, "    uint32_t _fl_%u = _fb_%u->len;\n", lid, lid);
    }
    assert(em->loop_depth < RAIN_AST_DEPTH_MAX);
    em->loop_managed_base[em->loop_depth] = em->managed_count;
    em->loop_ids[em->loop_depth] = lid;
    em->loop_depth += 1u;
    fprintf(o, "    for (uint32_t _fi_%u = 0u; _fi_%u < _fl_%u; ) {\n        {\n", lid, lid, lid);
    if (st->u.for_each_st.has_index) {
        char in[96];
        bind_local(em, st->u.for_each_st.index_name, false, in);
        fprintf(o, "        int64_t %s = (int64_t)_fi_%u;\n", in, lid);
    }
    char xn[96];
    bool ptr = (strcmp(ity->name, "List") == 0 || is_array_type(ity)) &&
               !type_is_free(em->prog, ety, 0u);
    bind_local(em, st->u.for_each_st.item_name, ptr, xn);
    if (strcmp(ity->name, "Slice") == 0) {
        fprintf(o, "        int64_t %s = (int64_t)_fb_%u->ptr[_fi_%u];\n", xn, lid, lid);
    } else if (strcmp(ity->name, "Bytes") == 0) {
        fprintf(o, "        int64_t %s = (int64_t)rain_bytes_ptr(_fb_%u)[_fi_%u];\n", xn, lid, lid);
    } else if (strcmp(ity->name, "ByteBuf") == 0) {
        fprintf(o, "        int64_t %s = (int64_t)_fb_%u->data[_fi_%u];\n", xn, lid, lid);
    } else {
        char ect[128];
        c_type_name(ety, ect);
        const char *fld = is_array_type(ity) ? "data" : "items";
        if (!ptr) {
            fprintf(o, "        %s %s = _fb_%u->%s[_fi_%u];\n", ect, xn, lid, fld, lid);
        } else {
            fprintf(o, "        const %s *%s = &_fb_%u->%s[_fi_%u];\n", ect, xn, lid, fld, lid);
        }
    }
    emit_block(em, st->u.for_each_st.body, st->u.for_each_st.body_count);
    fprintf(o, "        }\n        if (0) goto _rain_loop_cnt_%u;\n", lid);
    fprintf(o, "        _rain_loop_cnt_%u: ;\n        _fi_%u += 1u;\n    }\n", lid, lid);
    fprintf(o, "    if (0) goto _rain_loop_brk_%u;\n    _rain_loop_brk_%u: ;\n    }\n", lid, lid);
    em->loop_depth -= 1u;
    pop_managed_to(em, tmark);
}

static void emit_stmt_while(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    uint32_t lid = ++em->tmp_id;
    assert(em->loop_depth < RAIN_AST_DEPTH_MAX);
    em->loop_managed_base[em->loop_depth] = em->managed_count;
    em->loop_ids[em->loop_depth] = lid;
    em->loop_depth += 1u;
    fprintf(o, "    for (;;) {\n");
    uint32_t cmark = em->managed_count;
    char cv[RAIN_IDENT_LEN_MAX];
    emit_expr(em, st->u.while_st.cond, cv);
    pop_managed_to(em, cmark);
    fprintf(o, "        if (!%s) break;\n        {\n", cv);
    emit_block(em, st->u.while_st.body, st->u.while_st.body_count);
    fprintf(o, "        }\n        if (0) goto _rain_loop_cnt_%u;\n", lid);
    fprintf(o, "        _rain_loop_cnt_%u: ;\n    }\n", lid);
    fprintf(o, "    if (0) goto _rain_loop_brk_%u;\n    _rain_loop_brk_%u: ;\n", lid, lid);
    em->loop_depth -= 1u;
}

static void emit_stmt_defer(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    uint32_t idx = claim_managed_slot(em, st->line);
    if (idx == UINT32_MAX) { return; }
    char closer[160];
    char dct[128];
    resolve_closer_sym(em->prog, st->u.defer_st.close_mod, st->u.defer_st.close_fn,
                       st->u.defer_st.arg_type, closer);
    c_type_name(st->u.defer_st.arg_type, dct);
    LocalBinding *lb = resolve_local_mut(em, st->u.defer_st.close_arg);
    const char *vn = lb->ident;
    uint32_t tid = find_or_add_tramp(em, false, dct, closer);
    uint32_t cm = ++em->tmp_id;
    ManagedSlot *ms = &em->managed[idx];
    strncpy(ms->var, vn, sizeof(ms->var) - 1u);
    strncpy(ms->closer, closer, sizeof(ms->closer) - 1u);
    ms->kind = MG_VAL;
    ms->cu_mark = cm;
    ms->tramp_id = tid;
    if (st->u.defer_st.is_errdefer) {
        fprintf(o, "    bool _ed_arm_%u = true;\n", cm);
        fprintf(o, "    Rain_ErrDeferCtx _ed_ctx_%u = { &_ed_arm_%u, &%s, rain_cu_t_%u };\n",
                cm, cm, vn, tid);
        fprintf(o, "    uint32_t rk_cleanup_mark_%u = "
                   "rain_cleanup_push(rain_cu_errdefer, &_ed_ctx_%u);\n", cm, cm);
        ms->is_errdefer = true;
        ms->arm_id = cm;
        lb->errdefer_arm_id = cm;
    } else {
        fprintf(o, "    uint32_t rk_cleanup_mark_%u = rain_cleanup_push(rain_cu_t_%u, &%s);\n",
                cm, tid, vn);
    }
}

static void emit_stmt_if_cswap(Emitter *em, const Stmt *st, const char *cv) {
    const Expr *ce = st->u.if_st.then_stmts[0]->u.discard_st.value;
    const TypeRef *lty = ce->u.call.args[0].expr->resolved_type;
    assert(lty != NULL);
    assert(lty->arg0 != NULL);
    char tn[128];
    char a0[RAIN_LREF_BUF];
    char a1[RAIN_IDENT_LEN_MAX];
    char a2[RAIN_IDENT_LEN_MAX];
    c_mangle_name(lty->arg0, tn);
    emit_var_or_addr(em, ce->u.call.args[0].expr, a0);
    emit_expr(em, ce->u.call.args[1].expr, a1);
    emit_expr(em, ce->u.call.args[2].expr, a2);
    fprintf(em->out, "    rain_list_cswap_u_%s(%s, %s, %s, %s);\n", tn, a0, a1, a2, cv);
}

static void emit_stmt_jump_or_branch(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    if (st->kind == ST_DEFER) {
        emit_stmt_defer(em, st);
        return;
    }
    if (st->kind == ST_BREAK || st->kind == ST_CONTINUE) {
        assert(em->loop_depth > 0u);
        uint32_t base = em->loop_managed_base[em->loop_depth - 1u];
        uint32_t lid = em->loop_ids[em->loop_depth - 1u];
        emit_managed_down_to(em, base);
        fprintf(o, "    goto _rain_loop_%s_%u;\n",
                st->kind == ST_BREAK ? "brk" : "cnt", lid);
        return;
    }
    if (st->kind == ST_RETRY) {
        emit_managed_down_to(em, em->when_saved_managed);
        fprintf(o, "    _w_did_retry_%u = true; goto _rain_when_end_%u;\n",
                em->when_arm_id, em->when_arm_id);
        return;
    }
    if (st->kind == ST_YIELD) {
        char yv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, st->u.yield_st.value, yv);
        if (em->yield_mode == EY_ISO) {
            fprintf(o, "    %s = (%s){ .is_ok = true, .ok = %s };\n",
                    em->iso_yield_var, em->iso_yield_ct, yv);
            emit_managed_down_to(em, em->iso_saved_managed);
            fprintf(o, "    g_rain_isolate_top -= 1u;\n    goto _rain_iso_end_%u;\n", em->iso_id);
        } else if (em->yield_mode == EY_BRANCH) {
            fprintf(o, "    %s = %s;\n", em->branch_yield_var, yv);
            emit_managed_down_to(em, em->branch_saved_managed);
            fprintf(o, "    goto _rain_br_end_%u;\n", em->branch_id);
        } else {
            fprintf(o, "    %s = %s;\n", em->when_yield_var, yv);
            emit_managed_down_to(em, em->when_saved_managed);
            fprintf(o, "    goto _rain_when_end_%u;\n", em->when_arm_id);
        }
        return;
    }
    if (st->kind == ST_IF) {
        uint32_t tmark = em->managed_count;
        char cv[RAIN_IDENT_LEN_MAX];
        emit_expr(em, st->u.if_st.cond, cv);
        pop_managed_to(em, tmark);
        if (st->u.if_st.cswap_safe) {
            emit_stmt_if_cswap(em, st, cv);
            return;
        }
        fprintf(o, "    if (%s) {\n", cv);
        emit_block(em, st->u.if_st.then_stmts, st->u.if_st.then_count);
        fprintf(o, "    }");
        if (st->u.if_st.else_count > 0u) {
            fprintf(o, " else {\n");
            emit_block(em, st->u.if_st.else_stmts, st->u.if_st.else_count);
            fprintf(o, "    }");
        }
        fprintf(o, "\n");
        return;
    }
    emit_stmt_while(em, st);
}

static void emit_stmt_control(Emitter *em, const Stmt *st) {
    if (st->kind == ST_WHEN) { emit_stmt_when(em, st); return; }
    if (st->kind == ST_SCOPE) { emit_stmt_scope(em, st); return; }
    if (st->kind == ST_SPAWN) { emit_stmt_spawn(em, st->u.spawn_st); return; }
    if (st->kind == ST_HANDLE) { emit_stmt_handle(em, st); return; }
    if (st->kind == ST_MATCH) { emit_stmt_match(em, st); return; }
    if (st->kind == ST_WITH_COWN) { emit_stmt_with_cown(em, st); return; }
    if (st->kind == ST_WITH) { emit_stmt_with(em, st); return; }
    if (st->kind == ST_FOR_RANGE) { emit_stmt_for_range(em, st); return; }
    if (st->kind == ST_FOR_EACH) { emit_stmt_for_each(em, st); return; }
    emit_stmt_jump_or_branch(em, st);
}

static void emit_stmt_unpack(Emitter *em, const Stmt *st) {
    FILE *o = em->out;
    uint32_t tmark = em->managed_count;
    char ev[RAIN_IDENT_LEN_MAX];
    emit_expr(em, st->u.unpack_st.init, ev);
    pop_managed_to(em, tmark);
    for (uint32_t i = 0u; i < st->u.unpack_st.bind_count; i++) {
        const FieldBind *fb = &st->u.unpack_st.binds[i];
        char fn[96];
        c_safe_ident(fb->field_name, fn);
        if (fb->is_discard) {
            if (type_needs_drop(em->prog, fb->field_type, 0u)) {
                char fm[128];
                c_mangle_name(fb->field_type, fm);
                fprintf(o, "    rain_drop_%s(&%s.%s);\n", fm, ev, fn);
            } else {
                fprintf(o, "    (void)%s.%s;\n", ev, fn);
            }
        } else {
            char fct[128];
            char bn[96];
            c_type_name(fb->field_type, fct);
            bind_local(em, fb->bind_name, false, bn);
            fprintf(o, "    %s %s = %s.%s;\n", fct, bn, ev, fn);
            push_drop_managed(em, bn, fb->field_type);
        }
    }
}

static void emit_stmt(Emitter *em, const Stmt *st) {
    assert(st != NULL);
    FILE *o = em->out;
    switch (st->kind) {
        case ST_LET: {
            uint32_t tmark = em->managed_count;
            char ev[RAIN_IDENT_LEN_MAX];
            char ct[128];
            char vn[96];
            emit_expr(em, st->u.let_st.init, ev);
            pop_managed_to(em, tmark);
            c_type_name(st->u.let_st.inferred_type, ct);
            bind_local(em, st->u.let_st.name, false, vn);
            fprintf(o, "    %s %s = %s;\n", ct, vn, ev);
            push_drop_managed(em, vn, st->u.let_st.inferred_type);
            return;
        }
        case ST_UNPACK:
            emit_stmt_unpack(em, st);
            return;
        case ST_ASSIGN:
            emit_stmt_assign_v02(em, st);
            return;
        case ST_DISCARD:
        case ST_CALL: {
            uint32_t tmark = em->managed_count;
            const Expr *ex = (st->kind == ST_DISCARD) ? st->u.discard_st.value
                                                      : st->u.call_st.call_expr;
            char ev[RAIN_IDENT_LEN_MAX];
            emit_expr(em, ex, ev);
            if (type_needs_drop(em->prog, ex->resolved_type, 0u)) {
                char dm[128];
                c_mangle_name(ex->resolved_type, dm);
                fprintf(o, "    rain_drop_%s(&%s);\n", dm, ev);
            } else {
                fprintf(o, "    (void)%s;\n", ev);
            }
            pop_managed_to(em, tmark);
            return;
        }
        case ST_RETURN: {
            char ev[RAIN_IDENT_LEN_MAX];
            emit_expr(em, st->u.ret_st.value, ev);
            emit_managed_cleanups_mode(em, st->u.ret_st.value->kind == EX_ERR);
            fprintf(o, "    return %s;\n", ev);
            return;
        }
        case ST_IF: case ST_WHILE: case ST_FOR_RANGE: case ST_FOR_EACH:
        case ST_BREAK: case ST_CONTINUE: case ST_MATCH: case ST_WITH: case ST_WITH_COWN:
        case ST_DEFER: case ST_WHEN: case ST_RETRY: case ST_YIELD: case ST_SCOPE: case ST_SPAWN:
        case ST_HANDLE: {
            uint32_t lmark = em->local_count;
            emit_stmt_control(em, st);
            em->local_count = lmark;
            return;
        }
    }
    assert(false);
}

static void emit_block(Emitter *em, Stmt *const *stmts, uint32_t count) {
    assert(em != NULL);
    uint32_t saved_managed = em->managed_count;
    uint32_t lmark = em->local_count;
    uint32_t live_n = 0u;
    for (uint32_t index = 0u; index < count; index++) {
        if (stmts[index]->is_dead) { break; }
        emit_line_directive(em, stmts[index]->line);
        emit_stmt(em, stmts[index]);
        live_n = index + 1u;
    }
    em->local_count = lmark;
    const Stmt *last = live_n > 0u ? stmts[live_n - 1u] : NULL;
    bool ended_panic = last != NULL && last->kind == ST_CALL &&
                       last->u.call_st.call_expr->kind == EX_CALL &&
                       last->u.call_st.call_expr->u.call.callee_mod[0] == '\0' &&
                       strcmp(last->u.call_st.call_expr->u.call.callee, "panic") == 0;
    bool ended_jump = last != NULL &&
        (last->kind == ST_RETURN || last->kind == ST_RETRY ||
         last->kind == ST_YIELD || last->kind == ST_BREAK ||
         last->kind == ST_CONTINUE || ended_panic);
    while (em->managed_count > saved_managed) {
        em->managed_count -= 1u;
        if (!ended_jump) {
            emit_managed_one(em->out, em, em->managed_count);
        }
    }
}

static void emit_ffi_sig(FILE *o, const FnDef *fn) {
    assert(fn != NULL);
    char rct[128];
    if (strcmp(fn->ret_type->name, "Unit") == 0) {
        strcpy(rct, "void");
    } else {
        c_type_name(fn->ret_type, rct);
    }
    fprintf(o, "%s %s(", rct, fn->name);
    if (fn->param_count == 0u) {
        fprintf(o, "void");
    } else {
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            const ParamDef *pd = &fn->params[p];
            const char *sep = (p == 0u) ? "" : ", ";
            char pn[96];
            c_safe_ident(pd->name, pn);
            if (pd->mode == MODE_READ && strcmp(pd->type_ref->name, "Bytes") == 0) {
                fprintf(o, "%sconst uint8_t *%s_ptr, uint32_t %s_len", sep, pn, pn);
                continue;
            }
            if (pd->mode == MODE_TAKE && strcmp(pd->type_ref->name, "Slice") == 0) {
                fprintf(o, "%sconst uint8_t *%s_ptr, uint32_t %s_len", sep, pn, pn);
                continue;
            }
            if (pd->mode == MODE_INOUT && strcmp(pd->type_ref->name, "ByteBuf") == 0) {
                fprintf(o, "%suint8_t *%s_dst, uint32_t %s_cap, uint32_t *%s_out_len",
                        sep, pn, pn, pn);
                continue;
            }
            char pct[128];
            c_type_name(pd->type_ref, pct);
            if (pd->mode == MODE_READ) {
                fprintf(o, "%sconst %s *%s", sep, pct, pn);
            } else if (pd->mode == MODE_INOUT) {
                fprintf(o, "%s%s *%s", sep, pct, pn);
            } else {
                fprintf(o, "%s%s %s", sep, pct, pn);
            }
        }
    }
    fprintf(o, ")");
}

static void emit_fn_sig(FILE *o, const Program *prog, const FnDef *fn, const ClosureSpec *spec) {
    assert(fn != NULL);
    char rct[128];
    char sym[160];
    c_type_name(fn->ret_type, rct);
    if (spec == NULL) { c_fn_symbol(prog, fn->origin_module, fn->name, sym); }
    else { snprintf(sym, sizeof(sym), "rain_closure__clos_%u", spec->id); }
    fprintf(o, "%s %s(", rct, sym);
    if (fn->param_count == 0u) {
        fprintf(o, "void");
    } else {
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            char pct[128];
            char pn[96];
            c_type_name(fn->params[p].type_ref, pct);
            c_safe_ident(fn->params[p].name, pn);
            const char *sep = (p == 0u) ? "" : ", ";
            if (closure_spec_has(spec, p)) {
                fprintf(o, "%svoid *rk_closure_env_%u", sep, p);
            } else if (fn->params[p].mode == MODE_READ) {
                fprintf(o, "%sconst %s *%s", sep, pct, pn);
            } else if (fn->params[p].mode == MODE_INOUT) {
                fprintf(o, "%s%s *%s", sep, pct, pn);
            } else {
                fprintf(o, "%s%s %s", sep, pct, pn);
            }
        }
    }
    fprintf(o, ")");
}

static void emit_test_runner(Emitter *em, const Program *prog) {
    FILE *o = em->out;
    TypeRef tu = {"Unit", NULL, NULL, {NULL}, 0u, NULL};
    TypeRef ti = {"Int", NULL, NULL, {NULL}, 0u, NULL};
    TypeRef tres = {"Result", &tu, &ti, {NULL}, 0u, NULL};
    FnDef synth;
    memset(&synth, 0, sizeof(synth));
    synth.ret_type = &tres;
    for (uint32_t i = 0u; i < prog->test_count; i++) {
        em->cur_fn = &synth;
        em->managed_count = 0u;
        emit_line_directive(em, prog->tests[i].line);
        fprintf(o, "static RainRes_Unit_Int rain_test_%u(void) {\n", i);
        emit_block(em, prog->tests[i].body, prog->tests[i].body_count);
        assert(em->managed_count == 0u);
        fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n\n");
    }
    fprintf(o, "int main(int argc, char **argv) {\n    (void)argc; (void)argv;\n");
    fprintf(o, "    uint32_t passed = 0u; uint32_t failed = 0u; uint32_t skipped = 0u;\n");
    fprintf(o, "    bool first_out = true;\n");
    fprintf(o, "    rain_test_json_begin(");
    emit_json_c_str(o, prog->module_name, (uint32_t)strlen(prog->module_name), false);
    fprintf(o, ");\n");
    for (uint32_t i = 0u; i < prog->test_count; i++) {
        const TestDef *td = &prog->tests[i];
        const char *nb = td->name_bytes != NULL ? td->name_bytes : td->name;
        uint32_t nl = td->name_bytes != NULL ? td->name_len : (uint32_t)strlen(td->name);
        fprintf(o, "    {\n        const char *raw_name = ");
        emit_raw_c_str(o, nb, nl, td->name_bytes != NULL);
        fprintf(o, ";\n        const char *tname = ");
        emit_json_c_str(o, nb, nl, td->name_bytes != NULL);
        fprintf(o, ";\n        if (!rain_test_should_run(raw_name)) {\n");
        fprintf(o, "            skipped += 1u;\n        } else {\n");
        fprintf(o, "            g_rain_test_fail_line = 0LL; g_rain_test_has_eq = false; "
                   "g_rain_test_eq_unsigned = false;\n"
                   "            RainRes_Unit_Int r = rain_test_%u();\n", i);
        fprintf(o, "            if (r.is_ok) passed += 1u; else failed += 1u;\n");
        fprintf(o, "            rain_test_json_case(first_out, tname, r.is_ok, "
                   "r.is_ok ? 0LL : r.err, g_rain_test_fail_line, g_rain_test_has_eq, "
                   "g_rain_test_eq_unsigned, g_rain_test_exp, g_rain_test_got);\n");
        fprintf(o, "            first_out = false;\n        }\n    }\n");
    }
    fprintf(o, "    rain_test_json_end(passed, failed, skipped);\n");
    fprintf(o, "    return failed == 0u ? 0 : 1;\n}\n");
}

static void emit_spawn_helpers_in_block(Emitter *em, Stmt *const *stmts, uint32_t count);

static void emit_spawn_helpers_in_expr(Emitter *em, const Expr *e) {
    if (e == NULL) { return; }
    if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            emit_spawn_helpers_in_block(em, e->u.when_ex.arms[a].body,
                                        e->u.when_ex.arms[a].body_count);
        }
    } else if (e->kind == EX_ISOLATE) {
        emit_spawn_helpers_in_block(em, e->u.isolate_ex.body, e->u.isolate_ex.body_count);
    } else if ((e->kind == EX_IF || e->kind == EX_MATCH) && e->u.branch_stmt != NULL) {
        Stmt *bs = e->u.branch_stmt;
        emit_spawn_helpers_in_block(em, &bs, 1u);
    } else if (e->kind == EX_FIELD) { emit_spawn_helpers_in_expr(em, e->u.field.base); }
    else if (e->kind == EX_INDEX) {
        emit_spawn_helpers_in_expr(em, e->u.index_expr.base);
        emit_spawn_helpers_in_expr(em, e->u.index_expr.index);
    } else if (e->kind == EX_SUBSLICE) {
        emit_spawn_helpers_in_expr(em, e->u.subslice.base);
        emit_spawn_helpers_in_expr(em, e->u.subslice.start);
        emit_spawn_helpers_in_expr(em, e->u.subslice.end);
    } else if (e->kind == EX_UNARY) { emit_spawn_helpers_in_expr(em, e->u.unary.operand); }
    else if (e->kind == EX_BINARY) {
        emit_spawn_helpers_in_expr(em, e->u.binary.lhs);
        emit_spawn_helpers_in_expr(em, e->u.binary.rhs);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        emit_spawn_helpers_in_expr(em, e->u.wrap.inner);
    } else if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            emit_spawn_helpers_in_expr(em, e->u.call.args[i].expr);
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            emit_spawn_helpers_in_expr(em, e->u.slit.inits[i].value);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            emit_spawn_helpers_in_expr(em, e->u.elit.args[i]);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            emit_spawn_helpers_in_expr(em, e->u.array_lit.elems[i]);
        }
    } else if (e->kind == EX_ARRAY_REPEAT) {
        emit_spawn_helpers_in_expr(em, e->u.array_repeat.value);
        emit_spawn_helpers_in_expr(em, e->u.array_repeat.count_expr);
    }
}

static void emit_spawn_capture_binding(Emitter *em, const SpawnCapture *cap) {
    char ct[128];
    char cn[96];
    c_type_name(cap->resolved_type, ct);
    c_safe_ident(cap->name, cn);
    bool value = cap->is_take || cap->is_copy;
    const char *q = cap->is_mut || value ? "" : "const ";
    const char *ptr = value ? "" : "*";
    fprintf(em->out, "    %s%s %s%s = _env->%s;\n", q, ct, ptr, cn, cn);
    fprintf(em->out, "    (void)%s;\n", cn);
    bind_local(em, cap->name, !value, cn);
    if (cap->is_take) { push_drop_managed(em, cn, cap->resolved_type); }
}

static void emit_one_spawn_helper(Emitter *em, SpawnBlock *sb) {
    FILE *o = em->out;
    emit_spawn_helpers_in_block(em, sb->body, sb->body_count);
    sb->emit_id = em->spawn_seq++;
    fprintf(o, "typedef struct {\n    Rain_CapCtx _caps;\n");
    for (uint32_t c = 0u; c < sb->capture_count; c++) {
        char ct[128];
        char cn[96];
        c_type_name(sb->captures[c].resolved_type, ct);
        c_safe_ident(sb->captures[c].name, cn);
        const SpawnCapture *cap = &sb->captures[c];
        bool value = cap->is_take || cap->is_copy;
        const char *q = cap->is_mut || value ? "" : "const ";
        fprintf(o, "    %s%s %s%s;\n", q, ct, value ? "" : "*", cn);
    }
    fprintf(o, "} Rain_SpawnEnv_%u;\n\n", sb->emit_id);
    emit_line_directive(em, sb->line);
    fprintf(o, "static void *rain_spawn_fn_%u(void *_raw) {\n", sb->emit_id);
    fprintf(o, "    Rain_SpawnEnv_%u *_env = (Rain_SpawnEnv_%u *)_raw;\n",
            sb->emit_id, sb->emit_id);
    fprintf(o, "    Rain_CapCtx _prev_caps = g_rain_caps;\n");
    fprintf(o, "    uint32_t _cap_mark = rain_cleanup_push(rain_cu_cap, &_prev_caps);\n");
    fprintf(o, "    g_rain_caps = _env->_caps;\n");
    const FnDef *saved_fn = em->cur_fn;
    uint32_t saved_locals = em->local_count;
    uint32_t saved_managed = em->managed_count;
    em->cur_fn = NULL;
    em->local_count = 0u;
    em->managed_count = 0u;
    for (uint32_t c = 0u; c < sb->capture_count; c++) {
        emit_spawn_capture_binding(em, &sb->captures[c]);
    }
    emit_block(em, sb->body, sb->body_count);
    if (!block_ended_jump(sb->body, sb->body_count)) { pop_managed_to(em, 0u); }
    em->managed_count = saved_managed;
    em->local_count = saved_locals;
    em->cur_fn = saved_fn;
    fprintf(o, "    rain_cleanup_pop_to(_cap_mark);\n    g_rain_caps = _prev_caps;\n"
               "    return NULL;\n}\n\n");
}

static void emit_spawn_helpers_in_block(Emitter *em, Stmt *const *stmts, uint32_t count) {
    for (uint32_t i = 0u; i < count; i++) {
        Stmt *st = stmts[i];
        if (st->is_dead) { break; }
        if (st->kind == ST_LET) { emit_spawn_helpers_in_expr(em, st->u.let_st.init); }
        else if (st->kind == ST_UNPACK) { emit_spawn_helpers_in_expr(em, st->u.unpack_st.init); }
        else if (st->kind == ST_ASSIGN) {
            emit_spawn_helpers_in_expr(em, st->u.assign_st.lhs);
            emit_spawn_helpers_in_expr(em, st->u.assign_st.value);
        } else if (st->kind == ST_DISCARD) {
            emit_spawn_helpers_in_expr(em, st->u.discard_st.value);
        } else if (st->kind == ST_RETURN) { emit_spawn_helpers_in_expr(em, st->u.ret_st.value); }
        else if (st->kind == ST_YIELD) { emit_spawn_helpers_in_expr(em, st->u.yield_st.value); }
        else if (st->kind == ST_CALL) { emit_spawn_helpers_in_expr(em, st->u.call_st.call_expr); }
        else if (st->kind == ST_IF) {
            emit_spawn_helpers_in_expr(em, st->u.if_st.cond);
            emit_spawn_helpers_in_block(em, st->u.if_st.then_stmts, st->u.if_st.then_count);
            emit_spawn_helpers_in_block(em, st->u.if_st.else_stmts, st->u.if_st.else_count);
        } else if (st->kind == ST_WHILE) {
            emit_spawn_helpers_in_expr(em, st->u.while_st.cond);
            emit_spawn_helpers_in_block(em, st->u.while_st.body, st->u.while_st.body_count);
        } else if (st->kind == ST_FOR_RANGE) {
            emit_spawn_helpers_in_expr(em, st->u.for_range_st.start);
            emit_spawn_helpers_in_expr(em, st->u.for_range_st.end);
            emit_spawn_helpers_in_block(em, st->u.for_range_st.body,
                                        st->u.for_range_st.body_count);
        } else if (st->kind == ST_FOR_EACH) {
            emit_spawn_helpers_in_expr(em, st->u.for_each_st.iter);
            emit_spawn_helpers_in_block(em, st->u.for_each_st.body,
                                        st->u.for_each_st.body_count);
        } else if (st->kind == ST_MATCH) {
            emit_spawn_helpers_in_expr(em, st->u.match_st.scrutinee);
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                emit_spawn_helpers_in_block(em, st->u.match_st.arms[a].body,
                                            st->u.match_st.arms[a].body_count);
            }
        } else if (st->kind == ST_WITH) {
            emit_spawn_helpers_in_expr(em, st->u.with_st.init);
            emit_spawn_helpers_in_block(em, st->u.with_st.body, st->u.with_st.body_count);
        } else if (st->kind == ST_WITH_COWN) {
            emit_spawn_helpers_in_expr(em, st->u.with_cown_st.init);
            emit_spawn_helpers_in_block(em, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
        } else if (st->kind == ST_WHEN) {
            for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
                emit_spawn_helpers_in_block(em, st->u.when_st.arms[a].body,
                                            st->u.when_st.arms[a].body_count);
            }
        } else if (st->kind == ST_HANDLE) {
            emit_spawn_helpers_in_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
        } else if (st->kind == ST_SCOPE) {
            emit_spawn_helpers_in_block(em, st->u.scope_st.body, st->u.scope_st.body_count);
        } else if (st->kind == ST_SPAWN) {
            emit_one_spawn_helper(em, st->u.spawn_st);
        }
    }
}

static void collect_tramps_block(Emitter *em, Stmt *const *stmts, uint32_t count);

static void collect_tramps_expr(Emitter *em, const Expr *e) {
    if (e == NULL) { return; }
    if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            collect_tramps_block(em, e->u.when_ex.arms[a].body, e->u.when_ex.arms[a].body_count);
        }
    } else if (e->kind == EX_ISOLATE) {
        collect_tramps_block(em, e->u.isolate_ex.body, e->u.isolate_ex.body_count);
    } else if ((e->kind == EX_IF || e->kind == EX_MATCH) && e->u.branch_stmt != NULL) {
        Stmt *bs = e->u.branch_stmt;
        collect_tramps_block(em, &bs, 1u);
    } else if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        collect_tramps_block(em, e->u.closure->body, e->u.closure->body_count);
    } else if (e->kind == EX_FIELD) { collect_tramps_expr(em, e->u.field.base); }
    else if (e->kind == EX_INDEX) {
        collect_tramps_expr(em, e->u.index_expr.base);
        collect_tramps_expr(em, e->u.index_expr.index);
    } else if (e->kind == EX_SUBSLICE) {
        collect_tramps_expr(em, e->u.subslice.base);
        collect_tramps_expr(em, e->u.subslice.start);
        collect_tramps_expr(em, e->u.subslice.end);
    } else if (e->kind == EX_UNARY) { collect_tramps_expr(em, e->u.unary.operand); }
    else if (e->kind == EX_BINARY) {
        collect_tramps_expr(em, e->u.binary.lhs);
        collect_tramps_expr(em, e->u.binary.rhs);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        collect_tramps_expr(em, e->u.wrap.inner);
    } else if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            collect_tramps_expr(em, e->u.call.args[i].expr);
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            collect_tramps_expr(em, e->u.slit.inits[i].value);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            collect_tramps_expr(em, e->u.elit.args[i]);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            collect_tramps_expr(em, e->u.array_lit.elems[i]);
        }
    } else if (e->kind == EX_ARRAY_REPEAT) {
        collect_tramps_expr(em, e->u.array_repeat.value);
        collect_tramps_expr(em, e->u.array_repeat.count_expr);
    }
}

static void collect_tramps_resource(Emitter *em, const Stmt *st) {
    if (st->kind == ST_WITH) {
        char ct[128];
        char cl[160];
        c_type_name(st->u.with_st.inferred_type, ct);
        resolve_closer_sym(em->prog, st->u.with_st.close_mod, st->u.with_st.close_fn,
                           st->u.with_st.inferred_type, cl);
        (void)find_or_add_tramp(em, false, ct, cl);
        collect_tramps_expr(em, st->u.with_st.init);
        collect_tramps_block(em, st->u.with_st.body, st->u.with_st.body_count);
    } else if (st->kind == ST_DEFER) {
        char ct[128];
        char cl[160];
        c_type_name(st->u.defer_st.arg_type, ct);
        resolve_closer_sym(em->prog, st->u.defer_st.close_mod, st->u.defer_st.close_fn,
                           st->u.defer_st.arg_type, cl);
        (void)find_or_add_tramp(em, false, ct, cl);
    } else if (st->kind == ST_WITH_COWN) {
        char m[128];
        char cl[160] = "";
        c_mangle_name(st->u.with_cown_st.payload_type, m);
        if (st->u.with_cown_st.has_close) {
            resolve_closer_sym(em->prog, st->u.with_cown_st.close_mod,
                               st->u.with_cown_st.close_fn,
                               st->u.with_cown_st.payload_type, cl);
        } else if (type_needs_drop(em->prog, st->u.with_cown_st.payload_type, 0u)) {
            snprintf(cl, sizeof(cl), "rain_drop_%s", m);
        }
        (void)find_or_add_tramp(em, true, m, cl);
        collect_tramps_expr(em, st->u.with_cown_st.init);
        collect_tramps_block(em, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
    }
}

static void collect_tramps_block(Emitter *em, Stmt *const *stmts, uint32_t count) {
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        if (st->is_dead) { break; }
        if (st->kind == ST_LET) { collect_tramps_expr(em, st->u.let_st.init); }
        else if (st->kind == ST_UNPACK) { collect_tramps_expr(em, st->u.unpack_st.init); }
        else if (st->kind == ST_ASSIGN) {
            collect_tramps_expr(em, st->u.assign_st.lhs);
            collect_tramps_expr(em, st->u.assign_st.value);
        } else if (st->kind == ST_DISCARD) { collect_tramps_expr(em, st->u.discard_st.value); }
        else if (st->kind == ST_RETURN) { collect_tramps_expr(em, st->u.ret_st.value); }
        else if (st->kind == ST_YIELD) { collect_tramps_expr(em, st->u.yield_st.value); }
        else if (st->kind == ST_CALL) { collect_tramps_expr(em, st->u.call_st.call_expr); }
        else if (st->kind == ST_IF) {
            collect_tramps_expr(em, st->u.if_st.cond);
            collect_tramps_block(em, st->u.if_st.then_stmts, st->u.if_st.then_count);
            collect_tramps_block(em, st->u.if_st.else_stmts, st->u.if_st.else_count);
        } else if (st->kind == ST_WHILE) {
            collect_tramps_expr(em, st->u.while_st.cond);
            collect_tramps_block(em, st->u.while_st.body, st->u.while_st.body_count);
        } else if (st->kind == ST_FOR_RANGE) {
            collect_tramps_expr(em, st->u.for_range_st.start);
            collect_tramps_expr(em, st->u.for_range_st.end);
            collect_tramps_block(em, st->u.for_range_st.body, st->u.for_range_st.body_count);
        } else if (st->kind == ST_FOR_EACH) {
            collect_tramps_expr(em, st->u.for_each_st.iter);
            collect_tramps_block(em, st->u.for_each_st.body, st->u.for_each_st.body_count);
        } else if (st->kind == ST_MATCH) {
            collect_tramps_expr(em, st->u.match_st.scrutinee);
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                collect_tramps_block(em, st->u.match_st.arms[a].body,
                                     st->u.match_st.arms[a].body_count);
            }
        } else if (st->kind == ST_HANDLE) {
            collect_tramps_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
        } else if (st->kind == ST_WHEN) {
            for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
                collect_tramps_block(em, st->u.when_st.arms[a].body,
                                     st->u.when_st.arms[a].body_count);
            }
        } else if (st->kind == ST_SCOPE) {
            collect_tramps_block(em, st->u.scope_st.body, st->u.scope_st.body_count);
        } else if (st->kind == ST_SPAWN) {
            collect_tramps_block(em, st->u.spawn_st->body, st->u.spawn_st->body_count);
        } else {
            collect_tramps_resource(em, st);
        }
    }
}

static void emit_all_cleanup_trampolines(Emitter *em, const Program *prog, EmitMode mode) {
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_extern && prog->fns[i].type_param_count == 0u) {
            collect_tramps_block(em, prog->fns[i].body, prog->fns[i].body_count);
        }
    }
    if (mode == EMIT_TEST) {
        for (uint32_t t = 0u; t < prog->test_count; t++) {
            collect_tramps_block(em, prog->tests[t].body, prog->tests[t].body_count);
        }
    }
    for (uint32_t i = 0u; i < em->tramp_count; i++) {
        const CleanupTramp *tr = &em->tramps[i];
        if (tr->is_cown) {
            fprintf(em->out, "static void rain_cu_t_%u(void *p) {\n", i);
            fprintf(em->out, "    Rain_CownCell_%s *c = (Rain_CownCell_%s *)p;\n",
                    tr->ctype, tr->ctype);
            fprintf(em->out, "    rain_cown_hdr_destroy(&c->hdr.mu);\n");
            if (tr->closer[0] != '\0') {
                if (strncmp(tr->closer, "rain_drop_", 10u) == 0) {
                    fprintf(em->out, "    %s(&c->val);\n", tr->closer);
                } else {
                    fprintf(em->out, "    (void)%s(c->val);\n", tr->closer);
                }
            }
            fprintf(em->out, "}\n");
        } else {
            fprintf(em->out, "static void rain_cu_t_%u(void *p) {\n"
                             "    %s _v = *(%s *)p; rain_mem_set(p, 0, sizeof(_v)); "
                             "(void)%s(_v);\n}\n",
                    i, tr->ctype, tr->ctype, tr->closer);
        }
    }
    if (em->tramp_count > 0u) { fprintf(em->out, "\n"); }
}

static void emit_all_spawn_helpers(Emitter *em, const Program *prog, EmitMode mode) {
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_extern && prog->fns[i].type_param_count == 0u) {
            const FnDef *fn = &prog->fns[i];
            const char *saved = em->src_path;
            if (fn->debug_path != NULL) { em->src_path = fn->debug_path; }
            emit_spawn_helpers_in_block(em, fn->body, fn->body_count);
            em->src_path = saved;
        }
    }
    if (mode == EMIT_TEST) {
        for (uint32_t t = 0u; t < prog->test_count; t++) {
            emit_spawn_helpers_in_block(em, prog->tests[t].body, prog->tests[t].body_count);
        }
    }
}

static void emit_derived_field_step(FILE *o, const Program *prog, const char *tr,
                                    const TypeRef *fty, const char *ea, const char *eb,
                                    const char *ind) {
    const char *meth = strcmp(tr, "Eq") == 0 ? "eq" : (strcmp(tr, "Hash") == 0 ? "hash" : "cmp");
    char sym[160];
    resolve_trait_c_symbol(prog, tr, fty, meth, sym);
    if (strcmp(tr, "Hash") == 0) {
        fprintf(o, "%s_dh = rain_mix_u64(_dh ^ (uint64_t)%s(&(%s)));\n", ind, sym, ea);
    } else if (strcmp(tr, "Eq") == 0) {
        fprintf(o, "%sif (!%s(&(%s), &(%s))) return false;\n", ind, sym, ea, eb);
    } else {
        fprintf(o, "%s{ int64_t _dc = %s(&(%s), &(%s)); if (_dc != 0LL) return _dc; }\n",
                ind, sym, ea, eb);
    }
}

static void emit_derived_impl_fn(Emitter *em, const FnDef *fn) {
    FILE *o = em->out;
    const char *tr = fn->derived_trait;
    bool is_eq = strcmp(tr, "Eq") == 0;
    bool is_hash = strcmp(tr, "Hash") == 0;
    const StructDef *sd = find_struct_def(em->prog, fn->derived_target);
    if (sd != NULL) {
        if (is_hash) { fprintf(o, "    uint64_t _dh = 14695981039346656037ull;\n"); }
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            char fn_c[96];
            char ea[128];
            char eb[128];
            c_safe_ident(sd->fields[f].name, fn_c);
            snprintf(ea, sizeof(ea), "a->%s", fn_c);
            snprintf(eb, sizeof(eb), "b->%s", fn_c);
            emit_derived_field_step(o, em->prog, tr, sd->fields[f].type_ref, ea, eb, "    ");
        }
        fprintf(o, "    return %s;\n}\n\n", is_eq ? "true" : (is_hash ? "(int64_t)_dh" : "0LL"));
        return;
    }
    const EnumDef *ed = find_enum_def(em->prog, fn->derived_target);
    assert(ed != NULL);
    if (is_eq) { fprintf(o, "    if (a->tag != b->tag) return false;\n"); }
    else if (is_hash) { fprintf(o, "    uint64_t _dh = rain_mix_u64((uint64_t)a->tag);\n"); }
    else {
        fprintf(o, "    if (a->tag != b->tag) return a->tag < b->tag ? -1LL : 1LL;\n");
    }
    fprintf(o, "    switch (a->tag) {\n");
    for (uint32_t v = 0u; v < ed->variant_count; v++) {
        if (ed->variants[v].field_count == 0u) { continue; }
        char vt[160];
        char vn[96];
        c_enum_tag_ident(ed->name, ed->variants[v].name, vt);
        c_safe_ident(ed->variants[v].name, vn);
        fprintf(o, "        case %s:\n", vt);
        for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
            char ea[140];
            char eb[140];
            snprintf(ea, sizeof(ea), "a->u.%s._%u", vn, f);
            snprintf(eb, sizeof(eb), "b->u.%s._%u", vn, f);
            emit_derived_field_step(o, em->prog, tr, ed->variants[v].fields[f], ea, eb,
                                    "            ");
        }
        fprintf(o, "            break;\n");
    }
    fprintf(o, "        default: break;\n    }\n    return %s;\n}\n\n",
            is_eq ? "true" : (is_hash ? "(int64_t)_dh" : "0LL"));
}

static void emit_closure_helpers_block(Emitter *em, Stmt *const *stmts, uint32_t count);

static void emit_closure_ctx_and_sig(FILE *o, const ClosureData *cd, uint32_t id) {
    if (cd->capture_count > 0u) {
        fprintf(o, "typedef struct {");
        for (uint32_t i = 0u; i < cd->capture_count; i++) {
            char cct[128];
            c_type_name(cd->captures[i].type_ref, cct);
            fprintf(o, " %s%s *c_%u;", cd->captures[i].is_mut ? "" : "const ", cct, i);
        }
        fprintf(o, " } RainClosCtx_%u;\n", id);
    }
    char rct[128];
    c_type_name(cd->resolved_ret, rct);
    fprintf(o, "static inline %s rain_clos_%u(void *_raw_ctx", rct, id);
    for (uint32_t p = 0u; p < cd->param_count; p++) {
        char pct[128];
        char pn[96];
        c_type_name(cd->params[p].type_ref, pct);
        c_safe_ident(cd->params[p].name, pn);
        if (cd->params[p].mode == MODE_READ) { fprintf(o, ", const %s *%s", pct, pn); }
        else if (cd->params[p].mode == MODE_INOUT) { fprintf(o, ", %s *%s", pct, pn); }
        else { fprintf(o, ", %s %s", pct, pn); }
    }
    fprintf(o, ") {\n    (void)_raw_ctx;\n");
    if (cd->capture_count > 0u) {
        fprintf(o, "    RainClosCtx_%u *_ctx = (RainClosCtx_%u *)_raw_ctx;\n    (void)_ctx;\n",
                id, id);
    }
}

static bool type_has_float_leaf(const Program *prog, const TypeRef *ty, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (strcmp(ty->name, "Float64") == 0 || strcmp(ty->name, "f32") == 0) { return true; }
    if (is_array_type(ty)) { return type_has_float_leaf(prog, ty->arg0, depth + 1u); }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL && sd->kind == SK_EXTERN) {
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            if (type_has_float_leaf(prog, sd->fields[f].type_ref, depth + 1u)) { return true; }
        }
    }
    return false;
}

static void emit_canon_lval(FILE *o, const Program *prog, const TypeRef *ty,
                            const char *lval, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (strcmp(ty->name, "Float64") == 0) {
        fprintf(o, "    %s = rain_float_canon(%s);\n", lval, lval);
        return;
    }
    if (strcmp(ty->name, "f32") == 0) {
        fprintf(o, "    %s = rain_f32_canon(%s);\n", lval, lval);
        return;
    }
    if (is_array_type(ty) && type_has_float_leaf(prog, ty->arg0, depth + 1u)) {
        uint32_t n = array_type_len(ty);
        char sub[256];
        fprintf(o, "    for (uint32_t _ci_%u = 0u; _ci_%u < %uu; _ci_%u++) {\n",
                depth, depth, n, depth);
        snprintf(sub, sizeof(sub), "(%s).data[_ci_%u]", lval, depth);
        emit_canon_lval(o, prog, ty->arg0, sub, depth + 1u);
        fprintf(o, "    }\n");
        return;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL && sd->kind == SK_EXTERN) {
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            if (!type_has_float_leaf(prog, sd->fields[f].type_ref, depth + 1u)) { continue; }
            char fn[96], sub[256];
            c_safe_ident(sd->fields[f].name, fn);
            snprintf(sub, sizeof(sub), "(%s).%s", lval, fn);
            emit_canon_lval(o, prog, sd->fields[f].type_ref, sub, depth + 1u);
        }
    }
}

static void emit_c_tramp_param_prep(FILE *o, const Program *prog, const FnTypeSig *sig) {
    for (uint32_t p = 0u; p < sig->param_count; p++) {
        ParamMode m = sig->param_modes[p];
        const TypeRef *pty = sig->param_types[p];
        bool has_flt = type_has_float_leaf(prog, pty, 0u);
        if (m == MODE_READ || m == MODE_INOUT) {
            fprintf(o, "    if (_a%u == NULL) rain_trap(93LL);\n", p);
        }
        if (!has_flt) { continue; }
        char lval[32];
        if (m == MODE_TAKE) {
            snprintf(lval, sizeof(lval), "_a%u", p);
            emit_canon_lval(o, prog, pty, lval, 0u);
        } else if (m == MODE_INOUT) {
            snprintf(lval, sizeof(lval), "(*_a%u)", p);
            emit_canon_lval(o, prog, pty, lval, 0u);
        } else if (m == MODE_READ) {
            char pct[128];
            c_type_name(pty, pct);
            fprintf(o, "    %s _ca%u = *_a%u;\n", pct, p, p);
            snprintf(lval, sizeof(lval), "_ca%u", p);
            emit_canon_lval(o, prog, pty, lval, 0u);
        }
    }
}

static void emit_c_callback_trampoline(FILE *o, const Program *prog, uint32_t tid,
                                       const FnTypeSig *sig, const char *target_sym,
                                       bool pass_null_ctx) {
    bool is_void = strcmp(sig->ret_type->name, "Unit") == 0;
    char rct[128];
    if (is_void) { strcpy(rct, "void"); }
    else { c_type_name(sig->ret_type, rct); }
    fprintf(o, "static __attribute__((unused)) %s rain_c_tramp_%u(", rct, tid);
    if (sig->param_count == 0u) {
        fprintf(o, "void");
    } else {
        for (uint32_t p = 0u; p < sig->param_count; p++) {
            const char *sep = p == 0u ? "" : ", ";
            char pct[128];
            c_type_name(sig->param_types[p], pct);
            if (sig->param_modes[p] == MODE_READ) { fprintf(o, "%sconst %s *_a%u", sep, pct, p); }
            else if (sig->param_modes[p] == MODE_INOUT) { fprintf(o, "%s%s *_a%u", sep, pct, p); }
            else { fprintf(o, "%s%s _a%u", sep, pct, p); }
        }
    }
    fprintf(o, ") {\n    Rain_ForeignEntryGuard _fg = rain_foreign_enter();\n");
    emit_c_tramp_param_prep(o, prog, sig);
    if (is_void) {
        fprintf(o, "    (void)%s(", target_sym);
    } else {
        fprintf(o, "    %s _ret = %s(", rct, target_sym);
    }
    if (pass_null_ctx) { fprintf(o, "NULL"); }
    for (uint32_t p = 0u; p < sig->param_count; p++) {
        const char *sep = (pass_null_ctx || p > 0u) ? ", " : "";
        bool rd_flt = sig->param_modes[p] == MODE_READ &&
                      type_has_float_leaf(prog, sig->param_types[p], 0u);
        if (rd_flt) { fprintf(o, "%s&_ca%u", sep, p); }
        else { fprintf(o, "%s_a%u", sep, p); }
    }
    fprintf(o, ");\n");
    for (uint32_t p = 0u; p < sig->param_count; p++) {
        if (sig->param_modes[p] == MODE_INOUT &&
            type_has_float_leaf(prog, sig->param_types[p], 0u)) {
            char lval[32];
            snprintf(lval, sizeof(lval), "(*_a%u)", p);
            emit_canon_lval(o, prog, sig->param_types[p], lval, 0u);
        }
    }
    if (!is_void && type_has_float_leaf(prog, sig->ret_type, 0u)) {
        emit_canon_lval(o, prog, sig->ret_type, "_ret", 0u);
    }
    fprintf(o, "    rain_foreign_exit(&_fg);\n");
    fprintf(o, is_void ? "    return;\n}\n\n" : "    return _ret;\n}\n\n");
}

static void emit_one_closure_fn(Emitter *em, Expr *e) {
    assert(e->u.closure != NULL);
    ClosureData *cd = e->u.closure;
    emit_closure_helpers_block(em, cd->body, cd->body_count);
    emit_spawn_helpers_in_block(em, cd->body, cd->body_count);
    uint32_t id = ++em->closure_seq;
    cd->emit_id = id;
    FILE *o = em->out;
    emit_line_directive(em, e->line);
    emit_closure_ctx_and_sig(o, cd, id);
    const FnDef *saved_fn = em->cur_fn;
    uint32_t saved_mg = em->managed_count;
    uint32_t saved_loc = em->local_count;
    uint32_t saved_wl = em->when_lock_count;
    uint32_t saved_ld = em->loop_depth;
    FnDef synth;
    memset(&synth, 0, sizeof(synth));
    synth.ret_type = cd->resolved_ret;
    synth.effects = cd->used_effects;
    em->cur_fn = &synth;
    em->managed_count = 0u;
    em->local_count = 0u;
    em->when_lock_count = 0u;
    em->loop_depth = 0u;
    for (uint32_t i = 0u; i < cd->capture_count; i++) {
        char cid[96];
        snprintf(cid, sizeof(cid), "_ctx->c_%u", i);
        push_local_slot(em, cd->captures[i].name, cid, true);
    }
    for (uint32_t p = 0u; p < cd->param_count; p++) {
        char pn[96];
        ParamMode m = cd->params[p].mode;
        c_safe_ident(cd->params[p].name, pn);
        push_local_slot(em, cd->params[p].name, pn, m == MODE_READ || m == MODE_INOUT);
        fprintf(o, "    (void)%s;\n", pn);
        if (m == MODE_TAKE) { push_drop_managed(em, pn, cd->params[p].type_ref); }
    }
    emit_block(em, cd->body, cd->body_count);
    if (block_ended_jump(cd->body, cd->body_count)) { em->managed_count = 0u; }
    else { pop_managed_to(em, 0u); }
    if (strcmp(cd->resolved_ret->name, "Unit") == 0) { fprintf(o, "    return 0;\n"); }
    fprintf(o, "}\n\n");
    em->cur_fn = saved_fn;
    em->managed_count = saved_mg;
    em->local_count = saved_loc;
    em->when_lock_count = saved_wl;
    em->loop_depth = saved_ld;
    if (cd->is_extern_c && e->resolved_type != NULL && e->resolved_type->fn_sig != NULL) {
        uint32_t tid = ++em->closure_seq;
        cd->c_tramp_id = tid;
        char csym[64];
        snprintf(csym, sizeof(csym), "rain_clos_%u", id);
        emit_c_callback_trampoline(o, em->prog, tid, e->resolved_type->fn_sig, csym, true);
    }
}

static void emit_one_fn_ref_wrap(Emitter *em, Expr *e) {
    assert(e->resolved_type != NULL);
    assert(e->resolved_type->fn_sig != NULL);
    const FnTypeSig *sig = e->resolved_type->fn_sig;
    char sym[160];
    c_fn_symbol(em->prog, e->u.fn_ref.mod_name, e->u.fn_ref.fn_name, sym);
    if (e->u.fn_ref.is_extern_c) {
        uint32_t tid = ++em->closure_seq;
        e->u.fn_ref.c_tramp_id = tid;
        emit_c_callback_trampoline(em->out, em->prog, tid, sig, sym, false);
        return;
    }
    uint32_t id = ++em->closure_seq;
    e->u.fn_ref.emit_id = id;
    char rct[128];
    c_type_name(sig->ret_type, rct);
    FILE *o = em->out;
    fprintf(o, "static inline %s rain_fnwrap_%u(void *_raw_ctx", rct, id);
    for (uint32_t p = 0u; p < sig->param_count; p++) {
        char pct[128];
        c_type_name(sig->param_types[p], pct);
        if (sig->param_modes[p] == MODE_READ) { fprintf(o, ", const %s *_a%u", pct, p); }
        else if (sig->param_modes[p] == MODE_INOUT) { fprintf(o, ", %s *_a%u", pct, p); }
        else { fprintf(o, ", %s _a%u", pct, p); }
    }
    fprintf(o, ") {\n    (void)_raw_ctx;\n    return %s(", sym);
    for (uint32_t p = 0u; p < sig->param_count; p++) {
        fprintf(o, "%s_a%u", p == 0u ? "" : ", ", p);
    }
    fprintf(o, ");\n}\n\n");
}

static void register_closure_spec(Emitter *em, const Expr *call) {
    if (call->u.call.is_closure_call || em->closure_spec_count == RAIN_CLOSURE_SPEC_MAX) {
        return;
    }
    assert(call->u.call.arg_count <= RAIN_ARG_COUNT_MAX);
    uint64_t arguments = 0u;
    for (uint32_t i = 0u; i < call->u.call.arg_count; i++) {
        ExprKind kind = call->u.call.args[i].expr->kind;
        if (kind == EX_CLOSURE || kind == EX_FN_REF) { arguments |= UINT64_C(1) << i; }
    }
    if (arguments == 0u || find_closure_spec(em, call) != NULL) { return; }
    const FnDef *fn = find_fn_def(em->prog, call->u.call.callee_mod, call->u.call.callee);
    if (fn == NULL || fn->is_extern || fn->is_derived ||
        fn->param_count != call->u.call.arg_count) { return; }
    if (fn->gen_base[0] == '\0' && strcmp(fn->origin_module, em->prog->module_name) != 0) {
        return;
    }
    for (uint32_t i = 0u; i < fn->param_count; i++) {
        const ParamDef *param = &fn->params[i];
        if (param->mode == MODE_INOUT || !type_is_fn(param->type_ref) ||
            type_is_extern_c_fn(param->type_ref) ||
            (i < 64u && (fn->param_escape_mask & (UINT64_C(1) << i)) != 0u)) {
            arguments &= ~(UINT64_C(1) << i);
        }
    }
    if (arguments == 0u) { return; }
    uint32_t id = em->closure_spec_count++;
    ClosureSpec *spec = &em->closure_specs[id];
    *spec = (ClosureSpec){.callee = fn, .call = call, .arguments = arguments, .id = id};
    fprintf(em->out, "static inline ");
    emit_fn_sig(em->out, em->prog, fn, spec);
    fprintf(em->out, ";\n\n");
}

static void emit_closure_helpers_expr(Emitter *em, Expr *e) {
    if (e == NULL) { return; }
    if (e->kind == EX_CLOSURE) { emit_one_closure_fn(em, e); return; }
    if (e->kind == EX_FN_REF) { emit_one_fn_ref_wrap(em, e); return; }
    if (e->kind == EX_FIELD) { emit_closure_helpers_expr(em, e->u.field.base); }
    else if (e->kind == EX_INDEX) {
        emit_closure_helpers_expr(em, e->u.index_expr.base);
        emit_closure_helpers_expr(em, e->u.index_expr.index);
    } else if (e->kind == EX_SUBSLICE) {
        emit_closure_helpers_expr(em, e->u.subslice.base);
        emit_closure_helpers_expr(em, e->u.subslice.start);
        emit_closure_helpers_expr(em, e->u.subslice.end);
    } else if (e->kind == EX_UNARY) { emit_closure_helpers_expr(em, e->u.unary.operand); }
    else if (e->kind == EX_BINARY) {
        emit_closure_helpers_expr(em, e->u.binary.lhs);
        emit_closure_helpers_expr(em, e->u.binary.rhs);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        emit_closure_helpers_expr(em, e->u.wrap.inner);
    } else if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            emit_closure_helpers_expr(em, e->u.call.args[i].expr);
        }
        register_closure_spec(em, e);
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            emit_closure_helpers_expr(em, e->u.slit.inits[i].value);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            emit_closure_helpers_expr(em, e->u.elit.args[i]);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            emit_closure_helpers_expr(em, e->u.array_lit.elems[i]);
        }
    } else if (e->kind == EX_ARRAY_REPEAT) {
        emit_closure_helpers_expr(em, e->u.array_repeat.value);
        emit_closure_helpers_expr(em, e->u.array_repeat.count_expr);
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            emit_closure_helpers_block(em, e->u.when_ex.arms[a].body,
                                       e->u.when_ex.arms[a].body_count);
        }
    } else if (e->kind == EX_ISOLATE) {
        emit_closure_helpers_block(em, e->u.isolate_ex.body, e->u.isolate_ex.body_count);
    } else if ((e->kind == EX_IF || e->kind == EX_MATCH) && e->u.branch_stmt != NULL) {
        Stmt *bs = e->u.branch_stmt;
        emit_closure_helpers_block(em, &bs, 1u);
    }
}

static void emit_closure_helpers_block(Emitter *em, Stmt *const *stmts, uint32_t count) {
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        if (st->is_dead) { break; }
        if (st->kind == ST_LET) { emit_closure_helpers_expr(em, st->u.let_st.init); }
        else if (st->kind == ST_UNPACK) { emit_closure_helpers_expr(em, st->u.unpack_st.init); }
        else if (st->kind == ST_ASSIGN) {
            emit_closure_helpers_expr(em, st->u.assign_st.lhs);
            emit_closure_helpers_expr(em, st->u.assign_st.value);
        } else if (st->kind == ST_DISCARD) {
            emit_closure_helpers_expr(em, st->u.discard_st.value);
        } else if (st->kind == ST_RETURN) { emit_closure_helpers_expr(em, st->u.ret_st.value); }
        else if (st->kind == ST_YIELD) { emit_closure_helpers_expr(em, st->u.yield_st.value); }
        else if (st->kind == ST_CALL) { emit_closure_helpers_expr(em, st->u.call_st.call_expr); }
        else if (st->kind == ST_IF) {
            emit_closure_helpers_expr(em, st->u.if_st.cond);
            emit_closure_helpers_block(em, st->u.if_st.then_stmts, st->u.if_st.then_count);
            emit_closure_helpers_block(em, st->u.if_st.else_stmts, st->u.if_st.else_count);
        } else if (st->kind == ST_WHILE) {
            emit_closure_helpers_expr(em, st->u.while_st.cond);
            emit_closure_helpers_block(em, st->u.while_st.body, st->u.while_st.body_count);
        } else if (st->kind == ST_FOR_RANGE) {
            emit_closure_helpers_expr(em, st->u.for_range_st.start);
            emit_closure_helpers_expr(em, st->u.for_range_st.end);
            emit_closure_helpers_block(em, st->u.for_range_st.body, st->u.for_range_st.body_count);
        } else if (st->kind == ST_FOR_EACH) {
            emit_closure_helpers_expr(em, st->u.for_each_st.iter);
            emit_closure_helpers_block(em, st->u.for_each_st.body, st->u.for_each_st.body_count);
        } else if (st->kind == ST_MATCH) {
            emit_closure_helpers_expr(em, st->u.match_st.scrutinee);
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                emit_closure_helpers_block(em, st->u.match_st.arms[a].body,
                                           st->u.match_st.arms[a].body_count);
            }
        } else if (st->kind == ST_WITH) {
            emit_closure_helpers_expr(em, st->u.with_st.init);
            emit_closure_helpers_block(em, st->u.with_st.body, st->u.with_st.body_count);
        } else if (st->kind == ST_WITH_COWN) {
            emit_closure_helpers_expr(em, st->u.with_cown_st.init);
            emit_closure_helpers_block(em, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
        } else if (st->kind == ST_WHEN) {
            for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
                emit_closure_helpers_block(em, st->u.when_st.arms[a].body,
                                           st->u.when_st.arms[a].body_count);
            }
        } else if (st->kind == ST_HANDLE) {
            emit_closure_helpers_block(em, st->u.handle_st.body, st->u.handle_st.body_count);
        } else if (st->kind == ST_SCOPE) {
            emit_closure_helpers_block(em, st->u.scope_st.body, st->u.scope_st.body_count);
        } else if (st->kind == ST_SPAWN) {
            emit_closure_helpers_block(em, st->u.spawn_st->body, st->u.spawn_st->body_count);
        }
    }
}

static void emit_all_closure_helpers(Emitter *em, const Program *prog, EmitMode mode) {
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (!fn->is_extern && fn->type_param_count == 0u && !fn->is_derived) {
            const char *saved = em->src_path;
            if (fn->debug_path != NULL) { em->src_path = fn->debug_path; }
            emit_closure_helpers_block(em, fn->body, fn->body_count);
            em->src_path = saved;
        }
    }
    if (mode == EMIT_TEST) {
        for (uint32_t t = 0u; t < prog->test_count; t++) {
            emit_closure_helpers_block(em, prog->tests[t].body, prog->tests[t].body_count);
        }
    }
}

static void emit_specialized_param(Emitter *em, const ParamDef *param,
                                   const char *name, uint32_t index) {
    const Expr *target = em->closure_spec->call->u.call.args[index].expr;
    const char *helper = target->kind == EX_CLOSURE ? "rain_clos_" : "rain_fnwrap_";
    uint32_t id = target->kind == EX_CLOSURE ? target->u.closure->emit_id :
                                               target->u.fn_ref.emit_id;
    char ct[128];
    c_type_name(param->type_ref, ct);
    bool read = param->mode == MODE_READ;
    fprintf(em->out, "    %s%s %s%s = %s(%s){ .fn = %s%u, .ctx = rk_closure_env_%u };\n",
            read ? "const " : "", ct, read ? "*" : "", name, read ? "&" : "",
            ct, helper, id, index);
}

static void emit_user_fn_def(Emitter *em, const FnDef *fn, EmitMode mode) {
    assert(em != NULL);
    assert(fn != NULL);
    FILE *o = em->out;
    em->cur_fn = fn;
    em->managed_count = 0u;
    assert(em->local_count == 0u);
    bool exported = mode != EMIT_LIB && fn->is_pub && fn->gen_base[0] == '\0' &&
                    strcmp(fn->name, "main") != 0;
    if (!fn->is_derived) { emit_line_directive(em, fn->line); }
    const ClosureSpec *spec = em->closure_spec;
    fprintf(o, "%s", spec != NULL ? "static inline " : exported ? "" : "static ");
    emit_fn_sig(o, em->prog, fn, spec);
    fprintf(o, " {\n");
    if (fn->is_derived) {
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            char pn[96];
            c_safe_ident(fn->params[p].name, pn);
            fprintf(o, "    (void)%s;\n", pn);
        }
        emit_derived_impl_fn(em, fn);
        return;
    }
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        char pn[96];
        ParamMode mode = fn->params[p].mode;
        bind_local(em, fn->params[p].name, mode == MODE_READ || mode == MODE_INOUT, pn);
        if (closure_spec_has(spec, p)) { emit_specialized_param(em, &fn->params[p], pn, p); }
        fprintf(o, "    (void)%s;\n", pn);
        if (fn->params[p].mode == MODE_TAKE) {
            push_drop_managed(em, pn, fn->params[p].type_ref);
        }
    }
    emit_block(em, fn->body, fn->body_count);
    if (block_ended_jump(fn->body, fn->body_count)) { em->managed_count = 0u; }
    else { pop_managed_to(em, 0u); }
    assert(em->managed_count == 0u);
    em->local_count = 0u;
    if (strcmp(fn->ret_type->name, "Unit") == 0) {
        fprintf(o, "    return 0;\n");
    }
    fprintf(o, "}\n\n");
}

static void emit_specializations(Emitter *em, EmitMode mode) {
    const char *src_path = em->src_path;
    for (uint32_t i = 0u; i < em->closure_spec_count; i++) {
        const ClosureSpec *spec = &em->closure_specs[i];
        const FnDef *fn = spec->callee;
        em->src_path = fn->debug_path != NULL ? fn->debug_path : src_path;
        em->closure_spec = spec;
        emit_user_fn_def(em, fn, mode);
    }
    em->src_path = src_path;
    em->closure_spec = NULL;
}

static void emit_prototypes(FILE *o, const Program *prog, EmitMode mode) {
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (fn->type_param_count > 0u) { continue; }
        bool is_imported = fn->is_extern && fn->origin_module[0] != '\0' &&
                           strcmp(fn->origin_module, prog->module_name) != 0;
        if (is_imported) {
            fprintf(o, "extern ");
            emit_fn_sig(o, prog, fn, NULL);
            fprintf(o, ";\n");
        } else if (is_c_ffi_fn(prog, fn)) {
            fprintf(o, "extern ");
            emit_ffi_sig(o, fn);
            fprintf(o, ";\n");
        } else if (!fn->is_extern) {
            bool exported = mode != EMIT_LIB && fn->is_pub && fn->gen_base[0] == '\0' &&
                            strcmp(fn->name, "main") != 0;
            fprintf(o, "%s", exported ? "" : "static ");
            emit_fn_sig(o, prog, fn, NULL);
            fprintf(o, ";\n");
        }
    }
    fprintf(o, "\n");
}

static bool is_extern_ptr_type(const TypeRef *ty) {
    return ty != NULL && strcmp(ty->name, "ExternPtr") == 0 && ty->arg0 != NULL;
}

static void emit_export_tag_fwds(Emitter *em, const Program *prog) {
    if (prog->struct_count == 0u) { return; }
    bool *emitted = (bool *)arena_alloc(em->arena, sizeof(bool) * (size_t)prog->struct_count);
    memset(emitted, 0, sizeof(bool) * (size_t)prog->struct_count);
    bool any = false;
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (!fn->is_export || fn->is_extern || fn->gen_base[0] != '\0') { continue; }
        for (uint32_t p = 0u; p <= fn->param_count; p++) {
            const TypeRef *ty = (p == fn->param_count) ? fn->ret_type : fn->params[p].type_ref;
            if (!is_extern_ptr_type(ty)) { continue; }
            for (uint32_t s = 0u; s < prog->struct_count; s++) {
                if (!emitted[s] && strcmp(prog->structs[s].name, ty->arg0->name) == 0) {
                    emitted[s] = true;
                    fprintf(em->out, "typedef struct %s %s;\n",
                            prog->structs[s].name, prog->structs[s].name);
                    any = true;
                }
            }
        }
    }
    if (any) { fprintf(em->out, "\n"); }
}

static void emit_export_c_sig(FILE *o, const FnDef *fn) {
    assert(fn != NULL);
    if (strcmp(fn->ret_type->name, "Unit") == 0) {
        fprintf(o, "void %s(", fn->name);
    } else if (is_extern_ptr_type(fn->ret_type)) {
        fprintf(o, "%s *%s(", fn->ret_type->arg0->name, fn->name);
    } else {
        char rct[128];
        c_type_name(fn->ret_type, rct);
        fprintf(o, "%s %s(", rct, fn->name);
    }
    if (fn->param_count == 0u) {
        fprintf(o, "void");
    } else {
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            const ParamDef *pd = &fn->params[p];
            const char *sep = (p == 0u) ? "" : ", ";
            char pn[96];
            c_safe_ident(pd->name, pn);
            if (pd->mode == MODE_TAKE && strcmp(pd->type_ref->name, "Slice") == 0) {
                fprintf(o, "%sconst uint8_t *%s_ptr, uint32_t %s_len", sep, pn, pn);
                continue;
            }
            if (is_extern_ptr_type(pd->type_ref)) {
                const char *tag = pd->type_ref->arg0->name;
                const char *qual = pd->mode == MODE_READ ? " *const *"
                                 : (pd->mode == MODE_INOUT ? " **" : " *");
                fprintf(o, "%s%s%s%s", sep, tag, qual, pn);
                continue;
            }
            char pct[128];
            c_type_name(pd->type_ref, pct);
            if (pd->mode == MODE_READ) { fprintf(o, "%sconst %s *%s", sep, pct, pn); }
            else if (pd->mode == MODE_INOUT) { fprintf(o, "%s%s *%s", sep, pct, pn); }
            else { fprintf(o, "%s%s %s", sep, pct, pn); }
        }
    }
    fprintf(o, ")");
}

static void emit_export_param_prep(FILE *o, const Program *prog, const FnDef *fn) {
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        const ParamDef *pd = &fn->params[p];
        char pn[96];
        c_safe_ident(pd->name, pn);
        const TypeRef *pty = pd->type_ref;
        if (pd->mode == MODE_TAKE && strcmp(pty->name, "Slice") == 0) {
            fprintf(o, "    if (%s_len > 2147483647u) rain_trap(92LL);\n", pn);
            fprintf(o, "    if (%s_len > 0u && %s_ptr == NULL) rain_trap(93LL);\n", pn, pn);
            fprintf(o, "    Rain_Slice _sl_%u = { %s_len == 0u ? (const uint8_t *)\"\" : %s_ptr,"
                       " %s_len };\n", p, pn, pn, pn);
            continue;
        }
        if (pd->mode == MODE_READ || pd->mode == MODE_INOUT) {
            fprintf(o, "    if (%s == NULL) rain_trap(93LL);\n", pn);
        }
        if (is_extern_ptr_type(pty) && (pd->mode == MODE_READ || pd->mode == MODE_INOUT)) {
            fprintf(o, "    %sRain_ExternPtr _ep_%u = (Rain_ExternPtr)(*%s);\n",
                    pd->mode == MODE_READ ? "const " : "", p, pn);
            continue;
        }
        if (!type_has_float_leaf(prog, pty, 0u)) { continue; }
        char lval[128];
        if (pd->mode == MODE_TAKE) {
            snprintf(lval, sizeof(lval), "%s", pn);
            emit_canon_lval(o, prog, pty, lval, 0u);
        } else if (pd->mode == MODE_INOUT) {
            snprintf(lval, sizeof(lval), "(*%s)", pn);
            emit_canon_lval(o, prog, pty, lval, 0u);
        } else if (pd->mode == MODE_READ) {
            char pct[128];
            c_type_name(pty, pct);
            fprintf(o, "    %s _ca_%u = *%s;\n", pct, p, pn);
            snprintf(lval, sizeof(lval), "_ca_%u", p);
            emit_canon_lval(o, prog, pty, lval, 0u);
        }
    }
}

static void emit_one_c_export_wrapper(Emitter *em, const Program *prog, const FnDef *fn) {
    FILE *o = em->out;
    bool is_void = strcmp(fn->ret_type->name, "Unit") == 0;
    char rct[128], tsym[160];
    if (is_void) { strcpy(rct, "void"); }
    else { c_type_name(fn->ret_type, rct); }
    c_fn_symbol(prog, fn->origin_module, fn->name, tsym);
    emit_line_directive(em, fn->line);
    fprintf(o, "__attribute__((visibility(\"default\"))) ");
    emit_export_c_sig(o, fn);
    fprintf(o, " {\n    Rain_ForeignEntryGuard _fg = rain_foreign_enter();\n");
    emit_export_param_prep(o, prog, fn);
    fprintf(o, is_void ? "    (void)%s(" : "    %s _ret = %s(", is_void ? tsym : rct, tsym);
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        const ParamDef *pd = &fn->params[p];
        const char *sep = p == 0u ? "" : ", ";
        char pn[96];
        c_safe_ident(pd->name, pn);
        if (pd->mode == MODE_TAKE && strcmp(pd->type_ref->name, "Slice") == 0) {
            fprintf(o, "%s_sl_%u", sep, p);
        } else if (is_extern_ptr_type(pd->type_ref)) {
            if (pd->mode == MODE_TAKE) { fprintf(o, "%s(Rain_ExternPtr)%s", sep, pn); }
            else { fprintf(o, "%s&_ep_%u", sep, p); }
        } else if (pd->mode == MODE_READ && type_has_float_leaf(prog, pd->type_ref, 0u)) {
            fprintf(o, "%s&_ca_%u", sep, p);
        } else {
            fprintf(o, "%s%s", sep, pn);
        }
    }
    fprintf(o, ");\n");
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        const ParamDef *pd = &fn->params[p];
        if (pd->mode != MODE_INOUT) { continue; }
        char pn[96];
        c_safe_ident(pd->name, pn);
        if (is_extern_ptr_type(pd->type_ref)) {
            fprintf(o, "    *%s = (%s *)_ep_%u;\n", pn, pd->type_ref->arg0->name, p);
        } else if (type_has_float_leaf(prog, pd->type_ref, 0u)) {
            char lval[128];
            snprintf(lval, sizeof(lval), "(*%s)", pn);
            emit_canon_lval(o, prog, pd->type_ref, lval, 0u);
        }
    }
    if (!is_void && type_has_float_leaf(prog, fn->ret_type, 0u)) {
        emit_canon_lval(o, prog, fn->ret_type, "_ret", 0u);
    }
    fprintf(o, "    rain_foreign_exit(&_fg);\n");
    if (is_void) { fprintf(o, "    return;\n}\n\n"); }
    else if (is_extern_ptr_type(fn->ret_type)) {
        fprintf(o, "    return (%s *)_ret;\n}\n\n", fn->ret_type->arg0->name);
    } else {
        fprintf(o, "    return _ret;\n}\n\n");
    }
}

static void emit_lib_exports(Emitter *em, const Program *prog, DiagList *dl) {
    emit_export_tag_fwds(em, prog);
    uint32_t count = 0u;
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (fn->is_export && !fn->is_extern && fn->gen_base[0] == '\0') {
            emit_one_c_export_wrapper(em, prog, fn);
            count += 1u;
        }
    }
    if (count == 0u) {
        diag_add(dl, "R502", 1u, 1u, "library target declares no 'export fn' entrypoints",
                 "mark at least one C-ABI function with 'export fn'");
    }
}

bool emit_c17(RainArena *arena, const Program *prog, const char *out_path, EmitMode mode,
              const char *src_path, bool emit_lines, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(out_path != NULL);
    assert(dl != NULL);
    FILE *o = fopen(out_path, "wb");
    if (o == NULL) {
        diag_add(dl, "R901", 1u, 1u, "cannot open output C file", "check output path");
        return false;
    }
    MapSetTable mst;
    memset(&mst, 0, sizeof(mst));
    emit_runtime_preamble(arena, o, prog, &mst, dl);
    if (dl->count > 0u) {
        fclose(o);
        return false;
    }
    emit_prototypes(o, prog, mode);
    emit_all_array_trait_ops(o, prog, &mst);
    emit_bytes_constants(o, prog);
    emit_array_constants(o, prog);
    emit_all_map_set_ops(o, prog, &mst);
    emit_all_json_derive_ops(arena, o, prog);
    Emitter em;
    memset(&em, 0, sizeof(em));
    em.arena = arena;
    em.prog = prog;
    em.dl = dl;
    em.out = o;
    em.src_path = src_path;
    em.emit_lines = emit_lines;
    emit_all_cleanup_trampolines(&em, prog, mode);
    emit_all_closure_helpers(&em, prog, mode);
    emit_all_spawn_helpers(&em, prog, mode);
    emit_specializations(&em, mode);
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_extern && prog->fns[i].type_param_count == 0u) {
            const FnDef *fn = &prog->fns[i];
            em.src_path = fn->debug_path != NULL ? fn->debug_path : src_path;
            emit_user_fn_def(&em, fn, mode);
            em.src_path = src_path;
        }
    }
    if (mode == EMIT_LIB) {
        emit_lib_exports(&em, prog, dl);
    } else if (mode == EMIT_TEST) {
        emit_test_runner(&em, prog);
    } else if (mode == EMIT_BIN) {
        const FnDef *mfn = find_fn_def(prog, "", "main");
        if (mfn != NULL) {
            emit_line_directive(&em, mfn->line);
            if (strcmp(mfn->ret_type->name, "Int") == 0) {
                fprintf(o, "int main(int argc, char **argv) { g_rain_argc = argc; "
                           "g_rain_argv = argv; return (int)rain_main(); }\n");
            } else {
                fprintf(o, "int main(int argc, char **argv) { g_rain_argc = argc; "
                           "g_rain_argv = argv; (void)rain_main(); return 0; }\n");
            }
        }
    }
    fclose(o);
    return dl->count == 0u;
}
