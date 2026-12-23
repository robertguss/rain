#include "rainc.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *word;
    TokKind kind;
} KwMap;

static const KwMap KEYWORD_TABLE[] = {
    {"module", TK_MODULE},   {"import", TK_IMPORT}, {"pub", TK_PUB},
    {"value", TK_VALUE},     {"linear", TK_LINEAR}, {"arena", TK_ARENA},
    {"struct", TK_STRUCT},   {"enum", TK_ENUM},     {"const", TK_CONST},
    {"trait", TK_TRAIT},     {"impl", TK_IMPL},     {"for", TK_FOR},
    {"in", TK_IN},           {"derive", TK_DERIVE}, {"extern", TK_EXTERN},
    {"export", TK_EXPORT},   {"fn", TK_FN},         {"test", TK_TEST},     {"let", TK_LET},
    {"var", TK_VAR},         {"if", TK_IF},         {"else", TK_ELSE},
    {"while", TK_WHILE},     {"break", TK_BREAK},   {"continue", TK_CONTINUE},
    {"match", TK_MATCH},
    {"return", TK_RETURN},   {"try", TK_TRY},       {"with", TK_WITH},
    {"close", TK_CLOSE},     {"defer", TK_DEFER},   {"errdefer", TK_ERRDEFER},
    {"when", TK_WHEN},
    {"cown", TK_COWN},       {"retry", TK_RETRY},   {"yield", TK_YIELD},
    {"isolate", TK_ISOLATE}, {"handle", TK_HANDLE},
    {"scope", TK_SCOPE},     {"spawn", TK_SPAWN},   {"read", TK_READ},
    {"inout", TK_INOUT},     {"take", TK_TAKE},     {"ok", TK_OK},
    {"err", TK_ERR},         {"true", TK_TRUE},     {"false", TK_FALSE},
    {"and", TK_AND},         {"or", TK_OR},         {"not", TK_NOT},
};

typedef struct {
    RainArena *arena;
    const char *source;
    size_t length_bytes;
    size_t index;
    uint32_t line;
    uint32_t col;
    Token *tokens;
    uint32_t token_count;
    uint32_t token_cap;
    DiagList *dl;
    bool forbid_comments;
} Lexer;

static TokKind find_keyword(const char *start, uint32_t length) {
    assert(start != NULL);
    const size_t kw_count = sizeof(KEYWORD_TABLE) / sizeof(KEYWORD_TABLE[0]);
    for (size_t index = 0; index < kw_count; index++) {
        const char *word = KEYWORD_TABLE[index].word;
        if (strlen(word) == (size_t)length && memcmp(word, start, length) == 0) {
            return KEYWORD_TABLE[index].kind;
        }
    }
    return TK_EOF;
}

static bool lexer_push(Lexer *lx, Token tok) {
    assert(lx != NULL);
    assert(lx->tokens != NULL);
    if (lx->token_count + 1u >= lx->token_cap) {
        Token *next = (Token *)arena_grow_array(
            lx->arena, lx->tokens, lx->token_count, &lx->token_cap,
            sizeof(Token), RAIN_TOKEN_HARD_MAX);
        if (next == NULL || lx->token_count + 1u >= lx->token_cap) {
            diag_add(lx->dl, "R003", tok.line, tok.col,
                     "source exceeds maximum token limit", "split large file into smaller modules");
            return false;
        }
        lx->tokens = next;
    }
    lx->tokens[lx->token_count] = tok;
    lx->token_count += 1u;
    assert(lx->token_count < lx->token_cap);
    return true;
}

