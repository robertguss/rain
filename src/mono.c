#include "rainc.h"
#include "builtin_reg.h"
#include <stdio.h>
#include <string.h>

typedef struct {
    char param[RAIN_TYPE_PARAM_MAX][RAIN_IDENT_LEN_MAX];
    TypeRef *actual[RAIN_TYPE_PARAM_MAX];
    uint32_t count;
} TypeSubst;

typedef struct {
    char name[RAIN_IDENT_LEN_MAX];
    TypeRef *ty;
} MonoVar;

typedef struct {
    RainArena *arena;
    MonoVar *vars;
    uint32_t count;
    uint32_t cap;
} MonoEnv;

typedef struct {
    RainArena *arena;
    RainArena *scratch;
    Program *prog;
    DiagList *dl;
    StructDef *gen_structs;
    uint32_t gen_struct_count;
    uint32_t gen_struct_cap;
    EnumDef *gen_enums;
    uint32_t gen_enum_count;
    uint32_t gen_enum_cap;
    FnDef *gen_fns;
    uint32_t gen_fn_count;
    uint32_t gen_fn_cap;
    uint32_t mono_count;
    TypeRef *yield_inferred;
    TypeRef *yield_exp;
    TypeRef *cur_fn_ret;
    bool in_yield_expr;
    TypeRef *ret_inferred;
    bool depth_overflow;
    bool changed;
    const char *cur_origin;
} MonoCtx;

static bool mono_in_foreign_gen(const MonoCtx *ctx) {
    return ctx->cur_origin != NULL && ctx->cur_origin[0] != '\0' &&
           strcmp(ctx->cur_origin, ctx->prog->module_name) != 0;
}

_Static_assert(RAIN_TYPE_PARAM_MAX <= RAIN_REGION_PARAM_MAX, "type params fit generic cap");

static const StructDef *find_gen_struct(const MonoCtx *ctx, const char *name) {
    assert(ctx != NULL);
    assert(name != NULL);
    for (uint32_t i = 0u; i < ctx->gen_struct_count; i++) {
        if (strcmp(ctx->gen_structs[i].name, name) == 0) {
            return &ctx->gen_structs[i];
        }
    }
    return NULL;
}

static const EnumDef *find_gen_enum(const MonoCtx *ctx, const char *name) {
    assert(ctx != NULL);
    assert(name != NULL);
    for (uint32_t i = 0u; i < ctx->gen_enum_count; i++) {
        if (strcmp(ctx->gen_enums[i].name, name) == 0) {
            return &ctx->gen_enums[i];
        }
    }
    return NULL;
}

static const FnDef *find_gen_fn(const MonoCtx *ctx, const char *mod, const char *name) {
    assert(ctx != NULL);
    assert(name != NULL);
    const char *want = (mod != NULL && mod[0] != '\0') ? mod : ctx->prog->module_name;
    for (uint32_t i = 0u; i < ctx->gen_fn_count; i++) {
        if (strcmp(ctx->gen_fns[i].name, name) == 0 &&
            strcmp(ctx->gen_fns[i].origin_module, want) == 0) {
            return &ctx->gen_fns[i];
        }
    }
    return NULL;
}

static TypeRef *menv_find_upto(const MonoEnv *menv, uint32_t limit, const char *name) {
    assert(menv != NULL);
    assert(name != NULL);
    uint32_t n = limit < menv->count ? limit : menv->count;
    for (uint32_t i = n; i > 0u; i--) {
        if (strcmp(menv->vars[i - 1u].name, name) == 0) {
            return menv->vars[i - 1u].ty;
        }
    }
    return NULL;
}

static TypeRef *menv_find(const MonoEnv *menv, const char *name) {
    assert(menv != NULL);
    assert(name != NULL);
    return menv_find_upto(menv, menv->count, name);
}

static void menv_push(MonoEnv *menv, const char *name, TypeRef *ty) {
    assert(menv != NULL);
    assert(menv->arena != NULL);
    if (name == NULL || name[0] == '\0' || ty == NULL) {
        return;
    }
    if (menv->count >= menv->cap) {
        MonoVar *next = (MonoVar *)arena_grow_array(
            menv->arena, menv->vars, menv->count, &menv->cap,
            sizeof(MonoVar), RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return; }
        menv->vars = next;
    }
    strncpy(menv->vars[menv->count].name, name, RAIN_IDENT_LEN_MAX - 1u);
    menv->vars[menv->count].name[RAIN_IDENT_LEN_MAX - 1u] = '\0';
    menv->vars[menv->count].ty = ty;
    menv->count += 1u;
    assert(menv->count <= menv->cap);
}

static TypeRef *subst_lookup(const TypeSubst *sub, const char *name) {
    assert(name != NULL);
    if (sub == NULL) { return NULL; }
    for (uint32_t i = 0u; i < sub->count; i++) {
        if (strcmp(sub->param[i], name) == 0) { return sub->actual[i]; }
    }
    return NULL;
}

static void report_mono_depth(MonoCtx *ctx, uint32_t line) {
    assert(ctx != NULL);
    assert(ctx->dl != NULL);
    if (!ctx->depth_overflow) {
        ctx->depth_overflow = true;
        diag_add(ctx->dl, "R003", line, 1u,
                 "generic instantiation exceeded maximum AST depth",
                 "simplify deeply nested expressions inside generic functions");
    }
}

static TypeRef *clone_type_subst(MonoCtx *ctx, const TypeRef *ty,
                                 const TypeSubst *sub, uint32_t line, uint32_t depth) {
    assert(ctx != NULL);
    assert(ctx->arena != NULL);
    if (ty == NULL) { return NULL; }
    if (depth >= RAIN_AST_DEPTH_MAX) {
        report_mono_depth(ctx, line);
        return type_make(ctx->arena, "Unit", NULL, NULL);
    }
    if (ty->fn_sig != NULL) {
        TypeRef *out = type_make(ctx->arena, "@fn", NULL, NULL);
        FnTypeSig *ns = (FnTypeSig *)arena_alloc(ctx->arena, sizeof(FnTypeSig));
        *ns = *ty->fn_sig;
        for (uint32_t i = 0u; i < ns->param_count; i++) {
            ns->param_types[i] = clone_type_subst(ctx, ty->fn_sig->param_types[i],
                                                  sub, line, depth + 1u);
        }
        ns->ret_type = clone_type_subst(ctx, ty->fn_sig->ret_type, sub, line, depth + 1u);
        out->fn_sig = ns;
        return out;
    }
    if (ty->arg0 == NULL && sub != NULL) {
        TypeRef *rep = subst_lookup(sub, ty->name);
        if (rep != NULL) {
            return clone_type_subst(ctx, rep, NULL, line, depth + 1u);
        }
    }
    TypeRef *out = (TypeRef *)arena_alloc(ctx->arena, sizeof(TypeRef));
    strncpy(out->name, ty->name, RAIN_IDENT_LEN_MAX - 1u);
    uint32_t ac = type_arg_count(ty);
    for (uint32_t i = 0u; i < ac; i++) {
        type_set_arg(out, i, clone_type_subst(ctx, type_arg_at(ty, i), sub, line, depth + 1u));
    }
    return out;
}

static Expr *clone_expr_subst(MonoCtx *ctx, const Expr *e, const TypeSubst *sub, uint32_t depth);
static Stmt *clone_stmt_subst(MonoCtx *ctx, const Stmt *st, const TypeSubst *sub, uint32_t depth);
static Stmt **clone_block_subst(MonoCtx *ctx, Stmt *const *stmts, uint32_t count,
                                const TypeSubst *sub, uint32_t depth);

static void clone_expr_extra(MonoCtx *ctx, const Expr *e, Expr *out,
                             const TypeSubst *sub, uint32_t depth) {
    RainArena *arena = ctx->arena;
    if (e->kind == EX_ARRAY_LIT && e->u.array_lit.count > 0u) {
        size_t sz = sizeof(Expr *) * (size_t)e->u.array_lit.count;
        out->u.array_lit.elems = (Expr **)arena_alloc(arena, sz);
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            out->u.array_lit.elems[i] = clone_expr_subst(ctx, e->u.array_lit.elems[i],
                                                         sub, depth + 1u);
        }
    } else if (e->kind == EX_ARRAY_REPEAT) {
        out->u.array_repeat.value = clone_expr_subst(ctx, e->u.array_repeat.value,
                                                     sub, depth + 1u);
        out->u.array_repeat.count_expr = clone_expr_subst(ctx, e->u.array_repeat.count_expr,
                                                          sub, depth + 1u);
    } else if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        ClosureData *nc = (ClosureData *)arena_alloc(arena, sizeof(ClosureData));
        *nc = *e->u.closure;
        for (uint32_t i = 0u; i < nc->param_count; i++) {
            nc->params[i].type_ref = clone_type_subst(ctx, e->u.closure->params[i].type_ref,
                                                      sub, e->line, depth + 1u);
        }
        nc->ret_annot = clone_type_subst(ctx, e->u.closure->ret_annot, sub, e->line, depth + 1u);
        nc->resolved_ret = NULL;
        nc->capture_count = 0u;
        nc->body = clone_block_subst(ctx, e->u.closure->body, e->u.closure->body_count,
                                     sub, depth + 1u);
        out->u.closure = nc;
    }
}

static Expr *clone_expr_compound(MonoCtx *ctx, const Expr *e, Expr *out,
                                 const TypeSubst *sub, uint32_t depth) {
    assert(ctx != NULL);
    assert(e != NULL);
    RainArena *arena = ctx->arena;
    if (e->kind == EX_CALL && e->u.call.arg_count > 0u) {
        size_t sz = sizeof(CallArg) * (size_t)e->u.call.arg_count;
        out->u.call.args = (CallArg *)arena_alloc(arena, sz);
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            out->u.call.args[i] = e->u.call.args[i];
            out->u.call.args[i].expr = clone_expr_subst(ctx, e->u.call.args[i].expr,
                                                        sub, depth + 1u);
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.type_arg_count; i++) {
            out->u.slit.type_args[i] = clone_type_subst(ctx, e->u.slit.type_args[i],
                                                        sub, e->line, depth + 1u);
        }
        if (e->u.slit.init_count > 0u) {
            size_t sz = sizeof(FieldInit) * (size_t)e->u.slit.init_count;
            out->u.slit.inits = (FieldInit *)arena_alloc(arena, sz);
            for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
                out->u.slit.inits[i] = e->u.slit.inits[i];
                out->u.slit.inits[i].value = clone_expr_subst(ctx, e->u.slit.inits[i].value,
                                                              sub, depth + 1u);
            }
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.type_arg_count; i++) {
            out->u.elit.type_args[i] = clone_type_subst(ctx, e->u.elit.type_args[i],
                                                        sub, e->line, depth + 1u);
        }
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            out->u.elit.args[i] = clone_expr_subst(ctx, e->u.elit.args[i], sub, depth + 1u);
        }
    } else if (e->kind == EX_WHEN && e->u.when_ex.arm_count > 0u) {
        size_t sz = sizeof(WhenArm) * (size_t)e->u.when_ex.arm_count;
        out->u.when_ex.arms = (WhenArm *)arena_alloc(arena, sz);
        for (uint32_t i = 0u; i < e->u.when_ex.arm_count; i++) {
            out->u.when_ex.arms[i] = e->u.when_ex.arms[i];
            out->u.when_ex.arms[i].body = clone_block_subst(ctx, e->u.when_ex.arms[i].body,
                                                            e->u.when_ex.arms[i].body_count,
                                                            sub, depth + 1u);
        }
    } else if (e->kind == EX_ISOLATE) {
        out->u.isolate_ex.body = clone_block_subst(ctx, e->u.isolate_ex.body,
                                                   e->u.isolate_ex.body_count, sub, depth + 1u);
    } else if ((e->kind == EX_IF || e->kind == EX_MATCH) && e->u.branch_stmt != NULL) {
        out->u.branch_stmt = clone_stmt_subst(ctx, e->u.branch_stmt, sub, depth + 1u);
    } else {
        clone_expr_extra(ctx, e, out, sub, depth);
    }
    return out;
}

static Expr *clone_expr_subst(MonoCtx *ctx, const Expr *e, const TypeSubst *sub, uint32_t depth) {
    assert(ctx != NULL);
    assert(ctx->arena != NULL);
    if (e == NULL) { return NULL; }
    Expr *out = (Expr *)arena_alloc(ctx->arena, sizeof(Expr));
    if (depth >= RAIN_AST_DEPTH_MAX) {
        report_mono_depth(ctx, e->line);
        out->kind = EX_UNIT;
        out->line = e->line;
        out->col = e->col;
        return out;
    }
    *out = *e;
    out->resolved_type = NULL;
    if (e->type_arg_ref != NULL) {
        out->type_arg_ref = clone_type_subst(ctx, e->type_arg_ref, sub, e->line, depth + 1u);
    }
    switch (e->kind) {
        case EX_INT: case EX_FLOAT: case EX_BOOL: case EX_UNIT: case EX_STR:
        case EX_VAR: case EX_FN_REF:
            return out;
        case EX_TYPE_ARG:
            if (out->type_arg_ref == NULL && sub != NULL) {
                TypeRef *rep = subst_lookup(sub, e->u.type_arg_name);
                if (rep != NULL) {
                    out->type_arg_ref = clone_type_subst(ctx, rep, NULL, e->line, depth + 1u);
                }
            }
            if (out->type_arg_ref != NULL) {
                strncpy(out->u.type_arg_name, out->type_arg_ref->name, RAIN_IDENT_LEN_MAX - 1u);
                out->u.type_arg_name[RAIN_IDENT_LEN_MAX - 1u] = '\0';
            }
            return out;
        case EX_FIELD:
            out->u.field.base = clone_expr_subst(ctx, e->u.field.base, sub, depth + 1u);
            return out;
        case EX_INDEX:
            out->u.index_expr.base = clone_expr_subst(ctx, e->u.index_expr.base, sub, depth + 1u);
            out->u.index_expr.index = clone_expr_subst(ctx, e->u.index_expr.index, sub, depth + 1u);
            return out;
        case EX_SUBSLICE:
            out->u.subslice.base = clone_expr_subst(ctx, e->u.subslice.base, sub, depth + 1u);
            out->u.subslice.start = clone_expr_subst(ctx, e->u.subslice.start, sub, depth + 1u);
            out->u.subslice.end = clone_expr_subst(ctx, e->u.subslice.end, sub, depth + 1u);
            return out;
        case EX_UNARY:
            out->u.unary.operand = clone_expr_subst(ctx, e->u.unary.operand, sub, depth + 1u);
            return out;
        case EX_BINARY:
            out->u.binary.lhs = clone_expr_subst(ctx, e->u.binary.lhs, sub, depth + 1u);
            out->u.binary.rhs = clone_expr_subst(ctx, e->u.binary.rhs, sub, depth + 1u);
            return out;
        case EX_TRY: case EX_OK: case EX_ERR:
            out->u.wrap.inner = clone_expr_subst(ctx, e->u.wrap.inner, sub, depth + 1u);
            return out;
        case EX_CALL: case EX_STRUCT_LIT: case EX_ENUM_LIT:
        case EX_ARRAY_LIT: case EX_ARRAY_REPEAT:
        case EX_WHEN: case EX_ISOLATE: case EX_IF: case EX_MATCH: case EX_CLOSURE:
            return clone_expr_compound(ctx, e, out, sub, depth);
    }
    return out;
}

