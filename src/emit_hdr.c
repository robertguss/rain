#include "rainc.h"
#include <ctype.h>
#include <string.h>

typedef struct {
    const Program *prog;
    FILE *out;
    bool *s_reach;
    bool *s_done;
    const TypeRef **fns;
    char (*fn_mangles)[128];
    bool *fn_done;
    uint32_t fn_count;
    uint32_t fn_cap;
    RainArena *arena;
} HdrCtx;

static void hdr_mark_type(HdrCtx *hc, const TypeRef *ty, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (is_array_type(ty)) {
        hdr_mark_type(hc, ty->arg0, depth + 1u);
        return;
    }
    if (ty->fn_sig != NULL) {
        if (!ty->fn_sig->is_extern_c) { return; }
        for (uint32_t p = 0u; p < ty->fn_sig->param_count; p++) {
            hdr_mark_type(hc, ty->fn_sig->param_types[p], depth + 1u);
        }
        hdr_mark_type(hc, ty->fn_sig->ret_type, depth + 1u);
        char m[128];
        c_mangle_name(ty, m);
        for (uint32_t i = 0u; i < hc->fn_count; i++) {
            if (strcmp(hc->fn_mangles[i], m) == 0) { return; }
        }
        if (hc->fn_count >= hc->fn_cap) {
            uint32_t c1 = hc->fn_cap;
            uint32_t c2 = hc->fn_cap;
            uint32_t c3 = hc->fn_cap;
            hc->fns = (const TypeRef **)arena_grow_array(
                hc->arena, hc->fns, hc->fn_count, &c1, sizeof(const TypeRef *),
                RAIN_TABLE_HARD_MAX);
            hc->fn_mangles = (char (*)[128])arena_grow_array(
                hc->arena, hc->fn_mangles, hc->fn_count, &c2, 128u, RAIN_TABLE_HARD_MAX);
            hc->fn_done = (bool *)arena_grow_array(
                hc->arena, hc->fn_done, hc->fn_count, &c3, sizeof(bool), RAIN_TABLE_HARD_MAX);
            if (hc->fns == NULL || hc->fn_mangles == NULL || hc->fn_done == NULL) { return; }
            hc->fn_cap = c1;
        }
        uint32_t idx = hc->fn_count++;
        hc->fns[idx] = ty;
        strcpy(hc->fn_mangles[idx], m);
        hc->fn_done[idx] = false;
        return;
    }
    if (strcmp(ty->name, "ExternPtr") == 0 && ty->arg0 != NULL) {
        hdr_mark_type(hc, ty->arg0, depth + 1u);
        return;
    }
    for (uint32_t s = 0u; s < hc->prog->struct_count; s++) {
        const StructDef *sd = &hc->prog->structs[s];
        if (sd->kind == SK_EXTERN && strcmp(sd->name, ty->name) == 0) {
            if (hc->s_reach[s]) { return; }
            hc->s_reach[s] = true;
            for (uint32_t f = 0u; f < sd->field_count; f++) {
                hdr_mark_type(hc, sd->fields[f].type_ref, depth + 1u);
            }
            return;
        }
    }
}

static void hdr_val_type(const TypeRef *ty, char buf[128]) {
    assert(ty != NULL);
    if (ty->fn_sig != NULL) {
        char m[128];
        c_mangle_name(ty, m);
        snprintf(buf, 128, "Rain_%s", m);
        return;
    }
    if (strcmp(ty->name, "Unit") == 0) { strcpy(buf, "void"); return; }
    if (strcmp(ty->name, "Int") == 0) { strcpy(buf, "int64_t"); return; }
    if (strcmp(ty->name, "Float64") == 0) { strcpy(buf, "double"); return; }
    if (strcmp(ty->name, "Bool") == 0) { strcpy(buf, "bool"); return; }
    if (is_storage_width_type(ty)) {
        strcpy(buf, storage_width_c_type(storage_width_by_name(ty->name)));
        return;
    }
    if (strcmp(ty->name, "ExternPtr") == 0 && ty->arg0 != NULL) {
        snprintf(buf, 128, "%s *", ty->arg0->name);
        return;
    }
    snprintf(buf, 128, "%s", ty->name);
}

