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

static TypeRef *check_map_slice(Checker *ck, Expr *e, Env *env, TypeRef *mt, TypeRef *kt) {
    assert(mt->arg0 != NULL);
    assert(mt->arg1 != NULL);
    const char *c = e->u.call.callee;
    if (!type_eq(mt->arg0, &TY_BYTES) || strcmp(kt->name, "Slice") != 0) {
        diag_add(ck->dl, "R303", e->line, e->col, "expected Map(Bytes, V) and Slice(r)",
                 "pass a Bytes-keyed map and a slice, or use map_get with a matching key");
    }
    if (strcmp(c, "map_has_slice") == 0) { return &TY_BOOL; }
    if (strcmp(c, "map_get_slice") == 0) {
        return type_make(ck->arena, "Result", mt->arg1, &TY_INT);
    }
    if (!type_eq(mt->arg1, &TY_BYTES)) {
        diag_add(ck->dl, "R303", e->line, e->col, "map_get_view requires Bytes values",
                 "use map_get_slice for an owned result");
    }
    Expr *owner = e->u.call.args[0].expr;
    char reg[RAIN_IDENT_LEN_MAX] = "@tmp";
    if (owner->kind != EX_VAR) {
        diag_add(ck->dl, "R101", e->line, e->col, "map_get_view needs a stable Map owner",
                 "bind the map to a local variable first");
    } else {
        VarBind *vb = env_find(env, owner->u.var_name);
        if (vb != NULL) { owner_region_for_var(vb, reg); }
    }
    TypeRef *sl = type_make(ck->arena, "Slice", type_make(ck->arena, reg, NULL, NULL), NULL);
    return type_make(ck->arena, "Result", sl, &TY_INT);
}

static TypeRef *check_map_ops(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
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
    if (strcmp(c, "map_get_view") == 0 || strcmp(c, "map_get_slice") == 0 ||
        strcmp(c, "map_has_slice") == 0) {
        return check_map_slice(ck, e, env, mt, kt);
    }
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
    check_map_set_key_sync(ck, st->arg0, e->line, e->col);
    TypeRef *kt = check_expr(ck, e->u.call.args[1].expr, env, ret_ty, effs, MODE_READ);
    if (strcmp(c, "set_has_slice") == 0) {
        if (!type_eq(st->arg0, &TY_BYTES) || strcmp(kt->name, "Slice") != 0) {
            diag_add(ck->dl, "R303", e->line, e->col, "expected Set(Bytes) and Slice(r)",
                     "pass a Bytes set and a slice, or use set_has with a matching key");
        }
        return &TY_BOOL;
    }
    if (!type_eq(kt, st->arg0)) {
        diag_add(ck->dl, "R303", e->line, e->col, "set key type mismatch", "match K");
    }
    if (strcmp(c, "set_add") == 0) { return type_make(ck->arena, "Result", &TY_BOOL, &TY_INT); }
    return &TY_BOOL;
}

static bool is_list_mut_place(const Expr *e) {
    if (e == NULL) { return false; }
    if (e->kind == EX_VAR && !e->is_const_ref) { return true; }
    if (e->kind == EX_FIELD) { return is_list_mut_place(e->u.field.base); }
    return false;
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
    if (is_clear && !is_list_mut_place(e->u.call.args[0].expr)) {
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
    bool swap = strcmp(c, "list_swap") == 0;
    uint32_t want_args = (strcmp(c, "list_pop") == 0) ? 1u
                       : (swap || strcmp(c, "list_set") == 0) ? 3u : 2u;
    if (e->u.call.arg_count != want_args) {
        diag_add(ck->dl, "R309", e->line, e->col, "wrong argument count for list op",
                 "check list builtin signature");
        return &TY_RES_INT;
    }
    if (mut_list && !is_list_mut_place(e->u.call.args[0].expr)) {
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
    return &TY_RES_UNIT;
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

bool check_container_builtin_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                  uint32_t effs, TypeRef **out_type) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(out_type != NULL);
    const char *c = e->u.call.callee;
    if (strcmp(c, "wire_size") == 0 || strcmp(c, "wire_view") == 0 ||
        strcmp(c, "wire_view_checked") == 0 || strcmp(c, "wire_decode") == 0 ||
        strcmp(c, "wire_append") == 0 || strcmp(c, "wire_to_bytes") == 0) {
        *out_type = check_wire_builtins(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strncmp(c, "map_", 4u) == 0 &&
        (strcmp(c, "map_new") == 0 || strcmp(c, "map_free") == 0 || strcmp(c, "map_put") == 0 ||
         strcmp(c, "map_get") == 0 || strcmp(c, "map_has") == 0 || strcmp(c, "map_remove") == 0 ||
         strcmp(c, "map_len") == 0 || strcmp(c, "map_cap") == 0 || strcmp(c, "map_clear") == 0 ||
         strcmp(c, "map_get_slice") == 0 || strcmp(c, "map_has_slice") == 0 ||
         strcmp(c, "map_get_view") == 0 || strcmp(c, "map_keys") == 0)) {
        *out_type = check_map_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strncmp(c, "set_", 4u) == 0 &&
        (strcmp(c, "set_new") == 0 || strcmp(c, "set_free") == 0 || strcmp(c, "set_add") == 0 ||
         strcmp(c, "set_has") == 0 || strcmp(c, "set_remove") == 0 || strcmp(c, "set_len") == 0 ||
         strcmp(c, "set_has_slice") == 0 ||
         strcmp(c, "set_cap") == 0 || strcmp(c, "set_clear") == 0)) {
        *out_type = check_set_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "list_new") == 0 || strcmp(c, "list_free") == 0 || strcmp(c, "list_len") == 0 ||
        strcmp(c, "list_cap") == 0 || strcmp(c, "list_clear") == 0 ||
        strcmp(c, "list_push") == 0 || strcmp(c, "list_get") == 0 || strcmp(c, "list_set") == 0 ||
        strcmp(c, "list_pop") == 0 || strcmp(c, "list_swap") == 0) {
        *out_type = check_list_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    return false;
}
