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
    const TraitDef *td;
    const FnDef *fn;
    const FnDef *cfn;
    const ConstDef *cd;
} SymMeta;

static void print_type_ref_chars(const TypeRef *ty, uint32_t depth) {
    assert(ty != NULL);
    if (depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (ty->fn_sig != NULL) {
        const FnTypeSig *sig = ty->fn_sig;
        fputs(sig->is_extern_c ? "extern \\\"C\\\" fn(" : "fn(", stdout);
        for (uint32_t k = 0u; k < sig->param_count; k++) {
            if (k > 0u) { fputs(", ", stdout); }
            if (sig->param_modes[k] == MODE_READ) { fputs("read ", stdout); }
            else if (sig->param_modes[k] == MODE_INOUT) { fputs("inout ", stdout); }
            print_type_ref_chars(sig->param_types[k], depth + 1u);
        }
        fputs(") -> ", stdout);
        print_type_ref_chars(sig->ret_type, depth + 1u);
        if (sig->effects != 0u || sig->uses_cown_sync) {
            fputs(" with ", stdout);
            bool first = true;
            for (const RainEffect *e = RAIN_EFFECTS; e->name != NULL; e++) {
                if ((sig->effects & e->bit) != 0u) {
                    if (!first) { fputs(" + ", stdout); }
                    json_print_chars(e->name, strlen(e->name));
                    first = false;
                }
            }
            if (sig->uses_cown_sync) {
                if (!first) { fputs(" + ", stdout); }
                fputs("CownSync", stdout);
            }
        }
        return;
    }
    if (is_array_type(ty)) {
        putchar('[');
        print_type_ref_chars(ty->arg0, depth + 1u);
        fputs("; ", stdout);
        json_print_chars(ty->arg1->name, strlen(ty->arg1->name));
        putchar(']');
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

static void print_fn_generics_chars(const FnDef *fn) {
    if (fn->type_param_count == 0u && fn->region_param_count == 0u) { return; }
    putchar('[');
    bool first = true;
    for (uint32_t t = 0u; t < fn->type_param_count; t++) {
        if (!first) { fputs(", ", stdout); }
        first = false;
        json_print_chars(fn->type_params[t], strlen(fn->type_params[t]));
        if (fn->type_bound_count[t] > 0u) {
            fputs(": ", stdout);
            for (uint32_t b = 0u; b < fn->type_bound_count[t]; b++) {
                if (b > 0u) { fputs(" + ", stdout); }
                json_print_chars(fn->type_bounds[t][b], strlen(fn->type_bounds[t][b]));
            }
        }
    }
    for (uint32_t r = 0u; r < fn->region_param_count; r++) {
        if (!first) { fputs(", ", stdout); }
        first = false;
        json_print_chars(fn->region_params[r], strlen(fn->region_params[r]));
    }
    putchar(']');
}

static void print_fn_sig_chars_ext(const FnDef *fn, const FnDef *cfn) {
    assert(fn != NULL);
    const FnDef *meta = cfn != NULL ? cfn : fn;
    if (fn->is_export) { fputs("export ", stdout); }
    else if (fn->is_extern) { fputs("extern ", stdout); }
    fputs("fn ", stdout);
    json_print_chars(fn->name, strlen(fn->name));
    print_fn_generics_chars(fn);
    putchar('(');
    for (uint32_t k = 0u; k < fn->param_count; k++) {
        if (k > 0u) { fputs(", ", stdout); }
        if (fn->params[k].mode == MODE_READ) { fputs("read", stdout); }
        else if (fn->params[k].mode == MODE_INOUT) { fputs("inout", stdout); }
        else { fputs("take", stdout); }
        if (fn->params[k].mode_region[0] != '\0') {
            putchar('[');
            json_print_chars(fn->params[k].mode_region, strlen(fn->params[k].mode_region));
            putchar(']');
        }
        putchar(' ');
        print_type_ref_chars(fn->params[k].type_ref, 0u);
    }
    fputs(") -> ", stdout);
    if (fn->ret_type != NULL) { print_type_ref_chars(fn->ret_type, 0u); }
    else { fputs("Unit", stdout); }
    bool sync_out = meta->uses_cown_sync || meta->param_sync_mask != 0u;
    bool esc_out = meta->param_escape_mask != 0u;
    if (fn->effects != 0u || sync_out || meta->uses_scope || esc_out) {
        fputs(" with ", stdout);
        bool first = true;
        for (const RainEffect *e = RAIN_EFFECTS; e->name != NULL; e++) {
            if ((fn->effects & e->bit) != 0u) {
                if (!first) { fputs(", ", stdout); }
                json_print_chars(e->name, strlen(e->name));
                first = false;
            }
        }
        if (sync_out) {
            if (!first) { fputs(", ", stdout); }
            fputs("CownSync", stdout);
            first = false;
        }
        if (meta->uses_scope) {
            if (!first) { fputs(", ", stdout); }
            fputs("TaskScope", stdout);
            first = false;
        }
        if (esc_out) {
            if (!first) { fputs(", ", stdout); }
            printf("FnEscape_%llx", (unsigned long long)meta->param_escape_mask);
        }
    }
}

static void print_fn_sig_chars(const FnDef *fn) {
    print_fn_sig_chars_ext(fn, fn);
}

static const char *const_binop_str(TokKind op) {
    switch (op) {
        case TK_PLUS: return "+";
        case TK_MINUS: return "-";
        case TK_STAR: return "*";
        case TK_SLASH: return "/";
        case TK_PERCENT: return "%";
        case TK_PLUS_WRAP: return "+%";
        case TK_MINUS_WRAP: return "-%";
        case TK_STAR_WRAP: return "*%";
        case TK_SHL: return "<<";
        case TK_SHR: return ">>";
        case TK_AMP: return "&";
        case TK_PIPE: return "|";
        case TK_CARET: return "^";
        case TK_EQEQ: return "==";
        case TK_BANGEQ: return "!=";
        case TK_LT: return "<";
        case TK_LE: return "<=";
        case TK_GT: return ">";
        case TK_GE: return ">=";
        case TK_AND: return "and";
        case TK_OR: return "or";
        default: return "?";
    }
}

static void print_const_expr_chars(const Expr *e, uint32_t d) {
    if (e == NULL || d >= RAIN_AST_DEPTH_MAX) { return; }
    if (e->kind == EX_INT) {
        printf("%llu", (unsigned long long)e->u.int_value);
    } else if (e->kind == EX_ARRAY_LIT) {
        putchar('[');
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            if (i > 0u) { fputs(", ", stdout); }
            print_const_expr_chars(e->u.array_lit.elems[i], d + 1u);
        }
        putchar(']');
    } else if (e->kind == EX_ARRAY_REPEAT) {
        putchar('[');
        print_const_expr_chars(e->u.array_repeat.value, d + 1u);
        fputs("; ", stdout);
        print_const_expr_chars(e->u.array_repeat.count_expr, d + 1u);
        putchar(']');
    } else if (e->kind == EX_FLOAT) {
        printf("%.17g", e->u.float_value);
    } else if (e->kind == EX_BOOL) {
        fputs(e->u.bool_value ? "true" : "false", stdout);
    } else if (e->kind == EX_STR) {
        fputs("\\\"", stdout);
        json_print_chars(e->u.str_lit.bytes, e->u.str_lit.length);
        fputs("\\\"", stdout);
    } else if (e->kind == EX_VAR) {
        json_print_chars(e->u.var_name, strlen(e->u.var_name));
    } else if (e->kind == EX_UNARY) {
        putchar(e->u.unary.op == TK_MINUS ? '-' : (e->u.unary.op == TK_NOT ? '!' : '~'));
        print_const_expr_chars(e->u.unary.operand, d + 1u);
    } else if (e->kind == EX_BINARY) {
        putchar('(');
        print_const_expr_chars(e->u.binary.lhs, d + 1u);
        printf(" %s ", const_binop_str(e->u.binary.op));
        print_const_expr_chars(e->u.binary.rhs, d + 1u);
        putchar(')');
    }
}

static void print_const_value_json(const ConstDef *cd) {
    assert(cd != NULL);
    fputs(",\"value\":\"", stdout);
    if (cd->has_const_val && cd->type_ref != NULL) {
        if (strcmp(cd->type_ref->name, "Bool") == 0) {
            fputs(cd->bool_val ? "true" : "false", stdout);
        } else if (is_float_scalar_type(cd->type_ref)) {
            printf("%.17g", cd->float_val);
        } else if (is_array_type(cd->type_ref) && cd->init != NULL) {
            print_const_expr_chars(cd->init, 0u);
        } else {
            char ibuf[64];
            i128_to_str(cd->int_val, ibuf, sizeof(ibuf));
            fputs(ibuf, stdout);
        }
    } else if (cd->init != NULL) {
        print_const_expr_chars(cd->init, 0u);
    }
    putchar('"');
}

static void print_methods_json(const FnDef *methods, uint32_t count) {
    fputs(",\"methods\":[", stdout);
    for (uint32_t i = 0u; i < count; i++) {
        if (i > 0u) { putchar(','); }
        fputs("{\"name\":", stdout);
        json_print_string(methods[i].name);
        fputs(",\"signature\":\"", stdout);
        print_fn_sig_chars(&methods[i]);
        fputs("\",\"effects\":", stdout);
        print_effects_array(methods[i].effects);
        putchar('}');
    }
    putchar(']');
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
    if (start > 0u && rw->tokens[start - 1u].kind == TK_EXPORT) { start--; }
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
    if (fn != NULL) {
        const FnDef *cfn = meta.cfn != NULL ? meta.cfn : fn;
        bool csync = cfn->uses_cown_sync || cfn->param_sync_mask != 0u;
        printf(",\"extern\":%s,\"c_export\":%s,\"cown_sync\":%s,\"uses_scope\":%s"
               ",\"param_escape_mask\":%llu,\"canonical_sig\":\"",
               fn->is_extern ? "true" : "false", fn->is_export ? "true" : "false",
               csync ? "true" : "false", cfn->uses_scope ? "true" : "false",
               (unsigned long long)cfn->param_escape_mask);
        print_fn_sig_chars_ext(fn, cfn);
        putchar('"');
    }
    if (meta.sd != NULL) {
        printf(",\"extern\":%s", meta.sd->kind == SK_EXTERN ? "true" : "false");
        print_struct_fields_json(meta.sd);
    }
    else if (meta.ed != NULL) { print_enum_variants_json(meta.ed); }
    else if (meta.td != NULL) { print_methods_json(meta.td->methods, meta.td->method_count); }
    else if (meta.cd != NULL) { print_const_value_json(meta.cd); }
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
        if (meta.sd != NULL) {
            printf(",\"extern\":%s", meta.sd->kind == SK_EXTERN ? "true" : "false");
            print_struct_fields_json(meta.sd);
        }
        else if (meta.ed != NULL) { print_enum_variants_json(meta.ed); }
        putchar('}');
    }
}

static const FnDef *find_checked_fn(const Program *checked, const FnDef *fn) {
    if (checked == NULL || fn == NULL) { return fn; }
    for (uint32_t i = 0u; i < checked->fn_count; i++) {
        const FnDef *cand = &checked->fns[i];
        if (strcmp(cand->name, fn->name) == 0 &&
            strcmp(cand->origin_module, fn->origin_module) == 0) {
            return cand;
        }
    }
    return fn;
}

static void print_symbols(RefWalker *rw, const Program *checked, bool imported) {
    const Program *p = rw->prog;
    for (uint32_t i = 0u; i < p->struct_count; i++) {
        const StructDef *s = &p->structs[i];
        SymMeta m = {s, NULL, NULL, NULL, NULL, NULL};
        print_selected_symbol(rw, imported, TK_STRUCT, "struct", s->name, s->origin_module,
                              s->line, s->is_pub, m);
    }
    for (uint32_t i = 0u; i < p->enum_count; i++) {
        const EnumDef *e = &p->enums[i];
        SymMeta m = {NULL, e, NULL, NULL, NULL, NULL};
        print_selected_symbol(rw, imported, TK_ENUM, "enum", e->name, e->origin_module,
                              e->line, e->is_pub, m);
    }
    for (uint32_t i = 0u; i < p->trait_count; i++) {
        const TraitDef *t = &p->traits[i];
        SymMeta m = {NULL, NULL, t, NULL, NULL, NULL};
        print_selected_symbol(rw, imported, TK_TRAIT, "trait", t->name, t->origin_module,
                              t->line, t->is_pub, m);
    }
    for (uint32_t i = 0u; i < p->const_count; i++) {
        const ConstDef *c = &p->consts[i];
        const ConstDef *ev = (checked != NULL && i < checked->const_count)
            ? &checked->consts[i] : c;
        SymMeta m = {NULL, NULL, NULL, NULL, NULL, ev};
        print_selected_symbol(rw, imported, TK_CONST, "const", c->name, c->origin_module,
                              c->line, c->is_pub, m);
    }
    for (uint32_t i = 0u; i < p->fn_count; i++) {
        const FnDef *f = &p->fns[i];
        bool exported = f->is_pub && !f->is_extern && strcmp(f->name, "main") != 0;
        SymMeta m = {NULL, NULL, NULL, f, find_checked_fn(checked, f), NULL};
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

static void emit_builtin_ref(RefWalker *rw, const Token *id, const char *name) {
    if (!rw->first) { putchar(','); }
    rw->first = false;
    fputs("{\"name\":", stdout);
    json_print_string(name);
    printf(",\"kind\":\"builtin\",\"line\":%u,\"col\":%u,\"def_module\":\"builtin\"}",
           id->line, id->col);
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
        else if (e->kind == EX_CALL && e->u.call.is_builtin) { emit_builtin_ref(rw, id, name); }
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

static void walk_expr_refs(RefWalker *rw, const Expr *e, uint32_t d);

static void walk_expr_refs_list(RefWalker *rw, const Expr *e, uint32_t d) {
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
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            walk_expr_refs(rw, e->u.array_lit.elems[i], d + 1u);
        }
    } else if (e->kind == EX_WHEN) {
        for (uint32_t i = 0u; i < e->u.when_ex.arm_count; i++) {
            walk_stmts_refs(rw, e->u.when_ex.arms[i].body,
                            e->u.when_ex.arms[i].body_count, d + 1u);
        }
    }
}

static void walk_expr_refs(RefWalker *rw, const Expr *e, uint32_t d) {
    if (e == NULL || d >= RAIN_AST_DEPTH_MAX) { return; }
    if (e->kind == EX_CALL || e->kind == EX_STRUCT_LIT || e->kind == EX_ENUM_LIT ||
        e->kind == EX_FN_REF || e->is_const_ref || e->kind == EX_TYPE_ARG ||
        (rw->in_const && e->kind == EX_VAR)) { symbol_ref(rw, e); }
    switch (e->kind) {
        case EX_INT: case EX_FLOAT: case EX_BOOL: case EX_UNIT: case EX_STR:
        case EX_TYPE_ARG: case EX_VAR: case EX_FN_REF:
            return;
        case EX_ARRAY_REPEAT:
            walk_expr_refs(rw, e->u.array_repeat.value, d + 1u);
            walk_expr_refs(rw, e->u.array_repeat.count_expr, d + 1u);
            return;
        case EX_BINARY:
            walk_expr_refs(rw, e->u.binary.lhs, d + 1u);
            walk_expr_refs(rw, e->u.binary.rhs, d + 1u);
            return;
        case EX_UNARY: walk_expr_refs(rw, e->u.unary.operand, d + 1u); return;
        case EX_FIELD: walk_expr_refs(rw, e->u.field.base, d + 1u); return;
        case EX_INDEX:
            walk_expr_refs(rw, e->u.index_expr.base, d + 1u);
            walk_expr_refs(rw, e->u.index_expr.index, d + 1u);
            return;
        case EX_SUBSLICE:
            walk_expr_refs(rw, e->u.subslice.base, d + 1u);
            walk_expr_refs(rw, e->u.subslice.start, d + 1u);
            walk_expr_refs(rw, e->u.subslice.end, d + 1u);
            return;
        case EX_TRY: case EX_OK: case EX_ERR:
            walk_expr_refs(rw, e->u.wrap.inner, d + 1u);
            return;
        case EX_CLOSURE:
            if (e->u.closure != NULL) {
                walk_stmts_refs(rw, e->u.closure->body, e->u.closure->body_count, d + 1u);
            }
            return;
        case EX_ISOLATE:
            walk_stmts_refs(rw, e->u.isolate_ex.body, e->u.isolate_ex.body_count, d + 1u);
            return;
        case EX_IF: case EX_MATCH:
            if (e->u.branch_stmt != NULL) {
                Stmt *bs = e->u.branch_stmt;
                walk_stmts_refs(rw, &bs, 1u, d + 1u);
            }
            return;
        case EX_CALL: case EX_STRUCT_LIT: case EX_ENUM_LIT:
        case EX_ARRAY_LIT: case EX_WHEN:
            walk_expr_refs_list(rw, e, d);
            return;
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
    } else if (i < rw->count &&
               (rw->tokens[i].kind == TK_DEFER || rw->tokens[i].kind == TK_ERRDEFER)) {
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

static void walk_stmt_refs(RefWalker *rw, const Stmt *st, uint32_t d) {
    switch (st->kind) {
        case ST_LET: walk_expr_refs(rw, st->u.let_st.init, d + 1u); return;
        case ST_UNPACK: walk_expr_refs(rw, st->u.unpack_st.init, d + 1u); return;
        case ST_DISCARD: walk_expr_refs(rw, st->u.discard_st.value, d + 1u); return;
        case ST_ASSIGN:
            walk_expr_refs(rw, st->u.assign_st.lhs, d + 1u);
            walk_expr_refs(rw, st->u.assign_st.value, d + 1u);
            return;
        case ST_RETURN: walk_expr_refs(rw, st->u.ret_st.value, d + 1u); return;
        case ST_YIELD: walk_expr_refs(rw, st->u.yield_st.value, d + 1u); return;
        case ST_CALL: walk_expr_refs(rw, st->u.call_st.call_expr, d + 1u); return;
        case ST_IF:
            walk_expr_refs(rw, st->u.if_st.cond, d + 1u);
            walk_stmts_refs(rw, st->u.if_st.then_stmts, st->u.if_st.then_count, d + 1u);
            walk_stmts_refs(rw, st->u.if_st.else_stmts, st->u.if_st.else_count, d + 1u);
            return;
        case ST_WHILE:
            walk_expr_refs(rw, st->u.while_st.cond, d + 1u);
            walk_stmts_refs(rw, st->u.while_st.body, st->u.while_st.body_count, d + 1u);
            return;
        case ST_BREAK: case ST_CONTINUE: case ST_RETRY:
            return;
        case ST_MATCH: case ST_WITH: case ST_WITH_COWN: case ST_DEFER: case ST_WHEN:
        case ST_SCOPE: case ST_SPAWN: case ST_HANDLE: case ST_FOR_RANGE: case ST_FOR_EACH:
            walk_stmt_refs_extra(rw, st, d);
            return;
    }
}

static void walk_stmts_refs(RefWalker *rw, Stmt **stmts, uint32_t cnt, uint32_t d) {
    if (stmts == NULL || d >= RAIN_AST_DEPTH_MAX) { return; }
    for (uint32_t i = 0u; i < cnt; i++) {
        if (stmts[i] != NULL) { walk_stmt_refs(rw, stmts[i], d); }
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

static bool impl_is_exported(const Program *p, const char *trait_name, const char *target_name) {
    for (uint32_t i = 0u; i < p->trait_count; i++) {
        if (strcmp(p->traits[i].name, trait_name) == 0 && !p->traits[i].is_pub) { return false; }
    }
    for (uint32_t i = 0u; i < p->struct_count; i++) {
        if (strcmp(p->structs[i].name, target_name) == 0) { return p->structs[i].is_pub; }
    }
    for (uint32_t i = 0u; i < p->enum_count; i++) {
        if (strcmp(p->enums[i].name, target_name) == 0) { return p->enums[i].is_pub; }
    }
    return true;
}

static bool has_impl_pair(const Program *p, const char *trait_name, const char *target_name) {
    for (uint32_t i = 0u; i < p->impl_count; i++) {
        const ImplDef *im = &p->impls[i];
        if (strcmp(p->module_name, im->origin_module) == 0 &&
            im->target_type != NULL &&
            strcmp(im->trait_name, trait_name) == 0 &&
            strcmp(im->target_type->name, target_name) == 0) {
            return true;
        }
    }
    return false;
}

static void print_unexpanded_derives(const Program *p, bool *first) {
    for (uint32_t i = 0u; i < p->struct_count; i++) {
        const StructDef *s = &p->structs[i];
        if (strcmp(p->module_name, s->origin_module) != 0) { continue; }
        for (uint32_t d = 0u; d < s->derive_count; d++) {
            if (has_impl_pair(p, s->derives[d], s->name)) { continue; }
            if (!*first) { putchar(','); }
            *first = false;
            fputs("{\"trait\":", stdout);
            json_print_string(s->derives[d]);
            fputs(",\"target\":", stdout);
            json_print_string(s->name);
            printf(",\"exported\":%s,\"derived\":true,\"methods\":[]}",
                   s->is_pub ? "true" : "false");
        }
    }
    for (uint32_t i = 0u; i < p->enum_count; i++) {
        const EnumDef *e = &p->enums[i];
        if (strcmp(p->module_name, e->origin_module) != 0) { continue; }
        for (uint32_t d = 0u; d < e->derive_count; d++) {
            if (has_impl_pair(p, e->derives[d], e->name)) { continue; }
            if (!*first) { putchar(','); }
            *first = false;
            fputs("{\"trait\":", stdout);
            json_print_string(e->derives[d]);
            fputs(",\"target\":", stdout);
            json_print_string(e->name);
            printf(",\"exported\":%s,\"derived\":true,\"methods\":[]}",
                   e->is_pub ? "true" : "false");
        }
    }
}

static void print_impls_json(const Program *p) {
    bool first = true;
    for (uint32_t i = 0u; i < p->impl_count; i++) {
        const ImplDef *im = &p->impls[i];
        if (strcmp(p->module_name, im->origin_module) != 0) { continue; }
        const char *tname = im->target_type != NULL ? im->target_type->name : "";
        bool pub_im = impl_is_exported(p, im->trait_name, tname);
        if (!first) { putchar(','); }
        first = false;
        fputs("{\"trait\":", stdout);
        json_print_string(im->trait_name);
        fputs(",\"target\":\"", stdout);
        if (im->target_type != NULL) { print_type_ref_chars(im->target_type, 0u); }
        printf("\",\"exported\":%s,\"derived\":%s",
               pub_im ? "true" : "false",
               (im->method_count > 0u && im->methods[0].is_derived) ? "true" : "false");
        print_methods_json(im->methods, im->method_count);
        putchar('}');
    }
    print_unexpanded_derives(p, &first);
}

typedef struct {
    const char *owner;
    bool in_test;
    bool want_stdout;
    bool *first;
} AuditWalk;

static bool is_ambient_print_name(const char *s) {
    return strcmp(s, "print_int") == 0 || strcmp(s, "print_u64") == 0 ||
           strcmp(s, "print_float") == 0 || strcmp(s, "print_f32") == 0;
}

static void walk_stmts_audit(Stmt **stmts, uint32_t cnt, const AuditWalk *aw, uint32_t d);
static void walk_expr_audit(const Expr *e, const AuditWalk *aw, uint32_t d);

static void walk_expr_audit_list(const Expr *e, const AuditWalk *aw, uint32_t d) {
    if (e->kind == EX_CALL) {
        if (aw->want_stdout && e->u.call.callee_mod[0] == '\0' &&
            is_ambient_print_name(e->u.call.callee)) {
            if (!*aw->first) { putchar(','); }
            *aw->first = false;
            fputs("{\"owner\":", stdout);
            json_print_string(aw->owner);
            fputs(",\"builtin\":", stdout);
            json_print_string(e->u.call.callee);
            printf(",\"line\":%u,\"in_test\":%s}", e->line, aw->in_test ? "true" : "false");
        }
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            walk_expr_audit(e->u.call.args[i].expr, aw, d + 1u);
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            walk_expr_audit(e->u.slit.inits[i].value, aw, d + 1u);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            walk_expr_audit(e->u.elit.args[i], aw, d + 1u);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            walk_expr_audit(e->u.array_lit.elems[i], aw, d + 1u);
        }
    } else if (e->kind == EX_WHEN) {
        for (uint32_t i = 0u; i < e->u.when_ex.arm_count; i++) {
            walk_stmts_audit(e->u.when_ex.arms[i].body,
                             e->u.when_ex.arms[i].body_count, aw, d + 1u);
        }
    }
}

static void walk_expr_audit(const Expr *e, const AuditWalk *aw, uint32_t d) {
    if (e == NULL || d >= RAIN_AST_DEPTH_MAX) { return; }
    switch (e->kind) {
        case EX_INT: case EX_FLOAT: case EX_BOOL: case EX_UNIT: case EX_STR:
        case EX_TYPE_ARG: case EX_VAR: case EX_FN_REF:
            return;
        case EX_FIELD: walk_expr_audit(e->u.field.base, aw, d + 1u); return;
        case EX_INDEX:
            walk_expr_audit(e->u.index_expr.base, aw, d + 1u);
            walk_expr_audit(e->u.index_expr.index, aw, d + 1u);
            return;
        case EX_SUBSLICE:
            walk_expr_audit(e->u.subslice.base, aw, d + 1u);
            walk_expr_audit(e->u.subslice.start, aw, d + 1u);
            walk_expr_audit(e->u.subslice.end, aw, d + 1u);
            return;
        case EX_UNARY: walk_expr_audit(e->u.unary.operand, aw, d + 1u); return;
        case EX_BINARY:
            walk_expr_audit(e->u.binary.lhs, aw, d + 1u);
            walk_expr_audit(e->u.binary.rhs, aw, d + 1u);
            return;
        case EX_ARRAY_REPEAT:
            walk_expr_audit(e->u.array_repeat.value, aw, d + 1u);
            walk_expr_audit(e->u.array_repeat.count_expr, aw, d + 1u);
            return;
        case EX_TRY: case EX_OK: case EX_ERR:
            walk_expr_audit(e->u.wrap.inner, aw, d + 1u);
            return;
        case EX_ISOLATE:
            walk_stmts_audit(e->u.isolate_ex.body, e->u.isolate_ex.body_count, aw, d + 1u);
            return;
        case EX_CLOSURE:
            if (e->u.closure != NULL) {
                walk_stmts_audit(e->u.closure->body, e->u.closure->body_count, aw, d + 1u);
            }
            return;
        case EX_IF: case EX_MATCH:
            if (e->u.branch_stmt != NULL) {
                Stmt *bs = e->u.branch_stmt;
                walk_stmts_audit(&bs, 1u, aw, d + 1u);
            }
            return;
        case EX_CALL: case EX_STRUCT_LIT: case EX_ENUM_LIT:
        case EX_ARRAY_LIT: case EX_WHEN:
            walk_expr_audit_list(e, aw, d);
            return;
    }
}

static void walk_stmt_audit_ctrl(const Stmt *st, const AuditWalk *aw, uint32_t d) {
    if (st->kind == ST_HANDLE) {
        if (!aw->want_stdout) {
            if (!*aw->first) { putchar(','); }
            *aw->first = false;
            fputs("{\"owner\":", stdout);
            json_print_string(aw->owner);
            fputs(",\"effect\":", stdout);
            json_print_string(st->u.handle_st.effect);
            fputs(",\"handler\":", stdout);
            json_print_string(st->u.handle_st.handler);
            printf(",\"line\":%u,\"in_test\":%s}", st->line, aw->in_test ? "true" : "false");
        }
        walk_stmts_audit(st->u.handle_st.body, st->u.handle_st.body_count, aw, d + 1u);
    } else if (st->kind == ST_MATCH) {
        walk_expr_audit(st->u.match_st.scrutinee, aw, d + 1u);
        for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
            walk_stmts_audit(st->u.match_st.arms[i].body,
                             st->u.match_st.arms[i].body_count, aw, d + 1u);
        }
    } else if (st->kind == ST_WITH) {
        walk_expr_audit(st->u.with_st.init, aw, d + 1u);
        walk_stmts_audit(st->u.with_st.body, st->u.with_st.body_count, aw, d + 1u);
    } else if (st->kind == ST_WITH_COWN) {
        walk_expr_audit(st->u.with_cown_st.init, aw, d + 1u);
        walk_stmts_audit(st->u.with_cown_st.body, st->u.with_cown_st.body_count, aw, d + 1u);
    } else if (st->kind == ST_WHEN) {
        for (uint32_t i = 0u; i < st->u.when_st.arm_count; i++) {
            walk_stmts_audit(st->u.when_st.arms[i].body,
                             st->u.when_st.arms[i].body_count, aw, d + 1u);
        }
    } else if (st->kind == ST_SCOPE) {
        walk_stmts_audit(st->u.scope_st.body, st->u.scope_st.body_count, aw, d + 1u);
    } else if (st->kind == ST_SPAWN) {
        walk_stmts_audit(st->u.spawn_st->body, st->u.spawn_st->body_count, aw, d + 1u);
    } else if (st->kind == ST_FOR_RANGE) {
        walk_expr_audit(st->u.for_range_st.start, aw, d + 1u);
        walk_expr_audit(st->u.for_range_st.end, aw, d + 1u);
        walk_stmts_audit(st->u.for_range_st.body, st->u.for_range_st.body_count, aw, d + 1u);
    } else if (st->kind == ST_FOR_EACH) {
        walk_expr_audit(st->u.for_each_st.iter, aw, d + 1u);
        walk_stmts_audit(st->u.for_each_st.body, st->u.for_each_st.body_count, aw, d + 1u);
    }
}

static void walk_stmt_audit(const Stmt *st, const AuditWalk *aw, uint32_t d) {
    switch (st->kind) {
        case ST_LET: walk_expr_audit(st->u.let_st.init, aw, d + 1u); return;
        case ST_UNPACK: walk_expr_audit(st->u.unpack_st.init, aw, d + 1u); return;
        case ST_ASSIGN:
            walk_expr_audit(st->u.assign_st.lhs, aw, d + 1u);
            walk_expr_audit(st->u.assign_st.value, aw, d + 1u);
            return;
        case ST_DISCARD: walk_expr_audit(st->u.discard_st.value, aw, d + 1u); return;
        case ST_RETURN: walk_expr_audit(st->u.ret_st.value, aw, d + 1u); return;
        case ST_YIELD: walk_expr_audit(st->u.yield_st.value, aw, d + 1u); return;
        case ST_CALL: walk_expr_audit(st->u.call_st.call_expr, aw, d + 1u); return;
        case ST_IF:
            walk_expr_audit(st->u.if_st.cond, aw, d + 1u);
            walk_stmts_audit(st->u.if_st.then_stmts, st->u.if_st.then_count, aw, d + 1u);
            walk_stmts_audit(st->u.if_st.else_stmts, st->u.if_st.else_count, aw, d + 1u);
            return;
        case ST_WHILE:
            walk_expr_audit(st->u.while_st.cond, aw, d + 1u);
            walk_stmts_audit(st->u.while_st.body, st->u.while_st.body_count, aw, d + 1u);
            return;
        case ST_BREAK: case ST_CONTINUE: case ST_DEFER: case ST_RETRY:
            return;
        case ST_HANDLE: case ST_MATCH: case ST_WITH: case ST_WITH_COWN: case ST_WHEN:
        case ST_SCOPE: case ST_SPAWN: case ST_FOR_RANGE: case ST_FOR_EACH:
            walk_stmt_audit_ctrl(st, aw, d);
            return;
    }
}

static void walk_stmts_audit(Stmt **stmts, uint32_t cnt, const AuditWalk *aw, uint32_t d) {
    if (stmts == NULL || d >= RAIN_AST_DEPTH_MAX) { return; }
    for (uint32_t i = 0u; i < cnt; i++) {
        if (stmts[i] != NULL) { walk_stmt_audit(stmts[i], aw, d); }
    }
}

static void print_program_audit_json(const Program *p, bool want_stdout) {
    bool first = true;
    for (uint32_t i = 0u; i < p->fn_count; i++) {
        const FnDef *fn = &p->fns[i];
        if (!fn->is_extern && strcmp(p->module_name, fn->origin_module) == 0) {
            AuditWalk aw = {fn->name, false, want_stdout, &first};
            walk_stmts_audit(fn->body, fn->body_count, &aw, 0u);
        }
    }
    for (uint32_t i = 0u; i < p->impl_count; i++) {
        const ImplDef *im = &p->impls[i];
        if (strcmp(p->module_name, im->origin_module) != 0) { continue; }
        for (uint32_t m = 0u; m < im->method_count; m++) {
            AuditWalk aw = {im->methods[m].name, false, want_stdout, &first};
            walk_stmts_audit(im->methods[m].body, im->methods[m].body_count, &aw, 0u);
        }
    }
    for (uint32_t t = 0u; t < p->test_count; t++) {
        AuditWalk aw = {p->tests[t].name, true, want_stdout, &first};
        walk_stmts_audit(p->tests[t].body, p->tests[t].body_count, &aw, 0u);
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
    if (prog != NULL) { print_symbols(&rw, checked, false); }
    fputs("],\"imported_symbols\":[", stdout);
    rw.first = true;
    if (prog != NULL) { print_symbols(&rw, checked, true); }
    fputs("],\"impls\":[", stdout);
    if (checked != NULL) { print_impls_json(checked); }
    else if (prog != NULL) { print_impls_json(prog); }
    fputs("],\"handlers\":[", stdout);
    if (prog != NULL) { print_program_audit_json(prog, false); }
    fputs("],\"ambient_stdout\":[", stdout);
    if (prog != NULL) { print_program_audit_json(prog, true); }
    fputs("],\"references\":[", stdout);
    if (prog != NULL) { walk_program_refs(&rw, prog, checked); }
    fputs("]}\n", stdout);
}
