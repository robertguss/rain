#include "check_int.h"
#include <stdio.h>
#include <string.h>

static bool eval_const_int(const Program *prog, const Expr *e, int64_t *out) {
    if (e == NULL) { return false; }
    if (e->kind == EX_INT) { *out = e->u.int_value; return true; }
    if (e->kind == EX_TYPE_ARG || e->kind == EX_VAR) {
        const char *nm = (e->kind == EX_TYPE_ARG) ? e->u.type_arg_name : e->u.var_name;
        const ConstDef *cd = find_const_def(prog, nm);
        if (cd != NULL && cd->has_const_val && type_eq(cd->type_ref, &TY_INT)) {
            *out = cd->int_val;
            return true;
        }
        return false;
    }
    if (e->kind == EX_UNARY) {
        int64_t v = 0;
        if (!eval_const_int(prog, e->u.unary.operand, &v)) { return false; }
        if (e->u.unary.op == TK_MINUS) {
            if (v == INT64_MIN) { return false; }
            *out = -v;
            return true;
        }
        if (e->u.unary.op == TK_TILDE) {
            *out = (int64_t)(~(uint64_t)v);
            return true;
        }
        return false;
    }
    if (e->kind == EX_BINARY) {
        int64_t a = 0;
        int64_t b = 0;
        if (!eval_const_int(prog, e->u.binary.lhs, &a) ||
            !eval_const_int(prog, e->u.binary.rhs, &b)) {
            return false;
        }
        TokKind op = e->u.binary.op;
        if (op == TK_PLUS || op == TK_PLUS_WRAP) {
            *out = (int64_t)((uint64_t)a + (uint64_t)b);
            return op == TK_PLUS_WRAP || !__builtin_add_overflow(a, b, out);
        }
        if (op == TK_MINUS || op == TK_MINUS_WRAP) {
            *out = (int64_t)((uint64_t)a - (uint64_t)b);
            return op == TK_MINUS_WRAP || !__builtin_sub_overflow(a, b, out);
        }
        if (op == TK_STAR || op == TK_STAR_WRAP) {
            *out = (int64_t)((uint64_t)a * (uint64_t)b);
            return op == TK_STAR_WRAP || !__builtin_mul_overflow(a, b, out);
        }
        if (op == TK_AMP) { *out = (int64_t)((uint64_t)a & (uint64_t)b); return true; }
        if (op == TK_PIPE) { *out = (int64_t)((uint64_t)a | (uint64_t)b); return true; }
        if (op == TK_CARET) { *out = (int64_t)((uint64_t)a ^ (uint64_t)b); return true; }
        if (op == TK_SHL) {
            *out = (b < 0 || b >= 64) ? 0 : (int64_t)((uint64_t)a << (uint32_t)b);
            return true;
        }
        if (op == TK_SHR) {
            if (b < 0 || b >= 64) { *out = (a < 0) ? -1 : 0; return true; }
            uint64_t u = (uint64_t)a >> (uint32_t)b;
            if (a < 0 && b > 0) { u |= (~0ULL << (64u - (uint32_t)b)); }
            *out = (int64_t)u;
            return true;
        }
    }
    return false;
}

void check_consts(Checker *ck) {
    assert(ck != NULL);
    for (uint32_t i = 0u; i < ck->prog->const_count; i++) {
        ConstDef *cd = &ck->prog->consts[i];
        Env empty;
        empty.count = 0u;
        TypeRef *it = check_expr(ck, cd->init, &empty, &TY_UNIT, 0u, MODE_READ);
        if (!type_assignable(it, cd->type_ref)) {
            diag_add(ck->dl, "R303", cd->line, 1u, "const initializer type mismatch",
                     "match declared const type");
            continue;
        }
        if (type_eq(cd->type_ref, &TY_INT)) {
            if (eval_const_int(ck->prog, cd->init, &cd->int_val)) {
                cd->has_const_val = true;
            } else {
                diag_add(ck->dl, "R303", cd->line, 1u,
                         "Int const must be a compile-time constant expression",
                         "use integer/char literals, consts, and constant arithmetic");
            }
        } else if (type_eq(cd->type_ref, &TY_BOOL) && cd->init->kind == EX_BOOL) {
            cd->bool_val = cd->init->u.bool_value;
            cd->has_const_val = true;
        } else if (type_eq(cd->type_ref, &TY_BYTES) && cd->init->kind == EX_STR) {
            cd->has_const_val = true;
        } else if (strcmp(cd->type_ref->name, "Slice") == 0 && cd->type_ref->arg0 != NULL &&
                   strcmp(cd->type_ref->arg0->name, "static") == 0 &&
                   cd->init->kind == EX_CALL && strcmp(cd->init->u.call.callee, "str_slice") == 0) {
            cd->has_const_val = true;
        } else {
            diag_add(ck->dl, "R303", cd->line, 1u,
                     "unsupported const type or non-constant initializer",
                     "const supports Int, Bool, Bytes, or Slice(static) literals");
        }
    }
}

