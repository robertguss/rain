#include "rainc.h"
#include <stdio.h>
#include <string.h>

static void jstr(const char *s) {
    assert(s != NULL);
    putchar('"');
    for (const char *p = s; *p != '\0'; p++) {
        uint8_t ch = (uint8_t)*p;
        if (ch == '"' || ch == '\\') {
            putchar('\\');
            putchar((char)ch);
        } else if (ch == '\n') {
            fputs("\\n", stdout);
        } else if (ch == '\r') {
            fputs("\\r", stdout);
        } else if (ch == '\t') {
            fputs("\\t", stdout);
        } else if (ch < 0x20u) {
            printf("\\u00%02x", (unsigned)ch);
        } else {
            putchar((char)ch);
        }
    }
    putchar('"');
}

static void append_str(char *buf, size_t cap, const char *s) {
    size_t cur = strlen(buf);
    if (cur + 1u >= cap) { return; }
    snprintf(buf + cur, cap - cur, "%s", s);
}

static void fmt_type_str(const TypeRef *ty, char *buf, size_t cap, uint32_t d) {
    if (ty == NULL || d > 16u) {
        append_str(buf, cap, "?");
        return;
    }
    if (ty->fn_sig != NULL) {
        append_str(buf, cap, "fn(");
        for (uint32_t i = 0u; i < ty->fn_sig->param_count; i++) {
            if (i > 0u) { append_str(buf, cap, ", "); }
            if (ty->fn_sig->param_modes[i] == MODE_READ) { append_str(buf, cap, "read "); }
            else if (ty->fn_sig->param_modes[i] == MODE_INOUT) { append_str(buf, cap, "inout "); }
            fmt_type_str(ty->fn_sig->param_types[i], buf, cap, d + 1u);
        }
        append_str(buf, cap, ") -> ");
        fmt_type_str(ty->fn_sig->ret_type, buf, cap, d + 1u);
        if ((ty->fn_sig->effects & EFF_PANIC) != 0u) { append_str(buf, cap, " with Panic"); }
        return;
    }
    append_str(buf, cap, ty->name);
    uint32_t ac = type_arg_count(ty);
    if (ac > 0u) {
        append_str(buf, cap, "(");
        for (uint32_t i = 0u; i < ac; i++) {
            if (i > 0u) { append_str(buf, cap, ", "); }
            fmt_type_str(type_arg_at(ty, i), buf, cap, d + 1u);
        }
        append_str(buf, cap, ")");
    }
}

static void print_effects_array(uint32_t effs) {
    static const struct { uint32_t bit; const char *name; } map[] = {
        {EFF_NET, "Net"}, {EFF_ALLOC, "Alloc"}, {EFF_PANIC, "Panic"},
        {EFF_FILES, "Files"}, {EFF_CLOCK, "Clock"}, {EFF_ENV, "Env"},
        {EFF_STDIO, "Stdio"}, {EFF_FFI, "Ffi"}, {EFF_ENTROPY, "Entropy"},
        {EFF_PROCESS, "Process"}
    };
    putchar('[');
    bool first = true;
    for (size_t i = 0u; i < sizeof(map) / sizeof(map[0]); i++) {
        if ((effs & map[i].bit) != 0u) {
            if (!first) { putchar(','); }
            jstr(map[i].name);
            first = false;
        }
    }
    putchar(']');
}

static void fmt_fn_sig(const FnDef *fn, char *buf, size_t cap) {
    buf[0] = '\0';
    if (fn->is_pub) { append_str(buf, cap, "pub "); }
    append_str(buf, cap, "fn ");
    append_str(buf, cap, fn->name);
    append_str(buf, cap, "(");
    for (uint32_t i = 0u; i < fn->param_count; i++) {
        if (i > 0u) { append_str(buf, cap, ", "); }
        append_str(buf, cap, fn->params[i].name);
        append_str(buf, cap, ": ");
        if (fn->params[i].mode == MODE_READ) { append_str(buf, cap, "read "); }
        else if (fn->params[i].mode == MODE_INOUT) { append_str(buf, cap, "inout "); }
        fmt_type_str(fn->params[i].type_ref, buf, cap, 0u);
    }
    append_str(buf, cap, ") -> ");
    fmt_type_str(fn->ret_type, buf, cap, 0u);
}

static bool is_local_user_decl(const Program *prog, const char *origin, const char *name) {
    if (strchr(name, '$') != NULL || strncmp(name, "__impl_", 7u) == 0) { return false; }
    return origin[0] == '\0' || strcmp(origin, prog->module_name) == 0;
}

