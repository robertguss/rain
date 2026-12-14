#include "rainc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool arena_init(RainArena *arena, size_t capacity_bytes) {
    assert(arena != NULL);
    assert(capacity_bytes > 0);
    uint8_t *memory = (uint8_t *)calloc(1, capacity_bytes);
    if (memory == NULL) {
        arena->base = NULL;
        arena->offset_bytes = 0;
        arena->capacity_bytes = 0;
        arena->high_water_bytes = 0;
        return false;
    }
    arena->base = memory;
    arena->offset_bytes = 0;
    arena->capacity_bytes = capacity_bytes;
    arena->high_water_bytes = 0;
    assert(arena->base != NULL);
    return true;
}

void *arena_alloc(RainArena *arena, size_t size_bytes) {
    assert(arena != NULL);
    assert(arena->base != NULL);
    assert(size_bytes > 0);
    size_t aligned = (arena->offset_bytes + 15u) & ~(size_t)15u;
    if (aligned > arena->capacity_bytes || size_bytes > arena->capacity_bytes - aligned) {
        fprintf(stderr, "rainc internal error: upfront arena capacity exhausted\n");
        abort();
    }
    void *ptr = arena->base + aligned;
    if (aligned < arena->high_water_bytes) {
        size_t dirty = arena->high_water_bytes - aligned;
        size_t zero_len = size_bytes < dirty ? size_bytes : dirty;
        memset(ptr, 0, zero_len);
    }
    arena->offset_bytes = aligned + size_bytes;
    if (arena->offset_bytes > arena->high_water_bytes) {
        arena->high_water_bytes = arena->offset_bytes;
    }
    assert(arena->offset_bytes <= arena->capacity_bytes);
    assert(arena->high_water_bytes <= arena->capacity_bytes);
    return ptr;
}

void *arena_grow_array(RainArena *arena, const void *old_ptr, uint32_t old_count,
                       uint32_t *cap, size_t elem_size, uint32_t hard_max) {
    assert(arena != NULL);
    assert(arena->base != NULL);
    assert(cap != NULL);
    assert(elem_size > 0u);
    assert(hard_max > 0u);
    assert(old_count <= *cap);
    if (*cap >= hard_max) { return NULL; }
    uint32_t next = *cap == 0u ? 16u : (*cap > hard_max / 2u ? hard_max : *cap * 2u);
    if (next > hard_max) { next = hard_max; }
    if (next <= old_count) { return NULL; }
    if ((size_t)next > SIZE_MAX / elem_size) { return NULL; }
    size_t new_bytes = (size_t)next * elem_size;
    size_t aligned = (arena->offset_bytes + 15u) & ~(size_t)15u;
    if (aligned > arena->capacity_bytes || new_bytes > arena->capacity_bytes - aligned) {
        return NULL;
    }
    uint8_t *mem = arena->base + aligned;
    arena->offset_bytes = aligned + new_bytes;
    size_t old_bytes = (size_t)old_count * elem_size;
    if (old_bytes > 0u) {
        assert(old_ptr != NULL);
        memcpy(mem, old_ptr, old_bytes);
    }
    memset(mem + old_bytes, 0, new_bytes - old_bytes);
    if (arena->offset_bytes > arena->high_water_bytes) {
        arena->high_water_bytes = arena->offset_bytes;
    }
    *cap = next;
    assert(arena->offset_bytes <= arena->capacity_bytes);
    assert(arena->high_water_bytes <= arena->capacity_bytes);
    return mem;
}

bool prog_push_import(RainArena *arena, Program *prog, const char *name, const char *src) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(name != NULL);
    if (prog->import_count >= prog->import_cap) {
        uint32_t cap_n = prog->import_cap;
        uint32_t cap_s = prog->import_cap;
        char (*nn)[RAIN_IDENT_LEN_MAX] = (char (*)[RAIN_IDENT_LEN_MAX])arena_grow_array(
            arena, prog->imports, prog->import_count, &cap_n,
            sizeof(prog->imports[0]), RAIN_TABLE_HARD_MAX);
        if (nn == NULL) { return false; }
        const char **ns = (const char **)arena_grow_array(
            arena, prog->import_sources, prog->import_count, &cap_s,
            sizeof(const char *), RAIN_TABLE_HARD_MAX);
        if (ns == NULL) { return false; }
        assert(cap_n == cap_s);
        prog->imports = nn;
        prog->import_sources = ns;
        prog->import_cap = cap_n;
    }
    strncpy(prog->imports[prog->import_count], name, RAIN_IDENT_LEN_MAX - 1u);
    prog->imports[prog->import_count][RAIN_IDENT_LEN_MAX - 1u] = '\0';
    prog->import_sources[prog->import_count] = src;
    prog->import_count += 1u;
    return true;
}

