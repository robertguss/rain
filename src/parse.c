#include "rainc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RAIN_PARSE_ERR_MAX 16u

typedef struct {
    RainArena *arena;
    const Token *tokens;
    uint32_t token_count;
    uint32_t pos;
    DiagList *dl;
    uint32_t depth;
    bool failed;
    bool is_iface;
    bool had_error;
    uint32_t err_count;
} Parser;

static Token peek(const Parser *p, uint32_t offset) {
    assert(p != NULL);
    assert(p->token_count >= 1u);
    uint32_t idx = p->pos + offset;
    if (idx < p->token_count) {
        return p->tokens[idx];
    }
    return p->tokens[p->token_count - 1u];
}

static Token advance_tok(Parser *p) {
    assert(p != NULL);
    Token tok = peek(p, 0u);
    if (p->pos + 1u < p->token_count) {
        p->pos += 1u;
    }
    return tok;
}

static bool match_tok(Parser *p, TokKind kind) {
    if (peek(p, 0u).kind == kind) {
        (void)advance_tok(p);
        return true;
    }
    return false;
}

static void tok_display(Token tok, char out[48]) {
    if (tok.kind == TK_EOF) {
        strcpy(out, "end of file");
        return;
    }
    uint32_t n = tok.length < 32u ? tok.length : 32u;
    size_t pos = 0u;
    out[pos++] = '\'';
    for (uint32_t i = 0u; i < n && pos < 44u; i++) {
        unsigned char c = (unsigned char)tok.start[i];
        out[pos++] = (c >= 0x20u && c < 0x7fu) ? (char)c : '?';
    }
    out[pos++] = '\'';
    out[pos] = '\0';
}

static Token expect_tok(Parser *p, TokKind kind, const char *what) {
    assert(p != NULL);
    assert(what != NULL);
    Token tok = peek(p, 0u);
    if (tok.kind != kind) {
        if (!p->failed) {
            char found[48];
            char msg[180];
            tok_display(tok, found);
            snprintf(msg, sizeof(msg), "expected %s, found %s", what, found);
            uint32_t ec = tok.col + (tok.length > 0u ? tok.length : 1u);
            diag_add_span(p->dl, "R002", tok.line, tok.col, tok.line, ec, msg,
                          "check syntax against docs/AGENT_SPEC.md or docs/REFERENCE.md");
            p->failed = true;
        }
        return tok;
    }
    return advance_tok(p);
}

static void copy_ident(char target[RAIN_IDENT_LEN_MAX], Token tok) {
    assert(target != NULL);
    uint32_t cap = RAIN_IDENT_LEN_MAX - 1u;
    uint32_t count = tok.length < cap ? tok.length : cap;
    if (count > 0u) {
        memcpy(target, tok.start, count);
    }
    target[count] = '\0';
}

static bool enter_depth(Parser *p, Token tok) {
    assert(p != NULL);
    if (p->depth >= RAIN_AST_DEPTH_MAX) {
        if (!p->failed) {
            diag_add(p->dl, "R003", tok.line, tok.col,
                     "nesting depth exceeds compiler limit",
                     "simplify deeply nested expressions or blocks");
            p->failed = true;
        }
        return false;
    }
    p->depth += 1u;
    return true;
}

static void leave_depth(Parser *p) {
    assert(p != NULL);
    assert(p->depth > 0u);
    p->depth -= 1u;
}

static TypeRef *parse_type_mode(Parser *p, bool allow_fn_eff);
static Stmt **parse_block(Parser *p, uint32_t *out_count);

static ParamMode parse_callback_mode(Parser *p) {
    if (match_tok(p, TK_READ)) { return MODE_READ; }
    if (match_tok(p, TK_INOUT)) { return MODE_INOUT; }
    (void)match_tok(p, TK_TAKE);
    return MODE_TAKE;
}

static void check_param_name(Parser *p, const ParamDef *params, uint32_t idx, Token tok) {
    for (uint32_t i = 0u; i < idx; i++) {
        if (strcmp(params[i].name, params[idx].name) == 0) {
            diag_add(p->dl, "R002", tok.line, tok.col, "duplicate parameter name",
                     "give each parameter a distinct name");
            p->failed = true;
            return;
        }
    }
}

static TypeRef *parse_callback_return(Parser *p) {
    Token tok = peek(p, 0u);
    TypeRef *ty = parse_type_mode(p, false);
    check_callback_return(ty, p->dl, tok.line, tok.col);
    return ty;
}

static TypeRef *parse_fn_type(Parser *p, bool allow_eff) {
    assert(p != NULL);
    (void)expect_tok(p, TK_FN, "'fn'");
    (void)expect_tok(p, TK_LPAREN, "'('");
    TypeRef *ty = type_make(p->arena, "@fn", NULL, NULL);
    FnTypeSig *sig = (FnTypeSig *)arena_alloc(p->arena, sizeof(FnTypeSig));
    ty->fn_sig = sig;
    ParamDef labels[RAIN_FN_TYPE_PARAM_MAX] = {0};
    while (peek(p, 0u).kind != TK_RPAREN && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (sig->param_count >= RAIN_FN_TYPE_PARAM_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "too many fn type parameters", "keep fn type parameters <= 8");
            p->failed = true;
            break;
        }
        uint32_t idx = sig->param_count;
        if (peek(p, 0u).kind == TK_LOWER && peek(p, 1u).kind == TK_COLON) {
            Token label = advance_tok(p);
            copy_ident(labels[idx].name, label);
            check_param_name(p, labels, idx, label);
            (void)advance_tok(p);
        }
        sig->param_modes[idx] = parse_callback_mode(p);
        sig->param_types[idx] = parse_type_mode(p, true);
        sig->param_count += 1u;
        if (!match_tok(p, TK_COMMA)) { break; }
    }
    (void)expect_tok(p, TK_RPAREN, "')'");
    (void)expect_tok(p, TK_ARROW, "'->'");
    sig->ret_type = parse_callback_return(p);
    if (allow_eff && match_tok(p, TK_WITH)) {
        do {
            Token ef = expect_tok(p, TK_UPPER, "effect name");
            char ename[RAIN_IDENT_LEN_MAX];
            copy_ident(ename, ef);
            uint32_t bit = effect_bit_by_name(ename);
            if (strcmp(ename, "CownSync") == 0) {
                sig->uses_cown_sync = true;
            } else if (bit != 0u) {
                sig->effects |= bit;
            } else {
                diag_add(p->dl, "R501", ef.line, ef.col,
                         "unknown effect in fn(...) type signature",
                         "use Stdio, Files, Net, Clock, Entropy, "
                         "Env, Process, Signal, Ffi, or Panic");
            }
        } while (match_tok(p, TK_PLUS) && !p->failed);
    }
    return ty;
}

static TypeRef *parse_array_type(Parser *p) {
    (void)advance_tok(p);
    TypeRef *elem = parse_type_mode(p, true);
    (void)expect_tok(p, TK_SEMI, "';'");
    Token ltok = peek(p, 0u);
    TypeRef *aty = NULL;
    if (ltok.kind == TK_INT) {
        (void)advance_tok(p);
        uint32_t alen = (ltok.int_value <= (uint64_t)UINT32_MAX)
                            ? (uint32_t)ltok.int_value : UINT32_MAX;
        aty = type_make_array(p->arena, elem, alen, true, "");
    } else if (ltok.kind == TK_UPPER || ltok.kind == TK_LOWER) {
        (void)advance_tok(p);
        char cname[RAIN_IDENT_LEN_MAX];
        copy_ident(cname, ltok);
        aty = type_make_array(p->arena, elem, 0u, false, cname);
    } else {
        (void)expect_tok(p, TK_INT, "array length literal or const name");
        aty = type_make_array(p->arena, elem, 0u, true, "");
    }
    (void)expect_tok(p, TK_RBRACKET, "']'");
    return aty;
}

static TypeRef *parse_extern_c_fn_type(Parser *p) {
    (void)expect_tok(p, TK_EXTERN, "'extern'");
    Token abi = expect_tok(p, TK_STR, "\"C\" ABI string");
    if (!p->failed && (abi.length != 1u || abi.start[0] != 'C')) {
        diag_add(p->dl, "R002", abi.line, abi.col,
                 "unsupported ABI string in extern function pointer type",
                 "use extern \"C\" fn(...) -> Ret");
        p->failed = true;
    }
    TypeRef *fty = parse_fn_type(p, false);
    if (fty->fn_sig != NULL) {
        fty->fn_sig->is_extern_c = true;
    }
    return fty;
}

static TypeRef *parse_type_mode(Parser *p, bool allow_fn_eff) {
    assert(p != NULL);
    Token tok = peek(p, 0u);
    if (!enter_depth(p, tok)) {
        return (TypeRef *)arena_alloc(p->arena, sizeof(TypeRef));
    }
    if (tok.kind == TK_EXTERN) {
        TypeRef *fty = parse_extern_c_fn_type(p);
        leave_depth(p);
        return fty;
    }
    if (tok.kind == TK_FN) {
        TypeRef *fty = parse_fn_type(p, allow_fn_eff);
        leave_depth(p);
        return fty;
    }
    if (tok.kind == TK_LPAREN) {
        (void)advance_tok(p);
        TypeRef *pty = parse_type_mode(p, true);
        (void)expect_tok(p, TK_RPAREN, "')'");
        leave_depth(p);
        return pty;
    }
    if (tok.kind == TK_LBRACKET) {
        TypeRef *aty = parse_array_type(p);
        leave_depth(p);
        return aty;
    }
    if (tok.kind != TK_UPPER && tok.kind != TK_LOWER) {
        (void)expect_tok(p, TK_UPPER, "type name");
        leave_depth(p);
        return (TypeRef *)arena_alloc(p->arena, sizeof(TypeRef));
    }
    (void)advance_tok(p);
    char tname[RAIN_IDENT_LEN_MAX];
    copy_ident(tname, tok);
    TypeRef *ty = type_make(p->arena, tname, NULL, NULL);
    if (tok.kind == TK_UPPER && match_tok(p, TK_LPAREN)) {
        uint32_t ac = 0u;
        do {
            if (ac >= RAIN_REGION_PARAM_MAX) {
                diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                         "too many type arguments", "keep type/region parameters <= 8");
                p->failed = true;
                break;
            }
            TypeRef *sub = parse_type_mode(p, true);
            type_set_arg(ty, ac, sub);
            ac += 1u;
        } while (match_tok(p, TK_COMMA) && !p->failed);
        (void)expect_tok(p, TK_RPAREN, "')'");
    }
    leave_depth(p);
    return ty;
}

static TypeRef *parse_type(Parser *p) {
    return parse_type_mode(p, true);
}

static Expr *parse_expr(Parser *p, bool allow_slit);

