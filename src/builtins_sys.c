#include "check_int.h"
#include <string.h>

static TypeRef *resolve_type_arg_expr(Checker *ck, Expr *ta) {
    TypeRef *t = ta->type_arg_ref != NULL ? ta->type_arg_ref
                                          : type_make(ck->arena, ta->u.type_arg_name, NULL, NULL);
    ta->resolved_type = t;
    return t;
}

static void check_map_set_key_type(Checker *ck, const TypeRef *kt, uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(kt != NULL);
    if (type_forbidden_in_container(ck->prog, kt)) {
        diag_add(ck->dl, "R303", line, col, "Map/Set key cannot be linear or region-borrowed",
                 "use value or owned key type without regions");
        return;
    }
    check_decl_type_wf_in_fn(ck, kt, line);
    if (!type_implements_trait(ck->prog, "Eq", kt) ||
        !type_implements_trait(ck->prog, "Hash", kt)) {
        diag_add(ck->dl, "R315", line, col, "Map/Set key type must implement both Eq and Hash",
                 "add 'impl Eq for Key' and 'impl Hash for Key'");
    }
}

static TypeRef *check_map_basic(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "map_new") == 0) {
        if (e->u.call.arg_count != 3u || e->u.call.args[0].expr->kind != EX_TYPE_ARG ||
            e->u.call.args[1].expr->kind != EX_TYPE_ARG) {
            diag_add(ck->dl, "R309", e->line, e->col, "map_new expects (KeyType, ValType, cap)",
                     "call map_new(Bytes, Int, 16)");
            return &TY_RES_INT;
        }
        TypeRef *kt = resolve_type_arg_expr(ck, e->u.call.args[0].expr);
        TypeRef *vt = resolve_type_arg_expr(ck, e->u.call.args[1].expr);
        TypeRef *ct = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(ct, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "map_new cap must be Int", "pass Int");
        }
        check_map_set_key_type(ck, kt, e->line, e->col);
        if (type_forbidden_in_container(ck->prog, vt)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "Map value cannot be linear or region-borrowed",
                     "store value or owned elements without regions in Map");
        } else {
            check_decl_type_wf_in_fn(ck, vt, e->line);
        }
        return type_make(ck->arena, "Result", type_make(ck->arena, "Map", kt, vt), &TY_INT);
    }
    bool is_free = strcmp(c, "map_free") == 0;
    bool is_clear = strcmp(c, "map_clear") == 0;
    bool is_keys = strcmp(c, "map_keys") == 0;
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "expected 1 Map argument", "pass Map");
        return (is_free || is_clear) ? &TY_UNIT : &TY_INT;
    }
    if (is_clear && e->u.call.args[0].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", e->line, e->col, "inout Map must be mutable var", "use var");
    }
    ParamMode mode = is_free ? MODE_TAKE : (is_clear ? MODE_INOUT : MODE_READ);
    TypeRef *mt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, mode);
    if (strcmp(mt->name, "Map") != 0 || mt->arg0 == NULL || mt->arg1 == NULL) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected Map(K, V)", "pass Map(K, V)");
        return (is_free || is_clear) ? &TY_UNIT : &TY_INT;
    }
    if (is_keys) {
        return type_make(ck->arena, "Result", type_make(ck->arena, "List", mt->arg0, NULL),
                         &TY_INT);
    }
    return (is_free || is_clear) ? &TY_UNIT : &TY_INT;
}

static TypeRef *check_map_slice_ops(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    bool is_has = strcmp(c, "map_has_slice") == 0;
    bool is_view = strcmp(c, "map_get_view") == 0;
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for map slice op",
                 "pass (read map, slice)");
        return is_has ? &TY_BOOL : &TY_RES_INT;
    }
    TypeRef *mt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *st = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(mt->name, "Map") != 0 || mt->arg0 == NULL || mt->arg1 == NULL ||
        strcmp(mt->arg0->name, "Bytes") != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected Map(Bytes, V)",
                 "use Map(Bytes, V) with borrowed slice lookup");
        return is_has ? &TY_BOOL : &TY_RES_INT;
    }
    if (strcmp(st->name, "Slice") != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected Slice key",
                 "pass a Slice(r) as second argument");
    }
    if (is_has) { return &TY_BOOL; }
    if (!is_view) { return type_make(ck->arena, "Result", mt->arg1, &TY_INT); }
    if (strcmp(mt->arg1->name, "Bytes") != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "map_get_view requires Map(Bytes, Bytes)",
                 "use map_get_slice for non-Bytes values");
    }
    char reg[RAIN_IDENT_LEN_MAX] = "@tmp";
    if (e->u.call.args[0].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R101", e->line, e->col, "cannot borrow view from temporary Map",
                 "bind Map to a local variable first");
    } else {
        VarBind *vb = env_find(env, e->u.call.args[0].expr->u.var_name);
        if (vb != NULL) { owner_region_for_var(vb, reg); }
    }
    TypeRef *sl = type_make(ck->arena, "Slice", type_make(ck->arena, reg, NULL, NULL), NULL);
    return type_make(ck->arena, "Result", sl, &TY_INT);
}

