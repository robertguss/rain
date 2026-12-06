#include "rainc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void diag_init(DiagList *dl) {
    dl->items = NULL;
    dl->count = 0;
    dl->cap = 0;
}

void diag_free(DiagList *dl) {
    free(dl->items);
    dl->items = NULL;
    dl->count = 0;
    dl->cap = 0;
}

void diag_add(DiagList *dl, const char *code, int line, int col, const char *msg, const char *hint) {
    if (dl->count == dl->cap) {
        dl->cap = dl->cap == 0 ? 16 : dl->cap * 2;
        dl->items = (Diag *)realloc(dl->items, dl->cap * sizeof(Diag));
    }
    Diag d;
    memset(&d, 0, sizeof(d));
    strncpy(d.code, code, 15);
    d.line = line;
    d.col = col;
    strncpy(d.message, msg, 255);
    strncpy(d.fix_hint, hint, 255);
    dl->items[dl->count++] = d;
}

static void print_json_escaped(const char *s) {
    putchar('"');
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') {
            putchar('\\');
            putchar(*s);
        } else if (*s == '\n') {
            fputs("\\n", stdout);
        } else {
            putchar(*s);
        }
    }
    putchar('"');
}

void diag_print_json(const DiagList *dl, const char *path) {
    printf("{\"file\":");
    print_json_escaped(path);
    printf(",\"ok\":%s,\"diagnostics\":[", dl->count == 0 ? "true" : "false");
    for (size_t i = 0; i < dl->count; i++) {
        const Diag *d = &dl->items[i];
        if (i > 0) putchar(',');
        printf("{\"code\":");
        print_json_escaped(d->code);
        printf(",\"line\":%d,\"col\":%d,\"message\":", d->line, d->col);
        print_json_escaped(d->message);
        printf(",\"fix_hint\":");
        print_json_escaped(d->fix_hint);
        putchar('}');
    }
    printf("]}\n");
}

void diag_print_text(const DiagList *dl, const char *path) {
    if (dl->count == 0) {
        printf("OK %s\n", path);
        return;
    }
    for (size_t i = 0; i < dl->count; i++) {
        const Diag *d = &dl->items[i];
        fprintf(stderr, "%s:%d:%d: %s: %s (hint: %s)\n", path, d->line, d->col, d->code, d->message, d->fix_hint);
    }
}

static char *read_all(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 0) {
        fclose(fp);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[got] = '\0';
    *out_len = got;
    return buf;
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: rainc check [--json] FILE | rainc emit-c FILE -o OUT.c\n");
        return 2;
    }
    const char *cmd = argv[1];
    bool as_json = false;
    const char *src_path = NULL;
    const char *out_c = NULL;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--json") == 0) {
            as_json = true;
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
            out_c = argv[++i];
        } else {
            src_path = argv[i];
        }
    }
    if (!src_path) {
        fprintf(stderr, "missing input FILE\n");
        return 2;
    }
    size_t len = 0;
    char *src = read_all(src_path, &len);
    if (!src) {
        fprintf(stderr, "cannot read %s\n", src_path);
        return 2;
    }
    DiagList dl;
    diag_init(&dl);
    size_t tcnt = 0;
    Token *toks = lex_source(src, len, &tcnt, &dl);
    Program *prog = NULL;
    if (dl.count == 0) {
        prog = parse_tokens(toks, tcnt, &dl);
    }
    if (dl.count == 0 && prog) {
        check_program(prog, &dl);
    }
    if (strcmp(cmd, "emit-c") == 0 && dl.count == 0 && prog) {
        if (!out_c) {
            diag_add(&dl, "R901", 1, 1, "missing -o OUT.c", "pass -o /path/to/out.c");
        } else {
            emit_c17(prog, out_c, &dl);
        }
    }
    if (as_json) {
        diag_print_json(&dl, src_path);
    } else if (strcmp(cmd, "check") == 0 || dl.count > 0) {
        diag_print_text(&dl, src_path);
    }
    int rc = dl.count == 0 ? 0 : 1;
    free(toks);
    free(src);
    diag_free(&dl);
    return rc;
}
