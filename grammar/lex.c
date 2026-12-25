#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rain.tab.h"

static const char *g_src = NULL;
static size_t g_pos = 0;
static size_t g_len = 0;
static uint32_t g_line = 1u;

typedef struct {
    const char *word;
    int tok;
} KwEntry;

static const KwEntry KEYWORDS[] = {
    {"module", KW_MODULE},
    {"import", KW_IMPORT},
    {"pub", KW_PUB},
    {"value", KW_VALUE},
    {"linear", KW_LINEAR},
    {"arena", KW_ARENA},
    {"struct", KW_STRUCT},
    {"enum", KW_ENUM},
    {"const", KW_CONST},
    {"trait", KW_TRAIT},
    {"impl", KW_IMPL},
    {"for", KW_FOR},
    {"in", KW_IN},
    {"derive", KW_DERIVE},
    {"extern", KW_EXTERN},
    {"export", KW_EXPORT},
    {"fn", KW_FN},
    {"test", KW_TEST},
    {"let", KW_LET},
    {"var", KW_VAR},
    {"if", KW_IF},
    {"else", KW_ELSE},
    {"while", KW_WHILE},
    {"break", KW_BREAK},
    {"continue", KW_CONTINUE},
    {"match", KW_MATCH},
    {"return", KW_RETURN},
    {"try", KW_TRY},
    {"with", KW_WITH},
    {"close", KW_CLOSE},
    {"defer", KW_DEFER},
    {"errdefer", KW_ERRDEFER},
    {"when", KW_WHEN},
    {"cown", KW_COWN},
    {"retry", KW_RETRY},
    {"yield", KW_YIELD},
    {"isolate", KW_ISOLATE},
    {"handle", KW_HANDLE},
    {"scope", KW_SCOPE},
    {"spawn", KW_SPAWN},
    {"read", KW_READ},
    {"inout", KW_INOUT},
    {"take", KW_TAKE},
    {"ok", KW_OK},
    {"err", KW_ERR},
    {"true", KW_TRUE},
    {"false", KW_FALSE},
    {"and", KW_AND},
    {"or", KW_OR},
    {"not", KW_NOT},
    {NULL, 0},
};

static int lookup_kw(const char *s, size_t n) {
    for (size_t i = 0u; KEYWORDS[i].word != NULL; i++) {
        if (strlen(KEYWORDS[i].word) == n && memcmp(KEYWORDS[i].word, s, n) == 0) {
            return KEYWORDS[i].tok;
        }
    }
    return 0;
}

static int lex_punct(unsigned char c) {
    if (c == '+' && g_pos + 2u < g_len && g_src[g_pos + 1] == '%' && g_src[g_pos + 2] == '=') {
        g_pos += 3u;
        return PLUS_WRAP_EQ;
    }
    if (c == '-' && g_pos + 2u < g_len && g_src[g_pos + 1] == '%' && g_src[g_pos + 2] == '=') {
        g_pos += 3u;
        return MINUS_WRAP_EQ;
    }
    static const struct { char a; char b; int tok; } two[] = {
        {'-', '>', ARROW}, {'=', '>', FAT_ARROW}, {'=', '=', EQEQ}, {'!', '=', BANGEQ},
        {'<', '=', LE}, {'>', '=', GE}, {'<', '<', SHL}, {'>', '>', SHR},
        {'+', '=', PLUSEQ}, {'-', '=', MINUSEQ}, {'+', '%', PLUS_WRAP},
        {'-', '%', MINUS_WRAP}, {'*', '%', STAR_WRAP}, {'.', '.', DOTDOT}
    };
    if (g_pos + 1u < g_len) {
        for (size_t i = 0u; i < sizeof(two) / sizeof(two[0]); i++) {
            if ((char)c == two[i].a && g_src[g_pos + 1] == two[i].b) {
                g_pos += 2u;
                return two[i].tok;
            }
        }
    }
    if (strchr("{}()[],:;.=<>+-*/%&|^~", (int)c) != NULL) {
        g_pos++;
        return (int)c;
    }
    return 0;
}

static int lex_char_or_str(unsigned char c) {
    if (c == '\'') {
        g_pos++;
        if (g_pos >= g_len || g_src[g_pos] == '\'' || (unsigned char)g_src[g_pos] < 0x20) {
            return ILLEGAL;
        }
        if (g_src[g_pos] == '\\') {
            g_pos++;
            if (g_pos >= g_len) { return ILLEGAL; }
            char ce = g_src[g_pos];
            if (strchr("ntr\\'\"0", (int)ce) == NULL) { return ILLEGAL; }
        }
        g_pos++;
        if (g_pos >= g_len || g_src[g_pos] != '\'') { return ILLEGAL; }
        g_pos++;
        return CHAR_LIT;
    }
    size_t start = g_pos++;
    while (g_pos < g_len && g_src[g_pos] != '"') {
        unsigned char sc = (unsigned char)g_src[g_pos];
        if (sc == '\n' || sc == '\r' || (sc < 0x20 && sc != '\t')) {
            fprintf(stderr, "line %u: raw control char in string\n", g_line);
            return ILLEGAL;
        }
        if (sc == '\\') {
            g_pos++;
            if (g_pos >= g_len || strchr("ntr\\'\"0", (int)g_src[g_pos]) == NULL) {
                return ILLEGAL;
            }
        }
        g_pos++;
    }
    if (g_pos >= g_len || g_pos - start > 65537u) { return ILLEGAL; }
    g_pos++;
    yylval.span.ptr = g_src + start;
    yylval.span.len = g_pos - start;
    return STR_LIT;
}