static void clone_stmt_conc(MonoCtx *ctx, const Stmt *st, Stmt *out,
                            const TypeSubst *sub, uint32_t depth) {
    RainArena *arena = ctx->arena;
    if (st->kind == ST_WHEN && st->u.when_st.arm_count > 0u) {
        size_t sz = sizeof(WhenArm) * (size_t)st->u.when_st.arm_count;
        out->u.when_st.arms = (WhenArm *)arena_alloc(arena, sz);
        for (uint32_t i = 0u; i < st->u.when_st.arm_count; i++) {
            out->u.when_st.arms[i] = st->u.when_st.arms[i];
            out->u.when_st.arms[i].body = clone_block_subst(ctx, st->u.when_st.arms[i].body,
                                                            st->u.when_st.arms[i].body_count,
                                                            sub, depth + 1u);
        }
    } else if (st->kind == ST_SCOPE) {
        out->u.scope_st.body = clone_block_subst(ctx, st->u.scope_st.body,
                                                  st->u.scope_st.body_count, sub, depth + 1u);
    } else if (st->kind == ST_SPAWN) {
        SpawnBlock *sb = (SpawnBlock *)arena_alloc(arena, sizeof(SpawnBlock));
        *sb = *st->u.spawn_st;
        sb->body = clone_block_subst(ctx, sb->body, sb->body_count, sub, depth + 1u);
        out->u.spawn_st = sb;
    } else if (st->kind == ST_HANDLE) {
        out->u.handle_st.body = clone_block_subst(ctx, st->u.handle_st.body,
                                                  st->u.handle_st.body_count, sub, depth + 1u);
    }
}

static Stmt *clone_stmt_ctrl(MonoCtx *ctx, const Stmt *st, Stmt *out,
                             const TypeSubst *sub, uint32_t depth) {
    assert(ctx != NULL);
    assert(st != NULL);
    RainArena *arena = ctx->arena;
    if (st->kind == ST_IF) {
        out->u.if_st.cond = clone_expr_subst(ctx, st->u.if_st.cond, sub, depth + 1u);
        out->u.if_st.then_stmts = clone_block_subst(ctx, st->u.if_st.then_stmts,
                                                    st->u.if_st.then_count, sub, depth + 1u);
        out->u.if_st.else_stmts = clone_block_subst(ctx, st->u.if_st.else_stmts,
                                                    st->u.if_st.else_count, sub, depth + 1u);
    } else if (st->kind == ST_WHILE) {
        out->u.while_st.cond = clone_expr_subst(ctx, st->u.while_st.cond, sub, depth + 1u);
        out->u.while_st.body = clone_block_subst(ctx, st->u.while_st.body,
                                                 st->u.while_st.body_count, sub, depth + 1u);
    } else if (st->kind == ST_FOR_RANGE) {
        out->u.for_range_st.start = clone_expr_subst(ctx, st->u.for_range_st.start,
                                                     sub, depth + 1u);
        out->u.for_range_st.end = clone_expr_subst(ctx, st->u.for_range_st.end, sub, depth + 1u);
        out->u.for_range_st.body = clone_block_subst(ctx, st->u.for_range_st.body,
                                                     st->u.for_range_st.body_count,
                                                     sub, depth + 1u);
    } else if (st->kind == ST_FOR_EACH) {
        out->u.for_each_st.iter = clone_expr_subst(ctx, st->u.for_each_st.iter, sub, depth + 1u);
        out->u.for_each_st.body = clone_block_subst(ctx, st->u.for_each_st.body,
                                                    st->u.for_each_st.body_count, sub, depth + 1u);
    } else if (st->kind == ST_MATCH) {
        out->u.match_st.scrutinee = clone_expr_subst(ctx, st->u.match_st.scrutinee,
                                                     sub, depth + 1u);
        if (st->u.match_st.arm_count > 0u) {
            size_t sz = sizeof(MatchArm) * (size_t)st->u.match_st.arm_count;
            out->u.match_st.arms = (MatchArm *)arena_alloc(arena, sz);
            for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
                out->u.match_st.arms[i] = st->u.match_st.arms[i];
                out->u.match_st.arms[i].body = clone_block_subst(ctx, st->u.match_st.arms[i].body,
                                                                 st->u.match_st.arms[i].body_count,
                                                                 sub, depth + 1u);
            }
        }
    } else if (st->kind == ST_WITH) {
        out->u.with_st.init = clone_expr_subst(ctx, st->u.with_st.init, sub, depth + 1u);
        out->u.with_st.body = clone_block_subst(ctx, st->u.with_st.body,
                                                st->u.with_st.body_count, sub, depth + 1u);
    } else if (st->kind == ST_WITH_COWN) {
        out->u.with_cown_st.init = clone_expr_subst(ctx, st->u.with_cown_st.init, sub, depth + 1u);
        out->u.with_cown_st.body = clone_block_subst(ctx, st->u.with_cown_st.body,
                                                     st->u.with_cown_st.body_count,
                                                     sub, depth + 1u);
    } else {
        clone_stmt_conc(ctx, st, out, sub, depth);
    }
    return out;
}

static Stmt *clone_stmt_subst(MonoCtx *ctx, const Stmt *st, const TypeSubst *sub, uint32_t depth) {
    assert(ctx != NULL);
    assert(st != NULL);
    Stmt *out = (Stmt *)arena_alloc(ctx->arena, sizeof(Stmt));
    if (depth >= RAIN_AST_DEPTH_MAX) {
        report_mono_depth(ctx, st->line);
        out->kind = ST_DISCARD;
        out->line = st->line;
        out->col = st->col;
        Expr *du = (Expr *)arena_alloc(ctx->arena, sizeof(Expr));
        du->kind = EX_UNIT;
        du->line = st->line;
        du->col = st->col;
        out->u.discard_st.value = du;
        return out;
    }
    *out = *st;
    switch (st->kind) {
        case ST_LET:
            out->u.let_st.annot_type = clone_type_subst(ctx, st->u.let_st.annot_type,
                                                        sub, st->line, depth + 1u);
            out->u.let_st.init = clone_expr_subst(ctx, st->u.let_st.init, sub, depth + 1u);
            out->u.let_st.inferred_type = NULL;
            return out;
        case ST_UNPACK:
            for (uint32_t i = 0u; i < st->u.unpack_st.type_arg_count; i++) {
                out->u.unpack_st.type_args[i] = clone_type_subst(ctx, st->u.unpack_st.type_args[i],
                                                                 sub, st->line, depth + 1u);
            }
            if (st->u.unpack_st.bind_count > 0u) {
                size_t sz = sizeof(FieldBind) * (size_t)st->u.unpack_st.bind_count;
                out->u.unpack_st.binds = (FieldBind *)arena_alloc(ctx->arena, sz);
                memcpy(out->u.unpack_st.binds, st->u.unpack_st.binds, sz);
            }
            out->u.unpack_st.init = clone_expr_subst(ctx, st->u.unpack_st.init, sub, depth + 1u);
            return out;
        case ST_ASSIGN:
            out->u.assign_st.lhs = clone_expr_subst(ctx, st->u.assign_st.lhs, sub, depth + 1u);
            out->u.assign_st.value = clone_expr_subst(ctx, st->u.assign_st.value, sub, depth + 1u);
            return out;
        case ST_DISCARD:
            out->u.discard_st.value = clone_expr_subst(ctx, st->u.discard_st.value,
                                                       sub, depth + 1u);
            return out;
        case ST_RETURN:
            out->u.ret_st.value = clone_expr_subst(ctx, st->u.ret_st.value, sub, depth + 1u);
            return out;
        case ST_YIELD:
            out->u.yield_st.value = clone_expr_subst(ctx, st->u.yield_st.value, sub, depth + 1u);
            return out;
        case ST_CALL:
            out->u.call_st.call_expr = clone_expr_subst(ctx, st->u.call_st.call_expr,
                                                        sub, depth + 1u);
            return out;
        case ST_BREAK: case ST_CONTINUE: case ST_DEFER: case ST_RETRY:
            return out;
        case ST_IF: case ST_WHILE: case ST_FOR_RANGE: case ST_FOR_EACH: case ST_MATCH:
        case ST_WITH: case ST_WITH_COWN: case ST_WHEN: case ST_SCOPE: case ST_SPAWN:
        case ST_HANDLE:
            return clone_stmt_ctrl(ctx, st, out, sub, depth);
    }
    return out;
}

static Stmt **clone_block_subst(MonoCtx *ctx, Stmt *const *stmts, uint32_t count,
                                const TypeSubst *sub, uint32_t depth) {
    assert(ctx != NULL);
    if (count == 0u || stmts == NULL) { return NULL; }
    Stmt **out = (Stmt **)arena_alloc(ctx->arena, sizeof(Stmt *) * (size_t)count);
    for (uint32_t i = 0u; i < count; i++) {
        out[i] = clone_stmt_subst(ctx, stmts[i], sub, depth);
    }
    return out;
}

static bool has_nonstatic_region_arg(const Program *prog, const TypeRef *ty, uint32_t depth) {
    assert(prog != NULL);
    if (ty == NULL) { return false; }
    if (depth >= RAIN_AST_DEPTH_MAX) { return true; }
    if (ty->fn_sig != NULL) {
        const FnTypeSig *sig = ty->fn_sig;
        for (uint32_t i = 0u; i < sig->param_count; i++) {
            if (has_nonstatic_region_arg(prog, sig->param_types[i], depth + 1u)) { return true; }
        }
        return has_nonstatic_region_arg(prog, sig->ret_type, depth + 1u);
    }
    if (strcmp(ty->name, "Slice") == 0) {
        return ty->arg0 == NULL || strcmp(ty->arg0->name, "static") != 0;
    }
    if (strcmp(ty->name, "WireView") == 0 || strcmp(ty->name, "Handle") == 0 ||
        strcmp(ty->name, "PoolHandle") == 0) {
        return ty->arg1 == NULL || strcmp(ty->arg1->name, "static") != 0;
    }
    if (strcmp(ty->name, "Cown") == 0 && ty->arg1 != NULL &&
        strcmp(ty->arg1->name, "static") != 0) {
        return true;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL && sd->region_param_count > 0u) {
        uint32_t ac = type_arg_count(ty);
        if (ac < sd->region_param_count) { return true; }
        for (uint32_t i = 0u; i < ac; i++) {
            TypeRef *ra = type_arg_at(ty, i);
            if (ra == NULL || strcmp(ra->name, "static") != 0) { return true; }
        }
    }
    uint32_t ac = type_arg_count(ty);
    for (uint32_t i = 0u; i < ac; i++) {
        if (has_nonstatic_region_arg(prog, type_arg_at(ty, i), depth + 1u)) {
            return true;
        }
    }
    return false;
}

static bool append_key(char buf[RAIN_IDENT_LEN_MAX], const char *part) {
    size_t n = strlen(buf);
    if (strlen(part) >= RAIN_IDENT_LEN_MAX - n) { return false; }
    strcpy(buf + n, part);
    return true;
}