static void print_sym_item(bool *first, const char *name, const char *kind,
                           uint32_t line, const char *sig, uint32_t effs) {
    if (!*first) { putchar(','); }
    *first = false;
    fputs("{\"name\":", stdout);
    jstr(name);
    fputs(",\"kind\":", stdout);
    jstr(kind);
    printf(",\"line\":%u,\"col\":1,\"signature\":", line);
    jstr(sig);
    fputs(",\"effects\":", stdout);
    print_effects_array(effs);
    putchar('}');
}

static void print_symbols(const Program *prog) {
    bool first = true;
    char sig[512];
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        if (!is_local_user_decl(prog, sd->origin_module, sd->name)) { continue; }
        snprintf(sig, sizeof(sig), "%sstruct %s", sd->is_pub ? "pub " : "", sd->name);
        print_sym_item(&first, sd->name, "struct", sd->line, sig, 0u);
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        if (!is_local_user_decl(prog, ed->origin_module, ed->name)) { continue; }
        snprintf(sig, sizeof(sig), "%senum %s", ed->is_pub ? "pub " : "", ed->name);
        print_sym_item(&first, ed->name, "enum", ed->line, sig, 0u);
    }
    for (uint32_t i = 0u; i < prog->trait_count; i++) {
        const TraitDef *td = &prog->traits[i];
        if (!is_local_user_decl(prog, td->origin_module, td->name)) { continue; }
        snprintf(sig, sizeof(sig), "%strait %s", td->is_pub ? "pub " : "", td->name);
        print_sym_item(&first, td->name, "trait", td->line, sig, 0u);
    }
    for (uint32_t i = 0u; i < prog->const_count; i++) {
        const ConstDef *cd = &prog->consts[i];
        if (!is_local_user_decl(prog, cd->origin_module, cd->name)) { continue; }
        snprintf(sig, sizeof(sig), "%sconst %s: ", cd->is_pub ? "pub " : "", cd->name);
        fmt_type_str(cd->type_ref, sig, sizeof(sig), 0u);
        print_sym_item(&first, cd->name, "const", cd->line, sig, 0u);
    }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (fn->is_extern || !is_local_user_decl(prog, fn->origin_module, fn->name)) { continue; }
        fmt_fn_sig(fn, sig, sizeof(sig));
        print_sym_item(&first, fn->name, "function", fn->line, sig, fn->effects);
    }
}

typedef struct {
    const Program *prog;
    bool first;
} RefWalker;

static void emit_ref(RefWalker *rw, const char *name, const char *kind,
                     uint32_t line, uint32_t col, uint32_t def_line) {
    if (!rw->first) { putchar(','); }
    rw->first = false;
    fputs("{\"name\":", stdout);
    jstr(name);
    fputs(",\"kind\":", stdout);
    jstr(kind);
    printf(",\"line\":%u,\"col\":%u,\"def_line\":%u,\"def_col\":1}", line, col, def_line);
}

static bool lookup_local_def(const Program *prog, const char *name,
                             const char **out_kind, uint32_t *out_line) {
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (!fn->is_extern && is_local_user_decl(prog, fn->origin_module, fn->name) &&
            strcmp(fn->name, name) == 0) {
            *out_kind = "function";
            *out_line = fn->line;
            return true;
        }
    }
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        const StructDef *sd = &prog->structs[i];
        if (is_local_user_decl(prog, sd->origin_module, sd->name) &&
            strcmp(sd->name, name) == 0) {
            *out_kind = "struct";
            *out_line = sd->line;
            return true;
        }
    }
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        if (is_local_user_decl(prog, ed->origin_module, ed->name) &&
            strcmp(ed->name, name) == 0) {
            *out_kind = "enum";
            *out_line = ed->line;
            return true;
        }
    }
    for (uint32_t i = 0u; i < prog->const_count; i++) {
        const ConstDef *cd = &prog->consts[i];
        if (is_local_user_decl(prog, cd->origin_module, cd->name) &&
            strcmp(cd->name, name) == 0) {
            *out_kind = "const";
            *out_line = cd->line;
            return true;
        }
    }
    return false;
}

static void walk_stmts_refs(RefWalker *rw, Stmt **stmts, uint32_t cnt, uint32_t d);