static TypeRef *check_map_ops(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "map_has_slice") == 0 || strcmp(c, "map_get_slice") == 0 ||
        strcmp(c, "map_get_view") == 0) {
        return check_map_slice_ops(ck, e, env, ret_ty, effs);
    }
    if (strcmp(c, "map_new") == 0 || strcmp(c, "map_free") == 0 || strcmp(c, "map_len") == 0 ||
        strcmp(c, "map_cap") == 0 || strcmp(c, "map_clear") == 0 || strcmp(c, "map_keys") == 0) {
        return check_map_basic(ck, e, env, ret_ty, effs);
    }
    bool is_put = strcmp(c, "map_put") == 0;
    bool is_mut = is_put || strcmp(c, "map_remove") == 0;
    uint32_t want = is_put ? 3u : 2u;
    if (e->u.call.arg_count != want) {
        diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for map op",
                 "check map builtin signature");
        return strcmp(c, "map_has") == 0 ? &TY_BOOL : &TY_RES_INT;
    }
    if (is_mut && e->u.call.args[0].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", e->line, e->col, "inout Map must be mutable var", "use var");
    }
    TypeRef *mt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                             is_mut ? MODE_INOUT : MODE_READ);
    if (strcmp(mt->name, "Map") != 0 || mt->arg0 == NULL || mt->arg1 == NULL) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected Map(K, V)", "pass Map(K, V)");
        return strcmp(c, "map_has") == 0 ? &TY_BOOL : &TY_RES_INT;
    }
    check_map_set_key_sync(ck, mt->arg0, e->line, e->col);
    TypeRef *kt = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(kt, mt->arg0)) {
        diag_add(ck->dl, "R303", e->line, e->col, "map key type mismatch", "match K");
    }
    if (is_put) {
        TypeRef *vt = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(vt, mt->arg1)) {
            diag_add(ck->dl, "R303", e->line, e->col, "map value type mismatch", "match V");
        }
        return type_make(ck->arena, "Result", &TY_BOOL, &TY_INT);
    }
    if (strcmp(c, "map_has") == 0) { return &TY_BOOL; }
    return type_make(ck->arena, "Result", mt->arg1, &TY_INT);
}

static TypeRef *check_set_ops(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "set_new") == 0) {
        if (e->u.call.arg_count != 2u || e->u.call.args[0].expr->kind != EX_TYPE_ARG) {
            diag_add(ck->dl, "R309", e->line, e->col, "set_new expects (KeyType, cap)",
                     "call set_new(Bytes, 16)");
            return &TY_RES_INT;
        }
        TypeRef *kt = resolve_type_arg_expr(ck, e->u.call.args[0].expr);
        TypeRef *ct = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(ct, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "set_new cap must be Int", "pass Int");
        }
        check_map_set_key_type(ck, kt, e->line, e->col);
        return type_make(ck->arena, "Result", type_make(ck->arena, "Set", kt, NULL), &TY_INT);
    }
    bool is_one = strcmp(c, "set_free") == 0 || strcmp(c, "set_len") == 0 ||
                  strcmp(c, "set_cap") == 0 || strcmp(c, "set_clear") == 0;
    uint32_t want = is_one ? 1u : 2u;
    if (e->u.call.arg_count != want) {
        diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for set op",
                 "check set builtin signature");
        return is_one ? &TY_UNIT : &TY_BOOL;
    }
    bool is_mut = strcmp(c, "set_clear") == 0 || strcmp(c, "set_add") == 0 ||
                  strcmp(c, "set_remove") == 0;
    if (is_mut && e->u.call.args[0].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", e->line, e->col, "inout Set must be mutable var", "use var");
    }
    ParamMode mode = strcmp(c, "set_free") == 0 ? MODE_TAKE : (is_mut ? MODE_INOUT : MODE_READ);
    TypeRef *st = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, mode);
    if (strcmp(st->name, "Set") != 0 || st->arg0 == NULL) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected Set(K)", "pass Set(K)");
        return is_one ? &TY_UNIT : &TY_BOOL;
    }
    if (is_one) {
        return (strcmp(c, "set_free") == 0 || strcmp(c, "set_clear") == 0) ? &TY_UNIT : &TY_INT;
    }
    if (strcmp(c, "set_has_slice") == 0) {
        if (strcmp(st->arg0->name, "Bytes") != 0) {
            diag_add(ck->dl, "R303", e->line, e->col, "set_has_slice requires Set(Bytes)",
                     "use Set(Bytes) with borrowed slice lookup");
        }
        TypeRef *kt = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(kt->name, "Slice") != 0) {
            diag_add(ck->dl, "R303", e->line, e->col, "expected Slice key",
                     "pass a Slice(r) as second argument");
        }
        return &TY_BOOL;
    }
    check_map_set_key_sync(ck, st->arg0, e->line, e->col);
    TypeRef *kt = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(kt, st->arg0)) {
        diag_add(ck->dl, "R303", e->line, e->col, "set key type mismatch", "match K");
    }
    if (strcmp(c, "set_add") == 0) { return type_make(ck->arena, "Result", &TY_BOOL, &TY_INT); }
    return &TY_BOOL;
}

static TypeRef *check_list_basic(Checker *ck, Expr *e, Env *env,
                                 TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "list_new") == 0) {
        if (e->u.call.arg_count != 2u || e->u.call.args[0].expr->kind != EX_TYPE_ARG) {
            diag_add(ck->dl, "R309", e->line, e->col, "list_new expects (TypeName, cap)",
                     "call list_new(Int, 64)");
            return &TY_RES_INT;
        }
        Expr *ta = e->u.call.args[0].expr;
        TypeRef *et = ta->type_arg_ref != NULL ? ta->type_arg_ref
                                               : type_make(ck->arena, ta->u.type_arg_name,
                                                           NULL, NULL);
        ta->resolved_type = et;
        TypeRef *ct = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(ct, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "list_new cap must be Int", "pass Int");
        }
        if (type_forbidden_in_container(ck->prog, et)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "List element cannot be linear or region-borrowed",
                     "store value or owned elements without regions in List");
        } else {
            check_decl_type_wf_in_fn(ck, et, e->line);
        }
        return type_make(ck->arena, "Result", type_make(ck->arena, "List", et, NULL), &TY_INT);
    }
    bool is_free = strcmp(c, "list_free") == 0;
    bool is_clear = strcmp(c, "list_clear") == 0;
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "expected 1 List argument", "pass List");
        return (is_free || is_clear) ? &TY_UNIT : &TY_INT;
    }
    if (is_clear && e->u.call.args[0].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", e->line, e->col, "inout List must be mutable var", "use var");
    }
    ParamMode mode = is_free ? MODE_TAKE : (is_clear ? MODE_INOUT : MODE_READ);
    TypeRef *lt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, mode);
    if (strcmp(lt->name, "List") != 0 || lt->arg0 == NULL) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected List(T) argument", "pass List(T)");
    }
    return (is_free || is_clear) ? &TY_UNIT : &TY_INT;
}