static uint64_t mono_fnv1a_str(uint64_t h, const char *s) {
    for (size_t i = 0u; s[i] != '\0'; i++) {
        h ^= (uint64_t)(uint8_t)s[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static bool mono_hash_type(const TypeRef *ty, uint64_t *h, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    const FnTypeSig *sig = ty->fn_sig;
    char tag[32];
    if (sig != NULL) {
        snprintf(tag, sizeof(tag), "$F%u_%c%c%x", sig->param_count,
                 sig->is_extern_c ? 'c' : 'r',
                 sig->uses_cown_sync ? 's' : 'u',
                 (unsigned)sig->effects);
        *h = mono_fnv1a_str(*h, tag);
        for (uint32_t i = 0u; i < sig->param_count; i++) {
            ParamMode mode = sig->param_modes[i];
            const char *mtag = mode == MODE_READ ? "$r" : (mode == MODE_INOUT ? "$i" : "$t");
            *h = mono_fnv1a_str(*h, mtag);
            if (!mono_hash_type(sig->param_types[i], h, depth + 1u)) { return false; }
        }
        *h = mono_fnv1a_str(*h, "$o");
        return mono_hash_type(sig->ret_type, h, depth + 1u);
    }
    if (is_array_type(ty)) {
        snprintf(tag, sizeof(tag), "$A%s$", ty->arg1->name);
        *h = mono_fnv1a_str(*h, tag);
        return mono_hash_type(ty->arg0, h, depth + 1u);
    }
    *h = mono_fnv1a_str(*h, ty->name);
    uint32_t ac = type_arg_count(ty);
    if (ac > 0u) {
        snprintf(tag, sizeof(tag), "$%u", ac);
        *h = mono_fnv1a_str(*h, tag);
    }
    for (uint32_t i = 0u; i < ac; i++) {
        *h = mono_fnv1a_str(*h, "$");
        if (!mono_hash_type(type_arg_at(ty, i), h, depth + 1u)) { return false; }
    }
    return true;
}

static bool mono_encode_type(const TypeRef *ty, char buf[RAIN_IDENT_LEN_MAX], uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    const FnTypeSig *sig = ty->fn_sig;
    char tag[32];
    if (sig != NULL) {
        snprintf(tag, sizeof(tag), "$F%u_%c%c%x", sig->param_count,
                 sig->is_extern_c ? 'c' : 'r',
                 sig->uses_cown_sync ? 's' : 'u',
                 (unsigned)sig->effects);
        if (!append_key(buf, tag)) { return false; }
        for (uint32_t i = 0u; i < sig->param_count; i++) {
            ParamMode mode = sig->param_modes[i];
            const char *mtag = mode == MODE_READ ? "$r" : (mode == MODE_INOUT ? "$i" : "$t");
            if (!append_key(buf, mtag) ||
                !mono_encode_type(sig->param_types[i], buf, depth + 1u)) { return false; }
        }
        return append_key(buf, "$o") && mono_encode_type(sig->ret_type, buf, depth + 1u);
    }
    if (is_array_type(ty)) {
        snprintf(tag, sizeof(tag), "$A%s$", ty->arg1->name);
        return append_key(buf, tag) && mono_encode_type(ty->arg0, buf, depth + 1u);
    }
    if (!append_key(buf, ty->name)) { return false; }
    uint32_t ac = type_arg_count(ty);
    if (ac > 0u) {
        snprintf(tag, sizeof(tag), "$%u", ac);
        if (!append_key(buf, tag)) { return false; }
    }
    for (uint32_t i = 0u; i < ac; i++) {
        if (!append_key(buf, "$") ||
            !mono_encode_type(type_arg_at(ty, i), buf, depth + 1u)) { return false; }
    }
    return true;
}

static bool mono_mangle_name(MonoCtx *ctx, const char *base, TypeRef *const *args,
                             uint32_t count, char out[RAIN_IDENT_LEN_MAX], uint32_t line) {
    assert(ctx != NULL);
    assert(base != NULL);
    for (uint32_t i = 0u; i < count; i++) {
        if (args[i] == NULL) { return false; }
        if (has_nonstatic_region_arg(ctx->prog, args[i], 0u)) {
            diag_add(ctx->dl, "R303", line, 1u,
                     "generic type argument cannot carry a non-static borrow region",
                     "declare an explicit [r] region parameter instead");
            return false;
        }
    }
    int n = snprintf(out, RAIN_IDENT_LEN_MAX, "%s$%u", base, count);
    bool fits = n >= 0 && (size_t)n < RAIN_IDENT_LEN_MAX;
    for (uint32_t i = 0u; fits && i < count; i++) {
        fits = append_key(out, "$") && mono_encode_type(args[i], out, 0u);
    }
    if (fits) { return true; }
    uint64_t h = 14695981039346656037ULL;
    char hdr[32];
    snprintf(hdr, sizeof(hdr), "$%u", count);
    h = mono_fnv1a_str(mono_fnv1a_str(h, base), hdr);
    for (uint32_t i = 0u; i < count; i++) {
        h = mono_fnv1a_str(h, "$");
        if (!mono_hash_type(args[i], &h, 0u)) {
            diag_add(ctx->dl, "R303", line, 1u,
                     "monomorphized generic type nesting exceeds depth limit",
                     "simplify recursive or deeply nested generic type arguments");
            return false;
        }
    }
    size_t blen = strlen(base);
    if (blen > 40u) { blen = 40u; }
    snprintf(out, RAIN_IDENT_LEN_MAX, "%.*s$H%016llx",
             (int)blen, base, (unsigned long long)h);
    return true;
}

static void rewrite_type(MonoCtx *ctx, TypeRef *ty, uint32_t line, uint32_t depth);

static bool instantiate_struct(MonoCtx *ctx, const StructDef *gs, TypeRef *const *targs,
                               uint32_t tcnt, char out_name[RAIN_IDENT_LEN_MAX], uint32_t line,
                               uint32_t depth) {
    assert(ctx != NULL);
    assert(gs != NULL);
    if (tcnt != gs->type_param_count) {
        diag_add(ctx->dl, "R303", line, 1u, "wrong number of generic type arguments for struct",
                 "match struct [T, ...] type parameter count");
        return false;
    }
    if (!check_type_param_bounds(ctx->prog, gs->type_params, gs->type_bounds,
                                 gs->type_bound_count, tcnt, targs, line, ctx->dl)) {
        return false;
    }
    if (!mono_mangle_name(ctx, gs->name, targs, tcnt, out_name, line)) { return false; }
    if (find_struct_def(ctx->prog, out_name) != NULL) { return true; }
    if (ctx->mono_count >= RAIN_TABLE_HARD_MAX) {
        diag_add(ctx->dl, "R303", line, 1u,
                 "generic instantiation limit exceeded (possible recursive generic)",
                 "limit recursive generic nesting");
        return false;
    }
    TypeSubst sub;
    memset(&sub, 0, sizeof(sub));
    sub.count = tcnt;
    for (uint32_t i = 0u; i < tcnt; i++) {
        strcpy(sub.param[i], gs->type_params[i]);
        sub.actual[i] = targs[i];
    }
    StructDef sd = *gs;
    strcpy(sd.name, out_name);
    strcpy(sd.gen_base, gs->name);
    sd.type_param_count = 0u;
    sd.generic_param_count = gs->region_param_count;
    for (uint32_t i = 0u; i < sd.generic_param_count; i++) { sd.generic_is_type[i] = false; }
    sd.gen_arg_count = tcnt;
    for (uint32_t i = 0u; i < tcnt; i++) {
        sd.gen_args[i] = clone_type_subst(ctx, targs[i], NULL, line, 0u);
    }
    if (gs->field_count > 0u) {
        sd.fields = (FieldDef *)arena_alloc(ctx->arena, sizeof(FieldDef) * (size_t)gs->field_count);
        for (uint32_t i = 0u; i < gs->field_count; i++) {
            sd.fields[i] = gs->fields[i];
            sd.fields[i].type_ref = clone_type_subst(ctx, gs->fields[i].type_ref, &sub, line, 0u);
        }
    }
    if (!prog_push_struct(ctx->arena, ctx->prog, sd)) {
        diag_add(ctx->dl, "R003", line, 1u, "too many structs during generic instantiation",
                 "split module");
        return false;
    }
    ctx->mono_count += 1u;
    ctx->changed = true;
    if (sd.derive_count > 0u) {
        for (uint32_t i = 0u; i < sd.field_count; i++) {
            rewrite_type(ctx, sd.fields[i].type_ref, sd.fields[i].line, depth + 1u);
        }
        synthesize_derived_for_struct(ctx->arena, ctx->prog, &sd, false, ctx->dl);
    }
    return true;
}

static bool instantiate_enum(MonoCtx *ctx, const EnumDef *ge, TypeRef *const *targs,
                             uint32_t tcnt, char out_name[RAIN_IDENT_LEN_MAX], uint32_t line,
                             uint32_t depth) {
    assert(ctx != NULL);
    assert(ge != NULL);
    if (tcnt != ge->type_param_count) {
        diag_add(ctx->dl, "R303", line, 1u, "wrong number of generic type arguments for enum",
                 "match enum [T, ...] type parameter count");
        return false;
    }
    if (!check_type_param_bounds(ctx->prog, ge->type_params, ge->type_bounds,
                                 ge->type_bound_count, tcnt, targs, line, ctx->dl)) {
        return false;
    }
    if (!mono_mangle_name(ctx, ge->name, targs, tcnt, out_name, line)) { return false; }
    if (find_enum_def(ctx->prog, out_name) != NULL) { return true; }
    if (ctx->mono_count >= RAIN_TABLE_HARD_MAX) {
        diag_add(ctx->dl, "R303", line, 1u,
                 "generic instantiation limit exceeded (possible recursive generic)",
                 "limit recursive generic nesting");
        return false;
    }
    TypeSubst sub;
    memset(&sub, 0, sizeof(sub));
    sub.count = tcnt;
    for (uint32_t i = 0u; i < tcnt; i++) {
        strcpy(sub.param[i], ge->type_params[i]);
        sub.actual[i] = targs[i];
    }
    EnumDef ed = *ge;
    strcpy(ed.name, out_name);
    strcpy(ed.gen_base, ge->name);
    ed.type_param_count = 0u;
    ed.gen_arg_count = tcnt;
    for (uint32_t i = 0u; i < tcnt; i++) {
        ed.gen_args[i] = clone_type_subst(ctx, targs[i], NULL, line, 0u);
    }
    if (ge->variant_count > 0u) {
        ed.variants = (VariantDef *)arena_alloc(ctx->arena,
                                                sizeof(VariantDef) * (size_t)ge->variant_count);
        for (uint32_t v = 0u; v < ge->variant_count; v++) {
            ed.variants[v] = ge->variants[v];
            for (uint32_t f = 0u; f < ge->variants[v].field_count; f++) {
                ed.variants[v].fields[f] = clone_type_subst(ctx, ge->variants[v].fields[f],
                                                            &sub, line, 0u);
            }
        }
    }
    if (!prog_push_enum(ctx->arena, ctx->prog, ed)) {
        diag_add(ctx->dl, "R003", line, 1u, "too many enums during generic instantiation",
                 "split module");
        return false;
    }
    ctx->mono_count += 1u;
    ctx->changed = true;
    if (ed.derive_count > 0u) {
        for (uint32_t v = 0u; v < ed.variant_count; v++) {
            for (uint32_t f = 0u; f < ed.variants[v].field_count; f++) {
                rewrite_type(ctx, ed.variants[v].fields[f], ed.variants[v].line, depth + 1u);
            }
        }
        synthesize_derived_for_enum(ctx->arena, ctx->prog, &ed, false, ctx->dl);
    }
    return true;
}

static bool instantiate_fn(MonoCtx *ctx, const FnDef *gf, TypeRef *const *targs,
                           uint32_t tcnt, char out_name[RAIN_IDENT_LEN_MAX], uint32_t line) {
    assert(ctx != NULL);
    assert(gf != NULL);
    if (tcnt != gf->type_param_count) { return false; }
    if (!check_type_param_bounds(ctx->prog, gf->type_params, gf->type_bounds,
                                 gf->type_bound_count, tcnt, targs, line, ctx->dl)) {
        return false;
    }
    if (!mono_mangle_name(ctx, gf->name, targs, tcnt, out_name, line)) { return false; }
    if (find_fn_def(ctx->prog, gf->origin_module, out_name) != NULL) { return true; }
    if (ctx->mono_count >= RAIN_TABLE_HARD_MAX) {
        diag_add(ctx->dl, "R303", line, 1u,
                 "generic instantiation limit exceeded (possible polymorphic recursion)",
                 "limit recursive generic function instantiations");
        return false;
    }
    TypeSubst sub;
    memset(&sub, 0, sizeof(sub));
    sub.count = tcnt;
    for (uint32_t i = 0u; i < tcnt; i++) {
        strcpy(sub.param[i], gf->type_params[i]);
        sub.actual[i] = targs[i];
    }
    FnDef fn = *gf;
    strcpy(fn.name, out_name);
    strcpy(fn.gen_base, gf->name);
    fn.is_pub = false;
    fn.is_extern = false;
    fn.type_param_count = 0u;
    fn.generic_param_count = gf->region_param_count;
    for (uint32_t i = 0u; i < fn.generic_param_count; i++) { fn.generic_is_type[i] = false; }
    if (gf->param_count > 0u) {
        fn.params = (ParamDef *)arena_alloc(ctx->arena, sizeof(ParamDef) * (size_t)gf->param_count);
        for (uint32_t i = 0u; i < gf->param_count; i++) {
            fn.params[i] = gf->params[i];
            fn.params[i].type_ref = clone_type_subst(ctx, gf->params[i].type_ref, &sub, line, 0u);
        }
    }
    fn.ret_type = clone_type_subst(ctx, gf->ret_type, &sub, line, 0u);
    fn.body = clone_block_subst(ctx, gf->body, gf->body_count, &sub, 0u);
    if (!prog_push_fn(ctx->arena, ctx->prog, fn)) {
        diag_add(ctx->dl, "R003", line, 1u, "too many functions during generic instantiation",
                 "split module");
        return false;
    }
    ctx->mono_count += 1u;
    ctx->changed = true;
    return true;
}

static void rewrite_type(MonoCtx *ctx, TypeRef *ty, uint32_t line, uint32_t depth) {
    assert(ctx != NULL);
    if (ty == NULL) { return; }
    if (depth >= RAIN_AST_DEPTH_MAX) { report_mono_depth(ctx, line); return; }
    if (ty->fn_sig != NULL) {
        for (uint32_t i = 0u; i < ty->fn_sig->param_count; i++) {
            rewrite_type(ctx, ty->fn_sig->param_types[i], line, depth + 1u);
        }
        rewrite_type(ctx, ty->fn_sig->ret_type, line, depth + 1u);
        check_callback_return(ty->fn_sig->ret_type, ctx->dl, line, 1u);
        return;
    }
    uint32_t ac = type_arg_count(ty);
    for (uint32_t i = 0u; i < ac; i++) {
        rewrite_type(ctx, type_arg_at(ty, i), line, depth + 1u);
    }
    const StructDef *gs = find_gen_struct(ctx, ty->name);
    if (gs != NULL) {
        if (ac != gs->generic_param_count) {
            diag_add(ctx->dl, "R303", line, 1u,
                     "wrong number of generic/region arguments for struct",
                     "supply exact type and region arguments matching declaration");
            return;
        }
        TypeRef *targs[RAIN_TYPE_PARAM_MAX];
        TypeRef *rargs[RAIN_REGION_PARAM_MAX];
        uint32_t tc = 0u;
        uint32_t rc = 0u;
        for (uint32_t i = 0u; i < ac; i++) {
            if (gs->generic_is_type[i]) { targs[tc++] = type_arg_at(ty, i); }
            else { rargs[rc++] = type_arg_at(ty, i); }
        }
        char mname[RAIN_IDENT_LEN_MAX];
        if (!instantiate_struct(ctx, gs, targs, tc, mname, line, depth)) { return; }
        strcpy(ty->name, mname);
        ty->arg0 = NULL;
        ty->arg1 = NULL;
        ty->extra_arg_count = 0u;
        for (uint32_t i = 0u; i < rc; i++) { type_set_arg(ty, i, rargs[i]); }
        return;
    }
    const EnumDef *ge = find_gen_enum(ctx, ty->name);
    if (ge != NULL) {
        if (ac != ge->type_param_count) {
            diag_add(ctx->dl, "R303", line, 1u, "wrong number of generic type arguments for enum",
                     "supply all enum type arguments like Option(Int)");
            return;
        }
        TypeRef *targs[RAIN_TYPE_PARAM_MAX];
        for (uint32_t i = 0u; i < ge->type_param_count; i++) { targs[i] = type_arg_at(ty, i); }
        char mname[RAIN_IDENT_LEN_MAX];
        if (!instantiate_enum(ctx, ge, targs, ge->type_param_count, mname, line, depth)) { return; }
        strcpy(ty->name, mname);
        ty->arg0 = NULL;
        ty->arg1 = NULL;
        ty->extra_arg_count = 0u;
    }
}

static bool unify_type(const MonoCtx *ctx, const TypeRef *pat, TypeRef *conc,
                       const char params[][RAIN_IDENT_LEN_MAX], uint32_t pcnt,
                       TypeRef *bound[RAIN_TYPE_PARAM_MAX], uint32_t depth) {
    assert(ctx != NULL);
    assert(bound != NULL);
    if (pat == NULL || conc == NULL || depth >= 32u) { return true; }
    if (pat->arg0 == NULL) {
        for (uint32_t i = 0u; i < pcnt; i++) {
            if (strcmp(pat->name, params[i]) == 0) {
                if (bound[i] == NULL) { bound[i] = conc; }
                return true;
            }
        }
    }
    if (pat->fn_sig != NULL && conc->fn_sig != NULL) {
        uint32_t k = pat->fn_sig->param_count < conc->fn_sig->param_count
                         ? pat->fn_sig->param_count
                         : conc->fn_sig->param_count;
        for (uint32_t i = 0u; i < k; i++) {
            (void)unify_type(ctx, pat->fn_sig->param_types[i], conc->fn_sig->param_types[i],
                             params, pcnt, bound, depth + 1u);
        }
        (void)unify_type(ctx, pat->fn_sig->ret_type, conc->fn_sig->ret_type,
                         params, pcnt, bound, depth + 1u);
        return true;
    }
    if (strcmp(pat->name, conc->name) == 0) {
        uint32_t n = type_arg_count(pat);
        uint32_t m = type_arg_count(conc);
        uint32_t k = n < m ? n : m;
        for (uint32_t i = 0u; i < k; i++) {
            (void)unify_type(ctx, type_arg_at(pat, i), type_arg_at(conc, i),
                             params, pcnt, bound, depth + 1u);
        }
        return true;
    }
    const StructDef *sd = find_struct_def(ctx->prog, conc->name);
    if (sd != NULL && sd->gen_base[0] != '\0' && strcmp(pat->name, sd->gen_base) == 0) {
        const StructDef *gs = find_gen_struct(ctx, sd->gen_base);
        if (gs != NULL && type_arg_count(pat) == gs->generic_param_count) {
            uint32_t ti = 0u;
            for (uint32_t k = 0u; k < gs->generic_param_count; k++) {
                if (gs->generic_is_type[k] && ti < sd->gen_arg_count) {
                    (void)unify_type(ctx, type_arg_at(pat, k), sd->gen_args[ti++],
                                     params, pcnt, bound, depth + 1u);
                }
            }
        }
        return true;
    }
    const EnumDef *ed = find_enum_def(ctx->prog, conc->name);
    if (ed != NULL && ed->gen_base[0] != '\0' && strcmp(pat->name, ed->gen_base) == 0) {
        uint32_t k = type_arg_count(pat) < ed->gen_arg_count ? type_arg_count(pat)
                                                             : ed->gen_arg_count;
        for (uint32_t i = 0u; i < k; i++) {
            (void)unify_type(ctx, type_arg_at(pat, i), ed->gen_args[i],
                             params, pcnt, bound, depth + 1u);
        }
    }
    return true;
}

static TypeRef *rewrite_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv, TypeRef *exp_ty, uint32_t d);
static void rewrite_block(MonoCtx *ctx, Stmt **stmts, uint32_t count, MonoEnv *menv,
                          TypeRef *fn_ret, uint32_t depth);

static TypeRef *extract_call_type_arg_at(MonoCtx *ctx, const Expr *e, uint32_t idx) {
    assert(ctx != NULL);
    assert(e != NULL);
    if (e->u.call.arg_count <= idx || e->u.call.args[idx].expr == NULL) {
        return NULL;
    }
    Expr *a = e->u.call.args[idx].expr;
    TypeRef *coerced = coerce_type_arg_expr(ctx->arena, ctx->prog, a, 0u);
    if (coerced != NULL) {
        return clone_type_subst(ctx, coerced, NULL, e->line, 0u);
    }
    return NULL;
}

static TypeRef *extract_call_type_arg(MonoCtx *ctx, const Expr *e) {
    return extract_call_type_arg_at(ctx, e, 0u);
}

static TypeRef *infer_map_set_mono(MonoCtx *ctx, Expr *e, TypeRef *const *atys, TypeRef *t_int) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "map_new") == 0 && e->u.call.arg_count == 3u) {
        TypeRef *kt = extract_call_type_arg_at(ctx, e, 0u);
        TypeRef *vt = extract_call_type_arg_at(ctx, e, 1u);
        if (kt == NULL || vt == NULL) { return NULL; }
        return type_make(ctx->arena, "Result", type_make(ctx->arena, "Map", kt, vt), t_int);
    }
    if (strcmp(c, "set_new") == 0 && e->u.call.arg_count == 2u) {
        TypeRef *kt = extract_call_type_arg_at(ctx, e, 0u);
        if (kt == NULL) { return NULL; }
        return type_make(ctx->arena, "Result", type_make(ctx->arena, "Set", kt, NULL), t_int);
    }
    if ((strcmp(c, "map_get") == 0 || strcmp(c, "map_get_slice") == 0 ||
         strcmp(c, "map_remove") == 0) &&
        e->u.call.arg_count == 2u && atys[0] != NULL && atys[0]->arg1 != NULL) {
        return type_make(ctx->arena, "Result", atys[0]->arg1, t_int);
    }
    if (strcmp(c, "map_keys") == 0 && e->u.call.arg_count == 1u &&
        atys[0] != NULL && atys[0]->arg0 != NULL) {
        return type_make(ctx->arena, "Result",
                         type_make(ctx->arena, "List", atys[0]->arg0, NULL), t_int);
    }
    return NULL;
}

