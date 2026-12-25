#include "check_int.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

bool eval_const_i128(const Program *prog, const Expr *e, rain_i128 *out) {
    assert(prog != NULL);
    assert(out != NULL);
    if (e == NULL) { return false; }
    if (e->kind == EX_INT) {
        *out = (rain_i128)e->u.int_value;
        return true;
    }
    if (e->kind == EX_TYPE_ARG || e->kind == EX_VAR) {
        const char *nm = (e->kind == EX_TYPE_ARG) ? e->u.type_arg_name : e->u.var_name;
        const ConstDef *cd = find_const_def(prog, nm);
        if (cd != NULL && cd->has_const_val && is_int_scalar_type(cd->type_ref)) {
            *out = cd->int_val;
            return true;
        }
        return false;
    }
    if (e->kind == EX_UNARY) {
        rain_i128 v = 0;
        if (!eval_const_i128(prog, e->u.unary.operand, &v)) { return false; }
        if (e->u.unary.op == TK_MINUS) {
            *out = -v;
            return true;
        }
        if (e->u.unary.op == TK_TILDE) {
            *out = ~v;
            return true;
        }
        return false;
    }
    if (e->kind == EX_BINARY) {
        rain_i128 a = 0;
        rain_i128 b = 0;
        if (!eval_const_i128(prog, e->u.binary.lhs, &a) ||
            !eval_const_i128(prog, e->u.binary.rhs, &b)) {
            return false;
        }
        TokKind op = e->u.binary.op;
        if (op == TK_PLUS || op == TK_PLUS_WRAP) {
            return !__builtin_add_overflow(a, b, out);
        }
        if (op == TK_MINUS || op == TK_MINUS_WRAP) {
            return !__builtin_sub_overflow(a, b, out);
        }
        if (op == TK_STAR || op == TK_STAR_WRAP) {
            return !__builtin_mul_overflow(a, b, out);
        }
        if (op == TK_AMP && a >= 0 && b >= 0) {
            *out = (rain_i128)((unsigned __int128)a & (unsigned __int128)b);
            return true;
        }
        if (op == TK_PIPE && a >= 0 && b >= 0) {
            *out = (rain_i128)((unsigned __int128)a | (unsigned __int128)b);
            return true;
        }
        if (op == TK_CARET && a >= 0 && b >= 0) {
            *out = (rain_i128)((unsigned __int128)a ^ (unsigned __int128)b);
            return true;
        }
        if (op == TK_SHL && b >= 0 && b < 64) {
            *out = (rain_i128)((uint64_t)a << (uint32_t)b);
            return true;
        }
        if (op == TK_SHR && b >= 0 && b < 64) {
            *out = (a < 0) ? (a >> (uint32_t)b) : (rain_i128)((uint64_t)a >> (uint32_t)b);
            return true;
        }
    }
    return false;
}

bool eval_const_int_typed(const Program *prog, const Expr *e, const TypeRef *ty,
                          rain_i128 *out) {
    rain_i128 raw = 0;
    if (!eval_const_i128(prog, e, &raw)) { return false; }
    rain_i128 lo = 0;
    rain_i128 hi = 0;
    if (!type_int_bounds128(ty, &lo, &hi)) { return false; }
    if (e->kind == EX_UNARY && e->u.unary.op == TK_TILDE && is_unsigned_int_type(ty)) {
        uint32_t bits = int_scalar_bits(ty);
        uint64_t mask = (bits == 64u) ? UINT64_MAX : ((UINT64_C(1) << bits) - 1u);
        rain_i128 sub = 0;
        if (!eval_const_i128(prog, e->u.unary.operand, &sub)) { return false; }
        raw = (rain_i128)((~(uint64_t)sub) & mask);
    } else if (e->kind == EX_BINARY &&
               (e->u.binary.op == TK_PLUS_WRAP || e->u.binary.op == TK_MINUS_WRAP ||
                e->u.binary.op == TK_STAR_WRAP || e->u.binary.op == TK_SHL)) {
        uint32_t bits = int_scalar_bits(ty);
        uint64_t mask = (bits == 64u) ? UINT64_MAX : ((UINT64_C(1) << bits) - 1u);
        uint64_t u = ((uint64_t)(unsigned __int128)raw) & mask;
        if (is_unsigned_int_type(ty)) {
            raw = (rain_i128)u;
        } else if (bits == 64u) {
            raw = (rain_i128)(int64_t)u;
        } else {
            uint64_t sbit = UINT64_C(1) << (bits - 1u);
            raw = (u & sbit) != 0u ? (rain_i128)((int64_t)(u | ~mask)) : (rain_i128)u;
        }
    }
    if (raw < lo || raw > hi) { return false; }
    *out = raw;
    return true;
}

bool eval_const_float(const Program *prog, const Expr *e, double *out) {
    assert(prog != NULL);
    assert(out != NULL);
    if (e == NULL) { return false; }
    if (e->kind == EX_FLOAT) { *out = e->u.float_value; return isfinite(*out); }
    if (e->kind == EX_TYPE_ARG || e->kind == EX_VAR) {
        const char *nm = (e->kind == EX_TYPE_ARG) ? e->u.type_arg_name : e->u.var_name;
        const ConstDef *cd = find_const_def(prog, nm);
        if (cd != NULL && cd->has_const_val && is_float_scalar_type(cd->type_ref)) {
            *out = cd->float_val;
            return isfinite(*out);
        }
        return false;
    }
    if (e->kind == EX_UNARY && e->u.unary.op == TK_MINUS) {
        double v = 0.0;
        if (!eval_const_float(prog, e->u.unary.operand, &v)) { return false; }
        *out = -v;
        return isfinite(*out);
    }
    if (e->kind == EX_BINARY) {
        double a = 0.0;
        double b = 0.0;
        if (!eval_const_float(prog, e->u.binary.lhs, &a) ||
            !eval_const_float(prog, e->u.binary.rhs, &b)) {
            return false;
        }
        TokKind op = e->u.binary.op;
        if (op == TK_PLUS) { *out = a + b; return isfinite(*out); }
        if (op == TK_MINUS) { *out = a - b; return isfinite(*out); }
        if (op == TK_STAR) { *out = a * b; return isfinite(*out); }
        if (op == TK_SLASH) { *out = a / b; return isfinite(*out); }
    }
    return false;
}