static TypeRef *check_list_ops(Checker *ck, Expr *e, Env *env,
                               TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "list_new") == 0 || strcmp(c, "list_free") == 0 ||
        strcmp(c, "list_len") == 0 || strcmp(c, "list_cap") == 0 ||
        strcmp(c, "list_clear") == 0) {
        return check_list_basic(ck, e, env, ret_ty, effs);
    }
    bool mut_list = strcmp(c, "list_get") != 0;
    bool cswap = strcmp(c, "list_cswap") == 0;
    bool swap = strcmp(c, "list_swap") == 0 || cswap;
    uint32_t want_args = (strcmp(c, "list_pop") == 0) ? 1u
                       : cswap ? 4u
                       : (swap || strcmp(c, "list_set") == 0) ? 3u : 2u;
    if (e->u.call.arg_count != want_args) {
        diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for list op",
                 "check list builtin signature");
        return &TY_RES_INT;
    }
    if (mut_list && e->u.call.args[0].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", e->line, e->col, "inout List must be mutable var", "use var");
    }
    TypeRef *lt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                             mut_list ? MODE_INOUT : MODE_READ);
    if (strcmp(lt->name, "List") != 0 || lt->arg0 == NULL) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected List(T)", "pass List(T)");
        return &TY_RES_INT;
    }
    TypeRef *et = lt->arg0;
    if (strcmp(c, "list_pop") == 0) {
        return type_make(ck->arena, "Result", et, &TY_INT);
    }
    if (strcmp(c, "list_push") == 0) {
        TypeRef *vt = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_TAKE);
        if (!type_eq(vt, et)) {
            diag_add(ck->dl, "R303", e->line, e->col, "list_push value mismatch", "match T");
        }
        return &TY_RES_INT;
    }
    TypeRef *it = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(it, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "list index must be Int", "pass Int");
    }
    if (strcmp(c, "list_get") == 0) {
        return type_make(ck->arena, "Result", et, &TY_INT);
    }
    TypeRef *vt = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs,
                             swap ? MODE_READ : MODE_TAKE);
    if (!type_eq(vt, swap ? &TY_INT : et)) {
        diag_add(ck->dl, "R303", e->line, e->col, "list argument type mismatch",
                 swap ? "pass an Int index" : "match the element type");
    }
    if (cswap) {
        TypeRef *bt = check_expr(ck, e->u.call.args[3].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(bt, &TY_BOOL)) {
            diag_add(ck->dl, "R303", e->line, e->col, "list_cswap condition must be Bool",
                     "pass a Bool condition");
        }
    }
    return &TY_RES_UNIT;
}

static TypeRef *check_file_ext_ops(Checker *ck, Expr *e, Env *env,
                                   TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "cannot perform blocking Files I/O inside a 'when' block",
                 "perform file I/O outside 'when' blocks");
    }
    if ((effs & EFF_FILES) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "file op requires 'Files' effect",
                 "add 'with Files' or wrap in 'handle Files with OsFiles / MockFiles'");
    }
    if (strcmp(c, "file_exists") == 0 || strcmp(c, "file_remove") == 0) {
        bool is_ex = strcmp(c, "file_exists") == 0;
        if (e->u.call.arg_count != 1u ||
            !type_eq(check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ),
                     &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "file op expects (read Bytes)",
                     "pass path as Bytes");
        }
        return is_ex ? &TY_BOOL : &TY_RES_UNIT;
    }
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "file op expects 2 args", "check signature");
        return strcmp(c, "file_rename") == 0 ? &TY_RES_UNIT : &TY_RES_INT;
    }
    TypeRef *a0 = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *a1 = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(c, "file_rename") == 0) {
        if (!type_eq(a0, &TY_BYTES) || !type_eq(a1, &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "file_rename expects (Bytes, Bytes)",
                     "pass old and new paths");
        }
        return &TY_RES_UNIT;
    }
    if (!type_eq(a0, &TY_BYTES) || !type_eq(a1, &TY_BYTEBUF)) {
        diag_add(ck->dl, "R303", e->line, e->col, "file_append_buf expects (Bytes, ByteBuf)",
                 "pass path and ByteBuf");
    }
    return &TY_RES_INT;
}

static TypeRef *check_buf_slice_and_files(Checker *ck, Expr *e, Env *env,
                                          TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "buf_slice") == 0) {
        if (e->u.call.arg_count != 3u) {
            diag_add(ck->dl, "R309", e->line, e->col, "buf_slice expects (read b, start, len)",
                     "pass 3 arguments");
            return type_make(ck->arena, "Result",
                             type_make(ck->arena, "Slice", type_make(ck->arena, "r", NULL, NULL),
                                       NULL),
                             &TY_INT);
        }
        TypeRef *bt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *st = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *lt = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(bt, &TY_BYTEBUF) || !type_eq(st, &TY_INT) || !type_eq(lt, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "buf_slice expects (ByteBuf, Int, Int)",
                     "check argument types");
        }
        char reg[RAIN_IDENT_LEN_MAX] = "@tmp";
        if (e->u.call.args[0].expr->kind != EX_VAR) {
            diag_add(ck->dl, "R101", e->line, e->col, "cannot slice temporary ByteBuf",
                     "bind ByteBuf to a local variable first");
        } else {
            VarBind *vb = env_find(env, e->u.call.args[0].expr->u.var_name);
            if (vb != NULL) { owner_region_for_var(vb, reg); }
        }
        TypeRef *sl = type_make(ck->arena, "Slice", type_make(ck->arena, reg, NULL, NULL), NULL);
        return type_make(ck->arena, "Result", sl, &TY_INT);
    }
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "cannot perform blocking Files I/O inside a 'when' block",
                 "perform file I/O outside 'when' blocks");
    }
    if ((effs & EFF_FILES) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "file buffer op requires 'Files' effect",
                 "add 'with Files' or wrap in 'handle Files with OsFiles / MockFiles'");
    }
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "file buffer op expects 2 args", "check args");
        return strcmp(c, "file_read_buf") == 0
                   ? type_make(ck->arena, "Result", &TY_BYTEBUF, &TY_INT)
                   : &TY_RES_INT;
    }
    TypeRef *a0 = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *a1 = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(c, "file_read_buf") == 0) {
        if (!type_eq(a0, &TY_BYTES) || !type_eq(a1, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "file_read_buf expects (Bytes, Int)",
                     "pass path and cap");
        }
        return type_make(ck->arena, "Result", &TY_BYTEBUF, &TY_INT);
    }
    if (!type_eq(a0, &TY_BYTES) || !type_eq(a1, &TY_BYTEBUF)) {
        diag_add(ck->dl, "R303", e->line, e->col, "file_write_buf expects (Bytes, ByteBuf)",
                 "pass path and ByteBuf");
    }
    return &TY_RES_INT;
}