TypeRef *check_expr_enum_lit(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const EnumDef *ed = find_enum_def(ck->prog, e->u.elit.enum_name);
    if (ed == NULL) {
        char msg[160];
        snprintf(msg, sizeof(msg), "unknown enum '%s'", e->u.elit.enum_name);
        diag_add(ck->dl, "R307", e->line, e->col, msg, "declare enum before constructing it");
        return &TY_UNIT;
    }
    const VariantDef *vd = NULL;
    for (uint32_t i = 0u; i < ed->variant_count; i++) {
        if (strcmp(ed->variants[i].name, e->u.elit.variant_name) == 0) {
            vd = &ed->variants[i];
            e->u.elit.variant_index = i;
            break;
        }
    }
    if (vd == NULL) {
        char msg[180];
        snprintf(msg, sizeof(msg), "enum '%s' has no variant '%s'",
                 ed->name, e->u.elit.variant_name);
        diag_add(ck->dl, "R305", e->line, e->col, msg, "check variant name spelling");
        return type_make(ck->arena, ed->name, NULL, NULL);
    }
    if (e->u.elit.arg_count != vd->field_count) {
        diag_add(ck->dl, "R309", e->line, e->col, "enum variant payload count mismatch",
                 "pass exact number of fields declared by variant");
    }
    uint32_t n = e->u.elit.arg_count < vd->field_count ? e->u.elit.arg_count : vd->field_count;
    for (uint32_t i = 0u; i < n; i++) {
        TypeRef *at = check_expr(ck, e->u.elit.args[i], env, ret_ty, effs, MODE_TAKE);
        if (!type_assignable(at, vd->fields[i])) {
            diag_add(ck->dl, "R303", e->u.elit.args[i]->line, e->u.elit.args[i]->col,
                     "enum variant payload type mismatch", "pass matching payload type");
        }
    }
    return type_make(ck->arena, ed->name, NULL, NULL);
}

static TypeRef *check_lvalue_arena_index(Checker *ck, Expr *lhs, TypeRef *bt,
                                         TypeRef *it, Env *env) {
    char areg[RAIN_IDENT_LEN_MAX] = "@tmp";
    if (lhs->u.index_expr.base->kind == EX_VAR) {
        VarBind *vb = env_find(env, lhs->u.index_expr.base->u.var_name);
        if (vb != NULL) {
            if (vb->arena_removed) {
                diag_add(ck->dl, "R109", lhs->line, lhs->col,
                         "cannot infallibly mutate Arena after arena_remove",
                         "use Pool(T) for removable slabs");
            }
            vb->arena_infallible = true;
            owner_region_for_var(vb, areg);
        }
    }
    if (strcmp(it->name, "Handle") != 0 || it->arg0 == NULL || it->arg1 == NULL ||
        !type_eq(it->arg0, bt->arg0) || strcmp(it->arg1->name, areg) != 0) {
        diag_add(ck->dl, "R109", lhs->line, lhs->col,
                 "invalid or cross-arena Handle in arena[h] assignment",
                 "pass a Handle(T, r) belonging to this exact Arena");
    }
    lhs->resolved_type = bt->arg0;
    return bt->arg0;
}