static bool check_const_array_elem(const Program *prog, const Expr *el, const TypeRef *ety,
                                   uint32_t depth) {
    if (el == NULL || ety == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (is_int_scalar_type(ety)) {
        rain_i128 iv = 0;
        return eval_const_int_typed(prog, el, ety, &iv);
    }
    if (is_float_scalar_type(ety)) {
        double fv = 0.0;
        if (!eval_const_float(prog, el, &fv)) { return false; }
        return strcmp(ety->name, "f32") != 0 || isfinite((float)fv);
    }
    if (type_eq(ety, &TY_BOOL)) {
        if (el->kind == EX_BOOL) { return true; }
        if (el->kind == EX_TYPE_ARG || el->kind == EX_VAR) {
            const char *nm = (el->kind == EX_TYPE_ARG) ? el->u.type_arg_name : el->u.var_name;
            const ConstDef *cd = find_const_def(prog, nm);
            return cd != NULL && cd->has_const_val && type_eq(cd->type_ref, &TY_BOOL);
        }
        return false;
    }
    if (is_array_type(ety)) {
        if (el->kind == EX_TYPE_ARG || el->kind == EX_VAR) {
            const char *nm = (el->kind == EX_TYPE_ARG) ? el->u.type_arg_name : el->u.var_name;
            const ConstDef *cd = find_const_def(prog, nm);
            return cd != NULL && cd->is_array_const && type_eq(cd->type_ref, ety);
        }
        uint32_t want = array_type_len(ety);
        if (el->kind == EX_ARRAY_LIT && el->u.array_lit.count == want) {
            for (uint32_t i = 0u; i < want; i++) {
                if (!check_const_array_elem(prog, el->u.array_lit.elems[i],
                                            ety->arg0, depth + 1u)) {
                    return false;
                }
            }
            return true;
        }
        if (el->kind == EX_ARRAY_REPEAT && el->u.array_repeat.resolved_count == want) {
            return check_const_array_elem(prog, el->u.array_repeat.value, ety->arg0, depth + 1u);
        }
    }
    return false;
}

static void check_const_group(Checker *ck, bool imported) {
    assert(ck != NULL);
    assert(ck->prog != NULL);
    for (uint32_t i = 0u; i < ck->prog->const_count; i++) {
        ConstDef *cd = &ck->prog->consts[i];
        bool external = cd->origin_module[0] != '\0' &&
                        strcmp(cd->origin_module, ck->prog->module_name) != 0;
        if (external != imported) { continue; }
        check_decl_type_wf_in_fn(ck, cd->type_ref, cd->line);
        Env empty;
        memset(&empty, 0, sizeof(empty));
        TypeRef *it = check_expr_expect(ck, cd->init, &empty, &TY_UNIT, 0u, MODE_READ,
                                        cd->type_ref);
        if (!type_assignable(it, cd->type_ref)) {
            diag_add(ck->dl, "R303", cd->line, 1u, "const initializer type mismatch",
                     "match declared const type");
            continue;
        }
        if (is_int_scalar_type(cd->type_ref)) {
            rain_i128 iv = 0;
            if (eval_const_int_typed(ck->prog, cd->init, cd->type_ref, &iv)) {
                cd->int_val = iv;
                cd->has_const_val = true;
            } else {
                diag_add(ck->dl, "R303", cd->line, 1u,
                         "integer const must be an in-range compile-time constant expression",
                         "use integer/char literals, consts, and constant arithmetic");
            }
        } else if (is_float_scalar_type(cd->type_ref)) {
            if (eval_const_float(ck->prog, cd->init, &cd->float_val) &&
                (strcmp(cd->type_ref->name, "f32") != 0 || isfinite((float)cd->float_val))) {
                cd->has_const_val = true;
            } else {
                diag_add(ck->dl, "R303", cd->line, 1u,
                         "float const must be a finite compile-time constant expression",
                         "use finite float literals, consts, and +/-/*// arithmetic");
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
        } else if (is_array_type(cd->type_ref) && check_const_array_elem(ck->prog, cd->init,
                                                                         cd->type_ref, 0u)) {
            cd->has_const_val = true;
            cd->is_array_const = true;
        } else {
            diag_add(ck->dl, "R303", cd->line, 1u,
                     "unsupported const type or non-constant initializer",
                     "const supports scalars, Bytes, Slice(static), or constant [T; N] arrays");
        }
    }
}

void check_consts(Checker *ck) {
    assert(ck != NULL);
    assert(ck->prog != NULL);
    check_const_group(ck, true);
    check_const_group(ck, false);
}

void eval_module_consts(RainArena *arena, Program *prog, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(dl != NULL);
    resolve_early_consts_and_arrays(arena, prog, dl);
    Checker ck;
    memset(&ck, 0, sizeof(ck));
    ck.arena = arena;
    ck.env_arena = arena_carve_top(arena, (size_t)RAIN_ENV_SCRATCH_BYTES);
    ck.prog = prog;
    ck.dl = dl;
    check_consts(&ck);
    arena_release_top(arena, &ck.env_arena);
}

TypeRef *check_expr_enum_lit(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    assert(ck != NULL);
    assert(e != NULL);
    const EnumDef *ed = find_enum_def(ck->prog, e->u.elit.enum_name);
    if (ed == NULL) {
        const ConstDef *cd = find_const_def(ck->prog, e->u.elit.variant_name);
        if (cd != NULL && e->u.elit.arg_count == 0u) {
            char msg[180];
            char hint[180];
            char title[96];
            uint32_t span = (uint32_t)(strlen(e->u.elit.enum_name) + 1u +
                                       strlen(e->u.elit.variant_name));
            snprintf(msg, sizeof(msg), "constant '%s' cannot be qualified as '%s.%s'",
                     e->u.elit.variant_name, e->u.elit.enum_name, e->u.elit.variant_name);
            snprintf(hint, sizeof(hint), "reference imported constants unqualified: write '%s'",
                     e->u.elit.variant_name);
            snprintf(title, sizeof(title), "Use unqualified '%s'", e->u.elit.variant_name);
            diag_add_span(ck->dl, "R307", e->line, e->col, e->line, e->col + span, msg, hint);
            diag_attach_edit(ck->dl, title, e->line, e->col, e->line, e->col + span,
                             e->u.elit.variant_name);
            return cd->type_ref != NULL ? cd->type_ref : &TY_UNIT;
        }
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
    uint32_t saved_pend = ck->pending_linear_temps;
    for (uint32_t i = 0u; i < n; i++) {
        TypeRef *at = check_expr_expect(ck, e->u.elit.args[i], env, ret_ty, effs,
                                        MODE_TAKE, vd->fields[i]);
        check_storable_fn_expr(ck, env, e->u.elit.args[i], vd->fields[i], "enum variant payload",
                               e->u.elit.args[i]->line, e->u.elit.args[i]->col);
        if (type_is_linear(ck->prog, at, 0u)) { ck->pending_linear_temps += 1u; }
        if (type_has_any_region(ck->prog, at)) {
            diag_add(ck->dl, "R101", e->u.elit.args[i]->line, e->u.elit.args[i]->col,
                     "region escape: cannot store borrowed view, handle, or scoped cown in enum",
                     "store owned values or keep region-bound values outside enums");
        } else if (!type_assignable(at, vd->fields[i])) {
            diag_add(ck->dl, "R303", e->u.elit.args[i]->line, e->u.elit.args[i]->col,
                     "enum variant payload type mismatch", "pass matching payload type");
        }
    }
    ck->pending_linear_temps = saved_pend;
    return type_make(ck->arena, ed->name, NULL, NULL);
}

static TypeRef *check_lvalue_arena_index(Checker *ck, Expr *lhs, TypeRef *bt,
                                         TypeRef *it, Env *env) {
    assert(ck != NULL);
    assert(lhs != NULL);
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

static TypeRef *check_lvalue_field(Checker *ck, Expr *lhs, const TypeRef *bt) {
    if (strcmp(bt->name, "WireView") == 0) {
        diag_add(ck->dl, "R104", lhs->line, lhs->col,
                 "cannot mutate field through read-only WireView",
                 "decode to a wire struct value or write to a ByteBuf");
        lhs->resolved_type = &TY_UNIT;
        return &TY_UNIT;
    }
    const StructDef *sd = find_struct_def(ck->prog, bt->name);
    if (sd == NULL) {
        diag_add(ck->dl, "R305", lhs->line, lhs->col, "field assignment on non-struct",
                 "assign fields only on struct variables");
        lhs->resolved_type = &TY_UNIT;
        return &TY_UNIT;
    }
    if (is_foreign_linear(ck, sd)) {
        diag_add(ck->dl, "R403", lhs->line, lhs->col,
                 "cannot mutate field of foreign linear struct",
                 "call the defining module's public functions instead");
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

static TypeRef *check_lvalue_type(Checker *ck, Expr *lhs, Env *env,
                                  TypeRef *ret_ty, uint32_t effs) {
    assert(ck != NULL);
    assert(lhs != NULL);
    if (lhs->kind == EX_VAR) {
        VarBind *b = env_find(env, lhs->u.var_name);
        lhs->resolved_type = (b != NULL) ? b->type_ref : &TY_UNIT;
        return lhs->resolved_type;
    }
    if (lhs->kind == EX_FIELD) {
        TypeRef *bt = check_lvalue_type(ck, lhs->u.field.base, env, ret_ty, effs);
        return check_lvalue_field(ck, lhs, bt);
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
        if ((is_array_type(bt) || strcmp(bt->name, "List") == 0) && bt->arg0 != NULL) {
            lhs->resolved_type = bt->arg0;
            return bt->arg0;
        }
        if (strcmp(bt->name, "ByteBuf") == 0 || strcmp(bt->name, "Bytes") == 0) {
            lhs->resolved_type = &TY_INT;
            return &TY_INT;
        }
        diag_add(ck->dl, "R302", lhs->line, lhs->col,
                 "cannot assign through index on immutable or non-indexable type",
                 "mutate only var/inout [T; N], List(T), Arena(T), ByteBuf, or Bytes");
        lhs->resolved_type = &TY_UNIT;
        return &TY_UNIT;
    }
    lhs->resolved_type = &TY_UNIT;
    return &TY_UNIT;
}

static bool check_assign_target_access(Checker *ck, const Stmt *st, const Expr *lhs,
                                       const VarBind *b) {
    assert(ck != NULL);
    assert(b != NULL);
    if (ck->spawn_depth > 0u && b->scope_depth < ck->spawn_min_scope) {
        diag_add(ck->dl, "R604", st->line, st->col,
                 "cannot assign unlisted outer variable inside spawn",
                 "add 'var name' to spawn [...] capture list");
        return false;
    }
    if (ck->isolate_depth > 0u && b->scope_depth < ck->isolate_min_scope) {
        diag_add(ck->dl, "R608", st->line, st->col,
                 "cannot mutate outer variable inside 'isolate' block",
                 "compute locally inside isolate and yield the result");
        return false;
    }
    if (ck->when_depth > 0u && b->scope_depth < ck->when_min_scope) {
        diag_add(ck->dl, "R601", st->line, st->col,
                 "cannot assign to outer variable inside when block",
                 "only mutate cowns listed in when(...) or locals declared inside when");
        return false;
    }
    if (!b->is_mut && !(b->is_param && b->param_mode == MODE_INOUT)) {
        diag_add(ck->dl, "R302", st->line, st->col, "cannot assign to immutable binding",
                 "declare binding with 'var' or pass as 'inout'");
    }
    check_scope_parent_access(ck, b, MODE_INOUT, st->line, st->col);
    if (b->is_when_cown) { ck->when_mutated = true; }
    if (lhs->kind != EX_VAR && b->moved) {
        diag_add(ck->dl, "R206", st->line, st->col, "cannot mutate field/element of moved value",
                 "avoid mutating a variable after moving it");
    }
    if (lhs->kind == EX_VAR && b->is_linear && !b->moved) {
        diag_add(ck->dl, "R202", st->line, st->col, "cannot overwrite unconsumed linear",
                 "consume linear value before reassigning");
    }
    return true;
}

void clear_var_cown_neqs(Env *env, const char *name) {
    assert(env != NULL);
    assert(name != NULL);
    uint32_t out = 0u;
    for (uint32_t k = 0u; k < env->cown_neq_count; k++) {
        if (strcmp(env->cown_neq_a[k], name) != 0 &&
            strcmp(env->cown_neq_b[k], name) != 0) {
            if (out != k) {
                memcpy(env->cown_neq_a[out], env->cown_neq_a[k], RAIN_IDENT_LEN_MAX);
                memcpy(env->cown_neq_b[out], env->cown_neq_b[k], RAIN_IDENT_LEN_MAX);
            }
            out += 1u;
        }
    }
    env->cown_neq_count = out;
}

static void check_compound_assign(Checker *ck, const Stmt *st, const TypeRef *lt,
                                  const TypeRef *rt) {
    bool ok_int = is_int_scalar_type(lt) && type_eq(lt, rt);
    bool ok_flt = is_float_scalar_type(lt) && type_eq(lt, rt) &&
                  (st->u.assign_st.op == TK_PLUSEQ || st->u.assign_st.op == TK_MINUSEQ);
    if (!ok_int && !ok_flt) {
        diag_add(ck->dl, "R303", st->line, st->col,
                 "compound assignment requires matching integer (or +/-= on float)",
                 "use +=, -=, +%=, or -%= on integers, or +=/-= on f32/Float64");
    }
}

void check_stmt_assign(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty, uint32_t effs) {
    assert(ck != NULL);
    assert(st != NULL);
    Expr *lhs = st->u.assign_st.lhs;
    const char *root = expr_root_var(lhs);
    VarBind *b = (root != NULL) ? env_find(env, root) : NULL;
    if (b == NULL) {
        diag_add(ck->dl, "R301", st->line, st->col, "assignment to unknown variable",
                 "declare with 'var' first");
        return;
    }
    if (!check_assign_target_access(ck, st, lhs, b)) { return; }
    closure_record_capture(ck, env, b, true, st->line, st->col);
    check_owner_lock(ck, env, b->name, false, lhs->kind == EX_VAR, st->line, st->col);
    TypeRef *lt = check_lvalue_type(ck, lhs, env, ret_ty, effs);
    if (lhs->kind != EX_VAR && type_is_linear(ck->prog, lt, 0u)) {
        diag_add(ck->dl, "R202", st->line, st->col, "cannot overwrite linear field in place",
                 "destructure the struct to consume its linear field explicitly");
    }
    st->u.assign_st.has_unmanaged_linear = env_has_unmanaged_linear(ck, env);
    bool is_compound = (st->u.assign_st.op != TK_EQ);
    TypeRef *rt = check_expr_expect(ck, st->u.assign_st.value, env, ret_ty, effs,
                                    is_compound ? MODE_READ : MODE_TAKE, lt);
    if (is_compound) {
        check_compound_assign(ck, st, lt, rt);
        return;
    }
    check_storable_fn_expr(ck, env, st->u.assign_st.value, lt, "assignment", st->line, st->col);
    const Expr *rhs = st->u.assign_st.value;
    const VarBind *src = rhs->kind == EX_VAR ? env_find(env, rhs->u.var_name) : NULL;
    bool plain_copy = src != NULL && src->is_free &&
                      !type_has_ptr_view(ck->prog, src->type_ref, 0u) &&
                      !type_has_any_region(ck->prog, src->type_ref);
    ClosureLoans owners = (src != NULL && !plain_copy)
                              ? clone_loans(&ck->env_arena, &src->loans)
                              : resolve_borrow_owners(ck, env, rt);
    if (rhs == ck->last_branch_expr) {
        merge_loans(&ck->env_arena, &owners, &ck->last_branch_loans);
    }
    if (strcmp(rt->name, "Cown") == 0 && rt->arg1 != NULL &&
        (lhs->kind != EX_VAR || lt->arg1 == NULL)) {
        diag_add(ck->dl, "R101", st->line, st->col,
                 "region escape: cannot assign scoped cown to field or unregioned Cown var",
                 "keep scoped cowns local to their 'with cown' block");
        return;
    }
    for (uint32_t oi = 0u; oi < env->count; oi++) {
        if (closure_has_loan(&owners, oi, false) && env->items[oi].scope_depth > b->scope_depth) {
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
    if (lhs->kind == EX_VAR) {
        b->moved = false;
        b->is_err_managed = false;
        clear_var_cown_neqs(env, b->name);
        merge_loans(&ck->env_arena, &b->loans, &owners);
    }
}

void check_stmt_defer(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                      uint32_t effs, uint32_t scope_depth) {
    assert(ck != NULL);
    assert(st != NULL);
    bool is_err = st->u.defer_st.is_errdefer;
    if (ck->managed_depth >= RAIN_TABLE_HARD_MAX) {
        diag_add(ck->dl, "R003", st->line, st->col,
                 "too many active with/defer/handle cleanups", "split into smaller functions");
    } else {
        ck->managed_depth += 1u;
    }
    if (is_err) {
        TypeRef *eff_ret = (ret_ty == NULL && ck->infer_ret_slot != NULL)
                               ? *ck->infer_ret_slot : ret_ty;
        if (eff_ret == NULL || strcmp(eff_ret->name, "Result") != 0 || eff_ret->arg1 == NULL) {
            diag_add(ck->dl, "R306", st->line, st->col,
                     "'errdefer' is only valid in functions returning Result(T, E)",
                     "change return type to Result(T, E) or use 'defer'");
        }
    }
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
    if (bind->is_managed || bind->is_err_managed) {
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
    uint32_t missing_eff = 0u;
    bool is_builtin = match_builtin_with_closer(ck, st->u.defer_st.close_mod,
                                                st->u.defer_st.close_fn,
                                                bind->type_ref, effs, &missing_eff);
    if (is_builtin && missing_eff != 0u) {
        diag_add(ck->dl, "R501", st->line, st->col,
                 missing_eff == EFF_FILES ? "defer close fn requires 'Files' effect"
                                          : "defer close fn requires 'Net' effect",
                 "add required effect or wrap in 'handle ... with ...'");
    } else if (is_builtin && ck->when_depth > 0u &&
               is_blocking_io_closer(st->u.defer_st.close_fn)) {
        diag_add(ck->dl, "R606", st->line, st->col, "cannot defer I/O close inside 'when'",
                 "manage socket/file handles outside 'when' blocks");
    } else if (!is_builtin) {
        check_user_closer(ck, st->u.defer_st.close_mod, st->u.defer_st.close_fn,
                          bind->type_ref, effs, st->line, st->col);
    }
    if (is_err) {
        bind->is_err_managed = true;
    } else {
        bind->is_managed = true;
    }
    bind->managed_by_arena_free =
        (!is_err && is_builtin && strcmp(st->u.defer_st.close_fn, "arena_free") == 0);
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

static void bind_match_payload(Checker *ck, const Stmt *st, const Env *env, Env *aenv,
                               const char *name, TypeRef *pt, const TypeRef *sty,
                               uint32_t scope_depth, uint32_t line) {
    VarBind nb = make_local_bind(ck, aenv, name, pt, false, false, scope_depth + 1u);
    if (st->u.match_st.is_read) {
        nb.is_linear = false;
        if (!nb.is_free) {
            nb.is_param = true;
            nb.param_mode = MODE_READ;
            ClosureLoans sloans = resolve_borrow_owners(ck, env, sty);
            merge_loans(&ck->env_arena, &nb.loans, &sloans);
            const char *root = expr_root_var(st->u.match_st.scrutinee);
            const VarBind *owner = root == NULL ? NULL : env_find((Env *)env, root);
            if (owner != NULL) {
                mark_loan(&ck->env_arena, &nb.loans, (uint32_t)(owner - env->items), false);
            }
            if (has_known_loans(&nb.loans)) {
                nb.is_ptr_view = true;
            }
        }
    }
    env_push(ck, aenv, nb, line);
}

static void check_match_enum_pat(Checker *ck, const Stmt *st, MatchArm *arm, const TypeRef *sty,
                                 const Env *env, Env *aenv, MatchCov *cov, uint32_t scope_depth) {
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
            if (!st->u.match_st.is_read && type_is_linear(ck->prog, vd->fields[k], 0u)) {
                diag_add(ck->dl, "R201", arm->line, 1u, "cannot discard linear enum payload",
                         "bind and consume the linear field");
            }
        } else {
            bind_match_payload(ck, st, env, aenv, arm->binds[k], vd->fields[k],
                               sty, scope_depth, arm->line);
        }
    }
}

static bool wild_covers_linear(const Program *prog, const TypeRef *sty, const MatchCov *cov) {
    assert(prog != NULL);
    assert(sty != NULL);
    assert(cov != NULL);
    if (strcmp(sty->name, "Result") == 0 && sty->arg0 != NULL && sty->arg1 != NULL) {
        bool ok_lin = !cov->seen_ok && type_is_linear(prog, sty->arg0, 0u);
        bool err_lin = !cov->seen_err && type_is_linear(prog, sty->arg1, 0u);
        return ok_lin || err_lin;
    }
    const EnumDef *ed = find_enum_def(prog, sty->name);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            if (cov->seen_var[v]) { continue; }
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (type_is_linear(prog, ed->variants[v].fields[f], 0u)) { return true; }
            }
        }
        return false;
    }
    return type_is_linear(prog, sty, 0u);
}

static void check_match_arm_pat(Checker *ck, const Stmt *st, MatchArm *arm, const TypeRef *sty,
                                const Env *env, Env *aenv, MatchCov *cov, uint32_t scope_depth) {
    if (arm->kind == PAT_WILD) {
        if (!st->u.match_st.is_read && wild_covers_linear(ck->prog, sty, cov)) {
            diag_add(ck->dl, "R201", arm->line, 1u,
                     "cannot discard linear value with wildcard '_' match arm",
                     "match and consume every linear variant explicitly");
        }
        cov->has_wild = true;
        return;
    }
    if (arm->kind == PAT_INT) {
        rain_i128 lo = 0;
        rain_i128 hi = 0;
        if (!type_int_bounds128(sty, &lo, &hi)) {
            diag_add(ck->dl, "R303", arm->line, 1u,
                     "integer pattern requires integer match scrutinee",
                     "match an Int or exact-width integer");
        } else if (arm->int_val < lo || arm->int_val > hi) {
            diag_add(ck->dl, "R303", arm->line, 1u,
                     "integer match pattern out of range for scrutinee width",
                     "use a pattern literal within the scrutinee integer range");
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
            if (!st->u.match_st.is_read && type_is_linear(ck->prog, pt, 0u)) {
                diag_add(ck->dl, "R201", arm->line, 1u, "cannot discard linear Result payload",
                         "bind and consume the linear payload");
            }
        } else {
            bind_match_payload(ck, st, env, aenv, arm->binds[0], pt,
                               sty, scope_depth, arm->line);
        }
        return;
    }
    check_match_enum_pat(ck, st, arm, sty, env, aenv, cov, scope_depth);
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

static TypeRef *check_match_scrutinee(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                                      uint32_t effs) {
    Expr *scr = st->u.match_st.scrutinee;
    if (st->u.match_st.is_read) {
        TypeRef *sty = check_expr(ck, scr, env, ret_ty, effs, MODE_READ);
        if (expr_root_var(scr) == NULL && type_is_linear(ck->prog, sty, 0u)) {
            diag_add(ck->dl, "R201", st->line, st->col,
                     "cannot 'match read' an unowned linear temporary",
                     "bind the linear value to a local variable first");
        }
        return sty;
    }
    if (scr->kind == EX_VAR && !scr->is_const_ref) {
        VarBind *b = env_find(env, scr->u.var_name);
        bool is_borrowed = b != NULL && b->is_param &&
                           (b->param_mode == MODE_READ || b->param_mode == MODE_INOUT);
        if (b != NULL && !b->moved && is_borrowed && !b->is_free) {
            diag_add_span(ck->dl, "R106", st->line, st->col, st->line, st->col + 5u,
                          "cannot move borrowed parameter",
                          "use 'match read <expr>' to inspect a borrowed value without moving it");
            diag_attach_edit(ck->dl, "Use 'match read' to inspect without moving",
                             st->line, st->col, st->line, st->col + 5u, "match read");
            scr->resolved_type = b->type_ref;
            return b->type_ref;
        }
    }
    return check_expr(ck, scr, env, ret_ty, effs, MODE_TAKE);
}

bool check_stmt_match(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                      uint32_t effs, uint32_t scope_depth) {
    assert(ck != NULL);
    assert(st != NULL);
    TypeRef *sty = check_match_scrutinee(ck, st, env, ret_ty, effs);
    MatchCov cov;
    memset(&cov, 0, sizeof(cov));
    bool all_ret = st->u.match_st.arm_count > 0u;
    bool has_ref = false;
    Env *ref_env = NULL;
    bool *merged_moved = NULL;
    if (env->count > 0u) {
        merged_moved = (bool *)arena_alloc(&ck->env_arena, sizeof(bool) * (size_t)env->count);
        memset(merged_moved, 0, sizeof(bool) * (size_t)env->count);
    }
    bool pre_mut = ck->when_mutated;
    bool any_mut = pre_mut;
    for (uint32_t i = 0u; i < st->u.match_st.arm_count; i++) {
        MatchArm *arm = &st->u.match_st.arms[i];
        Env *aenv = env_clone(ck, env);
        check_match_arm_pat(ck, st, arm, sty, env, aenv, &cov, scope_depth);
        ck->when_mutated = pre_mut;
        bool aret = check_block(ck, arm->body, arm->body_count, aenv, ret_ty, effs,
                                scope_depth + 1u);
        any_mut = any_mut || ck->when_mutated;
        for (uint32_t k = 0u; k < env->count; k++) {
            merge_arena_monotonic(ck, &env->items[k], aenv->items[k].arena_removed,
                                  aenv->items[k].arena_infallible, arm->line, 1u);
        }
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
                merge_loans(&ck->env_arena, &env->items[k].loans, &aenv->items[k].loans);
                merged_moved[k] = merged_moved[k] || aenv->items[k].moved;
            }
            intersect_cown_neqs(ref_env, aenv);
        }
    }
    ck->when_mutated = any_mut;
    check_match_exhaustive(ck, st, sty, &cov);
    if (!all_ret && has_ref) {
        for (uint32_t k = 0u; k < env->count; k++) {
            env->items[k].moved = merged_moved[k];
        }
        intersect_cown_neqs(env, ref_env);
    }
    return all_ret;
}

static void check_cown_closer(Checker *ck, const Stmt *st, const TypeRef *pt, uint32_t effs) {
    if (strcmp(st->u.with_cown_st.close_arg, st->u.with_cown_st.name) != 0) {
        diag_add(ck->dl, "R204", st->line, st->col,
                 "with cown close must consume its own binding",
                 "pass 'take <cown_name>' to the close function");
        return;
    }
    uint32_t missing_eff = 0u;
    bool builtin_ok = match_builtin_with_closer(
        ck, st->u.with_cown_st.close_mod, st->u.with_cown_st.close_fn, pt, effs, &missing_eff);
    if (builtin_ok && missing_eff != 0u) {
        diag_add(ck->dl, "R501", st->line, st->col,
                 missing_eff == EFF_FILES ? "with cown close requires unhandled 'Files' effect"
                                          : "with cown close requires unhandled 'Net' effect",
                 "add required effect or wrap in 'handle ... with ...'");
        return;
    }
    if (builtin_ok) {
        if (ck->when_depth > 0u && is_blocking_io_closer(st->u.with_cown_st.close_fn)) {
            diag_add(ck->dl, "R606", st->line, st->col,
                     "cannot close I/O handle in with cown inside 'when'",
                     "manage socket/file handles outside 'when' blocks");
        }
        return;
    }
    check_user_closer(ck, st->u.with_cown_st.close_mod, st->u.with_cown_st.close_fn,
                      pt, effs, st->line, st->col);
}

bool check_stmt_with_cown(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                          uint32_t effs, uint32_t scope_depth) {
    assert(ck != NULL);
    assert(st != NULL);
    TypeRef *pt = check_expr(ck, st->u.with_cown_st.init, env, ret_ty, effs, MODE_TAKE);
    check_storable_fn_expr(ck, env, st->u.with_cown_st.init, pt, "cown payload",
                           st->line, st->col);
    if (type_has_ptr_view(ck->prog, pt, 0u) || type_has_arena_handle(ck->prog, pt, 0u) ||
        type_has_any_region(ck->prog, pt)) {
        diag_add(ck->dl, "R602", st->line, st->col,
                 "cown payload cannot contain region-borrowed views or handles",
                 "wrap owned, value, or linear data in with cown");
    }
    bool is_lin = type_is_linear(ck->prog, pt, 0u);
    if (is_lin && !st->u.with_cown_st.has_close) {
        diag_add(ck->dl, "R201", st->line, st->col,
                 "scoped cown wrapping linear payload requires a 'close' clause",
                 "add 'close <closer>(take <name>)' after the with cown block");
    } else if (st->u.with_cown_st.has_close) {
        check_cown_closer(ck, st, pt, effs);
    }
    char reg[RAIN_IDENT_LEN_MAX];
    snprintf(reg, sizeof(reg), "@%s", st->u.with_cown_st.name);
    TypeRef *cty = type_make(ck->arena, "Cown", pt, type_make(ck->arena, reg, NULL, NULL));
    st->u.with_cown_st.payload_type = pt;
    st->u.with_cown_st.cown_type = cty;
    Env *wenv = env_clone(ck, env);
    uint32_t cidx = wenv->count;
    VarBind b = make_local_bind(ck, wenv, st->u.with_cown_st.name, cty,
                                false, true, scope_depth + 1u);
    env_push(ck, wenv, b, st->line);
    if (cidx < wenv->count) {
        mark_loan(&ck->env_arena, &wenv->items[cidx].loans, cidx, false);
    }
    bool bumped = ck->managed_depth < RAIN_TABLE_HARD_MAX;
    if (!bumped) {
        diag_add(ck->dl, "R003", st->line, st->col,
                 "too many active with/defer/handle cleanups", "split into smaller functions");
    } else {
        ck->managed_depth += 1u;
    }
    bool bret = check_block(ck, st->u.with_cown_st.body, st->u.with_cown_st.body_count,
                            wenv, ret_ty, effs, scope_depth + 1u);
    if (bumped) { ck->managed_depth -= 1u; }
    if (!bret) {
        check_unconsumed_from(ck, wenv, env->count, st->line, "with cown exit");
    }
    intersect_cown_neqs(env, wenv);
    for (uint32_t k = 0u; k < env->count; k++) { env->items[k] = wenv->items[k]; }
    return bret;
}

static bool cowns_proved_distinct(const Env *env, const VarBind *a, const VarBind *b) {
    assert(env != NULL);
    if (a == NULL || b == NULL) { return true; }
    if (a->type_ref->arg1 != NULL && b->type_ref->arg1 != NULL &&
        a->type_ref->arg1->name[0] == '@' && b->type_ref->arg1->name[0] == '@') {
        if (strcmp(a->type_ref->arg1->name, b->type_ref->arg1->name) != 0) {
            return true;
        }
    }
    for (uint32_t k = 0u; k < env->cown_neq_count; k++) {
        bool match = (strcmp(env->cown_neq_a[k], a->name) == 0 &&
                      strcmp(env->cown_neq_b[k], b->name) == 0) ||
                     (strcmp(env->cown_neq_a[k], b->name) == 0 &&
                      strcmp(env->cown_neq_b[k], a->name) == 0);
        if (match) { return true; }
    }
    return false;
}

static void check_when_arm_bind(Checker *ck, WhenArm *arm, Env *env, Env *wenv,
                                uint32_t scope_depth) {
    assert(ck != NULL);
    assert(arm != NULL);
    assert(arm->cown_count > 0u);
    assert(arm->cown_count <= RAIN_WHEN_COWN_MAX);
    VarBind *cbs[RAIN_WHEN_COWN_MAX];
    memset(cbs, 0, sizeof(cbs));
    for (uint32_t i = 0u; i < arm->cown_count; i++) {
        const char *cname = arm->cowns[i];
        VarBind *cb = env_find(env, cname);
        cbs[i] = cb;
        if (cb == NULL) {
            diag_add(ck->dl, "R301", arm->line, 1u, "unknown cown in when clause",
                     "declare Cown variable before when");
            continue;
        }
        if (ck->isolate_depth > 0u && cb->scope_depth < ck->isolate_min_scope) {
            diag_add(ck->dl, "R608", arm->line, 1u,
                     "cannot acquire outer Cown inside 'isolate' block",
                     "keep shared Cown mutations outside isolate to prevent poisoning on panic");
            continue;
        }
        if (cb->moved) {
            diag_add(ck->dl, "R206", arm->line, 1u, "use of moved cown in when",
                     "ensure variable was not moved");
        }
        if (strcmp(cb->type_ref->name, "Cown") != 0 || cb->type_ref->arg0 == NULL) {
            diag_add(ck->dl, "R602", arm->line, 1u, "variable in when is not a Cown(T)",
                     "wrap shared state with 'with cown name = init { ... }'");
            continue;
        }
        check_var_access_barriers(ck, cb, MODE_READ, arm->line, 1u);
        check_closure_mut_borrow_read(ck, env, cb->name, arm->line, 1u);
        arm->elem_types[i] = cb->type_ref->arg0;
        closure_record_capture(ck, env, cb, false, arm->line, 1u);
        for (uint32_t j = 0u; j < i; j++) {
            if (strcmp(arm->cowns[j], cname) == 0) {
                diag_add(ck->dl, "R603", arm->line, 1u, "duplicate cown in when clause",
                         "list each cown once per when arm");
            } else if (!(arm->is_read[i] && arm->is_read[j]) && cbs[j] != NULL &&
                       arm->elem_types[j] != NULL &&
                       type_eq(arm->elem_types[j], arm->elem_types[i]) &&
                       !cowns_proved_distinct(env, cbs[j], cb)) {
                diag_add(ck->dl, "R603", arm->line, 1u,
                         "potential dynamic cown aliasing between same-type cowns in when",
                         "guard with 'if cown_id(a) != cown_id(b)' or distinct 'with cown' scopes");
            }
        }
        VarBind uw = make_local_bind(ck, wenv, cname, arm->elem_types[i],
                                     !arm->is_read[i], true, scope_depth + 1u);
        uw.is_param = true;
        uw.param_mode = arm->is_read[i] ? MODE_READ : MODE_INOUT;
        uw.is_when_cown = true;
        env_push(ck, wenv, uw, arm->line);
    }
}

TypeRef *check_when_chain(Checker *ck, WhenArm *arms, uint32_t arm_count, bool *out_has_retry,
                          bool is_expr, Env *env, TypeRef *ret_ty,
                          uint32_t effs, uint32_t scope_depth, uint32_t line, uint32_t col) {
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", line, col,
                 "nested 'when' inside a 'when' block can cause ABBA deadlock",
                 "acquire all required cowns in a single when(a, b, ...) clause");
    }
    *out_has_retry = false;
    TypeRef *yield_ty = NULL;
    for (uint32_t a = 0u; a < arm_count; a++) {
        WhenArm *arm = &arms[a];
        Env *wenv = env_clone(ck, env);
        check_when_arm_bind(ck, arm, env, wenv, scope_depth);
        uint32_t p_wd = ck->when_depth;
        uint32_t p_ms = ck->when_min_scope;
        bool p_mut = ck->when_mutated;
        bool p_ret = ck->when_saw_retry;
        bool p_ex = ck->in_when_expr;
        TypeRef *p_yt = ck->when_yield_type;
        uint32_t p_be = ck->when_base_env;
        uint32_t p_wi = ck->when_isolate_depth;
        YieldTarget p_tgt = ck->yield_target;
        ck->when_depth += 1u;
        ck_note_closure_eff(ck, 0u, true, false);
        ck->when_min_scope = scope_depth + 1u;
        ck->when_mutated = false;
        ck->when_saw_retry = false;
        ck->in_when_expr = is_expr;
        ck->when_yield_type = yield_ty;
        ck->when_base_env = env->count;
        ck->when_isolate_depth = ck->isolate_depth;
        ck->yield_target = is_expr ? YIELD_WHEN : YIELD_NONE;
        bool term = check_block(ck, arm->body, arm->body_count, wenv,
                                ret_ty, effs, scope_depth + 1u);
        if (ck->when_saw_retry) { *out_has_retry = true; }
        yield_ty = ck->when_yield_type;
        ck->when_depth = p_wd;
        ck->when_min_scope = p_ms;
        ck->when_mutated = p_mut;
        ck->when_saw_retry = p_ret;
        ck->in_when_expr = p_ex;
        ck->when_yield_type = p_yt;
        ck->when_base_env = p_be;
        ck->when_isolate_depth = p_wi;
        ck->yield_target = p_tgt;
        if (is_expr && !term) {
            diag_add(ck->dl, "R303", arm->line, 1u,
                     "every non-retrying path in a value-producing when arm must yield",
                     "add 'yield expr' or 'retry' on all paths");
        }
        if (!term) {
            check_unconsumed_from(ck, wenv, env->count, arm->line, "when block exit");
        }
    }
    return yield_ty != NULL ? yield_ty : &TY_UNIT;
}

bool check_stmt_retry(Checker *ck, Stmt *st, Env *env) {
    assert(ck != NULL);
    assert(st != NULL);
    uint32_t boundary = ck->closure_depth > 0u
                            ? ck->closure_stack[ck->closure_depth - 1u].outer_when_depth : 0u;
    if (ck->when_depth <= boundary) {
        diag_add(ck->dl, "R607", st->line, st->col,
                 "'retry' is only valid inside a 'when' arm",
                 "move retry inside a when(...) { ... } block");
        return true;
    }
    if (ck->isolate_depth > ck->when_isolate_depth) {
        diag_add(ck->dl, "R608", st->line, st->col,
                 "cannot 'retry' out of an enclosing 'isolate' block",
                 "yield a Result/Bool out of isolate and call 'retry' in the outer when arm");
        return true;
    }
    if (ck->when_mutated) {
        diag_add(ck->dl, "R607", st->line, st->col,
                 "cannot 'retry' after mutating a cown in the same when arm",
                 "check all preconditions and call 'retry' before mutating any cown");
    }
    ck->when_saw_retry = true;
    check_unconsumed_from(ck, env, ck->when_base_env, st->line, "retry");
    return true;
}

TypeRef *check_expr_isolate(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                            uint32_t effs, uint32_t scope_depth) {
    assert(ck != NULL);
    assert(e != NULL);
    Env *ienv = env_clone(ck, env);
    uint32_t p_id = ck->isolate_depth;
    uint32_t p_ms = ck->isolate_min_scope;
    TypeRef *p_yt = ck->isolate_yield_type;
    uint32_t p_be = ck->isolate_base_env;
    YieldTarget p_tgt = ck->yield_target;
    ck->isolate_depth += 1u;
    ck->isolate_min_scope = scope_depth + 1u;
    ck->isolate_yield_type = NULL;
    ck->isolate_base_env = env->count;
    ck->yield_target = YIELD_ISOLATE;
    bool term = check_block(ck, e->u.isolate_ex.body, e->u.isolate_ex.body_count, ienv,
                            ret_ty, effs | EFF_PANIC, scope_depth + 1u);
    TypeRef *yt = ck->isolate_yield_type;
    ck->isolate_depth = p_id;
    ck->isolate_min_scope = p_ms;
    ck->isolate_yield_type = p_yt;
    ck->isolate_base_env = p_be;
    ck->yield_target = p_tgt;
    if (!term) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "every path in an 'isolate' block must yield a value",
                 "add 'yield expr' on all paths of isolate { ... }");
        check_unconsumed_from(ck, ienv, env->count, e->line, "isolate exit");
    }
    return type_make(ck->arena, "Result", yt != NULL ? yt : &TY_UNIT, &TY_INT);
}

