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

static void print_json_escaped(const char *text) {
    assert(text != NULL);
    putchar('"');
    for (const char *cursor = text; *cursor != '\0'; cursor++) {
        if (*cursor == '"' || *cursor == '\\') {
            putchar('\\');
            putchar(*cursor);
        } else if (*cursor == '\n') {
            fputs("\\n", stdout);
        } else {
            putchar(*cursor);
        }
    }
    putchar('"');
}

void diag_print_json(const DiagList *dl, const char *path) {
    assert(dl != NULL);
    assert(path != NULL);
    printf("{\"file\":");
    print_json_escaped(path);
    printf(",\"ok\":%s,\"diagnostics\":[", dl->count == 0 ? "true" : "false");
    for (uint32_t index = 0; index < dl->count; index++) {
        const Diag *entry = &dl->items[index];
        if (index > 0) {
            putchar(',');
        }
        printf("{\"code\":");
        print_json_escaped(entry->code);
        printf(",\"line\":%u,\"col\":%u,\"message\":", entry->line, entry->col);
        print_json_escaped(entry->message);
        printf(",\"fix_hint\":");
        print_json_escaped(entry->fix_hint);
        putchar('}');
    }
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