static bool is_compound_type_ref(const TypeRef *tr, uint32_t depth) {
    if (tr == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (tr->fn_sig != NULL) { return true; }
    if (is_array_type(tr)) { return is_compound_type_ref(tr->arg0, depth + 1u); }
    return tr->arg0 != NULL && tr->name[0] >= 'A' && tr->name[0] <= 'Z';
}

static bool is_upper_scalar_cast(Token tok, const char **out_lower) {
    if (tok.length == 3u && memcmp(tok.start, "Int", 3u) == 0) {
        *out_lower = "i64";
        return true;
    }
    if (tok.length == 7u && memcmp(tok.start, "Float64", 7u) == 0) {
        *out_lower = "f64";
        return true;
    }
    return false;
}

static Expr *try_parse_compound_type_arg(Parser *p) {
    const char *cast_lower = NULL;
    bool maybe_upper = (peek(p, 0u).kind == TK_UPPER && peek(p, 1u).kind == TK_LPAREN &&
                        !is_upper_scalar_cast(peek(p, 0u), &cast_lower));
    bool maybe_arr = (peek(p, 0u).kind == TK_LBRACKET);
    bool maybe_fn = (peek(p, 0u).kind == TK_FN || peek(p, 0u).kind == TK_EXTERN);
    if (!maybe_upper && !maybe_arr && !maybe_fn) {
        return NULL;
    }
    uint32_t saved_pos = p->pos;
    uint32_t saved_dl = p->dl->count;
    bool saved_fail = p->failed;
    Token ut = peek(p, 0u);
    TypeRef *tr = (ut.kind == TK_EXTERN) ? parse_type_mode(p, false) : parse_type(p);
    TokKind after = peek(p, 0u).kind;
    if (!p->failed && p->dl->count == saved_dl && is_compound_type_ref(tr, 0u) &&
        (after == TK_COMMA || after == TK_RPAREN)) {
        Expr *te = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        te->kind = EX_TYPE_ARG;
        te->line = ut.line;
        te->col = ut.col;
        strncpy(te->u.type_arg_name, tr->name, RAIN_IDENT_LEN_MAX - 1u);
        te->type_arg_ref = tr;
        return te;
    }
    if (ut.kind == TK_EXTERN && p->failed) {
        return (Expr *)arena_alloc(p->arena, sizeof(Expr));
    }
    p->pos = saved_pos;
    p->dl->count = saved_dl;
    p->failed = saved_fail;
    return NULL;
}

static CallArg *parse_call_args(Parser *p, uint32_t *out_count) {
    assert(p != NULL);
    assert(out_count != NULL);
    CallArg buf[RAIN_ARG_COUNT_MAX];
    uint32_t count = 0u;
    if (peek(p, 0u).kind != TK_RPAREN) {
        do {
            if (peek(p, 0u).kind == TK_RPAREN) {
                break;
            }
            if (count >= RAIN_ARG_COUNT_MAX) {
                diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                         "too many call arguments", "reduce arguments or group into a struct");
                p->failed = true;
                break;
            }
            CallArg arg;
            memset(&arg, 0, sizeof(arg));
            Token atok = peek(p, 0u);
            arg.line = atok.line;
            arg.col = atok.col;
            arg.mode = MODE_TAKE;
            if (match_tok(p, TK_READ)) {
                arg.mode = MODE_READ;
                arg.has_explicit_mode = true;
                arg.mode_len = atok.length;
            } else if (match_tok(p, TK_INOUT)) {
                arg.mode = MODE_INOUT;
                arg.has_explicit_mode = true;
                arg.mode_len = atok.length;
            } else if (match_tok(p, TK_TAKE)) {
                arg.mode = MODE_TAKE;
                arg.has_explicit_mode = true;
                arg.mode_len = atok.length;
            }
            Expr *ct = arg.has_explicit_mode ? NULL : try_parse_compound_type_arg(p);
            arg.expr = ct != NULL ? ct : parse_expr(p, true);
            buf[count] = arg;
            count += 1u;
        } while (match_tok(p, TK_COMMA) && !p->failed);
    }
    *out_count = count;
    if (count == 0u) {
        return NULL;
    }
    CallArg *args = (CallArg *)arena_alloc(p->arena, sizeof(CallArg) * (size_t)count);
    memcpy(args, buf, sizeof(CallArg) * (size_t)count);
    return args;
}

static Expr *parse_struct_lit(Parser *p, Token struct_tok) {
    assert(p != NULL);
    Expr *expr = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    expr->kind = EX_STRUCT_LIT;
    expr->line = struct_tok.line;
    expr->col = struct_tok.col;
    copy_ident(expr->u.slit.struct_name, struct_tok);
    (void)expect_tok(p, TK_LBRACE, "'{'");
    FieldInit buf[RAIN_FIELD_COUNT_MAX];
    uint32_t count = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (count >= RAIN_FIELD_COUNT_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "too many struct literal fields", "reduce struct field count");
            p->failed = true;
            break;
        }
        Token field_tok = expect_tok(p, TK_LOWER, "field name");
        (void)expect_tok(p, TK_COLON, "':'");
        Expr *val = parse_expr(p, true);
        memset(&buf[count], 0, sizeof(FieldInit));
        copy_ident(buf[count].name, field_tok);
        buf[count].value = val;
        buf[count].line = field_tok.line;
        count += 1u;
        if (!match_tok(p, TK_COMMA)) {
            break;
        }
    }
    (void)expect_tok(p, TK_RBRACE, "'}'");
    expr->u.slit.init_count = count;
    if (count > 0u) {
        FieldInit *inits = (FieldInit *)arena_alloc(p->arena, sizeof(FieldInit) * (size_t)count);
        memcpy(inits, buf, sizeof(FieldInit) * (size_t)count);
        expr->u.slit.inits = inits;
    }
    return expr;
}

static uint32_t parse_type_arg_list(Parser *p, TypeRef *out[RAIN_TYPE_PARAM_MAX]) {
    uint32_t count = 0u;
    do {
        if (count >= RAIN_TYPE_PARAM_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "too many type arguments", "keep type arguments <= 8");
            p->failed = true;
            break;
        }
        out[count++] = parse_type(p);
    } while (match_tok(p, TK_COMMA) && !p->failed);
    (void)expect_tok(p, TK_RPAREN, "')'");
    return count;
}

static Expr *parse_enum_lit_tail(Parser *p, Token etok, TypeRef *targs[RAIN_TYPE_PARAM_MAX],
                                 uint32_t tcnt) {
    Expr *expr = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    expr->kind = EX_ENUM_LIT;
    expr->line = etok.line;
    expr->col = etok.col;
    copy_ident(expr->u.elit.enum_name, etok);
    expr->u.elit.type_arg_count = tcnt;
    for (uint32_t i = 0u; i < tcnt; i++) { expr->u.elit.type_args[i] = targs[i]; }
    Token vtok = expect_tok(p, TK_UPPER, "variant name");
    copy_ident(expr->u.elit.variant_name, vtok);
    if (match_tok(p, TK_LPAREN)) {
        uint32_t cnt = 0u;
        while (peek(p, 0u).kind != TK_RPAREN && peek(p, 0u).kind != TK_EOF && !p->failed) {
            if (cnt >= RAIN_VARIANT_ARG_MAX) {
                diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                         "too many enum variant arguments", "at most 4 fields per variant");
                p->failed = true;
                break;
            }
            expr->u.elit.args[cnt++] = parse_expr(p, true);
            if (!match_tok(p, TK_COMMA)) { break; }
        }
        expr->u.elit.arg_count = cnt;
        (void)expect_tok(p, TK_RPAREN, "')'");
    }
    return expr;
}

static Expr *parse_upper_primary(Parser *p, Token tok, bool allow_slit) {
    if (allow_slit && peek(p, 1u).kind == TK_LBRACE) {
        (void)advance_tok(p);
        return parse_struct_lit(p, tok);
    }
    const char *cast_lower = NULL;
    if (peek(p, 1u).kind == TK_LPAREN && is_upper_scalar_cast(tok, &cast_lower)) {
        (void)advance_tok(p);
        (void)advance_tok(p);
        Expr *expr = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        expr->line = tok.line;
        expr->col = tok.col;
        expr->kind = EX_CALL;
        strcpy(expr->u.call.callee, cast_lower);
        expr->u.call.args = parse_call_args(p, &expr->u.call.arg_count);
        (void)expect_tok(p, TK_RPAREN, "')'");
        return expr;
    }
    if (peek(p, 1u).kind == TK_LPAREN) {
        (void)advance_tok(p);
        (void)advance_tok(p);
        TypeRef *targs[RAIN_TYPE_PARAM_MAX];
        uint32_t tcnt = parse_type_arg_list(p, targs);
        if (allow_slit && peek(p, 0u).kind == TK_LBRACE) {
            Expr *se = parse_struct_lit(p, tok);
            se->u.slit.type_arg_count = tcnt;
            for (uint32_t i = 0u; i < tcnt; i++) { se->u.slit.type_args[i] = targs[i]; }
            return se;
        }
        if (match_tok(p, TK_DOT)) {
            return parse_enum_lit_tail(p, tok, targs, tcnt);
        }
        diag_add(p->dl, "R002", peek(p, 0u).line, peek(p, 0u).col,
                 "expected '{' or '.Variant' after generic type arguments",
                 "write Type(Args) { ... } or Enum(Args).Variant");
        p->failed = true;
        return (Expr *)arena_alloc(p->arena, sizeof(Expr));
    }
    if (peek(p, 1u).kind == TK_DOT && peek(p, 2u).kind == TK_UPPER) {
        (void)advance_tok(p);
        (void)advance_tok(p);
        TypeRef *none_args[RAIN_TYPE_PARAM_MAX];
        return parse_enum_lit_tail(p, tok, none_args, 0u);
    }
    Expr *expr = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    expr->line = tok.line;
    expr->col = tok.col;
    if (peek(p, 1u).kind == TK_DOT && peek(p, 2u).kind == TK_LOWER &&
        peek(p, 3u).kind == TK_LPAREN) {
        (void)advance_tok(p);
        (void)advance_tok(p);
        Token fn_tok = advance_tok(p);
        (void)advance_tok(p);
        expr->kind = EX_CALL;
        copy_ident(expr->u.call.callee_mod, tok);
        copy_ident(expr->u.call.callee, fn_tok);
        expr->u.call.args = parse_call_args(p, &expr->u.call.arg_count);
        (void)expect_tok(p, TK_RPAREN, "')'");
        return expr;
    }
    (void)advance_tok(p);
    expr->kind = EX_TYPE_ARG;
    copy_ident(expr->u.type_arg_name, tok);
    expr->type_arg_ref = type_make(p->arena, expr->u.type_arg_name, NULL, NULL);
    return expr;
}

static void report_bad_primary(Parser *p, Token tok) {
    if (tok.kind == TK_IF || tok.kind == TK_MATCH) {
        diag_add(p->dl, "R002", tok.line, tok.col,
                 "expected expression ('if'/'match' expressions cannot nest inside operators)",
                 "bind with 'let x = if ... { yield ... } else { yield ... }' "
                 "or 'let x = match ...'");
        p->failed = true;
        return;
    }
    if (tok.kind == TK_WHEN || tok.kind == TK_ISOLATE) {
        diag_add(p->dl, "R002", tok.line, tok.col,
                 "expected expression ('when'/'isolate' cannot be nested inside expressions)",
                 "bind with 'let x = when (...) { ... }' or 'let x = isolate { ... }' first");
        p->failed = true;
        return;
    }
    (void)expect_tok(p, TK_LOWER, "expression");
}

static void parse_closure_params(Parser *p, ClosureData *cd) {
    while (peek(p, 0u).kind != TK_PIPE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (cd->param_count >= RAIN_FN_TYPE_PARAM_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "too many closure parameters", "keep closure parameters <= 8");
            p->failed = true;
            break;
        }
        uint32_t idx = cd->param_count;
        if (peek(p, 0u).kind == TK_UNDERSCORE) {
            Token pn = advance_tok(p);
            snprintf(cd->params[idx].name, RAIN_IDENT_LEN_MAX, "_u%u", idx);
            cd->params[idx].line = pn.line;
        } else {
            Token pn = expect_tok(p, TK_LOWER, "closure parameter name");
            copy_ident(cd->params[idx].name, pn);
            check_param_name(p, cd->params, idx, pn);
            cd->params[idx].line = pn.line;
        }
        cd->params[idx].mode = MODE_TAKE;
        if (match_tok(p, TK_COLON)) {
            cd->params[idx].mode = parse_callback_mode(p);
            cd->params[idx].type_ref = parse_type(p);
            cd->param_has_type[idx] = true;
        }
        cd->param_count += 1u;
        if (!match_tok(p, TK_COMMA)) { break; }
    }
    (void)expect_tok(p, TK_PIPE, "'|'");
}

static Expr *parse_closure_expr(Parser *p) {
    assert(p != NULL);
    Token pipe_tok = expect_tok(p, TK_PIPE, "'|'");
    Expr *expr = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    expr->kind = EX_CLOSURE;
    expr->line = pipe_tok.line;
    expr->col = pipe_tok.col;
    ClosureData *cd = (ClosureData *)arena_alloc(p->arena, sizeof(ClosureData));
    expr->u.closure = cd;
    if (!match_tok(p, TK_PIPE)) {
        parse_closure_params(p, cd);
    }
    if (match_tok(p, TK_ARROW)) {
        cd->ret_annot = parse_callback_return(p);
        if (match_tok(p, TK_WITH)) {
            do {
                Token ef = expect_tok(p, TK_UPPER, "effect name");
                char ename[RAIN_IDENT_LEN_MAX];
                copy_ident(ename, ef);
                uint32_t bit = effect_bit_by_name(ename);
                if (bit == 0u) {
                    diag_add(p->dl, "R501", ef.line, ef.col,
                             "unknown effect in closure annotation",
                             "use 'with Panic' or omit capability effects");
                } else {
                    cd->eff_annot |= bit;
                }
            } while (match_tok(p, TK_COMMA) && !p->failed);
        }
    }
    if (match_tok(p, TK_FAT_ARROW)) {
        Token at = peek(p, 0u);
        Stmt *rst = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
        rst->kind = ST_RETURN;
        rst->line = at.line;
        rst->col = at.col;
        rst->u.ret_st.value = parse_expr(p, true);
        Stmt **body = (Stmt **)arena_alloc(p->arena, sizeof(Stmt *));
        body[0] = rst;
        cd->body = body;
        cd->body_count = 1u;
        cd->is_expr_body = true;
    } else {
        cd->body = parse_block(p, &cd->body_count);
    }
    return expr;
}