static void check_branch_yield(Checker *ck, const Stmt *st, Env *env, TypeRef *yt) {
    const Expr *val = st->u.yield_st.value;
    const VarBind *src = (val->kind == EX_VAR) ? env_find(env, val->u.var_name) : NULL;
    bool plain = src != NULL && src->is_free &&
                 !type_has_ptr_view(ck->prog, src->type_ref, 0u) &&
                 !type_has_any_region(ck->prog, src->type_ref);
    ClosureLoans yloans = (src != NULL && !plain)
                              ? clone_loans(&ck->env_arena, &src->loans)
                              : resolve_borrow_owners(ck, env, yt);
    if (val == ck->last_branch_expr) {
        merge_loans(&ck->env_arena, &yloans, &ck->last_branch_loans);
    }
    bool local_escape = false;
    for (uint32_t oi = 0u; oi < env->count; oi++) {
        if (closure_has_loan(&yloans, oi, false)) {
            if (oi >= ck->branch_base_env || env->items[oi].scope_depth > ck->branch_base_scope) {
                local_escape = true;
            } else {
                mark_loan(&ck->env_arena, &ck->branch_yield_loans, oi, false);
            }
        }
    }
    if (local_escape || (!has_known_loans(&yloans) &&
                         type_find_local_region(ck->prog, yt, 0u) != NULL)) {
        diag_add(ck->dl, "R101", st->line, st->col,
                 "region escape: cannot yield value borrowing a branch-local variable",
                 "yield an owned value or borrow from an outer variable");
    } else if (ck->branch_yield_type == NULL) {
        ck->branch_yield_type = yt;
    } else if (!type_assignable(yt, ck->branch_yield_type)) {
        if (type_assignable(ck->branch_yield_type, yt)) {
            ck->branch_yield_type = yt;
        } else {
            diag_add(ck->dl, "R303", st->line, st->col,
                     "inconsistent yield types across branches",
                     "yield compatible types on every branch");
        }
    }
    if (!ck->branch_saw_yield) {
        ck->branch_out_env = env_clone(ck, env);
        ck->branch_saw_yield = true;
    } else {
        for (uint32_t k = 0u; k < ck->branch_base_env; k++) {
            if (env->items[k].is_linear &&
                env->items[k].moved != ck->branch_out_env->items[k].moved) {
                diag_add(ck->dl, "R203", st->line, st->col,
                         "linear value consumed inconsistently across yield branches",
                         "consume linear values in all yielding branches or none");
            }
            merge_loans(&ck->env_arena, &ck->branch_out_env->items[k].loans,
                        &env->items[k].loans);
            ck->branch_out_env->items[k].moved =
                ck->branch_out_env->items[k].moved || env->items[k].moved;
        }
        intersect_cown_neqs(ck->branch_out_env, env);
    }
    check_unconsumed_from(ck, env, ck->branch_base_env, st->line, "yield");
}