static bool lexer_match_multi(Lexer *lx, uint8_t ch) {
    assert(lx != NULL);
    if (lx->index + 2u < lx->length_bytes) {
        uint8_t n1 = (uint8_t)lx->source[lx->index + 1u];
        uint8_t n2 = (uint8_t)lx->source[lx->index + 2u];
        TokKind k3 = TK_EOF;
        if (ch == '+' && n1 == '%' && n2 == '=') { k3 = TK_PLUS_WRAP_EQ; }
        else if (ch == '-' && n1 == '%' && n2 == '=') { k3 = TK_MINUS_WRAP_EQ; }
        if (k3 != TK_EOF) {
            Token tok = {k3, lx->source + lx->index, 3u, lx->line, lx->col, 0, 0.0};
            (void)lexer_push(lx, tok);
            lx->index += 3u;
            lx->col += 3u;
            return true;
        }
    }
    if (lx->index + 1u >= lx->length_bytes) {
        return false;
    }
    uint8_t next = (uint8_t)lx->source[lx->index + 1u];
    TokKind kind = TK_EOF;
    if (ch == '-' && next == '>') { kind = TK_ARROW; }
    else if (ch == '=' && next == '>') { kind = TK_FAT_ARROW; }
    else if (ch == '=' && next == '=') { kind = TK_EQEQ; }
    else if (ch == '!' && next == '=') { kind = TK_BANGEQ; }
    else if (ch == '<' && next == '=') { kind = TK_LE; }
    else if (ch == '>' && next == '=') { kind = TK_GE; }
    else if (ch == '<' && next == '<') { kind = TK_SHL; }
    else if (ch == '>' && next == '>') { kind = TK_SHR; }
    else if (ch == '+' && next == '=') { kind = TK_PLUSEQ; }
    else if (ch == '-' && next == '=') { kind = TK_MINUSEQ; }
    else if (ch == '+' && next == '%') { kind = TK_PLUS_WRAP; }
    else if (ch == '-' && next == '%') { kind = TK_MINUS_WRAP; }
    else if (ch == '*' && next == '%') { kind = TK_STAR_WRAP; }
    else if (ch == '.' && next == '.') { kind = TK_DOTDOT; }
    if (kind == TK_EOF) {
        return false;
    }
    Token tok = {kind, lx->source + lx->index, 2u, lx->line, lx->col, 0, 0.0};
    (void)lexer_push(lx, tok);
    lx->index += 2u;
    lx->col += 2u;
    return true;
}

static TokKind single_char_token(uint8_t ch) {
    switch (ch) {
        case '{': return TK_LBRACE;
        case '}': return TK_RBRACE;
        case '(': return TK_LPAREN;
        case ')': return TK_RPAREN;
        case '[': return TK_LBRACKET;
        case ']': return TK_RBRACKET;
        case ',': return TK_COMMA;
        case ':': return TK_COLON;
        case ';': return TK_SEMI;
        case '.': return TK_DOT;
        case '=': return TK_EQ;
        case '<': return TK_LT;
        case '>': return TK_GT;
        case '+': return TK_PLUS;
        case '-': return TK_MINUS;
        case '*': return TK_STAR;
        case '/': return TK_SLASH;
        case '%': return TK_PERCENT;
        case '&': return TK_AMP;
        case '|': return TK_PIPE;
        case '^': return TK_CARET;
        case '~': return TK_TILDE;
        default: return TK_EOF;
    }
}

static bool lexer_scan_float_tail(Lexer *lx, size_t start_index, uint32_t start_col) {
    if (lx->index + 1u < lx->length_bytes && lx->source[lx->index] == '.' &&
        isdigit((unsigned char)lx->source[lx->index + 1u])) {
        lx->index += 1u;
        lx->col += 1u;
        while (lx->index < lx->length_bytes && isdigit((unsigned char)lx->source[lx->index])) {
            lx->index += 1u;
            lx->col += 1u;
        }
    }
    if (lx->index < lx->length_bytes &&
        (lx->source[lx->index] == 'e' || lx->source[lx->index] == 'E')) {
        lx->index += 1u;
        lx->col += 1u;
        if (lx->index < lx->length_bytes &&
            (lx->source[lx->index] == '+' || lx->source[lx->index] == '-')) {
            lx->index += 1u;
            lx->col += 1u;
        }
        size_t edig = lx->index;
        while (lx->index < lx->length_bytes && isdigit((unsigned char)lx->source[lx->index])) {
            lx->index += 1u;
            lx->col += 1u;
        }
        if (lx->index == edig) {
            diag_add(lx->dl, "R001", lx->line, start_col, "invalid float exponent",
                     "provide digits after exponent 'e'");
        }
    }
    size_t len = lx->index - start_index;
    char buf[128];
    double fv = 0.0;
    if (len >= sizeof(buf)) {
        diag_add(lx->dl, "R001", lx->line, start_col, "float literal too long",
                 "shorten float literal");
    } else {
        memcpy(buf, lx->source + start_index, len);
        buf[len] = '\0';
        char *endp = NULL;
        fv = strtod(buf, &endp);
        if (endp != buf + len || !isfinite(fv)) {
            diag_add(lx->dl, "R001", lx->line, start_col,
                     "float literal overflows IEEE-754 Float64",
                     "use a finite IEEE-754 binary64 literal");
            fv = 0.0;
        }
    }
    Token tok = {TK_FLOAT, lx->source + start_index, (uint32_t)len, lx->line, start_col, 0, fv};
    return lexer_push(lx, tok);
}