static Expr *parse_array_primary(Parser *p, Token lb) {
    (void)advance_tok(p);
    Expr *expr = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    expr->line = lb.line;
    expr->col = lb.col;
    if (!enter_depth(p, lb)) { return expr; }
    if (peek(p, 0u).kind == TK_RBRACKET) {
        diag_add(p->dl, "R002", lb.line, lb.col, "empty array literal '[]' is not allowed",
                 "arrays must contain at least one element");
        p->failed = true;
        leave_depth(p);
        return expr;
    }
    Expr *first = parse_expr(p, true);
    if (match_tok(p, TK_SEMI)) {
        Expr *cnt = parse_expr(p, true);
        (void)expect_tok(p, TK_RBRACKET, "']'");
        expr->kind = EX_ARRAY_REPEAT;
        expr->u.array_repeat.value = first;
        expr->u.array_repeat.count_expr = cnt;
        leave_depth(p);
        return expr;
    }
    uint32_t cap = 8u;
    uint32_t count = 0u;
    Expr **elems = (Expr **)arena_alloc(p->arena, sizeof(Expr *) * (size_t)cap);
    elems[count++] = first;
    while (match_tok(p, TK_COMMA) && !p->failed) {
        if (peek(p, 0u).kind == TK_RBRACKET || peek(p, 0u).kind == TK_EOF) { break; }
        if (count >= cap) {
            Expr **next = (Expr **)arena_grow_array(
                p->arena, elems, count, &cap, sizeof(Expr *), RAIN_ARRAY_LEN_MAX);
            if (next == NULL) {
                diag_add(p->dl, "R003", lb.line, lb.col,
                         "array literal exceeds maximum length (65536)",
                         "keep fixed array length <= 65536");
                p->failed = true;
                break;
            }
            elems = next;
        }
        elems[count++] = parse_expr(p, true);
    }
    (void)expect_tok(p, TK_RBRACKET, "']'");
    expr->kind = EX_ARRAY_LIT;
    expr->u.array_lit.elems = elems;
    expr->u.array_lit.count = count;
    leave_depth(p);
    return expr;
}

static Expr *parse_primary(Parser *p, bool allow_slit) {
    assert(p != NULL);
    Token tok = peek(p, 0u);
    if (tok.kind == TK_LBRACKET) { return parse_array_primary(p, tok); }
    if (tok.kind == TK_LPAREN) {
        (void)advance_tok(p);
        if (match_tok(p, TK_RPAREN)) {
            Expr *u = (Expr *)arena_alloc(p->arena, sizeof(Expr));
            u->kind = EX_UNIT; u->line = tok.line; u->col = tok.col;
            return u;
        }
        Expr *inner = parse_expr(p, true);
        (void)expect_tok(p, TK_RPAREN, "')'");
        return inner;
    }
    if (tok.kind == TK_UPPER) { return parse_upper_primary(p, tok, allow_slit); }
    Expr *expr = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    expr->line = tok.line;
    expr->col = tok.col;
    if (tok.kind == TK_INT || tok.kind == TK_CHAR) {
        (void)advance_tok(p);
        expr->kind = EX_INT; expr->u.int_value = tok.int_value;
        return expr;
    }
    if (tok.kind == TK_FLOAT) {
        (void)advance_tok(p);
        expr->kind = EX_FLOAT; expr->u.float_value = tok.float_value;
        return expr;
    }
    if (tok.kind == TK_STR) {
        (void)advance_tok(p);
        expr->kind = EX_STR;
        expr->u.str_lit.bytes = tok.start;
        expr->u.str_lit.length = tok.length;
        return expr;
    }
    if (tok.kind == TK_TRUE || tok.kind == TK_FALSE) {
        (void)advance_tok(p);
        expr->kind = EX_BOOL; expr->u.bool_value = (tok.kind == TK_TRUE);
        return expr;
    }
    if (tok.kind == TK_OK || tok.kind == TK_ERR) {
        (void)advance_tok(p);
        (void)expect_tok(p, TK_LPAREN, "'('");
        expr->kind = (tok.kind == TK_OK) ? EX_OK : EX_ERR;
        expr->u.wrap.inner = parse_expr(p, true);
        (void)expect_tok(p, TK_RPAREN, "')'");
        return expr;
    }
    if (tok.kind == TK_LOWER) {
        (void)advance_tok(p);
        if (match_tok(p, TK_LPAREN)) {
            expr->kind = EX_CALL;
            copy_ident(expr->u.call.callee, tok);
            expr->u.call.args = parse_call_args(p, &expr->u.call.arg_count);
            (void)expect_tok(p, TK_RPAREN, "')'");
            return expr;
        }
        expr->kind = EX_VAR; copy_ident(expr->u.var_name, tok);
        return expr;
    }
    report_bad_primary(p, tok);
    return expr;
}

static Expr *parse_postfix(Parser *p, bool allow_slit) {
    Expr *expr = parse_primary(p, allow_slit);
    uint32_t chain = 0u;
    while (!p->failed) {
        if (p->depth + chain + 1u >= RAIN_AST_DEPTH_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "postfix chain exceeds maximum AST depth", "split chained access");
            p->failed = true;
            break;
        }
        if (match_tok(p, TK_DOT)) {
            Token field_tok = expect_tok(p, TK_LOWER, "field name");
            Expr *node = (Expr *)arena_alloc(p->arena, sizeof(Expr));
            node->kind = EX_FIELD;
            node->line = field_tok.line;
            node->col = field_tok.col;
            node->u.field.base = expr;
            copy_ident(node->u.field.field_name, field_tok);
            expr = node;
            chain += 1u;
        } else if (peek(p, 0u).kind == TK_LBRACKET) {
            Token lb = advance_tok(p);
            Expr *idx = parse_expr(p, true);
            if (match_tok(p, TK_DOTDOT)) {
                Expr *end_ex = parse_expr(p, true);
                (void)expect_tok(p, TK_RBRACKET, "']'");
                Expr *node = (Expr *)arena_alloc(p->arena, sizeof(Expr));
                node->kind = EX_SUBSLICE;
                node->line = lb.line;
                node->col = lb.col;
                node->u.subslice.base = expr;
                node->u.subslice.start = idx;
                node->u.subslice.end = end_ex;
                expr = node;
            } else {
                (void)expect_tok(p, TK_RBRACKET, "']'");
                Expr *node = (Expr *)arena_alloc(p->arena, sizeof(Expr));
                node->kind = EX_INDEX;
                node->line = lb.line;
                node->col = lb.col;
                node->u.index_expr.base = expr;
                node->u.index_expr.index = idx;
                expr = node;
            }
            chain += 1u;
        } else {
            break;
        }
    }
    return expr;
}

static Expr *build_try_else_expr(Parser *p, Token tok, Expr *inner, Expr *alt) {
    Stmt *rst = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    rst->kind = ST_RETURN;
    rst->line = alt->line;
    rst->col = alt->col;
    rst->u.ret_st.value = alt;
    Stmt **body = (Stmt **)arena_alloc(p->arena, sizeof(Stmt *));
    body[0] = rst;
    ClosureData *cd = (ClosureData *)arena_alloc(p->arena, sizeof(ClosureData));
    snprintf(cd->params[0].name, RAIN_IDENT_LEN_MAX, "_rain_te");
    cd->params[0].line = alt->line;
    cd->params[0].mode = MODE_TAKE;
    cd->param_count = 1u;
    cd->body = body;
    cd->body_count = 1u;
    cd->is_expr_body = true;
    Expr *clos = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    clos->kind = EX_CLOSURE;
    clos->line = alt->line;
    clos->col = alt->col;
    clos->u.closure = cd;
    Expr *call = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    call->kind = EX_CALL;
    call->line = tok.line;
    call->col = tok.col;
    snprintf(call->u.call.callee, RAIN_IDENT_LEN_MAX, "map_err");
    call->u.call.args = (CallArg *)arena_alloc(p->arena, sizeof(CallArg) * 2u);
    call->u.call.arg_count = 2u;
    call->u.call.is_try_else = true;
    call->u.call.args[0].expr = inner;
    call->u.call.args[0].mode = MODE_TAKE;
    call->u.call.args[0].line = inner->line;
    call->u.call.args[1].expr = clos;
    call->u.call.args[1].mode = MODE_TAKE;
    call->u.call.args[1].line = alt->line;
    Expr *res = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    res->kind = EX_TRY;
    res->line = tok.line;
    res->col = tok.col;
    res->u.wrap.inner = call;
    return res;
}

static Expr *parse_unary(Parser *p, bool allow_slit) {
    Token tok = peek(p, 0u);
    if (!enter_depth(p, tok)) {
        return (Expr *)arena_alloc(p->arena, sizeof(Expr));
    }
    Expr *result = NULL;
    if (tok.kind == TK_TRY) {
        (void)advance_tok(p);
        Expr *inner = parse_postfix(p, allow_slit);
        if (match_tok(p, TK_ELSE)) {
            Expr *alt = parse_unary(p, allow_slit);
            result = build_try_else_expr(p, tok, inner, alt);
        } else {
            result = (Expr *)arena_alloc(p->arena, sizeof(Expr));
            result->kind = EX_TRY;
            result->line = tok.line;
            result->col = tok.col;
            result->u.wrap.inner = inner;
        }
    } else if (tok.kind == TK_MINUS || tok.kind == TK_NOT || tok.kind == TK_TILDE) {
        (void)advance_tok(p);
        result = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        result->kind = EX_UNARY;
        result->line = tok.line;
        result->col = tok.col;
        result->u.unary.op = tok.kind;
        result->u.unary.operand = parse_unary(p, allow_slit);
    } else {
        result = parse_postfix(p, allow_slit);
    }
    leave_depth(p);
    assert(result != NULL);
    return result;
}

static uint32_t expr_tree_depth(const Expr *e) {
    uint32_t d = 0u;
    while (e != NULL && e->kind == EX_BINARY && d < RAIN_AST_DEPTH_MAX) {
        d += 1u;
        e = e->u.binary.lhs;
    }
    return d;
}

static Expr *make_binary(Parser *p, TokKind op, Expr *lhs, Expr *rhs, Token tok) {
    assert(lhs != NULL);
    assert(rhs != NULL);
    if (p->depth + expr_tree_depth(lhs) + 2u >= RAIN_AST_DEPTH_MAX) {
        if (!p->failed) {
            diag_add(p->dl, "R003", tok.line, tok.col,
                     "expression chain exceeds compiler AST depth limit",
                     "split chained expression into intermediate bindings");
            p->failed = true;
        }
        return lhs;
    }
    Expr *expr = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    expr->kind = EX_BINARY;
    expr->line = tok.line;
    expr->col = tok.col;
    expr->u.binary.op = op;
    expr->u.binary.lhs = lhs;
    expr->u.binary.rhs = rhs;
    return expr;
}

static Expr *parse_mul(Parser *p, bool allow_slit) {
    Expr *lhs = parse_unary(p, allow_slit);
    while (!p->failed) {
        TokKind k = peek(p, 0u).kind;
        if (k != TK_STAR && k != TK_STAR_WRAP && k != TK_SLASH && k != TK_PERCENT) {
            break;
        }
        Token op_tok = advance_tok(p);
        lhs = make_binary(p, op_tok.kind, lhs, parse_unary(p, allow_slit), op_tok);
    }
    return lhs;
}

static Expr *parse_add(Parser *p, bool allow_slit) {
    Expr *lhs = parse_mul(p, allow_slit);
    while (!p->failed) {
        TokKind k = peek(p, 0u).kind;
        if (k != TK_PLUS && k != TK_MINUS && k != TK_PLUS_WRAP && k != TK_MINUS_WRAP) {
            break;
        }
        Token op_tok = advance_tok(p);
        lhs = make_binary(p, op_tok.kind, lhs, parse_mul(p, allow_slit), op_tok);
    }
    return lhs;
}

static Expr *parse_shift(Parser *p, bool allow_slit) {
    Expr *lhs = parse_add(p, allow_slit);
    while (!p->failed) {
        TokKind k = peek(p, 0u).kind;
        if (k != TK_SHL && k != TK_SHR) { break; }
        Token op_tok = advance_tok(p);
        lhs = make_binary(p, op_tok.kind, lhs, parse_add(p, allow_slit), op_tok);
    }
    return lhs;
}

static Expr *parse_bitand(Parser *p, bool allow_slit) {
    Expr *lhs = parse_shift(p, allow_slit);
    while (peek(p, 0u).kind == TK_AMP && !p->failed) {
        Token op_tok = advance_tok(p);
        lhs = make_binary(p, op_tok.kind, lhs, parse_shift(p, allow_slit), op_tok);
    }
    return lhs;
}