static TypeRef *infer_wire_builtin_mono(MonoCtx *ctx, Expr *e, TypeRef *const *atys,
                                        TypeRef *t_int) {
    assert(ctx != NULL);
    assert(e != NULL);
    const char *c = e->u.call.callee;
    if ((strcmp(c, "wire_view") == 0 || strcmp(c, "wire_view_checked") == 0 ||
         strcmp(c, "wire_decode") == 0) && e->u.call.arg_count == 2u) {
        TypeRef *wt = extract_call_type_arg(ctx, e);
        if (wt == NULL) { return NULL; }
        if (strcmp(c, "wire_decode") == 0) {
            return type_make(ctx->arena, "Result", wt, t_int);
        }
        TypeRef *r = (atys[1] != NULL && atys[1]->arg0 != NULL)
                         ? atys[1]->arg0 : type_make(ctx->arena, "static", NULL, NULL);
        TypeRef *wv = type_make(ctx->arena, "WireView", wt, r);
        return strcmp(c, "wire_view") == 0 ? wv : type_make(ctx->arena, "Result", wv, t_int);
    }
    return NULL;
}

static TypeRef *infer_clone_json_mono(MonoCtx *ctx, Expr *e, TypeRef *const *atys, TypeRef *t_int) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "__clone_free") == 0 && e->u.call.arg_count == 1u) {
        return atys[0] != NULL ? atys[0] : t_int;
    }
    if (strcmp(c, "__clone_try") == 0 && e->u.call.arg_count == 1u) {
        return atys[0] != NULL ? type_make(ctx->arena, "Result", atys[0], t_int) : t_int;
    }
    if (strcmp(c, "__json_to") == 0 && e->u.call.arg_count == 1u) {
        return type_make(ctx->arena, "Result", type_make(ctx->arena, "Bytes", NULL, NULL),
                         type_make(ctx->arena, "JsonError", NULL, NULL));
    }
    if (strcmp(c, "__json_to_buf") == 0 && e->u.call.arg_count == 2u) {
        return type_make(ctx->arena, "Result", type_make(ctx->arena, "Unit", NULL, NULL),
                         type_make(ctx->arena, "JsonError", NULL, NULL));
    }
    if (strcmp(c, "__json_from") == 0 && e->u.call.arg_count == 2u) {
        TypeRef *tt = extract_call_type_arg_at(ctx, e, 0u);
        rewrite_type(ctx, tt, e->line, 0u);
        if (tt != NULL) { e->u.call.args[0].expr->type_arg_ref = tt; }
        return tt != NULL ? type_make(ctx->arena, "Result", tt,
                                      type_make(ctx->arena, "JsonError", NULL, NULL)) : t_int;
    }
    return NULL;
}

static TypeRef *infer_extern_ffi_mono(MonoCtx *ctx, Expr *e) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "extern_ptr_null") == 0 && e->u.call.arg_count == 1u) {
        TypeRef *tt = extract_call_type_arg(ctx, e);
        return tt != NULL ? type_make(ctx->arena, "ExternPtr", tt, NULL) : NULL;
    }
    if (strcmp(c, "extern_fn_null") == 0 && e->u.call.arg_count == 1u) {
        return extract_call_type_arg(ctx, e);
    }
    if (strcmp(c, "extern_ptr_is_null") == 0 || strcmp(c, "extern_fn_is_null") == 0) {
        return type_make(ctx->arena, "Bool", NULL, NULL);
    }
    if (strcmp(c, "str_slice") == 0) {
        return type_make(ctx->arena, "Slice", type_make(ctx->arena, "static", NULL, NULL), NULL);
    }
    return NULL;
}

static TypeRef *infer_builtin_mono(MonoCtx *ctx, Expr *e, TypeRef *const *atys) {
    assert(ctx != NULL);
    assert(e != NULL);
    const char *c = e->u.call.callee;
    TypeRef *t_int = type_make(ctx->arena, "Int", NULL, NULL);
    TypeRef *ef = infer_extern_ffi_mono(ctx, e);
    if (ef != NULL) { return ef; }
    TypeRef *ms = infer_map_set_mono(ctx, e, atys, t_int);
    if (ms != NULL) { return ms; }
    TypeRef *wr = infer_wire_builtin_mono(ctx, e, atys, t_int);
    if (wr != NULL) { return wr; }
    TypeRef *cj = infer_clone_json_mono(ctx, e, atys, t_int);
    if (cj != NULL) { return cj; }
    const BuiltinSpec *spec = builtin_spec_find(c);
    if (spec != NULL) {
        TypeRef *rt = builtin_spec_result(ctx->arena, spec);
        if (rt != NULL) { return rt; }
    }
    if (strcmp(c, "bytes_slice") == 0 || strcmp(c, "buf_slice") == 0 ||
        strcmp(c, "array_slice") == 0 || strcmp(c, "map_get_view") == 0) {
        TypeRef *sl = type_make(ctx->arena, "Slice",
                                type_make(ctx->arena, "static", NULL, NULL), NULL);
        return type_make(ctx->arena, "Result", sl, t_int);
    }
    if (storage_width_by_name(c) != SW_NONE && e->u.call.arg_count == 1u) {
        return type_make(ctx->arena, c, NULL, NULL);
    }
    if (strcmp(c, "cast_checked") == 0 && e->u.call.arg_count == 2u) {
        TypeRef *tt = extract_call_type_arg(ctx, e);
        return tt != NULL ? type_make(ctx->arena, "Result", tt, t_int) : NULL;
    }
    if (strcmp(c, "truncate") == 0 && e->u.call.arg_count == 2u) {
        return extract_call_type_arg(ctx, e);
    }
    if (strcmp(c, "array_len") == 0) { return t_int; }
    if ((strcmp(c, "list_new") == 0 || strcmp(c, "arena_new") == 0 ||
         strcmp(c, "pool_new") == 0) && e->u.call.arg_count == 2u) {
        TypeRef *et = extract_call_type_arg(ctx, e);
        if (et == NULL) { return NULL; }
        const char *cn = strcmp(c, "list_new") == 0 ? "List"
                       : (strcmp(c, "arena_new") == 0 ? "Arena" : "Pool");
        return type_make(ctx->arena, "Result", type_make(ctx->arena, cn, et, NULL), t_int);
    }
    if ((strcmp(c, "list_get") == 0 || strcmp(c, "list_pop") == 0 ||
         strcmp(c, "arena_get") == 0 || strcmp(c, "pool_get") == 0) &&
        e->u.call.arg_count >= 1u && atys[0] != NULL && atys[0]->arg0 != NULL) {
        return type_make(ctx->arena, "Result", atys[0]->arg0, t_int);
    }
    if (strcmp(c, "freeze") == 0 && e->u.call.arg_count == 1u &&
        atys[0] != NULL && atys[0]->arg0 != NULL) {
        return type_make(ctx->arena, "FrozenArena", atys[0]->arg0, NULL);
    }
    if ((strcmp(c, "arena_push") == 0 || strcmp(c, "pool_push") == 0) &&
        e->u.call.arg_count == 2u && atys[0] != NULL && atys[0]->arg0 != NULL) {
        const char *hn = strcmp(c, "arena_push") == 0 ? "Handle" : "PoolHandle";
        TypeRef *r = type_make(ctx->arena, "static", NULL, NULL);
        return type_make(ctx->arena, "Result", type_make(ctx->arena, hn, atys[0]->arg0, r), t_int);
    }
    if (strcmp(c, "cown_read") == 0 && e->u.call.arg_count == 1u && atys[0] != NULL) {
        return atys[0]->arg0;
    }
    if ((strcmp(c, "unwrap_or") == 0 || strcmp(c, "unwrap_err_or") == 0) &&
        e->u.call.arg_count == 2u && atys[0] != NULL) {
        return strcmp(c, "unwrap_or") == 0 ? atys[0]->arg0 : atys[0]->arg1;
    }
    return t_int;
}

static bool bind_explicit_struct_targs(MonoCtx *ctx, const StructDef *gs,
                                       TypeRef *const *args, uint32_t ac,
                                       TypeRef *bound[RAIN_TYPE_PARAM_MAX], uint32_t line) {
    assert(ctx != NULL);
    assert(gs != NULL);
    if (ac == 0u) { return true; }
    if (ac == gs->type_param_count) {
        for (uint32_t i = 0u; i < ac; i++) { bound[i] = args[i]; }
        return true;
    }
    if (ac == gs->generic_param_count) {
        uint32_t ti = 0u;
        for (uint32_t i = 0u; i < ac; i++) {
            if (gs->generic_is_type[i]) { bound[ti++] = args[i]; }
        }
        return true;
    }
    diag_add(ctx->dl, "R303", line, 1u, "wrong number of type arguments on struct",
             "match struct generic parameter count");
    return false;
}

static TypeRef *subst_expected_hint(MonoCtx *ctx, const TypeRef *pat,
                                    const char params[][RAIN_IDENT_LEN_MAX], uint32_t pcnt,
                                    TypeRef *const *bound, uint32_t line) {
    assert(ctx != NULL);
    if (pat == NULL) { return NULL; }
    TypeSubst sub;
    memset(&sub, 0, sizeof(sub));
    for (uint32_t i = 0u; i < pcnt; i++) {
        if (bound[i] != NULL) {
            strcpy(sub.param[sub.count], params[i]);
            sub.actual[sub.count] = bound[i];
            sub.count += 1u;
        }
    }
    if (sub.count != pcnt) { return NULL; }
    TypeRef *ht = clone_type_subst(ctx, pat, &sub, line, 0u);
    rewrite_type(ctx, ht, line, 0u);
    return ht;
}

static TypeRef *rewrite_concrete_slit(MonoCtx *ctx, Expr *e, MonoEnv *menv, uint32_t d) {
    assert(ctx != NULL);
    assert(e != NULL);
    if (e->u.slit.type_arg_count > 0u) {
        diag_add(ctx->dl, "R303", e->line, e->col,
                 "type arguments are not allowed on non-generic struct",
                 "remove (...) type arguments before '{'");
    }
    const StructDef *sd = find_struct_def(ctx->prog, e->u.slit.struct_name);
    for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
        TypeRef *ft = NULL;
        for (uint32_t k = 0u; sd != NULL && k < sd->field_count; k++) {
            if (strcmp(sd->fields[k].name, e->u.slit.inits[i].name) == 0) {
                ft = sd->fields[k].type_ref;
                break;
            }
        }
        (void)rewrite_expr(ctx, e->u.slit.inits[i].value, menv, ft, d + 1u);
    }
    return type_make(ctx->arena, e->u.slit.struct_name, NULL, NULL);
}

static TypeRef *rewrite_struct_lit(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                   TypeRef *exp_ty, uint32_t d) {
    assert(ctx != NULL);
    assert(e != NULL);
    for (uint32_t i = 0u; i < e->u.slit.type_arg_count; i++) {
        rewrite_type(ctx, e->u.slit.type_args[i], e->line, 0u);
    }
    const StructDef *gs = find_gen_struct(ctx, e->u.slit.struct_name);
    if (gs == NULL) {
        return rewrite_concrete_slit(ctx, e, menv, d);
    }
    TypeRef *bound[RAIN_TYPE_PARAM_MAX];
    memset(bound, 0, sizeof(bound));
    if (!bind_explicit_struct_targs(ctx, gs, e->u.slit.type_args, e->u.slit.type_arg_count,
                                    bound, e->line)) {
        return NULL;
    }
    if (exp_ty != NULL) {
        const StructDef *esd = find_struct_def(ctx->prog, exp_ty->name);
        if (esd != NULL && strcmp(esd->gen_base, gs->name) == 0) {
            for (uint32_t i = 0u; i < gs->type_param_count && i < esd->gen_arg_count; i++) {
                if (bound[i] == NULL) { bound[i] = esd->gen_args[i]; }
            }
        }
    }
    for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
        const TypeRef *fpat = NULL;
        for (uint32_t k = 0u; k < gs->field_count; k++) {
            if (strcmp(gs->fields[k].name, e->u.slit.inits[i].name) == 0) {
                fpat = gs->fields[k].type_ref;
                break;
            }
        }
        TypeRef *fhint = subst_expected_hint(ctx, fpat, gs->type_params, gs->type_param_count,
                                             bound, e->line);
        TypeRef *vt = rewrite_expr(ctx, e->u.slit.inits[i].value, menv, fhint, d + 1u);
        (void)unify_type(ctx, fpat, vt, gs->type_params, gs->type_param_count, bound, 0u);
    }
    for (uint32_t i = 0u; i < gs->type_param_count; i++) {
        if (bound[i] == NULL) {
            diag_add(ctx->dl, "R303", e->line, e->col,
                     "cannot infer generic type argument for struct literal",
                     "annotate with StructName(T) { ... } or let x: StructName(T) = ...");
            return NULL;
        }
    }
    char mname[RAIN_IDENT_LEN_MAX];
    if (!instantiate_struct(ctx, gs, bound, gs->type_param_count, mname, e->line, 0u)) {
        return NULL;
    }
    strcpy(e->u.slit.struct_name, mname);
    e->u.slit.type_arg_count = 0u;
    TypeRef *res = type_make(ctx->arena, mname, NULL, NULL);
    for (uint32_t r = 0u; r < gs->region_param_count; r++) {
        type_set_arg(res, r, type_make(ctx->arena, "static", NULL, NULL));
    }
    return res;
}

