#include "rainc.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *cmd;
    const char *src_path;
    const char *out_path;
    const char *emit_header_path;
    const char *emit_certs_path;
    const char **ifaces;
    uint32_t iface_count;
    EmitMode emit_mode;
    bool as_json;
    bool forbid_comments;
    bool emit_lines;
    bool target_wasm;
} CliArgs;

static bool parse_cli_args(RainArena *arena, int argc, char **argv, CliArgs *out) {
    assert(arena != NULL);
    assert(out != NULL);
    memset(out, 0, sizeof(*out));
    if (argc < 3) {
        fprintf(stderr, "usage: rainc check|inspect|iface|emit-c [--json] [-I IFACE]"
                        " [--mode obj|bin|test|lib] [--emit-header H] [--emit-certs OUT]"
                        " FILE [-o OUT]\n");
        return false;
    }
    out->cmd = argv[1];
    uint32_t uargc = (uint32_t)argc;
    out->ifaces = (const char **)arena_alloc(arena, sizeof(const char *) * (size_t)uargc);
    for (uint32_t index = 2u; index < uargc; index++) {
        if (strcmp(argv[index], "--json") == 0) {
            out->as_json = true;
        } else if (strcmp(argv[index], "--forbid-comments") == 0) {
            out->forbid_comments = true;
        } else if (strcmp(argv[index], "--emit-lines") == 0) {
            out->emit_lines = true;
        } else if (strcmp(argv[index], "-o") == 0 && index + 1u < uargc) {
            out->out_path = argv[++index];
        } else if (strcmp(argv[index], "--emit-header") == 0 && index + 1u < uargc) {
            out->emit_header_path = argv[++index];
        } else if (strcmp(argv[index], "--emit-certs") == 0 && index + 1u < uargc) {
            out->emit_certs_path = argv[++index];
        } else if (strcmp(argv[index], "-I") == 0 && index + 1u < uargc) {
            out->ifaces[out->iface_count++] = argv[++index];
        } else if (strcmp(argv[index], "--target") == 0 && index + 1u < uargc) {
            const char *t = argv[++index];
            out->target_wasm = (strncmp(t, "wasm32", 6u) == 0);
        } else if (strcmp(argv[index], "--mode") == 0 && index + 1u < uargc) {
            const char *m = argv[++index];
            if (strcmp(m, "obj") == 0) { out->emit_mode = EMIT_OBJ; }
            else if (strcmp(m, "test") == 0) { out->emit_mode = EMIT_TEST; }
            else if (strcmp(m, "lib") == 0) { out->emit_mode = EMIT_LIB; }
            else { out->emit_mode = EMIT_BIN; }
        } else {
            out->src_path = argv[index];
        }
    }
    if (out->src_path == NULL) {
        fprintf(stderr, "missing input FILE\n");
        return false;
    }
    return true;
}

static char *read_source_into_arena(RainArena *arena, const char *path, size_t *out_len) {
    assert(arena != NULL);
    assert(path != NULL);
    assert(out_len != NULL);
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long size_signed = ftell(fp);
    if (size_signed < 0 || (size_t)size_signed > RAIN_SOURCE_BYTES_MAX) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);
    size_t size_bytes = (size_t)size_signed;
    char *buffer = (char *)arena_alloc(arena, size_bytes + 1u);
    size_t read_bytes = fread(buffer, 1, size_bytes, fp);
    fclose(fp);
    buffer[read_bytes] = '\0';
    *out_len = read_bytes;
    assert(read_bytes <= RAIN_SOURCE_BYTES_MAX);
    return buffer;
}

typedef struct {
    uint32_t physical;
    uint32_t original;
} SourceLine;

static bool read_map_number(char **p, uint32_t *out) {
    uint32_t n = 0u;
    char *s = *p;
    if (*s < '0' || *s > '9') { return false; }
    while (*s >= '0' && *s <= '9') {
        uint32_t digit = (uint32_t)(*s++ - '0');
        if (n > ((uint32_t)RAIN_SOURCE_BYTES_MAX - digit) / 10u) { return false; }
        n = n * 10u + digit;
    }
    if (*s != '\n' || n == 0u) { return false; }
    *p = s + 1;
    *out = n;
    return true;
}