static Expr *parse_bitxor(Parser *p, bool allow_slit) {
    Expr *lhs = parse_bitand(p, allow_slit);
    while (peek(p, 0u).kind == TK_CARET && !p->failed) {
        Token op_tok = advance_tok(p);
        lhs = make_binary(p, op_tok.kind, lhs, parse_bitand(p, allow_slit), op_tok);
    }
    return lhs;
}

static Expr *parse_bitor(Parser *p, bool allow_slit) {
    Expr *lhs = parse_bitxor(p, allow_slit);
    while (peek(p, 0u).kind == TK_PIPE && !p->failed) {
        Token op_tok = advance_tok(p);
        lhs = make_binary(p, op_tok.kind, lhs, parse_bitxor(p, allow_slit), op_tok);
    }
    return lhs;
}

static Expr *parse_cmp(Parser *p, bool allow_slit) {
    Expr *lhs = parse_bitor(p, allow_slit);
    TokKind k = peek(p, 0u).kind;
    if (k == TK_EQEQ || k == TK_BANGEQ || k == TK_LT || k == TK_GT || k == TK_LE || k == TK_GE) {
        Token op_tok = advance_tok(p);
        lhs = make_binary(p, op_tok.kind, lhs, parse_bitor(p, allow_slit), op_tok);
    }
    return lhs;
}

static Expr *parse_and(Parser *p, bool allow_slit) {
    Expr *lhs = parse_cmp(p, allow_slit);
    while (peek(p, 0u).kind == TK_AND && !p->failed) {
        Token op_tok = advance_tok(p);
        lhs = make_binary(p, op_tok.kind, lhs, parse_cmp(p, allow_slit), op_tok);
    }
    return lhs;
}

static Expr *parse_expr(Parser *p, bool allow_slit) {
    Token tok = peek(p, 0u);
    if (!enter_depth(p, tok)) {
        return (Expr *)arena_alloc(p->arena, sizeof(Expr));
    }
    if (allow_slit && tok.kind == TK_PIPE) {
        Expr *ce = parse_closure_expr(p);
        leave_depth(p);
        return ce;
    }
    Expr *lhs = parse_and(p, allow_slit);
    while (peek(p, 0u).kind == TK_OR && !p->failed) {
        Token op_tok = advance_tok(p);
        lhs = make_binary(p, op_tok.kind, lhs, parse_and(p, allow_slit), op_tok);
    }
    leave_depth(p);
    assert(lhs != NULL);
    return lhs;
}

static Stmt **parse_block(Parser *p, uint32_t *out_count);
static Stmt *parse_stmt(Parser *p);

static Stmt *parse_unpack_stmt(Parser *p, Stmt *st) {
    Token struct_tok = advance_tok(p);
    TypeRef *targs[RAIN_TYPE_PARAM_MAX];
    uint32_t tcnt = 0u;
    if (match_tok(p, TK_LPAREN)) {
        tcnt = parse_type_arg_list(p, targs);
    }
    (void)expect_tok(p, TK_LBRACE, "'{'");
    FieldBind buf[RAIN_FIELD_COUNT_MAX];
    uint32_t count = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (count >= RAIN_FIELD_COUNT_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "too many destructured fields", "reduce struct field count");
            p->failed = true;
            break;
        }
        Token field_tok = expect_tok(p, TK_LOWER, "field name");
        (void)expect_tok(p, TK_COLON, "':'");
        memset(&buf[count], 0, sizeof(FieldBind));
        copy_ident(buf[count].field_name, field_tok);
        buf[count].line = field_tok.line;
        if (match_tok(p, TK_UNDERSCORE)) {
            buf[count].is_discard = true;
        } else {
            Token bind_tok = expect_tok(p, TK_LOWER, "binding name or '_'");
            copy_ident(buf[count].bind_name, bind_tok);
        }
        count += 1u;
        if (!match_tok(p, TK_COMMA)) {
            break;
        }
    }
    (void)expect_tok(p, TK_RBRACE, "'}'");
    (void)expect_tok(p, TK_EQ, "'='");
    st->kind = ST_UNPACK;
    copy_ident(st->u.unpack_st.struct_name, struct_tok);
    st->u.unpack_st.type_arg_count = tcnt;
    for (uint32_t i = 0u; i < tcnt; i++) { st->u.unpack_st.type_args[i] = targs[i]; }
    st->u.unpack_st.bind_count = count;
    if (count > 0u) {
        FieldBind *binds = (FieldBind *)arena_alloc(p->arena, sizeof(FieldBind) * (size_t)count);
        memcpy(binds, buf, sizeof(FieldBind) * (size_t)count);
        st->u.unpack_st.binds = binds;
    }
    st->u.unpack_st.init = parse_expr(p, true);
    return st;
}

static Stmt *parse_if_stmt(Parser *p, Stmt *st) {
    Token if_tok = advance_tok(p);
    if (!enter_depth(p, if_tok)) {
        return st;
    }
    st->kind = ST_IF;
    st->u.if_st.cond = parse_expr(p, false);
    st->u.if_st.then_stmts = parse_block(p, &st->u.if_st.then_count);
    if (match_tok(p, TK_ELSE)) {
        if (peek(p, 0u).kind == TK_IF) {
            Stmt **arr = (Stmt **)arena_alloc(p->arena, sizeof(Stmt *));
            arr[0] = parse_stmt(p);
            st->u.if_st.else_stmts = arr;
            st->u.if_st.else_count = 1u;
        } else {
            st->u.if_st.else_stmts = parse_block(p, &st->u.if_st.else_count);
        }
    }
    leave_depth(p);
    return st;
}

static void parse_close_clause(Parser *p, char mod[RAIN_IDENT_LEN_MAX],
                               char fn[RAIN_IDENT_LEN_MAX], char arg[RAIN_IDENT_LEN_MAX]) {
    if (peek(p, 0u).kind == TK_UPPER && peek(p, 1u).kind == TK_DOT) {
        copy_ident(mod, advance_tok(p));
        (void)advance_tok(p);
    }
    copy_ident(fn, expect_tok(p, TK_LOWER, "close function"));
    (void)expect_tok(p, TK_LPAREN, "'('");
    (void)expect_tok(p, TK_TAKE, "'take'");
    copy_ident(arg, expect_tok(p, TK_LOWER, "close variable"));
    (void)expect_tok(p, TK_RPAREN, "')'");
}

static Stmt *parse_with_stmt(Parser *p, Stmt *st) {
    (void)advance_tok(p);
    if (match_tok(p, TK_COWN)) {
        st->kind = ST_WITH_COWN;
        copy_ident(st->u.with_cown_st.name, expect_tok(p, TK_LOWER, "cown variable"));
        (void)expect_tok(p, TK_EQ, "'='");
        st->u.with_cown_st.init = parse_expr(p, false);
        st->u.with_cown_st.body = parse_block(p, &st->u.with_cown_st.body_count);
        if (match_tok(p, TK_CLOSE)) {
            st->u.with_cown_st.has_close = true;
            parse_close_clause(p, st->u.with_cown_st.close_mod,
                               st->u.with_cown_st.close_fn, st->u.with_cown_st.close_arg);
        }
        return st;
    }
    st->kind = ST_WITH;
    st->u.with_st.is_mut = match_tok(p, TK_VAR);
    copy_ident(st->u.with_st.name, expect_tok(p, TK_LOWER, "resource variable"));
    (void)expect_tok(p, TK_EQ, "'='");
    st->u.with_st.init = parse_expr(p, false);
    st->u.with_st.body = parse_block(p, &st->u.with_st.body_count);
    (void)expect_tok(p, TK_CLOSE, "'close'");
    parse_close_clause(p, st->u.with_st.close_mod,
                       st->u.with_st.close_fn, st->u.with_st.close_arg);
    return st;
}

static void parse_when_arms(Parser *p, WhenArm **out_arms, uint32_t *out_count) {
    WhenArm buf[RAIN_WHEN_ARM_MAX];
    uint32_t acnt = 0u;
    do {
        if (acnt >= RAIN_WHEN_ARM_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "too many arms in when chain", "use at most 8 arms per when");
            p->failed = true;
            break;
        }
        Token wtok = expect_tok(p, TK_WHEN, "'when'");
        WhenArm *arm = &buf[acnt];
        memset(arm, 0, sizeof(*arm));
        arm->line = wtok.line;
        (void)expect_tok(p, TK_LPAREN, "'('");
        uint32_t count = 0u;
        do {
            if (count >= RAIN_WHEN_COWN_MAX) {
                diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                         "too many cowns in when clause", "acquire at most 8 cowns per when");
                p->failed = true;
                break;
            }
            bool is_rd = false;
            if (match_tok(p, TK_READ)) { is_rd = true; }
            else { (void)match_tok(p, TK_INOUT); }
            Token cname = expect_tok(p, TK_LOWER, "cown variable name");
            copy_ident(arm->cowns[count], cname);
            arm->is_read[count] = is_rd;
            count += 1u;
        } while (match_tok(p, TK_COMMA) && !p->failed);
        (void)expect_tok(p, TK_RPAREN, "')'");
        arm->cown_count = count;
        arm->body = parse_block(p, &arm->body_count);
        acnt += 1u;
    } while (peek(p, 0u).kind == TK_OR && peek(p, 1u).kind == TK_WHEN &&
             (advance_tok(p), !p->failed));
    *out_count = acnt;
    if (acnt > 0u) {
        size_t bytes = sizeof(WhenArm) * (size_t)acnt;
        *out_arms = (WhenArm *)arena_alloc(p->arena, bytes);
        memcpy(*out_arms, buf, bytes);
    }
}

static Stmt *parse_match_stmt(Parser *p, Stmt *st);

static Stmt *parse_if_expr_stmt(Parser *p) {
    Token if_tok = advance_tok(p);
    Stmt *st = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    st->kind = ST_IF;
    st->line = if_tok.line;
    st->col = if_tok.col;
    if (!enter_depth(p, if_tok)) { return st; }
    st->u.if_st.cond = parse_expr(p, false);
    st->u.if_st.then_stmts = parse_block(p, &st->u.if_st.then_count);
    if (!match_tok(p, TK_ELSE)) {
        Token et = peek(p, 0u);
        diag_add(p->dl, "R002", et.line, et.col,
                 "value-producing 'if' expression requires an 'else' branch",
                 "add 'else { yield ... }' to cover all paths");
        p->failed = true;
        leave_depth(p);
        return st;
    }
    if (peek(p, 0u).kind == TK_IF) {
        Stmt **arr = (Stmt **)arena_alloc(p->arena, sizeof(Stmt *));
        arr[0] = parse_if_expr_stmt(p);
        st->u.if_st.else_stmts = arr;
        st->u.if_st.else_count = 1u;
    } else {
        st->u.if_st.else_stmts = parse_block(p, &st->u.if_st.else_count);
    }
    leave_depth(p);
    return st;
}

static Expr *parse_rhs_expr(Parser *p) {
    if (peek(p, 0u).kind == TK_WHEN) {
        Token wtok = peek(p, 0u);
        Expr *e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_WHEN;
        e->line = wtok.line;
        e->col = wtok.col;
        parse_when_arms(p, &e->u.when_ex.arms, &e->u.when_ex.arm_count);
        return e;
    }
    if (peek(p, 0u).kind == TK_ISOLATE) {
        Token itok = advance_tok(p);
        Expr *e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_ISOLATE;
        e->line = itok.line;
        e->col = itok.col;
        e->u.isolate_ex.body = parse_block(p, &e->u.isolate_ex.body_count);
        return e;
    }
    if (peek(p, 0u).kind == TK_IF) {
        Token itok = peek(p, 0u);
        Expr *e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_IF;
        e->line = itok.line;
        e->col = itok.col;
        e->u.branch_stmt = parse_if_expr_stmt(p);
        return e;
    }
    if (peek(p, 0u).kind == TK_MATCH) {
        Token mtok = peek(p, 0u);
        Stmt *ms = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
        ms->line = mtok.line;
        ms->col = mtok.col;
        Expr *e = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        e->kind = EX_MATCH;
        e->line = mtok.line;
        e->col = mtok.col;
        e->u.branch_stmt = parse_match_stmt(p, ms);
        return e;
    }
    return parse_expr(p, true);
}

static Stmt *parse_when_stmt(Parser *p, Stmt *st) {
    st->kind = ST_WHEN;
    parse_when_arms(p, &st->u.when_st.arms, &st->u.when_st.arm_count);
    return st;
}