static TypeRef *rewrite_enum_lit(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                 TypeRef *exp_ty, uint32_t d) {
    assert(ctx != NULL);
    assert(e != NULL);
    for (uint32_t i = 0u; i < e->u.elit.type_arg_count; i++) {
        rewrite_type(ctx, e->u.elit.type_args[i], e->line, 0u);
    }
    const EnumDef *ge = find_gen_enum(ctx, e->u.elit.enum_name);
    if (ge == NULL) {
        if (e->u.elit.type_arg_count > 0u) {
            diag_add(ctx->dl, "R303", e->line, e->col,
                     "type arguments are not allowed on non-generic enum",
                     "remove (...) type arguments before '.Variant'");
        }
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            (void)rewrite_expr(ctx, e->u.elit.args[i], menv, NULL, d + 1u);
        }
        return type_make(ctx->arena, e->u.elit.enum_name, NULL, NULL);
    }
    if (e->u.elit.type_arg_count > 0u && e->u.elit.type_arg_count != ge->type_param_count) {
        diag_add(ctx->dl, "R303", e->line, e->col, "wrong number of type arguments on enum variant",
                 "match enum [T, ...] type parameter count");
        return NULL;
    }
    TypeRef *bound[RAIN_TYPE_PARAM_MAX];
    memset(bound, 0, sizeof(bound));
    if (e->u.elit.type_arg_count == ge->type_param_count) {
        for (uint32_t i = 0u; i < ge->type_param_count; i++) { bound[i] = e->u.elit.type_args[i]; }
    }
    if (exp_ty != NULL) {
        const EnumDef *eed = find_enum_def(ctx->prog, exp_ty->name);
        if (eed != NULL && strcmp(eed->gen_base, ge->name) == 0) {
            for (uint32_t i = 0u; i < ge->type_param_count && i < eed->gen_arg_count; i++) {
                if (bound[i] == NULL) { bound[i] = eed->gen_args[i]; }
            }
        }
    }
    const VariantDef *vd = NULL;
    for (uint32_t v = 0u; v < ge->variant_count; v++) {
        if (strcmp(ge->variants[v].name, e->u.elit.variant_name) == 0) {
            vd = &ge->variants[v];
            break;
        }
    }
    for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
        const TypeRef *vpat = (vd != NULL && i < vd->field_count) ? vd->fields[i] : NULL;
        TypeRef *vhint = subst_expected_hint(ctx, vpat, ge->type_params, ge->type_param_count,
                                             bound, e->line);
        TypeRef *at = rewrite_expr(ctx, e->u.elit.args[i], menv, vhint, d + 1u);
        if (vpat != NULL) {
            (void)unify_type(ctx, vpat, at, ge->type_params, ge->type_param_count, bound, 0u);
        }
    }
    for (uint32_t i = 0u; i < ge->type_param_count; i++) {
        if (bound[i] == NULL) {
            diag_add(ctx->dl, "R303", e->line, e->col,
                     "cannot infer generic type argument for enum variant",
                     "annotate with Enum(T).Variant or let x: Enum(T) = ...");
            return NULL;
        }
    }
    char mname[RAIN_IDENT_LEN_MAX];
    if (!instantiate_enum(ctx, ge, bound, ge->type_param_count, mname, e->line, 0u)) {
        return NULL;
    }
    strcpy(e->u.elit.enum_name, mname);
    e->u.elit.type_arg_count = 0u;
    return type_make(ctx->arena, mname, NULL, NULL);
}

static TypeRef *closure_annotations(MonoCtx *ctx, const Expr *e, bool partial) {
    const ClosureData *cd = e->u.closure;
    TypeRef *ty = type_make(ctx->arena, "@fn", NULL, NULL);
    FnTypeSig *sig = (FnTypeSig *)arena_alloc(ctx->arena, sizeof(FnTypeSig));
    ty->fn_sig = sig;
    sig->param_count = cd->param_count;
    sig->effects = cd->eff_annot & EFF_PANIC;
    for (uint32_t i = 0u; i < cd->param_count; i++) {
        TypeRef *pt = cd->params[i].type_ref;
        if (pt == NULL && !partial) { return NULL; }
        rewrite_type(ctx, pt, cd->params[i].line, 0u);
        sig->param_types[i] = pt;
        sig->param_modes[i] = cd->params[i].mode;
    }
    sig->ret_type = cd->ret_annot;
    rewrite_type(ctx, sig->ret_type, e->line, 0u);
    if (sig->ret_type == NULL && !partial) {
        sig->ret_type = type_make(ctx->arena, "Unit", NULL, NULL);
    }
    return ty;
}

static TypeRef *rewrite_gen_call(MonoCtx *ctx, Expr *e, const FnDef *gf, MonoEnv *menv,
                                 TypeRef *atys[RAIN_ARG_COUNT_MAX], TypeRef *exp_ty, uint32_t d) {
    TypeRef *bound[RAIN_TYPE_PARAM_MAX];
    memset(bound, 0, sizeof(bound));
    for (uint32_t pass = 0u; pass < 2u; pass++) {
        if (pass == 1u && exp_ty != NULL) {
            (void)unify_type(ctx, gf->ret_type, exp_ty, gf->type_params,
                             gf->type_param_count, bound, 0u);
        }
        for (uint32_t i = 0u; i < gf->param_count && i < e->u.call.arg_count; i++) {
            if ((e->u.call.args[i].expr->kind == EX_CLOSURE) != (pass == 1u)) { continue; }
            (void)unify_type(ctx, gf->params[i].type_ref, atys[i], gf->type_params,
                             gf->type_param_count, bound, 0u);
        }
    }
    for (uint32_t i = 0u; i < gf->type_param_count; i++) {
        if (bound[i] == NULL) {
            diag_add(ctx->dl, "R303", e->line, e->col,
                     "cannot infer generic type argument for function call",
                     "add an explicit type annotation on let/var or pass typed arguments");
            return NULL;
        }
    }
    char mname[RAIN_IDENT_LEN_MAX];
    if (!instantiate_fn(ctx, gf, bound, gf->type_param_count, mname, e->line)) { return NULL; }
    strcpy(e->u.call.callee, mname);
    const FnDef *mf = find_fn_def(ctx->prog, gf->origin_module, mname);
    if (mf == NULL) { return NULL; }
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        if (e->u.call.args[i].expr->kind == EX_CLOSURE) {
            TypeRef *pt = i < mf->param_count ? mf->params[i].type_ref : NULL;
            (void)rewrite_expr(ctx, e->u.call.args[i].expr, menv, pt, d + 1u);
        }
    }
    TypeRef *rt = clone_type_subst(ctx, mf->ret_type, NULL, e->line, 0u);
    rewrite_type(ctx, rt, e->line, 0u);
    return rt;
}

static TypeRef *rewrite_map_err_call(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                     TypeRef *exp_ty, uint32_t d) {
    TypeRef *rt = rewrite_expr(ctx, e->u.call.args[0].expr, menv, NULL, d + 1u);
    TypeRef *fhint = NULL;
    if (rt != NULL && strcmp(rt->name, "Result") == 0 && rt->arg1 != NULL) {
        fhint = type_make(ctx->arena, "@fn", NULL, NULL);
        FnTypeSig *fs = (FnTypeSig *)arena_alloc(ctx->arena, sizeof(FnTypeSig));
        memset(fs, 0, sizeof(*fs));
        fs->param_count = 1u;
        fs->param_modes[0] = MODE_TAKE;
        fs->param_types[0] = rt->arg1;
        fs->ret_type = (exp_ty != NULL && strcmp(exp_ty->name, "Result") == 0)
                           ? exp_ty->arg1 : NULL;
        fhint->fn_sig = fs;
    }
    TypeRef *ft = rewrite_expr(ctx, e->u.call.args[1].expr, menv, fhint, d + 1u);
    if (rt != NULL && strcmp(rt->name, "Result") == 0 && rt->arg0 != NULL &&
        type_is_fn(ft) && ft->fn_sig->ret_type != NULL) {
        return type_make(ctx->arena, "Result", rt->arg0, ft->fn_sig->ret_type);
    }
    return exp_ty;
}

static TypeRef *rewrite_map_access_call(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                        TypeRef *exp_ty, uint32_t d) {
    bool is_mod = strcmp(e->u.call.callee, "map_modify") == 0;
    TypeRef *mt = rewrite_expr(ctx, e->u.call.args[0].expr, menv, NULL, d + 1u);
    TypeRef *khint = (mt != NULL && strcmp(mt->name, "Map") == 0) ? mt->arg0 : NULL;
    (void)rewrite_expr(ctx, e->u.call.args[1].expr, menv, khint, d + 1u);
    TypeRef *fhint = NULL;
    if (mt != NULL && strcmp(mt->name, "Map") == 0 && mt->arg1 != NULL) {
        fhint = type_make(ctx->arena, "@fn", NULL, NULL);
        FnTypeSig *fs = (FnTypeSig *)arena_alloc(ctx->arena, sizeof(FnTypeSig));
        memset(fs, 0, sizeof(*fs));
        fs->param_count = 1u;
        fs->param_modes[0] = is_mod ? MODE_INOUT : MODE_READ;
        fs->param_types[0] = mt->arg1;
        fs->ret_type = (exp_ty != NULL && strcmp(exp_ty->name, "Result") == 0)
                           ? exp_ty->arg0 : NULL;
        fhint->fn_sig = fs;
    }
    TypeRef *ft = rewrite_expr(ctx, e->u.call.args[2].expr, menv, fhint, d + 1u);
    if (type_is_fn(ft) && ft->fn_sig->ret_type != NULL) {
        return type_make(ctx->arena, "Result", ft->fn_sig->ret_type,
                         type_make(ctx->arena, "Int", NULL, NULL));
    }
    return exp_ty;
}

static TypeRef *rewrite_clone_call(MonoCtx *ctx, Expr *e, MonoEnv *menv, uint32_t d) {
    const char *name = e->u.call.callee;
    if (strcmp(name, "clone") != 0 && strcmp(name, "try_clone") != 0) {
        diag_add(ctx->dl, "R315", e->line, e->col,
                 "trait 'Clone' only provides 'clone' and 'try_clone'",
                 "call Clone.clone(read x) or Clone.try_clone(read x)");
        return NULL;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ctx->dl, "R309", e->line, e->col, "Clone method expects 1 argument",
                 "pass 1 read argument");
        return NULL;
    }
    TypeRef *at = rewrite_expr(ctx, e->u.call.args[0].expr, menv, NULL, d + 1u);
    if (at == NULL) { return NULL; }
    if (!type_implements_trait(ctx->prog, "Clone", at)) {
        char msg[200];
        snprintf(msg, sizeof(msg), "type '%s' does not implement trait 'Clone'", at->name);
        diag_add(ctx->dl, "R315", e->line, e->col, msg,
                 "add derive(Clone) on struct/enum; Linear types cannot be cloned");
        return NULL;
    }
    if (strcmp(name, "clone") == 0 && strncmp(at->name, "__rain_gen_", 11u) == 0) {
        diag_add(ctx->dl, "R315", e->line, e->col,
                 "Clone.clone return type depends on Free vs Owned; use Clone.try_clone",
                 "call Clone.try_clone(read x) -> Result(T, Int) in generic [T: Clone] fns");
        return NULL;
    }
    bool is_free = strcmp(name, "clone") == 0 && type_is_free(ctx->prog, at, 0u);
    e->u.call.callee_mod[0] = '\0';
    strcpy(e->u.call.callee, is_free ? "__clone_free" : "__clone_try");
    ctx->changed = true;
    return is_free ? at : type_make(ctx->arena, "Result", at,
                                    type_make(ctx->arena, "Int", NULL, NULL));
}

static TypeRef *rewrite_json_trait_call(MonoCtx *ctx, Expr *e, MonoEnv *menv, uint32_t d) {
    const char *name = e->u.call.callee;
    if (find_enum_def(ctx->prog, "JsonError") == NULL) {
        diag_add(ctx->dl, "R315", e->line, e->col,
                 "Json.to_json and Json.from_json require 'import std.Json'",
                 "add 'import std.Json' at top of module");
        return NULL;
    }
    TypeRef *jerr = type_make(ctx->arena, "JsonError", NULL, NULL);
    if (strcmp(name, "to_json") == 0 || strcmp(name, "to_json_buf") == 0) {
        bool to_buf = strcmp(name, "to_json_buf") == 0;
        uint32_t want_n = to_buf ? 2u : 1u;
        if (e->u.call.arg_count != want_n) {
            diag_add(ctx->dl, "R309", e->line, e->col,
                     to_buf ? "Json.to_json_buf expects 2 arguments"
                            : "Json.to_json expects 1 argument",
                     to_buf ? "call Json.to_json_buf(read val, inout buf)"
                            : "call Json.to_json(read val)");
            return NULL;
        }
        TypeRef *at = rewrite_expr(ctx, e->u.call.args[0].expr, menv, NULL, d + 1u);
        if (at == NULL) { return NULL; }
        if (to_buf) { (void)rewrite_expr(ctx, e->u.call.args[1].expr, menv, NULL, d + 1u); }
        if (!type_implements_trait(ctx->prog, "Json", at)) {
            char msg[200];
            snprintf(msg, sizeof(msg), "type '%s' does not implement trait 'Json'", at->name);
            diag_add(ctx->dl, "R315", e->line, e->col, msg,
                     "add derive(Json) on struct/enum and ensure all fields implement Json");
            return NULL;
        }
        e->u.call.callee_mod[0] = '\0';
        strcpy(e->u.call.callee, to_buf ? "__json_to_buf" : "__json_to");
        ctx->changed = true;
        return type_make(ctx->arena, "Result",
                         type_make(ctx->arena, to_buf ? "Unit" : "Bytes", NULL, NULL), jerr);
    }
    if (e->u.call.arg_count != 2u) {
        diag_add(ctx->dl, "R309", e->line, e->col, "Json.from_json expects (Type, slice)",
                 "call Json.from_json(MyType, slice)");
        return NULL;
    }
    TypeRef *tt = extract_call_type_arg_at(ctx, e, 0u);
    if (tt == NULL) {
        diag_add(ctx->dl, "R303", e->line, e->col,
                 "first argument to Json.from_json must be a type",
                 "call Json.from_json(MyType, slice)");
        return NULL;
    }
    rewrite_type(ctx, tt, e->line, 0u);
    e->u.call.args[0].expr->type_arg_ref = tt;
    (void)rewrite_expr(ctx, e->u.call.args[1].expr, menv, NULL, d + 1u);
    if (!type_implements_trait(ctx->prog, "Json", tt)) {
        char msg[200];
        snprintf(msg, sizeof(msg), "type '%s' does not implement trait 'Json'", tt->name);
        diag_add(ctx->dl, "R315", e->line, e->col, msg,
                 "add derive(Json) on struct/enum and ensure all fields implement Json");
        return NULL;
    }
    e->u.call.callee_mod[0] = '\0';
    strcpy(e->u.call.callee, "__json_from");
    ctx->changed = true;
    return type_make(ctx->arena, "Result", tt, jerr);
}

static bool rewrite_clone_or_json_call(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                       uint32_t d, TypeRef **out_ret) {
    const char *mod = e->u.call.callee_mod;
    const char *name = e->u.call.callee;
    if (strcmp(mod, "Clone") == 0) {
        *out_ret = rewrite_clone_call(ctx, e, menv, d);
        return true;
    }
    if (strcmp(mod, "Json") == 0 &&
        (strcmp(name, "to_json") == 0 || strcmp(name, "to_json_buf") == 0 ||
         strcmp(name, "from_json") == 0)) {
        *out_ret = rewrite_json_trait_call(ctx, e, menv, d);
        return true;
    }
    return false;
}

static TypeRef *rewrite_call_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                  TypeRef *exp_ty, uint32_t d) {
    assert(ctx != NULL);
    assert(e != NULL);
    TypeRef *cj_ret = NULL;
    if (rewrite_clone_or_json_call(ctx, e, menv, d, &cj_ret)) {
        return cj_ret;
    }
    const char *mod = e->u.call.callee_mod;
    const char *name = e->u.call.callee;
    if (mod[0] == '\0' && strcmp(name, "map_err") == 0 && e->u.call.arg_count == 2u) {
        return rewrite_map_err_call(ctx, e, menv, exp_ty, d);
    }
    if (mod[0] == '\0' && (strcmp(name, "map_with") == 0 || strcmp(name, "map_modify") == 0) &&
        e->u.call.arg_count == 3u) {
        return rewrite_map_access_call(ctx, e, menv, exp_ty, d);
    }
    TypeRef *local = mod[0] == '\0' ? menv_find(menv, name) : NULL;
    if (type_is_fn(local)) {
        const FnTypeSig *sig = local->fn_sig;
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            TypeRef *pt = i < sig->param_count ? sig->param_types[i] : NULL;
            (void)rewrite_expr(ctx, e->u.call.args[i].expr, menv, pt, d + 1u);
        }
        return sig->ret_type;
    }
    if (mod[0] == '\0' && mono_in_foreign_gen(ctx)) {
        if (find_gen_fn(ctx, ctx->cur_origin, name) != NULL ||
            find_fn_def(ctx->prog, ctx->cur_origin, name) != NULL) {
            strcpy(e->u.call.callee_mod, ctx->cur_origin);
            mod = e->u.call.callee_mod;
        }
    }
    const FnDef *gf = find_gen_fn(ctx, mod, name);
    const FnDef *cf = gf == NULL ? find_fn_def(ctx->prog, mod, name) : NULL;
    const TraitDef *td = (mod[0] != '\0' && gf == NULL && cf == NULL)
                             ? find_trait_def(ctx->prog, mod) : NULL;
    if (td != NULL && (program_has_import(ctx->prog, mod) || mono_in_foreign_gen(ctx))) {
        bool has_m = false;
        for (uint32_t m = 0u; m < td->method_count; m++) {
            if (strcmp(td->methods[m].name, name) == 0) { has_m = true; break; }
        }
        if (!has_m) { td = NULL; }
    }
    TypeRef *atys[RAIN_ARG_COUNT_MAX] = {0};
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        Expr *arg = e->u.call.args[i].expr;
        if ((gf != NULL || td != NULL) && arg->kind == EX_CLOSURE) {
            TypeRef *formal = gf != NULL && i < gf->param_count ? gf->params[i].type_ref : NULL;
            atys[i] = closure_annotations(ctx, arg, td != NULL || type_is_fn(formal));
        } else {
            TypeRef *pt = cf != NULL && i < cf->param_count ? cf->params[i].type_ref : NULL;
            atys[i] = rewrite_expr(ctx, arg, menv, pt, d + 1u);
        }
    }
    if (td != NULL) {
        TypeRef *tret = NULL;
        if (resolve_trait_call(ctx->arena, ctx->prog, td, e, atys, exp_ty, ctx->dl, &tret)) {
            rewrite_type(ctx, tret, e->line, 0u);
            ctx->changed = true;
            return tret;
        }
        return NULL;
    }
    if (gf != NULL) { return rewrite_gen_call(ctx, e, gf, menv, atys, exp_ty, d); }
    if (cf != NULL) { return cf->ret_type; }
    return infer_builtin_mono(ctx, e, atys);
}