static void hdr_emit_param(FILE *o, const char *sep, ParamMode mode, const TypeRef *ty,
                           const char *pname) {
    if (mode == MODE_TAKE && strcmp(ty->name, "Slice") == 0) {
        if (pname != NULL) {
            fprintf(o, "%sconst uint8_t *%s_ptr, uint32_t %s_len", sep, pname, pname);
        } else {
            fprintf(o, "%sconst uint8_t *, uint32_t", sep);
        }
        return;
    }
    if (strcmp(ty->name, "ExternPtr") == 0 && ty->arg0 != NULL) {
        const char *tag = ty->arg0->name;
        const char *qual = (mode == MODE_READ) ? " *const *"
                         : (mode == MODE_INOUT) ? " **" : " *";
        if (pname != NULL) { fprintf(o, "%s%s%s%s", sep, tag, qual, pname); }
        else { fprintf(o, "%s%s%s", sep, tag, qual); }
        return;
    }
    char ct[128];
    hdr_val_type(ty, ct);
    if (mode == MODE_READ) {
        if (pname != NULL) { fprintf(o, "%sconst %s *%s", sep, ct, pname); }
        else { fprintf(o, "%sconst %s *", sep, ct); }
    } else if (mode == MODE_INOUT) {
        if (pname != NULL) { fprintf(o, "%s%s *%s", sep, ct, pname); }
        else { fprintf(o, "%s%s *", sep, ct); }
    } else {
        if (pname != NULL) { fprintf(o, "%s%s %s", sep, ct, pname); }
        else { fprintf(o, "%s%s", sep, ct); }
    }
}

static void hdr_emit_type_ready(HdrCtx *hc, const TypeRef *ty, uint32_t depth);

static void hdr_emit_cfn_ready(HdrCtx *hc, uint32_t idx, uint32_t depth) {
    if (hc->fn_done[idx] || depth >= RAIN_AST_DEPTH_MAX) { return; }
    hc->fn_done[idx] = true;
    const FnTypeSig *sig = hc->fns[idx]->fn_sig;
    for (uint32_t p = 0u; p < sig->param_count; p++) {
        if (sig->param_modes[p] == MODE_TAKE) {
            hdr_emit_type_ready(hc, sig->param_types[p], depth + 1u);
        }
    }
    hdr_emit_type_ready(hc, sig->ret_type, depth + 1u);
    char rct[128];
    hdr_val_type(sig->ret_type, rct);
    fprintf(hc->out, "typedef %s (*Rain_%s)(", rct, hc->fn_mangles[idx]);
    if (sig->param_count == 0u) {
        fprintf(hc->out, "void");
    } else {
        for (uint32_t p = 0u; p < sig->param_count; p++) {
            hdr_emit_param(hc->out, p == 0u ? "" : ", ", sig->param_modes[p],
                           sig->param_types[p], NULL);
        }
    }
    fprintf(hc->out, ");\n");
}

static void hdr_emit_struct_field(FILE *o, const FieldDef *fd) {
    uint32_t dims[16];
    uint32_t nd = 0u;
    const TypeRef *base = fd->type_ref;
    while (is_array_type(base) && nd < 16u) {
        dims[nd++] = array_type_len(base);
        base = base->arg0;
    }
    char ct[128];
    char fn[96];
    hdr_val_type(base, ct);
    c_safe_ident(fd->name, fn);
    const char *sp = (ct[strlen(ct) - 1u] == '*') ? "" : " ";
    fprintf(o, "    %s%s%s", ct, sp, fn);
    for (uint32_t d = 0u; d < nd; d++) {
        fprintf(o, "[%uu]", dims[d]);
    }
    fprintf(o, ";\n");
}

static void hdr_emit_type_ready(HdrCtx *hc, const TypeRef *ty, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (is_array_type(ty)) {
        hdr_emit_type_ready(hc, ty->arg0, depth + 1u);
        return;
    }
    if (ty->fn_sig != NULL) {
        char m[128];
        c_mangle_name(ty, m);
        for (uint32_t i = 0u; i < hc->fn_count; i++) {
            if (strcmp(hc->fn_mangles[i], m) == 0) {
                hdr_emit_cfn_ready(hc, i, depth + 1u);
                return;
            }
        }
        return;
    }
    for (uint32_t s = 0u; s < hc->prog->struct_count; s++) {
        const StructDef *sd = &hc->prog->structs[s];
        if (sd->kind == SK_EXTERN && strcmp(sd->name, ty->name) == 0) {
            if (hc->s_done[s] || sd->field_count == 0u) { return; }
            hc->s_done[s] = true;
            for (uint32_t f = 0u; f < sd->field_count; f++) {
                hdr_emit_type_ready(hc, sd->fields[f].type_ref, depth + 1u);
            }
            fprintf(hc->out, "struct %s {\n", sd->name);
            for (uint32_t f = 0u; f < sd->field_count; f++) {
                hdr_emit_struct_field(hc->out, &sd->fields[f]);
            }
            fprintf(hc->out, "};\n\n");
            return;
        }
    }
}

