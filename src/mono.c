#include "rainc.h"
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
    MonoVar vars[RAIN_ENV_COUNT_MAX];
    uint32_t count;
} MonoEnv;

typedef struct {
    RainArena *arena;
    Program *prog;
    DiagList *dl;
    StructDef *gen_structs;
    uint32_t gen_struct_count;
    EnumDef *gen_enums;
    uint32_t gen_enum_count;
    FnDef *gen_fns;
    uint32_t gen_fn_count;
    uint32_t mono_count;
    bool changed;
} MonoCtx;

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

static TypeRef *menv_find(const MonoEnv *menv, const char *name) {
    for (uint32_t i = menv->count; i > 0u; i--) {
        if (strcmp(menv->vars[i - 1u].name, name) == 0) {
            return menv->vars[i - 1u].ty;
        }
    }
    return NULL;
}

static void menv_push(MonoEnv *menv, const char *name, TypeRef *ty) {
    if (name == NULL || name[0] == '\0' || ty == NULL || menv->count >= RAIN_ENV_COUNT_MAX) {
        return;
    }
    strncpy(menv->vars[menv->count].name, name, RAIN_IDENT_LEN_MAX - 1u);
    menv->vars[menv->count].name[RAIN_IDENT_LEN_MAX - 1u] = '\0';
    menv->vars[menv->count].ty = ty;
    menv->count += 1u;
}

static TypeRef *subst_lookup(const TypeSubst *sub, const char *name) {
    if (sub == NULL || name == NULL) { return NULL; }
    for (uint32_t i = 0u; i < sub->count; i++) {
        if (strcmp(sub->param[i], name) == 0) { return sub->actual[i]; }
    }
    return NULL;
}

static TypeRef *clone_type_subst(RainArena *arena, const TypeRef *ty,
                                 const TypeSubst *sub, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    if (ty->arg0 == NULL && sub != NULL) {
        TypeRef *rep = subst_lookup(sub, ty->name);
        if (rep != NULL) {
            return clone_type_subst(arena, rep, NULL, depth + 1u);
        }
    }
    TypeRef *out = (TypeRef *)arena_alloc(arena, sizeof(TypeRef));
    strncpy(out->name, ty->name, RAIN_IDENT_LEN_MAX - 1u);
    uint32_t ac = type_arg_count(ty);
    for (uint32_t i = 0u; i < ac; i++) {
        type_set_arg(out, i, clone_type_subst(arena, type_arg_at(ty, i), sub, depth + 1u));
    }
    return out;
}

static Expr *clone_expr_subst(RainArena *arena, const Expr *e,
                              const TypeSubst *sub, uint32_t depth);
static Stmt **clone_block_subst(RainArena *arena, Stmt *const *stmts, uint32_t count,
                                const TypeSubst *sub, uint32_t depth);

static Expr *clone_expr_compound(RainArena *arena, const Expr *e, Expr *out,
                                 const TypeSubst *sub, uint32_t depth) {
    if (e->kind == EX_CALL) {
        if (e->u.call.arg_count > 0u) {
            size_t sz = sizeof(CallArg) * (size_t)e->u.call.arg_count;
            out->u.call.args = (CallArg *)arena_alloc(arena, sz);
            for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
                out->u.call.args[i] = e->u.call.args[i];
                out->u.call.args[i].expr = clone_expr_subst(arena, e->u.call.args[i].expr,
                                                            sub, depth + 1u);
            }
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.type_arg_count; i++) {
            out->u.slit.type_args[i] = clone_type_subst(arena, e->u.slit.type_args[i],
                                                        sub, depth + 1u);
        }
        if (e->u.slit.init_count > 0u) {
            size_t sz = sizeof(FieldInit) * (size_t)e->u.slit.init_count;
            out->u.slit.inits = (FieldInit *)arena_alloc(arena, sz);
            for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
                out->u.slit.inits[i] = e->u.slit.inits[i];
                out->u.slit.inits[i].value = clone_expr_subst(arena, e->u.slit.inits[i].value,
                                                              sub, depth + 1u);
            }
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.type_arg_count; i++) {
            out->u.elit.type_args[i] = clone_type_subst(arena, e->u.elit.type_args[i],
                                                        sub, depth + 1u);
        }
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            out->u.elit.args[i] = clone_expr_subst(arena, e->u.elit.args[i], sub, depth + 1u);
        }
    } else if (e->kind == EX_WHEN && e->u.when_ex.arm_count > 0u) {
        size_t sz = sizeof(WhenArm) * (size_t)e->u.when_ex.arm_count;
        out->u.when_ex.arms = (WhenArm *)arena_alloc(arena, sz);
        for (uint32_t i = 0u; i < e->u.when_ex.arm_count; i++) {
            out->u.when_ex.arms[i] = e->u.when_ex.arms[i];
            out->u.when_ex.arms[i].body = clone_block_subst(arena, e->u.when_ex.arms[i].body,
                                                            e->u.when_ex.arms[i].body_count,
                                                            sub, depth + 1u);
        }
    } else if (e->kind == EX_ISOLATE) {
        out->u.isolate_ex.body = clone_block_subst(arena, e->u.isolate_ex.body,
                                                   e->u.isolate_ex.body_count, sub, depth + 1u);
    }
    return out;
}