static TypeRef *check_buf_ops(Checker *ck, Expr *e, Env *env,
                              TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "file_append_buf") == 0 || strcmp(c, "file_rename") == 0 ||
        strcmp(c, "file_remove") == 0 || strcmp(c, "file_exists") == 0) {
        return check_file_ext_ops(ck, e, env, ret_ty, effs);
    }
    if (strcmp(c, "buf_slice") == 0 || strcmp(c, "file_read_buf") == 0 ||
        strcmp(c, "file_write_buf") == 0) {
        return check_buf_slice_and_files(ck, e, env, ret_ty, effs);
    }
    if (strcmp(c, "buf_new") == 0) {
        if (e->u.call.arg_count != 1u ||
            !type_eq(check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ),
                     &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "buf_new expects (Int)", "pass cap");
        }
        return type_make(ck->arena, "Result", &TY_BYTEBUF, &TY_INT);
    }
    if (strcmp(c, "buf_free") == 0 || strcmp(c, "buf_len") == 0 ||
        strcmp(c, "buf_cap") == 0 || strcmp(c, "buf_clear") == 0) {
        bool is_free = strcmp(c, "buf_free") == 0;
        bool is_clear = strcmp(c, "buf_clear") == 0;
        if (is_clear && e->u.call.arg_count == 1u && e->u.call.args[0].expr->kind != EX_VAR) {
            diag_add(ck->dl, "R302", e->line, e->col, "inout ByteBuf must be var", "declare var");
        }
        ParamMode mode = is_free ? MODE_TAKE : (is_clear ? MODE_INOUT : MODE_READ);
        if (e->u.call.arg_count != 1u ||
            !type_eq(check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, mode),
                     &TY_BYTEBUF)) {
            diag_add(ck->dl, "R303", e->line, e->col, "expected 1 ByteBuf", "pass ByteBuf");
        }
        return (is_free || is_clear) ? &TY_UNIT : &TY_INT;
    }
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "buf op expects 2 args", "check signature");
        return strcmp(c, "buf_byte_at") == 0 ? &TY_RES_INT : &TY_RES_UNIT;
    }
    bool is_read = strcmp(c, "buf_byte_at") == 0;
    if (!is_read && e->u.call.args[0].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", e->line, e->col, "inout ByteBuf must be var", "declare var");
    } else if (!is_read) {
        check_expr_alias_owner(ck, env, e->u.call.args[0].expr->u.var_name,
                               e->u.call.args[1].expr, e->line);
    }
    TypeRef *b0 = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                             is_read ? MODE_READ : MODE_INOUT);
    TypeRef *a1 = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    bool ok1 = (strcmp(c, "buf_append_bytes") == 0) ? type_eq(a1, &TY_BYTES)
             : (strcmp(c, "buf_append_slice") == 0) ? (strcmp(a1->name, "Slice") == 0)
             : (strcmp(c, "buf_append_float") == 0) ? type_eq(a1, &TY_FLOAT64)
             : type_eq(a1, &TY_INT);
    if (!type_eq(b0, &TY_BYTEBUF) || !ok1) {
        diag_add(ck->dl, "R303", e->line, e->col, "buf op argument mismatch", "check types");
    }
    return is_read ? &TY_RES_INT : &TY_RES_UNIT;
}

static TypeRef *check_bytes_slice_ext(Checker *ck, Expr *e, Env *env,
                                      TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "bytes_from_slice") == 0 || strcmp(c, "slice_parse_int") == 0 ||
        strcmp(c, "slice_parse_float") == 0) {
        bool to_bytes = strcmp(c, "bytes_from_slice") == 0;
        bool to_flt = strcmp(c, "slice_parse_float") == 0;
        if (e->u.call.arg_count != 1u ||
            strcmp(check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ)->name,
                   "Slice") != 0) {
            diag_add(ck->dl, "R303", e->line, e->col, "expected 1 Slice argument", "pass Slice");
        }
        if (to_bytes) { return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT); }
        if (to_flt) { return type_make(ck->arena, "Result", &TY_FLOAT64, &TY_INT); }
        return &TY_RES_INT;
    }
    if (strcmp(c, "slice_find_byte") == 0) {
        if (e->u.call.arg_count != 3u) {
            diag_add(ck->dl, "R309", e->line, e->col, "slice_find_byte expects 3 args",
                     "pass (slice, start, byte)");
            return &TY_RES_INT;
        }
        TypeRef *s = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *a = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *b = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(s->name, "Slice") != 0 || !type_eq(a, &TY_INT) || !type_eq(b, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "slice_find_byte expects (Slice, Int, Int)",
                     "check types");
        }
        return &TY_RES_INT;
    }
    if (e->u.call.arg_count != 2u) {
        diag_add(ck->dl, "R309", e->line, e->col, "expected 2 arguments", "check arity");
        return &TY_RES_UNIT;
    }
    if (strcmp(c, "slice_eq_bytes") == 0) {
        TypeRef *s = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *b = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (strcmp(s->name, "Slice") != 0 || !type_eq(b, &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "slice_eq_bytes expects (Slice, Bytes)",
                     "check types");
        }
        return &TY_BOOL;
    }
    bool mut0 = strcmp(c, "bytes_append") == 0 || strcmp(c, "bytes_append_int") == 0;
    if (mut0 && e->u.call.args[0].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", e->line, e->col, "inout Bytes must be var", "declare var");
    }
    TypeRef *a0 = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                             mut0 ? MODE_INOUT : MODE_READ);
    TypeRef *a1 = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    bool want_bytes1 = strcmp(c, "bytes_eq") == 0 || strcmp(c, "bytes_append") == 0;
    if (!type_eq(a0, &TY_BYTES) || !type_eq(a1, want_bytes1 ? &TY_BYTES : &TY_INT)) {
        char msg[180];
        snprintf(msg, sizeof(msg), "%s expects (Bytes, %s), got (%s, %s)",
                 c, want_bytes1 ? "Bytes" : "Int", a0->name, a1->name);
        const char *hint = (strcmp(a0->name, "Result") == 0 || strcmp(a1->name, "Result") == 0)
                               ? "unwrap Result with 'try' or 'match' first"
                               : "match required Bytes/Int argument types";
        diag_add(ck->dl, "R303", e->line, e->col, msg, hint);
    }
    if (strcmp(c, "bytes_eq") == 0) { return &TY_BOOL; }
    if (strcmp(c, "bytes_byte_at") == 0) { return &TY_RES_INT; }
    return &TY_RES_UNIT;
}

