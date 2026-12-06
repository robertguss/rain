#include "rainc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const Token *toks;
    size_t count;
    size_t pos;
    DiagList *dl;
    bool failed;
} Parser;

static Token peek(const Parser *p, size_t off) {
    size_t idx = p->pos + off;
    if (idx >= p->count) {
        return p->toks[p->count - 1];
    }
    return p->toks[idx];
}

static Token adv(Parser *p) {
    Token t = peek(p, 0);
    if (p->pos + 1 < p->count) {
        p->pos++;
    }
    return t;
}

static bool match(Parser *p, TokKind k) {
    if (peek(p, 0).kind == k) {
        adv(p);
        return true;
    }
    return false;
}

static Token expect(Parser *p, TokKind k, const char *what) {
    Token t = peek(p, 0);
    if (t.kind != k) {
        if (!p->failed) {
            char msg[160];
            snprintf(msg, sizeof(msg), "expected %s", what);
            diag_add(p->dl, "R002", t.line, t.col, msg, "check syntax against docs/REFERENCE.md");
            p->failed = true;
        }
        return t;
    }
    return adv(p);
}

static void copy_ident(char dst[64], Token t) {
    size_t n = t.len < 63 ? t.len : 63;
    memcpy(dst, t.start, n);
    dst[n] = '\0';
}

static TypeRef *parse_type(Parser *p) {
    TypeRef *ty = (TypeRef *)calloc(1, sizeof(TypeRef));
    Token t = peek(p, 0);
    if (t.kind == TK_UPPER || t.kind == TK_LOWER) {
        adv(p);
        copy_ident(ty->name, t);
    } else {
        expect(p, TK_UPPER, "type name");
        return ty;
    }
    if (match(p, TK_LPAREN)) {
        ty->arg0 = parse_type(p);
        if (match(p, TK_COMMA)) {
            ty->arg1 = parse_type(p);
        }
        expect(p, TK_RPAREN, "')'");
    }
    return ty;
}

static Expr *parse_expr(Parser *p, bool allow_slit);

static CallArg *parse_call_args(Parser *p, size_t *out_count) {
    CallArg *args = NULL;
    size_t cnt = 0;
    size_t cap = 0;
    if (peek(p, 0).kind != TK_RPAREN) {
        do {
            if (peek(p, 0).kind == TK_RPAREN) {
                break;
            }
            if (cnt == cap) {
                cap = cap == 0 ? 4 : cap * 2;
                args = (CallArg *)realloc(args, cap * sizeof(CallArg));
            }
            CallArg a;
            a.line = peek(p, 0).line;
            a.mode = MODE_TAKE;
            a.has_explicit_mode = false;
            if (match(p, TK_READ)) {
                a.mode = MODE_READ;
                a.has_explicit_mode = true;
            } else if (match(p, TK_INOUT)) {
                a.mode = MODE_INOUT;
                a.has_explicit_mode = true;
            } else if (match(p, TK_TAKE)) {
                a.mode = MODE_TAKE;
                a.has_explicit_mode = true;
            }
            a.expr = parse_expr(p, true);
            args[cnt++] = a;
        } while (match(p, TK_COMMA));
    }
    *out_count = cnt;
    return args;
}