static bool decode_source_map(RainArena *arena, char **src, size_t *len,
                              SourceLine **lines, uint32_t *count, uint32_t *cap,
                              const char **path, const char **origin) {
    if (**src != '@') { return true; }
    char *p = *src + 1;
    char *end = *src + *len;
    uint32_t n = 0u;
    if (!read_map_number(&p, &n) || (size_t)(end - p) <= n || p[n] != '\n') { return false; }
    *path = p;
    p[n] = '\0';
    p += n + 1u;
    if ((size_t)(end - p) >= 3u && memcmp(p, "@1\n", 3u) == 0) { *origin = *path; }
    *src = p;
    *len = (size_t)(end - p);
    for (uint32_t physical = 1u; p < end; physical++) {
        if (*p == '@') {
            char *marker = p++;
            if (!read_map_number(&p, &n)) { return false; }
            if (*count >= *cap) {
                SourceLine *next = (SourceLine *)arena_grow_array(
                    arena, *lines, *count, cap, sizeof(SourceLine), RAIN_TABLE_HARD_MAX);
                if (next == NULL) { return false; }
                *lines = next;
            }
            (*lines)[(*count)++] = (SourceLine){physical + 1u, n};
            memset(marker, ' ', (size_t)(p - marker) - 1u);
        } else {
            while (p < end && *p != '\n') { p++; }
            if (p < end) { p++; }
        }
    }
    return true;
}

static Program *parse_iface_source(RainArena *arena, char *src, size_t len, const char *path,
                                   const char **origin, DiagList *dl) {
    SourceLine *lines = NULL;
    uint32_t count = 0u;
    uint32_t cap = 0u;
    if (!decode_source_map(arena, &src, &len, &lines, &count, &cap, &path, origin)) {
        diag_add(dl, "R401", 1u, 1u, "invalid interface source map", "regenerate the interface");
        return NULL;
    }
    uint32_t nt = 0u;
    Token *tokens = lex_source(arena, src, len, &nt, dl, false);
    if (dl->count != 0u) { return NULL; }
    uint32_t m = 0u;
    for (uint32_t t = 0u; t < nt; t++) {
        uint32_t line = tokens[t].line;
        while (m < count && lines[m].physical <= line) { m++; }
        if (m > 0u) { tokens[t].line = lines[m - 1u].original + line - lines[m - 1u].physical; }
    }
    Program *iface = parse_tokens_iface(arena, tokens, nt, dl);
    if (iface != NULL) {
        for (uint32_t f = 0u; f < iface->fn_count; f++) { iface->fns[f].debug_path = path; }
    }
    return iface;
}

static void hash_origin_file(RainArena *arena, const char *origin, char out_hex[65]) {
    out_hex[0] = '\0';
    if (origin == NULL || origin[0] == '\0') { return; }
    size_t mark = arena->offset_bytes;
    size_t olen = 0u;
    char *obuf = read_source_into_arena(arena, origin, &olen);
    if (obuf != NULL) { rain_sha256_hex((const uint8_t *)obuf, olen, out_hex); }
    arena->offset_bytes = mark;
}

static void load_ifaces(RainArena *arena, Program *prog, const CliArgs *cli, DiagList *dl) {
    const char **loaded = NULL;
    if (cli->iface_count > 0u) {
        loaded = (const char **)arena_alloc(
            arena, sizeof(const char *) * (size_t)cli->iface_count);
        prog->loaded_mod_shas = (LoadedModSha *)arena_alloc(
            arena, sizeof(LoadedModSha) * (size_t)cli->iface_count);
    }
    uint32_t loaded_count = 0u;
    for (uint32_t i = 0u; i < cli->iface_count; i++) {
        size_t ilen = 0u;
        char *isrc = read_source_into_arena(arena, cli->ifaces[i], &ilen);
        if (isrc == NULL) {
            diag_add(dl, "R401", 1u, 1u, "cannot read imported interface file",
                     "verify imported module exists");
            return;
        }
        const char *origin = NULL;
        Program *iface = parse_iface_source(arena, isrc, ilen, cli->ifaces[i], &origin, dl);
        if (dl->count != 0u || iface == NULL) { return; }
        for (uint32_t j = 0u; j < loaded_count; j++) {
            if (strcmp(loaded[j], iface->module_name) == 0) {
                char msg[160];
                snprintf(msg, sizeof(msg),
                         "duplicate imported module name '%s' across distinct files",
                         iface->module_name);
                diag_add(dl, "R401", 1u, 1u, msg,
                         "rename one of the colliding modules so module names are unique");
                return;
            }
        }
        loaded[loaded_count++] = iface->module_name;
        LoadedModSha *ms = &prog->loaded_mod_shas[prog->loaded_mod_sha_count++];
        snprintf(ms->module_name, sizeof(ms->module_name), "%s", iface->module_name);
        hash_origin_file(arena, origin, ms->sha256);
        merge_imported_iface(arena, prog, iface, dl);
        if (dl->count != 0u) { return; }
        for (uint32_t m = 0u; m < prog->import_count; m++) {
            if (strcmp(prog->imports[m], iface->module_name) == 0) {
                prog->import_sources[m] = origin;
                break;
            }
        }
    }
}

static void print_ffi_symbols_json(const Program *prog) {
    assert(prog != NULL);
    fputc('[', stdout);
    bool first = true;
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (!fn->is_extern || (fn->effects & EFF_FFI) == 0u) { continue; }
        if (!first) { fputc(',', stdout); }
        first = false;
        json_print_string(fn->name);
    }
    fputs("]\n", stdout);
}