static int lex_hex_lit(void) {
    g_pos += 2u;
    size_t dstart = g_pos;
    uint64_t val = 0u;
    bool ovf = false;
    while (g_pos < g_len && isxdigit((unsigned char)g_src[g_pos])) {
        unsigned char hc = (unsigned char)g_src[g_pos];
        uint64_t d = isdigit(hc) ? (uint64_t)(hc - '0')
                                 : (uint64_t)(10 + (tolower(hc) - 'a'));
        uint64_t sc = 0u;
        if (__builtin_mul_overflow(val, 16u, &sc) ||
            __builtin_add_overflow(sc, d, &val)) {
            ovf = true;
        }
        g_pos++;
    }
    if (g_pos == dstart || ovf) { return ILLEGAL; }
    if (g_pos < g_len && (isalnum((unsigned char)g_src[g_pos]) || g_src[g_pos] == '_')) {
        return ILLEGAL;
    }
    return INT_LIT;
}

static int lex_num_or_ident(unsigned char c) {
    if (isdigit(c)) {
        if (c == '0' && g_pos + 1u < g_len &&
            (g_src[g_pos + 1u] == 'x' || g_src[g_pos + 1u] == 'X')) {
            return lex_hex_lit();
        }
        size_t num_start = g_pos;
        uint64_t val = 0u;
        bool ovf = false;
        while (g_pos < g_len && isdigit((unsigned char)g_src[g_pos])) {
            uint64_t sc = 0u;
            uint64_t d = (uint64_t)(g_src[g_pos] - '0');
            if (__builtin_mul_overflow(val, 10u, &sc) ||
                __builtin_add_overflow(sc, d, &val)) {
                ovf = true;
            }
            g_pos++;
        }
        bool is_flt = false;
        if (g_pos + 1u < g_len && g_src[g_pos] == '.' && isdigit((unsigned char)g_src[g_pos + 1])) {
            is_flt = true;
            g_pos++;
            while (g_pos < g_len && isdigit((unsigned char)g_src[g_pos])) { g_pos++; }
        }
        if (g_pos < g_len && (g_src[g_pos] == 'e' || g_src[g_pos] == 'E')) {
            is_flt = true;
            g_pos++;
            if (g_pos < g_len && (g_src[g_pos] == '+' || g_src[g_pos] == '-')) { g_pos++; }
            if (g_pos >= g_len || !isdigit((unsigned char)g_src[g_pos])) { return ILLEGAL; }
            while (g_pos < g_len && isdigit((unsigned char)g_src[g_pos])) { g_pos++; }
        }
        if (is_flt) {
            char buf[128];
            size_t len = g_pos - num_start;
            if (len >= sizeof(buf)) { return ILLEGAL; }
            memcpy(buf, g_src + num_start, len);
            buf[len] = '\0';
            char *end = NULL;
            double value = strtod(buf, &end);
            return end == buf + len && isfinite(value) ? FLOAT_LIT : ILLEGAL;
        }
        if (ovf) { return ILLEGAL; }
        return INT_LIT;
    }
    size_t start = g_pos;
    while (g_pos < g_len && (isalnum((unsigned char)g_src[g_pos]) || g_src[g_pos] == '_')) {
        g_pos++;
    }
    size_t n = g_pos - start;
    if (n >= 64u) { return ILLEGAL; }
    if (n == 1u && g_src[start] == '_') { return UNDERSCORE; }
    int kw = lookup_kw(g_src + start, n);
    if (kw != 0) { return kw; }
    if ((n == 3u && memcmp(g_src + start, "Int", 3u) == 0) ||
        (n == 7u && memcmp(g_src + start, "Float64", 7u) == 0)) {
        return KW_SCALAR_UPPER;
    }
    if (isupper((unsigned char)g_src[start])) { return UPPER_IDENT; }
    yylval.span.ptr = g_src + start;
    yylval.span.len = n;
    return LOWER_IDENT;
}

int yylex(void) {
    while (g_pos < g_len) {
        unsigned char c = (unsigned char)g_src[g_pos];
        if (c == '\n') { g_line++; g_pos++; continue; }
        if (c == ' ' || c == '\t' || c == '\r') { g_pos++; continue; }
        if (c == '#' || (c == '-' && g_pos + 1u < g_len && g_src[g_pos + 1] == '-')) {
            fprintf(stderr, "line %u: comments are forbidden\n", g_line);
            return ILLEGAL;
        }
        if (c == '/' && g_pos + 1u < g_len && g_src[g_pos + 1] == '/') {
            g_pos += 2u;
            while (g_pos < g_len && g_src[g_pos] != '\n') { g_pos++; }
            continue;
        }
        if (c == '/' && g_pos + 1u < g_len && g_src[g_pos + 1] == '*') {
            fprintf(stderr, "line %u: block comments are unsupported\n", g_line);
            return ILLEGAL;
        }
        int pt = lex_punct(c);
        if (pt != 0) { return pt; }
        if (c == '\'' || c == '"') { return lex_char_or_str(c); }
        if (isdigit(c) || isalpha(c) || c == '_') { return lex_num_or_ident(c); }
        fprintf(stderr, "line %u: unexpected byte 0x%02x\n", g_line, c);
        return ILLEGAL;
    }
    return 0;
}

int yyparse(void);

int main(int argc, char **argv) {
    if (argc != 2) {
        fprintf(stderr, "usage: rain-grammar FILE\n");
        return 2;
    }
    FILE *fp = fopen(argv[1], "rb");
    if (!fp) {
        fprintf(stderr, "cannot open %s\n", argv[1]);
        return 2;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 0) {
        fclose(fp);
        return 2;
    }
    char *buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(fp);
        return 2;
    }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    fclose(fp);
    buf[got] = '\0';
    g_src = buf;
    g_pos = 0;
    g_len = got;
    g_line = 1;
    int rc = yyparse();
    free(buf);
    return rc;
}
