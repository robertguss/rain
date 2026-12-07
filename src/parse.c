#include "rainc.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    RainArena *arena;
    const Token *tokens;
    uint32_t token_count;
    uint32_t pos;
    DiagList *dl;
    uint32_t depth;
    bool failed;
    bool is_iface;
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

static Token expect_tok(Parser *p, TokKind kind, const char *what) {
    assert(p != NULL);
    assert(what != NULL);
    Token tok = peek(p, 0u);
    if (tok.kind != kind) {
        if (!p->failed) {
            char msg[160];
            snprintf(msg, sizeof(msg), "expected %s", what);
            diag_add(p->dl, "R002", tok.line, tok.col, msg,
                     "check syntax against docs/REFERENCE.md");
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
        Token ef = expect_tok(p, TK_UPPER, "effect name (Panic)");
        char ename[RAIN_IDENT_LEN_MAX];
        copy_ident(ename, ef);
        if (strcmp(ename, "Panic") == 0) {
            sig->effects |= EFF_PANIC;
        } else {
            diag_add(p->dl, "R501", ef.line, ef.col,
                     "only 'with Panic' may be annotated on fn(...) parameter types",
                     "capability effects are checked contextually at the call site");
        }
    }
    return ty;
}

static TypeRef *parse_type_mode(Parser *p, bool allow_fn_eff) {
    assert(p != NULL);
    Token tok = peek(p, 0u);
    if (!enter_depth(p, tok)) {
        return (TypeRef *)arena_alloc(p->arena, sizeof(TypeRef));
    }
    if (tok.kind == TK_FN) {
        TypeRef *fty = parse_fn_type(p, allow_fn_eff);
        leave_depth(p);
        return fty;
    }
    TypeRef *ty = (TypeRef *)arena_alloc(p->arena, sizeof(TypeRef));
    if (tok.kind == TK_UPPER || tok.kind == TK_LOWER) {
        (void)advance_tok(p);
        copy_ident(ty->name, tok);
    } else {
        (void)expect_tok(p, TK_UPPER, "type name");
        leave_depth(p);
        return ty;
    }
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
        } while (match_tok(p, TK_COMMA));
        (void)expect_tok(p, TK_RPAREN, "')'");
    }
    leave_depth(p);
    return ty;
}

static TypeRef *parse_type(Parser *p) {
    return parse_type_mode(p, true);
}

static Expr *parse_expr(Parser *p, bool allow_slit);