static Expr *clone_expr_subst(RainArena *arena, const Expr *e,
                              const TypeSubst *sub, uint32_t depth) {
    if (e == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    Expr *out = (Expr *)arena_alloc(arena, sizeof(Expr));
    *out = *e;
    out->resolved_type = NULL;
    if (e->type_arg_ref != NULL) {
        out->type_arg_ref = clone_type_subst(arena, e->type_arg_ref, sub, depth + 1u);
    }
    if (e->kind == EX_TYPE_ARG && e->type_arg_ref == NULL) {
        TypeRef *rep = subst_lookup(sub, e->u.type_arg_name);
        if (rep != NULL) {
            out->type_arg_ref = clone_type_subst(arena, rep, NULL, depth + 1u);
            strncpy(out->u.type_arg_name, rep->name, RAIN_IDENT_LEN_MAX - 1u);
            out->u.type_arg_name[RAIN_IDENT_LEN_MAX - 1u] = '\0';
        }
        return out;
    }
    if (e->kind == EX_FIELD) {
        out->u.field.base = clone_expr_subst(arena, e->u.field.base, sub, depth + 1u);
    } else if (e->kind == EX_INDEX) {
        out->u.index_expr.base = clone_expr_subst(arena, e->u.index_expr.base, sub, depth + 1u);
        out->u.index_expr.index = clone_expr_subst(arena, e->u.index_expr.index, sub, depth + 1u);
    } else if (e->kind == EX_SUBSLICE) {
        out->u.subslice.base = clone_expr_subst(arena, e->u.subslice.base, sub, depth + 1u);
        out->u.subslice.start = clone_expr_subst(arena, e->u.subslice.start, sub, depth + 1u);
        out->u.subslice.end = clone_expr_subst(arena, e->u.subslice.end, sub, depth + 1u);
    } else if (e->kind == EX_UNARY) {
        out->u.unary.operand = clone_expr_subst(arena, e->u.unary.operand, sub, depth + 1u);
    } else if (e->kind == EX_BINARY) {
        out->u.binary.lhs = clone_expr_subst(arena, e->u.binary.lhs, sub, depth + 1u);
        out->u.binary.rhs = clone_expr_subst(arena, e->u.binary.rhs, sub, depth + 1u);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        out->u.wrap.inner = clone_expr_subst(arena, e->u.wrap.inner, sub, depth + 1u);
    } else {
        return clone_expr_compound(arena, e, out, sub, depth);
    }
    return out;
}

static Stmt *clone_stmt_ctrl(RainArena *arena, const Stmt *st, Stmt *out,
                             const TypeSubst *sub, uint32_t depth) {
    if (st->kind == ST_IF) {
        out->u.if_st.cond = clone_expr_subst(arena, st->u.if_st.cond, sub, depth + 1u);
        out->u.if_st.then_stmts = clone_block_subst(arena, st->u.if_st.then_stmts,
                                                    st->u.if_st.then_count, sub, depth + 1u);
        out->u.if_st.else_stmts = clone_block_subst(arena, st->u.if_st.else_stmts,
                                                    st->u.if_st.else_count, sub, depth + 1u);
    } else if (st->kind == ST_WHILE) {
        out->u.while_st.cond = clone_expr_subst(arena, st->u.while_st.cond, sub, depth + 1u);
        out->u.while_st.body = clone_block_subst(arena, st->u.while_st.body,
                                                 st->u.while_st.body_count, sub, depth + 1u);
    } else if (st->kind == ST_MATCH) {
        out->u.match_st.scrutinee = clone_expr_subst(arena, st->u.match_st.scrutinee,
                                                     sub, depth + 1u);
        if (st->u.match_st.arm_count > 0u) {
            size_t sz = sizeof(MatchArm) * (size_t)st->u.match_st.arm_count;
            out->u.match_st.arms = (MatchArm *)arena_alloc(arena, sz);
            for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
                out->u.match_st.arms[i] = st->u.match_st.arms[i];
                out->u.match_st.arms[i].body = clone_block_subst(arena, st->u.match_st.arms[i].body,
                                                                 st->u.match_st.arms[i].body_count,
                                                                 sub, depth + 1u);
            }
        }
    } else if (st->kind == ST_WITH) {
        out->u.with_st.init = clone_expr_subst(arena, st->u.with_st.init, sub, depth + 1u);
        out->u.with_st.body = clone_block_subst(arena, st->u.with_st.body,
                                                st->u.with_st.body_count, sub, depth + 1u);
    } else if (st->kind == ST_WITH_COWN) {
        out->u.with_cown_st.init = clone_expr_subst(arena, st->u.with_cown_st.init,
                                                    sub, depth + 1u);
        out->u.with_cown_st.body = clone_block_subst(arena, st->u.with_cown_st.body,
                                                     st->u.with_cown_st.body_count,
                                                     sub, depth + 1u);
    } else if (st->kind == ST_WHEN && st->u.when_st.arm_count > 0u) {
        size_t sz = sizeof(WhenArm) * (size_t)st->u.when_st.arm_count;
        out->u.when_st.arms = (WhenArm *)arena_alloc(arena, sz);
        for (uint32_t i = 0u; i < st->u.when_st.arm_count; i++) {
            out->u.when_st.arms[i] = st->u.when_st.arms[i];
            out->u.when_st.arms[i].body = clone_block_subst(arena, st->u.when_st.arms[i].body,
                                                            st->u.when_st.arms[i].body_count,
                                                            sub, depth + 1u);
        }
    } else if (st->kind == ST_SCOPE && st->u.scope_st.spawn_count > 0u) {
        size_t sz = sizeof(SpawnBlock) * (size_t)st->u.scope_st.spawn_count;
        out->u.scope_st.spawns = (SpawnBlock *)arena_alloc(arena, sz);
        for (uint32_t i = 0u; i < st->u.scope_st.spawn_count; i++) {
            out->u.scope_st.spawns[i] = st->u.scope_st.spawns[i];
            out->u.scope_st.spawns[i].body = clone_block_subst(arena, st->u.scope_st.spawns[i].body,
                                                               st->u.scope_st.spawns[i].body_count,
                                                               sub, depth + 1u);
        }
    } else if (st->kind == ST_HANDLE) {
        out->u.handle_st.body = clone_block_subst(arena, st->u.handle_st.body,
                                                  st->u.handle_st.body_count, sub, depth + 1u);
    }
    return out;
}

