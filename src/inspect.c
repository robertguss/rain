#include "rainc.h"
#include <stdio.h>
#include <string.h>

static void print_effects_array(uint32_t effs) {
    putchar('[');
    bool first = true;
    for (const RainEffect *e = RAIN_EFFECTS; e->name != NULL; e++) {
        if ((effs & e->bit) != 0u) {
            if (!first) { putchar(','); }
            json_print_string(e->name);
            first = false;
        }
    }
    putchar(']');
}

typedef struct {
    const Program *prog;
    const Token *tokens;
    uint32_t count;
    bool first;
    bool in_const;
} RefWalker;

static uint32_t token_index(const RefWalker *rw, uint32_t line, uint32_t col) {
    uint32_t lo = 0u, hi = rw->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2u;
        const Token *t = &rw->tokens[mid];
        if (t->line < line || (t->line == line && t->col < col)) { lo = mid + 1u; }
        else { hi = mid; }
    }
    return lo;
}

static bool token_named(const Token *t, const char *name) {
    return t->length == strlen(name) && memcmp(t->start, name, t->length) == 0;
}

static uint32_t declaration(const RefWalker *rw, TokKind kw, const char *name, uint32_t line) {
    const FnDef *fn = kw == TK_FN ? find_fn_def(rw->prog, NULL, name) : NULL;
    for (uint32_t i = token_index(rw, line, 1u); i < rw->count; i++) {
        if (rw->tokens[i].line != line) { break; }
        if (fn != NULL && (i == 0u || rw->tokens[i - 1u].start != fn->src_start)) { continue; }
        if (i != 0u && rw->tokens[i - 1u].kind == kw && token_named(&rw->tokens[i], name)) {
            return i;
        }
    }
    return rw->count;
}

typedef struct {
    const StructDef *sd;
    const EnumDef *ed;
    const FnDef *fn;
} SymMeta;

static void print_type_ref_chars(const TypeRef *ty, uint32_t depth) {
    assert(ty != NULL);
    if (depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (ty->fn_sig != NULL) {
        const FnTypeSig *sig = ty->fn_sig;
        fputs("fn(", stdout);
        for (uint32_t k = 0u; k < sig->param_count; k++) {
            if (k > 0u) { fputs(", ", stdout); }
            if (sig->param_modes[k] == MODE_READ) { fputs("read ", stdout); }
            else if (sig->param_modes[k] == MODE_INOUT) { fputs("inout ", stdout); }
            print_type_ref_chars(sig->param_types[k], depth + 1u);
        }
        fputs(") -> ", stdout);
        print_type_ref_chars(sig->ret_type, depth + 1u);
        if ((sig->effects & EFF_PANIC) != 0u) { fputs(" with Panic", stdout); }
        return;
    }
    json_print_chars(ty->name, strlen(ty->name));
    uint32_t ac = type_arg_count(ty);
    if (ac > 0u) {
        putchar('(');
        for (uint32_t k = 0u; k < ac; k++) {
            if (k > 0u) { fputs(", ", stdout); }
            print_type_ref_chars(type_arg_at(ty, k), depth + 1u);
        }
        putchar(')');
    }
}

static void print_struct_fields_json(const StructDef *sd) {
    assert(sd != NULL);
    fputs(",\"fields\":[", stdout);
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (i > 0u) { putchar(','); }
        fputs("{\"name\":", stdout);
        json_print_string(sd->fields[i].name);
        fputs(",\"type\":\"", stdout);
        print_type_ref_chars(sd->fields[i].type_ref, 0u);
        fputs("\"}", stdout);
    }
    putchar(']');
}

static void print_enum_variants_json(const EnumDef *ed) {
    assert(ed != NULL);
    fputs(",\"variants\":[", stdout);
    for (uint32_t i = 0u; i < ed->variant_count; i++) {
        if (i > 0u) { putchar(','); }
        fputs("{\"name\":", stdout);
        json_print_string(ed->variants[i].name);
        fputs(",\"payload\":[", stdout);
        for (uint32_t f = 0u; f < ed->variants[i].field_count; f++) {
            if (f > 0u) { putchar(','); }
            putchar('"');
            print_type_ref_chars(ed->variants[i].fields[f], 0u);
            putchar('"');
        }
        fputs("]}", stdout);
    }
    putchar(']');
}