bool check_stmt_yield(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty, uint32_t effs) {
    assert(ck != NULL);
    assert(st != NULL);
    if (ck->yield_target == YIELD_NONE) {
        diag_add(ck->dl, "R605", st->line, st->col,
                 "'yield' is only valid inside a value-producing if/match/when/isolate expression",
                 "use 'yield v' inside 'let x = if/match/when/isolate ...'");
        return true;
    }
    const TypeRef *ywant = (ck->yield_target == YIELD_ISOLATE) ? ck->isolate_yield_type
                         : (ck->yield_target == YIELD_BRANCH)
                             ? (ck->branch_yield_type != NULL
                                    ? (const TypeRef *)ck->branch_yield_type
                                    : ck->branch_want_type)
                             : ck->when_yield_type;
    TypeRef *yt = check_expr_expect(ck, st->u.yield_st.value, env, ret_ty, effs,
                                    MODE_TAKE, ywant);
    check_storable_fn_expr(ck, env, st->u.yield_st.value, ywant != NULL ? ywant : yt,
                           "yield", st->line, st->col);
    if (ck->yield_target == YIELD_BRANCH) {
        check_branch_yield(ck, st, env, yt);
        return true;
    }
    const char *yreg = type_find_local_region(ck->prog, yt, 0u);
    if (yreg != NULL) {
        diag_add(ck->dl, "R101", st->line, st->col,
                 "region escape: cannot yield value borrowing a local, cown, or isolate buffer",
                 "yield an owned or value copy");
    } else if (ck->yield_target == YIELD_ISOLATE) {
        if (type_is_linear(ck->prog, yt, 0u)) {
            diag_add(ck->dl, "R608", st->line, st->col,
                     "cannot yield Linear resource from 'isolate' block",
                     "close linear resources inside isolate and yield a Free or Owned value");
        } else if (ck->isolate_yield_type == NULL) {
            ck->isolate_yield_type = yt;
        } else if (!type_assignable(yt, ck->isolate_yield_type)) {
            diag_add(ck->dl, "R303", st->line, st->col,
                     "inconsistent yield types inside isolate block",
                     "yield the same type on every path of isolate");
        }
    } else if (ck->when_yield_type == NULL) {
        ck->when_yield_type = yt;
    } else if (!type_assignable(yt, ck->when_yield_type)) {
        diag_add(ck->dl, "R303", st->line, st->col,
                 "inconsistent yield types across when arms",
                 "yield the same type on every path of the when expression");
    }
    uint32_t base = (ck->yield_target == YIELD_ISOLATE) ? ck->isolate_base_env : ck->when_base_env;
    check_unconsumed_from(ck, env, base, st->line, "yield");
    return true;
}

