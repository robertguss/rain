#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "rain.tab.h"

static const char *g_src = NULL;
static size_t g_pos = 0;
static size_t g_len = 0;
static int g_line = 1;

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
    {"extern", KW_EXTERN},
    {"fn", KW_FN},
    {"test", KW_TEST},
    {"let", KW_LET},
    {"var", KW_VAR},
    {"if", KW_IF},
    {"else", KW_ELSE},
    {"while", KW_WHILE},
    {"match", KW_MATCH},
    {"return", KW_RETURN},
    {"try", KW_TRY},
    {"with", KW_WITH},
    {"close", KW_CLOSE},
    {"defer", KW_DEFER},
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
    for (int i = 0; KEYWORDS[i].word != NULL; i++) {
        if (strlen(KEYWORDS[i].word) == n && memcmp(KEYWORDS[i].word, s, n) == 0) {
            return KEYWORDS[i].tok;
        }
    }
    return 0;
}

int yylex(void) {
    while (g_pos < g_len) {
        unsigned char c = (unsigned char)g_src[g_pos];
        if (c == '\n') {
            g_line++;
            g_pos++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            g_pos++;
            continue;
        }
        if (c == '#') {
            fprintf(stderr, "line %d: comments are forbidden\n", g_line);
            return ILLEGAL;
        }
        if (c == '/' && g_pos + 1 < g_len && g_src[g_pos + 1] == '/') {
            g_pos += 2;
            while (g_pos < g_len && g_src[g_pos] != '\n') {
                g_pos++;
            }
            continue;
        }
        if (c == '/' && g_pos + 1 < g_len && g_src[g_pos + 1] == '*') {
            fprintf(stderr, "line %d: block comments are unsupported\n", g_line);
            return ILLEGAL;
        }
        if (c == '-' && g_pos + 1 < g_len && g_src[g_pos + 1] == '-') {
            fprintf(stderr, "line %d: comments are forbidden\n", g_line);
            return ILLEGAL;
        }
        if (c == '+' && g_pos + 2 < g_len && g_src[g_pos + 1] == '%' && g_src[g_pos + 2] == '=') {
            g_pos += 3;
            return PLUS_WRAP_EQ;
        }
        if (c == '-' && g_pos + 2 < g_len && g_src[g_pos + 1] == '%' && g_src[g_pos + 2] == '=') {
            g_pos += 3;
            return MINUS_WRAP_EQ;
        }
        if (c == '-' && g_pos + 1 < g_len && g_src[g_pos + 1] == '>') {
            g_pos += 2;
            return ARROW;
        }
        if (c == '=' && g_pos + 1 < g_len && g_src[g_pos + 1] == '>') {
            g_pos += 2;
            return FAT_ARROW;
        }
        if (c == '=' && g_pos + 1 < g_len && g_src[g_pos + 1] == '=') {
            g_pos += 2;
            return EQEQ;
        }
        if (c == '!' && g_pos + 1 < g_len && g_src[g_pos + 1] == '=') {
            g_pos += 2;
            return BANGEQ;
        }
        if (c == '<' && g_pos + 1 < g_len && g_src[g_pos + 1] == '=') {
            g_pos += 2;
            return LE;
        }
        if (c == '>' && g_pos + 1 < g_len && g_src[g_pos + 1] == '=') {
            g_pos += 2;
            return GE;
        }
        if (c == '<' && g_pos + 1 < g_len && g_src[g_pos + 1] == '<') {
            g_pos += 2;
            return SHL;
        }
        if (c == '>' && g_pos + 1 < g_len && g_src[g_pos + 1] == '>') {
            g_pos += 2;
            return SHR;
        }
        if (c == '+' && g_pos + 1 < g_len && g_src[g_pos + 1] == '=') {
            g_pos += 2;
            return PLUSEQ;
        }
        if (c == '-' && g_pos + 1 < g_len && g_src[g_pos + 1] == '=') {
            g_pos += 2;
            return MINUSEQ;
        }
        if (c == '+' && g_pos + 1 < g_len && g_src[g_pos + 1] == '%') {
            g_pos += 2;
            return PLUS_WRAP;
        }
        if (c == '-' && g_pos + 1 < g_len && g_src[g_pos + 1] == '%') {
            g_pos += 2;
            return MINUS_WRAP;
        }
        if (c == '*' && g_pos + 1 < g_len && g_src[g_pos + 1] == '%') {
            g_pos += 2;
            return STAR_WRAP;
        }
        if (c == '.' && g_pos + 1 < g_len && g_src[g_pos + 1] == '.') {
            g_pos += 2;
            return DOTDOT;
        }
        if (strchr("{}()[],:.=<>+-*/%&|^~", (int)c) != NULL) {
            g_pos++;
            return (int)c;
        }
        if (c == '\'') {
            g_pos++;
            if (g_pos >= g_len || g_src[g_pos] == '\'' || (unsigned char)g_src[g_pos] < 0x20) {
                return ILLEGAL;
            }
            if (g_src[g_pos] == '\\') {
                g_pos++;
                if (g_pos >= g_len) { return ILLEGAL; }
                char ce = g_src[g_pos];
                if (ce != 'n' && ce != 't' && ce != 'r' && ce != '\\' &&
                    ce != '\'' && ce != '"' && ce != '0') {
                    return ILLEGAL;
                }
            }
            g_pos++;
            if (g_pos >= g_len || g_src[g_pos] != '\'') {
                return ILLEGAL;
            }
            g_pos++;
            return CHAR_LIT;
        }
        if (c == '"') {
            g_pos++;
            while (g_pos < g_len && g_src[g_pos] != '"') {
                unsigned char sc = (unsigned char)g_src[g_pos];
                if (sc == '\n' || sc == '\r' || (sc < 0x20 && sc != '\t')) {
                    fprintf(stderr, "line %d: raw control char in string\n", g_line);
                    return ILLEGAL;
                }
                if (sc == '\\') {
                    g_pos++;
                    if (g_pos >= g_len) {
                        return ILLEGAL;
                    }
                    char se = g_src[g_pos];
                    if (se != 'n' && se != 't' && se != 'r' && se != '\\' &&
                        se != '"' && se != '\'' && se != '0') {
                        return ILLEGAL;
                    }
                }
                g_pos++;
            }
            if (g_pos >= g_len) {
                return ILLEGAL;
            }
            g_pos++;
            return STR_LIT;
        }
        if (isdigit(c)) {
            while (g_pos < g_len && isdigit((unsigned char)g_src[g_pos])) {
                g_pos++;
            }
            return INT_LIT;
        }
        if (isalpha(c) || c == '_') {
            size_t start = g_pos;
            while (g_pos < g_len && (isalnum((unsigned char)g_src[g_pos]) || g_src[g_pos] == '_')) {
                g_pos++;
            }
            size_t n = g_pos - start;
            if (n == 1 && g_src[start] == '_') {
                return UNDERSCORE;
            }
            int kw = lookup_kw(g_src + start, n);
            if (kw != 0) {
                return kw;
            }
            return isupper((unsigned char)g_src[start]) ? UPPER_IDENT : LOWER_IDENT;
        }
        fprintf(stderr, "line %d: unexpected byte 0x%02x\n", g_line, c);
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