static Stmt *parse_spawn_stmt(Parser *p, Stmt *st) {
    (void)advance_tok(p);
    (void)expect_tok(p, TK_LBRACKET, "'['");
    SpawnBlock *sb = (SpawnBlock *)arena_alloc(p->arena, sizeof(SpawnBlock));
    sb->line = st->line;
    if (peek(p, 0u).kind != TK_RBRACKET) {
        do {
            if (sb->capture_count >= RAIN_SPAWN_CAP_MAX) {
                diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                         "too many captures in spawn", "reduce captured variables");
                p->failed = true;
                break;
            }
            bool is_mut = match_tok(p, TK_VAR);
            bool is_take = !is_mut && match_tok(p, TK_TAKE);
            Token cn = expect_tok(p, TK_LOWER, "captured variable name");
            SpawnCapture *cap = &sb->captures[sb->capture_count++];
            copy_ident(cap->name, cn);
            cap->is_mut = is_mut;
            cap->is_take = is_take;
            cap->line = cn.line;
        } while (match_tok(p, TK_COMMA) && !p->failed);
    }
    (void)expect_tok(p, TK_RBRACKET, "']'");
    sb->body = parse_block(p, &sb->body_count);
    st->kind = ST_SPAWN;
    st->u.spawn_st = sb;
    return st;
}

static Stmt *parse_scope_stmt(Parser *p, Stmt *st) {
    (void)advance_tok(p);
    st->kind = ST_SCOPE;
    st->u.scope_st.body = parse_block(p, &st->u.scope_st.body_count);
    if (st->u.scope_st.body_count == 0u && !p->failed) {
        diag_add(p->dl, "R002", st->line, st->col, "empty scope",
                 "add spawn tasks inside the scope");
        p->failed = true;
    }
    return st;
}

static MatchArm parse_match_arm(Parser *p) {
    MatchArm arm;
    memset(&arm, 0, sizeof(arm));
    Token tok = peek(p, 0u);
    arm.line = tok.line;
    if (match_tok(p, TK_UNDERSCORE)) {
        arm.kind = PAT_WILD;
    } else if (tok.kind == TK_TRUE || tok.kind == TK_FALSE) {
        (void)advance_tok(p);
        arm.kind = PAT_BOOL;
        arm.bool_val = (tok.kind == TK_TRUE);
    } else if (tok.kind == TK_INT || tok.kind == TK_CHAR) {
        (void)advance_tok(p);
        arm.kind = PAT_INT;
        arm.int_val = (rain_i128)tok.int_value;
    } else if (match_tok(p, TK_MINUS)) {
        Token nt = expect_tok(p, TK_INT, "integer literal");
        arm.kind = PAT_INT;
        arm.int_val = -(rain_i128)nt.int_value;
    } else if (tok.kind == TK_OK || tok.kind == TK_ERR) {
        (void)advance_tok(p);
        arm.kind = (tok.kind == TK_OK) ? PAT_OK : PAT_ERR;
        (void)expect_tok(p, TK_LPAREN, "'('");
        if (match_tok(p, TK_UNDERSCORE)) { arm.is_discard[0] = true; }
        else { copy_ident(arm.binds[0], expect_tok(p, TK_LOWER, "binding name or '_'")); }
        arm.bind_count = 1u;
        (void)expect_tok(p, TK_RPAREN, "')'");
    } else {
        Token et = expect_tok(p, TK_UPPER, "enum name");
        (void)expect_tok(p, TK_DOT, "'.'");
        Token vt = expect_tok(p, TK_UPPER, "variant name");
        arm.kind = PAT_ENUM;
        copy_ident(arm.enum_name, et);
        copy_ident(arm.variant_name, vt);
        if (match_tok(p, TK_LPAREN)) {
            uint32_t cnt = 0u;
            do {
                if (cnt >= RAIN_VARIANT_ARG_MAX) {
                    diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                             "too many bindings in enum pattern", "at most 4 fields");
                    p->failed = true;
                    break;
                }
                if (match_tok(p, TK_UNDERSCORE)) { arm.is_discard[cnt] = true; }
                else { copy_ident(arm.binds[cnt], expect_tok(p, TK_LOWER, "binding or '_'")); }
                cnt += 1u;
            } while (match_tok(p, TK_COMMA) && !p->failed);
            arm.bind_count = cnt;
            (void)expect_tok(p, TK_RPAREN, "')'");
        }
    }
    (void)expect_tok(p, TK_FAT_ARROW, "'=>'");
    arm.body = parse_block(p, &arm.body_count);
    return arm;
}

static Stmt *parse_match_stmt(Parser *p, Stmt *st) {
    (void)advance_tok(p);
    st->kind = ST_MATCH;
    st->u.match_st.is_read = match_tok(p, TK_READ);
    st->u.match_st.scrutinee = parse_expr(p, false);
    (void)expect_tok(p, TK_LBRACE, "'{'");
    MatchArm *buf = NULL;
    uint32_t cnt = 0u;
    uint32_t cap = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (cnt >= cap) {
            MatchArm *next = (MatchArm *)arena_grow_array(
                p->arena, buf, cnt, &cap, sizeof(MatchArm), RAIN_TABLE_HARD_MAX);
            if (next == NULL) {
                diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                         "too many arms in match", "split match into helper functions");
                p->failed = true;
                break;
            }
            buf = next;
        }
        buf[cnt++] = parse_match_arm(p);
    }
    (void)expect_tok(p, TK_RBRACE, "'}'");
    if (cnt == 0u && !p->failed) {
        diag_add(p->dl, "R002", st->line, st->col,
                 "match statement must have at least one arm",
                 "add pattern => { ... } arms");
        p->failed = true;
    }
    st->u.match_st.arm_count = cnt;
    st->u.match_st.arms = cnt > 0u ? buf : NULL;
    return st;
}

static Stmt *parse_defer_stmt(Parser *p, Stmt *st, bool is_errdefer) {
    (void)advance_tok(p);
    st->kind = ST_DEFER;
    st->u.defer_st.is_errdefer = is_errdefer;
    if (peek(p, 0u).kind == TK_UPPER && peek(p, 1u).kind == TK_DOT) {
        copy_ident(st->u.defer_st.close_mod, advance_tok(p));
        (void)advance_tok(p);
    }
    copy_ident(st->u.defer_st.close_fn, expect_tok(p, TK_LOWER, "defer close function"));
    (void)expect_tok(p, TK_LPAREN, "'('");
    (void)expect_tok(p, TK_TAKE, "'take'");
    copy_ident(st->u.defer_st.close_arg, expect_tok(p, TK_LOWER, "deferred resource variable"));
    (void)expect_tok(p, TK_RPAREN, "')'");
    return st;
}

static bool is_assign_op(TokKind k) {
    return k == TK_EQ || k == TK_PLUSEQ || k == TK_MINUSEQ ||
           k == TK_PLUS_WRAP_EQ || k == TK_MINUS_WRAP_EQ;
}

static Expr *parse_lvalue(Parser *p) {
    Token base = expect_tok(p, TK_LOWER, "variable name");
    Expr *lhs = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    lhs->kind = EX_VAR;
    lhs->line = base.line;
    lhs->col = base.col;
    copy_ident(lhs->u.var_name, base);
    uint32_t chain = 0u;
    while (!p->failed) {
        if (p->depth + chain + 1u >= RAIN_AST_DEPTH_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "lvalue access chain exceeds maximum AST depth", "split chained access");
            p->failed = true;
            break;
        }
        if (match_tok(p, TK_DOT)) {
            Token ft = expect_tok(p, TK_LOWER, "field name");
            Expr *node = (Expr *)arena_alloc(p->arena, sizeof(Expr));
            node->kind = EX_FIELD;
            node->line = ft.line;
            node->col = ft.col;
            node->u.field.base = lhs;
            copy_ident(node->u.field.field_name, ft);
            lhs = node;
            chain += 1u;
        } else if (peek(p, 0u).kind == TK_LBRACKET) {
            Token lb = advance_tok(p);
            Expr *idx = parse_expr(p, true);
            (void)expect_tok(p, TK_RBRACKET, "']'");
            Expr *node = (Expr *)arena_alloc(p->arena, sizeof(Expr));
            node->kind = EX_INDEX;
            node->line = lb.line;
            node->col = lb.col;
            node->u.index_expr.base = lhs;
            node->u.index_expr.index = idx;
            lhs = node;
            chain += 1u;
        } else {
            break;
        }
    }
    return lhs;
}

static Stmt *parse_try_call_stmt(Parser *p, Stmt *st, Token tok) {
    (void)advance_tok(p);
    Token nt = peek(p, 0u);
    bool ok_call = (nt.kind == TK_LOWER) ||
                   (nt.kind == TK_UPPER && peek(p, 1u).kind == TK_DOT &&
                    peek(p, 2u).kind == TK_LOWER && peek(p, 3u).kind == TK_LPAREN);
    if (!ok_call) {
        diag_add(p->dl, "R002", nt.line, nt.col,
                 "statement 'try' requires a variable or function call",
                 "write 'try res', 'try fn_call(...)', or '_ = try expr'");
        p->failed = true;
        return st;
    }
    Expr *inner = parse_primary(p, true);
    Expr *w = NULL;
    if (match_tok(p, TK_ELSE)) {
        Expr *alt = parse_unary(p, true);
        w = build_try_else_expr(p, tok, inner, alt);
    } else {
        w = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        w->kind = EX_TRY;
        w->line = tok.line;
        w->col = tok.col;
        w->u.wrap.inner = inner;
    }
    st->kind = ST_CALL;
    st->u.call_st.call_expr = w;
    return st;
}

static Stmt *parse_let_or_var_stmt(Parser *p, Stmt *st, Token tok) {
    (void)advance_tok(p);
    if (tok.kind == TK_LET && peek(p, 0u).kind == TK_UPPER) {
        return parse_unpack_stmt(p, st);
    }
    if (peek(p, 0u).kind == TK_UNDERSCORE) {
        Token ut = advance_tok(p);
        uint32_t ec = ut.col + (ut.length > 0u ? ut.length : 1u);
        diag_add_span(p->dl, "R002", tok.line, tok.col, ut.line, ec,
                      "unexpected '_' after 'let'/'var'",
                      "to discard a value, write '_ = expr' instead of 'let _ = expr'");
        if (tok.kind == TK_LET && peek(p, 0u).kind == TK_EQ) {
            diag_attach_edit(p->dl, "Replace 'let _ = ' with '_ = '",
                             tok.line, tok.col, ut.line, ec, "_");
        }
        p->failed = true;
        return st;
    }
    Token name = expect_tok(p, TK_LOWER, "variable name");
    TypeRef *annot = NULL;
    if (match_tok(p, TK_COLON)) {
        annot = parse_type(p);
    }
    (void)expect_tok(p, TK_EQ, "'='");
    st->kind = ST_LET;
    st->u.let_st.is_mut = (tok.kind == TK_VAR);
    copy_ident(st->u.let_st.name, name);
    st->u.let_st.annot_type = annot;
    st->u.let_st.init = parse_rhs_expr(p);
    return st;
}

static Stmt *parse_stmt_simple(Parser *p, Stmt *st, Token tok) {
    if (tok.kind == TK_LET || tok.kind == TK_VAR) {
        return parse_let_or_var_stmt(p, st, tok);
    }
    if (tok.kind == TK_UNDERSCORE) {
        (void)advance_tok(p);
        (void)expect_tok(p, TK_EQ, "'='");
        st->kind = ST_DISCARD;
        st->u.discard_st.value = parse_rhs_expr(p);
        return st;
    }
    if (tok.kind == TK_RETURN) {
        (void)advance_tok(p);
        st->kind = ST_RETURN;
        st->u.ret_st.value = parse_rhs_expr(p);
        return st;
    }
    if (tok.kind == TK_BREAK) { (void)advance_tok(p); st->kind = ST_BREAK; return st; }
    if (tok.kind == TK_CONTINUE) { (void)advance_tok(p); st->kind = ST_CONTINUE; return st; }
    if (tok.kind == TK_RETRY) { (void)advance_tok(p); st->kind = ST_RETRY; return st; }
    if (tok.kind == TK_YIELD) {
        (void)advance_tok(p);
        st->kind = ST_YIELD;
        st->u.yield_st.value = parse_rhs_expr(p);
        return st;
    }
    if (tok.kind == TK_LOWER && peek(p, 1u).kind == TK_LPAREN) {
        st->kind = ST_CALL;
        st->u.call_st.call_expr = parse_primary(p, true);
        return st;
    }
    if (tok.kind == TK_LOWER) {
        st->kind = ST_ASSIGN;
        st->u.assign_st.lhs = parse_lvalue(p);
        Token op = peek(p, 0u);
        if (!is_assign_op(op.kind)) {
            (void)expect_tok(p, TK_EQ, "'=', '+=', '-=', '+%=', or '-%='");
            return st;
        }
        st->u.assign_st.op = advance_tok(p).kind;
        st->u.assign_st.value = parse_rhs_expr(p);
        return st;
    }
    if (tok.kind == TK_UPPER && peek(p, 1u).kind == TK_DOT &&
        peek(p, 2u).kind == TK_LOWER && peek(p, 3u).kind == TK_LPAREN) {
        st->kind = ST_CALL;
        st->u.call_st.call_expr = parse_primary(p, true);
        return st;
    }
    if (tok.kind == TK_TRY) {
        return parse_try_call_stmt(p, st, tok);
    }
    diag_add(p->dl, "R002", tok.line, tok.col, "unexpected statement token",
             "expected let, var, _, assignment, return, if, while, match, with, defer, or call");
    p->failed = true;
    (void)advance_tok(p);
    return st;
}