static void rewrite_closer(MonoCtx *ctx, char mod[RAIN_IDENT_LEN_MAX],
                           char fn[RAIN_IDENT_LEN_MAX], TypeRef *arg_ty,
                           uint32_t line, uint32_t col) {
    assert(ctx != NULL);
    assert(mod != NULL);
    assert(fn != NULL);
    if (mod[0] == '\0' && mono_in_foreign_gen(ctx)) {
        if (find_gen_fn(ctx, ctx->cur_origin, fn) != NULL ||
            find_fn_def(ctx->prog, ctx->cur_origin, fn) != NULL) {
            strcpy(mod, ctx->cur_origin);
        }
    }
    const FnDef *gf = find_gen_fn(ctx, mod, fn);
    if (gf == NULL) {
        if (mod[0] != '\0' && arg_ty != NULL) {
            const TraitDef *td = find_trait_def(ctx->prog, mod);
            if (td != NULL) {
                const FnDef *im = find_lowered_impl_fn(ctx->prog, td->name, arg_ty, fn);
                if (im != NULL) {
                    strcpy(mod, im->origin_module);
                    strcpy(fn, im->name);
                    ctx->changed = true;
                }
            }
        }
        return;
    }
    TypeRef *bound[RAIN_TYPE_PARAM_MAX];
    memset(bound, 0, sizeof(bound));
    if (gf->param_count == 1u && arg_ty != NULL) {
        (void)unify_type(ctx, gf->params[0].type_ref, arg_ty, gf->type_params,
                         gf->type_param_count, bound, 0u);
    }
    for (uint32_t i = 0u; i < gf->type_param_count; i++) {
        if (bound[i] == NULL) {
            diag_add(ctx->dl, "R303", line, col,
                     "cannot infer generic type argument for resource closer",
                     "ensure closed resource has a concrete type");
            return;
        }
    }
    char mname[RAIN_IDENT_LEN_MAX];
    if (instantiate_fn(ctx, gf, bound, gf->type_param_count, mname, line)) {
        strcpy(fn, mname);
    }
}

static TypeRef *mono_field_value_type(MonoCtx *ctx, TypeRef *ft) {
    (void)ctx;
    return ft;
}

static TypeRef *mono_fn_def_type(MonoCtx *ctx, const FnDef *fn);
static TypeRef *rewrite_field_or_idx(MonoCtx *ctx, Expr *e, MonoEnv *menv, uint32_t d) {
    assert(ctx != NULL);
    assert(e != NULL);
    if (e->kind == EX_FIELD) {
        if (e->u.field.base->kind == EX_TYPE_ARG &&
            (program_has_import(ctx->prog, e->u.field.base->u.type_arg_name) ||
             mono_in_foreign_gen(ctx))) {
            const FnDef *mf = find_fn_def(ctx->prog, e->u.field.base->u.type_arg_name,
                                          e->u.field.field_name);
            if (mf != NULL) { return mono_fn_def_type(ctx, mf); }
        }
        TypeRef *bt = rewrite_expr(ctx, e->u.field.base, menv, NULL, d + 1u);
        if (bt == NULL) { return NULL; }
        if (strcmp(bt->name, "UdpPacket") == 0 &&
            (strcmp(e->u.field.field_name, "port") == 0 ||
             strcmp(e->u.field.field_name, "len") == 0)) {
            return type_make(ctx->arena, "Int", NULL, NULL);
        }
        if (strcmp(bt->name, "FileStat") == 0) {
            return file_stat_field_type(e->u.field.field_name);
        }
        bool is_wv = strcmp(bt->name, "WireView") == 0 && bt->arg0 != NULL;
        const StructDef *sd = find_struct_def(ctx->prog, is_wv ? bt->arg0->name : bt->name);
        if (sd == NULL) { return NULL; }
        for (uint32_t i = 0u; i < sd->field_count; i++) {
            if (strcmp(sd->fields[i].name, e->u.field.field_name) == 0) {
                TypeRef *ft = sd->fields[i].type_ref;
                if (is_wv && wire_field_storage_width(ft) == SW_NONE) {
                    return type_make(ctx->arena, "WireView", ft, bt->arg1);
                }
                return ft;
            }
        }
        return NULL;
    }
    if (e->kind == EX_INDEX) {
        TypeRef *bt = rewrite_expr(ctx, e->u.index_expr.base, menv, NULL, d + 1u);
        (void)rewrite_expr(ctx, e->u.index_expr.index, menv, NULL, d + 1u);
        if (bt != NULL && (is_array_type(bt) || strcmp(bt->name, "List") == 0 ||
                           strcmp(bt->name, "Arena") == 0 ||
                           strcmp(bt->name, "FrozenArena") == 0)) {
            return bt->arg0;
        }
        return type_make(ctx->arena, "Int", NULL, NULL);
    }
    TypeRef *bt = rewrite_expr(ctx, e->u.subslice.base, menv, NULL, d + 1u);
    (void)rewrite_expr(ctx, e->u.subslice.start, menv, NULL, d + 1u);
    (void)rewrite_expr(ctx, e->u.subslice.end, menv, NULL, d + 1u);
    TypeRef *reg = (bt != NULL && strcmp(bt->name, "Slice") == 0 && bt->arg0 != NULL)
                       ? bt->arg0 : type_make(ctx->arena, "@sub", NULL, NULL);
    return type_make(ctx->arena, "Slice", reg, NULL);
}

static void rewrite_block(MonoCtx *ctx, Stmt **stmts, uint32_t count, MonoEnv *menv,
                          TypeRef *fn_ret, uint32_t depth);

static TypeRef *rewrite_branch_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                    TypeRef *exp_ty, uint32_t d) {
    TypeRef *saved_y = ctx->yield_inferred;
    TypeRef *saved_ye = ctx->yield_exp;
    bool saved_iy = ctx->in_yield_expr;
    ctx->yield_inferred = NULL;
    ctx->yield_exp = exp_ty;
    ctx->in_yield_expr = true;
    uint32_t saved = menv->count;
    Stmt *bs = e->u.branch_stmt;
    if (bs != NULL) { rewrite_block(ctx, &bs, 1u, menv, ctx->cur_fn_ret, d + 1u); }
    menv->count = saved;
    TypeRef *res = exp_ty != NULL ? exp_ty : ctx->yield_inferred;
    ctx->yield_inferred = saved_y;
    ctx->yield_exp = saved_ye;
    ctx->in_yield_expr = saved_iy;
    return res;
}

static TypeRef *rewrite_when_or_iso(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                    TypeRef *exp_ty, uint32_t d) {
    assert(ctx != NULL);
    assert(e != NULL);
    TypeRef *saved_y = ctx->yield_inferred;
    bool saved_iy = ctx->in_yield_expr;
    ctx->yield_inferred = NULL;
    ctx->in_yield_expr = false;
    if (e->kind == EX_WHEN) {
        for (uint32_t i = 0u; i < e->u.when_ex.arm_count; i++) {
            uint32_t saved = menv->count;
            WhenArm *arm = &e->u.when_ex.arms[i];
            for (uint32_t k = 0u; k < arm->cown_count; k++) {
                TypeRef *ct = menv_find_upto(menv, saved, arm->cowns[k]);
                if (ct != NULL && strcmp(ct->name, "Cown") == 0 && ct->arg0 != NULL) {
                    menv_push(menv, arm->cowns[k], ct->arg0);
                }
            }
            rewrite_block(ctx, arm->body, arm->body_count, menv, exp_ty, d + 1u);
            menv->count = saved;
        }
        TypeRef *res = exp_ty != NULL ? exp_ty : ctx->yield_inferred;
        ctx->yield_inferred = saved_y;
        ctx->in_yield_expr = saved_iy;
        return res;
    }
    uint32_t saved = menv->count;
    TypeRef *inner_exp = (exp_ty != NULL && strcmp(exp_ty->name, "Result") == 0)
                             ? exp_ty->arg0 : NULL;
    rewrite_block(ctx, e->u.isolate_ex.body, e->u.isolate_ex.body_count, menv, inner_exp, d + 1u);
    menv->count = saved;
    TypeRef *yt = inner_exp != NULL ? inner_exp : ctx->yield_inferred;
    ctx->yield_inferred = saved_y;
    ctx->in_yield_expr = saved_iy;
    if (exp_ty != NULL) { return exp_ty; }
    if (yt != NULL) {
        return type_make(ctx->arena, "Result", yt, type_make(ctx->arena, "Int", NULL, NULL));
    }
    return NULL;
}

static TypeRef *mono_fn_def_type(MonoCtx *ctx, const FnDef *fn) {
    assert(ctx != NULL);
    assert(fn != NULL);
    if (fn->param_count > RAIN_FN_TYPE_PARAM_MAX) { return NULL; }
    TypeRef *ty = type_make(ctx->arena, "@fn", NULL, NULL);
    FnTypeSig *sig = (FnTypeSig *)arena_alloc(ctx->arena, sizeof(FnTypeSig));
    sig->param_count = fn->param_count;
    for (uint32_t i = 0u; i < fn->param_count; i++) {
        sig->param_modes[i] = fn->params[i].mode;
        sig->param_types[i] = fn->params[i].type_ref;
    }
    sig->ret_type = fn->ret_type;
    sig->effects = fn->effects;
    sig->uses_cown_sync = fn->uses_cown_sync || fn->param_sync_mask != 0u;
    ty->fn_sig = sig;
    return ty;
}

static TypeRef *rewrite_closure_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                     TypeRef *exp_ty, uint32_t d) {
    assert(ctx != NULL);
    assert(e != NULL);
    assert(e->u.closure != NULL);
    ClosureData *cd = e->u.closure;
    const FnTypeSig *esig = (exp_ty != NULL) ? exp_ty->fn_sig : NULL;
    uint32_t saved = menv->count;
    TypeRef *ty = type_make(ctx->arena, "@fn", NULL, NULL);
    FnTypeSig *sig = (FnTypeSig *)arena_alloc(ctx->arena, sizeof(FnTypeSig));
    sig->param_count = cd->param_count;
    for (uint32_t i = 0u; i < cd->param_count; i++) {
        if (cd->params[i].type_ref != NULL) {
            rewrite_type(ctx, cd->params[i].type_ref, cd->params[i].line, 0u);
        }
        TypeRef *pt = cd->params[i].type_ref;
        if (pt == NULL && esig != NULL && i < esig->param_count) {
            pt = esig->param_types[i];
        }
        sig->param_modes[i] = cd->param_has_type[i]
                                  ? cd->params[i].mode
                                  : (esig != NULL && i < esig->param_count
                                         ? esig->param_modes[i]
                                         : MODE_TAKE);
        sig->param_types[i] = pt;
        if (pt != NULL) { menv_push(menv, cd->params[i].name, pt); }
    }
    if (cd->ret_annot != NULL) { rewrite_type(ctx, cd->ret_annot, e->line, 0u); }
    TypeRef *rt = cd->ret_annot != NULL ? cd->ret_annot
                                        : (esig != NULL ? esig->ret_type : NULL);
    bool open_ret = (cd->ret_annot == NULL && esig != NULL && esig->ret_type == NULL);
    check_callback_return(rt, ctx->dl, e->line, e->col);
    sig->ret_type = rt != NULL ? rt : type_make(ctx->arena, "Unit", NULL, NULL);
    sig->effects = cd->eff_annot | (esig != NULL ? esig->effects : 0u);
    sig->uses_cown_sync = esig != NULL ? esig->uses_cown_sync : false;
    ty->fn_sig = sig;
    TypeRef *saved_ri = ctx->ret_inferred;
    TypeRef *saved_fr = ctx->cur_fn_ret;
    ctx->ret_inferred = NULL;
    ctx->cur_fn_ret = rt;
    rewrite_block(ctx, cd->body, cd->body_count, menv, rt, d + 1u);
    ctx->cur_fn_ret = saved_fr;
    if (open_ret && ctx->ret_inferred != NULL) {
        sig->ret_type = ctx->ret_inferred;
        check_callback_return(sig->ret_type, ctx->dl, e->line, e->col);
    }
    ctx->ret_inferred = saved_ri;
    menv->count = saved;
    return ty;
}

static TypeRef *rewrite_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv, TypeRef *exp_ty, uint32_t d);

static TypeRef *rewrite_array_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                   TypeRef *exp_ty, uint32_t d) {
    TypeRef *ehint = (exp_ty != NULL && is_array_type(exp_ty)) ? exp_ty->arg0 : NULL;
    if (e->kind == EX_ARRAY_LIT) {
        TypeRef *et = ehint;
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            TypeRef *it = rewrite_expr(ctx, e->u.array_lit.elems[i], menv, ehint, d + 1u);
            if (et == NULL && it != NULL) { et = it; ehint = it; }
        }
        if (et == NULL) { et = type_make(ctx->arena, "Int", NULL, NULL); }
        return type_make_array(ctx->arena, et, e->u.array_lit.count, true, "");
    }
    TypeRef *et = rewrite_expr(ctx, e->u.array_repeat.value, menv, ehint, d + 1u);
    (void)rewrite_expr(ctx, e->u.array_repeat.count_expr, menv, NULL, d + 1u);
    rain_i128 nval = 0;
    uint32_t alen = (eval_const_i128(ctx->prog, e->u.array_repeat.count_expr, &nval) &&
                     nval >= 1 && nval <= RAIN_ARRAY_LEN_MAX) ? (uint32_t)nval : 1u;
    if (et == NULL) { et = type_make(ctx->arena, "Int", NULL, NULL); }
    return type_make_array(ctx->arena, et, alen, true, "");
}

static TypeRef *rewrite_binary_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                    TypeRef *exp_ty, uint32_t d) {
    TokKind op = e->u.binary.op;
    bool is_cmp = (op == TK_EQEQ || op == TK_BANGEQ || op == TK_LT || op == TK_GT ||
                   op == TK_LE || op == TK_GE || op == TK_AND || op == TK_OR);
    TypeRef *sub_exp = is_cmp ? NULL : exp_ty;
    TypeRef *lt = rewrite_expr(ctx, e->u.binary.lhs, menv, sub_exp, d + 1u);
    TypeRef *rt = rewrite_expr(ctx, e->u.binary.rhs, menv, sub_exp != NULL ? sub_exp : lt, d + 1u);
    if (is_cmp) { return type_make(ctx->arena, "Bool", NULL, NULL); }
    if (lt != NULL && is_numeric_scalar_type(lt)) { return lt; }
    if (rt != NULL && is_numeric_scalar_type(rt)) { return rt; }
    return type_make(ctx->arena, "Int", NULL, NULL);
}