static TypeRef *check_args_builtin(Checker *ck, Expr *e, Env *env,
                                   TypeRef *ret_ty, uint32_t effs) {
    if ((effs & EFF_ENV) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "args builtin requires 'Env' effect",
                 "add 'with Env' or wrap in 'handle Env with OsEnv / MockEnv'");
    }
    if (strcmp(e->u.call.callee, "args_count") == 0) {
        if (e->u.call.arg_count != 0u) {
            diag_add(ck->dl, "R309", e->line, e->col, "args_count takes 0 args", "remove arg");
        }
        return &TY_INT;
    }
    if (e->u.call.arg_count != 1u ||
        !type_eq(check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ), &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "args_get expects (Int)", "pass index");
    }
    return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
}

static TypeRef *check_tcp_buf_and_timeout(Checker *ck, Expr *e, Env *env,
                                          TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "tcp_set_timeout") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "tcp_set_timeout expects (read s, ms)",
                     "pass TcpStream and Int ms");
            return &TY_RES_UNIT;
        }
        TypeRef *s = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *ms = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(s, &TY_TCP_STREAM) || !type_eq(ms, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "tcp_set_timeout expects (TcpStream, Int)",
                     "check types");
        }
        return &TY_RES_UNIT;
    }
    if (e->u.call.arg_count != 3u) {
        diag_add(ck->dl, "R309", e->line, e->col, "tcp_recv_buf expects (read s, inout buf, max)",
                 "pass TcpStream, ByteBuf, Int");
        return &TY_RES_INT;
    }
    if (e->u.call.args[1].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", e->line, e->col, "inout ByteBuf must be mutable var", "use var");
    }
    TypeRef *s = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *b = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_INOUT);
    TypeRef *m = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_READ);
    if (!type_eq(s, &TY_TCP_STREAM) || !type_eq(b, &TY_BYTEBUF) || !type_eq(m, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "tcp_recv_buf expects (TcpStream, ByteBuf, Int)", "check types");
    }
    return &TY_RES_INT;
}

static TypeRef *check_tcp_and_args(Checker *ck, Expr *e, Env *env,
                                   TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "args_count") == 0 || strcmp(c, "args_get") == 0) {
        return check_args_builtin(ck, e, env, ret_ty, effs);
    }
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "cannot perform blocking TCP I/O inside a 'when' block",
                 "perform TCP I/O outside 'when' blocks");
    }
    if ((effs & EFF_NET) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "tcp builtin requires 'Net' effect",
                 "add 'with Net' or wrap in 'handle Net with Blocking / IoUring'");
    }
    if (strcmp(c, "tcp_recv_buf") == 0 || strcmp(c, "tcp_set_timeout") == 0) {
        return check_tcp_buf_and_timeout(ck, e, env, ret_ty, effs);
    }
    if (strcmp(c, "tcp_listen") == 0 || strcmp(c, "tcp_connect_local") == 0) {
        bool is_lst = strcmp(c, "tcp_listen") == 0;
        if (e->u.call.arg_count != 1u ||
            !type_eq(check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ),
                     &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "tcp port must be Int", "pass port");
        }
        return type_make(ck->arena, "Result", is_lst ? &TY_TCP_LISTENER : &TY_TCP_STREAM, &TY_INT);
    }
    if (strcmp(c, "tcp_send") == 0 || strcmp(c, "tcp_send_buf") == 0) {
        bool is_buf = strcmp(c, "tcp_send_buf") == 0;
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col,
                     "tcp_send expects 2 args", "pass stream, data");
            return &TY_RES_INT;
        }
        TypeRef *s = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *d = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(s, &TY_TCP_STREAM) || !type_eq(d, is_buf ? &TY_BYTEBUF : &TY_BYTES)) {
            diag_add(ck->dl, "R303", e->line, e->col, "tcp_send type mismatch", "check types");
        }
        return &TY_RES_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "tcp op expects 1 arg", "check arity");
        return &TY_UNIT;
    }
    bool is_lst = strcmp(c, "tcp_local_port") == 0 || strcmp(c, "tcp_accept") == 0 ||
                  strcmp(c, "tcp_close_listener") == 0;
    bool is_close = strcmp(c, "tcp_close_listener") == 0 || strcmp(c, "tcp_close_stream") == 0;
    TypeRef *t0 = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                             is_close ? MODE_TAKE : MODE_READ);
    if (!type_eq(t0, is_lst ? &TY_TCP_LISTENER : &TY_TCP_STREAM)) {
        diag_add(ck->dl, "R303", e->line, e->col, "wrong TCP handle type", "check listener/stream");
    }
    if (is_close) { return &TY_UNIT; }
    if (strcmp(c, "tcp_local_port") == 0) { return &TY_INT; }
    if (strcmp(c, "tcp_accept") == 0) {
        return type_make(ck->arena, "Result", &TY_TCP_STREAM, &TY_INT);
    }
    return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
}