static Expr *parse_primary(Parser *p, bool allow_slit) {
    Token t = peek(p, 0);
    Expr *e = (Expr *)calloc(1, sizeof(Expr));
    e->line = t.line;
    e->col = t.col;
    if (t.kind == TK_INT) {
        adv(p);
        e->kind = EX_INT;
        e->u.int_val = t.int_val;
        return e;
    }
    if (t.kind == TK_TRUE || t.kind == TK_FALSE) {
        adv(p);
        e->kind = EX_BOOL;
        e->u.bool_val = (t.kind == TK_TRUE);
        return e;
    }
    if (t.kind == TK_OK || t.kind == TK_ERR) {
        adv(p);
        expect(p, TK_LPAREN, "'('");
        e->kind = (t.kind == TK_OK) ? EX_OK : EX_ERR;
        e->u.wrap.inner = parse_expr(p, true);
        expect(p, TK_RPAREN, "')'");
        return e;
    }
    if (t.kind == TK_LPAREN) {
        adv(p);
        free(e);
        Expr *inner = parse_expr(p, true);
        expect(p, TK_RPAREN, "')'");
        return inner;
    }
    if (t.kind == TK_LOWER) {
        adv(p);
        if (match(p, TK_LPAREN)) {
            e->kind = EX_CALL;
            copy_ident(e->u.call.callee, t);
            e->u.call.args = parse_call_args(p, &e->u.call.arg_count);
            expect(p, TK_RPAREN, "')'");
            return e;
        }
        e->kind = EX_VAR;
        copy_ident(e->u.var_name, t);
        return e;
    }
    if (t.kind == TK_UPPER && allow_slit && peek(p, 1).kind == TK_LBRACE) {
        adv(p);
        expect(p, TK_LBRACE, "'{'");
        e->kind = EX_STRUCT_LIT;
        copy_ident(e->u.slit.struct_name, t);
        size_t cnt = 0, cap = 0;
        FieldInit *inits = NULL;
        while (peek(p, 0).kind != TK_RBRACE && peek(p, 0).kind != TK_EOF && !p->failed) {
            Token fn = expect(p, TK_LOWER, "field name");
            expect(p, TK_COLON, "':'");
            Expr *val = parse_expr(p, true);
            if (cnt == cap) {
                cap = cap == 0 ? 4 : cap * 2;
                inits = (FieldInit *)realloc(inits, cap * sizeof(FieldInit));
            }
            FieldInit fi;
            copy_ident(fi.name, fn);
            fi.value = val;
            fi.line = fn.line;
            inits[cnt++] = fi;
            if (!match(p, TK_COMMA)) {
                break;
            }
        }
        expect(p, TK_RBRACE, "'}'");
        e->u.slit.inits = inits;
        e->u.slit.init_count = cnt;
        return e;
    }
    expect(p, TK_LOWER, "expression");
    return e;
}

static Expr *parse_postfix(Parser *p, bool allow_slit) {
    Expr *e = parse_primary(p, allow_slit);
    while (match(p, TK_DOT)) {
        Token fn = expect(p, TK_LOWER, "field name");
        Expr *f = (Expr *)calloc(1, sizeof(Expr));
        f->kind = EX_FIELD;
        f->line = fn.line;
        f->col = fn.col;
        f->u.field.base = e;
        copy_ident(f->u.field.field_name, fn);
        e = f;
    }
    return e;
}

static Expr *parse_unary(Parser *p, bool allow_slit) {
    Token t = peek(p, 0);
    if (t.kind == TK_TRY) {
        adv(p);
        Expr *e = (Expr *)calloc(1, sizeof(Expr));
        e->kind = EX_TRY;
        e->line = t.line;
        e->col = t.col;
        e->u.wrap.inner = parse_unary(p, allow_slit);
        return e;
    }
    if (t.kind == TK_MINUS || t.kind == TK_NOT) {
        adv(p);
        Expr *e = (Expr *)calloc(1, sizeof(Expr));
        e->kind = EX_UNARY;
        e->line = t.line;
        e->col = t.col;
        e->u.unary.op = t.kind;
        e->u.unary.operand = parse_unary(p, allow_slit);
        return e;
    }
    return parse_postfix(p, allow_slit);
}

static Expr *make_bin(TokKind op, Expr *lhs, Expr *rhs, Token t) {
    Expr *e = (Expr *)calloc(1, sizeof(Expr));
    e->kind = EX_BINARY;
    e->line = t.line;
    e->col = t.col;
    e->u.binary.op = op;
    e->u.binary.lhs = lhs;
    e->u.binary.rhs = rhs;
    return e;
}

static Expr *parse_mul(Parser *p, bool allow_slit) {
    Expr *lhs = parse_unary(p, allow_slit);
    while (peek(p, 0).kind == TK_STAR || peek(p, 0).kind == TK_SLASH || peek(p, 0).kind == TK_PERCENT) {
        Token t = adv(p);
        lhs = make_bin(t.kind, lhs, parse_unary(p, allow_slit), t);
    }
    return lhs;
}

static Expr *parse_add(Parser *p, bool allow_slit) {
    Expr *lhs = parse_mul(p, allow_slit);
    while (peek(p, 0).kind == TK_PLUS || peek(p, 0).kind == TK_MINUS) {
        Token t = adv(p);
        lhs = make_bin(t.kind, lhs, parse_mul(p, allow_slit), t);
    }
    return lhs;
}