static void print_symbol(RefWalker *rw, TokKind kw, const char *kind, const char *name,
                         uint32_t line, bool exported, SymMeta meta) {
    const FnDef *fn = meta.fn;
    uint32_t i = declaration(rw, kw, name, line);
    if (i == rw->count) { return; }
    const Token *id = &rw->tokens[i];
    uint32_t start = i - 1u;
    if (start > 0u && rw->tokens[start - 1u].kind == TK_EXTERN) { start--; }
    if (start > 0u && (rw->tokens[start - 1u].kind == TK_VALUE ||
        rw->tokens[start - 1u].kind == TK_LINEAR || rw->tokens[start - 1u].kind == TK_ARENA)) {
        start--;
    }
    if (start >= 4u && kw == TK_STRUCT && token_named(&rw->tokens[start - 4u], "wire")) {
        start -= 4u;
    }
    if (start > 0u && rw->tokens[start - 1u].kind == TK_PUB) { start--; }
    const char *end = id->start + id->length;
    if (fn != NULL && fn->src_start == rw->tokens[i - 1u].start &&
        fn->signature_end != NULL && fn->signature_end >= end) {
        end = fn->signature_end;
    } else if (fn == NULL) {
        for (uint32_t j = i + 1u; j < rw->count; j++) {
            const Token *t = &rw->tokens[j];
            if (t->kind == TK_LBRACE || t->kind == TK_EQ || t->kind == TK_EOF) { break; }
            end = t->start + t->length;
        }
    }
    if (!rw->first) { putchar(','); }
    rw->first = false;
    fputs("{\"name\":", stdout);
    json_print_string(name);
    fputs(",\"kind\":", stdout);
    json_print_string(kind);
    printf(",\"line\":%u,\"col\":%u,\"exported\":%s,\"signature\":\"",
           line, id->col, exported ? "true" : "false");
    json_print_chars(rw->tokens[start].start, (size_t)(end - rw->tokens[start].start));
    fputs("\",\"effects\":", stdout);
    print_effects_array(fn != NULL ? fn->effects : 0u);
    if (meta.sd != NULL) { print_struct_fields_json(meta.sd); }
    else if (meta.ed != NULL) { print_enum_variants_json(meta.ed); }
    putchar('}');
}

static void print_origin(const Program *p, const char *module, uint32_t line) {
    const char *path = NULL;
    for (uint32_t m = 0u; m < p->import_count; m++) {
        if (strcmp(p->imports[m], module) == 0) { path = p->import_sources[m]; break; }
    }
    fputs(",\"origin_module\":", stdout);
    json_print_string(module);
    fputs(",\"origin_file\":", stdout);
    if (path != NULL) {
        json_print_string(path);
        printf(",\"origin_line\":%u", line);
    } else {
        fputs("null,\"origin_line\":null", stdout);
    }
}

static void print_selected_symbol(RefWalker *rw, bool imported, TokKind kw, const char *kind,
                                  const char *name, const char *module, uint32_t line,
                                  bool exported, SymMeta meta) {
    bool local = strcmp(module, rw->prog->module_name) == 0;
    if (!imported && local) {
        print_symbol(rw, kw, kind, name, line, exported, meta);
    } else if (imported && !local && program_has_import(rw->prog, module)) {
        if (!rw->first) { putchar(','); }
        rw->first = false;
        fputs("{\"name\":", stdout);
        json_print_string(name);
        fputs(",\"kind\":", stdout);
        json_print_string(kind);
        print_origin(rw->prog, module, line);
        if (meta.sd != NULL) { print_struct_fields_json(meta.sd); }
        else if (meta.ed != NULL) { print_enum_variants_json(meta.ed); }
        putchar('}');
    }
}