static TypeRef *check_wire_view_or_decode(Checker *ck, Expr *e, Env *env,
                                          TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (e->u.call.arg_count != 2u || e->u.call.args[0].expr->kind != EX_TYPE_ARG) {
        diag_add(ck->dl, "R309", e->line, e->col, "wire op expects (WireStruct, Slice)",
                 "pass wire struct type name and Slice(r)");
        return &TY_RES_INT;
    }
    const char *tn = e->u.call.args[0].expr->u.type_arg_name;
    TypeRef *wt = type_make(ck->arena, tn, NULL, NULL);
    e->u.call.args[0].expr->resolved_type = wt;
    const StructDef *sd = find_struct_def(ck->prog, tn);
    TypeRef *st = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (sd == NULL || sd->wire_endian == WIRE_NONE || strcmp(st->name, "Slice") != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected (WireStruct, Slice(r))",
                 "pass wire(le/be) struct name and Slice(r)");
    }
    if (strcmp(c, "wire_decode") == 0) {
        return type_make(ck->arena, "Result", wt, &TY_INT);
    }
    TypeRef *reg = (strcmp(st->name, "Slice") == 0 && st->arg0 != NULL)
                       ? st->arg0 : type_make(ck->arena, "@tmp", NULL, NULL);
    TypeRef *wv = type_make(ck->arena, "WireView", wt, reg);
    if (strcmp(c, "wire_view") == 0) { return wv; }
    return type_make(ck->arena, "Result", wv, &TY_INT);
}

static TypeRef *check_wire_builtins(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "wire_size") == 0) {
        if (e->u.call.arg_count != 1u || e->u.call.args[0].expr->kind != EX_TYPE_ARG) {
            diag_add(ck->dl, "R309", e->line, e->col, "wire_size expects (WireStruct)",
                     "pass a wire(le/be) struct name");
            return &TY_INT;
        }
        const StructDef *sd = find_struct_def(ck->prog, e->u.call.args[0].expr->u.type_arg_name);
        if (sd == NULL || sd->wire_endian == WIRE_NONE) {
            diag_add(ck->dl, "R303", e->line, e->col, "wire_size requires a wire(le/be) struct",
                     "declare struct with wire(le) or wire(be)");
        }
        e->u.call.args[0].expr->resolved_type = type_make(ck->arena,
                                                          e->u.call.args[0].expr->u.type_arg_name,
                                                          NULL, NULL);
        return &TY_INT;
    }
    if (strcmp(c, "wire_to_bytes") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "wire_to_bytes expects 1 wire struct arg",
                     "pass a wire(le/be) struct value");
            return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
        }
        TypeRef *vt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        const StructDef *sd = find_struct_def(ck->prog, vt->name);
        if (sd == NULL || sd->wire_endian == WIRE_NONE) {
            diag_add(ck->dl, "R303", e->line, e->col, "wire_to_bytes expects a wire struct value",
                     "pass a wire(le/be) struct");
        }
        return type_make(ck->arena, "Result", &TY_BYTES, &TY_INT);
    }
    if (strcmp(c, "wire_append") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "wire_append expects (inout buf, wire_val)",
                     "pass ByteBuf and wire struct value");
            return &TY_RES_UNIT;
        }
        if (e->u.call.args[0].expr->kind != EX_VAR) {
            diag_add(ck->dl, "R302", e->line, e->col, "inout ByteBuf must be var", "declare var");
        } else {
            check_expr_alias_owner(ck, env, e->u.call.args[0].expr->u.var_name,
                                   e->u.call.args[1].expr, e->line);
        }
        TypeRef *bt = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_INOUT);
        TypeRef *vt = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        const StructDef *sd = find_struct_def(ck->prog, vt->name);
        if (!type_eq(bt, &TY_BYTEBUF) || sd == NULL || sd->wire_endian == WIRE_NONE) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "wire_append expects (inout ByteBuf, WireStruct)", "check argument types");
        }
        return &TY_RES_UNIT;
    }
    return check_wire_view_or_decode(ck, e, env, ret_ty, effs);
}

static TypeRef *check_sim_builtins(Checker *ck, Expr *e, Env *env,
                                   TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "sim_fault_fired") == 0) {
        if (e->u.call.arg_count != 1u) {
            diag_add(ck->dl, "R309", e->line, e->col, "sim_fault_fired takes one error code",
                     "pass an Int");
        } else if (!type_eq(check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ),
                            &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "expected an Int fault code", "pass an Int");
        }
        return &TY_BOOL;
    }
    if (strcmp(c, "sim_is_active") == 0) {
        if (e->u.call.arg_count != 0u) {
            diag_add(ck->dl, "R309", e->line, e->col, "sim_is_active takes 0 arguments",
                     "remove args");
        }
        return &TY_BOOL;
    }
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col,
                 "cannot call simulator control builtin inside a 'when' block",
                 "invoke sim_* helpers outside 'when' blocks");
    }
    if (strcmp(c, "sim_net_partition") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "sim_net_partition expects (Int, Int)",
                     "pass (port_a, port_b)");
            return &TY_UNIT;
        }
        TypeRef *a0 = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *a1 = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(a0, &TY_INT) || !type_eq(a1, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "sim_net_partition expects (Int, Int)",
                     "pass two Int port numbers");
        }
        return &TY_UNIT;
    }
    if (e->u.call.arg_count != 0u) {
        diag_add(ck->dl, "R309", e->line, e->col, "sim builtin takes 0 arguments", "remove args");
    }
    return &TY_UNIT;
}