static Stmt *parse_for_stmt(Parser *p, Stmt *st) {
    assert(p != NULL);
    assert(st != NULL);
    (void)advance_tok(p);
    Token first = expect_tok(p, TK_LOWER, "loop variable name");
    if (match_tok(p, TK_COMMA)) {
        Token second = expect_tok(p, TK_LOWER, "loop item name");
        (void)expect_tok(p, TK_IN, "'in'");
        st->kind = ST_FOR_EACH;
        st->u.for_each_st.has_index = true;
        copy_ident(st->u.for_each_st.index_name, first);
        copy_ident(st->u.for_each_st.item_name, second);
        st->u.for_each_st.has_read_kw = match_tok(p, TK_READ);
        st->u.for_each_st.iter = parse_expr(p, false);
        st->u.for_each_st.body = parse_block(p, &st->u.for_each_st.body_count);
        return st;
    }
    (void)expect_tok(p, TK_IN, "'in'");
    if (match_tok(p, TK_READ)) {
        st->kind = ST_FOR_EACH;
        st->u.for_each_st.has_index = false;
        st->u.for_each_st.has_read_kw = true;
        copy_ident(st->u.for_each_st.item_name, first);
        st->u.for_each_st.iter = parse_expr(p, false);
        st->u.for_each_st.body = parse_block(p, &st->u.for_each_st.body_count);
        return st;
    }
    Expr *e0 = parse_expr(p, false);
    if (match_tok(p, TK_DOTDOT)) {
        st->kind = ST_FOR_RANGE;
        copy_ident(st->u.for_range_st.var_name, first);
        st->u.for_range_st.start = e0;
        st->u.for_range_st.end = parse_expr(p, false);
        st->u.for_range_st.body = parse_block(p, &st->u.for_range_st.body_count);
        return st;
    }
    st->kind = ST_FOR_EACH;
    st->u.for_each_st.has_index = false;
    st->u.for_each_st.has_read_kw = false;
    copy_ident(st->u.for_each_st.item_name, first);
    st->u.for_each_st.iter = e0;
    st->u.for_each_st.body = parse_block(p, &st->u.for_each_st.body_count);
    return st;
}

static Stmt *parse_stmt(Parser *p) {
    Token tok = peek(p, 0u);
    Stmt *st = (Stmt *)arena_alloc(p->arena, sizeof(Stmt));
    st->line = tok.line;
    st->col = tok.col;
    if (tok.kind == TK_IF) {
        return parse_if_stmt(p, st);
    }
    if (tok.kind == TK_WHILE) {
        (void)advance_tok(p);
        st->kind = ST_WHILE;
        st->u.while_st.cond = parse_expr(p, false);
        st->u.while_st.body = parse_block(p, &st->u.while_st.body_count);
        return st;
    }
    if (tok.kind == TK_FOR) {
        return parse_for_stmt(p, st);
    }
    if (tok.kind == TK_MATCH) {
        return parse_match_stmt(p, st);
    }
    if (tok.kind == TK_WITH) {
        return parse_with_stmt(p, st);
    }
    if (tok.kind == TK_DEFER || tok.kind == TK_ERRDEFER) {
        return parse_defer_stmt(p, st, tok.kind == TK_ERRDEFER);
    }
    if (tok.kind == TK_WHEN) {
        return parse_when_stmt(p, st);
    }
    if (tok.kind == TK_SPAWN) { return parse_spawn_stmt(p, st); }
    if (tok.kind == TK_SCOPE) {
        return parse_scope_stmt(p, st);
    }
    if (tok.kind == TK_HANDLE) {
        (void)advance_tok(p);
        st->kind = ST_HANDLE;
        copy_ident(st->u.handle_st.effect, expect_tok(p, TK_UPPER, "effect name"));
        (void)expect_tok(p, TK_WITH, "'with'");
        Token htok = expect_tok(p, TK_UPPER, "handler name");
        copy_ident(st->u.handle_st.handler, htok);
        st->u.handle_st.handler_line = htok.line;
        st->u.handle_st.handler_col = htok.col;
        st->u.handle_st.handler_len = htok.length;
        st->u.handle_st.body = parse_block(p, &st->u.handle_st.body_count);
        return st;
    }
    return parse_stmt_simple(p, st, tok);
}

static Stmt **parse_block(Parser *p, uint32_t *out_count) {
    assert(p != NULL);
    assert(out_count != NULL);
    Token open_tok = expect_tok(p, TK_LBRACE, "'{'");
    *out_count = 0u;
    if (!enter_depth(p, open_tok)) {
        return NULL;
    }
    Stmt **buf = NULL;
    uint32_t count = 0u;
    uint32_t cap = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (count >= cap) {
            Stmt **next = (Stmt **)arena_grow_array(
                p->arena, buf, count, &cap, sizeof(Stmt *), RAIN_TABLE_HARD_MAX);
            if (next == NULL) {
                diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                         "block exceeds statement limit",
                         "split large block into helper functions");
                p->failed = true;
                break;
            }
            buf = next;
        }
        buf[count] = parse_stmt(p);
        count += 1u;
    }
    (void)expect_tok(p, TK_RBRACE, "'}'");
    leave_depth(p);
    *out_count = count;
    return count > 0u ? buf : NULL;
}

static bool is_builtin_type_name(const char *nm) {
    static const char *const B[] = {
        "Int", "Float64", "Bool", "Unit", "Bytes", "ByteBuf", "Slice", "Result",
        "Arena", "FrozenArena", "Pool", "Handle", "PoolHandle",
        "List", "Map", "Set", "Cown", "WireView", "ExternPtr", "TcpListener", "TcpStream",
        "File", "UdpSocket", "UdpPacket", "Dir", "UnixListener", "UnixStream", "FileStat"
    };
    for (size_t i = 0u; i < sizeof(B) / sizeof(B[0]); i++) {
        if (strcmp(nm, B[i]) == 0) { return true; }
    }
    return false;
}

static void check_nominal_name(Parser *p, Token tok, const char *name) {
    if (is_builtin_type_name(name)) {
        diag_add(p->dl, "R305", tok.line, tok.col, "type declaration shadows a builtin type",
                 "choose a distinct name for the struct or enum");
    }
}

static bool has_param_name(const char arr[][RAIN_IDENT_LEN_MAX], uint32_t cnt, const char *nm) {
    for (uint32_t i = 0u; i < cnt; i++) {
        if (strcmp(arr[i], nm) == 0) { return true; }
    }
    return false;
}

static void parse_opt_trait_bounds(Parser *p,
                                   char out_bounds[RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX],
                                   uint32_t *out_bcount) {
    assert(p != NULL);
    assert(out_bcount != NULL);
    *out_bcount = 0u;
    if (!match_tok(p, TK_COLON)) { return; }
    do {
        Token bt = expect_tok(p, TK_UPPER, "trait name");
        if (*out_bcount >= RAIN_TRAIT_BOUND_MAX) {
            diag_add(p->dl, "R003", bt.line, bt.col,
                     "too many trait bounds on type parameter", "keep trait bounds <= 4");
            p->failed = true;
            break;
        }
        copy_ident(out_bounds[(*out_bcount)++], bt);
    } while (match_tok(p, TK_PLUS) && !p->failed);
}

static void parse_opt_generic_params(Parser *p,
                                     char out_types[RAIN_TYPE_PARAM_MAX][RAIN_IDENT_LEN_MAX],
                                     char out_bounds[RAIN_TYPE_PARAM_MAX][RAIN_TRAIT_BOUND_MAX]
                                                    [RAIN_IDENT_LEN_MAX],
                                     uint32_t out_bcounts[RAIN_TYPE_PARAM_MAX],
                                     uint32_t *out_type_count,
                                     char out_regs[RAIN_REGION_PARAM_MAX][RAIN_IDENT_LEN_MAX],
                                     uint32_t *out_reg_count,
                                     bool out_is_type[RAIN_REGION_PARAM_MAX],
                                     uint32_t *out_gen_count) {
    assert(p != NULL);
    uint32_t tc = 0u;
    uint32_t rc = 0u;
    uint32_t gc = 0u;
    if (!match_tok(p, TK_LBRACKET)) {
        if (out_type_count != NULL) { *out_type_count = 0u; }
        if (out_reg_count != NULL) { *out_reg_count = 0u; }
        if (out_gen_count != NULL) { *out_gen_count = 0u; }
        return;
    }
    do {
        Token tok = peek(p, 0u);
        if (gc >= RAIN_REGION_PARAM_MAX) {
            diag_add(p->dl, "R003", tok.line, tok.col,
                     "too many generic/region parameters", "keep total parameters <= 8");
            p->failed = true;
            break;
        }
        if (tok.kind == TK_UPPER) {
            (void)advance_tok(p);
            char nm[RAIN_IDENT_LEN_MAX];
            copy_ident(nm, tok);
            if (is_builtin_type_name(nm) || has_param_name(out_types, tc, nm)) {
                diag_add(p->dl, "R305", tok.line, tok.col,
                         "duplicate or reserved builtin name in generic type parameter",
                         "use distinct uppercase type parameter names like T, U");
            }
            uint32_t ti = tc++;
            strcpy(out_types[ti], nm);
            parse_opt_trait_bounds(p, out_bounds[ti], &out_bcounts[ti]);
            if (out_is_type != NULL) { out_is_type[gc] = true; }
            gc += 1u;
        } else {
            Token reg_tok = expect_tok(p, TK_LOWER, "type or region parameter");
            if (out_regs == NULL) {
                diag_add(p->dl, "R303", reg_tok.line, reg_tok.col,
                         "region parameters are not allowed on enums",
                         "use uppercase type parameters [T] on enums");
                p->failed = true;
                break;
            }
            char nm[RAIN_IDENT_LEN_MAX];
            copy_ident(nm, reg_tok);
            if (strcmp(nm, "static") == 0 || storage_width_by_name(nm) != SW_NONE ||
                has_param_name(out_regs, rc, nm)) {
                diag_add(p->dl, "R305", reg_tok.line, reg_tok.col,
                         "duplicate or reserved region parameter name",
                         "use distinct lowercase region names like r, r1");
            }
            strcpy(out_regs[rc++], nm);
            if (out_is_type != NULL) { out_is_type[gc] = false; }
            gc += 1u;
        }
    } while (match_tok(p, TK_COMMA) && !p->failed);
    (void)expect_tok(p, TK_RBRACKET, "']'");
    if (out_type_count != NULL) { *out_type_count = tc; }
    if (out_reg_count != NULL) { *out_reg_count = rc; }
    if (out_gen_count != NULL) { *out_gen_count = gc; }
}

static void parse_struct_modifier(Parser *p, StructDef *sd) {
    if (match_tok(p, TK_VALUE)) { sd->kind = SK_VALUE; return; }
    if (match_tok(p, TK_LINEAR)) { sd->kind = SK_LINEAR; return; }
    if (match_tok(p, TK_ARENA)) { sd->kind = SK_ARENA; return; }
    if (match_tok(p, TK_EXTERN)) { sd->kind = SK_EXTERN; return; }
    if (peek(p, 0u).kind != TK_LOWER) { return; }
    Token wt = advance_tok(p);
    char wname[RAIN_IDENT_LEN_MAX];
    copy_ident(wname, wt);
    if (strcmp(wname, "wire") != 0) {
        diag_add(p->dl, "R002", wt.line, wt.col, "unknown struct modifier",
                 "use value, linear, arena, extern, wire(le), or wire(be)");
        p->failed = true;
        return;
    }
    (void)expect_tok(p, TK_LPAREN, "'('");
    Token et = expect_tok(p, TK_LOWER, "'le' or 'be'");
    char ename[RAIN_IDENT_LEN_MAX];
    copy_ident(ename, et);
    (void)expect_tok(p, TK_RPAREN, "')'");
    if (strcmp(ename, "le") == 0) { sd->wire_endian = WIRE_LE; sd->kind = SK_VALUE; }
    else if (strcmp(ename, "be") == 0) { sd->wire_endian = WIRE_BE; sd->kind = SK_VALUE; }
    else {
        diag_add(p->dl, "R002", et.line, et.col, "expected 'le' or 'be' endianness in wire(...)",
                 "write wire(le) struct or wire(be) struct");
        p->failed = true;
    }
}