static void walk_expr_refs(RefWalker *rw, const Expr *e, uint32_t d) {
    if (e == NULL || d >= RAIN_AST_DEPTH_MAX) { return; }
    const char *k = NULL;
    uint32_t dl = 0u;
    if (e->kind == EX_CALL) {
        if (e->u.call.callee_mod[0] == '\0' &&
            lookup_local_def(rw->prog, e->u.call.callee, &k, &dl)) {
            emit_ref(rw, e->u.call.callee, k, e->line, e->col, dl);
        }
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            walk_expr_refs(rw, e->u.call.args[i].expr, d + 1u);
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        if (lookup_local_def(rw->prog, e->u.slit.struct_name, &k, &dl)) {
            emit_ref(rw, e->u.slit.struct_name, k, e->line, e->col, dl);
        }
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            walk_expr_refs(rw, e->u.slit.inits[i].value, d + 1u);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        if (lookup_local_def(rw->prog, e->u.elit.enum_name, &k, &dl)) {
            emit_ref(rw, e->u.elit.enum_name, k, e->line, e->col, dl);
        }
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            walk_expr_refs(rw, e->u.elit.args[i], d + 1u);
        }
    } else if (e->kind == EX_FN_REF) {
        if (e->u.fn_ref.mod_name[0] == '\0' &&
            lookup_local_def(rw->prog, e->u.fn_ref.fn_name, &k, &dl)) {
            emit_ref(rw, e->u.fn_ref.fn_name, k, e->line, e->col, dl);
        }
    } else if (e->kind == EX_VAR && e->is_const_ref) {
        if (lookup_local_def(rw->prog, e->u.var_name, &k, &dl)) {
            emit_ref(rw, e->u.var_name, k, e->line, e->col, dl);
        }
    } else if (e->kind == EX_BINARY) {
        walk_expr_refs(rw, e->u.binary.lhs, d + 1u);
        walk_expr_refs(rw, e->u.binary.rhs, d + 1u);
    } else if (e->kind == EX_UNARY) {
        walk_expr_refs(rw, e->u.unary.operand, d + 1u);
    } else if (e->kind == EX_FIELD) {
        walk_expr_refs(rw, e->u.field.base, d + 1u);
    } else if (e->kind == EX_INDEX) {
        walk_expr_refs(rw, e->u.index_expr.base, d + 1u);
        walk_expr_refs(rw, e->u.index_expr.index, d + 1u);
    } else if (e->kind == EX_SUBSLICE) {
        walk_expr_refs(rw, e->u.subslice.base, d + 1u);
        walk_expr_refs(rw, e->u.subslice.start, d + 1u);
        walk_expr_refs(rw, e->u.subslice.end, d + 1u);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        walk_expr_refs(rw, e->u.wrap.inner, d + 1u);
    } else if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        walk_stmts_refs(rw, e->u.closure->body, e->u.closure->body_count, d + 1u);
    } else if (e->kind == EX_ISOLATE) {
        walk_stmts_refs(rw, e->u.isolate_ex.body, e->u.isolate_ex.body_count, d + 1u);
    } else if (e->kind == EX_WHEN) {
        for (uint32_t i = 0u; i < e->u.when_ex.arm_count; i++) {
            walk_stmts_refs(rw, e->u.when_ex.arms[i].body, e->u.when_ex.arms[i].body_count, d + 1u);
        }
    }
}

static void walk_stmt_refs_extra(RefWalker *rw, const Stmt *st, uint32_t d) {
    if (st->kind == ST_MATCH) {
        walk_expr_refs(rw, st->u.match_st.scrutinee, d + 1u);
        for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
            walk_stmts_refs(rw, st->u.match_st.arms[i].body,
                            st->u.match_st.arms[i].body_count, d + 1u);
        }
    } else if (st->kind == ST_WITH) {
        walk_expr_refs(rw, st->u.with_st.init, d + 1u);
        walk_stmts_refs(rw, st->u.with_st.body, st->u.with_st.body_count, d + 1u);
    } else if (st->kind == ST_WITH_COWN) {
        walk_expr_refs(rw, st->u.with_cown_st.init, d + 1u);
        walk_stmts_refs(rw, st->u.with_cown_st.body, st->u.with_cown_st.body_count, d + 1u);
    } else if (st->kind == ST_WHEN) {
        for (uint32_t i = 0u; i < st->u.when_st.arm_count; i++) {
            walk_stmts_refs(rw, st->u.when_st.arms[i].body,
                            st->u.when_st.arms[i].body_count, d + 1u);
        }
    } else if (st->kind == ST_SCOPE) {
        for (uint32_t i = 0u; i < st->u.scope_st.spawn_count; i++) {
            walk_stmts_refs(rw, st->u.scope_st.spawns[i].body,
                            st->u.scope_st.spawns[i].body_count, d + 1u);
        }
    } else if (st->kind == ST_HANDLE) {
        walk_stmts_refs(rw, st->u.handle_st.body, st->u.handle_st.body_count, d + 1u);
    } else if (st->kind == ST_FOR_RANGE) {
        walk_expr_refs(rw, st->u.for_range_st.start, d + 1u);
        walk_expr_refs(rw, st->u.for_range_st.end, d + 1u);
        walk_stmts_refs(rw, st->u.for_range_st.body, st->u.for_range_st.body_count, d + 1u);
    } else if (st->kind == ST_FOR_EACH) {
        walk_expr_refs(rw, st->u.for_each_st.iter, d + 1u);
        walk_stmts_refs(rw, st->u.for_each_st.body, st->u.for_each_st.body_count, d + 1u);
    }
}

