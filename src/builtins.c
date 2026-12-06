#include "check_int.h"
#include <stdio.h>
#include <string.h>

static bool lookup_math_builtin(const char *name, TypeRef **out_ret,
                                uint32_t *out_arity, uint32_t *out_effs) {
    assert(name != NULL);
    if (strcmp(name, "print_int") == 0) {
        *out_ret = &TY_UNIT;
        *out_arity = 1u;
        *out_effs = 0u;
        return true;
    }
    if (strcmp(name, "div_checked") == 0 || strcmp(name, "div_floor") == 0 ||
        strcmp(name, "div_ceil") == 0 || strcmp(name, "div_exact") == 0 ||
        strcmp(name, "add_checked") == 0 || strcmp(name, "sub_checked") == 0 ||
        strcmp(name, "mul_checked") == 0) {
        *out_ret = &TY_RES_INT;
        *out_arity = 2u;
        *out_effs = 0u;
        return true;
    }
    if (strcmp(name, "div_unchecked") == 0) {
        *out_ret = &TY_INT;
        *out_arity = 2u;
        *out_effs = EFF_PANIC;
        return true;
    }
    return false;
}

static TypeRef *check_test_builtin(Checker *ck, Expr *e, Env *env,
                                   TypeRef *ret_ty, uint32_t effs) {
    bool valid_ret = (strcmp(ret_ty->name, "Result") == 0) &&
                     (ret_ty->arg1 != NULL) && type_eq(ret_ty->arg1, &TY_INT);
    if (!valid_ret) {
        diag_add(ck->dl, "R306", e->line, e->col,
                 "expect/expect_eq only allowed in test blocks or Result(_, Int) functions",
                 "use expect/expect_eq inside a test \"...\" { ... } block");
    }
    if (strcmp(e->u.call.callee, "expect") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expect takes 1 Bool argument",
                     "call expect(cond)");
            return &TY_UNIT;
        }
        TypeRef *ct = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(ct, &TY_BOOL)) {
            diag_add(ck->dl, "R303", e->line, e->col, "expect requires Bool condition",
                     "pass a Bool expression");
        }
        return &TY_UNIT;
    }
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "expect_eq takes 2 Int arguments",
                 "call expect_eq(actual, expected)");
        return &TY_UNIT;
    }
    TypeRef *lt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *rt = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(lt, &TY_INT) || !type_eq(rt, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "expect_eq requires (Int, Int)",
                 "compare two Int expressions");
    }
    return &TY_UNIT;
}

static TypeRef *check_result_builtin(Checker *ck, Expr *e, Env *env,
                                     TypeRef *ret_ty, uint32_t effs) {
    if (strcmp(e->u.call.callee, "is_ok") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "is_ok expects 1 Result argument",
                     "pass a Result(T, E)");
            return &TY_BOOL;
        }
        TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(at->name, "Result") != 0 || at->arg0 == NULL || at->arg1 == NULL) {
            diag_add(ck->dl, "R303", e->line, e->col, "is_ok expects Result(T, E)",
                     "pass a Result value");
        }
        return &TY_BOOL;
    }
    bool want_err = strcmp(e->u.call.callee, "unwrap_err_or") == 0;
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "unwrap_or expects 2 arguments",
                 "pass Result and fallback value");
        return &TY_UNIT;
    }
    TypeRef *rt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_TAKE);
    TypeRef *ft = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_TAKE);
    if (strcmp(rt->name, "Result") != 0 || rt->arg0 == NULL || rt->arg1 == NULL) {
        diag_add(ck->dl, "R303", e->line, e->col, "first argument must be Result(T, E)",
                 "pass a Result value");
        return ft;
    }
    if (type_is_linear(ck->prog, rt->arg0, 0u) || type_is_linear(ck->prog, rt->arg1, 0u)) {
        diag_add(ck->dl, "R201", e->line, e->col, "cannot unwrap_or Result with linear payload",
                 "use try or consume linear payload explicitly");
    }
    TypeRef *exp = want_err ? rt->arg1 : rt->arg0;
    if (!type_eq(ft, exp)) {
        diag_add(ck->dl, "R303", e->line, e->col, "fallback type mismatches Result payload",
                 "pass a matching fallback value");
    }
    return exp;
}

