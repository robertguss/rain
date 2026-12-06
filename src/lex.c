#include "rainc.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *word;
    TokKind kind;
} KwMap;

static const KwMap KWS[] = {
    {"module", TK_MODULE},
    {"import", TK_IMPORT},
    {"pub", TK_PUB},
    {"value", TK_VALUE},
    {"linear", TK_LINEAR},
    {"arena", TK_ARENA},
    {"struct", TK_STRUCT},
    {"extern", TK_EXTERN},
    {"fn", TK_FN},
    {"let", TK_LET},
    {"var", TK_VAR},
    {"if", TK_IF},
    {"else", TK_ELSE},
    {"while", TK_WHILE},
    {"return", TK_RETURN},
    {"try", TK_TRY},
    {"with", TK_WITH},
    {"close", TK_CLOSE},
    {"when", TK_WHEN},
    {"handle", TK_HANDLE},
    {"scope", TK_SCOPE},
    {"spawn", TK_SPAWN},
    {"read", TK_READ},
    {"inout", TK_INOUT},
    {"take", TK_TAKE},
    {"ok", TK_OK},
    {"err", TK_ERR},
    {"true", TK_TRUE},
    {"false", TK_FALSE},
    {"and", TK_AND},
    {"or", TK_OR},
    {"not", TK_NOT},
    {NULL, TK_EOF},
};

static TokKind find_kw(const char *s, size_t n) {
    for (int i = 0; KWS[i].word != NULL; i++) {
        if (strlen(KWS[i].word) == n && memcmp(KWS[i].word, s, n) == 0) {
            return KWS[i].kind;
        }
    }
    return TK_EOF;
}

static void push_tok(Token **arr, size_t *cnt, size_t *cap, Token t) {
    if (*cnt == *cap) {
        *cap = *cap == 0 ? 256 : (*cap * 2);
        *arr = (Token *)realloc(*arr, *cap * sizeof(Token));
    }
    (*arr)[(*cnt)++] = t;
}

Token *lex_source(const char *src, size_t len, size_t *out_count, DiagList *dl) {
    Token *toks = NULL;
    size_t cnt = 0;
    size_t cap = 0;
    size_t i = 0;
    int line = 1;
    int col = 1;

    while (i < len) {
        unsigned char c = (unsigned char)src[i];
        if (c == '\n') {
            line++;
            col = 1;
            i++;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            col++;
            i++;
            continue;
        }
        if (c == '#' || (c == '/' && i + 1 < len && (src[i + 1] == '/' || src[i + 1] == '*')) ||
            (c == '-' && i + 1 < len && src[i + 1] == '-')) {
            diag_add(dl, "R001", line, col, "comments are forbidden in Rain source files",
                     "remove all comments and move rationale to Markdown docs");
            push_tok(&toks, &cnt, &cap, (Token){TK_ILLEGAL, src + i, 1, line, col, 0});
            *out_count = cnt;
            return toks;
        }
        int sc = col;
        if (c == '-' && i + 1 < len && src[i + 1] == '>') {
            push_tok(&toks, &cnt, &cap, (Token){TK_ARROW, src + i, 2, line, sc, 0});
            i += 2;
            col += 2;
            continue;
        }
        if (c == '=' && i + 1 < len && src[i + 1] == '=') {
            push_tok(&toks, &cnt, &cap, (Token){TK_EQEQ, src + i, 2, line, sc, 0});
            i += 2;
            col += 2;
            continue;
        }
        if (c == '!' && i + 1 < len && src[i + 1] == '=') {
            push_tok(&toks, &cnt, &cap, (Token){TK_BANGEQ, src + i, 2, line, sc, 0});
            i += 2;
            col += 2;
            continue;
        }
        if (c == '<' && i + 1 < len && src[i + 1] == '=') {
            push_tok(&toks, &cnt, &cap, (Token){TK_LE, src + i, 2, line, sc, 0});
            i += 2;
            col += 2;
            continue;
        }
        if (c == '>' && i + 1 < len && src[i + 1] == '=') {
            push_tok(&toks, &cnt, &cap, (Token){TK_GE, src + i, 2, line, sc, 0});
            i += 2;
            col += 2;
            continue;
        }
        TokKind single = TK_EOF;
        switch (c) {
            case '{': single = TK_LBRACE; break;
            case '}': single = TK_RBRACE; break;
            case '(': single = TK_LPAREN; break;
            case ')': single = TK_RPAREN; break;
            case '[': single = TK_LBRACKET; break;
            case ']': single = TK_RBRACKET; break;
            case ',': single = TK_COMMA; break;
            case ':': single = TK_COLON; break;
            case '.': single = TK_DOT; break;
            case '=': single = TK_EQ; break;
            case '<': single = TK_LT; break;
            case '>': single = TK_GT; break;
            case '+': single = TK_PLUS; break;
            case '-': single = TK_MINUS; break;
            case '*': single = TK_STAR; break;
            case '/': single = TK_SLASH; break;
            case '%': single = TK_PERCENT; break;
            default: break;
        }
        if (single != TK_EOF) {
            push_tok(&toks, &cnt, &cap, (Token){single, src + i, 1, line, sc, 0});
            i++;
            col++;
            continue;
        }
        if (isdigit(c)) {
            size_t start = i;
            int64_t val = 0;
            bool overflow = false;
            while (i < len && isdigit((unsigned char)src[i])) {
                int64_t tmp = 0;
                if (__builtin_mul_overflow(val, 10, &tmp) || __builtin_add_overflow(tmp, (int64_t)(src[i] - '0'), &val)) {
                    overflow = true;
                }
                i++;
                col++;
            }
            if (overflow) {
                diag_add(dl, "R001", line, sc, "integer literal overflows 64-bit signed Int", "use a value within 64-bit signed Int range");
            }
            push_tok(&toks, &cnt, &cap, (Token){TK_INT, src + start, i - start, line, sc, val});
            continue;
        }
        if (isalpha(c) || c == '_') {
            size_t start = i;
            while (i < len && (isalnum((unsigned char)src[i]) || src[i] == '_')) {
                i++;
                col++;
            }
            size_t n = i - start;
            TokKind k = TK_EOF;
            if (n == 1 && src[start] == '_') {
                k = TK_UNDERSCORE;
            } else {
                k = find_kw(src + start, n);
                if (k == TK_EOF) {
                    k = isupper((unsigned char)src[start]) ? TK_UPPER : TK_LOWER;
                }
            }
            push_tok(&toks, &cnt, &cap, (Token){k, src + start, n, line, sc, 0});
            continue;
        }
        char msg[128];
        snprintf(msg, sizeof(msg), "unexpected character '%c' (0x%02x)", c, c);
        diag_add(dl, "R001", line, col, msg, "remove invalid token");
        push_tok(&toks, &cnt, &cap, (Token){TK_ILLEGAL, src + i, 1, line, col, 0});
        *out_count = cnt;
        return toks;
    }
    push_tok(&toks, &cnt, &cap, (Token){TK_EOF, src + len, 0, line, col, 0});
    *out_count = cnt;
    return toks;
}