static void hdr_make_guard(const Program *prog, const char *hdr_path, char out[128]) {
    const char *src = prog->module_name[0] != '\0' ? prog->module_name : hdr_path;
    const char *slash = strrchr(src, '/');
    if (slash != NULL) { src = slash + 1; }
    char stem[80];
    size_t w = 0u;
    for (size_t i = 0u; src[i] != '\0' && src[i] != '.' && w + 1u < sizeof(stem); i++) {
        unsigned char c = (unsigned char)src[i];
        stem[w++] = isalnum(c) ? (char)toupper(c) : '_';
    }
    if (w == 0u) { strcpy(stem, "MODULE"); }
    else { stem[w] = '\0'; }
    snprintf(out, 128, "RAIN_EXPORT_%s_H", stem);
}

static void hdr_emit_export_proto(FILE *o, const FnDef *fn) {
    char rct[128];
    hdr_val_type(fn->ret_type, rct);
    const char *sp = (rct[strlen(rct) - 1u] == '*') ? "" : " ";
    fprintf(o, "%s%s%s(", rct, sp, fn->name);
    if (fn->param_count == 0u) {
        fprintf(o, "void");
    } else {
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            char pn[96];
            c_safe_ident(fn->params[p].name, pn);
            hdr_emit_param(o, p == 0u ? "" : ", ", fn->params[p].mode,
                           fn->params[p].type_ref, pn);
        }
    }
    fprintf(o, ");\n");
}

bool emit_c_header(RainArena *arena, const Program *prog, const char *hdr_path, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(hdr_path != NULL);
    assert(dl != NULL);
    FILE *o = fopen(hdr_path, "wb");
    if (o == NULL) {
        diag_add(dl, "R901", 1u, 1u, "cannot open output C header file", "check header path");
        return false;
    }
    HdrCtx hc;
    memset(&hc, 0, sizeof(hc));
    hc.arena = arena;
    hc.prog = prog;
    hc.out = o;
    if (prog->struct_count > 0u) {
        hc.s_reach = (bool *)arena_alloc(arena, sizeof(bool) * (size_t)prog->struct_count);
        hc.s_done = (bool *)arena_alloc(arena, sizeof(bool) * (size_t)prog->struct_count);
    }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (!fn->is_export || fn->is_extern || fn->gen_base[0] != '\0') { continue; }
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            hdr_mark_type(&hc, fn->params[p].type_ref, 0u);
        }
        hdr_mark_type(&hc, fn->ret_type, 0u);
    }
    char guard[128];
    hdr_make_guard(prog, hdr_path, guard);
    fprintf(o, "#ifndef %s\n#define %s\n\n#include <stdbool.h>\n#include <stdint.h>\n\n"
               "#ifdef __cplusplus\nextern \"C\" {\n#endif\n\n", guard, guard);
    bool any_fwd = false;
    for (uint32_t s = 0u; s < prog->struct_count; s++) {
        if (hc.s_reach[s]) {
            fprintf(o, "typedef struct %s %s;\n", prog->structs[s].name, prog->structs[s].name);
            any_fwd = true;
        }
    }
    if (any_fwd) { fprintf(o, "\n"); }
    for (uint32_t i = 0u; i < hc.fn_count; i++) { hdr_emit_cfn_ready(&hc, i, 0u); }
    if (hc.fn_count > 0u) { fprintf(o, "\n"); }
    for (uint32_t s = 0u; s < prog->struct_count; s++) {
        if (hc.s_reach[s] && prog->structs[s].field_count > 0u && !hc.s_done[s]) {
            TypeRef st;
            memset(&st, 0, sizeof(st));
            strncpy(st.name, prog->structs[s].name, RAIN_IDENT_LEN_MAX - 1u);
            hdr_emit_type_ready(&hc, &st, 0u);
        }
    }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (fn->is_export && !fn->is_extern && fn->gen_base[0] == '\0') {
            hdr_emit_export_proto(o, fn);
        }
    }
    fprintf(o, "\n#ifdef __cplusplus\n}\n#endif\n\n#endif\n");
    fclose(o);
    return dl->count == 0u;
}