static TypeRef *check_lvalue_type(Checker *ck, Expr *lhs, Env *env,
                                  TypeRef *ret_ty, uint32_t effs) {
    if (lhs->kind == EX_VAR) {
        VarBind *b = env_find(env, lhs->u.var_name);
        lhs->resolved_type = (b != NULL) ? b->type_ref : &TY_UNIT;
        return lhs->resolved_type;
    }
    if (lhs->kind == EX_FIELD) {
        TypeRef *bt = check_lvalue_type(ck, lhs->u.field.base, env, ret_ty, effs);
        const StructDef *sd = find_struct_def(ck->prog, bt->name);
        if (sd == NULL) {
            diag_add(ck->dl, "R305", lhs->line, lhs->col, "field assignment on non-struct",
                     "assign fields only on struct variables");
            lhs->resolved_type = &TY_UNIT;
            return &TY_UNIT;
        }
        for (uint32_t i = 0u; i < sd->field_count; i++) {
            if (strcmp(sd->fields[i].name, lhs->u.field.field_name) == 0) {
                lhs->resolved_type = sd->fields[i].type_ref;
                return lhs->resolved_type;
            }
        }
        diag_add(ck->dl, "R305", lhs->line, lhs->col, "unknown struct field in assignment",
                 "check field name spelling");
        lhs->resolved_type = &TY_UNIT;
        return &TY_UNIT;
    }
    if (lhs->kind == EX_INDEX) {
        TypeRef *bt = check_lvalue_type(ck, lhs->u.index_expr.base, env, ret_ty, effs);
        TypeRef *it = check_expr(ck, lhs->u.index_expr.index, env, ret_ty, effs, MODE_READ);
        if (strcmp(bt->name, "Arena") == 0 && bt->arg0 != NULL) {
            return check_lvalue_arena_index(ck, lhs, bt, it, env);
        }
        if (!type_eq(it, &TY_INT)) {
            diag_add(ck->dl, "R303", lhs->line, lhs->col, "index assignment requires Int index",
                     "pass an Int index");
        }
        if (strcmp(bt->name, "List") == 0 && bt->arg0 != NULL) {
            lhs->resolved_type = bt->arg0;
            return bt->arg0;
        }
        if (strcmp(bt->name, "ByteBuf") == 0 || strcmp(bt->name, "Bytes") == 0) {
            lhs->resolved_type = &TY_INT;
            return &TY_INT;
        }
        diag_add(ck->dl, "R302", lhs->line, lhs->col,
                 "cannot assign through index on immutable or non-indexable type",
                 "mutate only var/inout List(T), Arena(T), ByteBuf, or Bytes");
        lhs->resolved_type = &TY_UNIT;
        return &TY_UNIT;
    }
    lhs->resolved_type = &TY_UNIT;
    return &TY_UNIT;
}