static void walk_stmts_refs(RefWalker *rw, Stmt **stmts, uint32_t cnt, uint32_t d) {
    if (stmts == NULL || d >= RAIN_AST_DEPTH_MAX) { return; }
    for (uint32_t i = 0u; i < cnt; i++) {
        const Stmt *st = stmts[i];
        if (st == NULL) { continue; }
        if (st->kind == ST_LET) {
            walk_expr_refs(rw, st->u.let_st.init, d + 1u);
        } else if (st->kind == ST_ASSIGN) {
            walk_expr_refs(rw, st->u.assign_st.value, d + 1u);
        } else if (st->kind == ST_RETURN) {
            walk_expr_refs(rw, st->u.ret_st.value, d + 1u);
        } else if (st->kind == ST_YIELD) {
            walk_expr_refs(rw, st->u.yield_st.value, d + 1u);
        } else if (st->kind == ST_CALL) {
            walk_expr_refs(rw, st->u.call_st.call_expr, d + 1u);
        } else if (st->kind == ST_IF) {
            walk_expr_refs(rw, st->u.if_st.cond, d + 1u);
            walk_stmts_refs(rw, st->u.if_st.then_stmts, st->u.if_st.then_count, d + 1u);
            walk_stmts_refs(rw, st->u.if_st.else_stmts, st->u.if_st.else_count, d + 1u);
        } else if (st->kind == ST_WHILE) {
            walk_expr_refs(rw, st->u.while_st.cond, d + 1u);
            walk_stmts_refs(rw, st->u.while_st.body, st->u.while_st.body_count, d + 1u);
        } else {
            walk_stmt_refs_extra(rw, st, d);
        }
    }
}

void inspect_print_json(const Program *prog, const DiagList *dl, const char *path) {
    assert(dl != NULL);
    assert(path != NULL);
    fputs("{\"file\":", stdout);
    jstr(path);
    printf(",\"ok\":%s,\"module\":", dl->count == 0u ? "true" : "false");
    jstr(prog != NULL ? prog->module_name : "");
    fputs(",\"diagnostics\":[", stdout);
    for (uint32_t i = 0u; i < dl->count; i++) {
        const Diag *e = &dl->items[i];
        if (i > 0u) { putchar(','); }
        fputs("{\"code\":", stdout);
        jstr(e->code);
        printf(",\"line\":%u,\"col\":%u,\"message\":", e->line, e->col);
        jstr(e->message);
        fputs(",\"fix_hint\":", stdout);
        jstr(e->fix_hint);
        putchar('}');
    }
    fputs("],\"symbols\":[", stdout);
    if (prog != NULL) { print_symbols(prog); }
    fputs("],\"references\":[", stdout);
    if (prog != NULL) {
        RefWalker rw = { prog, true };
        for (uint32_t i = 0u; i < prog->fn_count; i++) {
            const FnDef *fn = &prog->fns[i];
            if (!fn->is_extern && is_local_user_decl(prog, fn->origin_module, fn->name)) {
                walk_stmts_refs(&rw, fn->body, fn->body_count, 0u);
            }
        }
        for (uint32_t t = 0u; t < prog->test_count; t++) {
            walk_stmts_refs(&rw, prog->tests[t].body, prog->tests[t].body_count, 0u);
        }
    }
    fputs("]}\n", stdout);
}