static StructDef parse_struct_decl(Parser *p, bool is_pub, const char *mod_name) {
    StructDef sd;
    memset(&sd, 0, sizeof(sd));
    sd.is_pub = is_pub;
    strncpy(sd.origin_module, mod_name, RAIN_IDENT_LEN_MAX - 1u);
    parse_struct_modifier(p, &sd);
    (void)expect_tok(p, TK_STRUCT, "'struct'");
    Token sn = expect_tok(p, TK_UPPER, "struct name");
    copy_ident(sd.name, sn);
    check_nominal_name(p, sn, sd.name);
    sd.line = sn.line;
    parse_opt_generic_params(p, sd.type_params, sd.type_bounds, sd.type_bound_count,
                             &sd.type_param_count, sd.region_params, &sd.region_param_count,
                             sd.generic_is_type, &sd.generic_param_count);
    (void)expect_tok(p, TK_LBRACE, "'{'");
    FieldDef buf[RAIN_FIELD_COUNT_MAX];
    uint32_t count = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (count >= RAIN_FIELD_COUNT_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "struct exceeds field limit", "split struct into smaller records");
            p->failed = true;
            break;
        }
        Token fn_tok = expect_tok(p, TK_LOWER, "field name");
        (void)expect_tok(p, TK_COLON, "':'");
        memset(&buf[count], 0, sizeof(FieldDef));
        copy_ident(buf[count].name, fn_tok);
        buf[count].type_ref = parse_type(p);
        buf[count].line = fn_tok.line;
        count += 1u;
        if (!match_tok(p, TK_COMMA)) {
            break;
        }
    }
    (void)expect_tok(p, TK_RBRACE, "'}'");
    sd.field_count = count;
    if (count > 0u) {
        sd.fields = (FieldDef *)arena_alloc(p->arena, sizeof(FieldDef) * (size_t)count);
        memcpy(sd.fields, buf, sizeof(FieldDef) * (size_t)count);
    }
    return sd;
}

static ParamDef *parse_fn_params(Parser *p, uint32_t *out_count) {
    ParamDef buf[RAIN_ARG_COUNT_MAX];
    uint32_t count = 0u;
    while (peek(p, 0u).kind != TK_RPAREN && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (count >= RAIN_ARG_COUNT_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "function exceeds parameter limit", "group parameters into a struct");
            p->failed = true;
            break;
        }
        Token pn = expect_tok(p, TK_LOWER, "param name");
        (void)expect_tok(p, TK_COLON, "':'");
        ParamMode pm = MODE_TAKE;
        memset(&buf[count], 0, sizeof(ParamDef));
        if (match_tok(p, TK_READ)) {
            pm = MODE_READ;
            if (peek(p, 0u).kind == TK_LBRACKET && peek(p, 1u).kind == TK_LOWER &&
                peek(p, 2u).kind == TK_RBRACKET) {
                (void)advance_tok(p);
                copy_ident(buf[count].mode_region, advance_tok(p));
                (void)advance_tok(p);
            }
        } else if (match_tok(p, TK_INOUT)) {
            pm = MODE_INOUT;
            if (peek(p, 0u).kind == TK_LBRACKET && peek(p, 1u).kind == TK_LOWER &&
                peek(p, 2u).kind == TK_RBRACKET) {
                (void)advance_tok(p);
                copy_ident(buf[count].mode_region, advance_tok(p));
                (void)advance_tok(p);
            }
        } else {
            (void)match_tok(p, TK_TAKE);
        }
        copy_ident(buf[count].name, pn);
        check_param_name(p, buf, count, pn);
        buf[count].mode = pm;
        buf[count].type_ref = parse_type(p);
        buf[count].line = pn.line;
        count += 1u;
        if (!match_tok(p, TK_COMMA)) {
            break;
        }
    }
    *out_count = count;
    if (count == 0u) {
        return NULL;
    }
    ParamDef *params = (ParamDef *)arena_alloc(p->arena, sizeof(ParamDef) * (size_t)count);
    memcpy(params, buf, sizeof(ParamDef) * (size_t)count);
    return params;
}

static FnDef parse_fn_sig_core(Parser *p, bool is_pub, const char *mod_name, bool allow_extern) {
    FnDef fd;
    memset(&fd, 0, sizeof(fd));
    fd.is_pub = is_pub;
    strncpy(fd.origin_module, mod_name, RAIN_IDENT_LEN_MAX - 1u);
    fd.is_extern = allow_extern && match_tok(p, TK_EXTERN);
    Token kw_fn = expect_tok(p, TK_FN, "'fn'");
    fd.src_start = kw_fn.start;
    Token fn_tok = expect_tok(p, TK_LOWER, "function name");
    copy_ident(fd.name, fn_tok);
    fd.line = fn_tok.line;
    parse_opt_generic_params(p, fd.type_params, fd.type_bounds, fd.type_bound_count,
                             &fd.type_param_count, fd.region_params, &fd.region_param_count,
                             fd.generic_is_type, &fd.generic_param_count);
    (void)expect_tok(p, TK_LPAREN, "'('");
    fd.params = parse_fn_params(p, &fd.param_count);
    (void)expect_tok(p, TK_RPAREN, "')'");
    (void)expect_tok(p, TK_ARROW, "'->'");
    fd.ret_type = parse_type_mode(p, false);
    if (match_tok(p, TK_WITH)) {
        do {
            Token ef = expect_tok(p, TK_UPPER, "effect name");
            char ename[RAIN_IDENT_LEN_MAX];
            copy_ident(ename, ef);
            uint32_t bit = effect_bit_by_name(ename);
            if (fd.is_extern && strcmp(ename, "CownSync") == 0) {
                fd.uses_cown_sync = true;
            } else if (fd.is_extern && strcmp(ename, "TaskScope") == 0) {
                fd.uses_scope = true;
            } else if (fd.is_extern && strncmp(ename, "FnEscape_", 9u) == 0) {
                fd.param_escape_mask = (uint64_t)strtoull(ename + 9u, NULL, 16);
            } else if (bit == 0u) {
                diag_add(p->dl, "R501", ef.line, ef.col,
                         "unknown effect in function signature",
                         "valid: Net, Files, Clock, Env, Stdio, Panic, Ffi, "
                         "Entropy, Process, Signal");
            } else {
                fd.effects |= bit;
            }
        } while (match_tok(p, TK_COMMA) && !p->failed);
    }
    if (p->pos != 0u) {
        Token last = p->tokens[p->pos - 1u];
        fd.signature_end = last.start + last.length;
    }
    return fd;
}

static FnDef parse_fn_decl_mode(Parser *p, bool is_pub, const char *mod_name, bool allow_extern) {
    FnDef fd = parse_fn_sig_core(p, is_pub, mod_name, allow_extern);
    if (!fd.is_extern) {
        fd.body = parse_block(p, &fd.body_count);
        if (p->pos > 0u) {
            Token last = p->tokens[p->pos - 1u];
            fd.src_end = last.start + last.length;
        }
    }
    return fd;
}

static FnDef parse_fn_decl(Parser *p, bool is_pub, const char *mod_name) {
    return parse_fn_decl_mode(p, is_pub, mod_name, true);
}

static TraitDef parse_trait_decl(Parser *p, bool is_pub, const char *mod_name) {
    TraitDef td;
    memset(&td, 0, sizeof(td));
    td.is_pub = is_pub;
    strncpy(td.origin_module, mod_name, RAIN_IDENT_LEN_MAX - 1u);
    (void)expect_tok(p, TK_TRAIT, "'trait'");
    Token tn = expect_tok(p, TK_UPPER, "trait name");
    copy_ident(td.name, tn);
    td.line = tn.line;
    (void)expect_tok(p, TK_LBRACE, "'{'");
    FnDef buf[RAIN_TRAIT_METHOD_MAX];
    uint32_t cnt = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (cnt >= RAIN_TRAIT_METHOD_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "trait exceeds 16 methods", "split trait into smaller traits");
            p->failed = true;
            break;
        }
        buf[cnt++] = parse_fn_sig_core(p, is_pub, mod_name, false);
    }
    (void)expect_tok(p, TK_RBRACE, "'}'");
    if (cnt == 0u && !p->failed) {
        diag_add(p->dl, "R002", td.line, 1u, "trait must declare at least one method",
                 "add at least one fn signature inside trait");
        p->failed = true;
    }
    td.method_count = cnt;
    if (cnt > 0u) {
        td.methods = (FnDef *)arena_alloc(p->arena, sizeof(FnDef) * (size_t)cnt);
        memcpy(td.methods, buf, sizeof(FnDef) * (size_t)cnt);
    }
    return td;
}

static ImplDef parse_impl_decl(Parser *p, const char *mod_name) {
    ImplDef id;
    memset(&id, 0, sizeof(id));
    strncpy(id.origin_module, mod_name, RAIN_IDENT_LEN_MAX - 1u);
    Token kw = expect_tok(p, TK_IMPL, "'impl'");
    id.line = kw.line;
    copy_ident(id.trait_name, expect_tok(p, TK_UPPER, "trait name"));
    (void)expect_tok(p, TK_FOR, "'for'");
    id.target_type = parse_type(p);
    (void)expect_tok(p, TK_LBRACE, "'{'");
    FnDef buf[RAIN_TRAIT_METHOD_MAX];
    uint32_t cnt = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (cnt >= RAIN_TRAIT_METHOD_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "impl exceeds 16 methods", "reduce trait method count");
            p->failed = true;
            break;
        }
        buf[cnt++] = parse_fn_decl_mode(p, true, mod_name, p->is_iface);
    }
    (void)expect_tok(p, TK_RBRACE, "'}'");
    if (cnt == 0u && !p->failed) {
        diag_add(p->dl, "R002", id.line, 1u, "impl must implement at least one method",
                 "add required trait method bodies inside impl");
        p->failed = true;
    }
    id.method_count = cnt;
    if (cnt > 0u) {
        id.methods = (FnDef *)arena_alloc(p->arena, sizeof(FnDef) * (size_t)cnt);
        memcpy(id.methods, buf, sizeof(FnDef) * (size_t)cnt);
    }
    return id;
}

static TestDef parse_test_decl(Parser *p) {
    TestDef td;
    memset(&td, 0, sizeof(td));
    Token kw = expect_tok(p, TK_TEST, "'test'");
    Token name_tok = expect_tok(p, TK_STR, "test name string");
    copy_ident(td.name, name_tok);
    td.name_bytes = name_tok.start;
    td.name_len = name_tok.length;
    td.line = kw.line;
    td.body = parse_block(p, &td.body_count);
    return td;
}

static EnumDef parse_enum_decl(Parser *p, bool is_pub, const char *mod_name) {
    EnumDef ed;
    memset(&ed, 0, sizeof(ed));
    ed.is_pub = is_pub;
    strncpy(ed.origin_module, mod_name, RAIN_IDENT_LEN_MAX - 1u);
    (void)expect_tok(p, TK_ENUM, "'enum'");
    Token en = expect_tok(p, TK_UPPER, "enum name");
    copy_ident(ed.name, en);
    check_nominal_name(p, en, ed.name);
    ed.line = en.line;
    parse_opt_generic_params(p, ed.type_params, ed.type_bounds, ed.type_bound_count,
                             &ed.type_param_count, NULL, NULL, NULL, NULL);
    (void)expect_tok(p, TK_LBRACE, "'{'");
    VariantDef buf[RAIN_VARIANT_COUNT_MAX];
    uint32_t cnt = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (cnt >= RAIN_VARIANT_COUNT_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "enum exceeds variant limit", "limit enum to 32 variants");
            p->failed = true;
            break;
        }
        Token vn = expect_tok(p, TK_UPPER, "variant name");
        memset(&buf[cnt], 0, sizeof(VariantDef));
        copy_ident(buf[cnt].name, vn);
        buf[cnt].line = vn.line;
        if (match_tok(p, TK_LPAREN)) {
            uint32_t fc = 0u;
            do {
                if (fc >= RAIN_VARIANT_ARG_MAX) {
                    diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                             "variant exceeds 4 payload types", "group fields into a struct");
                    p->failed = true;
                    break;
                }
                buf[cnt].fields[fc++] = parse_type(p);
            } while (match_tok(p, TK_COMMA) && !p->failed);
            buf[cnt].field_count = fc;
            (void)expect_tok(p, TK_RPAREN, "')'");
        }
        cnt += 1u;
        if (!match_tok(p, TK_COMMA)) { break; }
    }
    (void)expect_tok(p, TK_RBRACE, "'}'");
    if (cnt == 0u && !p->failed) {
        diag_add(p->dl, "R002", ed.line, 1u,
                 "enum declaration must define at least one variant",
                 "add at least one variant to enum");
        p->failed = true;
    }
    ed.variant_count = cnt;
    if (cnt > 0u) {
        ed.variants = (VariantDef *)arena_alloc(p->arena, sizeof(VariantDef) * (size_t)cnt);
        memcpy(ed.variants, buf, sizeof(VariantDef) * (size_t)cnt);
    }
    return ed;
}