void check_stmt_assign_v02(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty, uint32_t effs) {
    Expr *lhs = st->u.assign_st.lhs;
    const char *root = expr_root_var(lhs);
    VarBind *b = (root != NULL) ? env_find(env, root) : NULL;
    if (b == NULL) {
        diag_add(ck->dl, "R301", st->line, st->col, "assignment to unknown variable",
                 "declare with 'var' first");
        return;
    }
    if (ck->spawn_depth > 0u && b->scope_depth < ck->spawn_min_scope) {
        diag_add(ck->dl, "R604", st->line, st->col,
                 "cannot assign unlisted outer variable inside spawn",
                 "add 'var name' to spawn [...] capture list");
        return;
    }
    if (ck->when_depth > 0u && b->scope_depth < ck->when_min_scope) {
        diag_add(ck->dl, "R601", st->line, st->col,
                 "cannot assign to outer variable inside when block",
                 "only mutate cowns listed in when(...) or locals declared inside when");
        return;
    }
    if (!b->is_mut && !(b->is_param && b->param_mode == MODE_INOUT)) {
        diag_add(ck->dl, "R302", st->line, st->col, "cannot assign to immutable binding",
                 "declare binding with 'var' or pass as 'inout'");
    }
    if (lhs->kind != EX_VAR && b->moved) {
        diag_add(ck->dl, "R206", st->line, st->col, "cannot mutate field/element of moved value",
                 "avoid mutating a variable after moving it");
    }
    if (lhs->kind == EX_VAR && b->is_linear && !b->moved) {
        diag_add(ck->dl, "R202", st->line, st->col, "cannot overwrite unconsumed linear",
                 "consume linear value before reassigning");
    }
    check_owner_lock(ck, env, b->name, false, lhs->kind == EX_VAR, st->line, st->col);
    TypeRef *lt = check_lvalue_type(ck, lhs, env, ret_ty, effs);
    if (lhs->kind != EX_VAR && type_is_linear(ck->prog, lt, 0u)) {
        diag_add(ck->dl, "R202", st->line, st->col, "cannot overwrite linear field in place",
                 "destructure the struct to consume its linear field explicitly");
    }
    bool is_compound = (st->u.assign_st.op != TK_EQ);
    TypeRef *rt = check_expr(ck, st->u.assign_st.value, env, ret_ty, effs,
                             is_compound ? MODE_READ : MODE_TAKE);
    if (is_compound) {
        if (!type_eq(lt, &TY_INT) || !type_eq(rt, &TY_INT)) {
            diag_add(ck->dl, "R303", st->line, st->col,
                     "compound assignment requires Int target and Int value",
                     "use +=, -=, +%=, or -%= only on Int lvalues");
        }
        return;
    }
    char new_owner[RAIN_IDENT_LEN_MAX];
    resolve_borrow_owner(ck->prog, env, rt, new_owner);
    if (new_owner[0] != '\0') {
        VarBind *ob = env_find(env, new_owner);
        if (ob != NULL && ob->scope_depth > b->scope_depth) {
            diag_add(ck->dl, "R101", st->line, st->col,
                     "region escape: borrowed value outlives its owner",
                     "keep view/handle within owner's lexical block");
            return;
        }
    }
    if (!type_assignable(rt, lt)) {
        diag_add(ck->dl, "R303", st->line, st->col, "assignment type mismatch",
                 "assign value of identical type");
    }
    if (lhs->kind == EX_VAR) { b->moved = false; }
}

void check_stmt_defer(Checker *ck, Stmt *st, Env *env, uint32_t effs, uint32_t scope_depth) {
    VarBind *bind = env_find(env, st->u.defer_st.close_arg);
    if (bind == NULL) {
        diag_add(ck->dl, "R301", st->line, st->col, "unknown variable in defer",
                 "bind resource with let/var before defer");
        return;
    }
    if (bind->moved) {
        diag_add(ck->dl, "R206", st->line, st->col, "cannot defer already-moved resource",
                 "place defer immediately after acquiring resource");
        return;
    }
    if (bind->is_managed) {
        diag_add(ck->dl, "R205", st->line, st->col, "resource is already managed by with/defer",
                 "do not register two closers for the same resource");
        return;
    }
    if (bind->scope_depth != scope_depth) {
        diag_add(ck->dl, "R204", st->line, st->col,
                 "defer must target a variable declared in the same block",
                 "place defer directly in the block that owns the variable");
        return;
    }
    bool missing_net = false;
    bool is_builtin = match_builtin_with_closer(st->u.defer_st.close_mod,
                                                st->u.defer_st.close_fn,
                                                bind->type_ref, effs, &missing_net);
    if (is_builtin && missing_net) {
        diag_add(ck->dl, "R501", st->line, st->col, "defer close fn requires 'Net' effect",
                 "add 'with Net' or wrap in 'handle Net with ...'");
    } else if (is_builtin && ck->when_depth > 0u &&
               (strcmp(st->u.defer_st.close_fn, "tcp_close_listener") == 0 ||
                strcmp(st->u.defer_st.close_fn, "tcp_close_stream") == 0)) {
        diag_add(ck->dl, "R606", st->line, st->col, "cannot defer TCP close inside 'when'",
                 "manage TCP sockets outside 'when' blocks");
    } else if (!is_builtin) {
        const FnDef *cfn = find_fn_def(ck->prog, st->u.defer_st.close_mod,
                                       st->u.defer_st.close_fn);
        bool valid = cfn != NULL && cfn->param_count == 1u &&
                     cfn->params[0].mode == MODE_TAKE &&
                     type_eq(cfn->params[0].type_ref, bind->type_ref);
        if (!valid) {
            diag_add(ck->dl, "R204", st->line, st->col, "invalid close function in defer",
                     "defer close function must take 1 'take' parameter of the resource type");
        } else if ((cfn->effects & ~effs) != 0u) {
            diag_add(ck->dl, "R501", st->line, st->col, "defer close fn requires unhandled effect",
                     "add required effect(s) to caller or wrap in 'handle'");
        } else if (ck->when_depth > 0u && cfn->uses_cown_sync) {
            diag_add(ck->dl, "R606", st->line, st->col,
                     "cannot defer close fn with cown sync or blocking I/O inside 'when'",
                     "move resource management outside 'when'");
        }
    }
    bind->is_managed = true;
    st->u.defer_st.arg_type = bind->type_ref;
}