static int64_t hex_digit_val(unsigned char c) {
    if (c >= '0' && c <= '9') { return (int64_t)(c - '0'); }
    if (c >= 'a' && c <= 'f') { return (int64_t)(10 + (c - 'a')); }
    if (c >= 'A' && c <= 'F') { return (int64_t)(10 + (c - 'A')); }
    return -1;
}

static bool lexer_scan_hex(Lexer *lx, size_t start_index, uint32_t start_col) {
    lx->index += 2u;
    lx->col += 2u;
    size_t dstart = lx->index;
    uint64_t value = 0u;
    bool overflow = false;
    while (lx->index < lx->length_bytes) {
        int64_t d = hex_digit_val((unsigned char)lx->source[lx->index]);
        if (d < 0) { break; }
        uint64_t scaled = 0u;
        if (__builtin_mul_overflow(value, 16u, &scaled) ||
            __builtin_add_overflow(scaled, (uint64_t)d, &value)) {
            overflow = true;
        }
        lx->index += 1u;
        lx->col += 1u;
    }
    bool bad_tail = lx->index < lx->length_bytes &&
                    (isalnum((unsigned char)lx->source[lx->index]) || lx->source[lx->index] == '_');
    if (lx->index == dstart || bad_tail) {
        while (lx->index < lx->length_bytes &&
               (isalnum((unsigned char)lx->source[lx->index]) || lx->source[lx->index] == '_')) {
            lx->index += 1u;
            lx->col += 1u;
        }
        diag_add(lx->dl, "R001", lx->line, start_col, "invalid hexadecimal integer literal",
                 "use 0x followed by hex digits 0-9, a-f, A-F");
    } else if (overflow) {
        diag_add(lx->dl, "R001", lx->line, start_col,
                 "integer literal overflows 64-bit unsigned range",
                 "use a value <= 0xffffffffffffffff");
    }
    Token tok = {
        TK_INT, lx->source + start_index, (uint32_t)(lx->index - start_index),
        lx->line, start_col, value, 0.0
    };
    return lexer_push(lx, tok);
}

static bool lexer_scan_number(Lexer *lx) {
    assert(lx != NULL);
    size_t start_index = lx->index;
    uint32_t start_col = lx->col;
    if (lx->source[lx->index] == '0' && lx->index + 1u < lx->length_bytes &&
        (lx->source[lx->index + 1u] == 'x' || lx->source[lx->index + 1u] == 'X')) {
        return lexer_scan_hex(lx, start_index, start_col);
    }
    uint64_t value = 0u;
    bool overflow = false;
    while (lx->index < lx->length_bytes && isdigit((unsigned char)lx->source[lx->index])) {
        uint64_t scaled = 0u;
        uint64_t digit = (uint64_t)(lx->source[lx->index] - '0');
        if (__builtin_mul_overflow(value, 10u, &scaled) ||
            __builtin_add_overflow(scaled, digit, &value)) {
            overflow = true;
        }
        lx->index += 1u;
        lx->col += 1u;
    }
    bool is_flt = (lx->index + 1u < lx->length_bytes && lx->source[lx->index] == '.' &&
                   isdigit((unsigned char)lx->source[lx->index + 1u])) ||
                  (lx->index < lx->length_bytes &&
                   (lx->source[lx->index] == 'e' || lx->source[lx->index] == 'E'));
    if (is_flt) {
        return lexer_scan_float_tail(lx, start_index, start_col);
    }
    if (overflow) {
        diag_add(lx->dl, "R001", lx->line, start_col,
                 "integer literal overflows 64-bit unsigned range",
                 "use a value <= 18446744073709551615");
    }
    Token tok = {
        TK_INT, lx->source + start_index, (uint32_t)(lx->index - start_index),
        lx->line, start_col, value, 0.0
    };
    return lexer_push(lx, tok);
}

