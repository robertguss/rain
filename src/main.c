#include "rainc.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    const char *cmd;
    const char *src_path;
    const char *out_c_path;
    bool as_json;
} CliArgs;

static bool parse_cli_args(int argc, char **argv, CliArgs *out) {
    assert(out != NULL);
    memset(out, 0, sizeof(*out));
    if (argc < 3) {
        fprintf(stderr, "usage: rainc check [--json] FILE | rainc emit-c FILE -o OUT.c\n");
        return false;
    }
    out->cmd = argv[1];
    for (int index = 2; index < argc; index++) {
        if (strcmp(argv[index], "--json") == 0) {
            out->as_json = true;
        } else if (strcmp(argv[index], "-o") == 0 && index + 1 < argc) {
            out->out_c_path = argv[index + 1];
            index += 1;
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

static void run_pipeline(RainArena *arena, const CliArgs *cli, const char *source,
                         size_t source_len, DiagList *dl) {
    assert(arena != NULL);
    assert(cli != NULL);
    assert(dl != NULL);
    uint32_t token_count = 0;
    Token *tokens = lex_source(arena, source, source_len, &token_count, dl);
    assert(tokens != NULL);
    assert(token_count >= 1u);
    Program *prog = NULL;
    if (dl->count == 0) {
        prog = parse_tokens(arena, tokens, token_count, dl);
    }
    if (dl->count == 0 && prog != NULL) {
        check_program(arena, prog, dl);
    }
    if (strcmp(cli->cmd, "emit-c") == 0 && dl->count == 0 && prog != NULL) {
        if (cli->out_c_path == NULL) {
            diag_add(dl, "R901", 1u, 1u, "missing -o OUT.c", "pass -o /path/to/out.c");
        } else {
            (void)emit_c17(prog, cli->out_c_path, dl);
        }
    }
}

int main(int argc, char **argv) {
    CliArgs cli;
    if (!parse_cli_args(argc, argv, &cli)) {
        return 2;
    }
    RainArena arena;
    if (!arena_init(&arena, RAIN_ARENA_CAP_BYTES)) {
        fprintf(stderr, "cannot allocate compiler arena\n");
        return 2;
    }
    size_t source_len = 0;
    char *source = read_source_into_arena(&arena, cli.src_path, &source_len);
    if (source == NULL) {
        fprintf(stderr, "cannot read %s\n", cli.src_path);
        arena_destroy(&arena);
        return 2;
    }
    DiagList dl;
    diag_init(&dl, &arena);
    run_pipeline(&arena, &cli, source, source_len, &dl);
    if (cli.as_json) {
        diag_print_json(&dl, cli.src_path);
    } else if (strcmp(cli.cmd, "check") == 0 || dl.count > 0) {
        diag_print_text(&dl, cli.src_path);
    }
    int exit_code = dl.count == 0 ? 0 : 1;
    arena_destroy(&arena);
    return exit_code;
}
