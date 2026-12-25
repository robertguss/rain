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

uint32_t sym_hash_str(const char *s) {
    assert(s != NULL);
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)s; *p != 0u; p++) {
        h ^= (uint32_t)(*p);
        h *= 16777619u;
    }
    return h;
}

static bool sym_index_alloc(RainArena *arena, SymIndex *si, uint32_t need) {
    uint32_t cap = 64u;
    while (cap < RAIN_TABLE_HARD_MAX * 2u && cap < need * 2u) {
        cap <<= 1u;
    }
    if (cap <= need) { return false; }
    si->slots = (uint32_t *)arena_alloc(arena, sizeof(uint32_t) * (size_t)cap);
    si->cap = cap;
    return true;
}

static void sym_put_struct(const Program *prog, SymIndex *si, uint32_t idx) {
    uint32_t mask = si->cap - 1u;
    uint32_t pos = sym_hash_str(prog->structs[idx].name) & mask;
    for (uint32_t step = 0u; step < si->cap; step++) {
        uint32_t cur = si->slots[pos];
        if (cur == 0u) {
            si->slots[pos] = idx + 1u;
            return;
        }
        if (strcmp(prog->structs[cur - 1u].name, prog->structs[idx].name) == 0) {
            return;
        }
        pos = (pos + 1u) & mask;
    }
}

static void sym_put_enum(const Program *prog, SymIndex *si, uint32_t idx) {
    uint32_t mask = si->cap - 1u;
    uint32_t pos = sym_hash_str(prog->enums[idx].name) & mask;
    for (uint32_t step = 0u; step < si->cap; step++) {
        uint32_t cur = si->slots[pos];
        if (cur == 0u) {
            si->slots[pos] = idx + 1u;
            return;
        }
        if (strcmp(prog->enums[cur - 1u].name, prog->enums[idx].name) == 0) {
            return;
        }
        pos = (pos + 1u) & mask;
    }
}

static void sym_put_const(const Program *prog, SymIndex *si, uint32_t idx) {
    uint32_t mask = si->cap - 1u;
    uint32_t pos = sym_hash_str(prog->consts[idx].name) & mask;
    for (uint32_t step = 0u; step < si->cap; step++) {
        uint32_t cur = si->slots[pos];
        if (cur == 0u) {
            si->slots[pos] = idx + 1u;
            return;
        }
        if (strcmp(prog->consts[cur - 1u].name, prog->consts[idx].name) == 0) {
            return;
        }
        pos = (pos + 1u) & mask;
    }
}

static void sym_put_fn(const Program *prog, SymIndex *si, uint32_t idx) {
    uint32_t mask = si->cap - 1u;
    uint32_t pos = sym_hash_str(prog->fns[idx].name) & mask;
    for (uint32_t step = 0u; step < si->cap; step++) {
        uint32_t cur = si->slots[pos];
        if (cur == 0u) {
            si->slots[pos] = idx + 1u;
            return;
        }
        const FnDef *ef = &prog->fns[cur - 1u];
        const FnDef *nf = &prog->fns[idx];
        if (strcmp(ef->name, nf->name) == 0 &&
            strcmp(ef->origin_module, nf->origin_module) == 0) {
            return;
        }
        pos = (pos + 1u) & mask;
    }
}

static void prog_index_struct(RainArena *arena, Program *prog, uint32_t idx) {
    SymIndex *si = &prog->struct_idx;
    if (si->cap == 0u || (idx + 1u) * 2u > si->cap || si->count != idx) {
        if (!sym_index_alloc(arena, si, prog->struct_count)) { return; }
        for (uint32_t i = 0u; i < prog->struct_count; i++) {
            sym_put_struct(prog, si, i);
        }
    } else {
        sym_put_struct(prog, si, idx);
    }
    si->count = prog->struct_count;
}

static void prog_index_enum(RainArena *arena, Program *prog, uint32_t idx) {
    SymIndex *si = &prog->enum_idx;
    if (si->cap == 0u || (idx + 1u) * 2u > si->cap || si->count != idx) {
        if (!sym_index_alloc(arena, si, prog->enum_count)) { return; }
        for (uint32_t i = 0u; i < prog->enum_count; i++) {
            sym_put_enum(prog, si, i);
        }
    } else {
        sym_put_enum(prog, si, idx);
    }
    si->count = prog->enum_count;
}