static Expr *try_parse_compound_type_arg(Parser *p) {
    if (peek(p, 0u).kind != TK_UPPER || peek(p, 1u).kind != TK_LPAREN) {
        return NULL;
    }
    uint32_t saved_pos = p->pos;
    uint32_t saved_dl = p->dl->count;
    bool saved_fail = p->failed;
    Token ut = peek(p, 0u);
    TypeRef *tr = parse_type(p);
    TokKind after = peek(p, 0u).kind;
    if (!p->failed && (after == TK_COMMA || after == TK_RPAREN)) {
        Expr *te = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        te->kind = EX_TYPE_ARG;
        te->line = ut.line;
        te->col = ut.col;
        copy_ident(te->u.type_arg_name, ut);
        te->type_arg_ref = tr;
        return te;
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
            arg.line = peek(p, 0u).line;
            arg.mode = MODE_TAKE;
            if (match_tok(p, TK_READ)) {
                arg.mode = MODE_READ;
                arg.has_explicit_mode = true;
            } else if (match_tok(p, TK_INOUT)) {
                arg.mode = MODE_INOUT;
                arg.has_explicit_mode = true;
            } else if (match_tok(p, TK_TAKE)) {
                arg.mode = MODE_TAKE;
                arg.has_explicit_mode = true;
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
    if (tok.kind == TK_MATCH) {
        diag_add(p->dl, "R002", tok.line, tok.col,
                 "expected expression ('match' is a statement, not an expression)",
                 "declare a 'var' before 'match' and assign to it inside each arm");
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
        while (peek(p, 0u).kind != TK_PIPE && peek(p, 0u).kind != TK_EOF && !p->failed) {
            if (cd->param_count >= RAIN_FN_TYPE_PARAM_MAX) {
                diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                         "too many closure parameters", "keep closure parameters <= 8");
                p->failed = true;
                break;
            }
            uint32_t idx = cd->param_count;
            Token pn = expect_tok(p, TK_LOWER, "closure parameter name");
            copy_ident(cd->params[idx].name, pn);
            check_param_name(p, cd->params, idx, pn);
            cd->params[idx].line = pn.line;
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
    cd->body = parse_block(p, &cd->body_count);
    return expr;
}

static Expr *parse_primary(Parser *p, bool allow_slit) {
    assert(p != NULL);
    Token tok = peek(p, 0u);
    if (allow_slit && tok.kind == TK_PIPE) { return parse_closure_expr(p); }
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

static Expr *parse_unary(Parser *p, bool allow_slit) {
    Token tok = peek(p, 0u);
    if (!enter_depth(p, tok)) {
        return (Expr *)arena_alloc(p->arena, sizeof(Expr));
    }
    Expr *result = NULL;
    if (tok.kind == TK_TRY) {
        (void)advance_tok(p);
        result = (Expr *)arena_alloc(p->arena, sizeof(Expr));
        result->kind = EX_TRY;
        result->line = tok.line;
        result->col = tok.col;
        result->u.wrap.inner = parse_unary(p, allow_slit);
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
    return parse_expr(p, true);
}

static Stmt *parse_when_stmt(Parser *p, Stmt *st) {
    st->kind = ST_WHEN;
    parse_when_arms(p, &st->u.when_st.arms, &st->u.when_st.arm_count);
    return st;
}

static Stmt *parse_scope_stmt(Parser *p, Stmt *st) {
    (void)advance_tok(p);
    st->kind = ST_SCOPE;
    (void)expect_tok(p, TK_LBRACE, "'{'");
    SpawnBlock buf[RAIN_SCOPE_SPAWN_MAX];
    uint32_t scnt = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (scnt >= RAIN_SCOPE_SPAWN_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "too many spawn blocks in scope", "limit spawns to 16 per scope");
            p->failed = true;
            break;
        }
        Token sp_tok = expect_tok(p, TK_SPAWN, "'spawn'");
        (void)expect_tok(p, TK_LBRACKET, "'['");
        SpawnBlock sb;
        memset(&sb, 0, sizeof(sb));
        sb.line = sp_tok.line;
        do {
            if (sb.capture_count >= RAIN_SPAWN_CAP_MAX) {
                diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                         "too many captures in spawn", "reduce captured variables");
                p->failed = true;
                break;
            }
            bool is_mut = match_tok(p, TK_VAR);
            bool is_take = !is_mut && match_tok(p, TK_TAKE);
            Token cn = expect_tok(p, TK_LOWER, "captured variable name");
            SpawnCapture *cap = &sb.captures[sb.capture_count++];
            memset(cap, 0, sizeof(*cap));
            copy_ident(cap->name, cn);
            cap->is_mut = is_mut;
            cap->is_take = is_take;
            cap->line = cn.line;
        } while (match_tok(p, TK_COMMA) && !p->failed);
        (void)expect_tok(p, TK_RBRACKET, "']'");
        sb.body = parse_block(p, &sb.body_count);
        buf[scnt++] = sb;
    }
    (void)expect_tok(p, TK_RBRACE, "'}'");
    if (scnt == 0u && !p->failed) {
        diag_add(p->dl, "R002", st->line, st->col,
                 "scope block must contain at least one spawn",
                 "add at least one spawn [...] { ... } block");
        p->failed = true;
    }
    st->u.scope_st.spawn_count = scnt;
    if (scnt > 0u) {
        size_t bytes = sizeof(SpawnBlock) * (size_t)scnt;
        st->u.scope_st.spawns = (SpawnBlock *)arena_alloc(p->arena, bytes);
        memcpy(st->u.scope_st.spawns, buf, bytes);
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
        arm.int_val = tok.int_value;
    } else if (match_tok(p, TK_MINUS)) {
        Token nt = expect_tok(p, TK_INT, "integer literal");
        arm.kind = PAT_INT;
        arm.int_val = -nt.int_value;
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
    st->u.match_st.scrutinee = parse_expr(p, false);
    (void)expect_tok(p, TK_LBRACE, "'{'");
    MatchArm buf[RAIN_MATCH_ARM_MAX];
    uint32_t cnt = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (cnt >= RAIN_MATCH_ARM_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "too many arms in match", "limit match to 64 arms");
            p->failed = true;
            break;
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
    if (cnt > 0u) {
        st->u.match_st.arms = (MatchArm *)arena_alloc(p->arena, sizeof(MatchArm) * (size_t)cnt);
        memcpy(st->u.match_st.arms, buf, sizeof(MatchArm) * (size_t)cnt);
    }
    return st;
}

static Stmt *parse_defer_stmt(Parser *p, Stmt *st) {
    (void)advance_tok(p);
    st->kind = ST_DEFER;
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
    bool ok_call = (nt.kind == TK_LOWER && peek(p, 1u).kind == TK_LPAREN) ||
                   (nt.kind == TK_UPPER && peek(p, 1u).kind == TK_DOT &&
                    peek(p, 2u).kind == TK_LOWER && peek(p, 3u).kind == TK_LPAREN);
    if (!ok_call) {
        diag_add(p->dl, "R002", nt.line, nt.col,
                 "statement 'try' requires a direct function call",
                 "write 'try fn_call(...)' or '_ = try expr'");
        p->failed = true;
        return st;
    }
    Expr *w = (Expr *)arena_alloc(p->arena, sizeof(Expr));
    w->kind = EX_TRY;
    w->line = tok.line;
    w->col = tok.col;
    w->u.wrap.inner = parse_primary(p, true);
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
        diag_add(p->dl, "R002", ut.line, ut.col, "unexpected '_' after 'let'/'var'",
                 "to discard a value, write '_ = expr' instead of 'let _ = expr'");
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
        st->u.yield_st.value = parse_expr(p, true);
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
    if (tok.kind == TK_DEFER) {
        return parse_defer_stmt(p, st);
    }
    if (tok.kind == TK_WHEN) {
        return parse_when_stmt(p, st);
    }
    if (tok.kind == TK_SCOPE) {
        return parse_scope_stmt(p, st);
    }
    if (tok.kind == TK_HANDLE) {
        (void)advance_tok(p);
        st->kind = ST_HANDLE;
        copy_ident(st->u.handle_st.effect, expect_tok(p, TK_UPPER, "effect name"));
        (void)expect_tok(p, TK_WITH, "'with'");
        copy_ident(st->u.handle_st.handler, expect_tok(p, TK_UPPER, "handler name"));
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
    Stmt *buf[RAIN_BLOCK_STMT_MAX];
    uint32_t count = 0u;
    while (peek(p, 0u).kind != TK_RBRACE && peek(p, 0u).kind != TK_EOF && !p->failed) {
        if (count >= RAIN_BLOCK_STMT_MAX) {
            diag_add(p->dl, "R003", peek(p, 0u).line, peek(p, 0u).col,
                     "block exceeds statement limit", "split large block into helper functions");
            p->failed = true;
            break;
        }
        buf[count] = parse_stmt(p);
        count += 1u;
    }
    (void)expect_tok(p, TK_RBRACE, "'}'");
    leave_depth(p);
    *out_count = count;
    if (count == 0u) {
        return NULL;
    }
    Stmt **stmts = (Stmt **)arena_alloc(p->arena, sizeof(Stmt *) * (size_t)count);
    memcpy(stmts, buf, sizeof(Stmt *) * (size_t)count);
    return stmts;
}

static bool is_builtin_type_name(const char *nm) {
    static const char *const B[] = {
        "Int", "Float64", "Bool", "Unit", "Bytes", "ByteBuf", "Slice", "Result",
        "Arena", "FrozenArena", "Pool", "Handle", "PoolHandle",
        "List", "Map", "Set", "Cown", "WireView", "TcpListener", "TcpStream",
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
            if (strcmp(nm, "static") == 0 || has_param_name(out_regs, rc, nm)) {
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
    if (peek(p, 0u).kind != TK_LOWER) { return; }
    Token wt = advance_tok(p);
    char wname[RAIN_IDENT_LEN_MAX];
    copy_ident(wname, wt);
    if (strcmp(wname, "wire") != 0) {
        diag_add(p->dl, "R002", wt.line, wt.col, "unknown struct modifier",
                 "use value, linear, arena, wire(le), or wire(be)");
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
            if (match_tok(p, TK_LBRACKET)) {
                copy_ident(buf[count].mode_region, expect_tok(p, TK_LOWER, "region name"));
                (void)expect_tok(p, TK_RBRACKET, "']'");
            }
        } else if (match_tok(p, TK_INOUT)) {
            pm = MODE_INOUT;
            if (match_tok(p, TK_LBRACKET)) {
                copy_ident(buf[count].mode_region, expect_tok(p, TK_LOWER, "region name"));
                (void)expect_tok(p, TK_RBRACKET, "']'");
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
            } else if (bit == 0u) {
                diag_add(p->dl, "R501", ef.line, ef.col,
                         "unknown effect in function signature",
                         "valid: Net, Files, Clock, Env, Stdio, Alloc, Panic, Ffi, "
                         "Entropy, Process");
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

static void parse_one_decl_item(Parser *p, Program *prog, Token tok, bool is_pub,
                                ConstDef *cbuf, TraitDef *trbuf, ImplDef *ibuf,
                                FnDef *fbuf, TestDef *tbuf) {
    if (tok.kind == TK_CONST) {
        if (prog->const_count >= RAIN_CONST_COUNT_MAX) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many consts", "split module");
            p->failed = true;
            return;
        }
        cbuf[prog->const_count++] = parse_const_decl(p, is_pub, prog->module_name);
    } else if (tok.kind == TK_TRAIT) {
        if (prog->trait_count >= RAIN_TRAIT_COUNT_MAX) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many traits", "split module");
            p->failed = true;
            return;
        }
        trbuf[prog->trait_count++] = parse_trait_decl(p, is_pub, prog->module_name);
    } else if (tok.kind == TK_IMPL && !is_pub) {
        if (prog->impl_count >= RAIN_IMPL_COUNT_MAX) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many impls", "split module");
            p->failed = true;
            return;
        }
        ibuf[prog->impl_count++] = parse_impl_decl(p, prog->module_name);
    } else if (tok.kind == TK_EXTERN || tok.kind == TK_FN) {
        if (prog->fn_count >= RAIN_DECL_COUNT_MAX) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many functions", "split module");
            p->failed = true;
            return;
        }
        fbuf[prog->fn_count++] = parse_fn_decl(p, is_pub, prog->module_name);
    } else if (tok.kind == TK_TEST && !is_pub) {
        if (prog->test_count >= RAIN_TEST_COUNT_MAX) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many tests", "split module");
            p->failed = true;
            return;
        }
        tbuf[prog->test_count++] = parse_test_decl(p);
    } else {
        diag_add(p->dl, "R002", tok.line, tok.col, "unexpected top-level declaration",
                 "expected struct, enum, const, trait, impl, fn, extern fn, or test");
        p->failed = true;
    }
}

static void parse_one_decl(Parser *p, Program *prog, StructDef *sbuf, EnumDef *ebuf,
                           ConstDef *cbuf, TraitDef *trbuf, ImplDef *ibuf,
                           FnDef *fbuf, TestDef *tbuf) {
    char drv[RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX];
    uint32_t dcnt = parse_derive_clause(p, drv);
    bool is_pub = match_tok(p, TK_PUB);
    if (dcnt == 0u && peek(p, 0u).kind == TK_DERIVE) {
        dcnt = parse_derive_clause(p, drv);
    }
    Token tok = peek(p, 0u);
    if (tok.kind == TK_VALUE || tok.kind == TK_LINEAR ||
        tok.kind == TK_ARENA || tok.kind == TK_STRUCT ||
        (tok.kind == TK_LOWER && peek(p, 1u).kind == TK_LPAREN)) {
        if (prog->struct_count >= RAIN_DECL_COUNT_MAX) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many structs", "split module");
            p->failed = true;
            return;
        }
        StructDef sd = parse_struct_decl(p, is_pub, prog->module_name);
        sd.derive_count = dcnt;
        for (uint32_t i = 0u; i < dcnt; i++) { strcpy(sd.derives[i], drv[i]); }
        sbuf[prog->struct_count++] = sd;
    } else if (tok.kind == TK_ENUM) {
        if (prog->enum_count >= RAIN_DECL_COUNT_MAX) {
            diag_add(p->dl, "R003", tok.line, tok.col, "too many enums", "split module");
            p->failed = true;
            return;
        }
        EnumDef ed = parse_enum_decl(p, is_pub, prog->module_name);
        ed.derive_count = dcnt;
        for (uint32_t i = 0u; i < dcnt; i++) { strcpy(ed.derives[i], drv[i]); }
        ebuf[prog->enum_count++] = ed;
    } else if (dcnt > 0u) {
        diag_add(p->dl, "R315", tok.line, tok.col,
                 "derive(...) is only allowed on struct, value struct, wire struct, or enum",
                 "place derive(Eq, Hash, Ord) before a struct or enum declaration");
        p->failed = true;
    } else {
        parse_one_decl_item(p, prog, tok, is_pub, cbuf, trbuf, ibuf, fbuf, tbuf);
    }
}

static void *copy_decl_array(RainArena *arena, const void *src, size_t elem_size, uint32_t count) {
    if (count == 0u) {
        return NULL;
    }
    size_t bytes = elem_size * (size_t)count;
    void *dst = arena_alloc(arena, bytes);
    memcpy(dst, src, bytes);
    return dst;
}

static void parse_decls(Parser *p, Program *prog) {
    RainArena sc = arena_carve_top(p->arena, 16u * 1024u * 1024u);
    StructDef *sbuf = (StructDef *)arena_alloc(&sc, sizeof(StructDef) * RAIN_DECL_COUNT_MAX);
    EnumDef *ebuf = (EnumDef *)arena_alloc(&sc, sizeof(EnumDef) * RAIN_DECL_COUNT_MAX);
    ConstDef *cbuf = (ConstDef *)arena_alloc(&sc, sizeof(ConstDef) * RAIN_CONST_COUNT_MAX);
    TraitDef *trbuf = (TraitDef *)arena_alloc(&sc, sizeof(TraitDef) * RAIN_TRAIT_COUNT_MAX);
    ImplDef *ibuf = (ImplDef *)arena_alloc(&sc, sizeof(ImplDef) * RAIN_IMPL_COUNT_MAX);
    FnDef *fbuf = (FnDef *)arena_alloc(&sc, sizeof(FnDef) * RAIN_DECL_COUNT_MAX);
    TestDef *tbuf = (TestDef *)arena_alloc(&sc, sizeof(TestDef) * RAIN_TEST_COUNT_MAX);
    while (peek(p, 0u).kind != TK_EOF && !p->failed) {
        parse_one_decl(p, prog, sbuf, ebuf, cbuf, trbuf, ibuf, fbuf, tbuf);
    }
    uint32_t total = prog->struct_count + prog->enum_count + prog->const_count +
                     prog->trait_count + prog->impl_count + prog->fn_count + prog->test_count;
    if (total == 0u && !p->failed) {
        Token et = peek(p, 0u);
        diag_add(p->dl, "R002", et.line, et.col,
                 "module must contain at least one declaration",
                 "add a fn, struct, enum, const, trait, impl, or test declaration");
        p->failed = true;
    }
    prog->structs = (StructDef *)copy_decl_array(p->arena, sbuf, sizeof(StructDef),
                                                 prog->struct_count);
    prog->enums = (EnumDef *)copy_decl_array(p->arena, ebuf, sizeof(EnumDef), prog->enum_count);
    prog->consts = (ConstDef *)copy_decl_array(p->arena, cbuf, sizeof(ConstDef),
                                               prog->const_count);
    prog->traits = (TraitDef *)copy_decl_array(p->arena, trbuf, sizeof(TraitDef),
                                               prog->trait_count);
    prog->impls = (ImplDef *)copy_decl_array(p->arena, ibuf, sizeof(ImplDef), prog->impl_count);
    prog->fns = (FnDef *)copy_decl_array(p->arena, fbuf, sizeof(FnDef), prog->fn_count);
    prog->tests = (TestDef *)copy_decl_array(p->arena, tbuf, sizeof(TestDef), prog->test_count);
    arena_release_top(p->arena, &sc);
}

static Program *parse_tokens_impl(RainArena *arena, const Token *tokens, uint32_t token_count,
                                  DiagList *dl, bool is_iface) {
    assert(arena != NULL);
    assert(tokens != NULL);
    assert(token_count >= 1u);
    assert(dl != NULL);
    Parser p = {arena, tokens, token_count, 0u, dl, 0u, false, is_iface};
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
        if (prog->import_count < RAIN_IMPORT_COUNT_MAX) {
            copy_ident(prog->imports[prog->import_count], imp);
            prog->import_count += 1u;
        } else {
            diag_add(dl, "R003", imp.line, imp.col,
                     "module exceeds 32 import limit", "reduce module imports");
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
    uint32_t new_ec = prog->enum_count + iface->enum_count;
    if (new_ec > RAIN_DECL_COUNT_MAX) {
        diag_add(dl, "R003", 1u, 1u, "too many enums across imports", "reduce imports");
        return;
    }
    if (iface->enum_count > 0u) {
        EnumDef *merged = (EnumDef *)arena_alloc(arena, sizeof(EnumDef) * (size_t)new_ec);
        if (prog->enum_count > 0u) {
            memcpy(merged, prog->enums, sizeof(EnumDef) * (size_t)prog->enum_count);
        }
        for (uint32_t i = 0u; i < iface->enum_count; i++) {
            EnumDef ed = iface->enums[i];
            strncpy(ed.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
            ed.is_pub = true;
            merged[prog->enum_count + i] = ed;
        }
        prog->enums = merged;
        prog->enum_count = new_ec;
    }
    uint32_t new_cc = prog->const_count + iface->const_count;
    if (new_cc > RAIN_CONST_COUNT_MAX) {
        diag_add(dl, "R003", 1u, 1u, "too many consts across imports", "reduce imports");
        return;
    }
    if (iface->const_count > 0u) {
        ConstDef *merged = (ConstDef *)arena_alloc(arena, sizeof(ConstDef) * (size_t)new_cc);
        if (prog->const_count > 0u) {
            memcpy(merged, prog->consts, sizeof(ConstDef) * (size_t)prog->const_count);
        }
        for (uint32_t i = 0u; i < iface->const_count; i++) {
            ConstDef cd = iface->consts[i];
            strncpy(cd.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
            cd.is_pub = true;
            merged[prog->const_count + i] = cd;
        }
        prog->consts = merged;
        prog->const_count = new_cc;
    }
}

static void merge_imported_traits_impls(RainArena *arena, Program *prog,
                                        const Program *iface, DiagList *dl) {
    uint32_t new_tc = prog->trait_count + iface->trait_count;
    if (new_tc > RAIN_TRAIT_COUNT_MAX) {
        diag_add(dl, "R003", 1u, 1u, "too many traits across imports", "reduce imports");
        return;
    }
    if (iface->trait_count > 0u) {
        TraitDef *m = (TraitDef *)arena_alloc(arena, sizeof(TraitDef) * (size_t)new_tc);
        if (prog->trait_count > 0u) {
            memcpy(m, prog->traits, sizeof(TraitDef) * (size_t)prog->trait_count);
        }
        for (uint32_t i = 0u; i < iface->trait_count; i++) {
            TraitDef td = iface->traits[i];
            strncpy(td.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
            td.is_pub = true;
            m[prog->trait_count + i] = td;
        }
        prog->traits = m;
        prog->trait_count = new_tc;
    }
    uint32_t new_ic = prog->impl_count + iface->impl_count;
    if (new_ic > RAIN_IMPL_COUNT_MAX) {
        diag_add(dl, "R003", 1u, 1u, "too many impls across imports", "reduce imports");
        return;
    }
    if (iface->impl_count > 0u) {
        ImplDef *m = (ImplDef *)arena_alloc(arena, sizeof(ImplDef) * (size_t)new_ic);
        if (prog->impl_count > 0u) {
            memcpy(m, prog->impls, sizeof(ImplDef) * (size_t)prog->impl_count);
        }
        for (uint32_t i = 0u; i < iface->impl_count; i++) {
            ImplDef id = iface->impls[i];
            strncpy(id.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
            m[prog->impl_count + i] = id;
        }
        prog->impls = m;
        prog->impl_count = new_ic;
    }
}

void merge_imported_iface(RainArena *arena, Program *prog, const Program *iface, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(iface != NULL);
    assert(dl != NULL);
    merge_imported_enums_consts(arena, prog, iface, dl);
    merge_imported_traits_impls(arena, prog, iface, dl);
    uint32_t new_sc = prog->struct_count + iface->struct_count;
    if (new_sc > RAIN_DECL_COUNT_MAX) {
        diag_add(dl, "R003", 1u, 1u, "too many structs across imports", "reduce imported types");
        return;
    }
    if (iface->struct_count > 0u) {
        StructDef *merged = (StructDef *)arena_alloc(arena, sizeof(StructDef) * (size_t)new_sc);
        if (prog->struct_count > 0u) {
            memcpy(merged, prog->structs, sizeof(StructDef) * (size_t)prog->struct_count);
        }
        for (uint32_t i = 0u; i < iface->struct_count; i++) {
            StructDef sd = iface->structs[i];
            strncpy(sd.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
            sd.is_pub = true;
            merged[prog->struct_count + i] = sd;
        }
        prog->structs = merged;
        prog->struct_count = new_sc;
    }
    uint32_t new_fc = prog->fn_count + iface->fn_count;
    if (new_fc > RAIN_DECL_COUNT_MAX) {
        diag_add(dl, "R003", 1u, 1u, "too many functions across imports", "reduce imports");
        return;
    }
    if (iface->fn_count > 0u) {
        FnDef *merged = (FnDef *)arena_alloc(arena, sizeof(FnDef) * (size_t)new_fc);
        if (prog->fn_count > 0u) {
            memcpy(merged, prog->fns, sizeof(FnDef) * (size_t)prog->fn_count);
        }
        for (uint32_t i = 0u; i < iface->fn_count; i++) {
            FnDef fd = iface->fns[i];
            strncpy(fd.origin_module, iface->module_name, RAIN_IDENT_LEN_MAX - 1u);
            fd.is_pub = true;
            fd.is_extern = (fd.type_param_count == 0u);
            merged[prog->fn_count + i] = fd;
        }
        prog->fns = merged;
        prog->fn_count = new_fc;
    }
}