static void print_symbols(RefWalker *rw, bool imported) {
    const Program *p = rw->prog;
    for (uint32_t i = 0u; i < p->struct_count; i++) {
        const StructDef *s = &p->structs[i];
        SymMeta m = {s, NULL, NULL};
        print_selected_symbol(rw, imported, TK_STRUCT, "struct", s->name, s->origin_module,
                              s->line, s->is_pub, m);
    }
    for (uint32_t i = 0u; i < p->enum_count; i++) {
        const EnumDef *e = &p->enums[i];
        SymMeta m = {NULL, e, NULL};
        print_selected_symbol(rw, imported, TK_ENUM, "enum", e->name, e->origin_module,
                              e->line, e->is_pub, m);
    }
    for (uint32_t i = 0u; i < p->trait_count; i++) {
        const TraitDef *t = &p->traits[i];
        SymMeta m = {NULL, NULL, NULL};
        print_selected_symbol(rw, imported, TK_TRAIT, "trait", t->name, t->origin_module,
                              t->line, t->is_pub, m);
    }
    for (uint32_t i = 0u; i < p->const_count; i++) {
        const ConstDef *c = &p->consts[i];
        SymMeta m = {NULL, NULL, NULL};
        print_selected_symbol(rw, imported, TK_CONST, "const", c->name, c->origin_module,
                              c->line, c->is_pub, m);
    }
    for (uint32_t i = 0u; i < p->fn_count; i++) {
        const FnDef *f = &p->fns[i];
        bool exported = f->is_pub && !f->is_extern && strcmp(f->name, "main") != 0;
        SymMeta m = {NULL, NULL, f};
        print_selected_symbol(rw, imported, TK_FN, "function", f->name, f->origin_module,
                              f->line, exported, m);
    }
}

static void emit_ref(RefWalker *rw, const Token *id, const char *name, const char *kind,
                     TokKind kw, const char *module, uint32_t line) {
    bool local = strcmp(module, rw->prog->module_name) == 0;
    uint32_t i = local ? declaration(rw, kw, name, line) : rw->count;
    if (local && i == rw->count) { return; }
    if (!rw->first) { putchar(','); }
    rw->first = false;
    fputs("{\"name\":", stdout);
    json_print_string(name);
    fputs(",\"kind\":", stdout);
    json_print_string(kind);
    printf(",\"line\":%u,\"col\":%u,\"def_module\":", id->line, id->col);
    json_print_string(module);
    if (local) { printf(",\"def_line\":%u,\"def_col\":%u", line, rw->tokens[i].col); }
    else { print_origin(rw->prog, module, line); }
    putchar('}');
}

static void symbol_ref(RefWalker *rw, const Expr *e) {
    uint32_t i = token_index(rw, e->line, e->col);
    if (i >= rw->count) { return; }
    const Token *id = &rw->tokens[i];
    const char *mod = "";
    if (e->kind == EX_CALL) {
        if (e->u.call.is_closure_call || e->resolved_type == NULL) { return; }
        mod = e->u.call.callee_mod;
    } else if (e->kind == EX_FN_REF) {
        mod = e->u.fn_ref.mod_name;
    }
    if ((e->kind == EX_CALL || e->kind == EX_FN_REF) && id->kind == TK_UPPER &&
        i + 2u < rw->count && rw->tokens[i + 1u].kind == TK_DOT) { id += 2; }
    if (id->kind != TK_UPPER && id->kind != TK_LOWER) { return; }
    if (id->length >= RAIN_IDENT_LEN_MAX) { return; }
    char name[RAIN_IDENT_LEN_MAX];
    memcpy(name, id->start, id->length);
    name[id->length] = '\0';
    if (e->kind == EX_CALL || e->kind == EX_FN_REF) {
        const FnDef *f = find_fn_def(rw->prog, mod, name);
        if (f != NULL) { emit_ref(rw, id, name, "function", TK_FN, f->origin_module, f->line); }
    } else if (e->kind == EX_STRUCT_LIT) {
        const StructDef *s = find_struct_def(rw->prog, name);
        if (s != NULL) { emit_ref(rw, id, name, "struct", TK_STRUCT, s->origin_module, s->line); }
    } else if (e->kind == EX_ENUM_LIT) {
        const EnumDef *v = find_enum_def(rw->prog, name);
        if (v != NULL) { emit_ref(rw, id, name, "enum", TK_ENUM, v->origin_module, v->line); }
    } else if (e->is_const_ref || e->kind == EX_TYPE_ARG ||
               (rw->in_const && e->kind == EX_VAR)) {
        const ConstDef *c = find_const_def(rw->prog, name);
        if (c != NULL) { emit_ref(rw, id, name, "const", TK_CONST, c->origin_module, c->line); }
    }
}