static bool lexer_scan_ident(Lexer *lx) {
    assert(lx != NULL);
    size_t start_index = lx->index;
    uint32_t start_col = lx->col;
    while (lx->index < lx->length_bytes) {
        unsigned char cur = (unsigned char)lx->source[lx->index];
        if (!isalnum(cur) && cur != '_') {
            break;
        }
        lx->index += 1u;
        lx->col += 1u;
    }
    uint32_t len = (uint32_t)(lx->index - start_index);
    if (len >= RAIN_IDENT_LEN_MAX) {
        diag_add(lx->dl, "R003", lx->line, start_col,
                 "identifier exceeds 63-byte maximum length",
                 "shorten identifier to <= 63 characters");
    }
    TokKind kind = TK_EOF;
    if (len == 1u && lx->source[start_index] == '_') {
        kind = TK_UNDERSCORE;
    } else {
        kind = find_keyword(lx->source + start_index, len);
        if (kind == TK_EOF) {
            kind = isupper((unsigned char)lx->source[start_index]) ? TK_UPPER : TK_LOWER;
        }
    }
    Token tok = {kind, lx->source + start_index, len, lx->line, start_col, 0, 0.0};
    return lexer_push(lx, tok);
}

static bool lexer_scan_string(Lexer *lx) {
    assert(lx != NULL);
    uint32_t start_col = lx->col;
    uint32_t start_line = lx->line;
    lx->index += 1u;
    lx->col += 1u;
    size_t content_start = lx->index;
    while (lx->index < lx->length_bytes && lx->source[lx->index] != '"') {
        uint8_t cur = (uint8_t)lx->source[lx->index];
        if (cur == '\n' || cur == '\r' || (cur < 0x20u && cur != '\t')) {
            diag_add(lx->dl, "R001", start_line, start_col,
                     "unterminated or raw control character in string literal",
                     "close string before newline and use \\n, \\r, \\t escapes");
            return false;
        }
        if (cur == '\\') {
            if (lx->index + 1u >= lx->length_bytes) {
                diag_add(lx->dl, "R001", start_line, start_col,
                         "unterminated string escape", "add closing '\"'");
                return false;
            }
            char esc = lx->source[lx->index + 1u];
            bool ok_esc = (esc == 'n' || esc == 't' || esc == 'r' ||
                           esc == '\\' || esc == '"' || esc == '\'' || esc == '0');
            if (!ok_esc) {
                diag_add(lx->dl, "R001", start_line, lx->col,
                         "invalid escape sequence in string literal",
                         "supported escapes are \\n, \\r, \\t, \\\\, \\\", \\', \\0");
                return false;
            }
            lx->index += 2u;
            lx->col += 2u;
            continue;
        }
        lx->index += 1u;
        lx->col += 1u;
    }
    if (lx->index >= lx->length_bytes) {
        diag_add(lx->dl, "R001", start_line, start_col,
                 "unterminated string literal", "add closing '\"'");
        return false;
    }
    uint32_t content_len = (uint32_t)(lx->index - content_start);
    lx->index += 1u;
    lx->col += 1u;
    if (content_len > RAIN_STR_LEN_MAX) {
        diag_add(lx->dl, "R003", start_line, start_col,
                 "string literal exceeds 65536 byte bound", "keep literals <= 65536 bytes");
        return false;
    }
    Token tok = {TK_STR, lx->source + content_start, content_len, start_line, start_col, 0, 0.0};
    return lexer_push(lx, tok);
}

static bool lexer_scan_char(Lexer *lx) {
    assert(lx != NULL);
    size_t start_index = lx->index;
    uint32_t start_col = lx->col;
    uint32_t start_line = lx->line;
    lx->index += 1u;
    lx->col += 1u;
    if (lx->index >= lx->length_bytes || lx->source[lx->index] == '\'' ||
        (uint8_t)lx->source[lx->index] < 0x20u) {
        diag_add(lx->dl, "R001", start_line, start_col,
                 "invalid character literal", "write a single ASCII char like 'a' or '\\n'");
        return false;
    }
    int64_t val = 0;
    if (lx->source[lx->index] == '\\') {
        lx->index += 1u;
        lx->col += 1u;
        if (lx->index >= lx->length_bytes) {
            diag_add(lx->dl, "R001", start_line, start_col,
                     "unterminated escape in char literal", "close char literal with '\\''");
            return false;
        }
        char ec = lx->source[lx->index];
        if (ec == 'n') { val = 10; }
        else if (ec == 'r') { val = 13; }
        else if (ec == 't') { val = 9; }
        else if (ec == '0') { val = 0; }
        else if (ec == '\\') { val = 92; }
        else if (ec == '\'') { val = 39; }
        else if (ec == '"') { val = 34; }
        else {
            diag_add(lx->dl, "R001", start_line, start_col,
                     "unsupported escape in char literal",
                     "use \\n, \\r, \\t, \\0, \\\\, \\', or \\\"");
            return false;
        }
        lx->index += 1u;
        lx->col += 1u;
    } else {
        val = (int64_t)(uint8_t)lx->source[lx->index];
        lx->index += 1u;
        lx->col += 1u;
    }
    if (lx->index >= lx->length_bytes || lx->source[lx->index] != '\'') {
        diag_add(lx->dl, "R001", start_line, start_col,
                 "unterminated or multi-byte character literal",
                 "enclose exactly one character in single quotes");
        return false;
    }
    lx->index += 1u;
    lx->col += 1u;
    Token tok = {
        TK_CHAR, lx->source + start_index, (uint32_t)(lx->index - start_index),
        start_line, start_col, val, 0.0
    };
    return lexer_push(lx, tok);
}