static void prog_index_const(RainArena *arena, Program *prog, uint32_t idx) {
    SymIndex *si = &prog->const_idx;
    if (si->cap == 0u || (idx + 1u) * 2u > si->cap || si->count != idx) {
        if (!sym_index_alloc(arena, si, prog->const_count)) { return; }
        for (uint32_t i = 0u; i < prog->const_count; i++) {
            sym_put_const(prog, si, i);
        }
    } else {
        sym_put_const(prog, si, idx);
    }
    si->count = prog->const_count;
}

static void prog_index_fn(RainArena *arena, Program *prog, uint32_t idx) {
    SymIndex *si = &prog->fn_idx;
    if (si->cap == 0u || (idx + 1u) * 2u > si->cap || si->count != idx) {
        if (!sym_index_alloc(arena, si, prog->fn_count)) { return; }
        for (uint32_t i = 0u; i < prog->fn_count; i++) {
            sym_put_fn(prog, si, i);
        }
    } else {
        sym_put_fn(prog, si, idx);
    }
    si->count = prog->fn_count;
}

void prog_rebuild_indexes(RainArena *arena, Program *prog) {
    assert(arena != NULL);
    assert(prog != NULL);
    prog->struct_idx = (SymIndex){NULL, 0u, 0u};
    prog->enum_idx = (SymIndex){NULL, 0u, 0u};
    prog->const_idx = (SymIndex){NULL, 0u, 0u};
    prog->fn_idx = (SymIndex){NULL, 0u, 0u};
    if (prog->struct_count > 0u) {
        prog_index_struct(arena, prog, prog->struct_count - 1u);
    }
    if (prog->enum_count > 0u) {
        prog_index_enum(arena, prog, prog->enum_count - 1u);
    }
    if (prog->const_count > 0u) {
        prog_index_const(arena, prog, prog->const_count - 1u);
    }
    if (prog->fn_count > 0u) {
        prog_index_fn(arena, prog, prog->fn_count - 1u);
    }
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
    uint32_t idx = prog->struct_count++;
    prog->structs[idx] = sd;
    prog_index_struct(arena, prog, idx);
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
    uint32_t idx = prog->enum_count++;
    prog->enums[idx] = ed;
    prog_index_enum(arena, prog, idx);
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
    uint32_t idx = prog->const_count++;
    prog->consts[idx] = cd;
    prog_index_const(arena, prog, idx);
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
    uint32_t idx = prog->fn_count++;
    prog->fns[idx] = fn;
    prog_index_fn(arena, prog, idx);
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

void diag_add_span(DiagList *dl, const char *code, uint32_t line, uint32_t col,
                   uint32_t end_line, uint32_t end_col, const char *msg, const char *hint) {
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
        entry->end_line = end_line > 0u ? end_line : line;
        entry->end_col = end_col > 0u ? end_col : col;
        strncpy(entry->message, msg, sizeof(entry->message) - 1);
        strncpy(entry->fix_hint, hint, sizeof(entry->fix_hint) - 1);
        dl->count += 1;
    }
}

void diag_add(DiagList *dl, const char *code, uint32_t line, uint32_t col,
              const char *msg, const char *hint) {
    diag_add_span(dl, code, line, col, line, col, msg, hint);
}

void diag_attach_edit(DiagList *dl, const char *title, uint32_t line, uint32_t col,
                      uint32_t end_line, uint32_t end_col, const char *replacement) {
    assert(dl != NULL);
    assert(title != NULL);
    assert(replacement != NULL);
    if (dl->count == 0u || dl->arena == NULL) { return; }
    Diag *entry = &dl->items[dl->count - 1u];
    uint32_t next_n = entry->edit_count + 1u;
    SuggestedEdit *arr = (SuggestedEdit *)arena_alloc(
        dl->arena, sizeof(SuggestedEdit) * (size_t)next_n);
    if (entry->edit_count > 0u && entry->edits != NULL) {
        memcpy(arr, entry->edits, sizeof(SuggestedEdit) * (size_t)entry->edit_count);
    }
    SuggestedEdit *ed = &arr[entry->edit_count];
    memset(ed, 0, sizeof(*ed));
    strncpy(ed->title, title, sizeof(ed->title) - 1u);
    strncpy(ed->safety, "behavior_preserving", sizeof(ed->safety) - 1u);
    ed->line = line;
    ed->col = col;
    ed->end_line = end_line;
    ed->end_col = end_col;
    strncpy(ed->replacement, replacement, sizeof(ed->replacement) - 1u);
    entry->edits = arr;
    entry->edit_count = next_n;
}