static TypeRef *rewrite_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv, TypeRef *exp_ty, uint32_t d);

static TypeRef *rewrite_ok_err_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                    TypeRef *exp_ty, uint32_t d) {
    TypeRef *sub_exp = (exp_ty != NULL && strcmp(exp_ty->name, "Result") == 0)
                           ? (e->kind == EX_OK ? exp_ty->arg0 : exp_ty->arg1) : NULL;
    TypeRef *wt = rewrite_expr(ctx, e->u.wrap.inner, menv, sub_exp, d + 1u);
    if (exp_ty != NULL) { return exp_ty; }
    if (e->kind == EX_OK && wt != NULL) {
        return type_make(ctx->arena, "Result", wt, type_make(ctx->arena, "Int", NULL, NULL));
    }
    return NULL;
}

static TypeRef *rewrite_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv, TypeRef *exp_ty, uint32_t d) {
    assert(ctx != NULL);
    assert(menv != NULL);
    if (e == NULL || d >= RAIN_AST_DEPTH_MAX) { return NULL; }
    switch (e->kind) {
        case EX_INT:
            if (exp_ty != NULL && is_int_scalar_type(exp_ty)) { return exp_ty; }
            return type_make(ctx->arena, "Int", NULL, NULL);
        case EX_FLOAT:
            if (exp_ty != NULL && is_float_scalar_type(exp_ty)) { return exp_ty; }
            return type_make(ctx->arena, "Float64", NULL, NULL);
        case EX_ARRAY_LIT:
        case EX_ARRAY_REPEAT:
            return rewrite_array_expr(ctx, e, menv, exp_ty, d);
        case EX_BOOL: return type_make(ctx->arena, "Bool", NULL, NULL);
        case EX_UNIT: return type_make(ctx->arena, "Unit", NULL, NULL);
        case EX_STR: return type_make(ctx->arena, "Bytes", NULL, NULL);
        case EX_TYPE_ARG: {
            if (e->type_arg_ref != NULL) {
                rewrite_type(ctx, e->type_arg_ref, e->line, 0u);
                strncpy(e->u.type_arg_name, e->type_arg_ref->name, RAIN_IDENT_LEN_MAX - 1u);
                e->u.type_arg_name[RAIN_IDENT_LEN_MAX - 1u] = '\0';
            }
            const ConstDef *cd = find_const_def(ctx->prog, e->u.type_arg_name);
            return cd != NULL ? cd->type_ref : NULL;
        }
        case EX_VAR: {
            TypeRef *vt = menv_find(menv, e->u.var_name);
            if (vt != NULL) { return vt; }
            const ConstDef *cd = find_const_def(ctx->prog, e->u.var_name);
            if (cd != NULL) { return cd->type_ref; }
            const FnDef *fn = find_fn_def(ctx->prog, "", e->u.var_name);
            return fn != NULL ? mono_fn_def_type(ctx, fn) : NULL;
        }
        case EX_FN_REF: {
            const FnDef *fn = find_fn_def(ctx->prog, e->u.fn_ref.mod_name, e->u.fn_ref.fn_name);
            return fn != NULL ? mono_fn_def_type(ctx, fn) : NULL;
        }
        case EX_FIELD: case EX_INDEX: case EX_SUBSLICE:
            return rewrite_field_or_idx(ctx, e, menv, d);
        case EX_UNARY:
            return rewrite_expr(ctx, e->u.unary.operand, menv, exp_ty, d + 1u);
        case EX_BINARY:
            return rewrite_binary_expr(ctx, e, menv, exp_ty, d);
        case EX_TRY: {
            TypeRef *it = rewrite_expr(ctx, e->u.wrap.inner, menv, NULL, d + 1u);
            return (it != NULL && strcmp(it->name, "Result") == 0) ? it->arg0 : NULL;
        }
        case EX_OK: case EX_ERR:
            return rewrite_ok_err_expr(ctx, e, menv, exp_ty, d);
        case EX_STRUCT_LIT: return rewrite_struct_lit(ctx, e, menv, exp_ty, d);
        case EX_ENUM_LIT: return rewrite_enum_lit(ctx, e, menv, exp_ty, d);
        case EX_CALL: return rewrite_call_expr(ctx, e, menv, exp_ty, d);
        case EX_WHEN: case EX_ISOLATE:
            return rewrite_when_or_iso(ctx, e, menv, exp_ty, d);
        case EX_IF: case EX_MATCH:
            return rewrite_branch_expr(ctx, e, menv, exp_ty, d);
        case EX_CLOSURE:
            return rewrite_closure_expr(ctx, e, menv, exp_ty, d);
    }
    return NULL;
}

static void rewrite_match_stmt(MonoCtx *ctx, Stmt *st, MonoEnv *menv,
                               TypeRef *fn_ret, uint32_t d) {
    assert(ctx != NULL);
    assert(st != NULL);
    TypeRef *sct = rewrite_expr(ctx, st->u.match_st.scrutinee, menv, NULL, d + 1u);
    const EnumDef *ed = sct != NULL ? find_enum_def(ctx->prog, sct->name) : NULL;
    for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
        MatchArm *arm = &st->u.match_st.arms[i];
        uint32_t saved = menv->count;
        if (arm->kind == PAT_ENUM && ed != NULL) {
            if (ed->gen_base[0] != '\0' && strcmp(arm->enum_name, ed->gen_base) == 0) {
                strcpy(arm->enum_name, ed->name);
            }
            for (uint32_t v = 0u; v < ed->variant_count; v++) {
                if (strcmp(ed->variants[v].name, arm->variant_name) == 0) {
                    for (uint32_t b = 0u; b < arm->bind_count && b < ed->variants[v].field_count;
                         b++) {
                        if (!arm->is_discard[b]) {
                            menv_push(menv, arm->binds[b], ed->variants[v].fields[b]);
                        }
                    }
                    break;
                }
            }
        } else if ((arm->kind == PAT_OK || arm->kind == PAT_ERR) && sct != NULL &&
                   strcmp(sct->name, "Result") == 0 && !arm->is_discard[0]) {
            menv_push(menv, arm->binds[0], arm->kind == PAT_OK ? sct->arg0 : sct->arg1);
        }
        rewrite_block(ctx, arm->body, arm->body_count, menv, fn_ret, d + 1u);
        menv->count = saved;
    }
}

static void rewrite_unpack_stmt(MonoCtx *ctx, Stmt *st, MonoEnv *menv, uint32_t d) {
    assert(ctx != NULL);
    assert(st != NULL);
    for (uint32_t i = 0u; i < st->u.unpack_st.type_arg_count; i++) {
        rewrite_type(ctx, st->u.unpack_st.type_args[i], st->line, 0u);
    }
    TypeRef *it = rewrite_expr(ctx, st->u.unpack_st.init, menv, NULL, d + 1u);
    const StructDef *gs = find_gen_struct(ctx, st->u.unpack_st.struct_name);
    if (gs == NULL && st->u.unpack_st.type_arg_count > 0u) {
        diag_add(ctx->dl, "R303", st->line, st->col,
                 "type arguments are not allowed on non-generic struct destructuring",
                 "remove (...) type arguments in let Struct { ... } = ...");
    }
    if (gs != NULL) {
        TypeRef *bound[RAIN_TYPE_PARAM_MAX];
        memset(bound, 0, sizeof(bound));
        if (st->u.unpack_st.type_arg_count > 0u) {
            if (bind_explicit_struct_targs(ctx, gs, st->u.unpack_st.type_args,
                                           st->u.unpack_st.type_arg_count, bound, st->line)) {
                char mname[RAIN_IDENT_LEN_MAX] = "";
                if (instantiate_struct(ctx, gs, bound, gs->type_param_count, mname, st->line, 0u)) {
                    strcpy(st->u.unpack_st.struct_name, mname);
                    st->u.unpack_st.type_arg_count = 0u;
                }
            }
        } else if (it != NULL) {
            const StructDef *sd = find_struct_def(ctx->prog, it->name);
            if (sd != NULL && strcmp(sd->gen_base, gs->name) == 0) {
                strcpy(st->u.unpack_st.struct_name, sd->name);
            }
        }
    }
    const StructDef *sd = find_struct_def(ctx->prog, st->u.unpack_st.struct_name);
    if (sd == NULL) { return; }
    for (uint32_t i = 0u; i < st->u.unpack_st.bind_count; i++) {
        if (st->u.unpack_st.binds[i].is_discard) { continue; }
        for (uint32_t k = 0u; k < sd->field_count; k++) {
            if (strcmp(sd->fields[k].name, st->u.unpack_st.binds[i].field_name) == 0) {
                TypeRef *ft = mono_field_value_type(ctx, sd->fields[k].type_ref);
                menv_push(menv, st->u.unpack_st.binds[i].bind_name, ft);
                break;
            }
        }
    }
}

static void rewrite_stmt_for(MonoCtx *ctx, Stmt *st, MonoEnv *menv,
                             TypeRef *fn_ret, uint32_t d) {
    if (st->kind == ST_FOR_RANGE) {
        (void)rewrite_expr(ctx, st->u.for_range_st.start, menv, NULL, d + 1u);
        (void)rewrite_expr(ctx, st->u.for_range_st.end, menv, NULL, d + 1u);
        uint32_t saved = menv->count;
        menv_push(menv, st->u.for_range_st.var_name, type_make(ctx->arena, "Int", NULL, NULL));
        rewrite_block(ctx, st->u.for_range_st.body, st->u.for_range_st.body_count,
                      menv, fn_ret, d + 1u);
        menv->count = saved;
    } else if (st->kind == ST_FOR_EACH) {
        TypeRef *it = rewrite_expr(ctx, st->u.for_each_st.iter, menv, NULL, d + 1u);
        uint32_t saved = menv->count;
        if (st->u.for_each_st.has_index) {
            menv_push(menv, st->u.for_each_st.index_name,
                      type_make(ctx->arena, "Int", NULL, NULL));
        }
        TypeRef *elt = type_make(ctx->arena, "Int", NULL, NULL);
        if (it != NULL && (is_array_type(it) || strcmp(it->name, "List") == 0) &&
            it->arg0 != NULL) {
            elt = it->arg0;
        }
        menv_push(menv, st->u.for_each_st.item_name, elt);
        rewrite_block(ctx, st->u.for_each_st.body, st->u.for_each_st.body_count,
                      menv, fn_ret, d + 1u);
        menv->count = saved;
    }
}

static void rewrite_stmt_extra(MonoCtx *ctx, Stmt *st, MonoEnv *menv,
                               TypeRef *fn_ret, uint32_t d) {
    assert(ctx != NULL);
    assert(st != NULL);
    if (st->kind == ST_WITH) {
        TypeRef *it = rewrite_expr(ctx, st->u.with_st.init, menv, NULL, d + 1u);
        uint32_t saved = menv->count;
        menv_push(menv, st->u.with_st.name, it);
        rewrite_block(ctx, st->u.with_st.body, st->u.with_st.body_count, menv, fn_ret, d + 1u);
        menv->count = saved;
        rewrite_closer(ctx, st->u.with_st.close_mod, st->u.with_st.close_fn, it,
                       st->line, st->col);
    } else if (st->kind == ST_WITH_COWN) {
        TypeRef *it = rewrite_expr(ctx, st->u.with_cown_st.init, menv, NULL, d + 1u);
        uint32_t saved = menv->count;
        if (it != NULL) {
            menv_push(menv, st->u.with_cown_st.name, type_make(ctx->arena, "Cown", it, NULL));
        }
        rewrite_block(ctx, st->u.with_cown_st.body, st->u.with_cown_st.body_count,
                      menv, fn_ret, d + 1u);
        menv->count = saved;
        if (st->u.with_cown_st.has_close) {
            rewrite_closer(ctx, st->u.with_cown_st.close_mod, st->u.with_cown_st.close_fn,
                           it, st->line, st->col);
        }
    } else if (st->kind == ST_DEFER) {
        TypeRef *at = menv_find(menv, st->u.defer_st.close_arg);
        rewrite_closer(ctx, st->u.defer_st.close_mod, st->u.defer_st.close_fn, at,
                       st->line, st->col);
    } else if (st->kind == ST_WHEN) {
        for (uint32_t i = 0u; i < st->u.when_st.arm_count; i++) {
            uint32_t saved = menv->count;
            WhenArm *arm = &st->u.when_st.arms[i];
            for (uint32_t k = 0u; k < arm->cown_count; k++) {
                TypeRef *ct = menv_find_upto(menv, saved, arm->cowns[k]);
                if (ct != NULL && strcmp(ct->name, "Cown") == 0 && ct->arg0 != NULL) {
                    menv_push(menv, arm->cowns[k], ct->arg0);
                }
            }
            rewrite_block(ctx, arm->body, arm->body_count, menv, fn_ret, d + 1u);
            menv->count = saved;
        }
    } else if (st->kind == ST_SCOPE) {
        uint32_t saved = menv->count;
        rewrite_block(ctx, st->u.scope_st.body, st->u.scope_st.body_count, menv, fn_ret, d + 1u);
        menv->count = saved;
    } else if (st->kind == ST_SPAWN) {
        uint32_t saved = menv->count;
        rewrite_block(ctx, st->u.spawn_st->body, st->u.spawn_st->body_count, menv, fn_ret, d + 1u);
        menv->count = saved;
    } else if (st->kind == ST_HANDLE) {
        uint32_t saved = menv->count;
        rewrite_block(ctx, st->u.handle_st.body, st->u.handle_st.body_count, menv, fn_ret, d + 1u);
        menv->count = saved;
    } else if (st->kind == ST_FOR_RANGE || st->kind == ST_FOR_EACH) {
        rewrite_stmt_for(ctx, st, menv, fn_ret, d);
    } else if (st->kind == ST_CALL) {
        (void)rewrite_expr(ctx, st->u.call_st.call_expr, menv, NULL, d + 1u);
    }
}

static void rewrite_block(MonoCtx *ctx, Stmt **stmts, uint32_t count, MonoEnv *menv,
                          TypeRef *fn_ret, uint32_t depth) {
    assert(ctx != NULL);
    assert(menv != NULL);
    if (depth >= RAIN_AST_DEPTH_MAX || ctx->dl->count > 0u) { return; }
    for (uint32_t i = 0u; i < count; i++) {
        Stmt *st = stmts[i];
        assert(st != NULL);
        if (st->kind == ST_LET) {
            if (st->u.let_st.annot_type != NULL) {
                rewrite_type(ctx, st->u.let_st.annot_type, st->line, 0u);
            }
            TypeRef *it = rewrite_expr(ctx, st->u.let_st.init, menv,
                                       st->u.let_st.annot_type, depth + 1u);
            menv_push(menv, st->u.let_st.name,
                      st->u.let_st.annot_type != NULL ? st->u.let_st.annot_type : it);
        } else if (st->kind == ST_UNPACK) {
            rewrite_unpack_stmt(ctx, st, menv, depth);
        } else if (st->kind == ST_ASSIGN) {
            TypeRef *lt = rewrite_expr(ctx, st->u.assign_st.lhs, menv, NULL, depth + 1u);
            (void)rewrite_expr(ctx, st->u.assign_st.value, menv, lt, depth + 1u);
        } else if (st->kind == ST_DISCARD) {
            (void)rewrite_expr(ctx, st->u.discard_st.value, menv, NULL, depth + 1u);
        } else if (st->kind == ST_RETURN) {
            TypeRef *rt = rewrite_expr(ctx, st->u.ret_st.value, menv, fn_ret, depth + 1u);
            if (ctx->ret_inferred == NULL && rt != NULL) { ctx->ret_inferred = rt; }
        } else if (st->kind == ST_YIELD) {
            TypeRef *yexp = ctx->in_yield_expr ? ctx->yield_exp : fn_ret;
            TypeRef *yt = rewrite_expr(ctx, st->u.yield_st.value, menv, yexp, depth + 1u);
            if (ctx->yield_inferred == NULL && yt != NULL) { ctx->yield_inferred = yt; }
        } else if (st->kind == ST_IF) {
            (void)rewrite_expr(ctx, st->u.if_st.cond, menv, NULL, depth + 1u);
            uint32_t saved = menv->count;
            rewrite_block(ctx, st->u.if_st.then_stmts, st->u.if_st.then_count,
                          menv, fn_ret, depth + 1u);
            menv->count = saved;
            rewrite_block(ctx, st->u.if_st.else_stmts, st->u.if_st.else_count,
                          menv, fn_ret, depth + 1u);
            menv->count = saved;
        } else if (st->kind == ST_WHILE) {
            (void)rewrite_expr(ctx, st->u.while_st.cond, menv, NULL, depth + 1u);
            uint32_t saved = menv->count;
            rewrite_block(ctx, st->u.while_st.body, st->u.while_st.body_count,
                          menv, fn_ret, depth + 1u);
            menv->count = saved;
        } else if (st->kind == ST_MATCH) {
            rewrite_match_stmt(ctx, st, menv, fn_ret, depth);
        } else {
            rewrite_stmt_extra(ctx, st, menv, fn_ret, depth);
        }
    }
}