static bool lexer_is_illegal_comment(const Lexer *lx, uint8_t ch) {
    assert(lx != NULL);
    if (ch == '#') {
        return true;
    }
    if (lx->index + 1u < lx->length_bytes) {
        uint8_t next = (uint8_t)lx->source[lx->index + 1u];
        if (ch == '/' && next == '*') {
            return true;
        }
        if (ch == '-' && next == '-') {
            return true;
        }
    }
    return false;
}

static bool lexer_step(Lexer *lx) {
    assert(lx != NULL);
    uint8_t ch = (uint8_t)lx->source[lx->index];
    if (ch == '\n') {
        lx->line += 1u;
        lx->col = 1u;
        lx->index += 1u;
        return true;
    }
    if (ch == ' ' || ch == '\t' || ch == '\r') {
        lx->col += 1u;
        lx->index += 1u;
        return true;
    }
    if (ch == '/' && lx->index + 1u < lx->length_bytes && lx->source[lx->index + 1u] == '/') {
        if (lx->forbid_comments) {
            diag_add(lx->dl, "R001", lx->line, lx->col,
                     "comments are forbidden under --forbid-comments",
                     "remove all comments or compile without --forbid-comments");
            return false;
        }
        lx->index += 2u;
        lx->col += 2u;
        while (lx->index < lx->length_bytes && lx->source[lx->index] != '\n') {
            lx->index += 1u;
            lx->col += 1u;
        }
        return true;
    }
    if (lexer_is_illegal_comment(lx, ch)) {
        diag_add(lx->dl, "R001", lx->line, lx->col,
                 "unsupported comment syntax in Rain source",
                 "remove comment or use '//' line comments");
        return false;
    }
    if (lexer_match_multi(lx, ch)) {
        return lx->dl->count == 0;
    }
    TokKind single = single_char_token(ch);
    if (single != TK_EOF) {
        Token tok = {single, lx->source + lx->index, 1u, lx->line, lx->col, 0, 0.0};
        lx->index += 1u;
        lx->col += 1u;
        return lexer_push(lx, tok);
    }
    if (ch == '"') {
        return lexer_scan_string(lx);
    }
    if (ch == '\'') {
        return lexer_scan_char(lx);
    }
    if (isdigit(ch)) {
        return lexer_scan_number(lx);
    }
    if (isalpha(ch) || ch == '_') {
        return lexer_scan_ident(lx);
    }
    char msg[128];
    snprintf(msg, sizeof(msg), "unexpected character '%c' (0x%02x)", (char)ch, (unsigned)ch);
    diag_add(lx->dl, "R001", lx->line, lx->col, msg, "remove invalid token");
    return false;
}

Token *lex_source(RainArena *arena, const char *source, size_t length_bytes,
                  uint32_t *out_count, DiagList *dl, bool forbid_comments) {
    assert(arena != NULL);
    assert(source != NULL);
    assert(out_count != NULL);
    assert(dl != NULL);
    size_t init_sz = length_bytes / 4u + 16u;
    if (init_sz > (size_t)RAIN_TOKEN_HARD_MAX) {
        init_sz = (size_t)RAIN_TOKEN_HARD_MAX;
    }
    uint32_t init_cap = (uint32_t)init_sz;
    Token *tokens = (Token *)arena_alloc(arena, sizeof(Token) * (size_t)init_cap);
    Lexer lx = {arena, source, length_bytes, 0u, 1u, 1u, tokens, 0u, init_cap, dl, forbid_comments};
    while (lx.index < lx.length_bytes) {
        if (!lexer_step(&lx)) {
            break;
        }
    }
    Token eof_tok = {TK_EOF, source + length_bytes, 0u, lx.line, lx.col, 0, 0.0};
    assert(lx.token_count < lx.token_cap);
    lx.tokens[lx.token_count] = eof_tok;
    lx.token_count += 1u;
    *out_count = lx.token_count;
    return lx.tokens;
}