static TypeRef *check_bytes_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    if (strcmp(name, "bytes_len") == 0 || strcmp(name, "bytes_print") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expected 1 Bytes argument", "pass read buf");
            return strcmp(name, "bytes_len") == 0 ? &TY_INT : &TY_UNIT;
        }
        TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(at, &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "expected Bytes argument", "pass Bytes");
        }
        return strcmp(name, "bytes_len") == 0 ? &TY_INT : &TY_UNIT;
    }
    if (strcmp(name, "bytes_push_byte") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "bytes_push_byte expects 2 args",
                     "pass (inout buf, byte)");
            return &TY_RES_UNIT;
        }
        if (e->u.call.args[0].expr->kind != EX_VAR) {
            diag_add(ck->dl, "R302", e->line, e->col, "inout argument must be mutable var",
                     "bind Bytes to a var");
        }
        TypeRef *bty = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_INOUT);
        TypeRef *vty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(bty, &TY_BYTES) || !type_eq(vty, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "bytes_push_byte expects (Bytes, Int)",
                     "check argument types");
        }
        return &TY_RES_UNIT;
    }
    if (e->u.call.arg_count != 3u) {
        diag_add(ck->dl, "R309", e->line, e->col, "bytes_slice expects 3 arguments",
                 "pass (read buf, start, len)");
        return type_make(ck->arena, "Result",
                         type_make(ck->arena, "Slice", type_make(ck->arena, "r", NULL, NULL), NULL),
                         &TY_INT);
    }
    TypeRef *bty = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *sty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *lty = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(bty, &TY_BYTES) || !type_eq(sty, &TY_INT) || !type_eq(lty, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "bytes_slice expects (Bytes, Int, Int)",
                 "check argument types");
    }
    char reg[RAIN_IDENT_LEN_MAX] = "@tmp";
    if (e->u.call.args[0].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R101", e->line, e->col, "cannot slice temporary Bytes expression",
                 "bind Bytes to a local variable first");
    } else {
        VarBind *vb = env_find(env, e->u.call.args[0].expr->u.var_name);
        if (vb != NULL) {
            owner_region_for_var(vb, reg);
        }
    }
    TypeRef *slice_ty = type_make(ck->arena, "Slice", type_make(ck->arena, reg, NULL, NULL), NULL);
    return type_make(ck->arena, "Result", slice_ty, &TY_INT);
}

static TypeRef *check_slice_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    if (strcmp(name, "str_slice") == 0) {
        if (e->u.call.arg_count != 1u || e->u.call.args[0].expr->kind != EX_STR) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "str_slice expects a string literal argument",
                     "pass a string literal like str_slice(\"hello\")");
        } else {
            e->u.call.args[0].expr->resolved_type = &TY_BYTES;
        }
        return type_make(ck->arena, "Slice", type_make(ck->arena, "static", NULL, NULL), NULL);
    }
    if (strcmp(name, "slice_len") == 0 || strcmp(name, "slice_print") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expected 1 Slice argument", "pass Slice");
            return strcmp(name, "slice_len") == 0 ? &TY_INT : &TY_UNIT;
        }
        TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(at->name, "Slice") != 0) {
            diag_add(ck->dl, "R303", e->line, e->col, "expected Slice argument", "pass Slice(r)");
        }
        return strcmp(name, "slice_len") == 0 ? &TY_INT : &TY_UNIT;
    }
    if (strcmp(name, "slice_byte_at") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "slice_byte_at expects 2 arguments",
                     "pass (slice, index)");
            return &TY_RES_INT;
        }
        TypeRef *st = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *it = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(st->name, "Slice") != 0 || !type_eq(it, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "slice_byte_at expects (Slice, Int)",
                     "check argument types");
        }
        return &TY_RES_INT;
    }
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "slice_eq expects 2 Slice arguments",
                 "pass two slices");
        return &TY_BOOL;
    }
    TypeRef *a = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *b = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(a->name, "Slice") != 0 || strcmp(b->name, "Slice") != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "slice_eq expects (Slice, Slice)",
                 "pass two slices");
    }
    return &TY_BOOL;
}