static Expr *parse_cmp(Parser *p, bool allow_slit) {
    Expr *lhs = parse_add(p, allow_slit);
    TokKind k = peek(p, 0).kind;
    if (k == TK_EQEQ || k == TK_BANGEQ || k == TK_LT || k == TK_GT || k == TK_LE || k == TK_GE) {
        Token t = adv(p);
        lhs = make_bin(t.kind, lhs, parse_add(p, allow_slit), t);
    }
    return lhs;
}

static Expr *parse_and(Parser *p, bool allow_slit) {
    Expr *lhs = parse_cmp(p, allow_slit);
    while (peek(p, 0).kind == TK_AND) {
        Token t = adv(p);
        lhs = make_bin(t.kind, lhs, parse_cmp(p, allow_slit), t);
    }
    return lhs;
}

static Expr *parse_expr(Parser *p, bool allow_slit) {
    Expr *lhs = parse_and(p, allow_slit);
    while (peek(p, 0).kind == TK_OR) {
        Token t = adv(p);
        lhs = make_bin(t.kind, lhs, parse_and(p, allow_slit), t);
    }
    return lhs;
}

static Stmt **parse_block(Parser *p, size_t *out_count);

static Stmt *parse_stmt(Parser *p) {
    Token t = peek(p, 0);
    Stmt *st = (Stmt *)calloc(1, sizeof(Stmt));
    st->line = t.line;
    st->col = t.col;
    if (t.kind == TK_LET || t.kind == TK_VAR) {
        adv(p);
        if (t.kind == TK_LET && peek(p, 0).kind == TK_UPPER) {
            Token sn = adv(p);
            expect(p, TK_LBRACE, "'{'");
            FieldBind *binds = NULL;
            size_t bcnt = 0, bcap = 0;
            while (peek(p, 0).kind != TK_RBRACE && peek(p, 0).kind != TK_EOF && !p->failed) {
                Token fn = expect(p, TK_LOWER, "field name");
                expect(p, TK_COLON, "':'");
                FieldBind fb;
                memset(&fb, 0, sizeof(fb));
                copy_ident(fb.field_name, fn);
                fb.line = fn.line;
                if (match(p, TK_UNDERSCORE)) {
                    fb.is_discard = true;
                } else {
                    Token bn = expect(p, TK_LOWER, "binding name or '_'");
                    copy_ident(fb.bind_name, bn);
                }
                if (bcnt == bcap) {
                    bcap = bcap == 0 ? 4 : bcap * 2;
                    binds = (FieldBind *)realloc(binds, bcap * sizeof(FieldBind));
                }
                binds[bcnt++] = fb;
                if (!match(p, TK_COMMA)) break;
            }
            expect(p, TK_RBRACE, "'}'");
            expect(p, TK_EQ, "'='");
            st->kind = ST_UNPACK;
            copy_ident(st->u.unpack_st.struct_name, sn);
            st->u.unpack_st.binds = binds;
            st->u.unpack_st.bind_count = bcnt;
            st->u.unpack_st.init = parse_expr(p, true);
            return st;
        }
        Token name = expect(p, TK_LOWER, "variable name");
        expect(p, TK_EQ, "'='");
        st->kind = ST_LET;
        st->u.let_st.is_mut = (t.kind == TK_VAR);
        copy_ident(st->u.let_st.name, name);
        st->u.let_st.init = parse_expr(p, true);
        return st;
    }
    if (t.kind == TK_UNDERSCORE) {
        adv(p);
        expect(p, TK_EQ, "'='");
        st->kind = ST_DISCARD;
        st->u.discard_st.value = parse_expr(p, true);
        return st;
    }
    if (t.kind == TK_RETURN) {
        adv(p);
        st->kind = ST_RETURN;
        st->u.ret_st.value = parse_expr(p, true);
        return st;
    }
    if (t.kind == TK_IF) {
        adv(p);
        st->kind = ST_IF;
        st->u.if_st.cond = parse_expr(p, false);
        st->u.if_st.then_stmts = parse_block(p, &st->u.if_st.then_count);
        if (match(p, TK_ELSE)) {
            if (peek(p, 0).kind == TK_IF) {
                Stmt **arr = (Stmt **)malloc(sizeof(Stmt *));
                arr[0] = parse_stmt(p);
                st->u.if_st.else_stmts = arr;
                st->u.if_st.else_count = 1;
            } else {
                st->u.if_st.else_stmts = parse_block(p, &st->u.if_st.else_count);
            }
        }
        return st;
    }
    if (t.kind == TK_WHILE) {
        adv(p);
        st->kind = ST_WHILE;
        st->u.while_st.cond = parse_expr(p, false);
        st->u.while_st.body = parse_block(p, &st->u.while_st.body_count);
        return st;
    }
    if (t.kind == TK_WITH) {
        adv(p);
        st->kind = ST_WITH;
        st->u.with_st.is_mut = match(p, TK_VAR);
        Token name = expect(p, TK_LOWER, "resource variable");
        copy_ident(st->u.with_st.name, name);
        expect(p, TK_EQ, "'='");
        st->u.with_st.init = parse_expr(p, false);
        st->u.with_st.body = parse_block(p, &st->u.with_st.body_count);
        expect(p, TK_CLOSE, "'close'");
        Token cfn = expect(p, TK_LOWER, "close function");
        copy_ident(st->u.with_st.close_fn, cfn);
        expect(p, TK_LPAREN, "'('");
        expect(p, TK_TAKE, "'take'");
        Token carg = expect(p, TK_LOWER, "close variable");
        copy_ident(st->u.with_st.close_arg, carg);
        expect(p, TK_RPAREN, "')'");
        return st;
    }
    if (t.kind == TK_HANDLE) {
        adv(p);
        st->kind = ST_HANDLE;
        Token eff = expect(p, TK_UPPER, "effect name");
        copy_ident(st->u.handle_st.effect, eff);
        expect(p, TK_WITH, "'with'");
        Token hnd = expect(p, TK_UPPER, "handler name");
        copy_ident(st->u.handle_st.handler, hnd);
        st->u.handle_st.body = parse_block(p, &st->u.handle_st.body_count);
        return st;
    }
    if (t.kind == TK_LOWER && peek(p, 1).kind == TK_EQ) {
        adv(p);
        expect(p, TK_EQ, "'='");
        st->kind = ST_ASSIGN;
        copy_ident(st->u.assign_st.target, t);
        st->u.assign_st.value = parse_expr(p, true);
        return st;
    }
    if (t.kind == TK_LOWER && peek(p, 1).kind == TK_LPAREN) {
        st->kind = ST_CALL;
        st->u.call_st.call_expr = parse_primary(p, true);
        return st;
    }
    if (t.kind == TK_TRY) {
        st->kind = ST_CALL;
        st->u.call_st.call_expr = parse_unary(p, true);
        return st;
    }
    diag_add(p->dl, "R002", t.line, t.col, "unexpected statement token",
             "statements must be let, var, _, assignment, return, if, while, with, handle, or call");
    p->failed = true;
    adv(p);
    return st;
}