static Stmt *clone_stmt_subst(RainArena *arena, const Stmt *st,
                              const TypeSubst *sub, uint32_t depth) {
    if (st == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    Stmt *out = (Stmt *)arena_alloc(arena, sizeof(Stmt));
    *out = *st;
    if (st->kind == ST_LET) {
        out->u.let_st.annot_type = clone_type_subst(arena, st->u.let_st.annot_type,
                                                    sub, depth + 1u);
        out->u.let_st.init = clone_expr_subst(arena, st->u.let_st.init, sub, depth + 1u);
        out->u.let_st.inferred_type = NULL;
    } else if (st->kind == ST_UNPACK) {
        for (uint32_t i = 0u; i < st->u.unpack_st.type_arg_count; i++) {
            out->u.unpack_st.type_args[i] = clone_type_subst(arena, st->u.unpack_st.type_args[i],
                                                             sub, depth + 1u);
        }
        if (st->u.unpack_st.bind_count > 0u) {
            size_t sz = sizeof(FieldBind) * (size_t)st->u.unpack_st.bind_count;
            out->u.unpack_st.binds = (FieldBind *)arena_alloc(arena, sz);
            memcpy(out->u.unpack_st.binds, st->u.unpack_st.binds, sz);
        }
        out->u.unpack_st.init = clone_expr_subst(arena, st->u.unpack_st.init, sub, depth + 1u);
    } else if (st->kind == ST_ASSIGN) {
        out->u.assign_st.lhs = clone_expr_subst(arena, st->u.assign_st.lhs, sub, depth + 1u);
        out->u.assign_st.value = clone_expr_subst(arena, st->u.assign_st.value, sub, depth + 1u);
    } else if (st->kind == ST_DISCARD) {
        out->u.discard_st.value = clone_expr_subst(arena, st->u.discard_st.value, sub, depth + 1u);
    } else if (st->kind == ST_RETURN) {
        out->u.ret_st.value = clone_expr_subst(arena, st->u.ret_st.value, sub, depth + 1u);
    } else if (st->kind == ST_YIELD) {
        out->u.yield_st.value = clone_expr_subst(arena, st->u.yield_st.value, sub, depth + 1u);
    } else if (st->kind == ST_CALL) {
        out->u.call_st.call_expr = clone_expr_subst(arena, st->u.call_st.call_expr,
                                                    sub, depth + 1u);
    } else {
        return clone_stmt_ctrl(arena, st, out, sub, depth);
    }
    return out;
}

static Stmt **clone_block_subst(RainArena *arena, Stmt *const *stmts, uint32_t count,
                                const TypeSubst *sub, uint32_t depth) {
    if (count == 0u || stmts == NULL) { return NULL; }
    Stmt **out = (Stmt **)arena_alloc(arena, sizeof(Stmt *) * (size_t)count);
    for (uint32_t i = 0u; i < count; i++) {
        out[i] = clone_stmt_subst(arena, stmts[i], sub, depth + 1u);
    }
    return out;
}

static bool mono_mangle_name(MonoCtx *ctx, const char *base, TypeRef *const *args,
                             uint32_t count, char out[RAIN_IDENT_LEN_MAX], uint32_t line) {
    char tmp[256];
    snprintf(tmp, sizeof(tmp), "%s", base);
    for (uint32_t i = 0u; i < count; i++) {
        if (is_storage_width_type(args[i])) {
            diag_add(ctx->dl, "R303", line, 1u,
                     "compact storage width cannot be used as a generic type argument",
                     "use Int for generic type arguments");
            return false;
        }
        char seg[128];
        c_mangle_name(args[i], seg);
        size_t cur = strlen(tmp);
        snprintf(tmp + cur, sizeof(tmp) - cur, "__%s", seg);
    }
    if (strlen(tmp) >= RAIN_IDENT_LEN_MAX) {
        diag_add(ctx->dl, "R303", line, 1u,
                 "monomorphized generic name exceeds limit (possible polymorphic recursion)",
                 "use shorter or non-recursive generic type arguments");
        return false;
    }
    strcpy(out, tmp);
    return true;
}

static bool instantiate_struct(MonoCtx *ctx, const StructDef *gs, TypeRef *const *targs,
                               uint32_t tcnt, char out_name[RAIN_IDENT_LEN_MAX], uint32_t line) {
    if (tcnt != gs->type_param_count) {
        diag_add(ctx->dl, "R303", line, 1u, "wrong number of generic type arguments for struct",
                 "match struct [T, ...] type parameter count");
        return false;
    }
    if (!mono_mangle_name(ctx, gs->name, targs, tcnt, out_name, line)) { return false; }
    if (find_struct_def(ctx->prog, out_name) != NULL) { return true; }
    if (ctx->mono_count >= RAIN_MONO_LIMIT || ctx->prog->struct_count >= RAIN_DECL_COUNT_MAX) {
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
    sd.gen_arg_count = tcnt;
    for (uint32_t i = 0u; i < tcnt; i++) {
        sd.gen_args[i] = clone_type_subst(ctx->arena, targs[i], NULL, 0u);
    }
    if (gs->field_count > 0u) {
        sd.fields = (FieldDef *)arena_alloc(ctx->arena, sizeof(FieldDef) * (size_t)gs->field_count);
        for (uint32_t i = 0u; i < gs->field_count; i++) {
            sd.fields[i] = gs->fields[i];
            sd.fields[i].type_ref = clone_type_subst(ctx->arena, gs->fields[i].type_ref, &sub, 0u);
        }
    }
    ctx->prog->structs[ctx->prog->struct_count++] = sd;
    ctx->mono_count += 1u;
    ctx->changed = true;
    return true;
}

static bool instantiate_enum(MonoCtx *ctx, const EnumDef *ge, TypeRef *const *targs,
                             uint32_t tcnt, char out_name[RAIN_IDENT_LEN_MAX], uint32_t line) {
    if (tcnt != ge->type_param_count) {
        diag_add(ctx->dl, "R303", line, 1u, "wrong number of generic type arguments for enum",
                 "match enum [T, ...] type parameter count");
        return false;
    }
    if (!mono_mangle_name(ctx, ge->name, targs, tcnt, out_name, line)) { return false; }
    if (find_enum_def(ctx->prog, out_name) != NULL) { return true; }
    if (ctx->mono_count >= RAIN_MONO_LIMIT || ctx->prog->enum_count >= RAIN_DECL_COUNT_MAX) {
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
        ed.gen_args[i] = clone_type_subst(ctx->arena, targs[i], NULL, 0u);
    }
    if (ge->variant_count > 0u) {
        ed.variants = (VariantDef *)arena_alloc(ctx->arena,
                                                sizeof(VariantDef) * (size_t)ge->variant_count);
        for (uint32_t v = 0u; v < ge->variant_count; v++) {
            ed.variants[v] = ge->variants[v];
            for (uint32_t f = 0u; f < ge->variants[v].field_count; f++) {
                ed.variants[v].fields[f] = clone_type_subst(ctx->arena,
                                                            ge->variants[v].fields[f], &sub, 0u);
            }
        }
    }
    ctx->prog->enums[ctx->prog->enum_count++] = ed;
    ctx->mono_count += 1u;
    ctx->changed = true;
    return true;
}

static bool instantiate_fn(MonoCtx *ctx, const FnDef *gf, TypeRef *const *targs,
                           uint32_t tcnt, char out_name[RAIN_IDENT_LEN_MAX], uint32_t line) {
    if (tcnt != gf->type_param_count) { return false; }
    if (!mono_mangle_name(ctx, gf->name, targs, tcnt, out_name, line)) { return false; }
    if (find_fn_def(ctx->prog, gf->origin_module, out_name) != NULL) { return true; }
    if (ctx->mono_count >= RAIN_MONO_LIMIT || ctx->prog->fn_count >= RAIN_DECL_COUNT_MAX) {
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
    fn.type_param_count = 0u;
    if (gf->param_count > 0u) {
        fn.params = (ParamDef *)arena_alloc(ctx->arena, sizeof(ParamDef) * (size_t)gf->param_count);
        for (uint32_t i = 0u; i < gf->param_count; i++) {
            fn.params[i] = gf->params[i];
            fn.params[i].type_ref = clone_type_subst(ctx->arena, gf->params[i].type_ref, &sub, 0u);
        }
    }
    fn.ret_type = clone_type_subst(ctx->arena, gf->ret_type, &sub, 0u);
    fn.body = clone_block_subst(ctx->arena, gf->body, gf->body_count, &sub, 0u);
    ctx->prog->fns[ctx->prog->fn_count++] = fn;
    ctx->mono_count += 1u;
    ctx->changed = true;
    return true;
}

static void rewrite_type(MonoCtx *ctx, TypeRef *ty, uint32_t line, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    uint32_t ac = type_arg_count(ty);
    for (uint32_t i = 0u; i < ac; i++) {
        rewrite_type(ctx, type_arg_at(ty, i), line, depth + 1u);
    }
    const StructDef *gs = find_gen_struct(ctx, ty->name);
    if (gs != NULL) {
        if (ac < gs->type_param_count) {
            diag_add(ctx->dl, "R303", line, 1u, "missing generic type arguments for struct",
                     "supply all type arguments like Name(Int)");
            return;
        }
        TypeRef *targs[RAIN_TYPE_PARAM_MAX];
        for (uint32_t i = 0u; i < gs->type_param_count; i++) { targs[i] = type_arg_at(ty, i); }
        char mname[RAIN_IDENT_LEN_MAX];
        if (!instantiate_struct(ctx, gs, targs, gs->type_param_count, mname, line)) { return; }
        strcpy(ty->name, mname);
        uint32_t rem = ac - gs->type_param_count;
        TypeRef *rargs[RAIN_REGION_PARAM_MAX];
        for (uint32_t i = 0u; i < rem; i++) {
            rargs[i] = type_arg_at(ty, gs->type_param_count + i);
        }
        ty->arg0 = NULL;
        ty->arg1 = NULL;
        ty->extra_arg_count = 0u;
        for (uint32_t i = 0u; i < rem; i++) { type_set_arg(ty, i, rargs[i]); }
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
        if (!instantiate_enum(ctx, ge, targs, ge->type_param_count, mname, line)) { return; }
        strcpy(ty->name, mname);
        ty->arg0 = NULL;
        ty->arg1 = NULL;
        ty->extra_arg_count = 0u;
    }
}

static bool unify_type(const MonoCtx *ctx, const TypeRef *pat, TypeRef *conc,
                       const char params[][RAIN_IDENT_LEN_MAX], uint32_t pcnt,
                       TypeRef *bound[RAIN_TYPE_PARAM_MAX], uint32_t depth) {
    if (pat == NULL || conc == NULL || depth >= 32u) { return true; }
    if (pat->arg0 == NULL) {
        for (uint32_t i = 0u; i < pcnt; i++) {
            if (strcmp(pat->name, params[i]) == 0) {
                if (bound[i] == NULL) { bound[i] = conc; }
                return true;
            }
        }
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
        uint32_t k = type_arg_count(pat) < sd->gen_arg_count ? type_arg_count(pat)
                                                             : sd->gen_arg_count;
        for (uint32_t i = 0u; i < k; i++) {
            (void)unify_type(ctx, type_arg_at(pat, i), sd->gen_args[i],
                             params, pcnt, bound, depth + 1u);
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

static TypeRef *infer_wire_builtin_mono(MonoCtx *ctx, Expr *e, TypeRef *const *atys,
                                        TypeRef *t_int) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "wire_view") == 0 && e->u.call.arg_count == 2u) {
        TypeRef *wt = type_make(ctx->arena, e->u.call.args[0].expr->u.type_arg_name, NULL, NULL);
        TypeRef *r = (atys[1] != NULL && atys[1]->arg0 != NULL)
                         ? atys[1]->arg0 : type_make(ctx->arena, "r", NULL, NULL);
        return type_make(ctx->arena, "WireView", wt, r);
    }
    if (strcmp(c, "wire_view_checked") == 0 && e->u.call.arg_count == 2u) {
        TypeRef *wt = type_make(ctx->arena, e->u.call.args[0].expr->u.type_arg_name, NULL, NULL);
        TypeRef *r = (atys[1] != NULL && atys[1]->arg0 != NULL)
                         ? atys[1]->arg0 : type_make(ctx->arena, "r", NULL, NULL);
        return type_make(ctx->arena, "Result", type_make(ctx->arena, "WireView", wt, r), t_int);
    }
    if (strcmp(c, "wire_decode") == 0 && e->u.call.arg_count == 2u) {
        TypeRef *wt = type_make(ctx->arena, e->u.call.args[0].expr->u.type_arg_name, NULL, NULL);
        return type_make(ctx->arena, "Result", wt, t_int);
    }
    if (strcmp(c, "wire_to_bytes") == 0 || strcmp(c, "bytes_from_slice") == 0) {
        return type_make(ctx->arena, "Result", type_make(ctx->arena, "Bytes", NULL, NULL), t_int);
    }
    return NULL;
}

static TypeRef *infer_builtin_mono(MonoCtx *ctx, Expr *e, TypeRef *const *atys) {
    const char *c = e->u.call.callee;
    TypeRef *t_int = type_make(ctx->arena, "Int", NULL, NULL);
    TypeRef *wr = infer_wire_builtin_mono(ctx, e, atys, t_int);
    if (wr != NULL) { return wr; }
    if (strcmp(c, "list_new") == 0 && e->u.call.arg_count == 2u) {
        TypeRef *et = type_make(ctx->arena, e->u.call.args[0].expr->u.type_arg_name, NULL, NULL);
        return type_make(ctx->arena, "Result", type_make(ctx->arena, "List", et, NULL), t_int);
    }
    if ((strcmp(c, "list_get") == 0 || strcmp(c, "list_pop") == 0 ||
         strcmp(c, "arena_get") == 0 || strcmp(c, "pool_get") == 0) &&
        e->u.call.arg_count >= 1u && atys[0] != NULL && atys[0]->arg0 != NULL) {
        return type_make(ctx->arena, "Result", atys[0]->arg0, t_int);
    }
    if ((strcmp(c, "arena_new") == 0 || strcmp(c, "pool_new") == 0) && e->u.call.arg_count == 2u) {
        const char *cn = strcmp(c, "arena_new") == 0 ? "Arena" : "Pool";
        TypeRef *et = type_make(ctx->arena, e->u.call.args[0].expr->u.type_arg_name, NULL, NULL);
        return type_make(ctx->arena, "Result", type_make(ctx->arena, cn, et, NULL), t_int);
    }
    if (strcmp(c, "freeze") == 0 && e->u.call.arg_count == 1u &&
        atys[0] != NULL && atys[0]->arg0 != NULL) {
        return type_make(ctx->arena, "FrozenArena", atys[0]->arg0, NULL);
    }
    if ((strcmp(c, "arena_push") == 0 || strcmp(c, "pool_push") == 0) &&
        e->u.call.arg_count == 2u && atys[0] != NULL && atys[0]->arg0 != NULL) {
        const char *hn = strcmp(c, "arena_push") == 0 ? "Handle" : "PoolHandle";
        TypeRef *r = type_make(ctx->arena, "r", NULL, NULL);
        return type_make(ctx->arena, "Result", type_make(ctx->arena, hn, atys[0]->arg0, r), t_int);
    }
    if (strcmp(c, "cown_new") == 0 && e->u.call.arg_count == 1u && atys[0] != NULL) {
        return type_make(ctx->arena, "Cown", atys[0], NULL);
    }
    if (strcmp(c, "cown_read") == 0 && e->u.call.arg_count == 1u && atys[0] != NULL) {
        return atys[0]->arg0;
    }
    if (strcmp(c, "buf_new") == 0) {
        return type_make(ctx->arena, "Result", type_make(ctx->arena, "ByteBuf", NULL, NULL), t_int);
    }
    if ((strcmp(c, "unwrap_or") == 0 || strcmp(c, "unwrap_err_or") == 0) &&
        e->u.call.arg_count == 2u && atys[0] != NULL) {
        return strcmp(c, "unwrap_or") == 0 ? atys[0]->arg0 : atys[0]->arg1;
    }
    if (strcmp(c, "str_slice") == 0) {
        return type_make(ctx->arena, "Slice", type_make(ctx->arena, "static", NULL, NULL), NULL);
    }
    if (strcmp(c, "is_ok") == 0 || strcmp(c, "slice_eq") == 0 || strcmp(c, "bytes_eq") == 0 ||
        strcmp(c, "slice_eq_bytes") == 0) {
        return type_make(ctx->arena, "Bool", NULL, NULL);
    }
    if (strcmp(c, "print_int") == 0 || strcmp(c, "bytes_print") == 0 ||
        strcmp(c, "slice_print") == 0) {
        return type_make(ctx->arena, "Unit", NULL, NULL);
    }
    return t_int;
}

static TypeRef *rewrite_struct_lit(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                   TypeRef *exp_ty, uint32_t d) {
    for (uint32_t i = 0u; i < e->u.slit.type_arg_count; i++) {
        rewrite_type(ctx, e->u.slit.type_args[i], e->line, 0u);
    }
    const StructDef *gs = find_gen_struct(ctx, e->u.slit.struct_name);
    if (gs == NULL) {
        const StructDef *sd = find_struct_def(ctx->prog, e->u.slit.struct_name);
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            TypeRef *ft = NULL;
            if (sd != NULL) {
                for (uint32_t k = 0u; k < sd->field_count; k++) {
                    if (strcmp(sd->fields[k].name, e->u.slit.inits[i].name) == 0) {
                        ft = sd->fields[k].type_ref;
                        break;
                    }
                }
            }
            (void)rewrite_expr(ctx, e->u.slit.inits[i].value, menv, ft, d + 1u);
        }
        return type_make(ctx->arena, e->u.slit.struct_name, NULL, NULL);
    }
    TypeRef *bound[RAIN_TYPE_PARAM_MAX];
    memset(bound, 0, sizeof(bound));
    if (e->u.slit.type_arg_count == gs->type_param_count) {
        for (uint32_t i = 0u; i < gs->type_param_count; i++) { bound[i] = e->u.slit.type_args[i]; }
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
        TypeRef *vt = rewrite_expr(ctx, e->u.slit.inits[i].value, menv, NULL, d + 1u);
        for (uint32_t k = 0u; k < gs->field_count; k++) {
            if (strcmp(gs->fields[k].name, e->u.slit.inits[i].name) == 0) {
                (void)unify_type(ctx, gs->fields[k].type_ref, vt, gs->type_params,
                                 gs->type_param_count, bound, 0u);
                break;
            }
        }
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
    if (!instantiate_struct(ctx, gs, bound, gs->type_param_count, mname, e->line)) { return NULL; }
    strcpy(e->u.slit.struct_name, mname);
    e->u.slit.type_arg_count = 0u;
    return type_make(ctx->arena, mname, NULL, NULL);
}

static TypeRef *rewrite_enum_lit(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                 TypeRef *exp_ty, uint32_t d) {
    for (uint32_t i = 0u; i < e->u.elit.type_arg_count; i++) {
        rewrite_type(ctx, e->u.elit.type_args[i], e->line, 0u);
    }
    const EnumDef *ge = find_gen_enum(ctx, e->u.elit.enum_name);
    if (ge == NULL) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            (void)rewrite_expr(ctx, e->u.elit.args[i], menv, NULL, d + 1u);
        }
        return type_make(ctx->arena, e->u.elit.enum_name, NULL, NULL);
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
        TypeRef *at = rewrite_expr(ctx, e->u.elit.args[i], menv, NULL, d + 1u);
        if (vd != NULL && i < vd->field_count) {
            (void)unify_type(ctx, vd->fields[i], at, ge->type_params, ge->type_param_count,
                             bound, 0u);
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
    if (!instantiate_enum(ctx, ge, bound, ge->type_param_count, mname, e->line)) { return NULL; }
    strcpy(e->u.elit.enum_name, mname);
    e->u.elit.type_arg_count = 0u;
    return type_make(ctx->arena, mname, NULL, NULL);
}

static TypeRef *rewrite_call_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                  TypeRef *exp_ty, uint32_t d) {
    const FnDef *gf = find_gen_fn(ctx, e->u.call.callee_mod, e->u.call.callee);
    const FnDef *cf = gf == NULL ? find_fn_def(ctx->prog, e->u.call.callee_mod,
                                               e->u.call.callee) : NULL;
    TypeRef *atys[RAIN_ARG_COUNT_MAX];
    memset(atys, 0, sizeof(atys));
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        TypeRef *pt = (cf != NULL && i < cf->param_count) ? cf->params[i].type_ref : NULL;
        atys[i] = rewrite_expr(ctx, e->u.call.args[i].expr, menv, pt, d + 1u);
    }
    if (gf != NULL) {
        TypeRef *bound[RAIN_TYPE_PARAM_MAX];
        memset(bound, 0, sizeof(bound));
        for (uint32_t i = 0u; i < gf->param_count && i < e->u.call.arg_count; i++) {
            (void)unify_type(ctx, gf->params[i].type_ref, atys[i], gf->type_params,
                             gf->type_param_count, bound, 0u);
        }
        if (exp_ty != NULL) {
            (void)unify_type(ctx, gf->ret_type, exp_ty, gf->type_params,
                             gf->type_param_count, bound, 0u);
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
        if (mf != NULL) {
            TypeRef *rt = clone_type_subst(ctx->arena, mf->ret_type, NULL, 0u);
            rewrite_type(ctx, rt, e->line, 0u);
            return rt;
        }
        return NULL;
    }
    if (cf != NULL) { return cf->ret_type; }
    return infer_builtin_mono(ctx, e, atys);
}

static TypeRef *rewrite_field_or_idx(MonoCtx *ctx, Expr *e, MonoEnv *menv, uint32_t d) {
    if (e->kind == EX_FIELD) {
        TypeRef *bt = rewrite_expr(ctx, e->u.field.base, menv, NULL, d + 1u);
        if (bt == NULL) { return NULL; }
        bool is_wv = strcmp(bt->name, "WireView") == 0 && bt->arg0 != NULL;
        const StructDef *sd = find_struct_def(ctx->prog, is_wv ? bt->arg0->name : bt->name);
        if (sd == NULL) { return NULL; }
        for (uint32_t i = 0u; i < sd->field_count; i++) {
            if (strcmp(sd->fields[i].name, e->u.field.field_name) == 0) {
                TypeRef *ft = sd->fields[i].type_ref;
                if (is_storage_width_type(ft)) { return type_make(ctx->arena, "Int", NULL, NULL); }
                if (is_wv) { return type_make(ctx->arena, "WireView", ft, bt->arg1); }
                return ft;
            }
        }
        return NULL;
    }
    if (e->kind == EX_INDEX) {
        TypeRef *bt = rewrite_expr(ctx, e->u.index_expr.base, menv, NULL, d + 1u);
        (void)rewrite_expr(ctx, e->u.index_expr.index, menv, NULL, d + 1u);
        if (bt != NULL && (strcmp(bt->name, "List") == 0 || strcmp(bt->name, "Arena") == 0 ||
                           strcmp(bt->name, "FrozenArena") == 0)) {
            return bt->arg0;
        }
        return type_make(ctx->arena, "Int", NULL, NULL);
    }
    TypeRef *bt = rewrite_expr(ctx, e->u.subslice.base, menv, NULL, d + 1u);
    (void)rewrite_expr(ctx, e->u.subslice.start, menv, NULL, d + 1u);
    (void)rewrite_expr(ctx, e->u.subslice.end, menv, NULL, d + 1u);
    TypeRef *reg = (bt != NULL && strcmp(bt->name, "Slice") == 0 && bt->arg0 != NULL)
                       ? bt->arg0 : type_make(ctx->arena, "r", NULL, NULL);
    return type_make(ctx->arena, "Slice", reg, NULL);
}

static TypeRef *rewrite_when_or_iso(MonoCtx *ctx, Expr *e, MonoEnv *menv,
                                    TypeRef *exp_ty, uint32_t d) {
    if (e->kind == EX_WHEN) {
        for (uint32_t i = 0u; i < e->u.when_ex.arm_count; i++) {
            MonoEnv sub = *menv;
            WhenArm *arm = &e->u.when_ex.arms[i];
            for (uint32_t k = 0u; k < arm->cown_count; k++) {
                TypeRef *ct = menv_find(menv, arm->cowns[k]);
                if (ct != NULL && strcmp(ct->name, "Cown") == 0 && ct->arg0 != NULL) {
                    menv_push(&sub, arm->cowns[k], ct->arg0);
                }
            }
            rewrite_block(ctx, arm->body, arm->body_count, &sub, exp_ty, d + 1u);
        }
        return exp_ty;
    }
    MonoEnv sub = *menv;
    TypeRef *inner_exp = (exp_ty != NULL && strcmp(exp_ty->name, "Result") == 0)
                             ? exp_ty->arg0 : NULL;
    rewrite_block(ctx, e->u.isolate_ex.body, e->u.isolate_ex.body_count, &sub, inner_exp, d + 1u);
    return exp_ty;
}

static TypeRef *rewrite_expr(MonoCtx *ctx, Expr *e, MonoEnv *menv, TypeRef *exp_ty, uint32_t d) {
    if (e == NULL || d >= RAIN_AST_DEPTH_MAX) { return NULL; }
    if (e->kind == EX_INT) { return type_make(ctx->arena, "Int", NULL, NULL); }
    if (e->kind == EX_BOOL) { return type_make(ctx->arena, "Bool", NULL, NULL); }
    if (e->kind == EX_UNIT) { return type_make(ctx->arena, "Unit", NULL, NULL); }
    if (e->kind == EX_STR) { return type_make(ctx->arena, "Bytes", NULL, NULL); }
    if (e->kind == EX_TYPE_ARG) {
        if (e->type_arg_ref != NULL) {
            rewrite_type(ctx, e->type_arg_ref, e->line, 0u);
            strncpy(e->u.type_arg_name, e->type_arg_ref->name, RAIN_IDENT_LEN_MAX - 1u);
            e->u.type_arg_name[RAIN_IDENT_LEN_MAX - 1u] = '\0';
        }
        const ConstDef *cd = find_const_def(ctx->prog, e->u.type_arg_name);
        return cd != NULL ? cd->type_ref : NULL;
    }
    if (e->kind == EX_VAR) {
        TypeRef *vt = menv_find(menv, e->u.var_name);
        if (vt != NULL) { return vt; }
        const ConstDef *cd = find_const_def(ctx->prog, e->u.var_name);
        return cd != NULL ? cd->type_ref : NULL;
    }
    if (e->kind == EX_FIELD || e->kind == EX_INDEX || e->kind == EX_SUBSLICE) {
        return rewrite_field_or_idx(ctx, e, menv, d);
    }
    if (e->kind == EX_UNARY) {
        return rewrite_expr(ctx, e->u.unary.operand, menv, NULL, d + 1u);
    }
    if (e->kind == EX_BINARY) {
        (void)rewrite_expr(ctx, e->u.binary.lhs, menv, NULL, d + 1u);
        (void)rewrite_expr(ctx, e->u.binary.rhs, menv, NULL, d + 1u);
        TokKind op = e->u.binary.op;
        if (op == TK_EQEQ || op == TK_BANGEQ || op == TK_LT || op == TK_GT ||
            op == TK_LE || op == TK_GE || op == TK_AND || op == TK_OR) {
            return type_make(ctx->arena, "Bool", NULL, NULL);
        }
        return type_make(ctx->arena, "Int", NULL, NULL);
    }
    if (e->kind == EX_TRY) {
        TypeRef *it = rewrite_expr(ctx, e->u.wrap.inner, menv, NULL, d + 1u);
        return (it != NULL && strcmp(it->name, "Result") == 0) ? it->arg0 : NULL;
    }
    if (e->kind == EX_OK || e->kind == EX_ERR) {
        TypeRef *sub_exp = (exp_ty != NULL && strcmp(exp_ty->name, "Result") == 0)
                               ? (e->kind == EX_OK ? exp_ty->arg0 : exp_ty->arg1) : NULL;
        (void)rewrite_expr(ctx, e->u.wrap.inner, menv, sub_exp, d + 1u);
        return exp_ty;
    }
    if (e->kind == EX_STRUCT_LIT) { return rewrite_struct_lit(ctx, e, menv, exp_ty, d); }
    if (e->kind == EX_ENUM_LIT) { return rewrite_enum_lit(ctx, e, menv, exp_ty, d); }
    if (e->kind == EX_CALL) { return rewrite_call_expr(ctx, e, menv, exp_ty, d); }
    if (e->kind == EX_WHEN || e->kind == EX_ISOLATE) {
        return rewrite_when_or_iso(ctx, e, menv, exp_ty, d);
    }
    return NULL;
}

static void rewrite_match_stmt(MonoCtx *ctx, Stmt *st, MonoEnv *menv,
                               TypeRef *fn_ret, uint32_t d) {
    TypeRef *sct = rewrite_expr(ctx, st->u.match_st.scrutinee, menv, NULL, d + 1u);
    const EnumDef *ed = sct != NULL ? find_enum_def(ctx->prog, sct->name) : NULL;
    for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
        MatchArm *arm = &st->u.match_st.arms[i];
        MonoEnv sub = *menv;
        if (arm->kind == PAT_ENUM && ed != NULL) {
            if (ed->gen_base[0] != '\0' && strcmp(arm->enum_name, ed->gen_base) == 0) {
                strcpy(arm->enum_name, ed->name);
            }
            for (uint32_t v = 0u; v < ed->variant_count; v++) {
                if (strcmp(ed->variants[v].name, arm->variant_name) == 0) {
                    for (uint32_t b = 0u; b < arm->bind_count && b < ed->variants[v].field_count;
                         b++) {
                        if (!arm->is_discard[b]) {
                            menv_push(&sub, arm->binds[b], ed->variants[v].fields[b]);
                        }
                    }
                    break;
                }
            }
        } else if ((arm->kind == PAT_OK || arm->kind == PAT_ERR) && sct != NULL &&
                   strcmp(sct->name, "Result") == 0 && !arm->is_discard[0]) {
            menv_push(&sub, arm->binds[0], arm->kind == PAT_OK ? sct->arg0 : sct->arg1);
        }
        rewrite_block(ctx, arm->body, arm->body_count, &sub, fn_ret, d + 1u);
    }
}

static void rewrite_unpack_stmt(MonoCtx *ctx, Stmt *st, MonoEnv *menv, uint32_t d) {
    for (uint32_t i = 0u; i < st->u.unpack_st.type_arg_count; i++) {
        rewrite_type(ctx, st->u.unpack_st.type_args[i], st->line, 0u);
    }
    TypeRef *it = rewrite_expr(ctx, st->u.unpack_st.init, menv, NULL, d + 1u);
    const StructDef *gs = find_gen_struct(ctx, st->u.unpack_st.struct_name);
    if (gs != NULL) {
        char mname[RAIN_IDENT_LEN_MAX] = "";
        if (st->u.unpack_st.type_arg_count == gs->type_param_count) {
            if (instantiate_struct(ctx, gs, st->u.unpack_st.type_args, gs->type_param_count,
                                   mname, st->line)) {
                strcpy(st->u.unpack_st.struct_name, mname);
                st->u.unpack_st.type_arg_count = 0u;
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
                TypeRef *ft = sd->fields[k].type_ref;
                if (is_storage_width_type(ft)) { ft = type_make(ctx->arena, "Int", NULL, NULL); }
                menv_push(menv, st->u.unpack_st.binds[i].bind_name, ft);
                break;
            }
        }
    }
}

static void rewrite_stmt_extra(MonoCtx *ctx, Stmt *st, MonoEnv *menv,
                               TypeRef *fn_ret, uint32_t d) {
    if (st->kind == ST_WITH) {
        TypeRef *it = rewrite_expr(ctx, st->u.with_st.init, menv, NULL, d + 1u);
        MonoEnv sub = *menv;
        menv_push(&sub, st->u.with_st.name, it);
        rewrite_block(ctx, st->u.with_st.body, st->u.with_st.body_count, &sub, fn_ret, d + 1u);
    } else if (st->kind == ST_WITH_COWN) {
        TypeRef *it = rewrite_expr(ctx, st->u.with_cown_st.init, menv, NULL, d + 1u);
        MonoEnv sub = *menv;
        if (it != NULL) {
            menv_push(&sub, st->u.with_cown_st.name, type_make(ctx->arena, "Cown", it, NULL));
        }
        rewrite_block(ctx, st->u.with_cown_st.body, st->u.with_cown_st.body_count,
                      &sub, fn_ret, d + 1u);
    } else if (st->kind == ST_WHEN) {
        for (uint32_t i = 0u; i < st->u.when_st.arm_count; i++) {
            MonoEnv sub = *menv;
            WhenArm *arm = &st->u.when_st.arms[i];
            for (uint32_t k = 0u; k < arm->cown_count; k++) {
                TypeRef *ct = menv_find(menv, arm->cowns[k]);
                if (ct != NULL && strcmp(ct->name, "Cown") == 0 && ct->arg0 != NULL) {
                    menv_push(&sub, arm->cowns[k], ct->arg0);
                }
            }
            rewrite_block(ctx, arm->body, arm->body_count, &sub, fn_ret, d + 1u);
        }
    } else if (st->kind == ST_SCOPE) {
        for (uint32_t i = 0u; i < st->u.scope_st.spawn_count; i++) {
            MonoEnv sub = *menv;
            rewrite_block(ctx, st->u.scope_st.spawns[i].body,
                          st->u.scope_st.spawns[i].body_count, &sub, fn_ret, d + 1u);
        }
    } else if (st->kind == ST_HANDLE) {
        MonoEnv sub = *menv;
        rewrite_block(ctx, st->u.handle_st.body, st->u.handle_st.body_count, &sub, fn_ret, d + 1u);
    } else if (st->kind == ST_CALL) {
        (void)rewrite_expr(ctx, st->u.call_st.call_expr, menv, NULL, d + 1u);
    }
}

static void rewrite_block(MonoCtx *ctx, Stmt **stmts, uint32_t count, MonoEnv *menv,
                          TypeRef *fn_ret, uint32_t depth) {
    if (depth >= RAIN_AST_DEPTH_MAX) { return; }
    for (uint32_t i = 0u; i < count; i++) {
        Stmt *st = stmts[i];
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
            (void)rewrite_expr(ctx, st->u.ret_st.value, menv, fn_ret, depth + 1u);
        } else if (st->kind == ST_YIELD) {
            (void)rewrite_expr(ctx, st->u.yield_st.value, menv, fn_ret, depth + 1u);
        } else if (st->kind == ST_IF) {
            (void)rewrite_expr(ctx, st->u.if_st.cond, menv, NULL, depth + 1u);
            MonoEnv tenv = *menv;
            MonoEnv eenv = *menv;
            rewrite_block(ctx, st->u.if_st.then_stmts, st->u.if_st.then_count,
                          &tenv, fn_ret, depth + 1u);
            rewrite_block(ctx, st->u.if_st.else_stmts, st->u.if_st.else_count,
                          &eenv, fn_ret, depth + 1u);
        } else if (st->kind == ST_WHILE) {
            (void)rewrite_expr(ctx, st->u.while_st.cond, menv, NULL, depth + 1u);
            MonoEnv benv = *menv;
            rewrite_block(ctx, st->u.while_st.body, st->u.while_st.body_count,
                          &benv, fn_ret, depth + 1u);
        } else if (st->kind == ST_MATCH) {
            rewrite_match_stmt(ctx, st, menv, fn_ret, depth);
        } else {
            rewrite_stmt_extra(ctx, st, menv, fn_ret, depth);
        }
    }
}