static bool extract_arena_arg(Checker *ck, Expr *arg_expr, Env *env, TypeRef *ret_ty,
                              uint32_t effs, ParamMode mode, TypeRef **out_elem,
                              char out_reg[RAIN_IDENT_LEN_MAX]) {
    if (mode == MODE_INOUT && arg_expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", arg_expr->line, arg_expr->col,
                 "inout arena argument must be mutable variable", "declare arena with var");
    }
    TypeRef *aty = check_expr(ck, arg_expr, env, ret_ty, effs, mode);
    if (strcmp(aty->name, "Arena") != 0 || aty->arg0 == NULL) {
        diag_add(ck->dl, "R303", arg_expr->line, arg_expr->col, "expected Arena(T) argument",
                 "pass an Arena(T) variable");
        *out_elem = &TY_INT;
        strncpy(out_reg, "@err", RAIN_IDENT_LEN_MAX - 1u);
        return false;
    }
    *out_elem = aty->arg0;
    if (arg_expr->kind == EX_VAR) {
        VarBind *vb = env_find(env, arg_expr->u.var_name);
        if (vb != NULL) {
            owner_region_for_var(vb, out_reg);
            return true;
        }
    }
    strncpy(out_reg, "@tmp", RAIN_IDENT_LEN_MAX - 1u);
    return true;
}

static void check_handle_matches_arena(Checker *ck, const TypeRef *hty, const TypeRef *elem_ty,
                                       const char *arena_reg, uint32_t line, uint32_t col) {
    if (strcmp(hty->name, "Handle") != 0 || hty->arg0 == NULL || hty->arg1 == NULL) {
        diag_add(ck->dl, "R303", line, col, "expected Handle(T, r) argument",
                 "pass an arena Handle");
        return;
    }
    if (!type_eq(hty->arg0, elem_ty)) {
        diag_add(ck->dl, "R303", line, col, "handle element type does not match arena element type",
                 "use Handle matching Arena(T)");
        return;
    }
    if (strcmp(hty->arg1->name, arena_reg) != 0) {
        char msg[200];
        snprintf(msg, sizeof(msg),
                 "cross-arena handle misuse: handle belongs to '%s', not '%s'",
                 hty->arg1->name, arena_reg);
        diag_add(ck->dl, "R109", line, col, msg,
                 "use a Handle allocated from this exact Arena");
    }
}

static TypeRef *check_arena_ops_basic(Checker *ck, Expr *e, Env *env,
                                      TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    if (strcmp(name, "arena_new") == 0) {
        if (e->u.call.arg_count != 2u || e->u.call.args[0].expr->kind != EX_TYPE_ARG) {
            diag_add(ck->dl, "R309", e->line, e->col, "arena_new expects (TypeName, cap)",
                     "call arena_new(Node, 64)");
            return &TY_RES_INT;
        }
        const char *tname = e->u.call.args[0].expr->u.type_arg_name;
        e->u.call.args[0].expr->resolved_type = type_make(ck->arena, tname, NULL, NULL);
        TypeRef *cap_ty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(cap_ty, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "arena_new capacity must be Int",
                     "pass an Int capacity");
        }
        TypeRef *elem = type_make(ck->arena, tname, NULL, NULL);
        TypeRef *arena_ty = type_make(ck->arena, "Arena", elem, NULL);
        return type_make(ck->arena, "Result", arena_ty, &TY_INT);
    }
    if (strcmp(name, "arena_free") == 0 || strcmp(name, "arena_len") == 0) {
        bool is_free = strcmp(name, "arena_free") == 0;
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expected 1 Arena argument", "pass arena");
            return is_free ? &TY_UNIT : &TY_INT;
        }
        TypeRef *elem = NULL;
        char areg[RAIN_IDENT_LEN_MAX];
        (void)extract_arena_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                                is_free ? MODE_TAKE : MODE_READ, &elem, areg);
        return is_free ? &TY_UNIT : &TY_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "handle_id expects 1 Handle", "pass Handle");
        return &TY_INT;
    }
    TypeRef *ht = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(ht->name, "Handle") != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "handle_id expects Handle(T, r)", "pass Handle");
    }
    return &TY_INT;
}