bool prog_push_struct(RainArena *arena, Program *prog, StructDef sd) {
    assert(arena != NULL);
    assert(prog != NULL);
    if (prog->struct_count >= prog->struct_cap) {
        StructDef *next = (StructDef *)arena_grow_array(
            arena, prog->structs, prog->struct_count, &prog->struct_cap,
            sizeof(StructDef), RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return false; }
        prog->structs = next;
    }
    prog->structs[prog->struct_count++] = sd;
    return true;
}

bool prog_push_enum(RainArena *arena, Program *prog, EnumDef ed) {
    assert(arena != NULL);
    assert(prog != NULL);
    if (prog->enum_count >= prog->enum_cap) {
        EnumDef *next = (EnumDef *)arena_grow_array(
            arena, prog->enums, prog->enum_count, &prog->enum_cap,
            sizeof(EnumDef), RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return false; }
        prog->enums = next;
    }
    prog->enums[prog->enum_count++] = ed;
    return true;
}

bool prog_push_const(RainArena *arena, Program *prog, ConstDef cd) {
    assert(arena != NULL);
    assert(prog != NULL);
    if (prog->const_count >= prog->const_cap) {
        ConstDef *next = (ConstDef *)arena_grow_array(
            arena, prog->consts, prog->const_count, &prog->const_cap,
            sizeof(ConstDef), RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return false; }
        prog->consts = next;
    }
    prog->consts[prog->const_count++] = cd;
    return true;
}

bool prog_push_trait(RainArena *arena, Program *prog, TraitDef td) {
    assert(arena != NULL);
    assert(prog != NULL);
    if (prog->trait_count >= prog->trait_cap) {
        TraitDef *next = (TraitDef *)arena_grow_array(
            arena, prog->traits, prog->trait_count, &prog->trait_cap,
            sizeof(TraitDef), RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return false; }
        prog->traits = next;
    }
    prog->traits[prog->trait_count++] = td;
    return true;
}

bool prog_push_impl(RainArena *arena, Program *prog, ImplDef imp) {
    assert(arena != NULL);
    assert(prog != NULL);
    if (prog->impl_count >= prog->impl_cap) {
        ImplDef *next = (ImplDef *)arena_grow_array(
            arena, prog->impls, prog->impl_count, &prog->impl_cap,
            sizeof(ImplDef), RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return false; }
        prog->impls = next;
    }
    prog->impls[prog->impl_count++] = imp;
    return true;
}

bool prog_push_fn(RainArena *arena, Program *prog, FnDef fn) {
    assert(arena != NULL);
    assert(prog != NULL);
    if (prog->fn_count >= prog->fn_cap) {
        FnDef *next = (FnDef *)arena_grow_array(
            arena, prog->fns, prog->fn_count, &prog->fn_cap,
            sizeof(FnDef), RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return false; }
        prog->fns = next;
    }
    prog->fns[prog->fn_count++] = fn;
    return true;
}

bool prog_push_test(RainArena *arena, Program *prog, TestDef td) {
    assert(arena != NULL);
    assert(prog != NULL);
    if (prog->test_count >= prog->test_cap) {
        TestDef *next = (TestDef *)arena_grow_array(
            arena, prog->tests, prog->test_count, &prog->test_cap,
            sizeof(TestDef), RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return false; }
        prog->tests = next;
    }
    prog->tests[prog->test_count++] = td;
    return true;
}

RainArena arena_carve_top(RainArena *arena, size_t scratch_bytes) {
    assert(arena != NULL);
    assert(arena->base != NULL);
    assert(scratch_bytes > 0u);
    size_t aligned = (scratch_bytes + 15u) & ~(size_t)15u;
    if (aligned > arena->capacity_bytes ||
        arena->offset_bytes > arena->capacity_bytes - aligned ||
        arena->high_water_bytes > arena->capacity_bytes - aligned) {
        fprintf(stderr, "rainc internal error: upfront arena capacity exhausted\n");
        abort();
    }
    arena->capacity_bytes -= aligned;
    RainArena scratch = {arena->base + arena->capacity_bytes, 0u, aligned, 0u};
    return scratch;
}

