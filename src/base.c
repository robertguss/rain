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
        return false;
    }
    arena->base = memory;
    arena->offset_bytes = 0;
    arena->capacity_bytes = capacity_bytes;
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
    arena->offset_bytes = aligned + size_bytes;
    assert(arena->offset_bytes <= arena->capacity_bytes);
    return ptr;
}

RainArena arena_carve_top(RainArena *arena, size_t scratch_bytes) {
    assert(arena != NULL);
    assert(arena->base != NULL);
    assert(scratch_bytes > 0u);
    size_t aligned = (scratch_bytes + 15u) & ~(size_t)15u;
    if (aligned > arena->capacity_bytes ||
        arena->offset_bytes > arena->capacity_bytes - aligned) {
        fprintf(stderr, "rainc internal error: upfront arena capacity exhausted\n");
        abort();
    }
    arena->capacity_bytes -= aligned;
    RainArena scratch = {arena->base + arena->capacity_bytes, 0u, aligned};
    return scratch;
}

void arena_release_top(RainArena *arena, RainArena *scratch) {
    assert(arena != NULL);
    assert(scratch != NULL);
    assert(scratch->base == arena->base + arena->capacity_bytes);
    if (scratch->offset_bytes > 0u) {
        memset(scratch->base, 0, scratch->offset_bytes);
    }
    arena->capacity_bytes += scratch->capacity_bytes;
    scratch->base = NULL;
    scratch->offset_bytes = 0u;
    scratch->capacity_bytes = 0u;
}

void arena_destroy(RainArena *arena) {
    assert(arena != NULL);
    free(arena->base);
    arena->base = NULL;
    arena->offset_bytes = 0;
    arena->capacity_bytes = 0;
}

void diag_init(DiagList *dl, RainArena *arena) {
    assert(dl != NULL);
    assert(arena != NULL);
    dl->items = (Diag *)arena_alloc(arena, sizeof(Diag) * (size_t)RAIN_DIAG_COUNT_MAX);
    dl->count = 0;
    dl->capacity = RAIN_DIAG_COUNT_MAX;
    assert(dl->items != NULL);
}

void diag_add(DiagList *dl, const char *code, uint32_t line, uint32_t col,
              const char *msg, const char *hint) {
    assert(dl != NULL);
    assert(code != NULL);
    assert(msg != NULL);
    assert(hint != NULL);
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