static TypeRef *check_stream_file_ops(Checker *ck, Expr *e, Env *env,
                                      TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col, "cannot perform file I/O inside a 'when' block",
                 "perform file I/O outside 'when' blocks");
    }
    if ((effs & EFF_FILES) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "file builtin requires 'Files' effect",
                 "add 'with Files' or wrap in 'handle Files with OsFiles / MockFiles'");
    }
    if (strcmp(c, "file_open") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "file_open expects (read path, mode)",
                     "pass Bytes path and Int mode (0=r,1=w,2=a,3=rw)");
            return type_make(ck->arena, "Result", &TY_FILE, &TY_INT);
        }
        TypeRef *p = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *m = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(p, &TY_BYTES) || !type_eq(m, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "file_open expects (Bytes, Int)", "fix args");
        }
        return type_make(ck->arena, "Result", &TY_FILE, &TY_INT);
    }
    if (strcmp(c, "file_read_chunk") == 0) {
        if (e->u.call.arg_count != 3u) {
            diag_add(ck->dl, "R309", e->line, e->col,
                     "file_read_chunk expects (read f, inout buf, max)", "pass 3 args");
            return &TY_RES_INT;
        }
        if (e->u.call.args[1].expr->kind != EX_VAR) {
            diag_add(ck->dl, "R302", e->line, e->col, "inout ByteBuf must be var", "use var");
        }
        TypeRef *f = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *b = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_INOUT);
        TypeRef *m = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(f, &TY_FILE) || !type_eq(b, &TY_BYTEBUF) || !type_eq(m, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "file_read_chunk expects (File, ByteBuf, Int)", "check types");
        }
        return &TY_RES_INT;
    }
    if (strcmp(c, "file_write_chunk") == 0 || strcmp(c, "file_seek") == 0) {
        bool is_wr = strcmp(c, "file_write_chunk") == 0;
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "file op expects 2 args", "check arity");
            return &TY_RES_INT;
        }
        TypeRef *f = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *a = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(f, &TY_FILE) || !type_eq(a, is_wr ? &TY_BYTEBUF : &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "file op argument mismatch", "check types");
        }
        return &TY_RES_INT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "file handle op expects 1 arg", "pass File");
        return strcmp(c, "file_close") == 0 ? &TY_UNIT : &TY_RES_INT;
    }
    bool is_cl = strcmp(c, "file_close") == 0;
    TypeRef *f = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                            is_cl ? MODE_TAKE : MODE_READ);
    if (!type_eq(f, &TY_FILE)) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected File handle", "pass File");
    }
    if (is_cl) { return &TY_UNIT; }
    return strcmp(c, "file_sync_fd") == 0 ? &TY_RES_UNIT : &TY_RES_INT;
}

static TypeRef *check_udp_send_recv(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    bool is_send = strcmp(e->u.call.callee, "udp_send_to") == 0;
    if (e->u.call.arg_count != 3u) {
        diag_add(ck->dl, "R309", e->line, e->col, "udp send/recv expects 3 args", "pass 3 args");
        return is_send ? &TY_RES_INT : type_make(ck->arena, "Result", &TY_UDP_PACKET, &TY_INT);
    }
    if (!is_send && e->u.call.args[1].expr->kind != EX_VAR) {
        diag_add(ck->dl, "R302", e->line, e->col, "inout ByteBuf must be var", "use var");
    }
    TypeRef *u = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
    TypeRef *a1 = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs,
                             is_send ? MODE_READ : MODE_INOUT);
    TypeRef *a2 = check_expr(ck, e->u.call.args[2].expr, env, ret_ty, effs, MODE_READ);
    bool ok = is_send ? (type_eq(u, &TY_UDP_SOCKET) && type_eq(a1, &TY_INT) &&
                         type_eq(a2, &TY_BYTEBUF))
                      : (type_eq(u, &TY_UDP_SOCKET) && type_eq(a1, &TY_BYTEBUF) &&
                         type_eq(a2, &TY_INT));
    if (!ok) {
        diag_add(ck->dl, "R303", e->line, e->col, "udp send/recv type mismatch", "check types");
    }
    return is_send ? &TY_RES_INT : type_make(ck->arena, "Result", &TY_UDP_PACKET, &TY_INT);
}

static TypeRef *check_udp_ops(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (ck->when_depth > 0u) {
        diag_add(ck->dl, "R606", e->line, e->col, "cannot perform UDP I/O inside a 'when' block",
                 "perform UDP I/O outside 'when' blocks");
    }
    if ((effs & EFF_NET) == 0u) {
        diag_add(ck->dl, "R501", e->line, e->col, "udp builtin requires 'Net' effect",
                 "add 'with Net' or wrap in 'handle Net with Blocking / IoUring'");
    }
    if (strcmp(c, "udp_bind") == 0) {
        if (e->u.call.arg_count != 1u ||
            !type_eq(check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ),
                     &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col, "udp_bind expects (Int port)", "pass Int");
        }
        return type_make(ck->arena, "Result", &TY_UDP_SOCKET, &TY_INT);
    }
    if (strcmp(c, "udp_send_to") == 0 || strcmp(c, "udp_recv_from_buf") == 0) {
        return check_udp_send_recv(ck, e, env, ret_ty, effs);
    }
    if (strcmp(c, "udp_set_timeout") == 0) {
        if (e->u.call.arg_count != 2u) {
            diag_add(ck->dl, "R309", e->line, e->col, "udp_set_timeout expects (read u, ms)",
                     "pass UdpSocket and Int ms");
            return &TY_RES_UNIT;
        }
        TypeRef *u = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs, MODE_READ);
        TypeRef *ms = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
        if (!type_eq(u, &TY_UDP_SOCKET) || !type_eq(ms, &TY_INT)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "udp_set_timeout expects (UdpSocket, Int)", "check types");
        }
        return &TY_RES_UNIT;
    }
    if (e->u.call.arg_count != 1u) {
        diag_add(ck->dl, "R309", e->line, e->col, "udp op expects 1 arg", "pass UdpSocket");
        return strcmp(c, "udp_close") == 0 ? &TY_UNIT : &TY_INT;
    }
    bool is_cl = strcmp(c, "udp_close") == 0;
    TypeRef *u = check_expr(ck, e->u.call.args[0].expr, env, ret_ty, effs,
                            is_cl ? MODE_TAKE : MODE_READ);
    if (!type_eq(u, &TY_UDP_SOCKET)) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected UdpSocket handle", "pass UdpSocket");
    }
    return is_cl ? &TY_UNIT : &TY_INT;
}