static ConstDef parse_const_decl(Parser *p, bool is_pub, const char *mod_name) {
    ConstDef cd;
    memset(&cd, 0, sizeof(cd));
    cd.is_pub = is_pub;
    strncpy(cd.origin_module, mod_name, RAIN_IDENT_LEN_MAX - 1u);
    (void)expect_tok(p, TK_CONST, "'const'");
    Token nt = peek(p, 0u);
    if (nt.kind == TK_UPPER || nt.kind == TK_LOWER) { (void)advance_tok(p); }
    else { nt = expect_tok(p, TK_UPPER, "const name"); }
    copy_ident(cd.name, nt);
    cd.line = nt.line;
    (void)expect_tok(p, TK_COLON, "':'");
    cd.type_ref = parse_type(p);
    (void)expect_tok(p, TK_EQ, "'='");
    cd.init = parse_expr(p, true);
    return cd;
}

static uint32_t parse_derive_clause(Parser *p, char out[][RAIN_IDENT_LEN_MAX]) {
    uint32_t cnt = 0u;
    if (!match_tok(p, TK_DERIVE)) { return 0u; }
    (void)expect_tok(p, TK_LPAREN, "'('");
    do {
        Token tr = expect_tok(p, TK_UPPER, "derived trait name (Eq, Hash, Ord)");
        if (cnt < RAIN_TRAIT_BOUND_MAX) {
            copy_ident(out[cnt++], tr);
        } else {
            char hint[64];
            snprintf(hint, sizeof(hint), "derive at most %u traits",
                     (unsigned)RAIN_TRAIT_BOUND_MAX);
            diag_add(p->dl, "R003", tr.line, tr.col, "too many traits in derive(...)",
                     hint);
        }
    } while (match_tok(p, TK_COMMA) && !p->failed);
    (void)expect_tok(p, TK_RPAREN, "')'");
    return cnt;
}

static void parse_one_decl_item(Parser *p, Program *prog, Token tok, bool is_pub) {
    if (tok.kind == TK_CONST) {
        ConstDef cd = parse_const_decl(p, is_pub, prog->module_name);
        if (!prog_push_const(p->arena, prog, cd)) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many consts", "split module");
            p->failed = true;
        }
    } else if (tok.kind == TK_TRAIT) {
        TraitDef td = parse_trait_decl(p, is_pub, prog->module_name);
        if (!prog_push_trait(p->arena, prog, td)) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many traits", "split module");
            p->failed = true;
        }
    } else if (tok.kind == TK_IMPL && !is_pub) {
        ImplDef id = parse_impl_decl(p, prog->module_name);
        if (!prog_push_impl(p->arena, prog, id)) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many impls", "split module");
            p->failed = true;
        }
    } else if (tok.kind == TK_EXPORT && !is_pub) {
        (void)expect_tok(p, TK_EXPORT, "'export'");
        FnDef fn = parse_fn_decl_mode(p, true, prog->module_name, false);
        fn.is_export = true;
        if (!prog_push_fn(p->arena, prog, fn)) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many functions", "split module");
            p->failed = true;
        }
    } else if (tok.kind == TK_EXTERN || tok.kind == TK_FN) {
        FnDef fn = parse_fn_decl(p, is_pub, prog->module_name);
        if (!prog_push_fn(p->arena, prog, fn)) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many functions", "split module");
            p->failed = true;
        }
    } else if (tok.kind == TK_TEST && !is_pub) {
        TestDef td = parse_test_decl(p);
        if (!prog_push_test(p->arena, prog, td)) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many tests", "split module");
            p->failed = true;
        }
    } else {
        diag_add(p->dl, "R002", tok.line, tok.col, "unexpected top-level declaration",
                 "expected struct, enum, const, trait, impl, fn, export fn, extern fn, or test");
        p->failed = true;
    }
}

static void parse_one_decl(Parser *p, Program *prog) {
    char drv[RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t dcnt = parse_derive_clause(p, drv);
    bool is_pub = match_tok(p, TK_PUB);
    if (dcnt == 0u && peek(p, 0u).kind == TK_DERIVE) {
        dcnt = parse_derive_clause(p, drv);
    }
    Token tok = peek(p, 0u);
    bool is_ext_struct = (tok.kind == TK_EXTERN && peek(p, 1u).kind == TK_STRUCT);
    if (tok.kind == TK_VALUE || tok.kind == TK_LINEAR ||
        tok.kind == TK_ARENA || tok.kind == TK_STRUCT || is_ext_struct ||
        (tok.kind == TK_LOWER && peek(p, 1u).kind == TK_LPAREN)) {
        StructDef sd = parse_struct_decl(p, is_pub, prog->module_name);
        sd.derive_count = dcnt;
        for (uint32_t i = 0u; i < dcnt; i++) { strcpy(sd.derives[i], drv[i]); }
        if (!prog_push_struct(p->arena, prog, sd)) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many structs", "split module");
            p->failed = true;
        }
    } else if (tok.kind == TK_ENUM) {
        EnumDef ed = parse_enum_decl(p, is_pub, prog->module_name);
        ed.derive_count = dcnt;
        for (uint32_t i = 0u; i < dcnt; i++) { strcpy(ed.derives[i], drv[i]); }
        if (!prog_push_enum(p->arena, prog, ed)) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many enums", "split module");
            p->failed = true;
        }
    } else if (dcnt > 0u) {
        diag_add(p->dl, "R315", tok.line, tok.col,
                 "derive(...) is only allowed on struct, value struct, wire struct, or enum",
                 "place derive(Eq, Hash, Ord) before a struct or enum declaration");
        p->failed = true;
    } else {
        parse_one_decl_item(p, prog, tok, is_pub);
    }
}

static bool is_decl_starter(TokKind k) {
    return k == TK_PUB || k == TK_EXPORT || k == TK_EXTERN || k == TK_FN ||
           k == TK_STRUCT || k == TK_ENUM || k == TK_CONST || k == TK_TRAIT ||
           k == TK_IMPL || k == TK_TEST || k == TK_DERIVE || k == TK_VALUE ||
           k == TK_LINEAR || k == TK_ARENA;
}

static void recover_to_next_decl(Parser *p, bool already_moved) {
    uint32_t bdepth = 0u;
    bool moved = already_moved;
    while (peek(p, 0u).kind != TK_EOF) {
        TokKind k = peek(p, 0u).kind;
        if (moved && bdepth == 0u && is_decl_starter(k)) {
            return;
        }
        if (k == TK_LBRACE) {
            bdepth += 1u;
        } else if (k == TK_RBRACE && bdepth > 0u) {
            bdepth -= 1u;
        }
        (void)advance_tok(p);
        moved = true;
    }
}

static void parse_decls(Parser *p, Program *prog) {
    while (peek(p, 0u).kind != TK_EOF) {
        uint32_t start_pos = p->pos;
        parse_one_decl(p, prog);
        if (p->failed) {
            p->had_error = true;
            if (p->is_iface || p->err_count >= RAIN_PARSE_ERR_MAX) {
                break;
            }
            p->err_count += 1u;
            p->failed = false;
            recover_to_next_decl(p, p->pos > start_pos);
        }
    }
    uint32_t total = prog->struct_count + prog->enum_count + prog->const_count +
                     prog->trait_count + prog->impl_count + prog->fn_count + prog->test_count;
    if (total == 0u && !p->failed && !p->had_error) {
        Token et = peek(p, 0u);
        diag_add(p->dl, "R002", et.line, et.col,
                 "module must contain at least one declaration",
                 "add a fn, struct, enum, const, trait, impl, or test declaration");
        p->failed = true;
    }
}

static Program *parse_tokens_impl(RainArena *arena, const Token *tokens, uint32_t token_count,
                                  DiagList *dl, bool is_iface) {
    assert(arena != NULL);
    assert(tokens != NULL);
    assert(token_count >= 1u);
    assert(dl != NULL);
    Parser p = {arena, tokens, token_count, 0u, dl, 0u, false, is_iface, false, 0u};
    Program *prog = (Program *)arena_alloc(arena, sizeof(Program));
    if (match_tok(&p, TK_MODULE)) {
        copy_ident(prog->module_name, expect_tok(&p, TK_UPPER, "module name"));
    }
    while (match_tok(&p, TK_IMPORT) && !p.failed) {
        while (peek(&p, 0u).kind == TK_LOWER && peek(&p, 1u).kind == TK_DOT) {
            (void)advance_tok(&p);
            (void)advance_tok(&p);
        }
        Token imp = expect_tok(&p, TK_UPPER, "import name");
        char imp_name[RAIN_IDENT_LEN_MAX];
        copy_ident(imp_name, imp);
        if (!prog_push_import(arena, prog, imp_name, NULL)) {
            diag_add(dl, "R003", imp.line, imp.col,
                     "module exceeds import table limit", "reduce module imports");
            break;
        }
    }
    parse_decls(&p, prog);
    assert(p.depth == 0u);
    return prog;
}

Program *parse_tokens(RainArena *arena, const Token *tokens, uint32_t token_count, DiagList *dl) {
    return parse_tokens_impl(arena, tokens, token_count, dl, false);
}

Program *parse_tokens_iface(RainArena *arena, const Token *tokens, uint32_t token_count,
                            DiagList *dl) {
    return parse_tokens_impl(arena, tokens, token_count, dl, true);
}

static void merge_imported_enums_consts(RainArena *arena, Program *prog,
                                        const Program *iface, DiagList *dl) {
    for (uint32_t i = 0u; i < iface->enum_count; i++) {
        EnumDef ed = iface->enums[i];
        strncpy(ed.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
        ed.is_pub = true;
        if (!prog_push_enum(arena, prog, ed)) {
            diag_add(dl, "R003", 1u, 1u, "too many enums across imports", "reduce imports");
            return;
        }
    }
    for (uint32_t i = 0u; i < iface->const_count; i++) {
        ConstDef cd = iface->consts[i];
        strncpy(cd.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
        cd.is_pub = true;
        if (!prog_push_const(arena, prog, cd)) {
            diag_add(dl, "R003", 1u, 1u, "too many consts across imports", "reduce imports");
            return;
        }
    }
}

static void merge_imported_traits_impls(RainArena *arena, Program *prog,
                                        const Program *iface, DiagList *dl) {
    for (uint32_t i = 0u; i < iface->trait_count; i++) {
        TraitDef td = iface->traits[i];
        strncpy(td.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
        td.is_pub = true;
        if (!prog_push_trait(arena, prog, td)) {
            diag_add(dl, "R003", 1u, 1u, "too many traits across imports", "reduce imports");
            return;
        }
    }
    for (uint32_t i = 0u; i < iface->impl_count; i++) {
        ImplDef id = iface->impls[i];
        strncpy(id.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
        if (!prog_push_impl(arena, prog, id)) {
            diag_add(dl, "R003", 1u, 1u, "too many impls across imports", "reduce imports");
            return;
        }
    }
}

void merge_imported_iface(RainArena *arena, Program *prog, const Program *iface, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(iface != NULL);
    assert(dl != NULL);
    if (strcmp(iface->module_name, prog->module_name) == 0) {
        char msg[160];
        snprintf(msg, sizeof(msg),
                 "imported module '%s' collides with current module name",
                 iface->module_name);
        diag_add(dl, "R401", 1u, 1u, msg,
                 "rename the local module to avoid shadowing an imported or stdlib module");
        return;
    }
    merge_imported_enums_consts(arena, prog, iface, dl);
    merge_imported_traits_impls(arena, prog, iface, dl);
    for (uint32_t i = 0u; i < iface->struct_count; i++) {
        StructDef sd = iface->structs[i];
        strncpy(sd.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
        sd.is_pub = true;
        if (!prog_push_struct(arena, prog, sd)) {
            diag_add(dl, "R003", 1u, 1u, "too many structs across imports",
                     "reduce imported types");
            return;
        }
    }
    for (uint32_t i = 0u; i < iface->fn_count; i++) {
        FnDef fd = iface->fns[i];
        strncpy(fd.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
        fd.is_pub = true;
        fd.is_extern = (fd.type_param_count == 0u);
        if (!prog_push_fn(arena, prog, fd)) {
            diag_add(dl, "R003", 1u, 1u, "too many functions across imports", "reduce imports");
            return;
        }
    }
}