void arena_release_top(RainArena *arena, RainArena *scratch) {
    assert(arena != NULL);
    assert(scratch != NULL);
    assert(scratch->base == arena->base + arena->capacity_bytes);
    assert(scratch->high_water_bytes <= scratch->capacity_bytes);
    size_t clear_bytes = scratch->high_water_bytes > scratch->offset_bytes
                             ? scratch->high_water_bytes
                             : scratch->offset_bytes;
    if (clear_bytes > 0u) {
        memset(scratch->base, 0, clear_bytes);
    }
    arena->capacity_bytes += scratch->capacity_bytes;
    scratch->base = NULL;
    scratch->offset_bytes = 0u;
    scratch->capacity_bytes = 0u;
    scratch->high_water_bytes = 0u;
}

void arena_destroy(RainArena *arena) {
    assert(arena != NULL);
    free(arena->base);
    arena->base = NULL;
    arena->offset_bytes = 0;
    arena->capacity_bytes = 0;
    arena->high_water_bytes = 0;
}

void diag_init(DiagList *dl, RainArena *arena) {
    assert(dl != NULL);
    assert(arena != NULL);
    dl->arena = arena;
    dl->items = NULL;
    dl->count = 0u;
    dl->capacity = 0u;
}

void diag_add(DiagList *dl, const char *code, uint32_t line, uint32_t col,
              const char *msg, const char *hint) {
    assert(dl != NULL);
    assert(code != NULL);
    assert(msg != NULL);
    assert(hint != NULL);
    if (dl->count >= dl->capacity && dl->arena != NULL) {
        Diag *next = (Diag *)arena_grow_array(
            dl->arena, dl->items, dl->count, &dl->capacity,
            sizeof(Diag), RAIN_TABLE_HARD_MAX);
        if (next != NULL) { dl->items = next; }
    }
    if (dl->count < dl->capacity) {
        Diag *entry = &dl->items[dl->count];
        memset(entry, 0, sizeof(*entry));
        strncpy(entry->code, code, sizeof(entry->code) - 1);
        entry->line = line;
        entry->col = col;
        strncpy(entry->message, msg, sizeof(entry->message) - 1);
        strncpy(entry->fix_hint, hint, sizeof(entry->fix_hint) - 1);
        dl->count += 1;
    }
}