static Stmt **parse_block(Parser *p, size_t *out_count) {
    expect(p, TK_LBRACE, "'{'");
    Stmt **stmts = NULL;
    size_t cnt = 0, cap = 0;
    while (peek(p, 0).kind != TK_RBRACE && peek(p, 0).kind != TK_EOF && !p->failed) {
        if (cnt == cap) {
            cap = cap == 0 ? 8 : cap * 2;
            stmts = (Stmt **)realloc(stmts, cap * sizeof(Stmt *));
        }
        stmts[cnt++] = parse_stmt(p);
    }
    expect(p, TK_RBRACE, "'}'");
    *out_count = cnt;
    return stmts;
}

static uint32_t effect_bit(const char *name) {
    if (strcmp(name, "Net") == 0) return EFF_NET;
    if (strcmp(name, "Alloc") == 0) return EFF_ALLOC;
    if (strcmp(name, "Panic") == 0) return EFF_PANIC;
    return 0;
}

Program *parse_tokens(const Token *toks, size_t count, DiagList *dl) {
    Parser p = {toks, count, 0, dl, false};
    Program *prog = (Program *)calloc(1, sizeof(Program));
    if (match(&p, TK_MODULE)) {
        Token m = expect(&p, TK_UPPER, "module name");
        copy_ident(prog->module_name, m);
    }
    while (match(&p, TK_IMPORT)) {
        expect(&p, TK_UPPER, "import name");
    }
    size_t scap = 0, fcap = 0;
    while (peek(&p, 0).kind != TK_EOF && !p.failed) {
        match(&p, TK_PUB);
        Token t = peek(&p, 0);
        if (t.kind == TK_VALUE || t.kind == TK_LINEAR || t.kind == TK_ARENA || t.kind == TK_STRUCT) {
            StructKind sk = SK_OWNED;
            if (match(&p, TK_VALUE)) sk = SK_VALUE;
            else if (match(&p, TK_LINEAR)) sk = SK_LINEAR;
            else if (match(&p, TK_ARENA)) sk = SK_ARENA;
            expect(&p, TK_STRUCT, "'struct'");
            Token sn = expect(&p, TK_UPPER, "struct name");
            expect(&p, TK_LBRACE, "'{'");
            FieldDef *flds = NULL;
            size_t fcnt = 0, flcap = 0;
            while (peek(&p, 0).kind != TK_RBRACE && peek(&p, 0).kind != TK_EOF && !p.failed) {
                Token fn = expect(&p, TK_LOWER, "field name");
                expect(&p, TK_COLON, "':'");
                TypeRef *fty = parse_type(&p);
                if (fcnt == flcap) {
                    flcap = flcap == 0 ? 4 : flcap * 2;
                    flds = (FieldDef *)realloc(flds, flcap * sizeof(FieldDef));
                }
                FieldDef fd;
                copy_ident(fd.name, fn);
                fd.ty = fty;
                fd.line = fn.line;
                flds[fcnt++] = fd;
                if (!match(&p, TK_COMMA)) break;
            }
            expect(&p, TK_RBRACE, "'}'");
            if (prog->struct_count == scap) {
                scap = scap == 0 ? 8 : scap * 2;
                prog->structs = (StructDef *)realloc(prog->structs, scap * sizeof(StructDef));
            }
            StructDef sd;
            copy_ident(sd.name, sn);
            sd.kind = sk;
            sd.fields = flds;
            sd.field_count = fcnt;
            sd.line = sn.line;
            prog->structs[prog->struct_count++] = sd;
        } else if (t.kind == TK_EXTERN || t.kind == TK_FN) {
            bool is_ext = match(&p, TK_EXTERN);
            expect(&p, TK_FN, "'fn'");
            Token fn = expect(&p, TK_LOWER, "function name");
            expect(&p, TK_LPAREN, "'('");
            ParamDef *params = NULL;
            size_t pcnt = 0, pcap = 0;
            while (peek(&p, 0).kind != TK_RPAREN && peek(&p, 0).kind != TK_EOF && !p.failed) {
                Token pn = expect(&p, TK_LOWER, "param name");
                expect(&p, TK_COLON, "':'");
                ParamMode pm = MODE_TAKE;
                if (match(&p, TK_READ)) pm = MODE_READ;
                else if (match(&p, TK_INOUT)) pm = MODE_INOUT;
                else match(&p, TK_TAKE);
                TypeRef *pty = parse_type(&p);
                if (pcnt == pcap) {
                    pcap = pcap == 0 ? 4 : pcap * 2;
                    params = (ParamDef *)realloc(params, pcap * sizeof(ParamDef));
                }
                ParamDef pd;
                copy_ident(pd.name, pn);
                pd.mode = pm;
                pd.ty = pty;
                pd.line = pn.line;
                params[pcnt++] = pd;
                if (!match(&p, TK_COMMA)) break;
            }
            expect(&p, TK_RPAREN, "')'");
            expect(&p, TK_ARROW, "'->'");
            TypeRef *ret = parse_type(&p);
            uint32_t effs = 0;
            if (match(&p, TK_WITH)) {
                do {
                    Token ef = expect(&p, TK_UPPER, "effect name");
                    char ename[64];
                    copy_ident(ename, ef);
                    effs |= effect_bit(ename);
                } while (match(&p, TK_COMMA));
            }
            Stmt **body = NULL;
            size_t bcnt = 0;
            if (!is_ext) {
                body = parse_block(&p, &bcnt);
            }
            if (prog->fn_count == fcap) {
                fcap = fcap == 0 ? 8 : fcap * 2;
                prog->fns = (FnDef *)realloc(prog->fns, fcap * sizeof(FnDef));
            }
            FnDef fdef;
            copy_ident(fdef.name, fn);
            fdef.is_extern = is_ext;
            fdef.params = params;
            fdef.param_count = pcnt;
            fdef.ret = ret;
            fdef.effects = effs;
            fdef.body = body;
            fdef.body_count = bcnt;
            fdef.line = fn.line;
            prog->fns[prog->fn_count++] = fdef;
        } else {
            diag_add(dl, "R002", t.line, t.col, "unexpected top-level declaration",
                     "expected struct, value struct, linear struct, fn, or extern fn");
            break;
        }
    }
    return prog;
}