static bool is_stream_file_builtin(const char *c) {
    return strcmp(c, "file_open") == 0 || strcmp(c, "file_read_chunk") == 0 ||
           strcmp(c, "file_write_chunk") == 0 || strcmp(c, "file_seek") == 0 ||
           strcmp(c, "file_size") == 0 || strcmp(c, "file_sync_fd") == 0 ||
           strcmp(c, "file_close") == 0;
}

static bool is_udp_builtin(const char *c) {
    return strcmp(c, "udp_bind") == 0 || strcmp(c, "udp_local_port") == 0 ||
           strcmp(c, "udp_send_to") == 0 || strcmp(c, "udp_recv_from_buf") == 0 ||
           strcmp(c, "udp_set_timeout") == 0 || strcmp(c, "udp_close") == 0;
}

static bool is_buf_or_file_builtin(const char *c) {
    return strcmp(c, "buf_new") == 0 || strcmp(c, "buf_free") == 0 ||
           strcmp(c, "buf_len") == 0 || strcmp(c, "buf_cap") == 0 ||
           strcmp(c, "buf_clear") == 0 || strcmp(c, "buf_byte_at") == 0 ||
           strcmp(c, "buf_push_byte") == 0 || strcmp(c, "buf_append_bytes") == 0 ||
           strcmp(c, "buf_append_slice") == 0 || strcmp(c, "buf_append_int") == 0 ||
           strcmp(c, "buf_append_float") == 0 || strcmp(c, "buf_slice") == 0 ||
           strcmp(c, "file_read_buf") == 0 || strcmp(c, "file_write_buf") == 0 ||
           strcmp(c, "file_append_buf") == 0 || strcmp(c, "file_rename") == 0 ||
           strcmp(c, "file_remove") == 0 || strcmp(c, "file_exists") == 0;
}

static bool is_tcp_or_args_builtin(const char *c) {
    return strcmp(c, "args_count") == 0 || strcmp(c, "args_get") == 0 ||
           strcmp(c, "tcp_listen") == 0 || strcmp(c, "tcp_local_port") == 0 ||
           strcmp(c, "tcp_accept") == 0 || strcmp(c, "tcp_connect_local") == 0 ||
           strcmp(c, "tcp_send") == 0 || strcmp(c, "tcp_send_buf") == 0 ||
           strcmp(c, "tcp_recv") == 0 || strcmp(c, "tcp_recv_buf") == 0 ||
           strcmp(c, "tcp_set_timeout") == 0 || strcmp(c, "tcp_close_stream") == 0 ||
           strcmp(c, "tcp_close_listener") == 0;
}

bool check_sys_builtin_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                            uint32_t effs, TypeRef **out_type) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(out_type != NULL);
    const char *c = e->u.call.callee;
    if (strcmp(c, "sim_yield") == 0 || strcmp(c, "sim_net_partition") == 0 ||
        strcmp(c, "sim_net_heal") == 0 || strcmp(c, "sim_crash_recover") == 0 ||
        strcmp(c, "sim_is_active") == 0 || strcmp(c, "sim_fault_fired") == 0) {
        *out_type = check_sim_builtins(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "wire_size") == 0 || strcmp(c, "wire_view") == 0 ||
        strcmp(c, "wire_view_checked") == 0 || strcmp(c, "wire_decode") == 0 ||
        strcmp(c, "wire_append") == 0 || strcmp(c, "wire_to_bytes") == 0) {
        *out_type = check_wire_builtins(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strncmp(c, "map_", 4u) == 0 &&
        (strcmp(c, "map_new") == 0 || strcmp(c, "map_free") == 0 || strcmp(c, "map_put") == 0 ||
         strcmp(c, "map_get") == 0 || strcmp(c, "map_has") == 0 || strcmp(c, "map_remove") == 0 ||
         strcmp(c, "map_has_slice") == 0 || strcmp(c, "map_get_slice") == 0 ||
         strcmp(c, "map_get_view") == 0 ||
         strcmp(c, "map_len") == 0 || strcmp(c, "map_cap") == 0 || strcmp(c, "map_clear") == 0 ||
         strcmp(c, "map_keys") == 0)) {
        *out_type = check_map_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strncmp(c, "set_", 4u) == 0 &&
        (strcmp(c, "set_new") == 0 || strcmp(c, "set_free") == 0 || strcmp(c, "set_add") == 0 ||
         strcmp(c, "set_has") == 0 || strcmp(c, "set_has_slice") == 0 ||
         strcmp(c, "set_remove") == 0 || strcmp(c, "set_len") == 0 ||
         strcmp(c, "set_cap") == 0 || strcmp(c, "set_clear") == 0)) {
        *out_type = check_set_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "list_new") == 0 || strcmp(c, "list_free") == 0 || strcmp(c, "list_len") == 0 ||
        strcmp(c, "list_cap") == 0 || strcmp(c, "list_clear") == 0 ||
        strcmp(c, "list_push") == 0 || strcmp(c, "list_get") == 0 || strcmp(c, "list_set") == 0 ||
        strcmp(c, "list_pop") == 0 || strcmp(c, "list_swap") == 0 ||
        strcmp(c, "list_cswap") == 0) {
        *out_type = check_list_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (is_stream_file_builtin(c)) {
        *out_type = check_stream_file_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (is_udp_builtin(c)) {
        *out_type = check_udp_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (is_buf_or_file_builtin(c)) {
        *out_type = check_buf_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "bytes_byte_at") == 0 || strcmp(c, "bytes_eq") == 0 ||
        strcmp(c, "bytes_append") == 0 || strcmp(c, "bytes_append_int") == 0 ||
        strcmp(c, "bytes_from_slice") == 0 || strcmp(c, "slice_eq_bytes") == 0 ||
        strcmp(c, "slice_find_byte") == 0 || strcmp(c, "slice_parse_int") == 0 ||
        strcmp(c, "slice_parse_float") == 0) {
        *out_type = check_bytes_slice_ext(ck, e, env, ret_ty, effs);
        return true;
    }
    if (is_tcp_or_args_builtin(c)) {
        *out_type = check_tcp_and_args(ck, e, env, ret_ty, effs);
        return true;
    }
    return check_v06_builtin_call(ck, e, env, ret_ty, effs, out_type);
}