typedef struct {
    bool seen_var[RAIN_VARIANT_COUNT_MAX];
    bool seen_ok;
    bool seen_err;
    bool seen_true;
    bool seen_false;
    bool has_wild;
} MatchCov;

static void check_match_enum_pat(Checker *ck, MatchArm *arm, const TypeRef *sty,
                                 Env *aenv, MatchCov *cov, uint32_t scope_depth) {
    const EnumDef *ed = find_enum_def(ck->prog, sty->name);
    if (ed == NULL || strcmp(ed->name, arm->enum_name) != 0) {
        diag_add(ck->dl, "R303", arm->line, 1u, "enum pattern mismatches match scrutinee type",
                 "match variants of the scrutinee enum");
        return;
    }
    const VariantDef *vd = NULL;
    for (uint32_t v = 0u; v < ed->variant_count; v++) {
        if (strcmp(ed->variants[v].name, arm->variant_name) == 0) {
            vd = &ed->variants[v];
            arm->variant_index = v;
            if (cov->seen_var[v]) {
                diag_add(ck->dl, "R312", arm->line, 1u, "duplicate enum match arm", "remove arm");
            }
            cov->seen_var[v] = true;
            break;
        }
    }
    if (vd == NULL) {
        diag_add(ck->dl, "R305", arm->line, 1u, "unknown enum variant in match", "check spelling");
        return;
    }
    if (arm->bind_count != vd->field_count) {
        diag_add(ck->dl, "R309", arm->line, 1u, "match pattern field count mismatch",
                 "bind or discard each variant payload field");
    }
    uint32_t n = arm->bind_count < vd->field_count ? arm->bind_count : vd->field_count;
    for (uint32_t k = 0u; k < n; k++) {
        arm->bind_types[k] = vd->fields[k];
        if (arm->is_discard[k]) {
            if (type_is_linear(ck->prog, vd->fields[k], 0u)) {
                diag_add(ck->dl, "R201", arm->line, 1u, "cannot discard linear enum payload",
                         "bind and consume the linear field");
            }
        } else {
            VarBind nb = make_local_bind(ck->prog, aenv, arm->binds[k], vd->fields[k],
                                         false, false, scope_depth + 1u);
            env_push(ck, aenv, nb, arm->line);
        }
    }
}

static void check_match_arm_pat(Checker *ck, MatchArm *arm, const TypeRef *sty,
                                Env *aenv, MatchCov *cov, uint32_t scope_depth) {
    if (arm->kind == PAT_WILD) { cov->has_wild = true; return; }
    if (arm->kind == PAT_INT) {
        if (!type_eq(sty, &TY_INT)) {
            diag_add(ck->dl, "R303", arm->line, 1u, "Int pattern on non-Int match", "match Int");
        }
        return;
    }
    if (arm->kind == PAT_BOOL) {
        if (!type_eq(sty, &TY_BOOL)) {
            diag_add(ck->dl, "R303", arm->line, 1u, "Bool pattern on non-Bool match", "match Bool");
            return;
        }
        bool *slot = arm->bool_val ? &cov->seen_true : &cov->seen_false;
        if (*slot) {
            diag_add(ck->dl, "R312", arm->line, 1u, "duplicate Bool match arm", "remove arm");
        }
        *slot = true;
        return;
    }
    if (arm->kind == PAT_OK || arm->kind == PAT_ERR) {
        if (strcmp(sty->name, "Result") != 0 || sty->arg0 == NULL || sty->arg1 == NULL) {
            diag_add(ck->dl, "R303", arm->line, 1u,
                     "ok/err pattern requires Result", "match a Result(T, E)");
            return;
        }
        bool *slot = (arm->kind == PAT_OK) ? &cov->seen_ok : &cov->seen_err;
        if (*slot) { diag_add(ck->dl, "R312", arm->line, 1u, "duplicate Result arm", "remove"); }
        *slot = true;
        TypeRef *pt = (arm->kind == PAT_OK) ? sty->arg0 : sty->arg1;
        arm->bind_types[0] = pt;
        if (arm->is_discard[0]) {
            if (type_is_linear(ck->prog, pt, 0u)) {
                diag_add(ck->dl, "R201", arm->line, 1u, "cannot discard linear Result payload",
                         "bind and consume the linear payload");
            }
        } else {
            VarBind nb = make_local_bind(ck->prog, aenv, arm->binds[0], pt, false, false,
                                         scope_depth + 1u);
            env_push(ck, aenv, nb, arm->line);
        }
        return;
    }
    check_match_enum_pat(ck, arm, sty, aenv, cov, scope_depth);
}