TypeRef *check_expr_branch(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                           uint32_t effs, const TypeRef *want_ty) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(e->u.branch_stmt != NULL);
    YieldTarget p_tgt = ck->yield_target;
    TypeRef *p_yt = ck->branch_yield_type;
    const TypeRef *p_want = ck->branch_want_type;
    uint32_t p_be = ck->branch_base_env;
    uint32_t p_bs = ck->branch_base_scope;
    Env *p_out = ck->branch_out_env;
    ClosureLoans p_loans = ck->branch_yield_loans;
    bool p_saw = ck->branch_saw_yield;
    uint32_t cur_scope = env->count > 0u ? env->items[env->count - 1u].scope_depth : 0u;
    ck->yield_target = YIELD_BRANCH;
    ck->branch_yield_type = NULL;
    ck->branch_want_type = want_ty;
    ck->branch_base_env = env->count;
    ck->branch_base_scope = cur_scope;
    ck->branch_out_env = NULL;
    memset(&ck->branch_yield_loans, 0, sizeof(ClosureLoans));
    ck->branch_saw_yield = false;
    bool term = (e->kind == EX_IF)
                    ? check_stmt_if(ck, e->u.branch_stmt, env, ret_ty, effs, cur_scope)
                    : check_stmt_match(ck, e->u.branch_stmt, env, ret_ty, effs, cur_scope);
    if (!term) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 e->kind == EX_IF
                     ? "every non-diverging branch of an 'if' expression must yield a value"
                     : "every non-diverging arm of a 'match' expression must yield a value",
                 "end each branch with 'yield expr' (or return/break/continue)");
    } else if (ck->branch_saw_yield && ck->branch_out_env != NULL) {
        for (uint32_t k = 0u; k < env->count; k++) {
            env->items[k].moved = ck->branch_out_env->items[k].moved;
            merge_loans(&ck->env_arena, &env->items[k].loans, &ck->branch_out_env->items[k].loans);
        }
        intersect_cown_neqs(env, ck->branch_out_env);
    }
    TypeRef *res = ck->branch_yield_type != NULL
                       ? ck->branch_yield_type
                       : (want_ty != NULL ? (TypeRef *)(uintptr_t)want_ty : &TY_UNIT);
    ck->last_branch_expr = e;
    ck->last_branch_loans = ck->branch_yield_loans;
    ck->yield_target = p_tgt;
    ck->branch_yield_type = p_yt;
    ck->branch_want_type = p_want;
    ck->branch_base_env = p_be;
    ck->branch_base_scope = p_bs;
    ck->branch_out_env = p_out;
    ck->branch_yield_loans = p_loans;
    ck->branch_saw_yield = p_saw;
    return res;
}