static void partition_generics(MonoCtx *ctx) {
    assert(ctx != NULL);
    assert(ctx->prog != NULL);
    Program *p = ctx->prog;
    uint32_t sout = 0u;
    for (uint32_t i = 0u; i < p->struct_count; i++) {
        if (p->structs[i].type_param_count > 0u) {
            if (p->structs[i].wire_endian != WIRE_NONE) {
                diag_add(ctx->dl, "R303", p->structs[i].line, 1u,
                         "wire structs cannot have generic type parameters",
                         "use concrete fixed-width wire structs");
            }
            if (ctx->gen_struct_count >= ctx->gen_struct_cap) {
                StructDef *next = (StructDef *)arena_grow_array(
                    ctx->scratch, ctx->gen_structs, ctx->gen_struct_count, &ctx->gen_struct_cap,
                    sizeof(StructDef), RAIN_TABLE_HARD_MAX);
                if (next == NULL) { continue; }
                ctx->gen_structs = next;
            }
            ctx->gen_structs[ctx->gen_struct_count++] = p->structs[i];
        } else {
            p->structs[sout++] = p->structs[i];
        }
    }
    p->struct_count = sout;
    uint32_t eout = 0u;
    for (uint32_t i = 0u; i < p->enum_count; i++) {
        if (p->enums[i].type_param_count > 0u) {
            if (ctx->gen_enum_count >= ctx->gen_enum_cap) {
                EnumDef *next = (EnumDef *)arena_grow_array(
                    ctx->scratch, ctx->gen_enums, ctx->gen_enum_count, &ctx->gen_enum_cap,
                    sizeof(EnumDef), RAIN_TABLE_HARD_MAX);
                if (next == NULL) { continue; }
                ctx->gen_enums = next;
            }
            ctx->gen_enums[ctx->gen_enum_count++] = p->enums[i];
        } else {
            p->enums[eout++] = p->enums[i];
        }
    }
    p->enum_count = eout;
    uint32_t fout = 0u;
    for (uint32_t i = 0u; i < p->fn_count; i++) {
        if (p->fns[i].type_param_count > 0u) {
            if (ctx->gen_fn_count >= ctx->gen_fn_cap) {
                FnDef *next = (FnDef *)arena_grow_array(
                    ctx->scratch, ctx->gen_fns, ctx->gen_fn_count, &ctx->gen_fn_cap,
                    sizeof(FnDef), RAIN_TABLE_HARD_MAX);
                if (next == NULL) { continue; }
                ctx->gen_fns = next;
            }
            ctx->gen_fns[ctx->gen_fn_count++] = p->fns[i];
        } else {
            p->fns[fout++] = p->fns[i];
        }
    }
    p->fn_count = fout;
    prog_rebuild_indexes(ctx->arena, p);
}

static void mono_pass_types(MonoCtx *ctx) {
    assert(ctx != NULL);
    Program *p = ctx->prog;
    uint32_t sc = p->struct_count;
    for (uint32_t i = 0u; i < sc; i++) {
        uint32_t fcnt = p->structs[i].field_count;
        for (uint32_t f = 0u; f < fcnt; f++) {
            rewrite_type(ctx, p->structs[i].fields[f].type_ref, p->structs[i].fields[f].line, 0u);
        }
        if (p->structs[i].gen_base[0] != '\0' && p->structs[i].derive_count > 0u) {
            uint32_t prev_ic = p->impl_count;
            StructDef sd_copy = p->structs[i];
            synthesize_derived_for_struct(ctx->arena, p, &sd_copy, false, ctx->dl);
            if (p->impl_count != prev_ic) { ctx->changed = true; }
        }
    }
    uint32_t ec = p->enum_count;
    for (uint32_t i = 0u; i < ec; i++) {
        uint32_t vcnt = p->enums[i].variant_count;
        for (uint32_t v = 0u; v < vcnt; v++) {
            uint32_t fcnt = p->enums[i].variants[v].field_count;
            for (uint32_t f = 0u; f < fcnt; f++) {
                rewrite_type(ctx, p->enums[i].variants[v].fields[f],
                             p->enums[i].variants[v].line, 0u);
            }
        }
        if (p->enums[i].gen_base[0] != '\0' && p->enums[i].derive_count > 0u) {
            uint32_t prev_ic = p->impl_count;
            EnumDef ed_copy = p->enums[i];
            synthesize_derived_for_enum(ctx->arena, p, &ed_copy, false, ctx->dl);
            if (p->impl_count != prev_ic) { ctx->changed = true; }
        }
    }
}

static void mono_pass_once(MonoCtx *ctx) {
    assert(ctx != NULL);
    assert(ctx->prog != NULL);
    mono_pass_types(ctx);
    Program *p = ctx->prog;
    for (uint32_t i = 0u; i < p->const_count; i++) {
        rewrite_type(ctx, p->consts[i].type_ref, p->consts[i].line, 0u);
        size_t mark = ctx->scratch->offset_bytes;
        MonoEnv menv = {ctx->scratch, NULL, 0u, 0u};
        (void)rewrite_expr(ctx, p->consts[i].init, &menv, p->consts[i].type_ref, 0u);
        ctx->scratch->offset_bytes = mark;
    }
    uint32_t fc = p->fn_count;
    for (uint32_t i = 0u; i < fc; i++) {
        size_t mark = ctx->scratch->offset_bytes;
        MonoEnv menv = {ctx->scratch, NULL, 0u, 0u};
        uint32_t pcnt = p->fns[i].param_count;
        for (uint32_t k = 0u; k < pcnt; k++) {
            rewrite_type(ctx, p->fns[i].params[k].type_ref, p->fns[i].params[k].line, 0u);
            menv_push(&menv, p->fns[i].params[k].name, p->fns[i].params[k].type_ref);
        }
        rewrite_type(ctx, p->fns[i].ret_type, p->fns[i].line, 0u);
        if (!p->fns[i].is_extern) {
            Stmt **body = p->fns[i].body;
            uint32_t bcnt = p->fns[i].body_count;
            TypeRef *rty = p->fns[i].ret_type;
            ctx->cur_origin = p->fns[i].origin_module;
            ctx->cur_fn_ret = rty;
            rewrite_block(ctx, body, bcnt, &menv, rty, 0u);
            ctx->cur_fn_ret = NULL;
            ctx->cur_origin = NULL;
        }
        ctx->scratch->offset_bytes = mark;
    }
    TypeRef *test_ret = type_make(ctx->arena, "Result", type_make(ctx->arena, "Unit", NULL, NULL),
                                  type_make(ctx->arena, "Int", NULL, NULL));
    for (uint32_t i = 0u; i < p->test_count; i++) {
        size_t mark = ctx->scratch->offset_bytes;
        MonoEnv menv = {ctx->scratch, NULL, 0u, 0u};
        ctx->cur_fn_ret = test_ret;
        rewrite_block(ctx, p->tests[i].body, p->tests[i].body_count, &menv, test_ret, 0u);
        ctx->cur_fn_ret = NULL;
        ctx->scratch->offset_bytes = mark;
    }
}

static void clone_decls_for_mono(RainArena *arena, Program *prog) {
    assert(arena != NULL);
    assert(prog != NULL);
    if (prog->struct_count > 0u) {
        StructDef *sb = (StructDef *)arena_alloc(
            arena, sizeof(StructDef) * (size_t)prog->struct_count);
        memcpy(sb, prog->structs, sizeof(StructDef) * (size_t)prog->struct_count);
        prog->structs = sb;
        prog->struct_cap = prog->struct_count;
    }
    if (prog->enum_count > 0u) {
        EnumDef *eb = (EnumDef *)arena_alloc(arena, sizeof(EnumDef) * (size_t)prog->enum_count);
        memcpy(eb, prog->enums, sizeof(EnumDef) * (size_t)prog->enum_count);
        prog->enums = eb;
        prog->enum_cap = prog->enum_count;
    }
    if (prog->fn_count > 0u) {
        FnDef *fb = (FnDef *)arena_alloc(arena, sizeof(FnDef) * (size_t)prog->fn_count);
        memcpy(fb, prog->fns, sizeof(FnDef) * (size_t)prog->fn_count);
        prog->fns = fb;
        prog->fn_cap = prog->fn_count;
    }
    if (prog->impl_count > 0u) {
        ImplDef *ib = (ImplDef *)arena_alloc(arena, sizeof(ImplDef) * (size_t)prog->impl_count);
        memcpy(ib, prog->impls, sizeof(ImplDef) * (size_t)prog->impl_count);
        prog->impls = ib;
        prog->impl_cap = prog->impl_count;
    }
    if (prog->trait_count > 0u) {
        TraitDef *tb = (TraitDef *)arena_alloc(
            arena, sizeof(TraitDef) * (size_t)prog->trait_count);
        memcpy(tb, prog->traits, sizeof(TraitDef) * (size_t)prog->trait_count);
        prog->traits = tb;
        prog->trait_cap = prog->trait_count;
    }
}

static bool gen_struct_instantiated(const Program *prog, const StructDef *gs) {
    for (uint32_t i = 0u; i < prog->struct_count; i++) {
        if (strcmp(prog->structs[i].gen_base, gs->name) == 0) { return true; }
    }
    return false;
}

static bool gen_enum_instantiated(const Program *prog, const EnumDef *ge) {
    for (uint32_t i = 0u; i < prog->enum_count; i++) {
        if (strcmp(prog->enums[i].gen_base, ge->name) == 0) { return true; }
    }
    return false;
}

static bool gen_fn_instantiated(const Program *prog, const FnDef *gf) {
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (strcmp(prog->fns[i].gen_base, gf->name) == 0 &&
            strcmp(prog->fns[i].origin_module, gf->origin_module) == 0) {
            return true;
        }
    }
    return false;
}

static bool make_template_placeholders(
    MonoCtx *ctx, char kind_tag, uint32_t decl_idx, uint32_t tcnt,
    const char bounds[][RAIN_TRAIT_BOUND_MAX][RAIN_IDENT_LEN_MAX],
    const uint32_t bcounts[], uint32_t line, TypeRef *out_targs[RAIN_TYPE_PARAM_MAX]) {
    for (uint32_t p = 0u; p < tcnt; p++) {
        StructDef ph;
        memset(&ph, 0, sizeof(ph));
        snprintf(ph.name, sizeof(ph.name), "__rain_gen_%c%u_%u", kind_tag, decl_idx, p);
        strncpy(ph.origin_module, ctx->prog->module_name, RAIN_IDENT_LEN_MAX - 1u);
        ph.kind = SK_VALUE;
        ph.line = line;
        if (!prog_push_struct(ctx->arena, ctx->prog, ph)) {
            diag_add(ctx->dl, "R003", line, 1u, "too many structs during template check",
                     "split module");
            return false;
        }
        out_targs[p] = type_make(ctx->arena, ph.name, NULL, NULL);
        for (uint32_t b = 0u; b < bcounts[p]; b++) {
            seed_placeholder_trait_impl(ctx->arena, ctx->prog, bounds[p][b],
                                        out_targs[p], line, ctx->dl);
        }
    }
    return ctx->dl->count == 0u;
}

static void seed_uninstantiated_generics(MonoCtx *ctx) {
    Program *p = ctx->prog;
    TypeRef *targs[RAIN_TYPE_PARAM_MAX];
    char mname[RAIN_IDENT_LEN_MAX];
    for (uint32_t i = 0u; i < ctx->gen_struct_count && ctx->dl->count == 0u; i++) {
        const StructDef *gs = &ctx->gen_structs[i];
        if (strcmp(gs->origin_module, p->module_name) != 0 || gen_struct_instantiated(p, gs)) {
            continue;
        }
        if (make_template_placeholders(ctx, 's', i, gs->type_param_count, gs->type_bounds,
                                       gs->type_bound_count, gs->line, targs)) {
            (void)instantiate_struct(ctx, gs, targs, gs->type_param_count, mname, gs->line, 0u);
        }
    }
    for (uint32_t i = 0u; i < ctx->gen_enum_count && ctx->dl->count == 0u; i++) {
        const EnumDef *ge = &ctx->gen_enums[i];
        if (strcmp(ge->origin_module, p->module_name) != 0 || gen_enum_instantiated(p, ge)) {
            continue;
        }
        if (make_template_placeholders(ctx, 'e', i, ge->type_param_count, ge->type_bounds,
                                       ge->type_bound_count, ge->line, targs)) {
            (void)instantiate_enum(ctx, ge, targs, ge->type_param_count, mname, ge->line, 0u);
        }
    }
    for (uint32_t i = 0u; i < ctx->gen_fn_count && ctx->dl->count == 0u; i++) {
        const FnDef *gf = &ctx->gen_fns[i];
        if (gf->is_extern || strcmp(gf->origin_module, p->module_name) != 0 ||
            gen_fn_instantiated(p, gf)) {
            continue;
        }
        if (make_template_placeholders(ctx, 'f', i, gf->type_param_count, gf->type_bounds,
                                       gf->type_bound_count, gf->line, targs)) {
            (void)instantiate_fn(ctx, gf, targs, gf->type_param_count, mname, gf->line);
        }
    }
}

static void run_mono_fixpoint(MonoCtx *ctx) {
    for (uint32_t iter = 0u; iter < 64u && ctx->dl->count == 0u; iter++) {
        ctx->changed = false;
        mono_pass_once(ctx);
        if (!ctx->changed) { break; }
    }
    if (ctx->dl->count == 0u && ctx->changed) {
        diag_add(ctx->dl, "R303", 1u, 1u,
                 "polymorphic generic instantiation depth limit exceeded (64 passes)",
                 "avoid deeply chained or recursive generic instantiations");
    }
}

void monomorphize_program(RainArena *arena, Program *prog, MonoRealCounts *out_real,
                          DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(out_real != NULL);
    assert(dl != NULL);
    clone_decls_for_mono(arena, prog);
    seed_and_validate_traits(arena, prog, dl);
    if (dl->count != 0u) {
        *out_real = (MonoRealCounts){prog->struct_count, prog->enum_count,
                                     prog->fn_count, prog->impl_count};
        return;
    }
    RainArena sc = arena_carve_top(arena, 16u * 1024u * 1024u);
    MonoCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.arena = arena;
    ctx.scratch = &sc;
    ctx.prog = prog;
    ctx.dl = dl;
    partition_generics(&ctx);
    run_mono_fixpoint(&ctx);
    if (dl->count == 0u) { validate_concrete_derive_fields(arena, prog, dl); }
    *out_real = (MonoRealCounts){prog->struct_count, prog->enum_count,
                                 prog->fn_count, prog->impl_count};
    if (dl->count == 0u) {
        seed_uninstantiated_generics(&ctx);
        if (dl->count == 0u && prog->fn_count > out_real->fns) {
            run_mono_fixpoint(&ctx);
        }
    }
    arena_release_top(arena, &sc);
}