static void check_match_exhaustive(Checker *ck, const Stmt *st, const TypeRef *sty,
                                   const MatchCov *cov) {
    if (cov->has_wild) { return; }
    if (strcmp(sty->name, "Result") == 0) {
        if (!cov->seen_ok || !cov->seen_err) {
            diag_add(ck->dl, "R312", st->line, st->col,
                     "non-exhaustive match on Result (must cover ok and err)",
                     "add missing ok(...)/err(...) arm or '_' wildcard");
        }
        return;
    }
    if (type_eq(sty, &TY_BOOL)) {
        if (!cov->seen_true || !cov->seen_false) {
            diag_add(ck->dl, "R312", st->line, st->col,
                     "non-exhaustive match on Bool", "cover both true and false or add '_'");
        }
        return;
    }
    const EnumDef *ed = find_enum_def(ck->prog, sty->name);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            if (!cov->seen_var[v]) {
                char msg[180];
                snprintf(msg, sizeof(msg), "non-exhaustive match on '%s': missing '%s.%s'",
                         ed->name, ed->name, ed->variants[v].name);
                diag_add(ck->dl, "R312", st->line, st->col, msg,
                         "add an arm for every variant or a '_' wildcard arm");
                return;
            }
        }
        return;
    }
    diag_add(ck->dl, "R312", st->line, st->col,
             "non-exhaustive match requires wildcard '_' arm", "add '_ => { ... }' arm");
}

bool check_stmt_match(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                      uint32_t effs, uint32_t scope_depth) {
    TypeRef *sty = check_expr(ck, st->u.match_st.scrutinee, env, ret_ty, effs, MODE_TAKE);
    MatchCov cov;
    memset(&cov, 0, sizeof(cov));
    bool all_ret = st->u.match_st.arm_count > 0u;
    bool has_ref = false;
    Env *ref_env = NULL;
    bool merged_moved[RAIN_ENV_COUNT_MAX];
    memset(merged_moved, 0, sizeof(merged_moved));
    for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
        MatchArm *arm = &st->u.match_st.arms[i];
        Env *aenv = env_clone(ck, env);
        check_match_arm_pat(ck, arm, sty, aenv, &cov, scope_depth);
        bool aret = check_block(ck, arm->body, arm->body_count, aenv, ret_ty, effs,
                                scope_depth + 1u);
        if (!aret) {
            all_ret = false;
            check_unconsumed_from(ck, aenv, env->count, arm->line, "match arm exit");
            if (!has_ref) {
                ref_env = aenv;
                has_ref = true;
            } else {
                for (uint32_t k = 0u; k < env->count; k++) {
                    if (env->items[k].is_linear &&
                        aenv->items[k].moved != ref_env->items[k].moved) {
                        diag_add(ck->dl, "R203", arm->line, 1u,
                                 "linear value consumed inconsistently across match arms",
                                 "consume linear values in all non-returning arms or none");
                    }
                }
            }
            for (uint32_t k = 0u; k < env->count; k++) {
                merged_moved[k] = merged_moved[k] || aenv->items[k].moved;
            }
        }
    }
    check_match_exhaustive(ck, st, sty, &cov);
    if (!all_ret && has_ref) {
        for (uint32_t k = 0u; k < env->count; k++) {
            env->items[k].moved = merged_moved[k];
        }
    }
    return all_ret;
}