void proof_goal_init(ProofGoal *goal, const char *obligation) {
    assert(goal != NULL);
    assert(obligation != NULL);
    memset(goal, 0, sizeof(*goal));
    strncpy(goal->obligation, obligation, sizeof(goal->obligation) - 1u);
}

void proof_goal_add_est(ProofGoal *goal, const char *fact) {
    assert(goal != NULL);
    assert(fact != NULL);
    if (goal->established_count < RAIN_PROOF_FACT_MAX) {
        char *dst = goal->established[goal->established_count];
        strncpy(dst, fact, sizeof(goal->established[0]) - 1u);
        dst[sizeof(goal->established[0]) - 1u] = '\0';
        goal->established_count += 1u;
    }
}

void proof_goal_add_miss(ProofGoal *goal, const char *fact) {
    assert(goal != NULL);
    assert(fact != NULL);
    if (goal->missing_count < RAIN_PROOF_FACT_MAX) {
        char *dst = goal->missing[goal->missing_count];
        strncpy(dst, fact, sizeof(goal->missing[0]) - 1u);
        dst[sizeof(goal->missing[0]) - 1u] = '\0';
        goal->missing_count += 1u;
    }
}

void diag_add_proof(DiagList *dl, const char *code, uint32_t line, uint32_t col,
                    const char *msg, const char *hint, const ProofGoal *goal) {
    assert(dl != NULL);
    uint32_t before = dl->count;
    diag_add(dl, code, line, col, msg, hint);
    if (goal != NULL && dl->count > before && dl->arena != NULL) {
        ProofGoal *copy = (ProofGoal *)arena_alloc(dl->arena, sizeof(ProofGoal));
        memcpy(copy, goal, sizeof(ProofGoal));
        dl->items[before].proof = copy;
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

static void diag_print_proof_json(const ProofGoal *p) {
    assert(p != NULL);
    printf(",\"proof\":{\"obligation\":");
    json_print_string(p->obligation);
    printf(",\"established\":[");
    for (uint32_t i = 0u; i < p->established_count; i++) {
        if (i > 0u) { putchar(','); }
        json_print_string(p->established[i]);
    }
    printf("],\"missing\":[");
    for (uint32_t i = 0u; i < p->missing_count; i++) {
        if (i > 0u) { putchar(','); }
        json_print_string(p->missing[i]);
    }
    printf("]}");
}

static void diag_print_edits_json(const Diag *entry) {
    assert(entry != NULL);
    printf(",\"suggested_edits\":[");
    for (uint32_t i = 0u; i < entry->edit_count; i++) {
        const SuggestedEdit *ed = &entry->edits[i];
        if (i > 0u) { putchar(','); }
        printf("{\"title\":");
        json_print_string(ed->title);
        printf(",\"safety\":");
        json_print_string(ed->safety);
        printf(",\"line\":%u,\"col\":%u,\"end_line\":%u,\"end_col\":%u,\"replacement\":",
               ed->line, ed->col, ed->end_line, ed->end_col);
        json_print_string(ed->replacement);
        putchar('}');
    }
    putchar(']');
}

void diag_print_items(const DiagList *dl) {
    assert(dl != NULL);
    for (uint32_t index = 0; index < dl->count; index++) {
        const Diag *entry = &dl->items[index];
        uint32_t el = entry->end_line > 0u ? entry->end_line : entry->line;
        uint32_t ec = entry->end_col > 0u ? entry->end_col : entry->col;
        if (index > 0) {
            putchar(',');
        }
        printf("{\"code\":");
        json_print_string(entry->code);
        printf(",\"line\":%u,\"col\":%u,\"end_line\":%u,\"end_col\":%u,\"message\":",
               entry->line, entry->col, el, ec);
        json_print_string(entry->message);
        printf(",\"fix_hint\":");
        json_print_string(entry->fix_hint);
        if (entry->proof != NULL) {
            diag_print_proof_json(entry->proof);
        }
        if (entry->edit_count > 0u && entry->edits != NULL) {
            diag_print_edits_json(entry);
        }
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

static void diag_print_proof_text(const ProofGoal *p) {
    assert(p != NULL);
    fprintf(stderr, "  goal: %s", p->obligation);
    if (p->established_count > 0u) {
        fprintf(stderr, " | known: ");
        for (uint32_t i = 0u; i < p->established_count; i++) {
            fprintf(stderr, "%s%s", i > 0u ? ", " : "", p->established[i]);
        }
    }
    if (p->missing_count > 0u) {
        fprintf(stderr, " | missing: ");
        for (uint32_t i = 0u; i < p->missing_count; i++) {
            fprintf(stderr, "%s%s", i > 0u ? ", " : "", p->missing[i]);
        }
    }
    fputc('\n', stderr);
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
        if (entry->proof != NULL) {
            diag_print_proof_text(entry->proof);
        }
    }
}

StorageWidth storage_width_by_name(const char *name) {
    if (name == NULL) { return SW_NONE; }
    if (strcmp(name, "u8") == 0) { return SW_U8; }
    if (strcmp(name, "u16") == 0) { return SW_U16; }
    if (strcmp(name, "u32") == 0) { return SW_U32; }
    if (strcmp(name, "u64") == 0) { return SW_U64; }
    if (strcmp(name, "i8") == 0) { return SW_I8; }
    if (strcmp(name, "i16") == 0) { return SW_I16; }
    if (strcmp(name, "i32") == 0) { return SW_I32; }
    if (strcmp(name, "i64") == 0) { return SW_I64; }
    if (strcmp(name, "f32") == 0) { return SW_F32; }
    if (strcmp(name, "f64") == 0) { return SW_F64; }
    return SW_NONE;
}

StorageWidth wire_field_storage_width(const TypeRef *ty) {
    if (ty == NULL || ty->arg0 != NULL || ty->fn_sig != NULL) { return SW_NONE; }
    if (strcmp(ty->name, "Int") == 0) { return SW_I64; }
    if (strcmp(ty->name, "Float64") == 0) { return SW_F64; }
    return storage_width_by_name(ty->name);
}

bool is_storage_width_type(const TypeRef *ty) {
    if (ty == NULL || ty->arg0 != NULL || ty->fn_sig != NULL) { return false; }
    StorageWidth w = storage_width_by_name(ty->name);
    return w != SW_NONE && w != SW_I64 && w != SW_F64;
}

bool is_float_storage_width(StorageWidth w) {
    return w == SW_F32 || w == SW_F64;
}

bool is_int_scalar_type(const TypeRef *ty) {
    if (ty == NULL || ty->arg0 != NULL || ty->fn_sig != NULL) { return false; }
    if (strcmp(ty->name, "Int") == 0) { return true; }
    StorageWidth w = storage_width_by_name(ty->name);
    return w == SW_U8 || w == SW_U16 || w == SW_U32 || w == SW_U64 ||
           w == SW_I8 || w == SW_I16 || w == SW_I32 || w == SW_I64;
}

bool is_unsigned_int_type(const TypeRef *ty) {
    if (ty == NULL || ty->arg0 != NULL || ty->fn_sig != NULL) { return false; }
    StorageWidth w = storage_width_by_name(ty->name);
    return w == SW_U8 || w == SW_U16 || w == SW_U32 || w == SW_U64;
}

bool is_float_scalar_type(const TypeRef *ty) {
    if (ty == NULL || ty->arg0 != NULL || ty->fn_sig != NULL) { return false; }
    return strcmp(ty->name, "Float64") == 0 || strcmp(ty->name, "f64") == 0 ||
           strcmp(ty->name, "f32") == 0;
}

bool is_numeric_scalar_type(const TypeRef *ty) {
    return is_int_scalar_type(ty) || is_float_scalar_type(ty);
}

uint32_t int_scalar_bits(const TypeRef *ty) {
    if (ty == NULL) { return 64u; }
    StorageWidth w = wire_field_storage_width(ty);
    switch (w) {
        case SW_U8: case SW_I8: return 8u;
        case SW_U16: case SW_I16: return 16u;
        case SW_U32: case SW_I32: return 32u;
        default: return 64u;
    }
}

uint32_t storage_width_bytes(StorageWidth w) {
    switch (w) {
        case SW_U8: case SW_I8: return 1u;
        case SW_U16: case SW_I16: return 2u;
        case SW_U32: case SW_I32: case SW_F32: return 4u;
        case SW_U64: case SW_I64: case SW_F64: return 8u;
        default: return 0u;
    }
}

const char *storage_width_c_type(StorageWidth w) {
    switch (w) {
        case SW_U8: return "uint8_t";
        case SW_U16: return "uint16_t";
        case SW_U32: return "uint32_t";
        case SW_U64: return "uint64_t";
        case SW_I8: return "int8_t";
        case SW_I16: return "int16_t";
        case SW_I32: return "int32_t";
        case SW_I64: return "int64_t";
        case SW_F32: return "float";
        case SW_F64: return "double";
        default: return "int64_t";
    }
}

void storage_width_bounds128(StorageWidth w, rain_i128 *out_lo, rain_i128 *out_hi) {
    assert(out_lo != NULL);
    assert(out_hi != NULL);
    switch (w) {
        case SW_U8:  *out_lo = 0; *out_hi = 255; break;
        case SW_U16: *out_lo = 0; *out_hi = 65535; break;
        case SW_U32: *out_lo = 0; *out_hi = 4294967295LL; break;
        case SW_U64: *out_lo = 0; *out_hi = (rain_i128)UINT64_MAX; break;
        case SW_I8:  *out_lo = -128; *out_hi = 127; break;
        case SW_I16: *out_lo = -32768; *out_hi = 32767; break;
        case SW_I32: *out_lo = -2147483648LL; *out_hi = 2147483647LL; break;
        case SW_I64: *out_lo = (rain_i128)INT64_MIN; *out_hi = (rain_i128)INT64_MAX; break;
        default:     *out_lo = (rain_i128)INT64_MIN; *out_hi = (rain_i128)INT64_MAX; break;
    }
}

bool type_int_bounds128(const TypeRef *ty, rain_i128 *out_lo, rain_i128 *out_hi) {
    if (!is_int_scalar_type(ty)) { return false; }
    storage_width_bounds128(wire_field_storage_width(ty), out_lo, out_hi);
    return true;
}

void storage_width_bounds(StorageWidth w, int64_t *out_lo, int64_t *out_hi) {
    assert(out_lo != NULL);
    assert(out_hi != NULL);
    rain_i128 lo = 0;
    rain_i128 hi = 0;
    storage_width_bounds128(w, &lo, &hi);
    *out_lo = (lo < (rain_i128)INT64_MIN) ? INT64_MIN : (int64_t)lo;
    *out_hi = (hi > (rain_i128)INT64_MAX) ? INT64_MAX : (int64_t)hi;
}

void i128_to_str(rain_i128 v, char *buf, size_t cap) {
    assert(buf != NULL);
    assert(cap >= 2u);
    if (v == 0) {
        buf[0] = '0';
        buf[1] = '\0';
        return;
    }
    bool neg = (v < 0);
    unsigned __int128 mag = neg ? ((unsigned __int128)(-(v + 1)) + 1u) : (unsigned __int128)v;
    char rev[64];
    size_t n = 0u;
    while (mag > 0u && n < sizeof(rev)) {
        rev[n++] = (char)('0' + (unsigned)(mag % 10u));
        mag /= 10u;
    }
    size_t out = 0u;
    if (neg && out + 1u < cap) { buf[out++] = '-'; }
    while (n > 0u && out + 1u < cap) {
        buf[out++] = rev[--n];
    }
    buf[out] = '\0';
}

bool wire_type_byte_size(const Program *prog, const TypeRef *ty, uint32_t depth,
                         uint32_t *out_size) {
    assert(prog != NULL);
    assert(out_size != NULL);
    *out_size = 0u;
    if (ty == NULL || depth >= RAIN_WIRE_DEPTH_MAX) { return false; }
    if (is_array_type(ty)) {
        uint32_t alen = 0u;
        if (!array_type_has_len(ty, &alen) || alen == 0u || alen > RAIN_ARRAY_LEN_MAX) {
            return false;
        }
        uint32_t elem_sz = 0u;
        if (!wire_type_byte_size(prog, ty->arg0, depth + 1u, &elem_sz)) { return false; }
        uint64_t prod = (uint64_t)elem_sz * (uint64_t)alen;
        if (prod == 0u || prod > (uint64_t)RAIN_WIRE_SIZE_MAX) { return false; }
        *out_size = (uint32_t)prod;
        return true;
    }
    StorageWidth sw = wire_field_storage_width(ty);
    if (sw != SW_NONE) {
        *out_size = storage_width_bytes(sw);
        return *out_size > 0u;
    }
    const StructDef *sub = find_struct_def(prog, ty->name);
    return wire_struct_layout_ok(prog, sub, depth + 1u, out_size);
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
        uint32_t fsz = 0u;
        if (!wire_type_byte_size(prog, sd->fields[i].type_ref, depth, &fsz)) {
            return false;
        }
        total += (uint64_t)fsz;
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
        uint32_t fsz = 0u;
        (void)wire_type_byte_size(prog, sd->fields[i].type_ref, 0u, &fsz);
        off += fsz;
    }
    return false;
}

static uint32_t sha_rotr(uint32_t x, uint32_t n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_compress(uint32_t st[8], const uint8_t blk[64]) {
    static const uint32_t k[64] = {
        0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
        0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
        0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
        0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
        0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
        0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
        0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
        0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
        0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
        0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
        0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
    };
    uint32_t w[64];
    for (uint32_t i = 0u; i < 16u; i++) {
        w[i] = ((uint32_t)blk[i * 4u] << 24) | ((uint32_t)blk[i * 4u + 1u] << 16) |
               ((uint32_t)blk[i * 4u + 2u] << 8) | (uint32_t)blk[i * 4u + 3u];
    }
    for (uint32_t i = 16u; i < 64u; i++) {
        uint32_t s0 = sha_rotr(w[i - 15u], 7u) ^ sha_rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3);
        uint32_t s1 = sha_rotr(w[i - 2u], 17u) ^ sha_rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
    uint32_t e = st[4], f = st[5], g = st[6], h = st[7];
    for (uint32_t i = 0u; i < 64u; i++) {
        uint32_t s1 = sha_rotr(e, 6u) ^ sha_rotr(e, 11u) ^ sha_rotr(e, 25u);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = h + s1 + ch + k[i] + w[i];
        uint32_t s0 = sha_rotr(a, 2u) ^ sha_rotr(a, 13u) ^ sha_rotr(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = s0 + maj;
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d;
    st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

void rain_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]) {
    assert(out_hex != NULL);
    uint32_t st[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
    };
    size_t pos = 0u;
    while (pos + 64u <= len) {
        sha256_compress(st, data + pos);
        pos += 64u;
    }
    uint8_t tail[128];
    memset(tail, 0, sizeof(tail));
    size_t rem = len - pos;
    if (rem > 0u && data != NULL) { memcpy(tail, data + pos, rem); }
    tail[rem] = 0x80u;
    size_t total_blks = (rem + 9u <= 64u) ? 1u : 2u;
    uint64_t bits = (uint64_t)len * 8u;
    size_t len_off = total_blks * 64u - 8u;
    for (uint32_t i = 0u; i < 8u; i++) {
        tail[len_off + i] = (uint8_t)(bits >> (56u - i * 8u));
    }
    sha256_compress(st, tail);
    if (total_blks == 2u) { sha256_compress(st, tail + 64u); }
    static const char hex[] = "0123456789abcdef";
    for (uint32_t i = 0u; i < 8u; i++) {
        for (uint32_t n = 0u; n < 8u; n++) {
            out_hex[i * 8u + n] = hex[(st[i] >> (28u - n * 4u)) & 0xfu];
        }
    }
    out_hex[64] = '\0';
}