static void walk_stmts_refs(RefWalker *rw, Stmt **stmts, uint32_t cnt, uint32_t d);

static void walk_expr_refs(RefWalker *rw, const Expr *e, uint32_t d) {
    if (e == NULL || d >= RAIN_AST_DEPTH_MAX) { return; }
    if (e->kind == EX_CALL || e->kind == EX_STRUCT_LIT || e->kind == EX_ENUM_LIT ||
        e->kind == EX_FN_REF || e->is_const_ref || e->kind == EX_TYPE_ARG ||
        (rw->in_const && e->kind == EX_VAR)) { symbol_ref(rw, e); }
    if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            walk_expr_refs(rw, e->u.call.args[i].expr, d + 1u);
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            walk_expr_refs(rw, e->u.slit.inits[i].value, d + 1u);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            walk_expr_refs(rw, e->u.elit.args[i], d + 1u);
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

static void emit_closer_ref(RefWalker *rw, uint32_t line, uint32_t col, bool after_block,
                            const char *mod, const char *fn_name) {
    if (fn_name[0] == '\0') { return; }
    const FnDef *f = find_fn_def(rw->prog, mod, fn_name);
    if (f == NULL) { return; }
    uint32_t i = token_index(rw, line, col);
    if (after_block) {
        uint32_t bdepth = 0u, pdepth = 0u;
        bool opened = false;
        while (i < rw->count) {
            TokKind k = rw->tokens[i].kind;
            if (k == TK_LPAREN) { pdepth++; }
            else if (k == TK_RPAREN && pdepth > 0u) { pdepth--; }
            else if (pdepth == 0u && k == TK_LBRACE) { bdepth++; opened = true; }
            else if (pdepth == 0u && k == TK_RBRACE && opened) {
                if (bdepth > 0u) { bdepth--; }
                if (bdepth == 0u) { i++; break; }
            }
            i++;
        }
        if (i >= rw->count || rw->tokens[i].kind != TK_CLOSE) { return; }
        i++;
    } else if (i < rw->count && rw->tokens[i].kind == TK_DEFER) {
        i++;
    }
    if (mod[0] != '\0' && i + 2u < rw->count && rw->tokens[i].kind == TK_UPPER &&
        rw->tokens[i + 1u].kind == TK_DOT) {
        i += 2u;
    }
    if (i < rw->count && token_named(&rw->tokens[i], fn_name)) {
        emit_ref(rw, &rw->tokens[i], fn_name, "function", TK_FN, f->origin_module, f->line);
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
        emit_closer_ref(rw, st->line, st->col, true, st->u.with_st.close_mod,
                        st->u.with_st.close_fn);
    } else if (st->kind == ST_WITH_COWN) {
        walk_expr_refs(rw, st->u.with_cown_st.init, d + 1u);
        walk_stmts_refs(rw, st->u.with_cown_st.body, st->u.with_cown_st.body_count, d + 1u);
        if (st->u.with_cown_st.has_close) {
            emit_closer_ref(rw, st->line, st->col, true, st->u.with_cown_st.close_mod,
                            st->u.with_cown_st.close_fn);
        }
    } else if (st->kind == ST_DEFER) {
        emit_closer_ref(rw, st->line, st->col, false, st->u.defer_st.close_mod,
                        st->u.defer_st.close_fn);
    } else if (st->kind == ST_WHEN) {
        for (uint32_t i = 0u; i < st->u.when_st.arm_count; i++) {
            walk_stmts_refs(rw, st->u.when_st.arms[i].body,
                            st->u.when_st.arms[i].body_count, d + 1u);
        }
    } else if (st->kind == ST_SCOPE) {
        walk_stmts_refs(rw, st->u.scope_st.body, st->u.scope_st.body_count, d + 1u);
    } else if (st->kind == ST_SPAWN) {
        walk_stmts_refs(rw, st->u.spawn_st->body, st->u.spawn_st->body_count, d + 1u);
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
        } else if (st->kind == ST_UNPACK) {
            walk_expr_refs(rw, st->u.unpack_st.init, d + 1u);
        } else if (st->kind == ST_DISCARD) {
            walk_expr_refs(rw, st->u.discard_st.value, d + 1u);
        } else if (st->kind == ST_ASSIGN) {
            walk_expr_refs(rw, st->u.assign_st.lhs, d + 1u);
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

static const FnDef *checked_body(const Program *checked, const FnDef *fn) {
    if (fn->type_param_count == 0u || checked == NULL) { return fn; }
    for (uint32_t i = 0u; i < checked->fn_count; i++) {
        const FnDef *instance = &checked->fns[i];
        if (instance->src_start == fn->src_start && strcmp(instance->gen_base, fn->name) == 0) {
            return instance;
        }
    }
    return fn;
}

static void walk_program_refs(RefWalker *rw, const Program *prog, const Program *checked) {
    rw->first = true;
    rw->in_const = true;
    for (uint32_t i = 0u; i < prog->const_count; i++) {
        const ConstDef *c = &prog->consts[i];
        if (strcmp(prog->module_name, c->origin_module) == 0 && c->init != NULL) {
            walk_expr_refs(rw, c->init, 0u);
        }
    }
    rw->in_const = false;
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (!fn->is_extern && strcmp(prog->module_name, fn->origin_module) == 0) {
            fn = checked_body(checked, fn);
            walk_stmts_refs(rw, fn->body, fn->body_count, 0u);
        }
    }
    for (uint32_t i = 0u; i < prog->impl_count; i++) {
        const ImplDef *im = &prog->impls[i];
        if (strcmp(prog->module_name, im->origin_module) != 0) { continue; }
        for (uint32_t m = 0u; m < im->method_count; m++) {
            const FnDef *mf = &im->methods[m];
            walk_stmts_refs(rw, mf->body, mf->body_count, 0u);
        }
    }
    for (uint32_t t = 0u; t < prog->test_count; t++) {
        walk_stmts_refs(rw, prog->tests[t].body, prog->tests[t].body_count, 0u);
    }
}

void inspect_print_json(const Program *prog, const Program *checked, const Token *tokens,
                        uint32_t count, const DiagList *dl, const char *path) {
    assert(dl != NULL);
    assert(path != NULL);
    fputs("{\"file\":", stdout);
    json_print_string(path);
    printf(",\"ok\":%s,\"module\":", dl->count == 0u ? "true" : "false");
    json_print_string(prog != NULL ? prog->module_name : "");
    fputs(",\"diagnostics\":[", stdout);
    diag_print_items(dl);
    fputs("],\"symbols\":[", stdout);
    RefWalker rw = {prog, tokens, count, true, false};
    if (prog != NULL) { print_symbols(&rw, false); }
    fputs("],\"imported_symbols\":[", stdout);
    rw.first = true;
    if (prog != NULL) { print_symbols(&rw, true); }
    fputs("],\"references\":[", stdout);
    if (prog != NULL) { walk_program_refs(&rw, prog, checked); }
    fputs("]}\n", stdout);
}