static TypeRef *check_arena_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    const char *name = e->u.call.callee;
    if (strcmp(name, "arena_new") == 0 || strcmp(name, "arena_free") == 0 ||
        strcmp(name, "arena_len") == 0 || strcmp(name, "handle_id") == 0) {
        return check_arena_ops_basic(ck, e, env, ret_ty, effs);
    }
    TypeRef *elem = &TY_INT;
    char areg[RAIN_IDENT_LEN_MAX];
    if (strcmp(name, "arena_push") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "arena_push expects (inout a, val)",
                     "pass arena and element");
            return &TY_RES_INT;
        }
        (void)extract_arena_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_INOUT,
                                &elem, areg);
        TypeRef *vty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_TAKE);
        if (!type_eq(vty, elem)) {
            diag_add(ck->dl, "R303", e->line, e->col, "arena_push element type mismatch",
                     "match Arena(T) element type");
        }
        TypeRef *hty = type_make(ck->arena, "Handle", elem, type_make(ck->arena, areg, NULL, NULL));
        return type_make(ck->arena, "Result", hty, &TY_INT);
    }
    if (strcmp(name, "arena_get") == 0 || strcmp(name, "arena_remove") == 0) {
        ParamMode amode = (strcmp(name, "arena_get") == 0) ? MODE_READ : MODE_INOUT;
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "expected (arena, handle)", "pass 2 args");
            return &TY_RES_INT;
        }
        (void)extract_arena_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs, amode, &elem, areg);
        TypeRef *hty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        check_handle_matches_arena(ck, hty, elem, areg, e->line, e->col);
        return (amode == MODE_READ) ? type_make(ck->arena, "Result", elem, &TY_INT) : &TY_RES_UNIT;
    }
    if (e->u.call.arg_count != 3u) {
        diag_add(ck->dl, "R309", e->line, e->col, "arena_set expects (inout a, h, val)",
                 "pass 3 args");
        return &TY_RES_UNIT;
    }
    (void)extract_arena_arg(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_INOUT, &elem, areg);
    TypeRef *hty = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    check_handle_matches_arena(ck, hty, elem, areg, e->line, e->col);
    TypeRef *vty = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_TAKE);
    if (!type_eq(vty, elem)) {
        diag_add(ck->dl, "R303", e->line, e->col, "arena_set element type mismatch",
                 "match Arena(T) element type");
    }
    return &TY_RES_UNIT;
}

static TypeRef *check_cown_builtin(Checker *ck, Expr *e, Env *env,
                                   TypeRef *ret_ty, uint32_t effs) {
    if (strcmp(e->u.call.callee, "cown_new") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "cown_new expects 1 value argument",
                     "pass value to move into Cown(T)");
            return type_make(ck->arena, "Cown", &TY_INT, NULL);
        }
        TypeRef *vty = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_TAKE);
        if (type_is_linear(ck->prog, vty, 0u) || type_extract_region(ck->prog, vty, 0u) != NULL) {
            diag_add(ck->dl, "R602", e->line, e->col,
                     "cannot place linear or region-borrowed value inside Cown",
                     "store an owned or value type without borrowed regions in Cown");
        }
        return type_make(ck->arena, "Cown", vty, NULL);
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "cown op expects 1 Cown argument",
                 "pass a Cown(T)");
        return &TY_INT;
    }
    TypeRef *ct = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(ct->name, "Cown") != 0 || ct->arg0 == NULL) {
        diag_add(ck->dl, "R602", e->line, e->col, "expected Cown(T) argument", "pass a Cown");
        return &TY_INT;
    }
    if (strcmp(e->u.call.callee, "cown_read") == 0) {
        if (ck->when_depth > 0u) {
            diag_add(ck->dl, "R606", e->line, e->col,
                     "cannot call 'cown_read' inside a 'when' block (prevents ABBA deadlock)",
                     "include the cown in the enclosing when(...) clause instead");
        }
        if (!type_is_free(ck->prog, ct->arg0, 0u)) {
            diag_add(ck->dl, "R602", e->line, e->col,
                     "cown_read requires Cown(T) with Free payload",
                     "use when(c) to access non-Free cown payloads");
        }
        return ct->arg0;
    }
    return &TY_INT;
}