static void print_export_symbols_json(const Program *prog) {
    assert(prog != NULL);
    fputc('[', stdout);
    bool first = true;
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        const FnDef *fn = &prog->fns[i];
        if (!fn->is_export || fn->is_extern) { continue; }
        if (!first) { fputc(',', stdout); }
        first = false;
        json_print_string(fn->name);
    }
    fputs("]\n", stdout);
}

static void run_pipeline(RainArena *arena, const CliArgs *cli, const char *source,
                         size_t source_len, DiagList *dl) {
    assert(arena != NULL);
    assert(cli != NULL);
    assert(dl != NULL);
    uint32_t token_count = 0u;
    Token *tokens = lex_source(arena, source, source_len, &token_count, dl, cli->forbid_comments);
    assert(tokens != NULL);
    assert(token_count >= 1u);
    Program *prog = NULL;
    if (dl->count == 0u) {
        prog = parse_tokens(arena, tokens, token_count, dl);
        if (prog != NULL) {
            rain_sha256_hex((const uint8_t *)source, source_len, prog->source_sha256);
        }
    }
    if (strcmp(cli->cmd, "ffi-symbols") == 0) {
        if (dl->count == 0u && prog != NULL) { print_ffi_symbols_json(prog); }
        return;
    }
    if (strcmp(cli->cmd, "export-symbols") == 0) {
        if (dl->count == 0u && prog != NULL) { print_export_symbols_json(prog); }
        return;
    }
    if (dl->count == 0u && prog != NULL) {
        prog->is_lib_module = (cli->emit_mode == EMIT_OBJ);
        prog->target_wasm = cli->target_wasm;
        load_ifaces(arena, prog, cli, dl);
    }
    if (strcmp(cli->cmd, "iface") == 0 && dl->count == 0u && prog != NULL) {
        eval_module_consts(arena, prog, dl);
        if (dl->count == 0u) {
            compute_sync_callgraph(arena, prog);
            (void)emit_iface(prog, cli->out_path, cli->emit_lines ? cli->src_path : NULL, dl);
        }
        return;
    }
    bool inspect = strcmp(cli->cmd, "inspect") == 0;
    Program surface = {0};
    if (inspect && prog != NULL) {
        surface = *prog;
        surface.struct_idx = (SymIndex){NULL, 0u, 0u};
        surface.enum_idx = (SymIndex){NULL, 0u, 0u};
        surface.const_idx = (SymIndex){NULL, 0u, 0u};
        surface.fn_idx = (SymIndex){NULL, 0u, 0u};
    }
    if (dl->count == 0u && prog != NULL) {
        check_program(arena, prog, cli->emit_certs_path, dl);
    }
    if (inspect) {
        inspect_print_json(&surface, prog, tokens, token_count, dl, cli->src_path);
    }
    if (strcmp(cli->cmd, "emit-c") == 0 && dl->count == 0u && prog != NULL) {
        if (cli->out_path == NULL) {
            diag_add(dl, "R901", 1u, 1u, "missing -o OUT.c", "pass -o /path/to/out.c");
        } else {
            (void)emit_c17(arena, prog, cli->out_path, cli->emit_mode, cli->src_path,
                           cli->emit_lines, dl);
            if (dl->count == 0u && cli->emit_header_path != NULL) {
                (void)emit_c_header(arena, prog, cli->emit_header_path, dl);
            }
        }
    }
}

int main(int argc, char **argv) {
    RainArena arena;
    if (!arena_init(&arena, RAIN_ARENA_CAP_BYTES)) {
        fprintf(stderr, "cannot allocate compiler arena\n");
        return 2;
    }
    CliArgs cli;
    if (!parse_cli_args(&arena, argc, argv, &cli)) {
        arena_destroy(&arena);
        return 2;
    }
    size_t source_len = 0u;
    DiagList dl;
    diag_init(&dl, &arena);
    char *source = read_source_into_arena(&arena, cli.src_path, &source_len);
    if (source == NULL) {
        if (strcmp(cli.cmd, "inspect") == 0) {
            diag_add(&dl, "R901", 1u, 1u, "cannot read source or source exceeds 4 MiB",
                     "check the source path, permissions and file size");
            inspect_print_json(NULL, NULL, NULL, 0u, &dl, cli.src_path);
            arena_destroy(&arena);
            return 1;
        }
        fprintf(stderr, "cannot read %s\n", cli.src_path);
        arena_destroy(&arena);
        return 2;
    }
    run_pipeline(&arena, &cli, source, source_len, &dl);
    if (strcmp(cli.cmd, "inspect") != 0) {
        if (cli.as_json) {
            diag_print_json(&dl, cli.src_path);
        } else if (strcmp(cli.cmd, "check") == 0 || dl.count > 0u) {
            diag_print_text(&dl, cli.src_path);
        }
    }
    int exit_code = dl.count == 0u ? 0 : 1;
    arena_destroy(&arena);
    return exit_code;
}