static void partition_generics(MonoCtx *ctx) {
    Program *p = ctx->prog;
    uint32_t sout = 0u;
    for (uint32_t i = 0u; i < p->struct_count; i++) {
        if (p->structs[i].type_param_count > 0u) {
            if (p->structs[i].wire_endian != WIRE_NONE) {
                diag_add(ctx->dl, "R303", p->structs[i].line, 1u,
                         "wire structs cannot have generic type parameters",
                         "use concrete fixed-width wire structs");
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
            ctx->gen_enums[ctx->gen_enum_count++] = p->enums[i];
        } else {
            p->enums[eout++] = p->enums[i];
        }
    }
    p->enum_count = eout;
    uint32_t fout = 0u;
    for (uint32_t i = 0u; i < p->fn_count; i++) {
        if (p->fns[i].type_param_count > 0u) {
            ctx->gen_fns[ctx->gen_fn_count++] = p->fns[i];
        } else {
            p->fns[fout++] = p->fns[i];
        }
    }
    p->fn_count = fout;
}

static void mono_pass_once(MonoCtx *ctx) {
    Program *p = ctx->prog;
    uint32_t sc = p->struct_count;
    for (uint32_t i = 0u; i < sc; i++) {
        for (uint32_t f = 0u; f < p->structs[i].field_count; f++) {
            rewrite_type(ctx, p->structs[i].fields[f].type_ref, p->structs[i].fields[f].line, 0u);
        }
    }
    uint32_t ec = p->enum_count;
    for (uint32_t i = 0u; i < ec; i++) {
        for (uint32_t v = 0u; v < p->enums[i].variant_count; v++) {
            for (uint32_t f = 0u; f < p->enums[i].variants[v].field_count; f++) {
                rewrite_type(ctx, p->enums[i].variants[v].fields[f],
                             p->enums[i].variants[v].line, 0u);
            }
        }
    }
    for (uint32_t i = 0u; i < p->const_count; i++) {
        rewrite_type(ctx, p->consts[i].type_ref, p->consts[i].line, 0u);
        MonoEnv menv;
        memset(&menv, 0, sizeof(menv));
        (void)rewrite_expr(ctx, p->consts[i].init, &menv, p->consts[i].type_ref, 0u);
    }
    uint32_t fc = p->fn_count;
    for (uint32_t i = 0u; i < fc; i++) {
        FnDef *fn = &p->fns[i];
        MonoEnv menv;
        memset(&menv, 0, sizeof(menv));
        for (uint32_t k = 0u; k < fn->param_count; k++) {
            rewrite_type(ctx, fn->params[k].type_ref, fn->params[k].line, 0u);
            menv_push(&menv, fn->params[k].name, fn->params[k].type_ref);
        }
        rewrite_type(ctx, fn->ret_type, fn->line, 0u);
        if (!fn->is_extern) {
            rewrite_block(ctx, fn->body, fn->body_count, &menv, fn->ret_type, 0u);
        }
    }
    TypeRef *test_ret = type_make(ctx->arena, "Result", type_make(ctx->arena, "Unit", NULL, NULL),
                                  type_make(ctx->arena, "Int", NULL, NULL));
    for (uint32_t i = 0u; i < p->test_count; i++) {
        MonoEnv menv;
        memset(&menv, 0, sizeof(menv));
        rewrite_block(ctx, p->tests[i].body, p->tests[i].body_count, &menv, test_ret, 0u);
    }
}

static void ensure_decl_capacity(RainArena *arena, Program *prog) {
    StructDef *sb = (StructDef *)arena_alloc(arena, sizeof(StructDef) * RAIN_DECL_COUNT_MAX);
    if (prog->struct_count > 0u) {
        memcpy(sb, prog->structs, sizeof(StructDef) * (size_t)prog->struct_count);
    }
    prog->structs = sb;
    EnumDef *eb = (EnumDef *)arena_alloc(arena, sizeof(EnumDef) * RAIN_DECL_COUNT_MAX);
    if (prog->enum_count > 0u) {
        memcpy(eb, prog->enums, sizeof(EnumDef) * (size_t)prog->enum_count);
    }
    prog->enums = eb;
    FnDef *fb = (FnDef *)arena_alloc(arena, sizeof(FnDef) * RAIN_DECL_COUNT_MAX);
    if (prog->fn_count > 0u) {
        memcpy(fb, prog->fns, sizeof(FnDef) * (size_t)prog->fn_count);
    }
    prog->fns = fb;
}

void monomorphize_program(RainArena *arena, Program *prog, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(dl != NULL);
    ensure_decl_capacity(arena, prog);
    MonoCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.arena = arena;
    ctx.prog = prog;
    ctx.dl = dl;
    ctx.gen_structs = (StructDef *)arena_alloc(arena, sizeof(StructDef) * RAIN_DECL_COUNT_MAX);
    ctx.gen_enums = (EnumDef *)arena_alloc(arena, sizeof(EnumDef) * RAIN_DECL_COUNT_MAX);
    ctx.gen_fns = (FnDef *)arena_alloc(arena, sizeof(FnDef) * RAIN_DECL_COUNT_MAX);
    partition_generics(&ctx);
    if (ctx.gen_struct_count == 0u && ctx.gen_enum_count == 0u && ctx.gen_fn_count == 0u) {
        return;
    }
    for (uint32_t iter = 0u; iter < 64u && dl->count == 0u; iter++) {
        ctx.changed = false;
        mono_pass_once(&ctx);
        if (!ctx.changed) { break; }
    }
}