static TypeRef *check_net_builtin(Checker *ck, Expr *e, Env *env,
                                  TypeRef *ret_ty, uint32_t effs) {
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "cannot perform blocking Net I/O inside a 'when' block",
                 "perform network I/O outside 'when' blocks");
    }
    if ((effs & EFF_NET) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "net builtin requires unhandled 'Net' effect",
                 "add 'with Net' to function signature or wrap in 'handle Net with ...'");
    }
    if (strcmp(e->u.call.callee, "net_handler_kind") == 0) {
        if (e->u.call.arg_count != 0u) {
            diag_add(ck->dl, "R309", e->line, e->col, "net_handler_kind expects 0 arguments",
                     "call net_handler_kind()");
        }
        return &TY_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "net roundtrip expects 1 Bytes arg",
                 "pass read payload");
        return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
    }
    TypeRef *at = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(at, &TY_BYTES)) {
        diag_add(ck->dl, "R303", e->line, e->col, "net roundtrip expects Bytes",
                 "pass a read Bytes argument");
    }
    return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
}

static TypeRef *check_files_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "cannot perform blocking Files I/O inside a 'when' block",
                 "perform file I/O outside 'when' blocks");
    }
    if ((effs & EFF_FILES) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "file builtin requires unhandled 'Files' effect",
                 "add 'with Files' or wrap in 'handle Files with OsFiles / MockFiles'");
    }
    if (strcmp(e->u.call.callee, "file_write") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "file_write expects (read path, read data)",
                     "pass 2 Bytes arguments");
            return &TY_RES_INT;
        }
        TypeRef *p = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *d = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(p, &TY_BYTES) || !type_eq(d, &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "file_write expects (Bytes, Bytes)",
                     "pass Bytes path and Bytes content");
        }
        return &TY_RES_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "file_read expects (read path)",
                 "pass 1 Bytes argument");
        return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
    }
    TypeRef *p = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(p, &TY_BYTES)) {
        diag_add(ck->dl, "R303", e->line, e->col, "file_read expects Bytes path", "pass Bytes");
    }
    return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
}

static TypeRef *check_clock_builtin(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    if ((effs & EFF_CLOCK) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "clock builtin requires 'Clock' effect",
                 "add 'with Clock' or wrap in 'handle Clock with OsClock / MockClock'");
    }
    if (strcmp(e->u.call.callee, "clock_now_ms") == 0) {
        if (e->u.call.arg_count != 0u) {
            diag_add(ck->dl, "R309", e->line, e->col,
                     "clock_now_ms takes 0 args", "remove arg");
        }
        return &TY_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col,
                 "clock_tick takes 1 Int arg", "pass delta_ms");
        return &TY_UNIT;
    }
    TypeRef *dt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(dt, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "clock_tick expects Int", "pass Int");
    }
    return &TY_UNIT;
}

static TypeRef *check_env_stdio_builtin(Checker *ck, Expr *e, Env *env,
                                        TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "env_get") == 0 || strcmp(c, "env_mock_set") == 0) {
        if ((effs & EFF_ENV) == 0u) {
            diag_add(ck->dl, "R501", e->line, e->col, "env builtin requires 'Env' effect",
                     "add 'with Env' or wrap in 'handle Env with OsEnv / MockEnv'");
        }
        if (strcmp(c, "env_get") == 0) {
            if (e->u.call.arg_count != 1u) {
                diag_add(ck->dl, "R309", e->line, e->col,
                         "env_get takes 1 Bytes key", "pass key");
                return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
            }
            TypeRef *kt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
            if (!type_eq(kt, &TY_BYTES)) {
                diag_add(ck->dl, "R303", e->line, e->col, "env_get expects Bytes", "pass Bytes");
            }
            return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
        }
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col,
                     "env_mock_set takes (k, v)", "pass 2 Bytes");
            return &TY_UNIT;
        }
        TypeRef *kt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *vt = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(kt, &TY_BYTES) || !type_eq(vt, &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "env_mock_set expects (Bytes, Bytes)",
                     "pass Bytes");
        }
        return &TY_UNIT;
    }
    if ((effs & EFF_STDIO) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "stdio builtin requires 'Stdio' effect",
                 "add 'with Stdio' or wrap in 'handle Stdio with OsStdio / MockStdio'");
    }
    if (strcmp(c, "stdio_mock_len") == 0) {
        if (e->u.call.arg_count != 0u) {
            diag_add(ck->dl, "R309", e->line, e->col,
                     "stdio_mock_len takes 0 args", "remove arg");
        }
        return &TY_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "stdio_write takes 1 Bytes arg", "pass Bytes");
        return &TY_INT;
    }
    TypeRef *mt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(mt, &TY_BYTES)) {
        diag_add(ck->dl, "R303", e->line, e->col, "stdio_write expects Bytes", "pass Bytes");
    }
    return &TY_INT;
}