void json_print_chars(const char *text, size_t len) {
    assert(text != NULL);
    for (size_t i = 0u; i < len; i++) {
        uint8_t ch = (uint8_t)text[i];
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
}

void json_print_string(const char *text) {
    assert(text != NULL);
    putchar('"');
    json_print_chars(text, strlen(text));
    putchar('"');
}

void diag_print_items(const DiagList *dl) {
    assert(dl != NULL);
    for (uint32_t index = 0; index < dl->count; index++) {
        const Diag *entry = &dl->items[index];
        if (index > 0) {
            putchar(',');
        }
        printf("{\"code\":");
        json_print_string(entry->code);
        printf(",\"line\":%u,\"col\":%u,\"message\":", entry->line, entry->col);
        json_print_string(entry->message);
        printf(",\"fix_hint\":");
        json_print_string(entry->fix_hint);
        putchar('}');
    }
}

void diag_print_json(const DiagList *dl, const char *path) {
    assert(dl != NULL);
    assert(path != NULL);
    printf("{\"file\":");
    json_print_string(path);
    printf(",\"ok\":%s,\"diagnostics\":[", dl->count == 0 ? "true" : "false");
    diag_print_items(dl);
    printf("]}\n");
}

void diag_print_text(const DiagList *dl, const char *path) {
    assert(dl != NULL);
    assert(path != NULL);
    if (dl->count == 0) {
        printf("OK %s\n", path);
        return;
    }
    for (uint32_t index = 0; index < dl->count; index++) {
        const Diag *entry = &dl->items[index];
        fprintf(stderr, "%s:%u:%u: %s: %s (hint: %s)\n",
                path, entry->line, entry->col, entry->code, entry->message, entry->fix_hint);
    }
}

StorageWidth storage_width_by_name(const char *name) {
    if (name == NULL) { return SW_NONE; }
    if (strcmp(name, "u8") == 0) { return SW_U8; }
    if (strcmp(name, "u16") == 0) { return SW_U16; }
    if (strcmp(name, "u32") == 0) { return SW_U32; }
    if (strcmp(name, "i8") == 0) { return SW_I8; }
    if (strcmp(name, "i16") == 0) { return SW_I16; }
    if (strcmp(name, "i32") == 0) { return SW_I32; }
    if (strcmp(name, "i64") == 0) { return SW_I64; }
    if (strcmp(name, "f32") == 0) { return SW_F32; }
    if (strcmp(name, "f64") == 0) { return SW_F64; }
    return SW_NONE;
}

bool is_storage_width_type(const TypeRef *ty) {
    return ty != NULL && ty->arg0 == NULL && storage_width_by_name(ty->name) != SW_NONE;
}

bool is_float_storage_width(StorageWidth w) {
    return w == SW_F32 || w == SW_F64;
}

uint32_t storage_width_bytes(StorageWidth w) {
    switch (w) {
        case SW_U8: case SW_I8: return 1u;
        case SW_U16: case SW_I16: return 2u;
        case SW_U32: case SW_I32: case SW_F32: return 4u;
        case SW_I64: case SW_F64: return 8u;
        default: return 0u;
    }
}

const char *storage_width_c_type(StorageWidth w) {
    switch (w) {
        case SW_U8: return "uint8_t";
        case SW_U16: return "uint16_t";
        case SW_U32: return "uint32_t";
        case SW_I8: return "int8_t";
        case SW_I16: return "int16_t";
        case SW_I32: return "int32_t";
        case SW_I64: return "int64_t";
        case SW_F32: return "float";
        case SW_F64: return "double";
        default: return "int64_t";
    }
}

void storage_width_bounds(StorageWidth w, int64_t *out_lo, int64_t *out_hi) {
    assert(out_lo != NULL);
    assert(out_hi != NULL);
    switch (w) {
        case SW_U8:  *out_lo = 0;           *out_hi = 255; break;
        case SW_U16: *out_lo = 0;           *out_hi = 65535; break;
        case SW_U32: *out_lo = 0;           *out_hi = 4294967295LL; break;
        case SW_I8:  *out_lo = -128;        *out_hi = 127; break;
        case SW_I16: *out_lo = -32768;      *out_hi = 32767; break;
        case SW_I32: *out_lo = -2147483648LL; *out_hi = 2147483647LL; break;
        case SW_I64: *out_lo = INT64_MIN;   *out_hi = INT64_MAX; break;
        default:     *out_lo = INT64_MIN;   *out_hi = INT64_MAX; break;
    }
}

bool wire_struct_layout_ok(const Program *prog, const StructDef *sd, uint32_t depth,
                           uint32_t *out_size) {
    assert(prog != NULL);
    assert(out_size != NULL);
    *out_size = 0u;
    if (sd == NULL || sd->wire_endian == WIRE_NONE || depth >= RAIN_WIRE_DEPTH_MAX ||
        sd->field_count == 0u) {
        return false;
    }
    uint64_t total = 0u;
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        const TypeRef *ft = sd->fields[i].type_ref;
        if (ft == NULL) { return false; }
        StorageWidth sw = storage_width_by_name(ft->name);
        if (sw != SW_NONE && ft->arg0 == NULL) {
            total += (uint64_t)storage_width_bytes(sw);
        } else {
            const StructDef *sub = find_struct_def(prog, ft->name);
            uint32_t sub_sz = 0u;
            if (!wire_struct_layout_ok(prog, sub, depth + 1u, &sub_sz)) {
                return false;
            }
            total += (uint64_t)sub_sz;
        }
        if (total > (uint64_t)RAIN_WIRE_SIZE_MAX) {
            return false;
        }
    }
    *out_size = (uint32_t)total;
    return total > 0u;
}

uint32_t wire_struct_byte_size(const Program *prog, const StructDef *sd, uint32_t depth) {
    assert(prog != NULL);
    uint32_t sz = 0u;
    if (!wire_struct_layout_ok(prog, sd, depth, &sz)) {
        return 0u;
    }
    return sz;
}

bool wire_field_offset(const Program *prog, const StructDef *sd, const char *fname,
                       uint32_t *out_off, const FieldDef **out_fd) {
    assert(prog != NULL);
    assert(sd != NULL);
    assert(fname != NULL);
    uint32_t off = 0u;
    for (uint32_t i = 0u; i < sd->field_count; i++) {
        if (strcmp(sd->fields[i].name, fname) == 0) {
            if (out_off != NULL) { *out_off = off; }
            if (out_fd != NULL) { *out_fd = &sd->fields[i]; }
            return true;
        }
        const TypeRef *ft = sd->fields[i].type_ref;
        StorageWidth sw = storage_width_by_name(ft->name);
        if (sw != SW_NONE) {
            off += storage_width_bytes(sw);
        } else {
            const StructDef *sub = find_struct_def(prog, ft->name);
            off += wire_struct_byte_size(prog, sub, 0u);
        }
    }
    return false;
}
