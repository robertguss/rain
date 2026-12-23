#include "rainc.h"
#include <stdio.h>
#include <string.h>

static bool fn_type_has_eff_annot(const TypeRef *ty) {
    return ty != NULL && ty->fn_sig != NULL &&
           (ty->fn_sig->effects != 0u || ty->fn_sig->uses_cown_sync);
}

static void emit_rain_type(FILE *o, const TypeRef *ty) {
    assert(ty != NULL);
    if (is_array_type(ty)) {
        fprintf(o, "[");
        emit_rain_type(o, ty->arg0);
        fprintf(o, "; %u]", array_type_len(ty));
        return;
    }
    if (ty->fn_sig != NULL) {
        const FnTypeSig *sig = ty->fn_sig;
        fprintf(o, "%sfn(", sig->is_extern_c ? "extern \"C\" " : "");
        for (uint32_t k = 0u; k < sig->param_count; k++) {
            if (k > 0u) { fprintf(o, ", "); }
            if (sig->param_modes[k] == MODE_READ) { fprintf(o, "read "); }
            else if (sig->param_modes[k] == MODE_INOUT) { fprintf(o, "inout "); }
            emit_rain_type(o, sig->param_types[k]);
        }
        fprintf(o, ") -> ");
        bool paren_ret = fn_type_has_eff_annot(sig->ret_type);
        if (paren_ret) { fputc('(', o); }
        emit_rain_type(o, sig->ret_type);
        if (paren_ret) { fputc(')', o); }
        if (sig->effects != 0u || sig->uses_cown_sync) {
            fprintf(o, " with ");
            bool first = true;
            for (const RainEffect *e = RAIN_EFFECTS; e->name != NULL; e++) {
                if ((sig->effects & e->bit) != 0u) {
                    fprintf(o, "%s%s", first ? "" : " + ", e->name);
                    first = false;
                }
            }
            if (sig->uses_cown_sync) {
                fprintf(o, "%sCownSync", first ? "" : " + ");
            }
        }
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
    bool sync_out = fn->uses_cown_sync || fn->param_sync_mask != 0u;
    bool esc_out = fn->param_escape_mask != 0u;
    if (fn->effects == 0u && !sync_out && !fn->uses_scope && !esc_out) {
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
    if (sync_out) {
        fprintf(o, "%sCownSync", first ? "" : ", ");
        first = false;
    }
    if (fn->uses_scope) {
        fprintf(o, "%sTaskScope", first ? "" : ", ");
        first = false;
    }
    if (esc_out) {
        fprintf(o, "%sFnEscape_%llx", first ? "" : ", ",
                (unsigned long long)fn->param_escape_mask);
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
    bool paren_ret = fn_type_has_eff_annot(fn->ret_type);
    if (paren_ret) { fputc('(', o); }
    emit_rain_type(o, fn->ret_type);
    if (paren_ret) { fputc(')', o); }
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

static void emit_iface_intrinsic_derives(FILE *o, const char derives[][RAIN_IDENT_LEN_MAX],
                                         uint32_t dcnt) {
    uint32_t out = 0u;
    for (uint32_t i = 0u; i < dcnt; i++) {
        if (strcmp(derives[i], "Clone") == 0 || strcmp(derives[i], "Json") == 0) {
            fprintf(o, "%s%s", out == 0u ? "derive(" : ", ", derives[i]);
            out += 1u;
        }
    }
    if (out > 0u) { fprintf(o, ") "); }
}

static uint8_t decode_iface_rain_byte(const char *s, uint32_t len, uint32_t *idx) {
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

static void emit_iface_str_lit(FILE *o, const char *bytes, uint32_t length) {
    fputc('"', o);
    uint32_t i = 0u;
    while (i < length) {
        uint8_t c = decode_iface_rain_byte(bytes, length, &i);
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

static void emit_iface_const_val(FILE *o, const Program *prog, const Expr *el,
                                 const TypeRef *ty) {
    if (is_int_scalar_type(ty)) {
        rain_i128 iv = 0;
        (void)eval_const_int_typed(prog, el, ty, &iv);
        char ib[64];
        i128_to_str(iv, ib, sizeof(ib));
        fprintf(o, "%s", ib);
    } else if (is_float_scalar_type(ty)) {
        double fv = 0.0;
        (void)eval_const_float(prog, el, &fv);
        char fb[64];
        if (strcmp(ty->name, "f32") == 0) {
            snprintf(fb, sizeof(fb), "%.9g", (double)(float)fv);
        } else {
            snprintf(fb, sizeof(fb), "%.17g", fv);
        }
        bool has_dot = strchr(fb, '.') != NULL || strchr(fb, 'e') != NULL ||
                       strchr(fb, 'E') != NULL;
        fprintf(o, "%s%s", fb, has_dot ? "" : ".0");
    } else if (strcmp(ty->name, "Bool") == 0) {
        bool bv = (el->kind == EX_BOOL) ? el->u.bool_value : false;
        if (el->kind == EX_TYPE_ARG || el->kind == EX_VAR) {
            const char *nm = (el->kind == EX_TYPE_ARG) ? el->u.type_arg_name : el->u.var_name;
            const ConstDef *sub = find_const_def(prog, nm);
            if (sub != NULL) { bv = sub->bool_val; }
        }
        fprintf(o, "%s", bv ? "true" : "false");
    } else if (is_array_type(ty)) {
        if (el->kind == EX_TYPE_ARG || el->kind == EX_VAR) {
            const char *nm = (el->kind == EX_TYPE_ARG) ? el->u.type_arg_name : el->u.var_name;
            const ConstDef *sub = find_const_def(prog, nm);
            if (sub != NULL && sub->init != NULL) {
                emit_iface_const_val(o, prog, sub->init, ty);
                return;
            }
        }
        uint32_t alen = array_type_len(ty);
        fputc('[', o);
        if (el->kind == EX_ARRAY_REPEAT) {
            emit_iface_const_val(o, prog, el->u.array_repeat.value, ty->arg0);
            fprintf(o, "; %u", alen);
        } else {
            for (uint32_t k = 0u; k < alen && k < el->u.array_lit.count; k++) {
                if (k > 0u) { fputs(", ", o); }
                emit_iface_const_val(o, prog, el->u.array_lit.elems[k], ty->arg0);
            }
        }
        fputc(']', o);
    }
}

static void emit_iface_one_const(FILE *o, const Program *prog, const ConstDef *cd, bool lines) {
    if (lines) { fprintf(o, "@%u\n", cd->line); }
    if (is_int_scalar_type(cd->type_ref)) {
        char ib[64];
        i128_to_str(cd->int_val, ib, sizeof(ib));
        fprintf(o, "pub const %s: %s = %s\n", cd->name, cd->type_ref->name, ib);
    } else if (is_float_scalar_type(cd->type_ref)) {
        char fb[64];
        if (strcmp(cd->type_ref->name, "f32") == 0) {
            snprintf(fb, sizeof(fb), "%.9g", (double)(float)cd->float_val);
        } else {
            snprintf(fb, sizeof(fb), "%.17g", cd->float_val);
        }
        bool has_dot = strchr(fb, '.') != NULL || strchr(fb, 'e') != NULL ||
                       strchr(fb, 'E') != NULL;
        fprintf(o, "pub const %s: %s = %s%s\n",
                cd->name, cd->type_ref->name, fb, has_dot ? "" : ".0");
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
    } else if (is_array_type(cd->type_ref) && cd->init != NULL) {
        fprintf(o, "pub const %s: ", cd->name);
        emit_rain_type(o, cd->type_ref);
        fputs(" = ", o);
        emit_iface_const_val(o, prog, cd->init, cd->type_ref);
        fputc('\n', o);
    }
}

static void emit_iface_enums_consts(FILE *o, const Program *prog, bool lines) {
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        const EnumDef *ed = &prog->enums[i];
        if (!ed->is_pub || strcmp(ed->origin_module, prog->module_name) != 0) { continue; }
        if (lines) { fprintf(o, "@%u\n", ed->line); }
        if (ed->type_param_count > 0u) {
            emit_iface_derive_prefix(o, ed->derives, ed->derive_count);
        } else {
            emit_iface_intrinsic_derives(o, ed->derives, ed->derive_count);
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
        emit_iface_one_const(o, prog, cd, lines);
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
    if (ty->fn_sig != NULL) {
        for (uint32_t i = 0u; i < ty->fn_sig->param_count; i++) {
            if (!iface_type_is_visible(prog, ty->fn_sig->param_types[i], depth + 1u)) {
                return false;
            }
        }
        return iface_type_is_visible(prog, ty->fn_sig->ret_type, depth + 1u);
    }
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
        } else {
            emit_iface_intrinsic_derives(o, sd->derives, sd->derive_count);
        }
        const char *k = (sd->wire_endian == WIRE_LE) ? "wire(le) "
                      : (sd->wire_endian == WIRE_BE) ? "wire(be) "
                      : (sd->kind == SK_VALUE) ? "value "
                      : (sd->kind == SK_LINEAR) ? "linear "
                      : (sd->kind == SK_ARENA) ? "arena "
                      : (sd->kind == SK_EXTERN) ? "extern " : "";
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
        if (!fn->is_pub || fn->is_extern || fn->is_export || fn->gen_base[0] != '\0' ||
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