static bool check_cap_builtins(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                               uint32_t effs, TypeRef **out_type) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "net_handler_kind") == 0 || strcmp(c, "net_loopback_roundtrip") == 0 ||
        strcmp(c, "tcp_echo_roundtrip") == 0) {
        *out_type = check_net_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "file_write") == 0 || strcmp(c, "file_read") == 0) {
        *out_type = check_files_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "clock_now_ms") == 0 || strcmp(c, "clock_tick") == 0) {
        *out_type = check_clock_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "env_get") == 0 || strcmp(c, "env_mock_set") == 0 ||
        strcmp(c, "stdio_write") == 0 || strcmp(c, "stdio_mock_len") == 0) {
        *out_type = check_env_stdio_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    return false;
}

bool check_builtin_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                        uint32_t effs, TypeRef **out_type) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(out_type != NULL);
    if (e->u.call.callee_mod[0] != '\0') {
        return false;
    }
    const char *c = e->u.call.callee;
    if (strcmp(c, "expect") == 0 || strcmp(c, "expect_eq") == 0) {
        *out_type = check_test_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "cown_new") == 0 || strcmp(c, "cown_id") == 0 ||
        strcmp(c, "cown_read") == 0) {
        *out_type = check_cown_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (check_cap_builtins(ck, e, env, ret_ty, effs, out_type) ||
        check_sys_builtin_call(ck, e, env, ret_ty, effs, out_type)) {
        return true;
    }
    if (strcmp(c, "is_ok") == 0 || strcmp(c, "unwrap_or") == 0 || strcmp(c, "unwrap_err_or") == 0) {
        *out_type = check_result_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "bytes_len") == 0 || strcmp(c, "bytes_print") == 0 ||
        strcmp(c, "bytes_push_byte") == 0 || strcmp(c, "bytes_slice") == 0) {
        *out_type = check_bytes_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "str_slice") == 0 || strcmp(c, "slice_len") == 0 ||
        strcmp(c, "slice_print") == 0 || strcmp(c, "slice_byte_at") == 0 ||
        strcmp(c, "slice_eq") == 0) {
        *out_type = check_slice_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "arena_new") == 0 || strcmp(c, "arena_free") == 0 ||
        strcmp(c, "arena_len") == 0 || strcmp(c, "arena_push") == 0 ||
        strcmp(c, "arena_get") == 0 || strcmp(c, "arena_set") == 0 ||
        strcmp(c, "arena_remove") == 0 || strcmp(c, "handle_id") == 0) {
        *out_type = check_arena_builtin(ck, e, env, ret_ty, effs);
        return true;
    }
    TypeRef *bret = NULL;
    uint32_t barity = 0u;
    uint32_t beffs = 0u;
    if (lookup_math_builtin(c, &bret, &barity, &beffs)) {
        if ((beffs & ~effs) != 0u) {
            diag_add(ck->dl, "R501", e->line, e->col, "builtin requires unhandled 'Panic' effect",
                     "use checked alternative (e.g. div_checked) or add 'with Panic'");
        }
        if (e->u.call.arg_count != barity) {
            diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for builtin",
                     "check builtin arity");
        }
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            TypeRef *at = check_expr(ck, e->u.call.args[i].expr, env, ret_ty, effs, MODE_READ);
            if (!type_eq(at, &TY_INT)) {
                diag_add(ck->dl, "R303", e->u.call.args[i].line, 1u, "builtin expects Int",
                         "pass an Int");
            }
        }
        *out_type = bret;
        return true;
    }
    return false;
}
