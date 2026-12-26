#include "check_int.h"
#include "builtin_reg.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

TypeRef TY_INT = {"Int", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_FLOAT64 = {"Float64", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_F32 = {"f32", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_U32 = {"u32", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_U64 = {"u64", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_BOOL = {"Bool", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_UNIT = {"Unit", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_BYTES = {"Bytes", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_BYTEBUF = {"ByteBuf", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_TCP_LISTENER = {"TcpListener", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_TCP_STREAM = {"TcpStream", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_FILE = {"File", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_UDP_SOCKET = {"UdpSocket", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_UDP_PACKET = {"UdpPacket", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_DIR = {"Dir", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_UNIX_LISTENER = {"UnixListener", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_UNIX_STREAM = {"UnixStream", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_FILE_STAT = {"FileStat", NULL, NULL, {NULL}, 0u, NULL};
TypeRef TY_RES_INT = {"Result", &TY_INT, &TY_INT, {NULL}, 0u, NULL};
TypeRef TY_RES_UNIT = {"Result", &TY_UNIT, &TY_INT, {NULL}, 0u, NULL};

VarBind *env_find(Env *env, const char *name) {
    assert(env != NULL);
    assert(name != NULL);
    for (uint32_t index = env->count; index > 0u; index--) {
        if (strcmp(env->items[index - 1u].name, name) == 0) {
            return &env->items[index - 1u];
        }
    }
    return NULL;
}

void env_push(Checker *ck, Env *env, VarBind bind, uint32_t line) {
    assert(ck != NULL);
    assert(env != NULL);
    if (env->count >= env->cap) {
        VarBind *next = (VarBind *)arena_grow_array(
            &ck->env_arena, env->items, env->count, &env->cap,
            sizeof(VarBind), RAIN_TABLE_HARD_MAX);
        if (next == NULL) {
            diag_add(ck->dl, "R003", line, 1u, "too many local bindings in scope",
                     "split function into smaller helpers");
            return;
        }
        env->items = next;
    }
    if (env->cown_neq_count > 0u) {
        clear_var_cown_neqs(env, bind.name);
    }
    bind.env_index = env->count;
    env->items[env->count] = bind;
    env->count += 1u;
}

void merge_arena_monotonic(Checker *ck, VarBind *dst, bool removed, bool infallible,
                           uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(dst != NULL);
    bool had_both = dst->arena_removed && dst->arena_infallible;
    dst->arena_removed = dst->arena_removed || removed;
    dst->arena_infallible = dst->arena_infallible || infallible;
    if (!had_both && dst->arena_removed && dst->arena_infallible) {
        diag_add(ck->dl, "R109", line, col,
                 "cannot mix arena_remove and infallible a[h] indexing on the same Arena",
                 "use Pool(T) for removable slots or arena_get(read a, h)");
    }
}

void owner_region_for_var(const VarBind *bind, char out[RAIN_IDENT_LEN_MAX]) {
    assert(bind != NULL);
    assert(out != NULL);
    if (bind->owner_region_param[0] != '\0') {
        strncpy(out, bind->owner_region_param, RAIN_IDENT_LEN_MAX - 1u);
        out[RAIN_IDENT_LEN_MAX - 1u] = '\0';
        return;
    }
    snprintf(out, RAIN_IDENT_LEN_MAX, "@%s", bind->name);
}

static bool append_field_path(const Expr *e, char out[RAIN_IDENT_LEN_MAX],
                              size_t *len, uint32_t depth) {
    if (e == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (e->kind == EX_VAR) { return true; }
    if (e->kind != EX_FIELD) { return false; }
    if (!append_field_path(e->u.field.base, out, len, depth + 1u)) { return false; }
    size_t flen = strlen(e->u.field.field_name);
    if (*len + 1u + flen >= RAIN_IDENT_LEN_MAX) { return false; }
    out[(*len)++] = '.';
    memcpy(out + *len, e->u.field.field_name, flen);
    *len += flen;
    out[*len] = '\0';
    return true;
}

void slab_region_for_path(const Expr *e, const VarBind *bind, bool is_pool,
                          char out[RAIN_IDENT_LEN_MAX]) {
    assert(e != NULL);
    assert(bind != NULL);
    assert(out != NULL);
    owner_region_for_var(bind, out);
    if (is_pool || e->kind == EX_VAR) { return; }
    size_t len = strlen(out);
    if (!append_field_path(e, out, &len, 0u)) {
        strncpy(out, "@tmp", RAIN_IDENT_LEN_MAX - 1u);
        out[RAIN_IDENT_LEN_MAX - 1u] = '\0';
    }
}

typedef struct {
    RainArena *arena;
    const Env *env;
    ClosureLoans loans;
} OwnerScan;

static bool add_region_owners(void *ctx, const char *region) {
    OwnerScan *scan = ctx;
    const Env *env = scan->env;
    char base[RAIN_IDENT_LEN_MAX];
    const char *dot = strchr(region, '.');
    size_t blen = dot != NULL ? (size_t)(dot - region) : strlen(region);
    if (blen >= RAIN_IDENT_LEN_MAX) { blen = RAIN_IDENT_LEN_MAX - 1u; }
    memcpy(base, region, blen);
    base[blen] = '\0';
    const VarBind *local = base[0] == '@' ? env_find((Env *)env, base + 1) : NULL;
    if (local != NULL) {
        mark_loan(scan->arena, &scan->loans, (uint32_t)(local - env->items), false);
    }
    for (uint32_t i = 0u; i < env->count; i++) {
        if (strcmp(env->items[i].owner_region_param, base) == 0) {
            mark_loan(scan->arena, &scan->loans, i, false);
        }
    }
    return false;
}

ClosureLoans resolve_borrow_owners(Checker *ck, const Env *env, const TypeRef *ty) {
    OwnerScan scan = {.arena = &ck->env_arena, .env = env};
    if (type_matches_region(ck->prog, ty, add_region_owners, &scan, 0u)) {
        for (uint32_t i = 0u; i < env->count; i++) {
            mark_loan(&ck->env_arena, &scan.loans, i, false);
        }
    }
    return scan.loans;
}

static bool block_uses_var(Stmt *const *stmts, uint32_t start, uint32_t count, const char *name);

static bool when_expr_uses_var(const Expr *e, const char *name) {
    for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
        const WhenArm *arm = &e->u.when_ex.arms[a];
        for (uint32_t c = 0u; c < arm->cown_count; c++) {
            if (strcmp(arm->cowns[c], name) == 0) { return true; }
        }
        if (block_uses_var(arm->body, 0u, arm->body_count, name)) { return true; }
    }
    return false;
}

static bool expr_uses_var(const Expr *e, const char *name) {
    if (e == NULL) { return false; }
    if (e->kind == EX_VAR) { return strcmp(e->u.var_name, name) == 0; }
    if (e->kind == EX_FIELD) { return expr_uses_var(e->u.field.base, name); }
    if (e->kind == EX_INDEX) {
        return expr_uses_var(e->u.index_expr.base, name) ||
               expr_uses_var(e->u.index_expr.index, name);
    }
    if (e->kind == EX_SUBSLICE) {
        return expr_uses_var(e->u.subslice.base, name) ||
               expr_uses_var(e->u.subslice.start, name) ||
               expr_uses_var(e->u.subslice.end, name);
    }
    if (e->kind == EX_UNARY) { return expr_uses_var(e->u.unary.operand, name); }
    if (e->kind == EX_BINARY) {
        return expr_uses_var(e->u.binary.lhs, name) || expr_uses_var(e->u.binary.rhs, name);
    }
    if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        return expr_uses_var(e->u.wrap.inner, name);
    }
    if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            if (expr_uses_var(e->u.slit.inits[i].value, name)) { return true; }
        }
        return false;
    }
    if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            if (expr_uses_var(e->u.elit.args[i], name)) { return true; }
        }
        return false;
    }
    if (e->kind == EX_CALL) {
        if (e->u.call.callee_mod[0] == '\0' && strcmp(e->u.call.callee, name) == 0) {
            return true;
        }
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            if (expr_uses_var(e->u.call.args[i].expr, name)) { return true; }
        }
        return false;
    }
    if (e->kind == EX_WHEN) { return when_expr_uses_var(e, name); }
    if (e->kind == EX_ISOLATE) {
        return block_uses_var(e->u.isolate_ex.body, 0u, e->u.isolate_ex.body_count, name);
    }
    if ((e->kind == EX_IF || e->kind == EX_MATCH) && e->u.branch_stmt != NULL) {
        Stmt *bs = e->u.branch_stmt;
        return block_uses_var(&bs, 0u, 1u, name);
    }
    if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        return block_uses_var(e->u.closure->body, 0u, e->u.closure->body_count, name);
    }
    if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            if (expr_uses_var(e->u.array_lit.elems[i], name)) { return true; }
        }
        return false;
    }
    if (e->kind == EX_ARRAY_REPEAT) {
        return expr_uses_var(e->u.array_repeat.value, name) ||
               expr_uses_var(e->u.array_repeat.count_expr, name);
    }
    return false;
}

static bool block_uses_var(Stmt *const *stmts, uint32_t start, uint32_t count, const char *name);

static bool stmt_uses_var_ctrl(const Stmt *st, const char *name) {
    if (st->kind == ST_MATCH) {
        if (expr_uses_var(st->u.match_st.scrutinee, name)) { return true; }
        for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
            if (block_uses_var(st->u.match_st.arms[a].body, 0u,
                               st->u.match_st.arms[a].body_count, name)) {
                return true;
            }
        }
        return false;
    }
    if (st->kind == ST_WHEN) {
        for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
            const WhenArm *arm = &st->u.when_st.arms[a];
            for (uint32_t c = 0u; c < arm->cown_count; c++) {
                if (strcmp(arm->cowns[c], name) == 0) { return true; }
            }
            if (block_uses_var(arm->body, 0u, arm->body_count, name)) { return true; }
        }
        return false;
    }
    if (st->kind == ST_SCOPE) {
        return block_uses_var(st->u.scope_st.body, 0u, st->u.scope_st.body_count, name);
    }
    if (st->kind == ST_SPAWN) {
        const SpawnBlock *sb = st->u.spawn_st;
        for (uint32_t c = 0u; c < sb->capture_count; c++) {
            if (strcmp(sb->captures[c].name, name) == 0) { return true; }
        }
        return false;
    }
    if (st->kind == ST_HANDLE) {
        return block_uses_var(st->u.handle_st.body, 0u, st->u.handle_st.body_count, name);
    }
    return false;
}

static bool stmt_uses_var(const Stmt *st, const char *name) {
    if (st == NULL) { return false; }
    if (st->kind == ST_LET) { return expr_uses_var(st->u.let_st.init, name); }
    if (st->kind == ST_UNPACK) { return expr_uses_var(st->u.unpack_st.init, name); }
    if (st->kind == ST_ASSIGN) {
        return expr_uses_var(st->u.assign_st.lhs, name) ||
               expr_uses_var(st->u.assign_st.value, name);
    }
    if (st->kind == ST_DISCARD) { return expr_uses_var(st->u.discard_st.value, name); }
    if (st->kind == ST_RETURN) { return expr_uses_var(st->u.ret_st.value, name); }
    if (st->kind == ST_CALL) { return expr_uses_var(st->u.call_st.call_expr, name); }
    if (st->kind == ST_DEFER) { return strcmp(st->u.defer_st.close_arg, name) == 0; }
    if (st->kind == ST_YIELD) { return expr_uses_var(st->u.yield_st.value, name); }
    if (st->kind == ST_IF) {
        return expr_uses_var(st->u.if_st.cond, name) ||
               block_uses_var(st->u.if_st.then_stmts, 0u, st->u.if_st.then_count, name) ||
               block_uses_var(st->u.if_st.else_stmts, 0u, st->u.if_st.else_count, name);
    }
    if (st->kind == ST_WHILE) {
        return expr_uses_var(st->u.while_st.cond, name) ||
               block_uses_var(st->u.while_st.body, 0u, st->u.while_st.body_count, name);
    }
    if (st->kind == ST_FOR_RANGE) {
        return expr_uses_var(st->u.for_range_st.start, name) ||
               expr_uses_var(st->u.for_range_st.end, name) ||
               block_uses_var(st->u.for_range_st.body, 0u, st->u.for_range_st.body_count, name);
    }
    if (st->kind == ST_FOR_EACH) {
        return expr_uses_var(st->u.for_each_st.iter, name) ||
               block_uses_var(st->u.for_each_st.body, 0u, st->u.for_each_st.body_count, name);
    }
    if (st->kind == ST_WITH) {
        return expr_uses_var(st->u.with_st.init, name) ||
               block_uses_var(st->u.with_st.body, 0u, st->u.with_st.body_count, name);
    }
    if (st->kind == ST_WITH_COWN) {
        return expr_uses_var(st->u.with_cown_st.init, name) ||
               block_uses_var(st->u.with_cown_st.body, 0u, st->u.with_cown_st.body_count, name);
    }
    return stmt_uses_var_ctrl(st, name);
}

static bool block_uses_var(Stmt *const *stmts, uint32_t start, uint32_t count, const char *name) {
    for (uint32_t i = start; i < count; i++) {
        if (stmt_uses_var(stmts[i], name)) { return true; }
    }
    return false;
}

bool var_used_later(const Checker *ck, const VarBind *v) {
    if (ck->cur_stmt != NULL && stmt_uses_var(ck->cur_stmt, v->name)) {
        return true;
    }
    for (uint32_t d = ck->block_depth; d > 0u; d--) {
        const BlockSlice *bs = &ck->block_stack[d - 1u];
        if (bs->scope_depth < v->scope_depth) {
            break;
        }
        if (bs->loop_cond != NULL && expr_uses_var(bs->loop_cond, v->name)) {
            return true;
        }
        if (block_uses_var(bs->stmts, bs->next_idx, bs->count, v->name)) {
            return true;
        }
    }
    return false;
}

static bool var_borrows_owner(const Env *env, const VarBind *owner, const VarBind *v) {
    if (owner == NULL) { return false; }
    if (closure_has_loan(&v->loans, (uint32_t)(owner - env->items), false)) { return true; }
    if (!owner->is_when_cown && owner->owner_region_param[0] != '@') { return false; }
    for (uint32_t i = 0u; i < env->count; i++) {
        if (!closure_has_loan(&v->loans, i, false)) { continue; }
        const VarBind *other = &env->items[i];
        if (owner->owner_region_param[0] == '@' &&
            strcmp(other->name, owner->owner_region_param + 1) == 0) { return true; }
        if (owner->is_when_cown && other->is_when_cown &&
            type_eq(other->type_ref, owner->type_ref)) { return true; }
    }
    return false;
}

void check_owner_lock(Checker *ck, const Env *env, const char *owner_name,
                      bool is_take, bool is_reassign, uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(env != NULL);
    assert(owner_name != NULL);
    const VarBind *owner_b = env_find((Env *)env, owner_name);
    for (uint32_t i = 0u; i < env->count; i++) {
        const VarBind *v = &env->items[i];
        if (v->moved || !var_borrows_owner(env, owner_b, v)) { continue; }
        if (!v->is_for_borrow && !var_used_later(ck, v)) { continue; }
        bool locks_mutation = v->is_ptr_view || v->is_for_borrow;
        if (is_take && (locks_mutation || v->is_arena_handle)) {
            char msg[200];
            snprintf(msg, sizeof(msg), "cannot move or free '%s' while borrowed by '%s'",
                     owner_name, v->name);
            diag_add(ck->dl, "R105", line, col, msg,
                     "finish using borrowed view/handle before moving or freeing");
        } else if (!is_take && locks_mutation) {
            char msg[200];
            snprintf(msg, sizeof(msg), "cannot mutate '%s' while pointer view '%s' is live",
                     owner_name, v->name);
            diag_add(ck->dl, "R104", line, col, msg,
                     "finish using pointer view before mutating owner");
        } else if (is_reassign && v->is_arena_handle) {
            char msg[200];
            snprintf(msg, sizeof(msg), "cannot reassign '%s' while arena handle '%s' is live",
                     owner_name, v->name);
            diag_add(ck->dl, "R105", line, col, msg,
                     "mutate arena via inout calls instead of replacing the arena binding");
        }
    }
}

static void check_unconsumed_mode(Checker *ck, const Env *env, uint32_t start_index,
                                  uint32_t line, const char *ctx, bool is_err_exit) {
    assert(ck != NULL);
    assert(env != NULL);
    assert(start_index <= env->count);
    for (uint32_t index = start_index; index < env->count; index++) {
        const VarBind *bind = &env->items[index];
        bool managed = bind->is_managed || (is_err_exit && bind->is_err_managed);
        if (bind->is_linear && !bind->moved && !managed) {
            char msg[200];
            char hint[200];
            snprintf(msg, sizeof(msg), "linear resource '%s' not consumed before %s",
                     bind->name, ctx);
            snprintf(hint, sizeof(hint),
                     "consume '%s' via take or use 'with var %s = ... close fn(take %s)'",
                     bind->name, bind->name, bind->name);
            diag_add(ck->dl, "R201", line, 1u, msg, hint);
        }
    }
}

void check_unconsumed_from(Checker *ck, const Env *env, uint32_t start_index,
                           uint32_t line, const char *ctx) {
    check_unconsumed_mode(ck, env, start_index, line, ctx, false);
}

void check_unconsumed_err_from(Checker *ck, const Env *env, uint32_t start_index,
                               uint32_t line, const char *ctx) {
    check_unconsumed_mode(ck, env, start_index, line, ctx, true);
}

bool env_has_unmanaged_linear(const Checker *ck, const Env *env) {
    assert(ck != NULL);
    assert(env != NULL);
    if (ck->pending_linear_temps > 0u) {
        return true;
    }
    for (uint32_t i = 0u; i < env->count; i++) {
        const VarBind *b = &env->items[i];
        if (b->is_linear && !b->moved && !b->is_managed && !b->is_err_managed) {
            return true;
        }
    }
    return false;
}

void check_unmanaged_linear_for_panic(Checker *ck, const Env *env, uint32_t line) {
    assert(ck != NULL);
    assert(env != NULL);
    if (ck->pending_linear_temps > 0u) {
        diag_add(ck->dl, "R201", line, 1u,
                 "unmanaged temporary linear resource could leak on panic",
                 "bind linear resources to 'with ... close' or 'defer' before panicking");
    }
    for (uint32_t i = 0u; i < env->count; i++) {
        const VarBind *b = &env->items[i];
        if (b->is_linear && !b->moved && !b->is_managed && !b->is_err_managed) {
            char msg[200];
            snprintf(msg, sizeof(msg),
                     "unmanaged linear resource '%s' could leak on panic", b->name);
            diag_add(ck->dl, "R201", line, 1u, msg,
                     "manage linear resources with 'with ... close' or 'defer' before panicking");
        }
    }
}

const char *expr_root_var(const Expr *expr) {
    if (expr == NULL) { return NULL; }
    if (expr->kind == EX_VAR) { return expr->u.var_name; }
    if (expr->kind == EX_FIELD) { return expr_root_var(expr->u.field.base); }
    if (expr->kind == EX_INDEX) { return expr_root_var(expr->u.index_expr.base); }
    return NULL;
}

const char *checker_active_module(const Checker *ck) {
    assert(ck != NULL);
    if (ck->cur_fn != NULL && ck->cur_fn->origin_module[0] != '\0') {
        return ck->cur_fn->origin_module;
    }
    return ck->prog->module_name;
}

bool checker_can_access_mod(const Checker *ck, const char *mod) {
    assert(ck != NULL);
    if (program_has_import(ck->prog, mod)) { return true; }
    if (strcmp(mod, checker_active_module(ck)) == 0) { return true; }
    return ck->cur_fn != NULL && ck->cur_fn->gen_base[0] != '\0' &&
           ck->cur_fn->origin_module[0] != '\0' &&
           strcmp(ck->cur_fn->origin_module, ck->prog->module_name) != 0;
}

bool is_foreign_linear(const Checker *ck, const StructDef *sd) {
    if (sd == NULL || sd->kind != SK_LINEAR) {
        return false;
    }
    const char *active = checker_active_module(ck);
    return sd->origin_module[0] != '\0' && strcmp(sd->origin_module, active) != 0;
}

enum {
    SPAWN_PARENT_READ = 1u, SPAWN_PARENT_WRITE = 2u,
    SPAWN_CHILD_COPY = 4u, SPAWN_CHILD_READ = 8u, SPAWN_CHILD_WRITE = 16u
};

void check_scope_parent_access(Checker *ck, const VarBind *bind, ParamMode mode,
                               uint32_t line, uint32_t col) {
    for (ParallelScope *frame = ck->parallel_scope; frame != NULL; frame = frame->outer) {
        if (bind->env_index >= frame->base_env) { continue; }
        uint8_t *access = &frame->access[bind->env_index];
        bool writes = mode == MODE_INOUT || (mode == MODE_TAKE && !bind->is_free);
        if ((*access & SPAWN_CHILD_WRITE) != 0u ||
            (writes && (*access & SPAWN_CHILD_READ) != 0u)) {
            diag_add(ck->dl, "R604", line, col, "parent access conflicts with spawn capture",
                     "access the binding after scope joins or share mutable state through Cown");
        }
        *access |= writes ? SPAWN_PARENT_WRITE : SPAWN_PARENT_READ;
    }
}

static void check_when_outer_access(Checker *ck, const VarBind *bind, ParamMode expect_mode,
                                    uint32_t line, uint32_t col) {
    if (type_is_fn(bind->type_ref) && bind->fn_may_capture) {
        diag_add(ck->dl, "R601", line, col, "cannot use outer callback inside 'when' block",
                 "create or invoke callbacks outside 'when'");
    } else if (type_has_cown(ck->prog, bind->type_ref, 0u)) {
        diag_add(ck->dl, "R601", line, col,
                 "cannot reference or pass outer Cown inside 'when' block",
                 "list all required cowns in the 'when (...)' header");
    } else if (expect_mode == MODE_INOUT) {
        diag_add(ck->dl, "R601", line, col,
                 "cannot pass outer variable as 'inout' inside 'when' block",
                 "only mutate cowns listed in when(...) or locals declared inside when");
    } else if (expect_mode == MODE_TAKE && !bind->is_free) {
        diag_add(ck->dl, "R601", line, col,
                 "cannot move or consume outer non-Free variable inside 'when' block",
                 "pass outer data by 'read' instead of 'take'");
    }
}

void check_var_access_barriers(Checker *ck, const VarBind *bind, ParamMode expect_mode,
                               uint32_t line, uint32_t col) {
    assert(ck != NULL);
    assert(bind != NULL);
    check_scope_parent_access(ck, bind, expect_mode, line, col);
    if (ck->spawn_depth > 0u && bind->scope_depth < ck->spawn_min_scope) {
        char msg[180];
        snprintf(msg, sizeof(msg),
                 "outer variable '%s' must be explicitly listed in spawn [...] captures",
                 bind->name);
        diag_add(ck->dl, "R604", line, col, msg,
                 "add variable to spawn [...] capture list");
    }
    if (ck->isolate_depth > 0u && bind->scope_depth < ck->isolate_min_scope) {
        if (type_is_fn(bind->type_ref) && (bind->fn_may_capture || bind->fn_hidden_scope)) {
            diag_add(ck->dl, "R608", line, col, "cannot use outer callback inside isolate",
                     "create the callback inside isolate");
        } else if (type_has_cown(ck->prog, bind->type_ref, 0u)) {
            diag_add(ck->dl, "R608", line, col,
                     "cannot reference or pass outer Cown inside 'isolate' block",
                     "keep Cown access outside isolate so panics cannot poison shared state");
        } else if (expect_mode == MODE_INOUT) {
            diag_add(ck->dl, "R608", line, col,
                     "cannot pass outer variable as 'inout' inside 'isolate' block",
                     "compute locally inside isolate and yield the result");
        } else if (expect_mode == MODE_TAKE && !bind->is_free) {
            diag_add(ck->dl, "R608", line, col,
                     "cannot move or consume outer non-Free variable inside 'isolate' block",
                     "pass outer data by 'read' instead of 'take'");
        }
    }
    if (ck->when_depth > 0u && bind->scope_depth < ck->when_min_scope) {
        check_when_outer_access(ck, bind, expect_mode, line, col);
    }
}

static TypeRef *check_expr_var(Checker *ck, Expr *e, Env *env, uint32_t effs,
                               ParamMode expect_mode) {
    VarBind *bind = env_find(env, e->u.var_name);
    if (bind == NULL) {
        const ConstDef *cd = find_const_def(ck->prog, e->u.var_name);
        if (cd != NULL) {
            if (expect_mode == MODE_INOUT) {
                diag_add(ck->dl, "R302", e->line, e->col, "cannot pass const as inout",
                         "copy const into a 'var' first");
            }
            e->is_const_ref = true;
            return cd->type_ref;
        }
        const FnDef *fn = find_fn_def(ck->prog, checker_active_module(ck), e->u.var_name);
        if (fn != NULL) {
            return check_fn_ref_expr(ck, e, fn, effs);
        }
        char msg[160];
        snprintf(msg, sizeof(msg), "unknown variable '%s'", e->u.var_name);
        diag_add(ck->dl, "R301", e->line, e->col, msg, "declare variable with let or var first");
        return &TY_UNIT;
    }
    if (bind->moved) {
        char msg[160];
        snprintf(msg, sizeof(msg), "use of moved value '%s' (moved at line %u)",
                 bind->name, bind->moved_line);
        diag_add(ck->dl, "R206", e->line, e->col, msg,
                 "use a live binding or borrow the value before transferring ownership");
    }
    check_var_access_barriers(ck, bind, expect_mode, e->line, e->col);
    if (expect_mode == MODE_TAKE) { closure_check_take_outer(ck, env, bind, e->line, e->col); }
    closure_record_capture(ck, env, bind, expect_mode == MODE_INOUT, e->line, e->col);
    if (expect_mode != MODE_INOUT) {
        check_closure_mut_borrow_read(ck, env, bind->name, e->line, e->col);
    }
    if (expect_mode == MODE_INOUT) {
        if (bind->is_when_cown) { ck->when_mutated = true; }
        if (!bind->is_mut && !(bind->is_param && bind->param_mode == MODE_INOUT)) {
            diag_add(ck->dl, "R302", e->line, e->col, "cannot pass immutable variable as inout",
                     "declare with 'var' or 'with var'");
        }
        check_owner_lock(ck, env, bind->name, false, false, e->line, e->col);
    } else if (expect_mode == MODE_TAKE) {
        bool is_borrowed = bind->is_param &&
                           (bind->param_mode == MODE_READ || bind->param_mode == MODE_INOUT);
        if (is_borrowed && !bind->is_free) {
            diag_add(ck->dl, "R106", e->line, e->col, "cannot move borrowed parameter",
                     "pass 'read'/'inout' or use 'take'");
        } else if (!bind->is_free) {
            if (bind->is_managed) {
                diag_add(ck->dl, "R205", e->line, e->col,
                         "managed resource cannot be manually consumed (managed by with/defer)",
                         "let the enclosing with/defer close clause consume it automatically");
            }
            check_owner_lock(ck, env, bind->name, true, false, e->line, e->col);
            bind->moved = true;
            bind->moved_line = e->line;
        }
    }
    return bind->type_ref;
}

static void diag_unknown_field(Checker *ck, const StructDef *sd, const Expr *e) {
    assert(ck != NULL);
    assert(sd != NULL);
    char msg[160];
    char hint[240];
    snprintf(msg, sizeof(msg), "struct '%s' has no field '%s'", sd->name, e->u.field.field_name);
    int pos = snprintf(hint, sizeof(hint), "available fields on '%s': ", sd->name);
    size_t used = (pos > 0 && (size_t)pos < sizeof(hint)) ? (size_t)pos : 0u;
    for (uint32_t i = 0u; i < sd->field_count && used + 4u < sizeof(hint); i++) {
        int n = snprintf(hint + used, sizeof(hint) - used, "%s%s",
                         i > 0u ? ", " : "", sd->fields[i].name);
        if (n < 0 || (size_t)n >= sizeof(hint) - used) { break; }
        used += (size_t)n;
    }
    diag_add(ck->dl, "R305", e->line, e->col, msg,
             sd->field_count > 0u ? hint : "check field name spelling");
}

static TypeRef *check_struct_field_access(Checker *ck, const Expr *e, const TypeRef *base_ty,
                                          bool is_wv, ParamMode expect_mode) {
    const StructDef *sd = find_struct_def(ck->prog, is_wv ? base_ty->arg0->name : base_ty->name);
    if (sd == NULL) {
        diag_add(ck->dl, "R305", e->line, e->col, "field access on non-struct type",
                 "access fields only on structs or WireView(T, r)");
        return &TY_UNIT;
    }
    if (!is_wv && is_foreign_linear(ck, sd)) {
        char msg[200];
        snprintf(msg, sizeof(msg), "cannot read field '%s' of foreign linear struct '%s'",
                 e->u.field.field_name, sd->name);
        diag_add(ck->dl, "R403", e->line, e->col, msg,
                 "call the defining module's public functions instead");
        return &TY_UNIT;
    }
    for (uint32_t index = 0u; index < sd->field_count; index++) {
        if (strcmp(sd->fields[index].name, e->u.field.field_name) != 0) { continue; }
        TypeRef *fty = sd->fields[index].type_ref;
        if (is_wv) {
            const StructDef *sub = find_struct_def(ck->prog, fty->name);
            if (sub != NULL && sub->wire_endian != WIRE_NONE) {
                return type_make(ck->arena, "WireView", fty, base_ty->arg1);
            }
            return fty;
        }
        TypeRef *res = fty;
        if (sd->region_param_count > 0u) {
            RegionMap rmap;
            rmap.count = 0u;
            for (uint32_t k = 0u; k < sd->region_param_count; k++) {
                const TypeRef *ak = type_arg_at(base_ty, k);
                if (ak != NULL) {
                    (void)region_map_bind(&rmap, sd->region_params[k], ak->name, NULL);
                }
            }
            res = type_subst_region(ck->arena, fty, &rmap, 0u);
        }
        if (expect_mode == MODE_TAKE && type_is_linear(ck->prog, res, 0u)) {
            diag_add(ck->dl, "R202", e->line, e->col,
                     "cannot move linear field out of struct via '.' projection",
                     "destructure struct with 'let Struct { ... } = val' to consume fields");
        } else if (expect_mode == MODE_TAKE && type_has_owned_container(ck->prog, res, 0u)) {
            diag_add(ck->dl, "R106", e->line, e->col,
                     "cannot copy or move container-owning field out of struct via '.'",
                     "borrow field with 'read s.field' / 'inout s.field' or destructure struct");
        }
        return res;
    }
    diag_unknown_field(ck, sd, e);
    return &TY_UNIT;
}

static TypeRef *check_expr_field(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                 uint32_t effs, ParamMode expect_mode) {
    if (e->u.field.base->kind == EX_TYPE_ARG &&
        checker_can_access_mod(ck, e->u.field.base->u.type_arg_name)) {
        const FnDef *mf = find_fn_def(ck->prog, e->u.field.base->u.type_arg_name,
                                      e->u.field.field_name);
        if (mf != NULL) { return check_fn_ref_expr(ck, e, mf, effs); }
    }
    ParamMode bmode = (expect_mode == MODE_INOUT) ? MODE_INOUT : MODE_READ;
    TypeRef *base_ty = check_expr(ck, e->u.field.base, env, ret_ty, effs, bmode);
    if (strcmp(base_ty->name, "UdpPacket") == 0) {
        if (strcmp(e->u.field.field_name, "port") == 0 ||
            strcmp(e->u.field.field_name, "len") == 0) {
            return &TY_INT;
        }
        diag_add(ck->dl, "R305", e->line, e->col,
                 "UdpPacket only has fields 'port' and 'len'", "use pkt.port or pkt.len");
        return &TY_INT;
    }
    if (strcmp(base_ty->name, "FileStat") == 0) {
        TypeRef *field = file_stat_field_type(e->u.field.field_name);
        if (field != NULL) { return field; }
        diag_add(ck->dl, "R305", e->line, e->col,
                 "FileStat only has fields 'size', 'is_dir', and 'mtime_ms'",
                 "use st.size, st.is_dir, or st.mtime_ms");
        return &TY_INT;
    }
    bool is_wv = strcmp(base_ty->name, "WireView") == 0 && base_ty->arg0 != NULL;
    return check_struct_field_access(ck, e, base_ty, is_wv, expect_mode);
}

static TypeRef *check_expr_subslice(Checker *ck, Expr *e, Env *env,
                                    TypeRef *ret_ty, uint32_t effs) {
    TypeRef *base_ty = check_expr(ck, e->u.subslice.base, env, ret_ty, effs, MODE_READ);
    TypeRef *st_ty = check_expr(ck, e->u.subslice.start, env, ret_ty, effs, MODE_READ);
    TypeRef *en_ty = check_expr(ck, e->u.subslice.end, env, ret_ty, effs, MODE_READ);
    if (!type_eq(st_ty, &TY_INT) || !type_eq(en_ty, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "subslice bounds must have type Int",
                 "write xs[start .. end] with Int bounds");
    }
    if (strcmp(base_ty->name, "Slice") == 0 && base_ty->arg0 != NULL) {
        return type_make(ck->arena, "Slice", base_ty->arg0, NULL);
    }
    if (strcmp(base_ty->name, "Bytes") == 0 || strcmp(base_ty->name, "ByteBuf") == 0) {
        char reg[RAIN_IDENT_LEN_MAX] = "@tmp";
        if (e->u.subslice.base->kind != EX_VAR) {
            diag_add(ck->dl, "R101", e->line, e->col, "cannot subslice temporary Bytes/ByteBuf",
                     "bind Bytes or ByteBuf to a local variable first");
        } else {
            VarBind *vb = env_find(env, e->u.subslice.base->u.var_name);
            if (vb != NULL) { owner_region_for_var(vb, reg); }
        }
        return type_make(ck->arena, "Slice", type_make(ck->arena, reg, NULL, NULL), NULL);
    }
    if (is_array_type(base_ty)) {
        if (strcmp(base_ty->arg0->name, "u8") != 0) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "subslice on fixed array requires [u8; N] (Slice(r) is a byte view)",
                     "use [u8; N] for zero-copy byte slicing");
            return type_make(ck->arena, "Slice", type_make(ck->arena, "@err", NULL, NULL), NULL);
        }
        if (e->u.subslice.base->is_const_ref) {
            return type_make(ck->arena, "Slice", type_make(ck->arena, "static", NULL, NULL), NULL);
        }
        char reg[RAIN_IDENT_LEN_MAX] = "@tmp";
        if (!is_owner_path_expr(e->u.subslice.base, 0u)) {
            diag_add(ck->dl, "R101", e->line, e->col, "cannot subslice temporary [u8; N] array",
                     "bind array to a local variable or const first");
        } else {
            const char *root = expr_root_var(e->u.subslice.base);
            VarBind *vb = root != NULL ? env_find(env, root) : NULL;
            if (vb != NULL) { owner_region_for_var(vb, reg); }
        }
        return type_make(ck->arena, "Slice", type_make(ck->arena, reg, NULL, NULL), NULL);
    }
    diag_add(ck->dl, "R303", e->line, e->col,
             "subslice requires Slice(r), Bytes, ByteBuf, or [u8; N]",
             "use xs[start .. end] only on Slice, Bytes, ByteBuf, or [u8; N]");
    return type_make(ck->arena, "Slice", type_make(ck->arena, "@err", NULL, NULL), NULL);
}

static TypeRef *check_arena_index_expr(Checker *ck, const Expr *e, Env *env, TypeRef *base_ty,
                                       const TypeRef *idx_ty, ParamMode expect_mode) {
    if (expect_mode == MODE_INOUT && strcmp(base_ty->name, "FrozenArena") == 0) {
        diag_add(ck->dl, "R302", e->line, e->col,
                 "cannot mutate element of immutable FrozenArena via inout",
                 "mutate Arena before calling freeze");
    }
    char areg[RAIN_IDENT_LEN_MAX] = "@tmp";
    if (is_owner_path_expr(e->u.index_expr.base, 0u)) {
        const char *root = expr_root_var(e->u.index_expr.base);
        VarBind *vb = root != NULL ? env_find(env, root) : NULL;
        if (vb != NULL) {
            if (vb->arena_removed) {
                diag_add(ck->dl, "R109", e->line, e->col,
                         "cannot infallibly index Arena after arena_remove",
                         "use Pool(T) for removable slabs or arena_get");
            }
            vb->arena_infallible = true;
            slab_region_for_path(e->u.index_expr.base, vb, false, areg);
        }
    }
    if (strcmp(idx_ty->name, "Handle") != 0 || idx_ty->arg0 == NULL || idx_ty->arg1 == NULL) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "Arena/FrozenArena index requires Handle(T, r)", "pass Handle(T, r)");
    } else if (!type_eq(idx_ty->arg0, base_ty->arg0)) {
        diag_add(ck->dl, "R303", e->line, e->col, "Handle element type mismatches Arena(T)",
                 "pass Handle matching Arena element type");
    } else if (strcmp(idx_ty->arg1->name, areg) != 0) {
        diag_add(ck->dl, "R109", e->line, e->col,
                 "cross-arena Handle misuse in arena[h] indexing",
                 "index Arena/FrozenArena only with Handles from that exact arena");
    }
    if (expect_mode == MODE_TAKE && type_has_owned_container(ck->prog, base_ty->arg0, 0u)) {
        diag_add(ck->dl, "R106", e->line, e->col,
                 "cannot copy or move container-owning element out of Arena",
                 "borrow element in place with 'read arena[h]' or 'inout arena[h]'");
    }
    return base_ty->arg0;
}

static TypeRef *check_expr_index(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                 uint32_t effs, ParamMode expect_mode) {
    ParamMode bmode = (expect_mode == MODE_INOUT) ? MODE_INOUT : MODE_READ;
    TypeRef *base_ty = check_expr(ck, e->u.index_expr.base, env, ret_ty, effs, bmode);
    TypeRef *idx_ty = check_expr(ck, e->u.index_expr.index, env, ret_ty, effs, MODE_READ);
    if ((strcmp(base_ty->name, "Arena") == 0 || strcmp(base_ty->name, "FrozenArena") == 0) &&
        base_ty->arg0 != NULL) {
        return check_arena_index_expr(ck, e, env, base_ty, idx_ty, expect_mode);
    }
    if (!type_eq(idx_ty, &TY_INT)) {
        diag_add(ck->dl, "R303", e->line, e->col, "index expression must have type Int",
                 "pass an Int index");
    }
    if (strcmp(base_ty->name, "Slice") == 0 || strcmp(base_ty->name, "Bytes") == 0 ||
        strcmp(base_ty->name, "ByteBuf") == 0) {
        if (expect_mode == MODE_INOUT) {
            diag_add(ck->dl, "R302", e->line, e->col,
                     "cannot pass byte element of Bytes/ByteBuf/Slice as inout",
                     "assign byte element via 'buf[i] = val' instead");
        }
        return &TY_INT;
    }
    if (strcmp(base_ty->name, "List") == 0 && base_ty->arg0 != NULL) {
        if (expect_mode == MODE_TAKE && type_has_owned_container(ck->prog, base_ty->arg0, 0u)) {
            diag_add(ck->dl, "R106", e->line, e->col,
                     "cannot copy or move container-owning element out of List",
                     "borrow in place with 'read xs[i]', 'inout xs[i]', or 'for x in read xs'");
        }
        return base_ty->arg0;
    }
    if (is_array_type(base_ty)) {
        if (expect_mode == MODE_TAKE && type_needs_drop(ck->prog, base_ty->arg0, 0u)) {
            diag_add(ck->dl, "R106", e->line, e->col,
                     "cannot copy or move owned element out of fixed array",
                     "borrow in place with 'read arr[i]', 'inout arr[i]', or 'for x in read arr'");
        }
        return base_ty->arg0;
    }
    char bt[96];
    char msg[180];
    fmt_type_ref(base_ty, bt, sizeof(bt));
    snprintf(msg, sizeof(msg), "cannot index value of type '%s'", bt);
    diag_add(ck->dl, "R303", e->line, e->col, msg,
             "index only Slice, Bytes, ByteBuf, [T; N], List(T), Arena(T), or FrozenArena(T)");
    return &TY_UNIT;
}

static void fmt_type_ref_d(const TypeRef *t, char *out, size_t cap, uint32_t depth) {
    if (t == NULL || depth >= 16u) {
        snprintf(out, cap, "Unknown");
        return;
    }
    if (t->fn_sig != NULL) {
        char rt[48] = "Unit";
        if (t->fn_sig->ret_type != NULL) {
            fmt_type_ref_d(t->fn_sig->ret_type, rt, sizeof(rt), depth + 1u);
        }
        char ef[80] = "";
        size_t used = 0u;
        for (const RainEffect *e = RAIN_EFFECTS; e->name != NULL; e++) {
            if ((t->fn_sig->effects & e->bit) == 0u) { continue; }
            int n = snprintf(ef + used, sizeof(ef) - used, "%s%s",
                             used == 0u ? " with " : " + ", e->name);
            if (n > 0 && (size_t)n < sizeof(ef) - used) { used += (size_t)n; }
        }
        if (t->fn_sig->uses_cown_sync && used + 14u < sizeof(ef)) {
            snprintf(ef + used, sizeof(ef) - used, "%sCownSync", used == 0u ? " with " : " + ");
        }
        snprintf(out, cap, "%sfn(%u params) -> %s%s",
                 t->fn_sig->is_extern_c ? "extern \"C\" " : "",
                 t->fn_sig->param_count, rt, ef);
        return;
    }
    if (is_array_type(t)) {
        char eb[64];
        fmt_type_ref_d(t->arg0, eb, sizeof(eb), depth + 1u);
        snprintf(out, cap, "[%s; %s]", eb, t->arg1->name);
        return;
    }
    if (t->arg0 != NULL && t->arg1 != NULL) {
        char a0[48];
        char a1[48];
        fmt_type_ref_d(t->arg0, a0, sizeof(a0), depth + 1u);
        fmt_type_ref_d(t->arg1, a1, sizeof(a1), depth + 1u);
        snprintf(out, cap, "%s(%s, %s)", t->name, a0, a1);
    } else if (t->arg0 != NULL) {
        char a0[64];
        fmt_type_ref_d(t->arg0, a0, sizeof(a0), depth + 1u);
        snprintf(out, cap, "%s(%s)", t->name, a0);
    } else {
        snprintf(out, cap, "%s", t->name);
    }
}

void fmt_type_ref(const TypeRef *t, char *out, size_t cap) {
    fmt_type_ref_d(t, out, cap, 0u);
}

static bool is_num_lit_tree(const Expr *e, uint32_t depth) {
    if (e == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (e->kind == EX_INT || e->kind == EX_FLOAT) { return true; }
    if (e->kind == EX_UNARY) {
        return (e->u.unary.op == TK_MINUS || e->u.unary.op == TK_TILDE) &&
               is_num_lit_tree(e->u.unary.operand, depth + 1u);
    }
    if (e->kind == EX_BINARY) {
        TokKind op = e->u.binary.op;
        bool arith = op == TK_PLUS || op == TK_MINUS || op == TK_STAR || op == TK_SLASH ||
                     op == TK_PERCENT || op == TK_PLUS_WRAP || op == TK_MINUS_WRAP ||
                     op == TK_STAR_WRAP || op == TK_AMP || op == TK_PIPE || op == TK_CARET ||
                     op == TK_SHL || op == TK_SHR;
        return arith && is_num_lit_tree(e->u.binary.lhs, depth + 1u) &&
               is_num_lit_tree(e->u.binary.rhs, depth + 1u);
    }
    return false;
}

static void check_binary_operands(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                  uint32_t effs, const TypeRef *op_want,
                                  TypeRef **out_lt, TypeRef **out_rt) {
    TokKind op = e->u.binary.op;
    if (op == TK_SHL || op == TK_SHR) {
        *out_lt = check_expr_expect(ck, e->u.binary.lhs, env, ret_ty, effs, MODE_READ, op_want);
        *out_rt = check_expr(ck, e->u.binary.rhs, env, ret_ty, effs, MODE_READ);
        return;
    }
    bool ll = is_num_lit_tree(e->u.binary.lhs, 0u);
    bool rl = is_num_lit_tree(e->u.binary.rhs, 0u);
    if (!ll && rl) {
        *out_lt = check_expr_expect(ck, e->u.binary.lhs, env, ret_ty, effs, MODE_READ, op_want);
        const TypeRef *rw = is_numeric_scalar_type(*out_lt) ? *out_lt : op_want;
        *out_rt = check_expr_expect(ck, e->u.binary.rhs, env, ret_ty, effs, MODE_READ, rw);
    } else if (ll && !rl) {
        *out_rt = check_expr_expect(ck, e->u.binary.rhs, env, ret_ty, effs, MODE_READ, op_want);
        const TypeRef *lw = is_numeric_scalar_type(*out_rt) ? *out_rt : op_want;
        *out_lt = check_expr_expect(ck, e->u.binary.lhs, env, ret_ty, effs, MODE_READ, lw);
    } else {
        *out_lt = check_expr_expect(ck, e->u.binary.lhs, env, ret_ty, effs, MODE_READ, op_want);
        *out_rt = check_expr_expect(ck, e->u.binary.rhs, env, ret_ty, effs, MODE_READ, op_want);
    }
}

static TypeRef *check_expr_bool_bin(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                    uint32_t effs) {
    TypeRef *lt = check_expr(ck, e->u.binary.lhs, env, ret_ty, effs, MODE_READ);
    TypeRef *rt = check_expr(ck, e->u.binary.rhs, env, ret_ty, effs, MODE_READ);
    if (!type_eq(lt, &TY_BOOL) || !type_eq(rt, &TY_BOOL)) {
        char ls[96], rs[96], msg[240];
        fmt_type_ref(lt, ls, sizeof(ls));
        fmt_type_ref(rt, rs, sizeof(rs));
        snprintf(msg, sizeof(msg),
                 "boolean operator requires Bool operands, got %s and %s", ls, rs);
        diag_add(ck->dl, "R303", e->line, e->col, msg, "convert both operands to Bool");
    }
    return &TY_BOOL;
}

static TypeRef *check_expr_binary(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                  uint32_t effs, const TypeRef *want_ty) {
    TokKind op = e->u.binary.op;
    if (op == TK_AND || op == TK_OR) { return check_expr_bool_bin(ck, e, env, ret_ty, effs); }
    bool is_cmp = (op == TK_EQEQ || op == TK_BANGEQ || op == TK_LT || op == TK_GT ||
                   op == TK_LE || op == TK_GE);
    const TypeRef *op_want = (!is_cmp && want_ty != NULL && is_numeric_scalar_type(want_ty))
                                 ? want_ty : NULL;
    TypeRef *lt = NULL;
    TypeRef *rt = NULL;
    check_binary_operands(ck, e, env, ret_ty, effs, op_want, &lt, &rt);
    if (is_cmp) {
        bool ok_s = is_numeric_scalar_type(lt) ||
                    ((op == TK_EQEQ || op == TK_BANGEQ) && type_eq(lt, &TY_BOOL));
        if (!type_eq(lt, rt) || !ok_s) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "comparison requires matching numeric scalars (or Bool for ==/!=)",
                     "compare matching scalar widths or use Eq.eq/bytes_eq/slice_eq");
        }
        return &TY_BOOL;
    }
    if (op == TK_SHL || op == TK_SHR) {
        if (!is_int_scalar_type(lt) || (!type_eq(rt, lt) && !type_eq(rt, &TY_INT))) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "shift requires integer LHS and matching width or Int shift count",
                     "pass an integer LHS and Int or matching-width shift count");
        }
        return is_int_scalar_type(lt) ? lt : &TY_INT;
    }
    if (!type_eq(lt, rt)) {
        char ls[96], rs[96], msg[240];
        fmt_type_ref(lt, ls, sizeof(ls));
        fmt_type_ref(rt, rs, sizeof(rs));
        snprintf(msg, sizeof(msg),
                 "binary operator requires matching scalar types, got %s and %s", ls, rs);
        diag_add(ck->dl, "R303", e->line, e->col, msg,
                 "convert explicitly with u32(...), i64(...), f64(...), etc.");
        return is_numeric_scalar_type(lt) ? lt : &TY_INT;
    }
    if (is_float_scalar_type(lt)) {
        if (op != TK_PLUS && op != TK_MINUS && op != TK_STAR && op != TK_SLASH) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "operator not supported on float type (use +, -, *, /)",
                     "use IEEE-754 +, -, *, / or f32_*/float_* builtins");
        }
        return lt;
    }
    if (!is_int_scalar_type(lt)) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "arithmetic/bitwise operator requires integer or float scalar operands",
                 "use matching integer or float scalar types");
        return &TY_INT;
    }
    if (op == TK_SLASH || op == TK_PERCENT) {
        if ((effs & EFF_PANIC) == 0u) {
            const char *hint = strcmp(lt->name, "Int") == 0
                ? "use div_checked/rem_checked(a, b) or add 'with Panic'"
                : "widen operands to Int for div_checked/rem_checked "
                  "(e.g. div_checked(Int(a), Int(b))), or guard divisor != 0 and add 'with Panic'";
            diag_add(ck->dl, "R501", e->line, e->col, "raw '/' or '%' requires 'with Panic'",
                     hint);
        }
        check_unmanaged_linear_for_panic(ck, env, e->line);
    }
    e->u.binary.has_unmanaged_linear = env_has_unmanaged_linear(ck, env);
    return lt;
}

static void diag_try_err_mismatch(Checker *ck, const Expr *e,
                                  const TypeRef *got, const TypeRef *want) {
    assert(ck != NULL);
    assert(e != NULL);
    char gs[96];
    char ws[96];
    char msg[240];
    char hint[240];
    fmt_type_ref(got, gs, sizeof(gs));
    fmt_type_ref(want, ws, sizeof(ws));
    snprintf(msg, sizeof(msg), "'try' error type mismatch: got %s, expected %s", gs, ws);
    snprintf(hint, sizeof(hint),
             "convert %s to %s with map_err(expr, |e| { ... }) or match Result error type",
             gs, ws);
    diag_add(ck->dl, "R306", e->line, e->col, msg, hint);
}

static TypeRef *check_expr_try_only(Checker *ck, Expr *e, Env *env, TypeRef *it, TypeRef *eff_ret) {
    const ClosureFrame *cf = ck->closure_depth ? &ck->closure_stack[ck->closure_depth - 1u] : NULL;
    if (ck->isolate_depth > (cf ? cf->outer_isolate_depth : 0u)) {
        diag_add(ck->dl, "R608", e->line, e->col,
                 "cannot use 'try' directly inside 'isolate' block",
                 "match Result inside isolate or move fallible logic into a helper fn");
    } else if (ck->when_depth > (cf ? cf->outer_when_depth : 0u) ||
               ck->spawn_depth > (cf ? cf->outer_spawn_depth : 0u)) {
        diag_add(ck->dl, "R605", e->line, e->col,
                 "cannot use 'try' directly inside when/spawn block",
                 "move fallible logic into a helper fn called inside block");
    }
    if (strcmp(it->name, "Result") != 0 || it->arg0 == NULL || it->arg1 == NULL) {
        char got[96], msg[180];
        fmt_type_ref(it, got, sizeof(got));
        snprintf(msg, sizeof(msg), "'try' requires Result(T, E), got %s", got);
        diag_add(ck->dl, "R306", e->line, e->col, msg,
                 "remove 'try' or apply it only to a Result(T, E) expression");
        return &TY_UNIT;
    }
    if (eff_ret == NULL || strcmp(eff_ret->name, "Result") != 0 || eff_ret->arg1 == NULL) {
        diag_add(ck->dl, "R306", e->line, e->col, "'try' in function not returning Result",
                 "change return type to Result(T, E)");
    } else if (!type_eq(it->arg1, eff_ret->arg1)) {
        diag_try_err_mismatch(ck, e, it->arg1, eff_ret->arg1);
    }
    if (ck->pending_linear_temps > 0u) {
        diag_add(ck->dl, "R201", e->line, e->col,
                 "linear argument evaluated before 'try' would leak on early error return",
                 "bind fallible 'try' results to 'let'/'var' variables first");
    }
    uint32_t base_env = ck->closure_depth > 0u
                            ? ck->closure_stack[ck->closure_depth - 1u].base_env
                            : 0u;
    check_unconsumed_err_from(ck, env, base_env, e->line, "try early error return");
    return it->arg0;
}

static TypeRef *check_expr_try_wrap(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                    uint32_t effs, const TypeRef *want_ty) {
    TypeRef *eff_ret = (ret_ty == NULL && ck->infer_ret_slot != NULL)
                           ? *ck->infer_ret_slot : ret_ty;
    if (e->kind != EX_TRY && want_ty != NULL && strcmp(want_ty->name, "Result") == 0 &&
        want_ty->arg0 != NULL && want_ty->arg1 != NULL) {
        eff_ret = (TypeRef *)want_ty;
    }
    const TypeRef *inner_want = NULL;
    if (e->kind != EX_TRY && eff_ret != NULL && strcmp(eff_ret->name, "Result") == 0) {
        inner_want = (e->kind == EX_OK) ? eff_ret->arg0 : eff_ret->arg1;
    }
    TypeRef *it = check_expr_expect(ck, e->u.wrap.inner, env, ret_ty, effs, MODE_TAKE, inner_want);
    if (e->kind == EX_TRY) {
        return check_expr_try_only(ck, e, env, it, eff_ret);
    }
    check_storable_fn_expr(ck, env, e->u.wrap.inner, inner_want != NULL ? inner_want : it,
                           e->kind == EX_OK ? "ok(...) payload" : "err(...) payload",
                           e->line, e->col);
    if (eff_ret == NULL || strcmp(eff_ret->name, "Result") != 0 ||
        eff_ret->arg0 == NULL || eff_ret->arg1 == NULL) {
        diag_add(ck->dl, "R306", e->line, e->col, "ok/err in function not returning Result",
                 "change return type to Result(T, E)");
        return eff_ret != NULL ? eff_ret : &TY_UNIT;
    }
    TypeRef *expected = (e->kind == EX_OK) ? eff_ret->arg0 : eff_ret->arg1;
    const char *got_reg = type_find_local_region(ck->prog, it, 0u);
    if (got_reg != NULL && !type_eq(it, expected)) {
        char msg[180];
        snprintf(msg, sizeof(msg), "region escape: value borrows local '%s'", got_reg + 1);
        diag_add(ck->dl, "R101", e->line, e->col, msg,
                 "tie return value to a declared region parameter [r]");
        return eff_ret;
    }
    if (!type_assignable(it, expected)) {
        char eb[64], gb[64], msg[180];
        fmt_type_ref(expected, eb, sizeof(eb));
        fmt_type_ref(it, gb, sizeof(gb));
        snprintf(msg, sizeof(msg), "%s payload mismatch: expected %s, got %s",
                 e->kind == EX_OK ? "ok" : "err", eb, gb);
        diag_add(ck->dl, "R303", e->line, e->col, msg, "match declared Result payload type");
    }
    return eff_ret;
}

static bool unify_struct_regions(Checker *ck, const StructDef *sd, const TypeRef *formal,
                                 const TypeRef *actual, RegionMap *rmap,
                                 uint32_t line, bool invariant) {
    char prev[RAIN_IDENT_LEN_MAX];
    for (uint32_t k = 0u; k < sd->region_param_count; k++) {
        const TypeRef *fk = type_arg_at(formal, k);
        const TypeRef *ak = type_arg_at(actual, k);
        if (fk == NULL || ak == NULL) { continue; }
        if (!invariant && (strcmp(fk->name, "static") == 0 ||
                           strcmp(ak->name, "static") == 0)) {
            continue;
        }
        if (strcmp(fk->name, "static") == 0) {
            if (strcmp(ak->name, "static") != 0) { return false; }
            continue;
        }
        if (!region_map_bind(rmap, fk->name, ak->name, prev)) {
            diag_add(ck->dl, "R108", line, 1u, "region mismatch on view struct",
                     "use view fields originating from matching regions");
            return false;
        }
    }
    return true;
}

static bool unify_type_regions(Checker *ck, const TypeRef *formal, const TypeRef *actual,
                               RegionMap *rmap, uint32_t line, bool is_struct_lit,
                               bool invariant) {
    if (formal == NULL || actual == NULL) { return true; }
    char prev[RAIN_IDENT_LEN_MAX];
    if (strcmp(formal->name, "Slice") == 0 && strcmp(actual->name, "Slice") == 0 &&
        formal->arg0 != NULL && actual->arg0 != NULL) {
        if (!invariant && (strcmp(formal->arg0->name, "static") == 0 ||
                           strcmp(actual->arg0->name, "static") == 0)) {
            return true;
        }
        if (strcmp(formal->arg0->name, "static") == 0) {
            return strcmp(actual->arg0->name, "static") == 0;
        }
        if (!region_map_bind(rmap, formal->arg0->name, actual->arg0->name, prev)) {
            const char *msg = is_struct_lit ? "region mismatch in struct literal"
                                            : "region mismatch on Slice argument";
            diag_add(ck->dl, "R108", line, 1u, msg,
                     "construct/pass views originating from the same owning buffer");
            return false;
        }
        return true;
    }
    if ((strcmp(formal->name, "Handle") == 0 || strcmp(formal->name, "PoolHandle") == 0 ||
         strcmp(formal->name, "WireView") == 0 || strcmp(formal->name, "Cown") == 0) &&
        strcmp(formal->name, actual->name) == 0 &&
        formal->arg1 != NULL && actual->arg1 != NULL) {
        if (!invariant && strcmp(formal->name, "WireView") == 0 &&
            (strcmp(formal->arg1->name, "static") == 0 ||
             strcmp(actual->arg1->name, "static") == 0)) {
            return true;
        }
        if (strcmp(formal->arg1->name, "static") == 0) {
            return strcmp(actual->arg1->name, "static") == 0;
        }
        if (!region_map_bind(rmap, formal->arg1->name, actual->arg1->name, prev)) {
            const char *code = (strcmp(formal->name, "Cown") == 0 ||
                                strcmp(formal->name, "WireView") == 0) ? "R108" : "R109";
            diag_add(ck->dl, code, line, 1u, "region mismatch on handle/view/cown",
                     "use handles or views originating from the same owner");
            return false;
        }
        return true;
    }
    if (strcmp(formal->name, "Result") == 0 && strcmp(actual->name, "Result") == 0) {
        return unify_type_regions(ck, formal->arg0, actual->arg0, rmap, line,
                                  is_struct_lit, invariant) &&
               unify_type_regions(ck, formal->arg1, actual->arg1, rmap, line,
                                  is_struct_lit, invariant);
    }
    const StructDef *sd = find_struct_def(ck->prog, formal->name);
    if (sd != NULL && sd->region_param_count > 0u && strcmp(formal->name, actual->name) == 0) {
        return unify_struct_regions(ck, sd, formal, actual, rmap, line, invariant);
    }
    return true;
}

static void check_struct_field_init(Checker *ck, const StructDef *sd, const FieldInit *fi,
                                    TypeRef *expected, TypeRef *got, RegionMap *rmap) {
    if (expected == NULL) {
        diag_add(ck->dl, "R305", fi->line, 1u, "unknown field in struct literal",
                 "check struct field names");
        return;
    }
    if (strcmp(got->name, "Cown") == 0 && got->arg1 != NULL) {
        diag_add(ck->dl, "R101", fi->line, 1u,
                 "region escape: scoped cown cannot be stored in a struct",
                 "keep scoped cowns local to their 'with cown' block");
        return;
    }
    if (sd->region_param_count > 0u) {
        if (!unify_type_regions(ck, expected, got, rmap, fi->line, true, false)) { return; }
    }
    TypeRef *inst = type_subst_region(ck->arena, expected, rmap, 0u);
    if (!type_assignable(got, inst)) {
        diag_add(ck->dl, "R303", fi->line, 1u, "struct field type mismatch",
                 "pass matching field type");
    }
}

static TypeRef *check_expr_struct_lit(Checker *ck, Expr *e, Env *env,
                                      TypeRef *ret_ty, uint32_t effs) {
    const StructDef *sd = find_struct_def(ck->prog, e->u.slit.struct_name);
    if (sd == NULL) {
        char msg[160];
        snprintf(msg, sizeof(msg), "unknown struct '%s'", e->u.slit.struct_name);
        diag_add(ck->dl, "R307", e->line, e->col, msg, "declare struct before constructing it");
        return &TY_UNIT;
    }
    if (sd->kind == SK_EXTERN && sd->field_count == 0u) {
        diag_add(ck->dl, "R502", e->line, e->col,
                 "cannot construct empty opaque extern struct by value",
                 "pass or store opaque C handles via ExternPtr(Tag)");
    }
    if (is_foreign_linear(ck, sd)) {
        char msg[200];
        snprintf(msg, sizeof(msg), "cannot construct foreign linear struct '%s' outside '%s'",
                 sd->name, sd->origin_module);
        diag_add(ck->dl, "R403", e->line, e->col, msg,
                 "call the defining module's public constructor");
    }
    if (e->u.slit.init_count != sd->field_count) {
        diag_add(ck->dl, "R305", e->line, e->col, "struct literal field count mismatch",
                 "initialize every struct field exactly once");
    }
    bool seen[RAIN_FIELD_COUNT_MAX];
    memset(seen, 0, sizeof(seen));
    RegionMap rmap;
    rmap.count = 0u;
    uint32_t saved_pend = ck->pending_linear_temps;
    for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
        const FieldInit *fi = &e->u.slit.inits[i];
        TypeRef *expected = NULL;
        for (uint32_t j = 0u; j < sd->field_count; j++) {
            if (strcmp(sd->fields[j].name, fi->name) == 0) {
                expected = sd->fields[j].type_ref;
                if (seen[j]) {
                    diag_add(ck->dl, "R305", fi->line, 1u, "duplicate field in struct literal",
                             "initialize each struct field once");
                }
                seen[j] = true;
                break;
            }
        }
        TypeRef *got = check_expr_expect(ck, fi->value, env, ret_ty, effs, MODE_TAKE, expected);
        check_storable_fn_expr(ck, env, fi->value, expected, "struct field", fi->line, 1u);
        if (type_is_linear(ck->prog, got, 0u)) { ck->pending_linear_temps += 1u; }
        check_struct_field_init(ck, sd, fi, expected, got, &rmap);
    }
    ck->pending_linear_temps = saved_pend;
    TypeRef *out = type_make(ck->arena, sd->name, NULL, NULL);
    for (uint32_t k = 0u; k < sd->region_param_count; k++) {
        const char *bound = region_map_lookup(&rmap, sd->region_params[k]);
        type_set_arg(out, k, type_make(ck->arena, bound != NULL ? bound : "static", NULL, NULL));
    }
    return out;
}

static bool expr_uses_owner(const Env *env, const Expr *e, const char *owner, uint32_t depth) {
    if (e == NULL || owner == NULL || owner[0] == '\0' || depth >= RAIN_AST_DEPTH_MAX) {
        return false;
    }
    if (e->kind == EX_VAR) {
        const VarBind *vb = env_find((Env *)env, e->u.var_name);
        const VarBind *ob = env_find((Env *)env, owner);
        return vb != NULL && vb->is_ptr_view && var_borrows_owner(env, ob, vb);
    }
    if (e->kind == EX_FIELD) { return expr_uses_owner(env, e->u.field.base, owner, depth + 1u); }
    if (e->kind == EX_INDEX) {
        return expr_uses_owner(env, e->u.index_expr.base, owner, depth + 1u) ||
               expr_uses_owner(env, e->u.index_expr.index, owner, depth + 1u);
    }
    if (e->kind == EX_SUBSLICE) {
        const char *sr = expr_root_var(e->u.subslice.base);
        if (sr != NULL && strcmp(sr, owner) == 0) { return true; }
        return expr_uses_owner(env, e->u.subslice.base, owner, depth + 1u) ||
               expr_uses_owner(env, e->u.subslice.start, owner, depth + 1u) ||
               expr_uses_owner(env, e->u.subslice.end, owner, depth + 1u);
    }
    if (e->kind == EX_UNARY) {
        return expr_uses_owner(env, e->u.unary.operand, owner, depth + 1u);
    }
    if (e->kind == EX_BINARY) {
        return expr_uses_owner(env, e->u.binary.lhs, owner, depth + 1u) ||
               expr_uses_owner(env, e->u.binary.rhs, owner, depth + 1u);
    }
    if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        return expr_uses_owner(env, e->u.wrap.inner, owner, depth + 1u);
    }
    if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            if (expr_uses_owner(env, e->u.call.args[i].expr, owner, depth + 1u)) {
                return true;
            }
        }
    }
    if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            if (expr_uses_owner(env, e->u.array_lit.elems[i], owner, depth + 1u)) {
                return true;
            }
        }
    }
    if (e->kind == EX_ARRAY_REPEAT) {
        return expr_uses_owner(env, e->u.array_repeat.value, owner, depth + 1u) ||
               expr_uses_owner(env, e->u.array_repeat.count_expr, owner, depth + 1u);
    }
    return false;
}

void check_expr_alias_owner(Checker *ck, const Env *env, const char *writer_owner,
                            const Expr *reader_expr, uint32_t line) {
    assert(ck != NULL);
    assert(env != NULL);
    if (expr_uses_owner(env, reader_expr, writer_owner, 0u)) {
        diag_add(ck->dl, "R107", line, 1u,
                 "aliasing conflict: argument borrows owner mutated or consumed in same call",
                 "copy or finish reading view before mutating or consuming its owner");
    }
}

static bool expr_access_path(const Expr *expr, char out[128]) {
    if (expr == NULL) { return false; }
    if (expr->kind == EX_VAR) {
        snprintf(out, 128, "%s", expr->u.var_name);
        return true;
    }
    if (expr->kind == EX_FIELD) {
        char base[128];
        if (!expr_access_path(expr->u.field.base, base)) { return false; }
        snprintf(out, 128, "%s.%s", base, expr->u.field.field_name);
        return true;
    }
    if (expr->kind == EX_INDEX) {
        return expr_access_path(expr->u.index_expr.base, out);
    }
    if (expr->kind == EX_SUBSLICE) {
        return expr_access_path(expr->u.subslice.base, out);
    }
    return false;
}

static bool paths_overlap(const char *a, const char *b) {
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la == lb) { return strcmp(a, b) == 0; }
    if (la < lb) { return strncmp(a, b, la) == 0 && b[la] == '.'; }
    return strncmp(a, b, lb) == 0 && a[lb] == '.';
}

static bool path_overlaps_list(char list[][128], uint32_t count, const char *target) {
    for (uint32_t index = 0u; index < count; index++) {
        if (paths_overlap(list[index], target)) { return true; }
    }
    return false;
}

ParamMode builtin_param_mode(const char *c, uint32_t idx) {
    assert(c != NULL);
    if (strcmp(c, "__json_to_buf") == 0) { return idx == 1u ? MODE_INOUT : MODE_READ; }
    const BuiltinSpec *spec = builtin_spec_find(c);
    if (spec == NULL || idx >= RAIN_BUILTIN_ARITY_MAX) { return MODE_READ; }
    return (ParamMode)spec->param_modes[idx];
}

static const char *mode_kw_str(ParamMode m) {
    if (m == MODE_INOUT) { return "inout"; }
    if (m == MODE_TAKE) { return "take"; }
    return "read";
}

void emit_mode_mismatch_diag(Checker *ck, const CallArg *ca, ParamMode want,
                             const char *msg, const char *hint) {
    assert(ck != NULL);
    assert(ca != NULL);
    const char *mkw = mode_kw_str(want);
    uint32_t col = ca->col > 0u ? ca->col : 1u;
    if (!ca->has_explicit_mode) {
        diag_add_span(ck->dl, "R310", ca->line, col, ca->line, col, msg, hint);
        if (ca->col > 0u) {
            char title[64];
            char repl[16];
            snprintf(title, sizeof(title), "Add call-site mode '%s'", mkw);
            snprintf(repl, sizeof(repl), "%s ", mkw);
            diag_attach_edit(ck->dl, title, ca->line, col, ca->line, col, repl);
        }
        return;
    }
    uint32_t ec = col + ca->mode_len;
    diag_add_span(ck->dl, "R310", ca->line, col, ca->line, ec, msg, hint);
    if (ca->col > 0u && ca->mode_len > 0u) {
        char title[64];
        snprintf(title, sizeof(title), "Replace call-site mode with '%s'", mkw);
        diag_attach_edit(ck->dl, title, ca->line, col, ca->line, ec, mkw);
    }
}

void check_builtin_arg_modes(Checker *ck, const Expr *e) {
    assert(ck != NULL);
    assert(e != NULL);
    const char *c = e->u.call.callee;
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        const CallArg *ca = &e->u.call.args[i];
        if (ca->expr->kind == EX_TYPE_ARG) { continue; }
        if (strcmp(c, "map_put") == 0 && i == 2u) {
            if (ca->has_explicit_mode && ca->mode == MODE_INOUT) {
                emit_mode_mismatch_diag(ck, ca, MODE_READ,
                                        "map_put value mode must be 'read' or 'take'",
                                        "pass value with 'read' or 'take'");
            }
            continue;
        }
        ParamMode exp = builtin_param_mode(c, i);
        if (exp == MODE_INOUT && (!ca->has_explicit_mode || ca->mode != MODE_INOUT)) {
            emit_mode_mismatch_diag(ck, ca, MODE_INOUT,
                                    "mutating builtin requires explicit 'inout' argument mode",
                                    "pass argument with 'inout'");
        } else if (ca->has_explicit_mode && ca->mode != exp) {
            emit_mode_mismatch_diag(ck, ca, exp,
                                    "argument mode mismatches builtin parameter mode",
                                    "use matching read/inout/take mode");
        }
    }
}

typedef struct {
    char paths[32][128];
    char roots[32][RAIN_IDENT_LEN_MAX];
    uint32_t count;
    bool overflow;
} MutPathSet;

static void mutset_add(MutPathSet *ms, const char *path, const char *root) {
    if (path == NULL || path[0] == '\0' || root == NULL || root[0] == '\0') { return; }
    for (uint32_t i = 0u; i < ms->count; i++) {
        if (strcmp(ms->paths[i], path) == 0 && strcmp(ms->roots[i], root) == 0) { return; }
    }
    if (ms->count >= 32u) { ms->overflow = true; return; }
    uint32_t idx = ms->count++;
    snprintf(ms->paths[idx], 128, "%s", path);
    snprintf(ms->roots[idx], RAIN_IDENT_LEN_MAX, "%s", root);
}

static bool arg_is_mut_or_move(const Program *prog, const Env *env, ParamMode pm,
                               const TypeRef *param_ty, const Expr *arg_expr) {
    if (pm == MODE_INOUT) { return true; }
    if (pm != MODE_TAKE) { return false; }
    if (param_ty != NULL) { return !type_is_free(prog, param_ty, 0u); }
    const char *rv = expr_root_var(arg_expr);
    const VarBind *vb = rv != NULL ? env_find((Env *)env, rv) : NULL;
    return vb != NULL && !vb->is_free;
}

static void collect_loan_muts(Checker *ck, const Env *env, const Expr *e, MutPathSet *ms) {
    if (e->kind != EX_VAR && e->kind != EX_CLOSURE &&
        !(e->kind == EX_CALL && e->u.call.is_closure_call)) { return; }
    ClosureLoans loans = closure_expr_loans(ck, env, e);
    for (uint32_t i = 0u; i < env->count; i++) {
        if (closure_has_loan(&loans, i, true)) {
            mutset_add(ms, env->items[i].name, env->items[i].name);
        }
    }
}

static void collect_expr_muts(Checker *ck, const Env *env, const Expr *e,
                              MutPathSet *ms, uint32_t depth) {
    if (e == NULL) { return; }
    if (depth >= RAIN_AST_DEPTH_MAX) { ms->overflow = true; return; }
    if (e->kind == EX_FIELD) { collect_expr_muts(ck, env, e->u.field.base, ms, depth + 1u); }
    else if (e->kind == EX_INDEX) {
        collect_expr_muts(ck, env, e->u.index_expr.base, ms, depth + 1u);
        collect_expr_muts(ck, env, e->u.index_expr.index, ms, depth + 1u);
    } else if (e->kind == EX_SUBSLICE) {
        collect_expr_muts(ck, env, e->u.subslice.base, ms, depth + 1u);
        collect_expr_muts(ck, env, e->u.subslice.start, ms, depth + 1u);
        collect_expr_muts(ck, env, e->u.subslice.end, ms, depth + 1u);
    } else if (e->kind == EX_UNARY) {
        collect_expr_muts(ck, env, e->u.unary.operand, ms, depth + 1u);
    } else if (e->kind == EX_BINARY) {
        collect_expr_muts(ck, env, e->u.binary.lhs, ms, depth + 1u);
        collect_expr_muts(ck, env, e->u.binary.rhs, ms, depth + 1u);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        collect_expr_muts(ck, env, e->u.wrap.inner, ms, depth + 1u);
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            collect_expr_muts(ck, env, e->u.slit.inits[i].value, ms, depth + 1u);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            collect_expr_muts(ck, env, e->u.elit.args[i], ms, depth + 1u);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            collect_expr_muts(ck, env, e->u.array_lit.elems[i], ms, depth + 1u);
        }
    } else if (e->kind == EX_ARRAY_REPEAT) {
        collect_expr_muts(ck, env, e->u.array_repeat.value, ms, depth + 1u);
        collect_expr_muts(ck, env, e->u.array_repeat.count_expr, ms, depth + 1u);
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            for (uint32_t c = 0u; c < e->u.when_ex.arms[a].cown_count; c++) {
                const char *cn = e->u.when_ex.arms[a].cowns[c];
                mutset_add(ms, cn, cn);
            }
        }
    } else if (e->kind == EX_CALL) {
        if (e->u.call.is_closure_call) { collect_loan_muts(ck, env, e, ms); }
        const FnDef *cf = find_fn_def(ck->prog, e->u.call.callee_mod, e->u.call.callee);
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            const CallArg *ca = &e->u.call.args[i];
            collect_expr_muts(ck, env, ca->expr, ms, depth + 1u);
            ParamMode pm = (cf != NULL && i < cf->param_count) ? cf->params[i].mode
                         : (cf == NULL && e->u.call.callee_mod[0] == '\0')
                               ? builtin_param_mode(e->u.call.callee, i)
                               : ca->mode;
            const TypeRef *pt = (cf != NULL && i < cf->param_count) ? cf->params[i].type_ref : NULL;
            if (e->u.call.is_closure_call) {
                const FnTypeSig *sig = e->u.call.closure_type->fn_sig;
                if (i < sig->param_count) { pm = sig->param_modes[i]; pt = sig->param_types[i]; }
            }
            collect_loan_muts(ck, env, ca->expr, ms);
            if (arg_is_mut_or_move(ck->prog, env, pm, pt, ca->expr)) {
                const char *rv = expr_root_var(ca->expr);
                char ap[128] = "";
                if (rv != NULL) {
                    if (!expr_access_path(ca->expr, ap)) { snprintf(ap, sizeof(ap), "%s", rv); }
                    mutset_add(ms, ap, rv);
                }
            }
        }
    }
}

static bool lvalue_conflicts_mut(const Env *env, const Expr *e, const char *mpath,
                                 const char *mroot) {
    char rp[128] = "";
    if (expr_access_path(e, rp) && paths_overlap(mpath, rp)) { return true; }
    const char *rv = expr_root_var(e);
    if (rv != NULL) {
        const VarBind *vb = env_find((Env *)env, rv);
        const VarBind *ob = env_find((Env *)env, mroot);
        return vb != NULL && vb->is_ptr_view && var_borrows_owner(env, ob, vb);
    }
    return false;
}

static bool expr_conflicts_mut(Checker *ck, const Env *env, const Expr *e, const char *mpath,
                               const char *mroot, uint32_t depth);

static bool expr_list_conflicts_mut(Checker *ck, const Env *env, const Expr *e,
                                    const char *mpath, const char *mroot, uint32_t depth) {
    if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            if (expr_conflicts_mut(ck, env, e->u.slit.inits[i].value, mpath, mroot, depth)) {
                return true;
            }
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            if (expr_conflicts_mut(ck, env, e->u.elit.args[i], mpath, mroot, depth)) {
                return true;
            }
        }
    } else if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            if (expr_conflicts_mut(ck, env, e->u.call.args[i].expr, mpath, mroot, depth)) {
                return true;
            }
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            if (expr_conflicts_mut(ck, env, e->u.array_lit.elems[i], mpath, mroot, depth)) {
                return true;
            }
        }
    }
    return false;
}

static bool expr_conflicts_mut(Checker *ck, const Env *env, const Expr *e, const char *mpath,
                               const char *mroot, uint32_t depth) {
    if (e == NULL) { return false; }
    if (depth >= RAIN_AST_DEPTH_MAX) { return true; }
    if (e->kind == EX_CLOSURE || (e->kind == EX_CALL && e->u.call.is_closure_call)) {
        const VarBind *ob = env_find((Env *)env, mroot);
        ClosureLoans loans = closure_expr_loans(ck, env, e);
        if (ob && closure_has_loan(&loans, (uint32_t)(ob - env->items), false)) { return true; }
    }
    if ((e->kind == EX_VAR || e->kind == EX_FIELD) && expr_root_var(e) != NULL) {
        return lvalue_conflicts_mut(env, e, mpath, mroot);
    }
    if (e->kind == EX_FIELD) {
        return expr_conflicts_mut(ck, env, e->u.field.base, mpath, mroot, depth + 1u);
    }
    if (e->kind == EX_INDEX) {
        return expr_conflicts_mut(ck, env, e->u.index_expr.base, mpath, mroot, depth + 1u) ||
               expr_conflicts_mut(ck, env, e->u.index_expr.index, mpath, mroot, depth + 1u);
    }
    if (e->kind == EX_SUBSLICE) {
        return expr_conflicts_mut(ck, env, e->u.subslice.base, mpath, mroot, depth + 1u) ||
               expr_conflicts_mut(ck, env, e->u.subslice.start, mpath, mroot, depth + 1u) ||
               expr_conflicts_mut(ck, env, e->u.subslice.end, mpath, mroot, depth + 1u);
    }
    if (e->kind == EX_UNARY) {
        return expr_conflicts_mut(ck, env, e->u.unary.operand, mpath, mroot, depth + 1u);
    }
    if (e->kind == EX_BINARY) {
        return expr_conflicts_mut(ck, env, e->u.binary.lhs, mpath, mroot, depth + 1u) ||
               expr_conflicts_mut(ck, env, e->u.binary.rhs, mpath, mroot, depth + 1u);
    }
    if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        return expr_conflicts_mut(ck, env, e->u.wrap.inner, mpath, mroot, depth + 1u);
    }
    if (e->kind == EX_STRUCT_LIT || e->kind == EX_ENUM_LIT ||
        e->kind == EX_CALL || e->kind == EX_ARRAY_LIT) {
        return expr_list_conflicts_mut(ck, env, e, mpath, mroot, depth + 1u);
    }
    if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            for (uint32_t c = 0u; c < e->u.when_ex.arms[a].cown_count; c++) {
                if (paths_overlap(mpath, e->u.when_ex.arms[a].cowns[c])) { return true; }
            }
        }
    }
    if (e->kind == EX_ARRAY_REPEAT) {
        return expr_conflicts_mut(ck, env, e->u.array_repeat.value, mpath, mroot, depth + 1u) ||
               expr_conflicts_mut(ck, env, e->u.array_repeat.count_expr, mpath, mroot, depth + 1u);
    }
    return false;
}

static bool arg_is_free_val_take(const Program *prog, const FnDef *callee_fn,
                                 const Expr *e, uint32_t j) {
    const char *callee = e->u.call.callee;
    ParamMode pm = (callee_fn != NULL && j < callee_fn->param_count)
                       ? callee_fn->params[j].mode
                       : builtin_param_mode(callee, j);
    if (callee_fn != NULL) {
        if (pm != MODE_TAKE || j >= callee_fn->param_count) { return false; }
        const TypeRef *pt = callee_fn->params[j].type_ref;
        return type_is_free(prog, pt, 0u) && !type_has_ptr_view(prog, pt, 0u);
    }
    if (pm == MODE_INOUT) { return false; }
    const CallArg *ca = &e->u.call.args[j];
    if (ca->has_explicit_mode && ca->mode == MODE_INOUT) { return false; }
    const TypeRef *at = ca->expr != NULL ? ca->expr->resolved_type : NULL;
    return at != NULL && type_is_free(prog, at, 0u) && !type_has_ptr_view(prog, at, 0u);
}

static void report_cross_conflict(Checker *ck, const Env *env, const Expr *e,
                                  const MutPathSet *ms, uint32_t i, bool is_nested,
                                  const FnDef *callee_fn, uint32_t reported_mask[]) {
    if (ms->overflow) {
        diag_add(ck->dl, "R003", e->line, e->col, "too many nested mutable argument paths",
                 "evaluate nested calls in separate statements");
        return;
    }
    for (uint32_t j = 0u; j < e->u.call.arg_count; j++) {
        if (i == j) { continue; }
        if (!is_nested && arg_is_free_val_take(ck->prog, callee_fn, e, j)) {
            continue;
        }
        uint32_t lo = i < j ? i : j;
        uint32_t hi = i < j ? j : i;
        if (hi < 32u && (reported_mask[lo] & (1u << hi)) != 0u) { continue; }
        for (uint32_t k = 0u; k < ms->count; k++) {
            if (expr_conflicts_mut(ck, env, e->u.call.args[j].expr, ms->paths[k],
                                   ms->roots[k], 0u)) {
                if (hi < 32u) { reported_mask[lo] |= (1u << hi); }
                diag_add(ck->dl, "R107", e->u.call.args[j].line, 1u,
                         "aliasing conflict: argument mutates or consumes variable used in "
                         "another argument",
                         "separate mutation, move, and borrow into distinct statements");
                break;
            }
        }
    }
}

void check_call_args_cross_conflict(Checker *ck, const Env *env, const Expr *e,
                                    const FnDef *callee_fn) {
    assert(ck != NULL);
    assert(env != NULL);
    assert(e != NULL);
    uint32_t n = e->u.call.arg_count;
    if (n < 2u) { return; }
    uint32_t reported_mask[RAIN_ARG_COUNT_MAX];
    memset(reported_mask, 0, sizeof(reported_mask));
    for (uint32_t i = 0u; i < n; i++) {
        const CallArg *ca = &e->u.call.args[i];
        MutPathSet top_ms;
        top_ms.count = 0u;
        top_ms.overflow = false;
        ParamMode pm = (callee_fn != NULL && i < callee_fn->param_count)
                           ? callee_fn->params[i].mode
                           : builtin_param_mode(e->u.call.callee, i);
        const TypeRef *pt = (callee_fn != NULL && i < callee_fn->param_count)
                                ? callee_fn->params[i].type_ref : NULL;
        if (arg_is_mut_or_move(ck->prog, env, pm, pt, ca->expr)) {
            const char *rv = expr_root_var(ca->expr);
            char ap[128] = "";
            if (rv != NULL) {
                if (!expr_access_path(ca->expr, ap)) { snprintf(ap, sizeof(ap), "%s", rv); }
                mutset_add(&top_ms, ap, rv);
            }
        }
        if (top_ms.count > 0u) {
            report_cross_conflict(ck, env, e, &top_ms, i, false, callee_fn, reported_mask);
        }
        MutPathSet nest_ms;
        nest_ms.count = 0u;
        nest_ms.overflow = false;
        collect_expr_muts(ck, env, ca->expr, &nest_ms, 0u);
        if (nest_ms.count > 0u || nest_ms.overflow) {
            report_cross_conflict(ck, env, e, &nest_ms, i, true, callee_fn, reported_mask);
        }
    }
}

static void check_call_alias(Checker *ck, ParamMode mode, const char *path, uint32_t line,
                             char reads[][128], uint32_t *rcnt,
                             char writes[][128], uint32_t *wcnt) {
    if (path == NULL || path[0] == '\0') { return; }
    if (mode == MODE_INOUT) {
        if (path_overlaps_list(writes, *wcnt, path)) {
            diag_add(ck->dl, "R107", line, 1u, "aliasing conflict: overlapping inout arguments",
                     "pass distinct variables or disjoint struct fields to inout parameters");
        }
        if (path_overlaps_list(reads, *rcnt, path)) {
            diag_add(ck->dl, "R107", line, 1u, "aliasing conflict: inout and read on same path",
                     "do not alias inout with read on overlapping paths in one call");
        }
        if (*wcnt < RAIN_ARG_COUNT_MAX) {
            snprintf(writes[(*wcnt)++], 128, "%s", path);
        }
    } else if (mode == MODE_READ) {
        if (path_overlaps_list(writes, *wcnt, path)) {
            diag_add(ck->dl, "R107", line, 1u, "aliasing conflict: read and inout on same path",
                     "do not alias read with inout on overlapping paths in one call");
        }
        if (*rcnt < RAIN_ARG_COUNT_MAX) {
            snprintf(reads[(*rcnt)++], 128, "%s", path);
        }
    } else {
        if (path_overlaps_list(writes, *wcnt, path) || path_overlaps_list(reads, *rcnt, path)) {
            diag_add(ck->dl, "R107", line, 1u, "cannot borrow and take same path in one call",
                     "separate borrow and move into distinct statements");
        }
        if (*wcnt < RAIN_ARG_COUNT_MAX) {
            snprintf(writes[(*wcnt)++], 128, "%s", path);
        }
    }
}

static bool bind_user_call_region(Checker *ck, const FnDef *fn, const ParamDef *pd,
                                  const CallArg *arg, const TypeRef *at, Env *env,
                                  RegionMap *rmap) {
    char prev[RAIN_IDENT_LEN_MAX];
    if (pd->mode_region[0] != '\0') {
        if (arg->expr->kind != EX_VAR) {
            diag_add(ck->dl, "R101", arg->line, 1u, "region-bound argument must be a variable",
                     "bind value to a local variable first");
            return false;
        }
        VarBind *vb = env_find(env, arg->expr->u.var_name);
        if (vb != NULL) {
            char actual[RAIN_IDENT_LEN_MAX];
            owner_region_for_var(vb, actual);
            if (!region_map_bind(rmap, pd->mode_region, actual, prev)) {
                diag_add(ck->dl, "R108", arg->line, 1u, "region unification conflict on owner",
                         "pass arguments belonging to the same region");
                return false;
            }
        }
    }
    if (fn->region_param_count > 0u) {
        bool inv = (pd->mode == MODE_INOUT);
        if (!unify_type_regions(ck, pd->type_ref, at, rmap, arg->line, false, inv)) {
            return false;
        }
    }
    return true;
}

static bool extract_cown_id_var(const Expr *e, char out[RAIN_IDENT_LEN_MAX]) {
    if (e == NULL || e->kind != EX_CALL || e->u.call.callee_mod[0] != '\0' ||
        strcmp(e->u.call.callee, "cown_id") != 0 || e->u.call.arg_count != 1u ||
        e->u.call.args[0].expr->kind != EX_VAR) {
        return false;
    }
    strncpy(out, e->u.call.args[0].expr->u.var_name, RAIN_IDENT_LEN_MAX - 1u);
    out[RAIN_IDENT_LEN_MAX - 1u] = '\0';
    return true;
}

static void env_add_cown_neq(Env *env, const char *a, const char *b) {
    if (strcmp(a, b) == 0 || env->cown_neq_count >= 32u) { return; }
    for (uint32_t i = 0u; i < env->cown_neq_count; i++) {
        bool same = (strcmp(env->cown_neq_a[i], a) == 0 && strcmp(env->cown_neq_b[i], b) == 0) ||
                    (strcmp(env->cown_neq_a[i], b) == 0 && strcmp(env->cown_neq_b[i], a) == 0);
        if (same) { return; }
    }
    uint32_t idx = env->cown_neq_count++;
    strncpy(env->cown_neq_a[idx], a, RAIN_IDENT_LEN_MAX - 1u);
    strncpy(env->cown_neq_b[idx], b, RAIN_IDENT_LEN_MAX - 1u);
}

static void apply_cown_neq_cond(Env *env, const Expr *cond, bool truth) {
    if (cond == NULL) { return; }
    if (cond->kind == EX_UNARY && cond->u.unary.op == TK_NOT) {
        apply_cown_neq_cond(env, cond->u.unary.operand, !truth);
        return;
    }
    if (cond->kind != EX_BINARY) { return; }
    TokKind op = cond->u.binary.op;
    if (op == TK_AND && truth) {
        apply_cown_neq_cond(env, cond->u.binary.lhs, true);
        apply_cown_neq_cond(env, cond->u.binary.rhs, true);
        return;
    }
    if (op == TK_OR && !truth) {
        apply_cown_neq_cond(env, cond->u.binary.lhs, false);
        apply_cown_neq_cond(env, cond->u.binary.rhs, false);
        return;
    }
    if ((op == TK_BANGEQ && truth) || (op == TK_EQEQ && !truth)) {
        char la[RAIN_IDENT_LEN_MAX];
        char rb[RAIN_IDENT_LEN_MAX];
        if (extract_cown_id_var(cond->u.binary.lhs, la) &&
            extract_cown_id_var(cond->u.binary.rhs, rb)) {
            env_add_cown_neq(env, la, rb);
        }
    }
}

static void copy_cown_neqs(Env *dst, const Env *src) {
    dst->cown_neq_count = src->cown_neq_count;
    for (uint32_t i = 0u; i < src->cown_neq_count; i++) {
        memcpy(dst->cown_neq_a[i], src->cown_neq_a[i], RAIN_IDENT_LEN_MAX);
        memcpy(dst->cown_neq_b[i], src->cown_neq_b[i], RAIN_IDENT_LEN_MAX);
    }
}

void intersect_cown_neqs(Env *dst, const Env *other) {
    assert(dst != NULL);
    assert(other != NULL);
    uint32_t out = 0u;
    for (uint32_t i = 0u; i < dst->cown_neq_count; i++) {
        bool keep = false;
        for (uint32_t j = 0u; j < other->cown_neq_count; j++) {
            bool m1 = strcmp(dst->cown_neq_a[i], other->cown_neq_a[j]) == 0 &&
                      strcmp(dst->cown_neq_b[i], other->cown_neq_b[j]) == 0;
            bool m2 = strcmp(dst->cown_neq_a[i], other->cown_neq_b[j]) == 0 &&
                      strcmp(dst->cown_neq_b[i], other->cown_neq_a[j]) == 0;
            if (m1 || m2) { keep = true; break; }
        }
        if (keep) {
            if (out != i) {
                memcpy(dst->cown_neq_a[out], dst->cown_neq_a[i], RAIN_IDENT_LEN_MAX);
                memcpy(dst->cown_neq_b[out], dst->cown_neq_b[i], RAIN_IDENT_LEN_MAX);
            }
            out += 1u;
        }
    }
    dst->cown_neq_count = out;
}

static void drop_mut_cown_neqs(Env *env) {
    uint32_t out = 0u;
    for (uint32_t i = 0u; i < env->cown_neq_count; i++) {
        const VarBind *va = env_find(env, env->cown_neq_a[i]);
        const VarBind *vb = env_find(env, env->cown_neq_b[i]);
        bool mut = (va != NULL && va->is_mut) || (vb != NULL && vb->is_mut);
        if (!mut) {
            if (out != i) {
                memcpy(env->cown_neq_a[out], env->cown_neq_a[i], RAIN_IDENT_LEN_MAX);
                memcpy(env->cown_neq_b[out], env->cown_neq_b[i], RAIN_IDENT_LEN_MAX);
            }
            out += 1u;
        }
    }
    env->cown_neq_count = out;
}

static void check_scoped_cown_escape(Checker *ck, const FnDef *fn, const TypeRef *at,
                                     uint32_t line) {
    if (strcmp(at->name, "Cown") != 0 || at->arg1 == NULL) { return; }
    bool escapes = type_has_cown(ck->prog, fn->ret_type, 0u);
    for (uint32_t i = 0u; !escapes && i < fn->param_count; i++) {
        const ParamDef *op = &fn->params[i];
        if (op->mode == MODE_INOUT && type_has_cown(ck->prog, op->type_ref, 0u)) {
            escapes = true;
        }
        if (strcmp(op->type_ref->name, "Cown") == 0 && op->type_ref->arg0 != NULL &&
            type_has_cown(ck->prog, op->type_ref->arg0, 0u)) {
            escapes = true;
        }
    }
    if (escapes) {
        diag_add(ck->dl, "R101", line, 1u,
                 "region escape: scoped cown may escape through return or inout parameter",
                 "keep scoped cown handles inside their 'with cown' block");
    }
}

static void check_inout_field_writable(Checker *ck, const Expr *arg_expr, uint32_t line) {
    for (const Expr *cur = arg_expr; cur != NULL; ) {
        if (cur->kind == EX_INDEX) {
            const TypeRef *ibt = cur->u.index_expr.base->resolved_type;
            if (ibt != NULL && strcmp(ibt->name, "List") != 0 &&
                strcmp(ibt->name, "Arena") != 0 && !is_array_type(ibt)) {
                diag_add(ck->dl, "R302", line, 1u,
                         "cannot mutate element of this indexed container via inout",
                         "pass inout only on mutable [T; N], List(T), or Arena(T) elements");
                return;
            }
            cur = cur->u.index_expr.base;
        } else if (cur->kind == EX_FIELD) {
            cur = cur->u.field.base;
        } else {
            break;
        }
    }
    if (arg_expr->kind != EX_FIELD) { return; }
    const TypeRef *bty = arg_expr->u.field.base->resolved_type;
    if (bty != NULL && strcmp(bty->name, "WireView") == 0) {
        diag_add(ck->dl, "R302", line, 1u,
                 "cannot pass WireView field as inout",
                 "read field into a local var, mutate it, and encode back");
    }
}

static void check_user_call_arg(Checker *ck, const FnDef *fn, const ParamDef *pd, CallArg *arg,
                                Env *env, TypeRef *ret_ty, uint32_t effs, RegionMap *rmap,
                                char reads[][128], uint32_t *rcnt,
                                char writes[][128], uint32_t *wcnt) {
    if (arg->has_explicit_mode && arg->mode != pd->mode) {
        emit_mode_mismatch_diag(ck, arg, pd->mode, "argument mode mismatches parameter mode",
                                "use matching read/inout/take mode");
    }
    bool is_place_lval = is_mut_place_expr(arg->expr, 0u) &&
                         expr_root_var(arg->expr) != NULL;
    if (pd->mode == MODE_INOUT && !is_place_lval) {
        diag_add(ck->dl, "R302", arg->line, 1u,
                 "inout argument must be a mutable variable, field, or element path",
                 "bind value to a 'var' before passing inout");
    }
    if (pd->mode == MODE_INOUT && (arg->expr->kind == EX_FIELD || arg->expr->kind == EX_INDEX)) {
        VarBind *rb = env_find(env, expr_root_var(arg->expr));
        if (rb != NULL && !rb->is_mut && !(rb->is_param && rb->param_mode == MODE_INOUT)) {
            diag_add(ck->dl, "R302", arg->line, 1u,
                     "cannot pass field of immutable binding as inout",
                     "declare struct binding with 'var' or 'inout'");
        }
        if (rb != NULL && ck->isolate_depth > 0u && rb->scope_depth < ck->isolate_min_scope) {
            diag_add(ck->dl, "R608", arg->line, 1u,
                     "cannot pass field of outer variable as 'inout' inside 'isolate'",
                     "mutate only local variables inside isolate");
        }
        if (rb != NULL && rb->is_when_cown) { ck->when_mutated = true; }
        if (rb != NULL) { check_owner_lock(ck, env, rb->name, false, false, arg->line, 1u); }
    }
    char apath[128] = "";
    bool free_copy = (pd->mode == MODE_TAKE && type_is_free(ck->prog, pd->type_ref, 0u));
    if (!free_copy) {
        (void)expr_access_path(arg->expr, apath);
        check_call_alias(ck, pd->mode, apath, arg->line, reads, &rcnt[0], writes, &wcnt[0]);
    }
    const FnTypeSig *saved_exp = ck->expected_fn_sig;
    TypeRef *sub_pt = type_subst_region(ck->arena, pd->type_ref, rmap, 0u);
    ck->expected_fn_sig = (sub_pt != NULL) ? sub_pt->fn_sig : NULL;
    TypeRef *at = check_expr_expect(ck, arg->expr, env, ret_ty, effs, pd->mode, sub_pt);
    ck->expected_fn_sig = saved_exp;
    if (pd->mode == MODE_INOUT) {
        const char *rv = expr_root_var(arg->expr);
        if (rv != NULL) { clear_var_cown_neqs(env, rv); }
        check_inout_field_writable(ck, arg->expr, arg->line);
    }
    if (pd->mode == MODE_TAKE && type_is_linear(ck->prog, at, 0u)) {
        ck->pending_linear_temps += 1u;
    }
    check_scoped_cown_escape(ck, fn, at, arg->line);
    if (!bind_user_call_region(ck, fn, pd, arg, at, env, rmap)) { return; }
    TypeRef *expected = type_subst_region(ck->arena, pd->type_ref, rmap, 0u);
    uint32_t p_idx = (uint32_t)(pd - fn->params);
    if (p_idx < 64u && (fn->param_escape_mask & (UINT64_C(1) << p_idx)) != 0u) {
        uint32_t ec = (arg->expr->col > 0u) ? arg->expr->col : 1u;
        check_storable_fn_expr(ck, env, arg->expr, expected, "escaping fn parameter",
                               arg->line, ec);
    }
    bool ok_arg = (pd->mode == MODE_INOUT) ? type_eq(at, expected)
                                           : type_assignable(at, expected);
    if (!ok_arg) {
        char ebuf[96], abuf[96], msg[256];
        fmt_type_ref(expected, ebuf, sizeof(ebuf));
        fmt_type_ref(at, abuf, sizeof(abuf));
        snprintf(msg, sizeof(msg), "argument '%s' mismatch: expected %s, got %s",
                 pd->name, ebuf, abuf);
        uint32_t acol = (arg->expr->col > 0u) ? arg->expr->col : 1u;
        diag_add(ck->dl, "R303", arg->line, acol, msg, "pass argument of matching type");
    }
}

static void check_call_effects(Checker *ck, const Expr *e, const FnDef *fn, uint32_t effs) {
    ck_note_closure_eff(ck, fn->effects, fn->uses_cown_sync, fn->uses_scope);
    uint32_t missing = fn->effects & ~effs;
    if (missing == 0u) { return; }
    char names[96] = "";
    size_t used = 0u;
    for (const RainEffect *effect = RAIN_EFFECTS; effect->name != NULL; effect++) {
        if ((missing & effect->bit) == 0u) { continue; }
        int n = snprintf(names + used, sizeof(names) - used, "%s%s",
                         used ? ", " : "", effect->name);
        if (n < 0 || (size_t)n >= sizeof(names) - used) { break; }
        used += (size_t)n;
    }
    char msg[180];
    snprintf(msg, sizeof(msg), "call '%s' requires unhandled effects %s", fn->name, names);
    const char *hint = missing == EFF_FFI ? "add 'with Ffi' or use 'handle Ffi with AuditedFfi'" :
                       missing == EFF_PANIC ? "add 'with Panic' or use 'isolate { ... }'" :
                       "add the required effects to 'with' or provide lexical handlers";
    diag_add(ck->dl, "R501", e->line, e->col, msg, hint);
}

static void diag_arg_count(Checker *ck, const Expr *e, const FnDef *fn) {
    assert(ck != NULL);
    assert(fn != NULL);
    char msg[200];
    char hint[200];
    snprintf(msg, sizeof(msg), "argument count mismatch calling '%s': expected %u, got %u",
             fn->name, fn->param_count, e->u.call.arg_count);
    snprintf(hint, sizeof(hint), "pass %u argument(s) to '%s'", fn->param_count, fn->name);
    diag_add(ck->dl, "R309", e->line, e->col, msg, hint);
}

static void check_call_param_sync(Checker *ck, const Expr *e, const FnDef *fn, const Env *env) {
    if (ck->when_depth == 0u || fn->param_sync_mask == 0u) { return; }
    for (uint32_t i = 0u; i < e->u.call.arg_count && i < 64u; i++) {
        if ((fn->param_sync_mask & (UINT64_C(1) << i)) == 0u) { continue; }
        const Expr *arg = e->u.call.args[i].expr;
        if (arg->kind == EX_CLOSURE) { continue; }
        bool bad = true;
        if (arg->kind == EX_FN_REF) {
            const FnDef *ref = find_fn_def(ck->prog, arg->u.fn_ref.mod_name,
                                           arg->u.fn_ref.fn_name);
            bad = (ref == NULL || ref->uses_cown_sync || ref->param_sync_mask != 0u);
        } else if (arg->kind == EX_VAR && !arg->is_const_ref) {
            const VarBind *vb = env_find((Env *)env, arg->u.var_name);
            bad = (vb == NULL || !type_is_fn(vb->type_ref) || vb->fn_may_capture ||
                   fn_sig_is_unsync(vb->type_ref->fn_sig) || vb->fn_hidden_sync);
        }
        if (bad) {
            char msg[180];
            snprintf(msg, sizeof(msg),
                     "cannot pass opaque or blocking callback to '%s' inside when", fn->name);
            diag_add(ck->dl, "R606", e->line, e->col, msg,
                     "pass a non-blocking function/closure or move the call outside when");
            return;
        }
    }
}

TypeRef *check_user_call(Checker *ck, Expr *e, const FnDef *fn, Env *env, TypeRef *ret_ty,
                         uint32_t effs, const VarBind *callee) {
    if (ck->when_depth > 0u && fn->uses_cown_sync) {
        char msg[180];
        snprintf(msg, sizeof(msg),
                 "cannot call '%s' inside when (uses cown sync or blocking I/O)", fn->name);
        diag_add(ck->dl, "R606", e->line, e->col, msg,
                 "acquire all cowns in one outer when(...) and perform I/O outside when");
    }
    if (ck->isolate_depth > 0u && fn->uses_scope) {
        char msg[180];
        snprintf(msg, sizeof(msg),
                 "cannot call '%s' inside isolate (launches scope/spawn tasks)", fn->name);
        diag_add(ck->dl, "R608", e->line, e->col, msg,
                 "keep parallel scope/spawn tasks outside isolate blocks");
    }
    if ((fn->effects & EFF_PANIC) != 0u) {
        check_unmanaged_linear_for_panic(ck, env, e->line);
    }
    check_call_effects(ck, e, fn, effs);
    if (e->u.call.arg_count != fn->param_count) {
        diag_arg_count(ck, e, fn);
        return fn->ret_type;
    }
    char reads[RAIN_ARG_COUNT_MAX][128];
    char writes[RAIN_ARG_COUNT_MAX][128];
    uint32_t rcnt = 0u;
    uint32_t wcnt = 0u;
    RegionMap rmap;
    rmap.count = 0u;
    uint32_t saved_pend = ck->pending_linear_temps;
    for (uint32_t i = 0u; i < fn->param_count; i++) {
        check_user_call_arg(ck, fn, &fn->params[i], &e->u.call.args[i], env, ret_ty, effs,
                            &rmap, reads, &rcnt, writes, &wcnt);
    }
    ck->pending_linear_temps = saved_pend;
    check_call_args_cross_conflict(ck, env, e, fn);
    check_call_closure_loans(ck, env, e, fn, callee);
    check_call_param_sync(ck, e, fn, env);
    return type_subst_region(ck->arena, fn->ret_type, &rmap, 0u);
}

static TypeRef *check_expr_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    TypeRef *builtin_ret = NULL;
    if (check_builtin_call(ck, e, env, ret_ty, effs, &builtin_ret)) {
        e->u.call.is_builtin = true;
        return builtin_ret;
    }
    if (e->u.call.callee_mod[0] == '\0') {
        VarBind *vb = env_find(env, e->u.call.callee);
        if (vb != NULL && type_is_fn(vb->type_ref)) {
            return check_closure_call(ck, e, vb, env, ret_ty, effs);
        }
    }
    if (e->u.call.callee_mod[0] != '\0' &&
        !checker_can_access_mod(ck, e->u.call.callee_mod)) {
        char msg[180];
        snprintf(msg, sizeof(msg), "module '%s' is not imported", e->u.call.callee_mod);
        diag_add(ck->dl, "R401", e->line, e->col, msg, "add 'import ModuleName' at top of file");
        return &TY_UNIT;
    }
    const FnDef *fn = find_fn_def(ck->prog, e->u.call.callee_mod, e->u.call.callee);
    if (fn == NULL) {
        char msg[180];
        if (e->u.call.callee_mod[0] != '\0') {
            char hint[180];
            if (builtin_spec_find(e->u.call.callee) != NULL) {
                uint32_t span = (uint32_t)(strlen(e->u.call.callee_mod) + 1u +
                                           strlen(e->u.call.callee));
                char title[96];
                snprintf(msg, sizeof(msg), "builtin '%s' cannot be qualified as '%s.%s'",
                         e->u.call.callee, e->u.call.callee_mod, e->u.call.callee);
                snprintf(hint, sizeof(hint), "call builtins unqualified: write '%s'",
                         e->u.call.callee);
                snprintf(title, sizeof(title), "Use unqualified '%s'", e->u.call.callee);
                diag_add_span(ck->dl, "R307", e->line, e->col, e->line, e->col + span, msg, hint);
                diag_attach_edit(ck->dl, title, e->line, e->col, e->line, e->col + span,
                                 e->u.call.callee);
                return &TY_UNIT;
            }
            snprintf(msg, sizeof(msg), "unknown or private function '%s.%s'",
                     e->u.call.callee_mod, e->u.call.callee);
            snprintf(hint, sizeof(hint),
                     "check exported 'pub fn' declarations in module '%s'",
                     e->u.call.callee_mod);
            diag_add(ck->dl, "R402", e->line, e->col, msg, hint);
        } else if (strcmp(e->u.call.callee, "cown_new") == 0) {
            diag_add(ck->dl, "R308", e->line, e->col,
                     "cown_new was removed in Rain v0.8",
                     "use scoped 'with cown name = init { ... }' instead");
        } else {
            snprintf(msg, sizeof(msg), "unknown function '%s'", e->u.call.callee);
            diag_add(ck->dl, "R308", e->line, e->col, msg, "declare fn or extern fn first");
        }
        return &TY_UNIT;
    }
    return check_user_call(ck, e, fn, env, ret_ty, effs, NULL);
}

static bool array_inline_bytes_ok(const Program *prog, const TypeRef *ty, uint32_t depth,
                                  uint64_t *out_bytes);

static TypeRef *check_int_lit_expr(Checker *ck, const Expr *e, const TypeRef *want_ty) {
    TypeRef *ty = (want_ty != NULL && is_int_scalar_type(want_ty))
                      ? type_make(ck->arena, want_ty->name, NULL, NULL) : &TY_INT;
    rain_i128 lo = 0;
    rain_i128 hi = 0;
    (void)type_int_bounds128(ty, &lo, &hi);
    rain_i128 val = (rain_i128)e->u.int_value;
    if (val < lo || val > hi) {
        char vbuf[64], msg[180];
        i128_to_str(val, vbuf, sizeof(vbuf));
        snprintf(msg, sizeof(msg), "integer literal %s out of range for type '%s'",
                 vbuf, ty->name);
        diag_add(ck->dl, "R303", e->line, e->col, msg,
                 "use an in-range literal or annotate with a wider type (e.g. u64)");
    }
    return ty;
}

static TypeRef *check_expr_unary(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                 uint32_t effs, const TypeRef *want_ty) {
    if (e->u.unary.op == TK_NOT) {
        TypeRef *op_ty = check_expr(ck, e->u.unary.operand, env, ret_ty, effs, MODE_READ);
        if (!type_eq(op_ty, &TY_BOOL)) {
            diag_add(ck->dl, "R303", e->line, e->col, "'not' requires Bool",
                     "pass a Bool expression");
        }
        return &TY_BOOL;
    }
    if (e->u.unary.op == TK_MINUS && e->u.unary.operand->kind == EX_INT) {
        TypeRef *ty = (want_ty != NULL && is_int_scalar_type(want_ty))
                          ? type_make(ck->arena, want_ty->name, NULL, NULL) : &TY_INT;
        e->u.unary.operand->resolved_type = ty;
        if (is_unsigned_int_type(ty)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "unary '-' is not allowed on unsigned integer types",
                     "use '-%' wrapping subtraction or a signed integer type");
            return ty;
        }
        rain_i128 lo = 0, hi = 0;
        (void)type_int_bounds128(ty, &lo, &hi);
        rain_i128 val = -(rain_i128)e->u.unary.operand->u.int_value;
        if (val < lo || val > hi) {
            char vbuf[64], msg[180];
            i128_to_str(val, vbuf, sizeof(vbuf));
            snprintf(msg, sizeof(msg), "integer literal %s out of range for type '%s'",
                     vbuf, ty->name);
            diag_add(ck->dl, "R303", e->line, e->col, msg, "use an in-range signed literal");
        } else {
            e->u.unary.neg_proved_safe = true;
        }
        return ty;
    }
    const TypeRef *sub_want = (want_ty != NULL && is_numeric_scalar_type(want_ty)) ? want_ty : NULL;
    TypeRef *op_ty = check_expr_expect(ck, e->u.unary.operand, env, ret_ty, effs,
                                       MODE_READ, sub_want);
    if (e->u.unary.op == TK_MINUS && is_float_scalar_type(op_ty)) {
        return op_ty;
    }
    if (e->u.unary.op == TK_MINUS && is_unsigned_int_type(op_ty)) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "unary '-' is not allowed on unsigned integer types",
                 "use '0 -% x' or convert to a signed integer type first");
        return op_ty;
    }
    if (!is_int_scalar_type(op_ty)) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "unary '-'/'~' requires integer scalar (or '-' on f32/Float64)",
                 "pass an integer or float expression");
        return &TY_INT;
    }
    e->u.unary.has_unmanaged_linear = env_has_unmanaged_linear(ck, env);
    return op_ty;
}

static TypeRef *check_expr_array_lit(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                     uint32_t effs, const TypeRef *want_ty) {
    uint32_t cnt = e->u.array_lit.count;
    if (cnt == 0u || cnt > RAIN_ARRAY_LEN_MAX) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "fixed array length must be between 1 and 65536", "use 1 <= N <= 65536");
        return &TY_UNIT;
    }
    const TypeRef *elem_want = is_array_type(want_ty) ? want_ty->arg0 : NULL;
    TypeRef *first_ty = NULL;
    uint32_t saved_pend = ck->pending_linear_temps;
    for (uint32_t i = 0u; i < cnt; i++) {
        const TypeRef *ew = elem_want != NULL ? elem_want : first_ty;
        TypeRef *et = check_expr_expect(ck, e->u.array_lit.elems[i], env, ret_ty, effs,
                                        MODE_TAKE, ew);
        if (type_is_linear(ck->prog, et, 0u)) { ck->pending_linear_temps += 1u; }
        if (i == 0u) {
            first_ty = (elem_want != NULL && type_assignable(et, elem_want))
                           ? (TypeRef *)elem_want : et;
        } else if (!type_assignable(et, first_ty)) {
            diag_add(ck->dl, "R303", e->u.array_lit.elems[i]->line, e->u.array_lit.elems[i]->col,
                     "array literal element type mismatch", "all array elements must match T");
        }
        check_storable_fn_expr(ck, env, e->u.array_lit.elems[i], first_ty, "array literal",
                               e->u.array_lit.elems[i]->line, e->u.array_lit.elems[i]->col);
    }
    ck->pending_linear_temps = saved_pend;
    if (type_forbidden_in_container(ck->prog, first_ty)) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "fixed array element type cannot be linear, closure, or region-borrowed",
                 "store Free or Owned types without region borrows in [T; N]");
    }
    TypeRef *arr_ty = type_make_array(ck->arena, first_ty, cnt, true, NULL);
    uint64_t bytes = 0u;
    if (!array_inline_bytes_ok(ck->prog, arr_ty, 0u, &bytes)) {
        diag_add(ck->dl, "R311", e->line, e->col,
                 "fixed array exceeds 1 MiB inline byte limit", "keep [T; N] <= 1 MiB");
    }
    return arr_ty;
}

static TypeRef *check_expr_array_repeat(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                                        uint32_t effs, const TypeRef *want_ty) {
    (void)check_expr(ck, e->u.array_repeat.count_expr, env, ret_ty, effs, MODE_READ);
    rain_i128 cnt128 = 0;
    uint32_t cnt = 1u;
    if (!eval_const_i128(ck->prog, e->u.array_repeat.count_expr, &cnt128)) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "array repeat count must be a compile-time integer constant",
                 "use an integer literal or integer const for N in [val; N]");
    } else if (cnt128 < 1 || cnt128 > (rain_i128)RAIN_ARRAY_LEN_MAX) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "fixed array length must be between 1 and 65536", "use 1 <= N <= 65536");
    } else {
        cnt = (uint32_t)cnt128;
    }
    e->u.array_repeat.resolved_count = cnt;
    const TypeRef *elem_want = is_array_type(want_ty) ? want_ty->arg0 : NULL;
    TypeRef *vt = check_expr_expect(ck, e->u.array_repeat.value, env, ret_ty, effs,
                                    MODE_TAKE, elem_want);
    if (elem_want != NULL && type_assignable(vt, elem_want)) { vt = (TypeRef *)elem_want; }
    check_storable_fn_expr(ck, env, e->u.array_repeat.value, vt, "array repeat literal",
                           e->line, e->col);
    if (type_forbidden_in_container(ck->prog, vt)) {
        diag_add(ck->dl, "R303", e->line, e->col,
                 "fixed array element type cannot be linear, closure, or region-borrowed",
                 "store Free or Owned types without region borrows in [T; N]");
    } else if (cnt > 1u && !type_is_free(ck->prog, vt, 0u)) {
        diag_add(ck->dl, "R202", e->line, e->col,
                 "array repeat [val; N] with N > 1 requires a Free element type",
                 "move-only Owned values cannot be duplicated; use [val; 1] or a loop");
    }
    TypeRef *arr_ty = type_make_array(ck->arena, vt, cnt, true, NULL);
    uint64_t bytes = 0u;
    if (!array_inline_bytes_ok(ck->prog, arr_ty, 0u, &bytes)) {
        diag_add(ck->dl, "R311", e->line, e->col,
                 "fixed array exceeds 1 MiB inline byte limit", "keep [T; N] <= 1 MiB");
    }
    return arr_ty;
}

TypeRef *check_expr_expect(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                           uint32_t effs, ParamMode expect_mode, const TypeRef *want_ty) {
    const TypeRef *saved = ck->expected_val_type;
    const FnTypeSig *saved_fn = ck->expected_fn_sig;
    ck->expected_val_type = want_ty;
    if (want_ty != NULL && want_ty->fn_sig != NULL) {
        ck->expected_fn_sig = want_ty->fn_sig;
    }
    TypeRef *res = check_expr(ck, e, env, ret_ty, effs, expect_mode);
    ck->expected_val_type = saved;
    ck->expected_fn_sig = saved_fn;
    return res;
}

static TypeRef *check_float_lit_expr(Checker *ck, const Expr *e, const TypeRef *want_ty) {
    if (want_ty != NULL && strcmp(want_ty->name, "f32") == 0) {
        if (!isfinite((float)e->u.float_value) && isfinite(e->u.float_value)) {
            diag_add(ck->dl, "R303", e->line, e->col,
                     "float literal overflows f32 range", "use Float64 or smaller literal");
        }
        return &TY_F32;
    }
    return &TY_FLOAT64;
}

static TypeRef *check_type_arg_expr(Checker *ck, Expr *e) {
    const ConstDef *cd = find_const_def(ck->prog, e->u.type_arg_name);
    if (cd != NULL) {
        e->is_const_ref = true;
        return cd->type_ref;
    }
    diag_add(ck->dl, "R301", e->line, e->col, "unexpected type name in expression",
             "use a declared const, enum variant, or struct literal");
    return &TY_UNIT;
}

TypeRef *check_expr(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                    uint32_t effs, ParamMode expect_mode) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(env != NULL);
    const TypeRef *want_ty = ck->expected_val_type;
    ck->expected_val_type = NULL;
    TypeRef *res = &TY_UNIT;
    switch (e->kind) {
        case EX_INT: res = check_int_lit_expr(ck, e, want_ty); break;
        case EX_ARRAY_LIT:
            res = check_expr_array_lit(ck, e, env, ret_ty, effs, want_ty);
            break;
        case EX_ARRAY_REPEAT:
            res = check_expr_array_repeat(ck, e, env, ret_ty, effs, want_ty);
            break;
        case EX_FLOAT: res = check_float_lit_expr(ck, e, want_ty); break;
        case EX_BOOL: res = &TY_BOOL; break;
        case EX_UNIT: res = &TY_UNIT; break;
        case EX_STR: res = &TY_BYTES; break;
        case EX_TYPE_ARG: res = check_type_arg_expr(ck, e); break;
        case EX_VAR: res = check_expr_var(ck, e, env, effs, expect_mode); break;
        case EX_FIELD: res = check_expr_field(ck, e, env, ret_ty, effs, expect_mode); break;
        case EX_INDEX: res = check_expr_index(ck, e, env, ret_ty, effs, expect_mode); break;
        case EX_SUBSLICE: res = check_expr_subslice(ck, e, env, ret_ty, effs); break;
        case EX_UNARY: res = check_expr_unary(ck, e, env, ret_ty, effs, want_ty); break;
        case EX_BINARY: res = check_expr_binary(ck, e, env, ret_ty, effs, want_ty); break;
        case EX_TRY:
        case EX_OK:
        case EX_ERR: res = check_expr_try_wrap(ck, e, env, ret_ty, effs, want_ty); break;
        case EX_STRUCT_LIT: res = check_expr_struct_lit(ck, e, env, ret_ty, effs); break;
        case EX_ENUM_LIT: res = check_expr_enum_lit(ck, e, env, ret_ty, effs); break;
        case EX_CALL: res = check_expr_call(ck, e, env, ret_ty, effs); break;
        case EX_WHEN:
            res = check_when_chain(ck, e->u.when_ex.arms, e->u.when_ex.arm_count,
                                   &e->u.when_ex.has_retry, true, env, ret_ty, effs,
                                   env->count > 0u ? env->items[env->count - 1u].scope_depth : 0u,
                                   e->line, e->col);
            break;
        case EX_ISOLATE:
            if (ck->prog->target_wasm && !ck->in_template_dummy) {
                diag_add(ck->dl, "R502", e->line, e->col,
                         "isolate fault recovery is unsupported on wasm32 targets "
                         "(no native setjmp/longjmp)",
                         "handle errors explicitly with Result or rely on host Wasm trap "
                         "isolation");
            }
            res = check_expr_isolate(ck, e, env, ret_ty, effs,
                                     env->count > 0u ? env->items[env->count - 1u].scope_depth
                                                     : 0u);
            break;
        case EX_IF:
        case EX_MATCH:
            res = check_expr_branch(ck, e, env, ret_ty, effs, want_ty);
            break;
        case EX_CLOSURE: res = check_expr_closure(ck, e, env, effs); break;
        case EX_FN_REF: res = e->resolved_type != NULL ? e->resolved_type : &TY_UNIT; break;
    }
    assert(res != NULL);
    if ((expect_mode == MODE_READ || expect_mode == MODE_INOUT) &&
        expr_root_var(e) == NULL && type_is_linear(ck->prog, res, 0u)) {
        diag_add(ck->dl, "R201", e->line, e->col,
                 "cannot borrow temporary linear value without binding it",
                 "bind linear value to a variable and free or close it explicitly");
    }
    e->resolved_type = res;
    return res;
}

VarBind make_local_bind(Checker *ck, const Env *env, const char *name,
                        TypeRef *ty, bool is_mut, bool is_managed, uint32_t scope_depth) {
    VarBind b;
    memset(&b, 0, sizeof(b));
    strncpy(b.name, name, RAIN_IDENT_LEN_MAX - 1u);
    b.type_ref = ty;
    b.scope_depth = scope_depth;
    b.is_mut = is_mut;
    b.is_linear = type_is_linear(ck->prog, ty, 0u);
    b.is_free = type_is_free(ck->prog, ty, 0u);
    b.is_ptr_view = type_has_ptr_view(ck->prog, ty, 0u);
    b.is_arena_handle = type_has_arena_handle(ck->prog, ty, 0u);
    b.is_managed = is_managed;
    b.loans = resolve_borrow_owners(ck, env, ty);
    return b;
}

static TypeRef *unpack_field_type(Checker *ck, const StructDef *sd, const TypeRef *t,
                                  const char *fname, bool *seen, uint32_t line) {
    for (uint32_t fj = 0u; fj < sd->field_count; fj++) {
        if (strcmp(sd->fields[fj].name, fname) != 0) { continue; }
        if (seen[fj]) {
            diag_add(ck->dl, "R305", line, 1u, "duplicate destructured field",
                     "bind each field at most once");
        }
        seen[fj] = true;
        TypeRef *fty = sd->fields[fj].type_ref;
        if (sd->region_param_count > 0u) {
            RegionMap rmap;
            rmap.count = 0u;
            for (uint32_t k = 0u; k < sd->region_param_count; k++) {
                const TypeRef *ak = type_arg_at(t, k);
                if (ak != NULL) {
                    (void)region_map_bind(&rmap, sd->region_params[k], ak->name, NULL);
                }
            }
            return type_subst_region(ck->arena, fty, &rmap, 0u);
        }
        return fty;
    }
    return NULL;
}

static void check_stmt_unpack(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                              uint32_t effs, uint32_t scope_depth) {
    TypeRef *t = check_expr(ck, st->u.unpack_st.init, env, ret_ty, effs, MODE_TAKE);
    const StructDef *sd = find_struct_def(ck->prog, st->u.unpack_st.struct_name);
    if (sd == NULL) {
        diag_add(ck->dl, "R307", st->line, st->col, "unknown struct in destructuring let",
                 "check struct name");
        return;
    }
    if (sd->kind == SK_EXTERN && sd->field_count == 0u) {
        diag_add(ck->dl, "R502", st->line, st->col,
                 "cannot destructure empty opaque extern struct",
                 "use ExternPtr(Tag) for opaque C handles");
    }
    if (is_foreign_linear(ck, sd)) {
        char msg[200];
        snprintf(msg, sizeof(msg), "cannot destructure foreign linear struct '%s' outside '%s'",
                 sd->name, sd->origin_module);
        diag_add(ck->dl, "R403", st->line, st->col, msg,
                 "consume via defining module's public destructor");
    }
    if (strcmp(t->name, sd->name) != 0) {
        diag_add(ck->dl, "R303", st->line, st->col, "destructuring struct type mismatch",
                 "match pattern struct name to value type");
        return;
    }
    if (st->u.unpack_st.bind_count != sd->field_count) {
        diag_add(ck->dl, "R305", st->line, st->col, "destructuring field count mismatch",
                 "bind or discard every field of the struct");
    }
    bool seen[RAIN_FIELD_COUNT_MAX];
    memset(seen, 0, sizeof(seen));
    for (uint32_t bi = 0u; bi < st->u.unpack_st.bind_count; bi++) {
        FieldBind *fb = &st->u.unpack_st.binds[bi];
        TypeRef *fty = unpack_field_type(ck, sd, t, fb->field_name, seen, fb->line);
        if (fty == NULL) {
            diag_add(ck->dl, "R305", fb->line, 1u, "unknown field in destructuring let",
                     "check struct field names");
            continue;
        }
        fb->field_type = fty;
        if (fb->is_discard) {
            if (type_is_linear(ck->prog, fty, 0u)) {
                diag_add(ck->dl, "R201", fb->line, 1u, "cannot discard linear field with '_'",
                         "bind the linear field and consume it explicitly");
            }
        } else {
            VarBind b = make_local_bind(ck, env, fb->bind_name, fty, false, false,
                                        scope_depth);
            env_push(ck, env, b, fb->line);
        }
    }
}

Env *env_clone(Checker *ck, const Env *src) {
    assert(ck != NULL);
    assert(src != NULL);
    Env *copy = (Env *)arena_alloc(&ck->env_arena, sizeof(Env));
    *copy = *src;
    copy->items = NULL;
    copy->cap = 0u;
    if (src->count > 0u) {
        uint32_t cap = src->count + RAIN_VARIANT_ARG_MAX;
        if (cap < 16u) { cap = 16u; }
        copy->items = (VarBind *)arena_alloc(&ck->env_arena, sizeof(VarBind) * (size_t)cap);
        memcpy(copy->items, src->items, sizeof(VarBind) * (size_t)src->count);
        copy->cap = cap;
        for (uint32_t i = 0u; i < src->count; i++) {
            if (src->items[i].loans.words > 0u) {
                copy->items[i].loans = clone_loans(&ck->env_arena, &src->items[i].loans);
            }
        }
    }
    return copy;
}

bool check_stmt_if(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                   uint32_t effs, uint32_t scope_depth) {
    TypeRef *ct = check_expr(ck, st->u.if_st.cond, env, ret_ty, effs, MODE_READ);
    if (!type_eq(ct, &TY_BOOL)) {
        diag_add(ck->dl, "R304", st->line, st->col, "if condition must be Bool",
                 "use a boolean expression");
    }
    Env *tenv = env_clone(ck, env);
    Env *eenv = env_clone(ck, env);
    apply_cown_neq_cond(tenv, st->u.if_st.cond, true);
    apply_cown_neq_cond(eenv, st->u.if_st.cond, false);
    bool pre_mut = ck->when_mutated;
    bool tret = check_block(ck, st->u.if_st.then_stmts, st->u.if_st.then_count,
                            tenv, ret_ty, effs, scope_depth + 1u);
    bool then_mut = ck->when_mutated;
    if (!tret) {
        check_unconsumed_from(ck, tenv, env->count, st->line, "if block exit");
    }
    ck->when_mutated = pre_mut;
    bool eret = st->u.if_st.else_count > 0u
        ? check_block(ck, st->u.if_st.else_stmts, st->u.if_st.else_count,
                      eenv, ret_ty, effs, scope_depth + 1u)
        : false;
    bool else_mut = ck->when_mutated;
    ck->when_mutated = pre_mut || then_mut || else_mut;
    if (!eret && st->u.if_st.else_count > 0u) {
        check_unconsumed_from(ck, eenv, env->count, st->line, "else block exit");
    }
    for (uint32_t k = 0u; k < env->count; k++) {
        bool rem = tenv->items[k].arena_removed || eenv->items[k].arena_removed;
        bool inf = tenv->items[k].arena_infallible || eenv->items[k].arena_infallible;
        if (!tret && !eret) {
            if (env->items[k].is_linear && tenv->items[k].moved != eenv->items[k].moved) {
                diag_add(ck->dl, "R203", st->line, st->col,
                         "linear value consumed inconsistently across if/else",
                         "consume the linear value in both branches or neither");
            }
            merge_loans(&ck->env_arena, &env->items[k].loans, &tenv->items[k].loans);
            merge_loans(&ck->env_arena, &env->items[k].loans, &eenv->items[k].loans);
            env->items[k].moved = tenv->items[k].moved || eenv->items[k].moved;
        } else if (tret && !eret) {
            env->items[k] = eenv->items[k];
        } else if (eret && !tret) {
            env->items[k] = tenv->items[k];
        }
        merge_arena_monotonic(ck, &env->items[k], rem, inf, st->line, st->col);
    }
    if (!tret && !eret) {
        copy_cown_neqs(env, tenv);
        intersect_cown_neqs(env, eenv);
    } else if (tret && !eret) {
        copy_cown_neqs(env, eenv);
    } else if (eret && !tret) {
        copy_cown_neqs(env, tenv);
    }
    return tret && eret;
}

bool match_builtin_with_closer(Checker *ck, const char *close_mod, const char *close_fn,
                               const TypeRef *t, uint32_t effs, uint32_t *out_missing_eff) {
    *out_missing_eff = 0u;
    if (close_mod[0] != '\0') { return false; }
    const BuiltinSpec *spec = builtin_spec_find(close_fn);
    if (spec == NULL || spec->closer_type == NULL) { return false; }
    if (strcmp(spec->closer_type, t->name) != 0) { return false; }
    ck_note_closure_eff(ck, spec->effect, (spec->flags & BF_BLOCKS_WHEN) != 0u, false);
    if (spec->effect != 0u && (effs & spec->effect) == 0u) { *out_missing_eff = spec->effect; }
    return true;
}

bool is_blocking_io_closer(const char *close_fn) {
    assert(close_fn != NULL);
    const BuiltinSpec *spec = builtin_spec_find(close_fn);
    return spec != NULL && spec->closer_type != NULL && (spec->flags & BF_BLOCKS_WHEN) != 0u;
}

void check_user_closer(Checker *ck, const char *cmod, const char *cfn_name,
                       const TypeRef *res_ty, uint32_t effs, uint32_t line, uint32_t col) {
    assert(ck != NULL);
    const FnDef *cfn = find_fn_def(ck->prog, cmod, cfn_name);
    if (cfn == NULL && cmod[0] == '\0') {
        cfn = find_fn_def(ck->prog, checker_active_module(ck), cfn_name);
    }
    bool valid = cfn != NULL && cfn->param_count == 1u &&
                 cfn->params[0].mode == MODE_TAKE && type_eq(cfn->params[0].type_ref, res_ty);
    if (cfn != NULL) {
        ck_note_closure_eff(ck, cfn->effects, cfn->uses_cown_sync, cfn->uses_scope);
    }
    if (!valid) {
        diag_add(ck->dl, "R204", line, col, "invalid close function for managed resource",
                 "close function must take 1 'take' parameter of the resource type");
    } else if ((cfn->effects & EFF_PANIC) != 0u) {
        diag_add(ck->dl, "R204", line, col, "close function cannot declare 'with Panic'",
                 "make resource closer panic-free so unwinding cannot double-panic");
    } else if ((cfn->effects & ~effs) != 0u) {
        diag_add(ck->dl, "R501", line, col, "close fn requires unhandled effect(s)",
                 "add required effect(s) to caller or wrap in 'handle'");
    } else if (ck->when_depth > 0u && cfn->uses_cown_sync) {
        diag_add(ck->dl, "R606", line, col,
                 "cannot use close fn with cown sync or blocking I/O inside 'when'",
                 "move resource management outside 'when'");
    } else if (ck->isolate_depth > 0u && cfn->uses_scope) {
        diag_add(ck->dl, "R608", line, col,
                 "cannot use close fn launching scope/spawn inside 'isolate'",
                 "move concurrency outside 'isolate'");
    }
}

static bool check_stmt_with(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                            uint32_t effs, uint32_t scope_depth) {
    TypeRef *t = check_expr(ck, st->u.with_st.init, env, ret_ty, effs, MODE_TAKE);
    char frozen_reg[RAIN_IDENT_LEN_MAX] = "";
    if (strcmp(t->name, "FrozenArena") == 0 && t->arg1 != NULL) {
        strncpy(frozen_reg, t->arg1->name, RAIN_IDENT_LEN_MAX - 1u);
        t = type_make(ck->arena, "FrozenArena", t->arg0, NULL);
    }
    st->u.with_st.inferred_type = t;
    if (strcmp(st->u.with_st.close_arg, st->u.with_st.name) != 0) {
        diag_add(ck->dl, "R204", st->line, st->col, "close must consume the with-bound variable",
                 "pass the with-bound variable to close");
    }
    uint32_t missing_eff = 0u;
    bool is_builtin_close = match_builtin_with_closer(ck, st->u.with_st.close_mod,
                                                      st->u.with_st.close_fn,
                                                      t, effs, &missing_eff);
    if (is_builtin_close && missing_eff != 0u) {
        diag_add(ck->dl, "R501", st->line, st->col,
                 missing_eff == EFF_FILES ? "close fn requires unhandled 'Files' effect"
                                          : "close fn requires unhandled 'Net' effect",
                 "add required effect or wrap in 'handle ... with ...'");
    } else if (is_builtin_close && ck->when_depth > 0u &&
               is_blocking_io_closer(st->u.with_st.close_fn)) {
        diag_add(ck->dl, "R606", st->line, st->col, "cannot close I/O handle inside 'when'",
                 "manage socket/file handles outside 'when' blocks");
    } else if (!is_builtin_close) {
        check_user_closer(ck, st->u.with_st.close_mod, st->u.with_st.close_fn,
                          t, effs, st->line, st->col);
    }
    Env *ienv = env_clone(ck, env);
    uint32_t res_index = ienv->count;
    VarBind b = make_local_bind(ck, ienv, st->u.with_st.name, t,
                                st->u.with_st.is_mut, true, scope_depth + 1u);
    if (frozen_reg[0] != '\0') {
        strncpy(b.owner_region_param, frozen_reg, RAIN_IDENT_LEN_MAX - 1u);
    }
    env_push(ck, ienv, b, st->line);
    bool bumped = ck->managed_depth < RAIN_TABLE_HARD_MAX;
    if (!bumped) {
        diag_add(ck->dl, "R003", st->line, st->col,
                 "too many nested with/defer/handle scopes", "split function into smaller helpers");
    } else {
        ck->managed_depth += 1u;
    }
    bool bret = check_block(ck, st->u.with_st.body, st->u.with_st.body_count,
                            ienv, ret_ty, effs, scope_depth + 1u);
    if (bumped) { ck->managed_depth -= 1u; }
    if (!bret && res_index + 1u <= ienv->count) {
        check_unconsumed_from(ck, ienv, res_index + 1u, st->line, "with block exit");
    }
    if (res_index < ienv->count && ienv->items[res_index].moved) {
        diag_add(ck->dl, "R205", st->line, st->col,
                 "with-managed resource was already consumed inside block",
                 "let the close clause consume the resource automatically");
    }
    for (uint32_t k = 0u; k < env->count; k++) {
        env->items[k] = ienv->items[k];
    }
    intersect_cown_neqs(env, ienv);
    return bret;
}

static void check_stmt_when(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                            uint32_t effs, uint32_t scope_depth) {
    (void)check_when_chain(ck, st->u.when_st.arms, st->u.when_st.arm_count,
                           &st->u.when_st.has_retry, false, env, ret_ty, effs,
                           scope_depth, st->line, st->col);
}

static void record_child_access(Checker *ck, ParallelScope *frame, const VarBind *bind,
                                uint8_t mode, uint32_t line) {
    if (bind->env_index >= frame->base_env) {
        if (mode != SPAWN_CHILD_COPY) {
            diag_add(ck->dl, "R101", line, 1u, "spawn borrow may outlive its binding",
                     "declare the borrowed value before scope or transfer it with take");
        }
        return;
    }
    uint8_t *prior = &frame->access[bind->env_index];
    uint8_t conflict = mode == SPAWN_CHILD_WRITE ? UINT8_MAX : SPAWN_CHILD_WRITE;
    if (mode == SPAWN_CHILD_READ) { conflict |= SPAWN_PARENT_WRITE; }
    if ((*prior & conflict) != 0u) {
        diag_add(ck->dl, "R604", line, 1u, "spawn capture conflicts with a concurrent access",
                 "use a disjoint binding or share state through Cown");
    }
    *prior |= mode;
}

static void check_spawn_loan(Checker *ck, Env *env, const VarBind *ob, const SpawnCapture *cap) {
    ParallelScope *frame = ck->parallel_scope;
    if (cap->is_take) {
        check_scope_parent_access(ck, ob, MODE_TAKE, cap->line, 1u);
        return;
    }
    if (cap->is_mut && ck->loop_depth > frame->loop_depth) {
        diag_add(ck->dl, "R604", cap->line, 1u, "cannot mutably capture from a loop-nested spawn",
                 "share mutable state through Cown or move a per-iteration value with take");
    }
    uint8_t mode = cap->is_mut ? SPAWN_CHILD_WRITE :
                   cap->is_copy ? SPAWN_CHILD_COPY : SPAWN_CHILD_READ;
    record_child_access(ck, frame, ob, mode, cap->line);
    for (uint32_t i = 0u; i < env->count; i++) {
        const VarBind *owner = &env->items[i];
        if (!var_borrows_owner(env, owner, ob)) { continue; }
        if (owner->moved && ob->is_arena_handle && !ob->is_ptr_view &&
            strcmp(owner->type_ref->name, "Arena") == 0) { continue; }
        if (owner->moved) {
            diag_add(ck->dl, "R101", cap->line, 1u, "spawn captures a borrow of a moved value",
                     "keep the owner of the borrow alive until scope joins");
        }
        record_child_access(ck, frame, owner, SPAWN_CHILD_READ, cap->line);
    }
}

static bool check_spawn_capture(Checker *ck, Env *env, VarBind *ob, const SpawnCapture *cap,
                                uint32_t effs) {
    Expr ve = {.kind = EX_VAR, .line = cap->line, .col = 1u, .resolved_type = ob->type_ref};
    memcpy(ve.u.var_name, ob->name, RAIN_IDENT_LEN_MAX);
    check_storable_fn_expr(ck, env, &ve, ob->type_ref, "spawn capture", cap->line, 1u);
    if (cap->is_take) {
        if (type_has_any_region(ck->prog, ob->type_ref)) {
            diag_add(ck->dl, "R101", cap->line, 1u, "cannot transfer a region-bound capture",
                     "transfer an owned or linear value without a borrowed region");
            return false;
        }
        if (ob->is_free || ob->is_when_cown) {
            diag_add(ck->dl, "R604", cap->line, 1u, "take capture requires an owned value",
                     "use an unqualified capture for Free values");
            return false;
        }
        Expr arg = { .kind = EX_VAR, .line = cap->line, .col = 1u };
        memcpy(arg.u.var_name, cap->name, sizeof(arg.u.var_name));
        (void)check_expr_var(ck, &arg, env, effs, MODE_TAKE);
        return true;
    }
    check_var_access_barriers(ck, ob, cap->is_mut ? MODE_INOUT : MODE_READ, cap->line, 1u);
    closure_record_capture(ck, env, ob, cap->is_mut, cap->line, 1u);
    if (!cap->is_mut) { check_closure_mut_borrow_read(ck, env, ob->name, cap->line, 1u); }
    return false;
}

static void bind_spawn_capture(Checker *ck, Env *env, Env *child, SpawnCapture *cap,
                               uint32_t effs, uint32_t scope_depth) {
    VarBind *ob = env_find(env, cap->name);
    if (ob == NULL) {
        diag_add(ck->dl, "R301", cap->line, 1u, "unknown captured variable in spawn",
                 "declare the variable before spawn");
        return;
    }
    if (ob->moved) {
        diag_add(ck->dl, "R206", cap->line, 1u, "cannot capture moved variable in spawn",
                 "capture a live variable");
    }
    cap->resolved_type = ob->type_ref;
    cap->is_copy = !cap->is_take && !cap->is_mut && ob->is_free &&
                   !type_has_any_region(ck->prog, ob->type_ref) && !has_known_loans(&ob->loans);
    ParallelScope *frame = ck->parallel_scope;
    check_spawn_loan(ck, env, ob, cap);
    ck->parallel_scope = frame->outer;
    bool takes = check_spawn_capture(ck, env, ob, cap, effs);
    ck->parallel_scope = frame;
    child->items[ob->env_index].moved = ob->moved;
    bool frozen = !cap->is_mut && strcmp(ob->type_ref->name, "FrozenArena") == 0;
    if (ob->is_linear && !frozen && !cap->is_take) {
        diag_add(ck->dl, "R604", cap->line, 1u, "cannot borrow linear resource in spawn",
                 "transfer ownership with 'take' or share a FrozenArena read-only");
    }
    if (cap->is_mut) {
        if (!ob->is_mut && !(ob->is_param && ob->param_mode == MODE_INOUT)) {
            diag_add(ck->dl, "R302", cap->line, 1u, "cannot mutably capture immutable binding",
                     "declare with 'var'");
        }
        check_owner_lock(ck, env, ob->name, false, false, cap->line, 1u);
    }
    VarBind nb = make_local_bind(ck, child, cap->name, ob->type_ref,
                                 cap->is_mut, false, scope_depth);
    nb.loans = clone_loans(&ck->env_arena, &ob->loans);
    strncpy(nb.owner_region_param, ob->owner_region_param, RAIN_IDENT_LEN_MAX - 1u);
    if (frozen && nb.owner_region_param[0] == '\0') {
        owner_region_for_var(ob, nb.owner_region_param);
    }
    nb.is_linear = nb.is_linear && takes;
    nb.is_param = !takes;
    nb.param_mode = cap->is_mut ? MODE_INOUT : MODE_READ;
    env_push(ck, child, nb, cap->line);
}

static void check_spawn_body(Checker *ck, SpawnBlock *sb, Env *env, TypeRef *ret_ty,
                             uint32_t effs, uint32_t scope_depth) {
    ck_note_closure_eff(ck, 0u, true, true);
    ParallelScope *frame = ck->parallel_scope;
    if (frame == NULL || frame->closure_depth != ck->closure_depth ||
        ck->when_depth > 0u || ck->isolate_depth > 0u) {
        const char *code = ck->isolate_depth > 0u ? "R608" : ck->when_depth > 0u ? "R606" : "R604";
        diag_add(ck->dl, code, sb->line, 1u, "spawn requires a scope in the same execution frame",
                 "put scope outside when/isolate and inside the function launching tasks");
        return;
    }
    Env *child = env_clone(ck, env);
    uint32_t base_count = child->count;
    for (uint32_t c = 0u; c < sb->capture_count; c++) {
        SpawnCapture *cap = &sb->captures[c];
        for (uint32_t k = 0u; k < c; k++) {
            if (strcmp(sb->captures[k].name, cap->name) == 0) {
                diag_add(ck->dl, "R604", cap->line, 1u, "duplicate capture in spawn list",
                         "list each captured variable once per spawn");
            }
        }
        bind_spawn_capture(ck, env, child, cap, effs, scope_depth + 1u);
    }
    uint32_t prev_sm = ck->spawn_min_scope;
    ck->spawn_depth += 1u;
    ck->spawn_min_scope = scope_depth + 1u;
    ck->parallel_scope = NULL;
    bool returned = check_block(ck, sb->body, sb->body_count, child,
                                ret_ty, effs, scope_depth + 1u);
    ck->parallel_scope = frame;
    ck->spawn_depth -= 1u;
    ck->spawn_min_scope = prev_sm;
    intersect_cown_neqs(env, child);
    if (!returned) { check_unconsumed_from(ck, child, base_count, sb->line, "spawn block exit"); }
}

static bool check_stmt_scope(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                             uint32_t effs, uint32_t scope_depth) {
    ck_note_closure_eff(ck, 0u, true, true);
    if (ck->when_depth > 0u || ck->isolate_depth > 0u) {
        diag_add(ck->dl, ck->when_depth > 0u ? "R606" : "R608", st->line, st->col,
                 "cannot start 'scope' inside when or isolate",
                 "put the parallel scope outside when and isolate");
    }
    uint8_t *access = NULL;
    if (env->count > 0u) {
        access = (uint8_t *)arena_alloc(&ck->env_arena, sizeof(uint8_t) * (size_t)env->count);
        memset(access, 0, sizeof(uint8_t) * (size_t)env->count);
    }
    ParallelScope frame = { .outer = ck->parallel_scope, .base_env = env->count,
                            .loop_depth = ck->loop_depth, .closure_depth = ck->closure_depth,
                            .access = access };
    ck->parallel_scope = &frame;
    const uint32_t saved_managed = ck->managed_depth;
    if (saved_managed >= RAIN_TABLE_HARD_MAX) {
        diag_add(ck->dl, "R003", st->line, st->col, "too many active cleanups",
                 "split the function into smaller helpers");
    } else {
        ck->managed_depth++;
    }
    Env *child = env_clone(ck, env);
    bool returned = check_block(ck, st->u.scope_st.body, st->u.scope_st.body_count, child,
                                ret_ty, effs, scope_depth + 1u);
    ck->managed_depth = saved_managed;
    ck->parallel_scope = frame.outer;
    if (!returned) {
        check_unconsumed_from(ck, child, env->count, st->line, "scope block exit");
        for (uint32_t k = 0u; k < env->count; k++) { env->items[k] = child->items[k]; }
        intersect_cown_neqs(env, child);
    }
    return returned;
}

static void loop_push_frame(Checker *ck, const Env *env) {
    assert(ck != NULL);
    assert(env != NULL);
    if (ck->loop_depth >= RAIN_AST_DEPTH_MAX) { return; }
    LoopFrame *lf = &ck->loop_stack[ck->loop_depth++];
    memset(lf, 0, sizeof(*lf));
    lf->env_base = env->count;
    lf->when_depth = ck->when_depth;
    lf->spawn_depth = ck->spawn_depth;
    lf->isolate_depth = ck->isolate_depth;
    lf->closure_depth = ck->closure_depth;
    if (env->count > 0u) {
        lf->outer_moved = (bool *)arena_alloc(&ck->env_arena, sizeof(bool) * (size_t)env->count);
        for (uint32_t k = 0u; k < env->count; k++) {
            lf->outer_moved[k] = env->items[k].moved;
        }
    }
}

static void check_loop_body_post(Checker *ck, const Stmt *st, Env *env, Env *lenv,
                                 bool lret, uint32_t base_cnt, const char *ctx) {
    if (!lret) {
        check_unconsumed_from(ck, lenv, base_cnt, st->line, ctx);
    }
    for (uint32_t k = 0u; k < env->count; k++) {
        if (!env->items[k].moved && lenv->items[k].moved && !env->items[k].is_free) {
            diag_add(ck->dl, "R208", st->line, st->col,
                     "cannot move outer non-Free variable inside loop",
                     "borrow with 'read'/'inout' inside loops");
        } else if (env->items[k].moved && !lenv->items[k].moved && env->items[k].is_linear) {
            diag_add(ck->dl, "R201", st->line, st->col,
                     "cannot reinitialize moved outer linear variable inside loop",
                     "declare and close the linear variable inside the loop body");
        }
        merge_loans(&ck->env_arena, &env->items[k].loans, &lenv->items[k].loans);
        merge_arena_monotonic(ck, &env->items[k], lenv->items[k].arena_removed,
                              lenv->items[k].arena_infallible, st->line, st->col);
    }
    intersect_cown_neqs(env, lenv);
}

static void check_stmt_while(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                             uint32_t effs, uint32_t scope_depth) {
    TypeRef *ct = check_expr(ck, st->u.while_st.cond, env, ret_ty, effs, MODE_READ);
    if (!type_eq(ct, &TY_BOOL)) {
        diag_add(ck->dl, "R304", st->line, st->col, "while condition must be Bool",
                 "use a boolean expression");
    }
    Env *lenv = env_clone(ck, env);
    drop_mut_cown_neqs(lenv);
    apply_cown_neq_cond(lenv, st->u.while_st.cond, true);
    if (ck->block_depth < RAIN_AST_DEPTH_MAX) {
        BlockSlice bs = {st->u.while_st.body, st->u.while_st.body_count, 0u,
                         scope_depth, st->u.while_st.cond};
        ck->block_stack[ck->block_depth++] = bs;
    }
    loop_push_frame(ck, lenv);
    bool pre_lmut = ck->when_mutated;
    bool pre_lret = ck->when_saw_retry;
    ck->when_saw_retry = false;
    bool lret = check_block(ck, st->u.while_st.body, st->u.while_st.body_count,
                            lenv, ret_ty, effs, scope_depth + 1u);
    if (ck->loop_depth > 0u) { ck->loop_depth -= 1u; }
    if (ck->when_depth > 0u && ck->when_mutated && ck->when_saw_retry) {
        diag_add(ck->dl, "R607", st->line, st->col,
                 "cannot combine cown mutation and 'retry' inside a while loop in when",
                 "validate guards before mutating any cown");
    }
    ck->when_mutated = pre_lmut || ck->when_mutated;
    ck->when_saw_retry = pre_lret || ck->when_saw_retry;
    if (ck->block_depth > 0u) { ck->block_depth -= 1u; }
    check_loop_body_post(ck, st, env, lenv, lret, env->count, "while block exit");
}

static void check_stmt_for_range(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                                 uint32_t effs, uint32_t scope_depth) {
    TypeRef *s_ty = check_expr(ck, st->u.for_range_st.start, env, ret_ty, effs, MODE_READ);
    TypeRef *e_ty = check_expr(ck, st->u.for_range_st.end, env, ret_ty, effs, MODE_READ);
    if (!type_eq(s_ty, &TY_INT) || !type_eq(e_ty, &TY_INT)) {
        diag_add(ck->dl, "R303", st->line, st->col, "for range bounds must have type Int",
                 "write 'for i in start .. end' with Int bounds");
    }
    Env *lenv = env_clone(ck, env);
    drop_mut_cown_neqs(lenv);
    VarBind vb = make_local_bind(ck, lenv, st->u.for_range_st.var_name,
                                 &TY_INT, false, false, scope_depth + 1u);
    env_push(ck, lenv, vb, st->line);
    uint32_t base_cnt = lenv->count;
    if (ck->block_depth < RAIN_AST_DEPTH_MAX) {
        BlockSlice bs = {st->u.for_range_st.body, st->u.for_range_st.body_count, 0u,
                         scope_depth, NULL};
        ck->block_stack[ck->block_depth++] = bs;
    }
    loop_push_frame(ck, lenv);
    bool pre_lmut = ck->when_mutated;
    bool pre_lret = ck->when_saw_retry;
    ck->when_saw_retry = false;
    bool lret = check_block(ck, st->u.for_range_st.body, st->u.for_range_st.body_count,
                            lenv, ret_ty, effs, scope_depth + 1u);
    if (ck->loop_depth > 0u) { ck->loop_depth -= 1u; }
    if (ck->when_depth > 0u && ck->when_mutated && ck->when_saw_retry) {
        diag_add(ck->dl, "R607", st->line, st->col,
                 "cannot combine cown mutation and 'retry' inside a for loop in when",
                 "validate guards before mutating any cown");
    }
    ck->when_mutated = pre_lmut || ck->when_mutated;
    ck->when_saw_retry = pre_lret || ck->when_saw_retry;
    if (ck->block_depth > 0u) { ck->block_depth -= 1u; }
    check_loop_body_post(ck, st, env, lenv, lret, base_cnt, "for block exit");
}

static TypeRef *resolve_for_each_item(Checker *ck, Stmt *st, TypeRef *ity) {
    if (strcmp(ity->name, "Map") == 0 || strcmp(ity->name, "Set") == 0) {
        diag_add(ck->dl, "R303", st->line, st->col,
                 "cannot iterate directly over unordered Map/Set (protects VOPR determinism)",
                 "extract keys with map_keys(read m) and sort with Sort.sort_list first");
        return &TY_INT;
    }
    if (strcmp(ity->name, "Slice") == 0 || strcmp(ity->name, "Bytes") == 0 ||
        strcmp(ity->name, "ByteBuf") == 0) {
        return &TY_INT;
    }
    if (strcmp(ity->name, "List") == 0 && ity->arg0 != NULL) {
        return ity->arg0;
    }
    if (is_array_type(ity)) {
        return ity->arg0;
    }
    diag_add(ck->dl, "R303", st->line, st->col,
             "for-in requires Slice(r), Bytes, ByteBuf, [T; N], or List(T)",
             "iterate over an ordered container with 'for x in read xs'");
    return &TY_INT;
}

static void check_stmt_for_each(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                                uint32_t effs, uint32_t scope_depth) {
    TypeRef *ity = check_expr(ck, st->u.for_each_st.iter, env, ret_ty, effs, MODE_READ);
    if (!st->u.for_each_st.has_read_kw && !type_is_free(ck->prog, ity, 0u)) {
        diag_add(ck->dl, "R310", st->line, st->col,
                 "for-in over non-Free container requires explicit 'read' mode",
                 "write 'for x in read xs'");
    }
    TypeRef *item_ty = resolve_for_each_item(ck, st, ity);
    st->u.for_each_st.iter_type = ity;
    st->u.for_each_st.item_type = item_ty;
    Env *lenv = env_clone(ck, env);
    drop_mut_cown_neqs(lenv);
    if (st->u.for_each_st.has_index) {
        if (strcmp(st->u.for_each_st.index_name, st->u.for_each_st.item_name) == 0) {
            diag_add(ck->dl, "R305", st->line, st->col, "duplicate loop binder",
                     "use distinct names for the index and item");
        }
        VarBind ib = make_local_bind(ck, lenv, st->u.for_each_st.index_name,
                                     &TY_INT, false, false, scope_depth + 1u);
        env_push(ck, lenv, ib, st->line);
    }
    VarBind xb = make_local_bind(ck, lenv, st->u.for_each_st.item_name,
                                 item_ty, false, false, scope_depth + 1u);
    if (!xb.is_free) {
        xb.is_param = true;
        xb.param_mode = MODE_READ;
    }
    ClosureLoans iter_loans = resolve_borrow_owners(ck, env, ity);
    merge_loans(&ck->env_arena, &xb.loans, &iter_loans);
    const char *root = expr_root_var(st->u.for_each_st.iter);
    const VarBind *owner = root == NULL ? NULL : env_find(env, root);
    if (owner != NULL) {
        mark_loan(&ck->env_arena, &xb.loans, (uint32_t)(owner - env->items), false);
    }
    if (has_known_loans(&xb.loans)) {
        if (!xb.is_free) { xb.is_ptr_view = true; }
        xb.is_for_borrow = true;
    }
    env_push(ck, lenv, xb, st->line);
    uint32_t base_cnt = lenv->count;
    if (ck->block_depth < RAIN_AST_DEPTH_MAX) {
        BlockSlice bs = {st->u.for_each_st.body, st->u.for_each_st.body_count, 0u,
                         scope_depth, st->u.for_each_st.iter};
        ck->block_stack[ck->block_depth++] = bs;
    }
    loop_push_frame(ck, lenv);
    bool pre_lmut = ck->when_mutated;
    bool pre_lret = ck->when_saw_retry;
    ck->when_saw_retry = false;
    bool lret = check_block(ck, st->u.for_each_st.body, st->u.for_each_st.body_count,
                            lenv, ret_ty, effs, scope_depth + 1u);
    if (ck->loop_depth > 0u) { ck->loop_depth -= 1u; }
    if (ck->when_depth > 0u && ck->when_mutated && ck->when_saw_retry) {
        diag_add(ck->dl, "R607", st->line, st->col,
                 "cannot combine cown mutation and 'retry' inside a for loop in when",
                 "validate guards before mutating any cown");
    }
    ck->when_mutated = pre_lmut || ck->when_mutated;
    ck->when_saw_retry = pre_lret || ck->when_saw_retry;
    if (ck->block_depth > 0u) { ck->block_depth -= 1u; }
    check_loop_body_post(ck, st, env, lenv, lret, base_cnt, "for block exit");
}

static bool check_stmt_break_continue(Checker *ck, const Stmt *st, const Env *env) {
    assert(ck != NULL);
    assert(st != NULL);
    const char *kw = (st->kind == ST_BREAK) ? "break" : "continue";
    if (ck->loop_depth == 0u) {
        char msg[128];
        snprintf(msg, sizeof(msg), "'%s' used outside of a loop", kw);
        diag_add(ck->dl, "R306", st->line, st->col, msg,
                 "use break/continue only inside while or for loops");
        return true;
    }
    const LoopFrame *lf = &ck->loop_stack[ck->loop_depth - 1u];
    if (ck->isolate_depth != lf->isolate_depth) {
        diag_add(ck->dl, "R608", st->line, st->col,
                 "cannot break/continue across an 'isolate' boundary",
                 "use 'yield expr' inside isolate instead");
        return true;
    }
    if (ck->when_depth != lf->when_depth || ck->spawn_depth != lf->spawn_depth ||
        ck->closure_depth != lf->closure_depth) {
        diag_add(ck->dl, "R605", st->line, st->col,
                 "cannot break/continue across a when/spawn/closure boundary",
                 "keep break/continue within the same block as its loop");
        return true;
    }
    check_unconsumed_from(ck, env, lf->env_base, st->line, kw);
    for (uint32_t k = 0u; k < lf->env_base && k < env->count; k++) {
        if (!lf->outer_moved[k] && env->items[k].moved && !env->items[k].is_free) {
            diag_add(ck->dl, "R208", st->line, st->col,
                     "cannot move outer non-Free variable before break/continue",
                     "borrow with 'read'/'inout' inside loops");
        } else if (lf->outer_moved[k] && !env->items[k].moved && env->items[k].is_linear) {
            diag_add(ck->dl, "R201", st->line, st->col,
                     "cannot reinitialize moved outer linear variable before break/continue",
                     "consume the replacement before leaving this iteration");
        }
    }
    return true;
}

static bool valid_effect_handler(uint32_t bit, const char *h) {
    if (bit == EFF_NET) {
        return strcmp(h, "MockNet") == 0 || strcmp(h, "Loopback") == 0 ||
               strcmp(h, "Blocking") == 0 || strcmp(h, "Evented") == 0;
    }
    if (bit == EFF_FILES) { return strcmp(h, "MockFiles") == 0 || strcmp(h, "OsFiles") == 0; }
    if (bit == EFF_CLOCK) { return strcmp(h, "MockClock") == 0 || strcmp(h, "OsClock") == 0; }
    if (bit == EFF_ENV) { return strcmp(h, "MockEnv") == 0 || strcmp(h, "OsEnv") == 0; }
    if (bit == EFF_STDIO) { return strcmp(h, "MockStdio") == 0 || strcmp(h, "OsStdio") == 0; }
    if (bit == EFF_ENTROPY) {
        return strcmp(h, "MockEntropy") == 0 || strcmp(h, "OsEntropy") == 0;
    }
    if (bit == EFF_PROCESS) {
        return strcmp(h, "MockProcess") == 0 || strcmp(h, "OsProcess") == 0;
    }
    if (bit == EFF_SIGNAL) { return strcmp(h, "MockSignal") == 0 || strcmp(h, "OsSignal") == 0; }
    if (bit == EFF_FFI) { return strcmp(h, "AuditedFfi") == 0; }
    return false;
}

static bool is_real_os_handler(const char *h) {
    assert(h != NULL);
    return strcmp(h, "OsFiles") == 0 || strcmp(h, "OsClock") == 0 ||
           strcmp(h, "OsEnv") == 0 || strcmp(h, "OsStdio") == 0 ||
           strcmp(h, "OsEntropy") == 0 || strcmp(h, "OsProcess") == 0 ||
           strcmp(h, "OsSignal") == 0 || strcmp(h, "Blocking") == 0 ||
           strcmp(h, "Evented") == 0 || strcmp(h, "Loopback") == 0 ||
           strcmp(h, "AuditedFfi") == 0;
}

static bool check_stmt_handle(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                              uint32_t effs, uint32_t scope_depth) {
    uint32_t added = effect_bit_by_name(st->u.handle_st.effect);
    if (added == EFF_PANIC) {
        diag_add(ck->dl, "R501", st->line, st->col,
                 "cannot discharge 'Panic' with a 'handle' block",
                 "use 'isolate { ... }' to catch traps and panics");
        added = 0u;
    } else if (!valid_effect_handler(added, st->u.handle_st.handler)) {
        uint32_t hl = st->u.handle_st.handler_line > 0u ? st->u.handle_st.handler_line : st->line;
        uint32_t hc = st->u.handle_st.handler_col > 0u ? st->u.handle_st.handler_col : st->col;
        uint32_t hec = hc + st->u.handle_st.handler_len;
        diag_add_span(ck->dl, "R501", hl, hc, hl, hec,
                      "unknown capability effect or invalid handler name in 'handle'",
                      "use valid effect/handler pair "
                      "(e.g. handle Net with Evented/Blocking/MockNet)");
        if (added == EFF_NET && strcmp(st->u.handle_st.handler, "IoUring") == 0 &&
            st->u.handle_st.handler_len == 7u) {
            diag_attach_edit(ck->dl, "Replace 'IoUring' with 'Evented'",
                             hl, hc, hl, hec, "Evented");
        }
    } else if (ck->prog->is_lib_module && !ck->in_test &&
               is_real_os_handler(st->u.handle_st.handler)) {
        const char *code = (added == EFF_FFI) ? "R502" : "R501";
        char msg[180];
        snprintf(msg, sizeof(msg),
                 "handle %s with %s is only permitted in the entry module",
                 st->u.handle_st.effect, st->u.handle_st.handler);
        diag_add(ck->dl, code, st->line, st->col, msg,
                 "expose the capability in 'with ...' on public functions so callers opt in");
    }
    Env *henv = env_clone(ck, env);
    bool bumped = ck->managed_depth < RAIN_TABLE_HARD_MAX;
    if (!bumped) {
        diag_add(ck->dl, "R003", st->line, st->col,
                 "too many nested with/defer/handle scopes", "split function into smaller helpers");
    } else {
        ck->managed_depth += 1u;
    }
    uint32_t prev_lh[RAIN_AST_DEPTH_MAX];
    for (uint32_t i = 0u; i < ck->closure_depth; i++) {
        prev_lh[i] = ck->closure_stack[i].local_handled_effs;
        ck->closure_stack[i].local_handled_effs |= added;
    }
    bool hret = check_block(ck, st->u.handle_st.body, st->u.handle_st.body_count,
                            henv, ret_ty, effs | added, scope_depth + 1u);
    for (uint32_t i = 0u; i < ck->closure_depth; i++) {
        ck->closure_stack[i].local_handled_effs = prev_lh[i];
    }
    if (bumped) { ck->managed_depth -= 1u; }
    if (!hret) {
        check_unconsumed_from(ck, henv, env->count, st->line, "handle block exit");
    }
    for (uint32_t k = 0u; k < env->count; k++) {
        env->items[k] = henv->items[k];
    }
    intersect_cown_neqs(env, henv);
    return hret;
}

static bool check_stmt_control(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                               uint32_t effs, uint32_t scope_depth) {
    if (st->kind == ST_IF) { return check_stmt_if(ck, st, env, ret_ty, effs, scope_depth); }
    if (st->kind == ST_MATCH) { return check_stmt_match(ck, st, env, ret_ty, effs, scope_depth); }
    if (st->kind == ST_WITH) { return check_stmt_with(ck, st, env, ret_ty, effs, scope_depth); }
    if (st->kind == ST_WITH_COWN) {
        return check_stmt_with_cown(ck, st, env, ret_ty, effs, scope_depth);
    }
    if (st->kind == ST_DEFER) {
        check_stmt_defer(ck, st, env, ret_ty, effs, scope_depth);
        return false;
    }
    if (st->kind == ST_WHEN) {
        check_stmt_when(ck, st, env, ret_ty, effs, scope_depth);
        return false;
    }
    if (st->kind == ST_RETRY) {
        if (ck->prog->target_wasm && !ck->in_template_dummy) {
            diag_add(ck->dl, "R607", st->line, st->col,
                     "blocking 'retry' inside 'when' is unsupported on single-threaded wasm32 "
                     "targets",
                     "use non-blocking 'when' or target native macOS/Linux for multi-task Cown "
                     "waiting");
        }
        return check_stmt_retry(ck, st, env);
    }
    if (st->kind == ST_YIELD) { return check_stmt_yield(ck, st, env, ret_ty, effs); }
    if (st->kind == ST_SCOPE) {
        return check_stmt_scope(ck, st, env, ret_ty, effs, scope_depth);
    }
    if (st->kind == ST_SPAWN) {
        check_spawn_body(ck, st->u.spawn_st, env, ret_ty, effs, scope_depth);
        return false;
    }
    if (st->kind == ST_WHILE) {
        check_stmt_while(ck, st, env, ret_ty, effs, scope_depth);
        return false;
    }
    if (st->kind == ST_FOR_RANGE) {
        check_stmt_for_range(ck, st, env, ret_ty, effs, scope_depth);
        return false;
    }
    if (st->kind == ST_FOR_EACH) {
        check_stmt_for_each(ck, st, env, ret_ty, effs, scope_depth);
        return false;
    }
    if (st->kind == ST_BREAK || st->kind == ST_CONTINUE) {
        return check_stmt_break_continue(ck, st, env);
    }
    return check_stmt_handle(ck, st, env, ret_ty, effs, scope_depth);
}

static void check_stmt_let(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                           uint32_t effs, uint32_t scope_depth) {
    TypeRef *annot = st->u.let_st.annot_type;
    if (annot != NULL) {
        check_decl_type_wf_in_fn(ck, annot, st->line);
    }
    TypeRef *init_ret = ret_ty;
    if (annot != NULL && strcmp(annot->name, "Result") == 0 &&
        (st->u.let_st.init->kind == EX_OK || st->u.let_st.init->kind == EX_ERR)) {
        init_ret = annot;
    }
    const FnTypeSig *saved_exp = ck->expected_fn_sig;
    ck->expected_fn_sig = (annot != NULL) ? annot->fn_sig : NULL;
    TypeRef *t = check_expr_expect(ck, st->u.let_st.init, env, init_ret, effs, MODE_TAKE, annot);
    ck->expected_fn_sig = saved_exp;
    if (st->u.let_st.is_mut || annot != NULL) {
        check_storable_fn_expr(ck, env, st->u.let_st.init, annot != NULL ? annot : t,
                               st->u.let_st.is_mut ? "mutable 'var' binding"
                                                   : "typed fn(...) binding",
                               st->line, st->col);
    }
    bool cown_erase = annot != NULL && strcmp(t->name, "Cown") == 0 && t->arg1 != NULL &&
                      strcmp(annot->name, "Cown") == 0 && annot->arg1 == NULL;
    if (cown_erase) {
        diag_add(ck->dl, "R101", st->line, st->col,
                 "cannot erase scoped cown region via unregioned Cown annotation",
                 "omit the ': Cown(...)' annotation to preserve the scoped cown lifetime");
    } else if (annot != NULL && !type_assignable(t, annot)) {
        char want[96];
        char got[96];
        char msg[240];
        fmt_type_ref(annot, want, sizeof(want));
        fmt_type_ref(t, got, sizeof(got));
        snprintf(msg, sizeof(msg), "let/var type annotation mismatch: expected %s, got %s",
                 want, got);
        diag_add(ck->dl, "R303", st->line, st->col, msg, "match annotated type");
    }
    char frozen_reg[RAIN_IDENT_LEN_MAX] = "";
    if (strcmp(t->name, "FrozenArena") == 0 && t->arg1 != NULL) {
        strncpy(frozen_reg, t->arg1->name, RAIN_IDENT_LEN_MAX - 1u);
        t = type_make(ck->arena, "FrozenArena", t->arg0, NULL);
    }
    if (!cown_erase && annot != NULL && strcmp(annot->name, "FrozenArena") != 0 &&
        type_assignable(t, annot)) {
        t = annot;
    }
    st->u.let_st.inferred_type = t;
    VarBind b = make_local_bind(ck, env, st->u.let_st.name, t,
                                st->u.let_st.is_mut, false, scope_depth);
    attach_binding_loans(ck, &b, env, st->u.let_st.init);
    if (frozen_reg[0] != '\0') {
        strncpy(b.owner_region_param, frozen_reg, RAIN_IDENT_LEN_MAX - 1u);
    }
    env_push(ck, env, b, st->line);
}

static bool check_stmt_return(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty, uint32_t effs) {
    uint32_t iso_lim = ck->closure_depth > 0u
                           ? ck->closure_stack[ck->closure_depth - 1u].outer_isolate_depth
                           : 0u;
    uint32_t whn_lim = ck->closure_depth > 0u
                           ? ck->closure_stack[ck->closure_depth - 1u].outer_when_depth
                           : 0u;
    uint32_t spw_lim = ck->closure_depth > 0u
                           ? ck->closure_stack[ck->closure_depth - 1u].outer_spawn_depth
                           : 0u;
    if (ck->isolate_depth > iso_lim) {
        diag_add(ck->dl, "R608", st->line, st->col,
                 "cannot return directly out of 'isolate' block",
                 "use 'yield expr' inside isolate or move logic into a helper fn");
    } else if (ck->when_depth > whn_lim || ck->spawn_depth > spw_lim) {
        diag_add(ck->dl, "R605", st->line, st->col,
                 "cannot return directly out of when/spawn block",
                 "move early-return logic into a helper fn called inside block");
    }
    TypeRef *exp_ret = (ret_ty == NULL && ck->infer_ret_slot != NULL)
                           ? *ck->infer_ret_slot : ret_ty;
    TypeRef *t = check_expr_expect(ck, st->u.ret_st.value, env, exp_ret, effs, MODE_TAKE, exp_ret);
    check_storable_fn_expr(ck, env, st->u.ret_st.value, exp_ret != NULL ? exp_ret : t,
                           "return", st->line, st->col);
    const char *ret_reg = type_find_local_region(ck->prog, t, 0u);
    if (ret_reg != NULL) {
        char msg[180];
        snprintf(msg, sizeof(msg), "region escape: cannot return value borrowing '%s'",
                 ret_reg + 1);
        diag_add(ck->dl, "R101", st->line, st->col, msg,
                 "return owned value or tie to a declared region parameter [r]");
    } else if (ret_ty == NULL && ck->infer_ret_slot != NULL && *ck->infer_ret_slot == NULL) {
        check_callback_return(t, ck->dl, st->line, st->col);
        *ck->infer_ret_slot = t;
    } else if (exp_ret != NULL && !type_assignable(t, exp_ret)) {
        char eb[64], gb[64], msg[180];
        fmt_type_ref(exp_ret, eb, sizeof(eb));
        fmt_type_ref(t, gb, sizeof(gb));
        snprintf(msg, sizeof(msg), "return mismatch: expected %s, got %s", eb, gb);
        diag_add(ck->dl, "R303", st->line, st->col, msg, "match function return type");
    }
    uint32_t base_env = ck->closure_depth > 0u
                            ? ck->closure_stack[ck->closure_depth - 1u].base_env
                            : 0u;
    if (st->u.ret_st.value->kind == EX_ERR) {
        check_unconsumed_err_from(ck, env, base_env, st->line, "return");
    } else {
        check_unconsumed_from(ck, env, base_env, st->line, "return");
    }
    return true;
}

static bool check_stmt(Checker *ck, Stmt *st, Env *env, TypeRef *ret_ty,
                       uint32_t effs, uint32_t scope_depth) {
    assert(st != NULL);
    switch (st->kind) {
        case ST_LET: check_stmt_let(ck, st, env, ret_ty, effs, scope_depth); return false;
        case ST_UNPACK: check_stmt_unpack(ck, st, env, ret_ty, effs, scope_depth); return false;
        case ST_ASSIGN: check_stmt_assign(ck, st, env, ret_ty, effs); return false;
        case ST_DISCARD: {
            TypeRef *t = check_expr(ck, st->u.discard_st.value, env, ret_ty, effs, MODE_TAKE);
            if (type_is_linear(ck->prog, t, 0u)) {
                diag_add(ck->dl, "R201", st->line, st->col, "cannot discard linear value",
                         "consume linear value explicitly");
            }
            return false;
        }
        case ST_RETURN: return check_stmt_return(ck, st, env, ret_ty, effs);
        case ST_CALL: {
            const Expr *ce = st->u.call_st.call_expr;
            TypeRef *t = check_expr(ck, st->u.call_st.call_expr, env, ret_ty, effs, MODE_TAKE);
            if (type_is_linear(ck->prog, t, 0u)) {
                diag_add(ck->dl, "R201", st->line, st->col, "discarded linear return value",
                         "bind to variable or wrap in 'with ... close'");
            } else if (strcmp(t->name, "Result") == 0) {
                diag_add(ck->dl, "R207", st->line, st->col, "unused Result value (must_use)",
                         "unwrap with 'try', bind with 'let', or discard with '_ ='");
            }
            return ce->kind == EX_CALL && ce->u.call.callee_mod[0] == '\0' &&
                   strcmp(ce->u.call.callee, "panic") == 0;
        }
        case ST_IF:
        case ST_WHILE:
        case ST_FOR_RANGE:
        case ST_FOR_EACH:
        case ST_BREAK:
        case ST_CONTINUE:
        case ST_MATCH:
        case ST_WITH:
        case ST_WITH_COWN:
        case ST_DEFER:
        case ST_WHEN:
        case ST_RETRY:
        case ST_YIELD:
        case ST_SCOPE:
        case ST_SPAWN:
        case ST_HANDLE: return check_stmt_control(ck, st, env, ret_ty, effs, scope_depth);
    }
    return false;
}

bool check_block(Checker *ck, Stmt **stmts, uint32_t count, Env *env,
                 TypeRef *ret_ty, uint32_t effs, uint32_t scope_depth) {
    assert(ck != NULL);
    assert(env != NULL);
    bool pushed = false;
    if (ck->block_depth < RAIN_AST_DEPTH_MAX) {
        BlockSlice bs = {stmts, count, 0u, scope_depth, NULL};
        ck->block_stack[ck->block_depth++] = bs;
        pushed = true;
    }
    uint32_t saved_mg = ck->managed_depth;
    const Stmt *prev_stmt = ck->cur_stmt;
    bool returned = false;
    for (uint32_t index = 0u; index < count; index++) {
        if (returned) {
            stmts[index]->is_dead = true;
            continue;
        }
        if (pushed) { ck->block_stack[ck->block_depth - 1u].next_idx = index + 1u; }
        ck->cur_stmt = stmts[index];
        returned = check_stmt(ck, stmts[index], env, ret_ty, effs, scope_depth);
    }
    ck->cur_stmt = prev_stmt;
    ck->managed_depth = saved_mg;
    if (pushed) { ck->block_depth -= 1u; }
    return returned;
}

static bool is_c_abi_value_type(const Program *prog, const TypeRef *ty, bool allow_array,
                                uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (ty->fn_sig != NULL) {
        if (!ty->fn_sig->is_extern_c) { return false; }
        for (uint32_t i = 0u; i < ty->fn_sig->param_count; i++) {
            if (!is_c_abi_value_type(prog, ty->fn_sig->param_types[i], false, depth + 1u)) {
                return false;
            }
        }
        return type_eq(ty->fn_sig->ret_type, &TY_UNIT) ||
               is_c_abi_value_type(prog, ty->fn_sig->ret_type, false, depth + 1u);
    }
    if (is_array_type(ty)) {
        uint32_t alen = 0u;
        return allow_array && array_type_has_len(ty, &alen) && alen >= 1u &&
               alen <= RAIN_ARRAY_LEN_MAX &&
               is_c_abi_value_type(prog, ty->arg0, true, depth + 1u);
    }
    if (strcmp(ty->name, "ExternPtr") == 0) {
        if (type_arg_count(ty) != 1u || ty->arg0 == NULL || ty->arg0->fn_sig != NULL ||
            is_array_type(ty->arg0) || type_arg_count(ty->arg0) != 0u) {
            return false;
        }
        const StructDef *tsd = find_struct_def(prog, ty->arg0->name);
        return tsd != NULL && tsd->kind == SK_EXTERN &&
               tsd->type_param_count == 0u && tsd->region_param_count == 0u;
    }
    if (type_arg_count(ty) != 0u) { return false; }
    if (strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Float64") == 0 ||
        strcmp(ty->name, "Bool") == 0 || is_storage_width_type(ty)) {
        return true;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd == NULL || sd->kind != SK_EXTERN || sd->field_count == 0u ||
        sd->type_param_count > 0u || sd->region_param_count > 0u) {
        return false;
    }
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        if (!is_c_abi_value_type(prog, sd->fields[f].type_ref, true, depth + 1u)) {
            return false;
        }
    }
    return true;
}

static void check_ffi_extern_sig(Checker *ck, const FnDef *fn) {
    assert(ck != NULL);
    assert(fn != NULL);
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        const ParamDef *pd = &fn->params[p];
        bool ok_bytes = (pd->mode == MODE_READ) && type_eq(pd->type_ref, &TY_BYTES);
        bool ok_bytebuf = (pd->mode == MODE_INOUT) && type_eq(pd->type_ref, &TY_BYTEBUF);
        bool ok_slice = (pd->mode == MODE_TAKE) && strcmp(pd->type_ref->name, "Slice") == 0 &&
                        pd->type_ref->arg0 != NULL;
        bool ok_c = is_c_abi_value_type(ck->prog, pd->type_ref, false, 0u);
        if (!ok_c && !ok_bytes && !ok_bytebuf && !ok_slice) {
            char msg[180];
            snprintf(msg, sizeof(msg),
                     "parameter '%s' of type '%s' cannot cross C-ABI FFI boundary",
                     pd->name, pd->type_ref->name);
            diag_add(ck->dl, "R502", pd->line, 1u, msg,
                     "use C-ABI scalars (u8..u64, i8..i64, Int, f32, Float64, Bool), "
                     "ExternPtr(Tag), extern struct, extern \"C\" fn, Slice(r), read Bytes, "
                     "or inout ByteBuf");
        }
    }
    if (!type_eq(fn->ret_type, &TY_UNIT) &&
        !is_c_abi_value_type(ck->prog, fn->ret_type, false, 0u)) {
        char msg[180];
        snprintf(msg, sizeof(msg),
                 "return type '%s' cannot cross C-ABI FFI boundary", fn->ret_type->name);
        diag_add(ck->dl, "R502", fn->line, 1u, msg,
                 "return Unit (void), a C-ABI scalar, ExternPtr(Tag), non-empty extern struct, "
                 "or extern \"C\" fn(...)");
    }
}

static void check_export_fn_regions_and_sig(Checker *ck, const FnDef *fn) {
    for (uint32_t r = 0u; r < fn->region_param_count; r++) {
        bool bound = false;
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            const ParamDef *pd = &fn->params[p];
            if (pd->mode == MODE_TAKE && strcmp(pd->type_ref->name, "Slice") == 0 &&
                pd->type_ref->arg0 != NULL &&
                strcmp(pd->type_ref->arg0->name, fn->region_params[r]) == 0) {
                bound = true;
            }
        }
        if (!bound) {
            diag_add(ck->dl, "R502", fn->line, 1u,
                     "export fn region parameter must bind a Slice(r) input parameter",
                     "bind [r] via a 'Slice(r)' parameter or remove unused region parameter");
        }
    }
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        const ParamDef *pd = &fn->params[p];
        bool ok_slice = (pd->mode == MODE_TAKE) && (pd->mode_region[0] == '\0') &&
                        strcmp(pd->type_ref->name, "Slice") == 0 && pd->type_ref->arg0 != NULL;
        bool ok_c = (pd->mode_region[0] == '\0') &&
                    is_c_abi_value_type(ck->prog, pd->type_ref, false, 0u);
        if (!ok_c && !ok_slice) {
            char msg[180];
            snprintf(msg, sizeof(msg),
                     "parameter '%s' of type '%s' cannot cross export fn C-ABI boundary",
                     pd->name, pd->type_ref->name);
            diag_add(ck->dl, "R502", pd->line, 1u, msg,
                     "use C-ABI scalars (u8..u64, i8..i64, Int, f32, Float64, Bool), "
                     "ExternPtr(Tag), non-empty extern struct, extern \"C\" fn, or Slice(r)");
        }
    }
    if (!type_eq(fn->ret_type, &TY_UNIT) &&
        !is_c_abi_value_type(ck->prog, fn->ret_type, false, 0u)) {
        char msg[180];
        snprintf(msg, sizeof(msg),
                 "return type '%s' cannot cross export fn C-ABI boundary", fn->ret_type->name);
        diag_add(ck->dl, "R502", fn->line, 1u, msg,
                 "return Unit (void), a C-ABI scalar, ExternPtr(Tag), non-empty extern struct, "
                 "or extern \"C\" fn(...)");
    }
}

static void check_export_fn_decl(Checker *ck, const FnDef *fn) {
    assert(ck != NULL);
    assert(fn != NULL);
    if (fn->gen_base[0] != '\0') { return; }
    if (ck->prog->is_lib_module) {
        diag_add(ck->dl, "R502", fn->line, 1u,
                 "export fn is only permitted in the root library entry module",
                 "keep 'export fn' in the root library file (or set 'entry' in rain.toml)");
    }
    if (is_c_reserved_export_name(fn->name)) {
        char msg[180];
        snprintf(msg, sizeof(msg),
                 "export fn name '%s' is reserved in C/C++ or the Rain runtime", fn->name);
        diag_add(ck->dl, "R502", fn->line, 1u, msg,
                 "choose a distinct C identifier not starting with '_' or 'rain_'");
    }
    if (fn->type_param_count > 0u) {
        diag_add(ck->dl, "R502", fn->line, 1u,
                 "export fn cannot declare generic type parameters",
                 "export concrete C-ABI functions wrapping generic Rain helpers");
        return;
    }
    uint32_t bad_effs = fn->effects & ~EFF_PANIC;
    if ((bad_effs & EFF_FFI) != 0u) {
        diag_add(ck->dl, "R502", fn->line, 1u,
                 "export fn cannot expose unhandled 'Ffi' effect to C callers",
                 "wrap FFI calls in 'handle Ffi with AuditedFfi { ... }' inside export fn");
    } else if (bad_effs != 0u) {
        diag_add(ck->dl, "R501", fn->line, 1u,
                 "export fn cannot expose unhandled OS capability effect(s) to C callers",
                 "discharge capabilities with 'handle <Effect> with <Handler> { ... }' in body");
    }
    check_export_fn_regions_and_sig(ck, fn);
}

const FnDef *find_lowered_impl_fn(const Program *prog, const char *trait_name,
                                  const TypeRef *ty, const char *method_name) {
    if (prog == NULL || ty == NULL) { return NULL; }
    if (strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Float64") == 0 ||
        strcmp(ty->name, "Bool") == 0 || strcmp(ty->name, "Bytes") == 0 ||
        strcmp(ty->name, "Slice") == 0 || strcmp(ty->name, "ExternPtr") == 0 ||
        is_storage_width_type(ty) || is_array_type(ty)) {
        return NULL;
    }
    char mname[RAIN_IDENT_LEN_MAX];
    build_impl_fn_name(trait_name, ty, method_name, mname);
    return find_fn_by_name(prog, mname);
}

void check_map_set_key_sync(Checker *ck, const TypeRef *kt, uint32_t line, uint32_t col) {
    assert(ck != NULL);
    while (is_array_type(kt)) { kt = kt->arg0; }
    if (kt == NULL) { return; }
    const FnDef *eq_fn = find_lowered_impl_fn(ck->prog, "Eq", kt, "eq");
    const FnDef *hash_fn = find_lowered_impl_fn(ck->prog, "Hash", kt, "hash");
    if (ck->when_depth > 0u &&
        ((eq_fn != NULL && eq_fn->uses_cown_sync) ||
         (hash_fn != NULL && hash_fn->uses_cown_sync))) {
        diag_add(ck->dl, "R606", line, col,
                 "Map/Set key Eq/Hash impl uses cown sync or blocking I/O inside when",
                 "keep Eq/Hash impls free of when/cown_read/blocking I/O or move op outside when");
    }
    if (ck->isolate_depth > 0u &&
        ((eq_fn != NULL && eq_fn->uses_scope) ||
         (hash_fn != NULL && hash_fn->uses_scope))) {
        diag_add(ck->dl, "R608", line, col,
                 "Map/Set key Eq/Hash impl launches scope/spawn tasks inside isolate",
                 "keep Eq/Hash impls free of scope/spawn or move op outside isolate");
    }
}

static bool is_sync_builtin_name(const char *c) {
    return strcmp(c, "cown_read") == 0 || strncmp(c, "tcp_", 4u) == 0 ||
           strncmp(c, "udp_", 4u) == 0 || strncmp(c, "unix_", 5u) == 0 ||
           strncmp(c, "dir_", 4u) == 0 || strcmp(c, "dns_resolve") == 0 ||
           strncmp(c, "proc_run", 8u) == 0 || strcmp(c, "clock_sleep_ms") == 0 ||
           strcmp(c, "signal_wait") == 0 || strcmp(c, "tcp_accept_for") == 0 ||
           strcmp(c, "stdio_read_line") == 0 || strcmp(c, "stdio_read_bytes") == 0 ||
           strcmp(c, "stdio_poll_readable") == 0 ||
           strncmp(c, "net_", 4u) == 0 || strncmp(c, "file_", 5u) == 0 ||
           strcmp(c, "sim_yield") == 0 || strcmp(c, "sim_net_partition") == 0 ||
           strcmp(c, "sim_net_heal") == 0 || strcmp(c, "sim_crash_recover") == 0;
}

static bool is_map_set_keyed_op(const char *c) {
    return strcmp(c, "map_get_slice") == 0 || strcmp(c, "map_get_view") == 0 ||
           strcmp(c, "map_has_slice") == 0 || strcmp(c, "set_has_slice") == 0 ||
           strcmp(c, "map_put") == 0 || strcmp(c, "map_get") == 0 ||
           strcmp(c, "map_has") == 0 || strcmp(c, "map_remove") == 0 ||
           strcmp(c, "map_with") == 0 || strcmp(c, "map_modify") == 0 ||
           strcmp(c, "set_add") == 0 || strcmp(c, "set_has") == 0 ||
           strcmp(c, "set_remove") == 0;
}

enum {
    CG_SYNC = 1u,
    CG_SCOPE = 2u
};

typedef struct {
    uint32_t to;
    uint32_t next;
    uint8_t mask;
} CgEdge;

typedef struct {
    uint32_t caller;
    uint32_t callee;
    const Expr *call_expr;
} CgCallSite;

typedef struct {
    const char *name;
    bool may_sync;
} CgLocal;

typedef struct {
    RainArena *arena;
    const Program *prog;
    uint32_t *impl_base;
    uint32_t total;
    uint8_t *flags;
    uint64_t *param_sync;
    uint32_t *head;
    CgEdge *edges;
    uint32_t edge_count;
    uint32_t edge_cap;
    CgCallSite *sites;
    uint32_t site_count;
    uint32_t site_cap;
    CgLocal *locals;
    uint32_t local_count;
    uint32_t local_cap;
    const ParamDef *cur_params;
    uint32_t cur_param_count;
    const char *cur_origin;
    uint32_t cur_node;
} CgBuild;

static uint32_t cg_fn_node(const Program *prog, const FnDef *fn) {
    assert(fn >= prog->fns);
    assert(fn < prog->fns + prog->fn_count);
    return (uint32_t)(fn - prog->fns);
}

static void cg_add_edge(CgBuild *b, uint32_t from, uint32_t to, uint8_t mask) {
    if (from == to || mask == 0u) { return; }
    assert(from < b->total);
    assert(to < b->total);
    if (b->edge_count >= b->edge_cap) {
        CgEdge *next = (CgEdge *)arena_grow_array(
            b->arena, b->edges, b->edge_count, &b->edge_cap,
            sizeof(CgEdge), RAIN_TOKEN_HARD_MAX);
        if (next == NULL) {
            b->flags[to] |= mask;
            return;
        }
        b->edges = next;
    }
    uint32_t id = b->edge_count++;
    b->edges[id].to = to;
    b->edges[id].next = b->head[from];
    b->edges[id].mask = mask;
    b->head[from] = id;
}

static bool cg_local_push(CgBuild *b, const char *name, bool may_sync) {
    if (b->local_count >= b->local_cap) {
        CgLocal *next = (CgLocal *)arena_grow_array(
            b->arena, b->locals, b->local_count, &b->local_cap,
            sizeof(CgLocal), RAIN_TABLE_HARD_MAX);
        if (next == NULL) { return false; }
        b->locals = next;
    }
    b->locals[b->local_count++] = (CgLocal){name, may_sync};
    return true;
}

static bool cg_is_local(const CgBuild *b, const char *name) {
    for (uint32_t i = b->local_count; i > 0u; i--) {
        if (strcmp(b->locals[i - 1u].name, name) == 0) { return true; }
    }
    return false;
}

static bool cg_local_may_sync(const CgBuild *b, const char *name) {
    for (uint32_t i = b->local_count; i > 0u; i--) {
        if (strcmp(b->locals[i - 1u].name, name) == 0) {
            return b->locals[i - 1u].may_sync;
        }
    }
    return false;
}

static uint32_t cg_param_index(const CgBuild *b, const char *name) {
    if (cg_is_local(b, name)) { return UINT32_MAX; }
    for (uint32_t i = 0u; i < b->cur_param_count && i < 64u; i++) {
        if (b->cur_params[i].type_ref != NULL &&
            type_is_extern_c_fn(b->cur_params[i].type_ref)) {
            continue;
        }
        if (strcmp(b->cur_params[i].name, name) == 0 &&
            (b->cur_params[i].type_ref == NULL || type_is_fn(b->cur_params[i].type_ref))) {
            return i;
        }
    }
    return UINT32_MAX;
}

static bool cg_fn_has_fn_param(const FnDef *fn) {
    for (uint32_t i = 0u; i < fn->param_count && i < 64u; i++) {
        if (fn->params[i].type_ref == NULL || type_is_fn(fn->params[i].type_ref)) {
            return true;
        }
    }
    return false;
}

static void cg_record_callsite(CgBuild *b, uint32_t callee_id, const Expr *e) {
    if (b->site_count >= b->site_cap) {
        CgCallSite *next = (CgCallSite *)arena_grow_array(
            b->arena, b->sites, b->site_count, &b->site_cap,
            sizeof(CgCallSite), RAIN_TOKEN_HARD_MAX);
        if (next == NULL) {
            b->flags[b->cur_node] |= CG_SYNC;
            return;
        }
        b->sites = next;
    }
    b->sites[b->site_count++] = (CgCallSite){b->cur_node, callee_id, e};
}

static const FnDef *cg_flag_ref(const CgBuild *b, const Expr *e) {
    if (e->kind == EX_FN_REF) {
        return find_fn_def(b->prog, e->u.fn_ref.mod_name, e->u.fn_ref.fn_name);
    }
    if (e->kind == EX_VAR && !cg_is_local(b, e->u.var_name) &&
        cg_param_index(b, e->u.var_name) == UINT32_MAX) {
        const FnDef *f = find_fn_def(b->prog, "", e->u.var_name);
        if (f == NULL && b->cur_origin != NULL && b->cur_origin[0] != '\0') {
            f = find_fn_def(b->prog, b->cur_origin, e->u.var_name);
        }
        return f;
    }
    if (e->kind == EX_FIELD && e->u.field.base->kind == EX_TYPE_ARG) {
        return find_fn_def(b->prog, e->u.field.base->u.type_arg_name, e->u.field.field_name);
    }
    return NULL;
}

static bool cg_maybe_fn_init(const CgBuild *b, const Expr *e) {
    if (e->resolved_type != NULL) { return type_is_fn(e->resolved_type); }
    return e->kind == EX_CLOSURE || e->kind == EX_FN_REF ||
           (e->kind == EX_FIELD && e->u.field.base->kind == EX_TYPE_ARG) ||
           (e->kind == EX_VAR &&
            (cg_is_local(b, e->u.var_name) ||
             cg_param_index(b, e->u.var_name) != UINT32_MAX ||
             cg_flag_ref(b, e) != NULL));
}

static void cg_add_closer(CgBuild *b, const char *mod, const char *fn) {
    const FnDef *cfn = find_fn_def(b->prog, mod, fn);
    if (cfn != NULL) {
        cg_add_edge(b, cg_fn_node(b->prog, cfn), b->cur_node, CG_SYNC | CG_SCOPE);
    } else if (mod[0] == '\0' && is_sync_builtin_name(fn)) {
        b->flags[b->cur_node] |= CG_SYNC;
    }
}

static void cg_visit_expr(CgBuild *b, const Expr *e);
static void cg_visit_block(CgBuild *b, Stmt *const *stmts, uint32_t count);

static void cg_visit_params(CgBuild *b, const ParamDef *params, uint32_t n,
                            Stmt *const *body, uint32_t count) {
    uint32_t base = b->local_count;
    for (uint32_t i = 0u; i < n; i++) {
        if (params[i].type_ref != NULL && !type_is_fn(params[i].type_ref)) { continue; }
        if (!cg_local_push(b, params[i].name, true)) {
            b->flags[b->cur_node] |= (CG_SYNC | CG_SCOPE);
            b->local_count = base;
            return;
        }
    }
    cg_visit_block(b, body, count);
    b->local_count = base;
}

static void cg_visit_map_callback(CgBuild *b, const Expr *fe) {
    if (fe->kind == EX_CLOSURE) { return; }
    uint32_t mp = (fe->kind == EX_VAR) ? cg_param_index(b, fe->u.var_name) : UINT32_MAX;
    if (mp < 64u) {
        b->param_sync[b->cur_node] |= (UINT64_C(1) << mp);
    } else {
        const FnDef *ref = cg_flag_ref(b, fe);
        if (ref == NULL) {
            b->flags[b->cur_node] |= CG_SYNC;
        } else {
            cg_add_edge(b, cg_fn_node(b->prog, ref), b->cur_node, CG_SYNC);
        }
    }
}

static void cg_visit_call(CgBuild *b, const Expr *e) {
    const char *c = e->u.call.callee;
    uint32_t pidx = (e->u.call.callee_mod[0] == '\0') ? cg_param_index(b, c) : UINT32_MAX;
    if (pidx < 64u) {
        b->param_sync[b->cur_node] |= (UINT64_C(1) << pidx);
    } else if (e->u.call.is_closure_call) {
        if (e->u.call.closure_is_unsync) { b->flags[b->cur_node] |= CG_SYNC; }
    } else if (e->u.call.callee_mod[0] == '\0' && cg_local_may_sync(b, c)) {
        b->flags[b->cur_node] |= CG_SYNC;
    }
    bool is_me = e->u.call.callee_mod[0] == '\0' &&
                 strcmp(c, "map_err") == 0 && e->u.call.arg_count == 2u;
    bool is_mw = e->u.call.callee_mod[0] == '\0' &&
                 (strcmp(c, "map_with") == 0 || strcmp(c, "map_modify") == 0) &&
                 e->u.call.arg_count == 3u;
    if (is_me || is_mw) {
        cg_visit_map_callback(b, e->u.call.args[is_mw ? 2u : 1u].expr);
    }
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        cg_visit_expr(b, e->u.call.args[i].expr);
    }
    const FnDef *callee = find_fn_def(b->prog, e->u.call.callee_mod, c);
    if (callee != NULL) {
        uint32_t cid = cg_fn_node(b->prog, callee);
        cg_add_edge(b, cid, b->cur_node, CG_SYNC | CG_SCOPE);
        if (cg_fn_has_fn_param(callee)) {
            cg_record_callsite(b, cid, e);
        }
        return;
    }
    if (e->u.call.callee_mod[0] != '\0') {
        if (find_trait_def(b->prog, e->u.call.callee_mod) != NULL) {
            for (uint32_t i = 0u; i < b->prog->impl_count; i++) {
                if (strcmp(b->prog->impls[i].trait_name, e->u.call.callee_mod) != 0) { continue; }
                for (uint32_t m = 0u; m < b->prog->impls[i].method_count; m++) {
                    if (strcmp(b->prog->impls[i].methods[m].name, c) == 0) {
                        cg_add_edge(b, b->impl_base[i] + m, b->cur_node, CG_SYNC | CG_SCOPE);
                    }
                }
            }
        }
        return;
    }
    if (is_sync_builtin_name(c)) { b->flags[b->cur_node] |= CG_SYNC; }
    if (is_map_set_keyed_op(c) && e->u.call.arg_count >= 1u &&
        e->u.call.args[0].expr->resolved_type != NULL &&
        e->u.call.args[0].expr->resolved_type->arg0 != NULL) {
        const TypeRef *kt = e->u.call.args[0].expr->resolved_type->arg0;
        while (is_array_type(kt)) { kt = kt->arg0; }
        const FnDef *ef = find_lowered_impl_fn(b->prog, "Eq", kt, "eq");
        const FnDef *hf = find_lowered_impl_fn(b->prog, "Hash", kt, "hash");
        if (ef != NULL) {
            cg_add_edge(b, cg_fn_node(b->prog, ef), b->cur_node, CG_SYNC | CG_SCOPE);
        }
        if (hf != NULL) {
            cg_add_edge(b, cg_fn_node(b->prog, hf), b->cur_node, CG_SYNC | CG_SCOPE);
        }
    }
}

static void cg_visit_ctrl_expr(CgBuild *b, const Expr *e) {
    if (e->kind == EX_WHEN) {
        b->flags[b->cur_node] |= CG_SYNC;
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            cg_visit_block(b, e->u.when_ex.arms[a].body, e->u.when_ex.arms[a].body_count);
        }
        return;
    }
    if (e->kind == EX_ISOLATE) {
        cg_visit_block(b, e->u.isolate_ex.body, e->u.isolate_ex.body_count);
        return;
    }
    if ((e->kind == EX_IF || e->kind == EX_MATCH) && e->u.branch_stmt != NULL) {
        Stmt *bs = e->u.branch_stmt;
        cg_visit_block(b, &bs, 1u);
        return;
    }
    if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        cg_visit_params(b, e->u.closure->params, e->u.closure->param_count,
                        e->u.closure->body, e->u.closure->body_count);
        return;
    }
    if (e->kind == EX_CALL) { cg_visit_call(b, e); }
}

static void cg_visit_expr(CgBuild *b, const Expr *e) {
    if (e == NULL) { return; }
    const FnDef *sref = cg_flag_ref(b, e);
    if (sref != NULL) {
        cg_add_edge(b, cg_fn_node(b->prog, sref), b->cur_node, CG_SCOPE);
    }
    if (e->kind == EX_FIELD) { cg_visit_expr(b, e->u.field.base); return; }
    if (e->kind == EX_INDEX) {
        cg_visit_expr(b, e->u.index_expr.base);
        cg_visit_expr(b, e->u.index_expr.index);
        return;
    }
    if (e->kind == EX_SUBSLICE) {
        cg_visit_expr(b, e->u.subslice.base);
        cg_visit_expr(b, e->u.subslice.start);
        cg_visit_expr(b, e->u.subslice.end);
        return;
    }
    if (e->kind == EX_UNARY) { cg_visit_expr(b, e->u.unary.operand); return; }
    if (e->kind == EX_BINARY) {
        cg_visit_expr(b, e->u.binary.lhs);
        cg_visit_expr(b, e->u.binary.rhs);
        return;
    }
    if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        cg_visit_expr(b, e->u.wrap.inner);
        return;
    }
    if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            cg_visit_expr(b, e->u.slit.inits[i].value);
        }
        return;
    }
    if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            cg_visit_expr(b, e->u.elit.args[i]);
        }
        return;
    }
    if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            cg_visit_expr(b, e->u.array_lit.elems[i]);
        }
        return;
    }
    if (e->kind == EX_ARRAY_REPEAT) {
        cg_visit_expr(b, e->u.array_repeat.value);
        cg_visit_expr(b, e->u.array_repeat.count_expr);
        return;
    }
    cg_visit_ctrl_expr(b, e);
}

static void cg_visit_stmt_extra(CgBuild *b, const Stmt *st) {
    if (st->kind == ST_WITH_COWN) {
        cg_visit_expr(b, st->u.with_cown_st.init);
        if (st->u.with_cown_st.has_close) {
            cg_add_closer(b, st->u.with_cown_st.close_mod, st->u.with_cown_st.close_fn);
        }
        cg_visit_block(b, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
        return;
    }
    if (st->kind == ST_WITH) {
        cg_visit_expr(b, st->u.with_st.init);
        cg_add_closer(b, st->u.with_st.close_mod, st->u.with_st.close_fn);
        cg_visit_block(b, st->u.with_st.body, st->u.with_st.body_count);
        return;
    }
    if (st->kind == ST_MATCH) {
        cg_visit_expr(b, st->u.match_st.scrutinee);
        for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
            cg_visit_block(b, st->u.match_st.arms[a].body, st->u.match_st.arms[a].body_count);
        }
        return;
    }
    if (st->kind == ST_DEFER) {
        cg_add_closer(b, st->u.defer_st.close_mod, st->u.defer_st.close_fn);
        return;
    }
    if (st->kind == ST_HANDLE) {
        cg_visit_block(b, st->u.handle_st.body, st->u.handle_st.body_count);
    }
}

static void cg_visit_stmt(CgBuild *b, const Stmt *st) {
    if (st->kind == ST_SCOPE || st->kind == ST_SPAWN) {
        b->flags[b->cur_node] |= (CG_SYNC | CG_SCOPE);
        return;
    }
    if (st->kind == ST_WHEN) {
        b->flags[b->cur_node] |= CG_SYNC;
        for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
            cg_visit_block(b, st->u.when_st.arms[a].body, st->u.when_st.arms[a].body_count);
        }
        return;
    }
    if (st->kind == ST_LET) { cg_visit_expr(b, st->u.let_st.init); return; }
    if (st->kind == ST_UNPACK) { cg_visit_expr(b, st->u.unpack_st.init); return; }
    if (st->kind == ST_ASSIGN) {
        cg_visit_expr(b, st->u.assign_st.lhs);
        cg_visit_expr(b, st->u.assign_st.value);
        return;
    }
    if (st->kind == ST_DISCARD) { cg_visit_expr(b, st->u.discard_st.value); return; }
    if (st->kind == ST_RETURN) { cg_visit_expr(b, st->u.ret_st.value); return; }
    if (st->kind == ST_YIELD) { cg_visit_expr(b, st->u.yield_st.value); return; }
    if (st->kind == ST_CALL) { cg_visit_expr(b, st->u.call_st.call_expr); return; }
    if (st->kind == ST_IF) {
        cg_visit_expr(b, st->u.if_st.cond);
        cg_visit_block(b, st->u.if_st.then_stmts, st->u.if_st.then_count);
        cg_visit_block(b, st->u.if_st.else_stmts, st->u.if_st.else_count);
        return;
    }
    if (st->kind == ST_WHILE) {
        cg_visit_expr(b, st->u.while_st.cond);
        cg_visit_block(b, st->u.while_st.body, st->u.while_st.body_count);
        return;
    }
    if (st->kind == ST_FOR_RANGE) {
        cg_visit_expr(b, st->u.for_range_st.start);
        cg_visit_expr(b, st->u.for_range_st.end);
        cg_visit_block(b, st->u.for_range_st.body, st->u.for_range_st.body_count);
        return;
    }
    if (st->kind == ST_FOR_EACH) {
        cg_visit_expr(b, st->u.for_each_st.iter);
        cg_visit_block(b, st->u.for_each_st.body, st->u.for_each_st.body_count);
        return;
    }
    cg_visit_stmt_extra(b, st);
}

static void cg_visit_block(CgBuild *b, Stmt *const *stmts, uint32_t count) {
    uint32_t base = b->local_count;
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        cg_visit_stmt(b, st);
        if (st->kind == ST_LET && cg_maybe_fn_init(b, st->u.let_st.init)) {
            bool ms = true;
            const TypeRef *at = st->u.let_st.annot_type;
            const Expr *in = st->u.let_st.init;
            const FnDef *ir = cg_flag_ref(b, in);
            if (at != NULL && type_is_fn(at)) {
                ms = fn_sig_is_unsync(at->fn_sig);
            } else if (in->kind == EX_CLOSURE) {
                ms = false;
            } else if (ir != NULL) {
                cg_add_edge(b, cg_fn_node(b->prog, ir), b->cur_node, CG_SYNC | CG_SCOPE);
                ms = cg_fn_has_fn_param(ir);
            }
            if (!cg_local_push(b, st->u.let_st.name, ms)) {
                b->flags[b->cur_node] |= (CG_SYNC | CG_SCOPE);
                break;
            }
        }
    }
    b->local_count = base;
}

static void cg_add_derived_field(CgBuild *b, const char *tr, const TypeRef *ty) {
    while (is_array_type(ty)) { ty = ty->arg0; }
    if (is_storage_width_type(ty)) { return; }
    const char *m = strcmp(tr, "Eq") == 0 ? "eq" : (strcmp(tr, "Hash") == 0 ? "hash" : "cmp");
    const FnDef *fn = find_lowered_impl_fn(b->prog, tr, ty, m);
    if (fn != NULL) {
        cg_add_edge(b, cg_fn_node(b->prog, fn), b->cur_node, CG_SYNC | CG_SCOPE);
    }
}

static void cg_visit_derived(CgBuild *b, const FnDef *fn) {
    const char *tr = fn->derived_trait;
    const StructDef *sd = find_struct_def(b->prog, fn->derived_target);
    if (sd != NULL) {
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            cg_add_derived_field(b, tr, sd->fields[f].type_ref);
        }
    }
    const EnumDef *ed = find_enum_def(b->prog, fn->derived_target);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            const VariantDef *vd = &ed->variants[v];
            for (uint32_t f = 0u; f < vd->field_count; f++) {
                cg_add_derived_field(b, tr, vd->fields[f]);
            }
        }
    }
}

static bool cg_site_step(CgBuild *b, FnDef **nodes) {
    bool changed = false;
    for (uint32_t s = 0u; s < b->site_count; s++) {
        uint32_t u = b->sites[s].caller;
        uint32_t v = b->sites[s].callee;
        uint64_t pmask = b->param_sync[v];
        if (pmask == 0u) { continue; }
        const Expr *e = b->sites[s].call_expr;
        b->cur_params = nodes[u]->params;
        b->cur_param_count = nodes[u]->param_count;
        b->cur_origin = nodes[u]->origin_module;
        b->local_count = 0u;
        for (uint32_t j = 0u; j < e->u.call.arg_count && j < 64u; j++) {
            if ((pmask & (UINT64_C(1) << j)) == 0u) { continue; }
            const Expr *arg = e->u.call.args[j].expr;
            if (arg->kind == EX_CLOSURE) { continue; }
            uint32_t pidx = (arg->kind == EX_VAR) ? cg_param_index(b, arg->u.var_name) : UINT32_MAX;
            if (pidx < 64u) {
                uint64_t bit = UINT64_C(1) << pidx;
                if ((b->param_sync[u] & bit) == 0u) {
                    b->param_sync[u] |= bit;
                    changed = true;
                }
                continue;
            }
            const FnDef *ref = cg_flag_ref(b, arg);
            bool bad = (ref == NULL);
            if (!bad) {
                uint32_t rid = cg_fn_node(b->prog, ref);
                bad = ((b->flags[rid] & CG_SYNC) != 0u || b->param_sync[rid] != 0u);
            } else if (arg->kind != EX_VAR && arg->resolved_type != NULL &&
                       type_is_fn(arg->resolved_type)) {
                bad = fn_sig_is_unsync(arg->resolved_type->fn_sig);
            }
            if (bad && (b->flags[u] & CG_SYNC) == 0u) {
                b->flags[u] |= CG_SYNC;
                changed = true;
            }
        }
    }
    return changed;
}

static void cg_propagate_edges(CgBuild *b) {
    uint32_t qcap = b->total * 2u + 1u;
    uint32_t *q = (uint32_t *)arena_alloc(b->arena, sizeof(uint32_t) * (size_t)qcap);
    uint32_t qh = 0u;
    uint32_t qt = 0u;
    for (uint32_t v = 0u; v < b->total; v++) {
        if (b->flags[v] != 0u) { q[qt++] = v; }
    }
    while (qh < qt) {
        uint32_t v = q[qh++];
        uint8_t fv = b->flags[v];
        for (uint32_t eid = b->head[v]; eid != 0u; eid = b->edges[eid].next) {
            uint32_t to = b->edges[eid].to;
            uint8_t add = (uint8_t)(fv & b->edges[eid].mask);
            if ((b->flags[to] & add) != add) {
                b->flags[to] |= add;
                assert(qt < qcap);
                q[qt++] = to;
            }
        }
    }
}

static void cg_propagate(CgBuild *b, FnDef **nodes) {
    uint32_t pass = 0u;
    for (; pass < 64u; pass++) {
        cg_propagate_edges(b);
        if (!cg_site_step(b, nodes)) { break; }
    }
    if (pass == 64u) {
        for (uint32_t s = 0u; s < b->site_count; s++) {
            if (b->param_sync[b->sites[s].callee] != 0u) {
                b->flags[b->sites[s].caller] |= CG_SYNC;
            }
        }
        cg_propagate_edges(b);
    }
    for (uint32_t v = 0u; v < b->total; v++) {
        nodes[v]->uses_cown_sync = ((b->flags[v] & CG_SYNC) != 0u);
        nodes[v]->uses_scope = ((b->flags[v] & CG_SCOPE) != 0u);
        nodes[v]->param_sync_mask = b->param_sync[v];
    }
}

static uint32_t cg_init_nodes(RainArena *sc, Program *prog, FnDef ***out_nodes,
                              uint32_t **out_impl_base, uint8_t **out_flags) {
    uint32_t total = prog->fn_count;
    uint32_t *ibase = NULL;
    if (prog->impl_count > 0u) {
        ibase = (uint32_t *)arena_alloc(sc, sizeof(uint32_t) * (size_t)prog->impl_count);
        for (uint32_t i = 0u; i < prog->impl_count; i++) {
            ibase[i] = total;
            total += prog->impls[i].method_count;
        }
    }
    *out_impl_base = ibase;
    if (total == 0u) { return 0u; }
    FnDef **nodes = (FnDef **)arena_alloc(sc, sizeof(FnDef *) * (size_t)total);
    uint8_t *flags = (uint8_t *)arena_alloc(sc, sizeof(uint8_t) * (size_t)total);
    uint32_t blocking = EFF_NET | EFF_FILES | EFF_FFI | EFF_PROCESS;
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        nodes[i] = &prog->fns[i];
    }
    for (uint32_t i = 0u; i < prog->impl_count; i++) {
        for (uint32_t m = 0u; m < prog->impls[i].method_count; m++) {
            nodes[ibase[i] + m] = &prog->impls[i].methods[m];
        }
    }
    for (uint32_t u = 0u; u < total; u++) {
        bool has_blk = ((nodes[u]->effects & blocking) != 0u);
        if (nodes[u]->is_extern) {
            flags[u] = (uint8_t)((nodes[u]->uses_cown_sync || has_blk ? CG_SYNC : 0u) |
                                 (nodes[u]->uses_scope ? CG_SCOPE : 0u));
        } else {
            flags[u] = has_blk ? CG_SYNC : 0u;
        }
    }
    *out_nodes = nodes;
    *out_flags = flags;
    return total;
}

static void compute_param_escapes(Program *prog);

void compute_sync_callgraph(RainArena *arena, Program *prog) {
    assert(arena != NULL);
    assert(prog != NULL);
    RainArena sc = arena_carve_top(arena, 8u * 1024u * 1024u);
    FnDef **nodes = NULL;
    uint32_t *ibase = NULL;
    uint8_t *flags = NULL;
    uint32_t total = cg_init_nodes(&sc, prog, &nodes, &ibase, &flags);
    if (total > 0u) {
        CgBuild b;
        memset(&b, 0, sizeof(b));
        b.arena = &sc;
        b.prog = prog;
        b.impl_base = ibase;
        b.total = total;
        b.flags = flags;
        b.param_sync = (uint64_t *)arena_alloc(&sc, sizeof(uint64_t) * (size_t)total);
        b.head = (uint32_t *)arena_alloc(&sc, sizeof(uint32_t) * (size_t)total);
        b.edge_cap = total * 4u + 16u;
        if (b.edge_cap > RAIN_TOKEN_HARD_MAX) { b.edge_cap = RAIN_TOKEN_HARD_MAX; }
        b.edges = (CgEdge *)arena_alloc(&sc, sizeof(CgEdge) * (size_t)b.edge_cap);
        b.edge_count = 1u;
        for (uint32_t u = 0u; u < total; u++) {
            if (nodes[u]->is_extern) { continue; }
            b.cur_node = u;
            b.local_count = 0u;
            b.cur_params = nodes[u]->params;
            b.cur_param_count = nodes[u]->param_count;
            b.cur_origin = nodes[u]->origin_module;
            if (nodes[u]->is_derived) {
                cg_visit_derived(&b, nodes[u]);
            } else {
                cg_visit_block(&b, nodes[u]->body, nodes[u]->body_count);
            }
        }
        cg_propagate(&b, nodes);
    }
    arena_release_top(arena, &sc);
    for (uint32_t i = 0u; i < prog->impl_count; i++) {
        const ImplDef *imp = &prog->impls[i];
        for (uint32_t m = 0u; m < imp->method_count; m++) {
            const FnDef *lfn = find_lowered_impl_fn(prog, imp->trait_name, imp->target_type,
                                                    imp->methods[m].name);
            if (lfn != NULL) {
                prog->impls[i].methods[m].uses_cown_sync =
                    prog->impls[i].methods[m].uses_cown_sync || lfn->uses_cown_sync;
                prog->impls[i].methods[m].uses_scope =
                    prog->impls[i].methods[m].uses_scope || lfn->uses_scope;
            }
        }
    }
    compute_param_escapes(prog);
}

static bool region_param_declared(const char (*rparams)[RAIN_IDENT_LEN_MAX], uint32_t rcount,
                                  const char *reg) {
    if (reg == NULL || strcmp(reg, "static") == 0) { return true; }
    for (uint32_t i = 0u; i < rcount; i++) {
        if (strcmp(rparams[i], reg) == 0) { return true; }
    }
    return false;
}

static void check_decl_wireview_wf(Checker *ck, const TypeRef *ty,
                                   const char (*rparams)[RAIN_IDENT_LEN_MAX],
                                   uint32_t rcount, uint32_t line) {
    if (type_arg_count(ty) != 2u) {
        diag_add(ck->dl, "R303", line, 1u, "WireView requires (WireStruct, r)",
                 "specify wire struct name and region parameter");
        return;
    }
    const StructDef *wsd = find_struct_def(ck->prog, ty->arg0->name);
    if (wsd == NULL || wsd->wire_endian == WIRE_NONE) {
        diag_add(ck->dl, "R303", line, 1u, "WireView target must be a wire(le/be) struct",
                 "declare struct with wire(le) or wire(be)");
    }
    if (!region_param_declared(rparams, rcount, ty->arg1->name)) {
        diag_add(ck->dl, "R101", line, 1u, "undeclared region on WireView",
                 "declare [r] on enclosing struct/fn");
    }
}

static void check_decl_view_struct_wf(Checker *ck, const StructDef *sd, const TypeRef *ty,
                                      const char (*rparams)[RAIN_IDENT_LEN_MAX],
                                      uint32_t rcount, uint32_t line) {
    uint32_t ac = type_arg_count(ty);
    if (ac != sd->region_param_count) {
        diag_add(ck->dl, "R303", line, 1u, "missing or extra region arguments on view struct",
                 "pass every declared region parameter of the struct");
        return;
    }
    for (uint32_t k = 0u; k < ac; k++) {
        if (!region_param_declared(rparams, rcount, type_arg_at(ty, k)->name)) {
            diag_add(ck->dl, "R101", line, 1u, "undeclared region argument on view struct",
                     "declare region parameter [r] on enclosing struct/fn");
        }
    }
}

static void check_decl_named_type_wf(Checker *ck, const TypeRef *ty, uint32_t ac,
                                     const char (*rparams)[RAIN_IDENT_LEN_MAX], uint32_t rcount,
                                     uint32_t line) {
    bool is_prim = strcmp(ty->name, "Int") == 0 || strcmp(ty->name, "Float64") == 0 ||
                   strcmp(ty->name, "Bool") == 0 ||
                   strcmp(ty->name, "Unit") == 0 || strcmp(ty->name, "Bytes") == 0 ||
                   strcmp(ty->name, "ByteBuf") == 0 || strcmp(ty->name, "TcpListener") == 0 ||
                   strcmp(ty->name, "TcpStream") == 0 || strcmp(ty->name, "File") == 0 ||
                   strcmp(ty->name, "UdpSocket") == 0 || strcmp(ty->name, "UdpPacket") == 0 ||
                   strcmp(ty->name, "Dir") == 0 || strcmp(ty->name, "UnixListener") == 0 ||
                   strcmp(ty->name, "UnixStream") == 0 || strcmp(ty->name, "FileStat") == 0;
    const StructDef *sd = find_struct_def(ck->prog, ty->name);
    const EnumDef *ed = find_enum_def(ck->prog, ty->name);
    if (!is_prim && sd == NULL && ed == NULL) {
        diag_add(ck->dl, "R307", line, 1u, "unknown type name in declaration",
                 "declare struct or enum before referencing it");
        return;
    }
    if (sd != NULL && sd->kind == SK_EXTERN && sd->field_count == 0u) {
        diag_add(ck->dl, "R502", line, 1u,
                 "empty opaque extern struct cannot be used by value",
                 "wrap opaque C tag struct in ExternPtr(Tag)");
        return;
    }
    if (sd != NULL && sd->region_param_count > 0u) {
        check_decl_view_struct_wf(ck, sd, ty, rparams, rcount, line);
        return;
    }
    if (ac > 0u) {
        diag_add(ck->dl, "R303", line, 1u, "unexpected type arguments on concrete type",
                 "remove (...) arguments from non-generic type");
    }
}

static bool compound_inline_bytes_ok(const Program *prog, const TypeRef *ty, uint32_t depth,
                                     uint64_t *out_bytes);

static bool array_inline_bytes_ok(const Program *prog, const TypeRef *ty, uint32_t depth,
                                  uint64_t *out_bytes) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (is_array_type(ty)) {
        uint32_t len = 0u;
        if (!array_type_has_len(ty, &len) || len == 0u || len > RAIN_ARRAY_LEN_MAX) {
            return false;
        }
        uint64_t elem_b = 0u;
        if (!array_inline_bytes_ok(prog, ty->arg0, depth + 1u, &elem_b)) { return false; }
        if (elem_b > (uint64_t)RAIN_ARRAY_BYTES_MAX / (uint64_t)len) { return false; }
        *out_bytes = elem_b * (uint64_t)len;
        return *out_bytes <= (uint64_t)RAIN_ARRAY_BYTES_MAX;
    }
    StorageWidth sw = wire_field_storage_width(ty);
    if (sw != SW_NONE) {
        *out_bytes = (uint64_t)storage_width_bytes(sw);
        return true;
    }
    if (strcmp(ty->name, "Bool") == 0 || strcmp(ty->name, "Unit") == 0) {
        *out_bytes = 1u;
        return true;
    }
    if (strcmp(ty->name, "ExternPtr") == 0 || type_is_extern_c_fn(ty)) {
        *out_bytes = 8u;
        return true;
    }
    if (strcmp(ty->name, "Bytes") == 0 || strcmp(ty->name, "Slice") == 0) {
        *out_bytes = 16u;
        return true;
    }
    if (strcmp(ty->name, "ByteBuf") == 0 || strcmp(ty->name, "List") == 0 ||
        strcmp(ty->name, "Map") == 0 || strcmp(ty->name, "Set") == 0) {
        *out_bytes = 32u;
        return true;
    }
    return compound_inline_bytes_ok(prog, ty, depth, out_bytes);
}

static bool compound_inline_bytes_ok(const Program *prog, const TypeRef *ty, uint32_t depth,
                                     uint64_t *out_bytes) {
    if (strcmp(ty->name, "Result") == 0) {
        uint64_t b0 = 8u, b1 = 8u;
        if (!array_inline_bytes_ok(prog, ty->arg0, depth + 1u, &b0) ||
            !array_inline_bytes_ok(prog, ty->arg1, depth + 1u, &b1)) {
            return false;
        }
        *out_bytes = 8u + (b0 > b1 ? b0 : b1);
        return *out_bytes <= (uint64_t)RAIN_ARRAY_BYTES_MAX;
    }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL) {
        uint64_t sum = 0u;
        for (uint32_t i = 0u; i < sd->field_count; i++) {
            uint64_t fb = 0u;
            if (!array_inline_bytes_ok(prog, sd->fields[i].type_ref, depth + 1u, &fb)) {
                return false;
            }
            sum += fb;
            if (sum > (uint64_t)RAIN_ARRAY_BYTES_MAX) { return false; }
        }
        *out_bytes = sum > 0u ? sum : 1u;
        return true;
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        uint64_t mx = 0u;
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            uint64_t vs = 0u;
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                uint64_t fb = 0u;
                if (!array_inline_bytes_ok(prog, ed->variants[v].fields[f], depth + 1u, &fb)) {
                    return false;
                }
                vs += fb;
                if (vs > (uint64_t)RAIN_ARRAY_BYTES_MAX) { return false; }
            }
            if (vs > mx) { mx = vs; }
        }
        *out_bytes = 8u + mx;
        return *out_bytes <= (uint64_t)RAIN_ARRAY_BYTES_MAX;
    }
    *out_bytes = 16u;
    return true;
}

static void check_decl_type_wf(Checker *ck, const TypeRef *ty,
                               const char (*rparams)[RAIN_IDENT_LEN_MAX], uint32_t rcount,
                               bool allow_cown_reg, uint32_t line, uint32_t depth);

static void check_decl_array_wf(Checker *ck, const TypeRef *ty, uint32_t line, uint32_t depth) {
    uint32_t alen = 0u;
    bool ok_len = array_type_has_len(ty, &alen) && alen >= 1u && alen <= RAIN_ARRAY_LEN_MAX;
    if (!ok_len) {
        diag_add(ck->dl, "R303", line, 1u,
                 "fixed array length must be between 1 and 65536", "use 1 <= N <= 65536");
    }
    if (type_forbidden_in_container(ck->prog, ty->arg0)) {
        diag_add(ck->dl, "R303", line, 1u,
                 "fixed array element type cannot be linear or region-borrowed",
                 "store Free or Owned types without region borrows in [T; N]");
        return;
    }
    check_decl_type_wf(ck, ty->arg0, NULL, 0u, false, line, depth + 1u);
    if (ok_len) {
        uint64_t bytes = 0u;
        if (!array_inline_bytes_ok(ck->prog, ty, 0u, &bytes)) {
            diag_add(ck->dl, "R311", line, 1u,
                     "fixed array exceeds 1 MiB inline byte limit", "keep [T; N] <= 1 MiB");
        }
    }
}

static void check_decl_handle_wf(Checker *ck, const TypeRef *ty, uint32_t ac,
                                 const char (*rparams)[RAIN_IDENT_LEN_MAX], uint32_t rcount,
                                 uint32_t line, uint32_t depth) {
    if (ac != 2u) {
        diag_add(ck->dl, "R303", line, 1u, "Handle/PoolHandle requires (T, r)",
                 "specify element type and region parameter");
        return;
    }
    check_decl_type_wf(ck, ty->arg0, rparams, rcount, false, line, depth + 1u);
    if (strcmp(ty->arg1->name, "static") == 0 ||
        !region_param_declared(rparams, rcount, ty->arg1->name)) {
        diag_add(ck->dl, "R101", line, 1u, "undeclared or forbidden region on Handle",
                 "declare [r] on enclosing struct/fn");
    }
}

static void check_decl_map_set_wf(Checker *ck, const TypeRef *ty, uint32_t ac,
                                  uint32_t line, uint32_t depth) {
    bool is_map = strcmp(ty->name, "Map") == 0;
    uint32_t need = is_map ? 2u : 1u;
    if (ac != need || ty->arg0 == NULL || (is_map && ty->arg1 == NULL)) {
        diag_add(ck->dl, "R303", line, 1u,
                 is_map ? "Map requires (KeyType, ValType)" : "Set requires (KeyType)",
                 is_map ? "write Map(K, V)" : "write Set(K)");
        return;
    }
    if (type_forbidden_in_container(ck->prog, ty->arg0) ||
        (is_map && type_forbidden_in_container(ck->prog, ty->arg1))) {
        diag_add(ck->dl, "R303", line, 1u,
                 "Map/Set key or value cannot be linear or region-borrowed",
                 "store value or owned types without region borrows");
        return;
    }
    check_decl_type_wf(ck, ty->arg0, NULL, 0u, false, line, depth + 1u);
    if (is_map) {
        check_decl_type_wf(ck, ty->arg1, NULL, 0u, false, line, depth + 1u);
    }
    if (!type_implements_trait(ck->prog, "Eq", ty->arg0) ||
        !type_implements_trait(ck->prog, "Hash", ty->arg0)) {
        diag_add(ck->dl, "R315", line, 1u,
                 "Map/Set key type must implement both Eq and Hash",
                 "add 'impl Eq for Key' and 'impl Hash for Key'");
    }
}

static void check_decl_extern_ptr_wf(Checker *ck, const TypeRef *ty, uint32_t ac, uint32_t line) {
    if (ac != 1u || ty->arg0 == NULL) {
        diag_add(ck->dl, "R303", line, 1u, "ExternPtr requires 1 struct tag ExternPtr(Tag)",
                 "write ExternPtr(Tag) where Tag is a declared struct");
        return;
    }
    if (ty->arg0->fn_sig != NULL || is_array_type(ty->arg0) || type_arg_count(ty->arg0) != 0u) {
        diag_add(ck->dl, "R502", line, 1u,
                 "ExternPtr(Tag) requires a non-generic, non-region declared struct Tag",
                 "declare 'extern struct Tag {}' and write ExternPtr(Tag)");
        return;
    }
    const StructDef *tsd = find_struct_def(ck->prog, ty->arg0->name);
    if (tsd == NULL || tsd->kind != SK_EXTERN ||
        tsd->type_param_count > 0u || tsd->region_param_count > 0u) {
        diag_add(ck->dl, "R502", line, 1u,
                 "ExternPtr(Tag) requires a non-generic, non-region extern struct Tag",
                 "declare 'extern struct Tag {}' and write ExternPtr(Tag)");
    }
}

static void check_decl_fn_type_wf(Checker *ck, const TypeRef *ty,
                                  const char (*rparams)[RAIN_IDENT_LEN_MAX], uint32_t rcount,
                                  bool allow_cown_reg, uint32_t line, uint32_t depth) {
    const FnTypeSig *sig = ty->fn_sig;
    for (uint32_t i = 0u; i < sig->param_count; i++) {
        check_decl_type_wf(ck, sig->param_types[i], rparams, rcount,
                           allow_cown_reg, line, depth + 1u);
        if (sig->is_extern_c && !is_c_abi_value_type(ck->prog, sig->param_types[i], false, 0u)) {
            diag_add(ck->dl, "R502", line, 1u,
                     "parameter type cannot cross extern \"C\" fn ABI boundary",
                     "use C-ABI scalars, ExternPtr(Tag), non-empty extern struct, "
                     "or extern \"C\" fn(...)");
        }
    }
    check_decl_type_wf(ck, sig->ret_type, rparams, rcount, false, line, depth + 1u);
    if (sig->is_extern_c && !type_eq(sig->ret_type, &TY_UNIT) &&
        !is_c_abi_value_type(ck->prog, sig->ret_type, false, 0u)) {
        diag_add(ck->dl, "R502", line, 1u,
                 "return type cannot cross extern \"C\" fn ABI boundary",
                 "return Unit (void), a C-ABI scalar, ExternPtr(Tag), non-empty extern struct, "
                 "or extern \"C\" fn(...)");
    }
}

static void check_decl_container_wf(Checker *ck, const TypeRef *ty, uint32_t ac,
                                    uint32_t line, uint32_t depth) {
    if (ac != 1u || ty->arg0 == NULL || type_forbidden_in_container(ck->prog, ty->arg0)) {
        diag_add(ck->dl, "R303", line, 1u,
                 "container element type cannot be linear or region-borrowed",
                 "store value or owned types without region borrows");
    } else {
        check_decl_type_wf(ck, ty->arg0, NULL, 0u, false, line, depth + 1u);
    }
}

static void check_decl_type_wf(Checker *ck, const TypeRef *ty,
                               const char (*rparams)[RAIN_IDENT_LEN_MAX], uint32_t rcount,
                               bool allow_cown_reg, uint32_t line, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (ty->fn_sig != NULL) {
        check_decl_fn_type_wf(ck, ty, rparams, rcount, allow_cown_reg, line, depth);
        return;
    }
    if (is_array_type(ty)) {
        check_decl_array_wf(ck, ty, line, depth);
        return;
    }
    if (is_storage_width_type(ty)) { return; }
    uint32_t ac = type_arg_count(ty);
    if (strcmp(ty->name, "ExternPtr") == 0) {
        check_decl_extern_ptr_wf(ck, ty, ac, line);
        return;
    }
    if (strcmp(ty->name, "Slice") == 0) {
        if (ac != 1u) {
            diag_add(ck->dl, "R303", line, 1u, "Slice requires region parameter Slice(r)",
                     "specify Slice(r) or Slice(static)");
        } else if (!region_param_declared(rparams, rcount, ty->arg0->name)) {
            diag_add(ck->dl, "R101", line, 1u, "undeclared or forbidden region on Slice",
                     "declare [r] on enclosing struct/fn or use owned Bytes");
        }
        return;
    }
    if (strcmp(ty->name, "WireView") == 0) {
        check_decl_wireview_wf(ck, ty, rparams, rcount, line);
        return;
    }
    if (strcmp(ty->name, "Handle") == 0 || strcmp(ty->name, "PoolHandle") == 0) {
        check_decl_handle_wf(ck, ty, ac, rparams, rcount, line, depth);
        return;
    }
    if (strcmp(ty->name, "Cown") == 0) {
        check_decl_type_wf(ck, ty->arg0, NULL, 0u, false, line, depth + 1u);
        if (ty->arg1 != NULL && (!allow_cown_reg || strcmp(ty->arg1->name, "static") == 0 ||
            !region_param_declared(rparams, rcount, ty->arg1->name))) {
            diag_add(ck->dl, "R101", line, 1u, "scoped Cown(T, r) cannot appear in this type",
                     "use unregioned Cown(T) or keep scoped cown local");
        }
        return;
    }
    if (strcmp(ty->name, "Map") == 0 || strcmp(ty->name, "Set") == 0) {
        check_decl_map_set_wf(ck, ty, ac, line, depth);
        return;
    }
    if (strcmp(ty->name, "List") == 0 || strcmp(ty->name, "Arena") == 0 ||
        strcmp(ty->name, "FrozenArena") == 0 || strcmp(ty->name, "Pool") == 0) {
        check_decl_container_wf(ck, ty, ac, line, depth);
        return;
    }
    if (strcmp(ty->name, "Result") == 0) {
        if (ac != 2u) {
            diag_add(ck->dl, "R303", line, 1u, "Result requires (OkType, ErrType)", "Result(T, E)");
            return;
        }
        check_decl_type_wf(ck, ty->arg0, rparams, rcount, allow_cown_reg, line, depth + 1u);
        check_decl_type_wf(ck, ty->arg1, rparams, rcount, allow_cown_reg, line, depth + 1u);
        return;
    }
    check_decl_named_type_wf(ck, ty, ac, rparams, rcount, line);
}

void check_decl_type_wf_in_fn(Checker *ck, const TypeRef *ty, uint32_t line) {
    assert(ck != NULL);
    if (ty == NULL) { return; }
    const char (*rp)[RAIN_IDENT_LEN_MAX] = ck->cur_fn != NULL ? ck->cur_fn->region_params : NULL;
    uint32_t rc = ck->cur_fn != NULL ? ck->cur_fn->region_param_count : 0u;
    check_decl_type_wf(ck, ty, rp, rc, true, line, 0u);
}

static bool type_reaches_by_val(const Program *prog, const char *target, const TypeRef *ty,
                                uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return false; }
    if (is_array_type(ty)) {
        return type_reaches_by_val(prog, target, ty->arg0, depth + 1u);
    }
    if (strcmp(ty->name, "Result") == 0) {
        return type_reaches_by_val(prog, target, ty->arg0, depth + 1u) ||
               type_reaches_by_val(prog, target, ty->arg1, depth + 1u);
    }
    if (strcmp(ty->name, target) == 0) { return true; }
    const StructDef *sd = find_struct_def(prog, ty->name);
    if (sd != NULL) {
        for (uint32_t f = 0u; f < sd->field_count; f++) {
            if (type_reaches_by_val(prog, target, sd->fields[f].type_ref, depth + 1u)) {
                return true;
            }
        }
        return false;
    }
    const EnumDef *ed = find_enum_def(prog, ty->name);
    if (ed != NULL) {
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                if (type_reaches_by_val(prog, target, ed->variants[v].fields[f], depth + 1u)) {
                    return true;
                }
            }
        }
    }
    return false;
}

static bool is_valid_wire_field_type(const Program *prog, const TypeRef *ft, uint32_t depth) {
    if (ft == NULL || depth >= RAIN_WIRE_DEPTH_MAX) { return false; }
    if (wire_field_storage_width(ft) != SW_NONE) { return true; }
    if (is_array_type(ft)) {
        uint32_t alen = 0u;
        return array_type_has_len(ft, &alen) && alen >= 1u && alen <= RAIN_ARRAY_LEN_MAX &&
               is_valid_wire_field_type(prog, ft->arg0, depth + 1u);
    }
    const StructDef *sub = find_struct_def(prog, ft->name);
    return sub != NULL && sub->wire_endian != WIRE_NONE;
}

static void check_extern_struct_decl(Checker *ck, const StructDef *sd, bool has_cycle) {
    bool bad_field = false;
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        const TypeRef *ft = sd->fields[f].type_ref;
        if (!has_cycle && !is_c_abi_value_type(ck->prog, ft, true, 0u)) {
            bad_field = true;
            diag_add(ck->dl, "R502", sd->fields[f].line, 1u,
                     "extern struct field type cannot cross C-ABI layout boundary",
                     "use exact-width/64-bit scalars, Bool, ExternPtr(Tag), [T; N], "
                     "non-empty extern struct, or extern \"C\" fn(...)");
        }
    }
    if (sd->field_count > 0u && !has_cycle && !bad_field) {
        TypeRef sty = {"", NULL, NULL, {NULL}, 0u, NULL};
        strncpy(sty.name, sd->name, RAIN_IDENT_LEN_MAX - 1u);
        uint64_t bytes = 0u;
        if (!array_inline_bytes_ok(ck->prog, &sty, 0u, &bytes)) {
            diag_add(ck->dl, "R311", sd->line, 1u,
                     "extern struct exceeds 1 MiB inline byte limit",
                     "keep extern struct size <= 1 MiB");
        }
    }
}

static void check_one_struct_decl(Checker *ck, const StructDef *sd) {
    for (uint32_t a = 0u; a < sd->region_param_count; a++) {
        for (uint32_t b = 0u; b < a; b++) {
            if (strcmp(sd->region_params[a], sd->region_params[b]) == 0) {
                diag_add(ck->dl, "R108", sd->line, 1u, "duplicate region parameter on struct",
                         "give each region parameter a distinct name");
            }
        }
    }
    if (sd->wire_endian != WIRE_NONE && sd->region_param_count > 0u) {
        diag_add(ck->dl, "R303", sd->line, 1u,
                 "wire structs cannot have region parameters",
                 "remove [r] from wire(le/be) struct");
    }
    bool has_cycle = false;
    bool has_bad_wire = false;
    for (uint32_t f = 0u; f < sd->field_count; f++) {
        const TypeRef *ft = sd->fields[f].type_ref;
        if (type_reaches_by_val(ck->prog, sd->name, ft, 0u)) {
            has_cycle = true;
            diag_add(ck->dl, sd->wire_endian != WIRE_NONE ? "R311" : "R303",
                     sd->fields[f].line, 1u,
                     "recursive by-value cycle in struct definition",
                     "break cycle using Handle(T, r), PoolHandle(T, r), or List(T)");
            continue;
        }
        if (sd->wire_endian != WIRE_NONE && !is_valid_wire_field_type(ck->prog, ft, 0u)) {
            has_bad_wire = true;
            diag_add(ck->dl, "R303", sd->fields[f].line, 1u,
                     "wire struct fields must be scalar widths (u8..u64, i8..i64, f32, f64),"
                     " fixed wire arrays, or wire structs",
                     "use u8..u64, i8..i64, f32, f64, [T; N], or nested wire struct");
        }
        check_decl_type_wf(ck, ft, sd->region_params,
                           sd->region_param_count, false, sd->fields[f].line, 0u);
    }
    if (sd->wire_endian != WIRE_NONE && !has_cycle && !has_bad_wire) {
        uint32_t wsz = 0u;
        if (!wire_struct_layout_ok(ck->prog, sd, 0u, &wsz)) {
            diag_add(ck->dl, "R311", sd->line, 1u,
                     "wire struct is empty or exceeds max nesting depth (16) or size (1 MiB)",
                     "keep wire structs non-empty, <= 16 levels deep, and <= 1 MiB");
        }
    }
    if (sd->kind == SK_EXTERN) {
        check_extern_struct_decl(ck, sd, has_cycle);
    }
}

static void check_type_decls(Checker *ck) {
    assert(ck != NULL);
    for (uint32_t s = 0u; s < ck->prog->struct_count; s++) {
        check_one_struct_decl(ck, &ck->prog->structs[s]);
    }
    for (uint32_t e = 0u; e < ck->prog->enum_count; e++) {
        const EnumDef *ed = &ck->prog->enums[e];
        for (uint32_t v = 0u; v < ed->variant_count; v++) {
            for (uint32_t f = 0u; f < ed->variants[v].field_count; f++) {
                const TypeRef *vf = ed->variants[v].fields[f];
                if (type_reaches_by_val(ck->prog, ed->name, vf, 0u)) {
                    diag_add(ck->dl, "R303", ed->variants[v].line, 1u,
                             "recursive by-value cycle in enum definition",
                             "break cycle using Handle(T, r), PoolHandle(T, r), or List(T)");
                    continue;
                }
                check_decl_type_wf(ck, vf, NULL, 0u, false, ed->variants[v].line, 0u);
            }
        }
    }
    for (uint32_t i = 0u; i < ck->prog->fn_count; i++) {
        const FnDef *fn = &ck->prog->fns[i];
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            const ParamDef *pd = &fn->params[p];
            if (pd->mode_region[0] != '\0' &&
                !region_param_declared(fn->region_params, fn->region_param_count,
                                       pd->mode_region)) {
                diag_add(ck->dl, "R101", pd->line, 1u, "undeclared region in parameter mode",
                         "declare [r] on function signature");
            }
            check_decl_type_wf(ck, pd->type_ref, fn->region_params, fn->region_param_count,
                               true, pd->line, 0u);
        }
        check_decl_type_wf(ck, fn->ret_type, fn->region_params, fn->region_param_count,
                           false, fn->line, 0u);
        if (fn->is_export) {
            check_export_fn_decl(ck, fn);
        }
    }
}

static void check_one_fn(Checker *ck, FnDef *fn) {
    assert(ck != NULL);
    assert(fn != NULL);
    if (fn->is_extern) {
        if (is_c_ffi_fn(ck->prog, fn)) {
            check_ffi_extern_sig(ck, fn);
        }
        return;
    }
    if (fn->is_derived) { return; }
    ck->cur_fn = fn;
    ck->env_arena.offset_bytes = 0u;
    Env env;
    memset(&env, 0, sizeof(env));
    for (uint32_t p = 0u; p < fn->param_count; p++) {
        VarBind b;
        memset(&b, 0, sizeof(b));
        strncpy(b.name, fn->params[p].name, RAIN_IDENT_LEN_MAX - 1u);
        b.type_ref = fn->params[p].type_ref;
        b.scope_depth = 0u;
        strncpy(b.owner_region_param, fn->params[p].mode_region, RAIN_IDENT_LEN_MAX - 1u);
        b.is_mut = (fn->params[p].mode == MODE_INOUT);
        b.is_linear = (fn->params[p].mode == MODE_TAKE) &&
                      type_is_linear(ck->prog, fn->params[p].type_ref, 0u);
        b.is_free = type_is_free(ck->prog, fn->params[p].type_ref, 0u);
        b.is_ptr_view = type_has_ptr_view(ck->prog, fn->params[p].type_ref, 0u);
        b.is_arena_handle = type_has_arena_handle(ck->prog, fn->params[p].type_ref, 0u);
        b.param_mode = fn->params[p].mode;
        b.is_param = true;
        b.fn_may_capture = type_is_fn(b.type_ref) && !type_is_extern_c_fn(b.type_ref) &&
                           p < 64u && ((fn->param_escape_mask & (UINT64_C(1) << p)) == 0u);
        env_push(ck, &env, b, fn->params[p].line);
    }
    for (uint32_t p = 0u; p < env.count; p++) {
        env.items[p].loans = resolve_borrow_owners(ck, &env, env.items[p].type_ref);
    }
    bool ret = check_block(ck, fn->body, fn->body_count, &env, fn->ret_type, fn->effects, 1u);
    if (!ret) {
        check_unconsumed_from(ck, &env, 0u, fn->line, "function exit");
        if (!type_eq(fn->ret_type, &TY_UNIT)) {
            diag_add(ck->dl, "R311", fn->line, 1u,
                     "non-Unit function may exit without returning a value",
                     "add an explicit return statement on all paths");
        }
    }
    ck->cur_fn = NULL;
}

static void check_post_sync_block(const Program *prog, DiagList *dl, Stmt *const *stmts,
                                  uint32_t count, bool in_when, bool in_iso);

static void check_post_sync_fn(const Program *prog, DiagList *dl, const char *mod,
                               const char *name, uint32_t line, uint32_t col,
                               bool in_when, bool in_iso) {
    const FnDef *cf = find_fn_def(prog, mod, name);
    if (cf != NULL && in_when && cf->uses_cown_sync) {
        diag_add(dl, "R606", line, col,
                 "call inside when transitively uses cown sync via Map/Set key impl",
                 "move call or Map/Set operation outside when block");
    }
    if (cf != NULL && in_iso && cf->uses_scope) {
        diag_add(dl, "R608", line, col,
                 "call inside isolate transitively launches scope via Map/Set key impl",
                 "move call or Map/Set operation outside isolate block");
    }
}

static void check_post_sync_expr(const Program *prog, DiagList *dl, const Expr *e,
                                 bool in_when, bool in_iso);

static void check_post_sync_call(const Program *prog, DiagList *dl, const Expr *e,
                                 bool in_when, bool in_iso) {
    for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
        check_post_sync_expr(prog, dl, e->u.call.args[i].expr, in_when, in_iso);
    }
    check_post_sync_fn(prog, dl, e->u.call.callee_mod, e->u.call.callee,
                       e->line, e->col, in_when, in_iso);
    if (!in_when) { return; }
    const FnDef *cf = find_fn_def(prog, e->u.call.callee_mod, e->u.call.callee);
    if (cf == NULL || cf->param_sync_mask == 0u) { return; }
    for (uint32_t i = 0u; i < e->u.call.arg_count && i < 64u; i++) {
        if ((cf->param_sync_mask & (UINT64_C(1) << i)) == 0u) { continue; }
        const Expr *arg = e->u.call.args[i].expr;
        if (arg->kind == EX_CLOSURE) { continue; }
        bool bad = true;
        if (arg->kind == EX_FN_REF) {
            const FnDef *ref = find_fn_def(prog, arg->u.fn_ref.mod_name, arg->u.fn_ref.fn_name);
            bad = (ref == NULL || ref->uses_cown_sync || ref->param_sync_mask != 0u);
        } else if (arg->kind != EX_VAR && arg->resolved_type != NULL &&
                   type_is_fn(arg->resolved_type)) {
            bad = fn_sig_is_unsync(arg->resolved_type->fn_sig);
        }
        if (bad) {
            diag_add(dl, "R606", e->line, e->col,
                     "callback passed inside when transitively uses cown sync",
                     "pass a non-blocking callback or move the call outside when");
            break;
        }
    }
}

static void check_post_sync_expr(const Program *prog, DiagList *dl, const Expr *e,
                                 bool in_when, bool in_iso) {
    if (e == NULL) { return; }
    if (e->kind == EX_FIELD) { check_post_sync_expr(prog, dl, e->u.field.base, in_when, in_iso); }
    else if (e->kind == EX_INDEX) {
        check_post_sync_expr(prog, dl, e->u.index_expr.base, in_when, in_iso);
        check_post_sync_expr(prog, dl, e->u.index_expr.index, in_when, in_iso);
    } else if (e->kind == EX_SUBSLICE) {
        check_post_sync_expr(prog, dl, e->u.subslice.base, in_when, in_iso);
        check_post_sync_expr(prog, dl, e->u.subslice.start, in_when, in_iso);
        check_post_sync_expr(prog, dl, e->u.subslice.end, in_when, in_iso);
    } else if (e->kind == EX_UNARY) {
        check_post_sync_expr(prog, dl, e->u.unary.operand, in_when, in_iso);
    } else if (e->kind == EX_BINARY) {
        check_post_sync_expr(prog, dl, e->u.binary.lhs, in_when, in_iso);
        check_post_sync_expr(prog, dl, e->u.binary.rhs, in_when, in_iso);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        check_post_sync_expr(prog, dl, e->u.wrap.inner, in_when, in_iso);
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            check_post_sync_expr(prog, dl, e->u.slit.inits[i].value, in_when, in_iso);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            check_post_sync_expr(prog, dl, e->u.elit.args[i], in_when, in_iso);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            check_post_sync_expr(prog, dl, e->u.array_lit.elems[i], in_when, in_iso);
        }
    } else if (e->kind == EX_ARRAY_REPEAT) {
        check_post_sync_expr(prog, dl, e->u.array_repeat.value, in_when, in_iso);
        check_post_sync_expr(prog, dl, e->u.array_repeat.count_expr, in_when, in_iso);
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            check_post_sync_block(prog, dl, e->u.when_ex.arms[a].body,
                                  e->u.when_ex.arms[a].body_count, true, in_iso);
        }
    } else if (e->kind == EX_ISOLATE) {
        check_post_sync_block(prog, dl, e->u.isolate_ex.body,
                              e->u.isolate_ex.body_count, in_when, true);
    } else if ((e->kind == EX_IF || e->kind == EX_MATCH) && e->u.branch_stmt != NULL) {
        Stmt *bs = e->u.branch_stmt;
        check_post_sync_block(prog, dl, &bs, 1u, in_when, in_iso);
    } else if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        check_post_sync_block(prog, dl, e->u.closure->body,
                              e->u.closure->body_count, in_when, in_iso);
    } else if (e->kind == EX_FN_REF) {
        check_post_sync_fn(prog, dl, e->u.fn_ref.mod_name, e->u.fn_ref.fn_name,
                           e->line, e->col, in_when, in_iso);
        if (e->u.fn_ref.sync_required) {
            const FnDef *rf = find_fn_def(prog, e->u.fn_ref.mod_name, e->u.fn_ref.fn_name);
            if (rf != NULL && rf->uses_scope) {
                diag_add(dl, "R608", e->line, e->col,
                         "fn(...) pointer cannot bind function transitively launching scope/spawn",
                         "keep parallel scope/spawn tasks as direct calls");
            } else if (rf != NULL && (rf->uses_cown_sync || rf->param_sync_mask != 0u)) {
                diag_add(dl, "R606", e->line, e->col,
                         "sync fn(...) pointer cannot bind function transitively using cown sync",
                         "annotate fn(...) type with blocking effect or 'with CownSync'");
            }
        }
    } else if (e->kind == EX_CALL) {
        check_post_sync_call(prog, dl, e, in_when, in_iso);
    }
}

static void check_post_sync_stmt_extra(const Program *prog, DiagList *dl, const Stmt *st,
                                       bool in_when, bool in_iso) {
    if (st->kind == ST_WITH) {
        check_post_sync_expr(prog, dl, st->u.with_st.init, in_when, in_iso);
        check_post_sync_fn(prog, dl, st->u.with_st.close_mod, st->u.with_st.close_fn,
                           st->line, st->col, in_when, in_iso);
        check_post_sync_block(prog, dl, st->u.with_st.body, st->u.with_st.body_count,
                              in_when, in_iso);
    } else if (st->kind == ST_WITH_COWN) {
        check_post_sync_expr(prog, dl, st->u.with_cown_st.init, in_when, in_iso);
        if (st->u.with_cown_st.has_close) {
            check_post_sync_fn(prog, dl, st->u.with_cown_st.close_mod,
                               st->u.with_cown_st.close_fn, st->line, st->col, in_when, in_iso);
        }
        check_post_sync_block(prog, dl, st->u.with_cown_st.body, st->u.with_cown_st.body_count,
                              in_when, in_iso);
    } else if (st->kind == ST_DEFER) {
        check_post_sync_fn(prog, dl, st->u.defer_st.close_mod, st->u.defer_st.close_fn,
                           st->line, st->col, in_when, in_iso);
    } else if (st->kind == ST_WHEN) {
        for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
            check_post_sync_block(prog, dl, st->u.when_st.arms[a].body,
                                  st->u.when_st.arms[a].body_count, true, in_iso);
        }
    } else if (st->kind == ST_SCOPE) {
        check_post_sync_block(prog, dl, st->u.scope_st.body, st->u.scope_st.body_count,
                              in_when, in_iso);
    } else if (st->kind == ST_SPAWN) {
        check_post_sync_block(prog, dl, st->u.spawn_st->body, st->u.spawn_st->body_count,
                              in_when, in_iso);
    } else if (st->kind == ST_HANDLE) {
        check_post_sync_block(prog, dl, st->u.handle_st.body, st->u.handle_st.body_count,
                              in_when, in_iso);
    }
}

static void check_post_sync_block(const Program *prog, DiagList *dl, Stmt *const *stmts,
                                  uint32_t count, bool in_when, bool in_iso) {
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        if (st->kind == ST_LET) {
            check_post_sync_expr(prog, dl, st->u.let_st.init, in_when, in_iso);
        } else if (st->kind == ST_UNPACK) {
            check_post_sync_expr(prog, dl, st->u.unpack_st.init, in_when, in_iso);
        } else if (st->kind == ST_ASSIGN) {
            check_post_sync_expr(prog, dl, st->u.assign_st.lhs, in_when, in_iso);
            check_post_sync_expr(prog, dl, st->u.assign_st.value, in_when, in_iso);
        } else if (st->kind == ST_DISCARD) {
            check_post_sync_expr(prog, dl, st->u.discard_st.value, in_when, in_iso);
        } else if (st->kind == ST_RETURN) {
            check_post_sync_expr(prog, dl, st->u.ret_st.value, in_when, in_iso);
        } else if (st->kind == ST_YIELD) {
            check_post_sync_expr(prog, dl, st->u.yield_st.value, in_when, in_iso);
        } else if (st->kind == ST_CALL) {
            check_post_sync_expr(prog, dl, st->u.call_st.call_expr, in_when, in_iso);
        } else if (st->kind == ST_IF) {
            check_post_sync_expr(prog, dl, st->u.if_st.cond, in_when, in_iso);
            check_post_sync_block(prog, dl, st->u.if_st.then_stmts, st->u.if_st.then_count,
                                  in_when, in_iso);
            check_post_sync_block(prog, dl, st->u.if_st.else_stmts, st->u.if_st.else_count,
                                  in_when, in_iso);
        } else if (st->kind == ST_WHILE) {
            check_post_sync_expr(prog, dl, st->u.while_st.cond, in_when, in_iso);
            check_post_sync_block(prog, dl, st->u.while_st.body, st->u.while_st.body_count,
                                  in_when, in_iso);
        } else if (st->kind == ST_FOR_RANGE) {
            check_post_sync_expr(prog, dl, st->u.for_range_st.start, in_when, in_iso);
            check_post_sync_expr(prog, dl, st->u.for_range_st.end, in_when, in_iso);
            check_post_sync_block(prog, dl, st->u.for_range_st.body,
                                  st->u.for_range_st.body_count, in_when, in_iso);
        } else if (st->kind == ST_FOR_EACH) {
            check_post_sync_expr(prog, dl, st->u.for_each_st.iter, in_when, in_iso);
            check_post_sync_block(prog, dl, st->u.for_each_st.body,
                                  st->u.for_each_st.body_count, in_when, in_iso);
        } else if (st->kind == ST_MATCH) {
            check_post_sync_expr(prog, dl, st->u.match_st.scrutinee, in_when, in_iso);
            for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
                check_post_sync_block(prog, dl, st->u.match_st.arms[a].body,
                                      st->u.match_st.arms[a].body_count, in_when, in_iso);
            }
        } else {
            check_post_sync_stmt_extra(prog, dl, st, in_when, in_iso);
        }
    }
}

static void verify_post_sync_callgraph(RainArena *arena, Program *prog, DiagList *dl) {
    if (dl->count != 0u || prog->fn_count == 0u) { return; }
    RainArena sc = arena_carve_top(arena, 2u * 1024u * 1024u);
    bool *prev_sync = (bool *)arena_alloc(&sc, sizeof(bool) * (size_t)prog->fn_count);
    bool *prev_scope = (bool *)arena_alloc(&sc, sizeof(bool) * (size_t)prog->fn_count);
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        prev_sync[i] = prog->fns[i].uses_cown_sync;
        prev_scope[i] = prog->fns[i].uses_scope;
    }
    compute_sync_callgraph(arena, prog);
    bool gained = false;
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if ((!prev_sync[i] && prog->fns[i].uses_cown_sync) ||
            (!prev_scope[i] && prog->fns[i].uses_scope)) {
            gained = true;
            break;
        }
    }
    arena_release_top(arena, &sc);
    if (!gained) { return; }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (!prog->fns[i].is_extern) {
            check_post_sync_block(prog, dl, prog->fns[i].body, prog->fns[i].body_count,
                                  false, false);
        }
    }
    for (uint32_t t = 0u; t < prog->test_count; t++) {
        check_post_sync_block(prog, dl, prog->tests[t].body, prog->tests[t].body_count,
                              false, false);
    }
}

TypeRef *coerce_type_arg_expr(RainArena *arena, const Program *prog, Expr *e, uint32_t depth) {
    assert(arena != NULL);
    assert(prog != NULL);
    if (e == NULL || depth >= RAIN_AST_DEPTH_MAX) { return NULL; }
    if (e->kind == EX_TYPE_ARG) {
        if (e->type_arg_ref != NULL) { return e->type_arg_ref; }
        TypeRef *tr = type_make(arena, e->u.type_arg_name, NULL, NULL);
        e->type_arg_ref = tr;
        return tr;
    }
    if (e->kind == EX_VAR && storage_width_by_name(e->u.var_name) != SW_NONE) {
        TypeRef *tr = type_make(arena, e->u.var_name, NULL, NULL);
        e->kind = EX_TYPE_ARG;
        memset(&e->u, 0, sizeof(e->u));
        strncpy(e->u.type_arg_name, tr->name, RAIN_IDENT_LEN_MAX - 1u);
        e->type_arg_ref = tr;
        return tr;
    }
    if (e->kind == EX_ARRAY_REPEAT) {
        TypeRef *elem = coerce_type_arg_expr(arena, prog, e->u.array_repeat.value, depth + 1u);
        if (elem == NULL) { return NULL; }
        rain_i128 len = 0;
        TypeRef *tr = NULL;
        if (eval_const_i128(prog, e->u.array_repeat.count_expr, &len)) {
            uint32_t ul = (len >= 1 && len <= (rain_i128)RAIN_ARRAY_LEN_MAX) ? (uint32_t)len : 0u;
            tr = type_make_array(arena, elem, ul, true, NULL);
        } else if (e->u.array_repeat.count_expr->kind == EX_TYPE_ARG) {
            tr = type_make_array(arena, elem, 0u, false,
                                 e->u.array_repeat.count_expr->u.type_arg_name);
        } else {
            tr = type_make_array(arena, elem, 0u, true, NULL);
        }
        e->kind = EX_TYPE_ARG;
        memset(&e->u, 0, sizeof(e->u));
        strncpy(e->u.type_arg_name, "__Array", RAIN_IDENT_LEN_MAX - 1u);
        e->type_arg_ref = tr;
        return tr;
    }
    return NULL;
}

typedef struct {
    const Program *prog;
    DiagList *dl;
    const char (*tparams)[RAIN_IDENT_LEN_MAX];
    uint32_t tcount;
} EarlyArrayCtx;

static void resolve_early_type(EarlyArrayCtx *ctx, TypeRef *ty, uint32_t line, uint32_t depth) {
    if (ty == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (ty->fn_sig != NULL) {
        for (uint32_t i = 0u; i < ty->fn_sig->param_count; i++) {
            resolve_early_type(ctx, ty->fn_sig->param_types[i], line, depth + 1u);
        }
        resolve_early_type(ctx, ty->fn_sig->ret_type, line, depth + 1u);
        return;
    }
    if (is_array_type(ty)) {
        resolve_early_type(ctx, ty->arg0, line, depth + 1u);
        uint32_t alen = 0u;
        if (!array_type_has_len(ty, &alen)) {
            const char *cname = ty->arg1->name;
            bool is_tp = false;
            for (uint32_t i = 0u; i < ctx->tcount; i++) {
                if (strcmp(ctx->tparams[i], cname) == 0) { is_tp = true; break; }
            }
            const ConstDef *cd = is_tp ? NULL : find_const_def(ctx->prog, cname);
            if (is_tp) {
                diag_add(ctx->dl, "R303", line, 1u,
                         "type parameter cannot be used as fixed array length",
                         "use an integer literal or integer const for N in [T; N]");
                strcpy(ty->arg1->name, "1");
            } else if (cd == NULL || !is_int_scalar_type(cd->type_ref) || !cd->has_const_val) {
                diag_add(ctx->dl, "R303", line, 1u,
                         "array length constant must be an in-range integer const",
                         "declare 'const N: Int = ...' before using [T; N]");
                strcpy(ty->arg1->name, "1");
            } else if (cd->int_val < 1 || cd->int_val > (rain_i128)RAIN_ARRAY_LEN_MAX) {
                diag_add(ctx->dl, "R303", line, 1u,
                         "fixed array length must be between 1 and 65536", "use 1 <= N <= 65536");
                strcpy(ty->arg1->name, "1");
            } else {
                snprintf(ty->arg1->name, RAIN_IDENT_LEN_MAX, "%u", (uint32_t)cd->int_val);
            }
        }
        return;
    }
    for (uint32_t i = 0u; i < type_arg_count(ty); i++) {
        resolve_early_type(ctx, type_arg_at(ty, i), line, depth + 1u);
    }
}

static void resolve_early_block(EarlyArrayCtx *ctx, Stmt *const *stmts, uint32_t count);

static void resolve_early_expr(EarlyArrayCtx *ctx, Expr *e, uint32_t depth) {
    if (e == NULL || depth >= RAIN_AST_DEPTH_MAX) { return; }
    if (e->type_arg_ref != NULL) { resolve_early_type(ctx, e->type_arg_ref, e->line, 0u); }
    if (e->kind == EX_FIELD) { resolve_early_expr(ctx, e->u.field.base, depth + 1u); }
    else if (e->kind == EX_INDEX) {
        resolve_early_expr(ctx, e->u.index_expr.base, depth + 1u);
        resolve_early_expr(ctx, e->u.index_expr.index, depth + 1u);
    } else if (e->kind == EX_SUBSLICE) {
        resolve_early_expr(ctx, e->u.subslice.base, depth + 1u);
        resolve_early_expr(ctx, e->u.subslice.start, depth + 1u);
        resolve_early_expr(ctx, e->u.subslice.end, depth + 1u);
    } else if (e->kind == EX_UNARY) {
        resolve_early_expr(ctx, e->u.unary.operand, depth + 1u);
    } else if (e->kind == EX_BINARY) {
        resolve_early_expr(ctx, e->u.binary.lhs, depth + 1u);
        resolve_early_expr(ctx, e->u.binary.rhs, depth + 1u);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        resolve_early_expr(ctx, e->u.wrap.inner, depth + 1u);
    } else if (e->kind == EX_CALL) {
        for (uint32_t i = 0u; i < e->u.call.arg_count; i++) {
            resolve_early_expr(ctx, e->u.call.args[i].expr, depth + 1u);
        }
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.type_arg_count; i++) {
            resolve_early_type(ctx, e->u.slit.type_args[i], e->line, 0u);
        }
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            resolve_early_expr(ctx, e->u.slit.inits[i].value, depth + 1u);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.type_arg_count; i++) {
            resolve_early_type(ctx, e->u.elit.type_args[i], e->line, 0u);
        }
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            resolve_early_expr(ctx, e->u.elit.args[i], depth + 1u);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            resolve_early_expr(ctx, e->u.array_lit.elems[i], depth + 1u);
        }
    } else if (e->kind == EX_ARRAY_REPEAT) {
        resolve_early_expr(ctx, e->u.array_repeat.value, depth + 1u);
        resolve_early_expr(ctx, e->u.array_repeat.count_expr, depth + 1u);
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            resolve_early_block(ctx, e->u.when_ex.arms[a].body, e->u.when_ex.arms[a].body_count);
        }
    } else if (e->kind == EX_ISOLATE) {
        resolve_early_block(ctx, e->u.isolate_ex.body, e->u.isolate_ex.body_count);
    } else if ((e->kind == EX_IF || e->kind == EX_MATCH) && e->u.branch_stmt != NULL) {
        Stmt *bs = e->u.branch_stmt;
        resolve_early_block(ctx, &bs, 1u);
    } else if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        for (uint32_t i = 0u; i < e->u.closure->param_count; i++) {
            resolve_early_type(ctx, e->u.closure->params[i].type_ref, e->line, 0u);
        }
        resolve_early_type(ctx, e->u.closure->ret_annot, e->line, 0u);
        resolve_early_block(ctx, e->u.closure->body, e->u.closure->body_count);
    }
}

static void resolve_early_stmt(EarlyArrayCtx *ctx, Stmt *st) {
    if (st == NULL) { return; }
    if (st->kind == ST_LET) {
        resolve_early_type(ctx, st->u.let_st.annot_type, st->line, 0u);
        resolve_early_expr(ctx, st->u.let_st.init, 0u);
    } else if (st->kind == ST_UNPACK) {
        for (uint32_t i = 0u; i < st->u.unpack_st.type_arg_count; i++) {
            resolve_early_type(ctx, st->u.unpack_st.type_args[i], st->line, 0u);
        }
        resolve_early_expr(ctx, st->u.unpack_st.init, 0u);
    } else if (st->kind == ST_ASSIGN) {
        resolve_early_expr(ctx, st->u.assign_st.lhs, 0u);
        resolve_early_expr(ctx, st->u.assign_st.value, 0u);
    } else if (st->kind == ST_DISCARD) { resolve_early_expr(ctx, st->u.discard_st.value, 0u); }
    else if (st->kind == ST_RETURN) { resolve_early_expr(ctx, st->u.ret_st.value, 0u); }
    else if (st->kind == ST_YIELD) { resolve_early_expr(ctx, st->u.yield_st.value, 0u); }
    else if (st->kind == ST_CALL) { resolve_early_expr(ctx, st->u.call_st.call_expr, 0u); }
    else if (st->kind == ST_IF) {
        resolve_early_expr(ctx, st->u.if_st.cond, 0u);
        resolve_early_block(ctx, st->u.if_st.then_stmts, st->u.if_st.then_count);
        resolve_early_block(ctx, st->u.if_st.else_stmts, st->u.if_st.else_count);
    } else if (st->kind == ST_WHILE) {
        resolve_early_expr(ctx, st->u.while_st.cond, 0u);
        resolve_early_block(ctx, st->u.while_st.body, st->u.while_st.body_count);
    } else if (st->kind == ST_FOR_RANGE) {
        resolve_early_expr(ctx, st->u.for_range_st.start, 0u);
        resolve_early_expr(ctx, st->u.for_range_st.end, 0u);
        resolve_early_block(ctx, st->u.for_range_st.body, st->u.for_range_st.body_count);
    } else if (st->kind == ST_FOR_EACH) {
        resolve_early_expr(ctx, st->u.for_each_st.iter, 0u);
        resolve_early_block(ctx, st->u.for_each_st.body, st->u.for_each_st.body_count);
    } else if (st->kind == ST_MATCH) {
        resolve_early_expr(ctx, st->u.match_st.scrutinee, 0u);
        for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
            resolve_early_block(ctx, st->u.match_st.arms[a].body,
                                st->u.match_st.arms[a].body_count);
        }
    } else if (st->kind == ST_WITH) {
        resolve_early_expr(ctx, st->u.with_st.init, 0u);
        resolve_early_block(ctx, st->u.with_st.body, st->u.with_st.body_count);
    } else if (st->kind == ST_WITH_COWN) {
        resolve_early_expr(ctx, st->u.with_cown_st.init, 0u);
        resolve_early_block(ctx, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
    } else if (st->kind == ST_WHEN) {
        for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
            resolve_early_block(ctx, st->u.when_st.arms[a].body, st->u.when_st.arms[a].body_count);
        }
    } else if (st->kind == ST_SCOPE) {
        resolve_early_block(ctx, st->u.scope_st.body, st->u.scope_st.body_count);
    } else if (st->kind == ST_SPAWN) {
        resolve_early_block(ctx, st->u.spawn_st->body, st->u.spawn_st->body_count);
    } else if (st->kind == ST_HANDLE) {
        resolve_early_block(ctx, st->u.handle_st.body, st->u.handle_st.body_count);
    }
}

static void resolve_early_block(EarlyArrayCtx *ctx, Stmt *const *stmts, uint32_t count) {
    for (uint32_t i = 0u; i < count; i++) {
        resolve_early_stmt(ctx, stmts[i]);
    }
}

static void preeval_int_consts(Program *prog) {
    for (uint32_t pass = 0u; pass < prog->const_count; pass++) {
        bool progress = false;
        for (uint32_t i = 0u; i < prog->const_count; i++) {
            ConstDef *cd = &prog->consts[i];
            if (cd->has_const_val || !is_int_scalar_type(cd->type_ref)) { continue; }
            rain_i128 raw = 0;
            if (eval_const_int_typed(prog, cd->init, cd->type_ref, &raw)) {
                cd->int_val = raw;
                cd->has_const_val = true;
                progress = true;
            }
        }
        if (!progress) { break; }
    }
}

void resolve_early_consts_and_arrays(RainArena *arena, Program *prog, DiagList *dl) {
    (void)arena;
    assert(prog != NULL);
    assert(dl != NULL);
    preeval_int_consts(prog);
    EarlyArrayCtx ctx = {prog, dl, NULL, 0u};
    for (uint32_t s = 0u; s < prog->struct_count; s++) {
        if (prog->structs[s].kind == SK_EXTERN &&
            (prog->structs[s].type_param_count > 0u ||
             prog->structs[s].region_param_count > 0u ||
             prog->structs[s].generic_param_count > 0u)) {
            diag_add(dl, "R502", prog->structs[s].line, 1u,
                     "extern struct cannot declare generic type or region parameters",
                     "declare concrete C-ABI fields on extern struct");
        }
        ctx.tparams = prog->structs[s].type_params;
        ctx.tcount = prog->structs[s].type_param_count;
        for (uint32_t f = 0u; f < prog->structs[s].field_count; f++) {
            resolve_early_type(&ctx, prog->structs[s].fields[f].type_ref,
                               prog->structs[s].fields[f].line, 0u);
        }
    }
    for (uint32_t e = 0u; e < prog->enum_count; e++) {
        ctx.tparams = prog->enums[e].type_params;
        ctx.tcount = prog->enums[e].type_param_count;
        for (uint32_t v = 0u; v < prog->enums[e].variant_count; v++) {
            for (uint32_t f = 0u; f < prog->enums[e].variants[v].field_count; f++) {
                resolve_early_type(&ctx, prog->enums[e].variants[v].fields[f],
                                   prog->enums[e].variants[v].line, 0u);
            }
        }
    }
    ctx.tparams = NULL;
    ctx.tcount = 0u;
    for (uint32_t c = 0u; c < prog->const_count; c++) {
        resolve_early_type(&ctx, prog->consts[c].type_ref, prog->consts[c].line, 0u);
        resolve_early_expr(&ctx, prog->consts[c].init, 0u);
    }
    for (uint32_t i = 0u; i < prog->impl_count; i++) {
        resolve_early_type(&ctx, prog->impls[i].target_type, prog->impls[i].line, 0u);
        for (uint32_t m = 0u; m < prog->impls[i].method_count; m++) {
            FnDef *fn = &prog->impls[i].methods[m];
            for (uint32_t p = 0u; p < fn->param_count; p++) {
                resolve_early_type(&ctx, fn->params[p].type_ref, fn->params[p].line, 0u);
            }
            resolve_early_type(&ctx, fn->ret_type, fn->line, 0u);
            resolve_early_block(&ctx, fn->body, fn->body_count);
        }
    }
    for (uint32_t f = 0u; f < prog->fn_count; f++) {
        FnDef *fn = &prog->fns[f];
        ctx.tparams = fn->type_params;
        ctx.tcount = fn->type_param_count;
        for (uint32_t p = 0u; p < fn->param_count; p++) {
            resolve_early_type(&ctx, fn->params[p].type_ref, fn->params[p].line, 0u);
        }
        resolve_early_type(&ctx, fn->ret_type, fn->line, 0u);
        resolve_early_block(&ctx, fn->body, fn->body_count);
    }
    ctx.tparams = NULL;
    ctx.tcount = 0u;
    for (uint32_t t = 0u; t < prog->test_count; t++) {
        resolve_early_block(&ctx, prog->tests[t].body, prog->tests[t].body_count);
    }
}

typedef struct {
    const Program *prog;
    const char *origin;
    const char *names[64];
    uint64_t bits[64];
    uint32_t count;
    uint64_t escaped;
} PeCtx;

static uint64_t pe_lookup(const PeCtx *c, const char *name) {
    for (uint32_t i = c->count; i > 0u; i--) {
        if (strcmp(c->names[i - 1u], name) == 0) { return c->bits[i - 1u]; }
    }
    return 0u;
}

static void pe_push(PeCtx *c, const char *name, uint64_t bits) {
    if (c->count < 64u) {
        c->names[c->count] = name;
        c->bits[c->count] = bits;
        c->count += 1u;
    } else if (bits != 0u) {
        c->escaped |= bits;
    }
}

static bool pe_arg_escapes(const PeCtx *c, const Expr *e, uint32_t j) {
    if (j >= 64u) { return true; }
    const char *m = e->u.call.callee_mod;
    const char *fn = e->u.call.callee;
    if (m[0] == '\0') {
        if (pe_lookup(c, fn) != 0u) { return true; }
        if (strcmp(fn, "map_err") == 0 && e->u.call.arg_count == 2u && j == 1u) {
            return false;
        }
        if ((strcmp(fn, "map_with") == 0 || strcmp(fn, "map_modify") == 0) &&
            e->u.call.arg_count == 3u && j == 2u) {
            return false;
        }
    }
    const FnDef *cf = find_fn_def(c->prog, m, fn);
    if (cf == NULL && m[0] == '\0' && c->origin != NULL && c->origin[0] != '\0') {
        cf = find_fn_def(c->prog, c->origin, fn);
    }
    if (cf != NULL) {
        return (cf->param_escape_mask & (UINT64_C(1) << j)) != 0u;
    }
    if (m[0] != '\0' && find_trait_def(c->prog, m) != NULL) {
        bool any = false;
        for (uint32_t i = 0u; i < c->prog->impl_count; i++) {
            if (strcmp(c->prog->impls[i].trait_name, m) != 0) { continue; }
            for (uint32_t k = 0u; k < c->prog->impls[i].method_count; k++) {
                if (strcmp(c->prog->impls[i].methods[k].name, fn) != 0) { continue; }
                any = true;
                if ((c->prog->impls[i].methods[k].param_escape_mask &
                     (UINT64_C(1) << j)) != 0u) {
                    return true;
                }
            }
        }
        if (any) { return false; }
    }
    return true;
}

static void pe_visit_block(PeCtx *c, Stmt *const *stmts, uint32_t count);

static void pe_visit_expr(PeCtx *c, const Expr *e);

static void pe_visit_expr_compound(PeCtx *c, const Expr *e) {
    if (e->kind == EX_ARRAY_REPEAT) {
        pe_visit_expr(c, e->u.array_repeat.value);
        pe_visit_expr(c, e->u.array_repeat.count_expr);
    } else if (e->kind == EX_WHEN) {
        for (uint32_t a = 0u; a < e->u.when_ex.arm_count; a++) {
            pe_visit_block(c, e->u.when_ex.arms[a].body, e->u.when_ex.arms[a].body_count);
        }
    } else if (e->kind == EX_ISOLATE) {
        pe_visit_block(c, e->u.isolate_ex.body, e->u.isolate_ex.body_count);
    } else if ((e->kind == EX_IF || e->kind == EX_MATCH) && e->u.branch_stmt != NULL) {
        Stmt *bs = e->u.branch_stmt;
        pe_visit_block(c, &bs, 1u);
    } else if (e->kind == EX_CLOSURE && e->u.closure != NULL) {
        uint32_t sv = c->count;
        for (uint32_t i = 0u; i < e->u.closure->param_count; i++) {
            pe_push(c, e->u.closure->params[i].name, 0u);
        }
        pe_visit_block(c, e->u.closure->body, e->u.closure->body_count);
        c->count = sv;
    } else if (e->kind == EX_CALL) {
        for (uint32_t j = 0u; j < e->u.call.arg_count; j++) {
            const Expr *arg = e->u.call.args[j].expr;
            if (!pe_arg_escapes(c, e, j) && arg->kind == EX_VAR && !arg->is_const_ref) {
                continue;
            }
            pe_visit_expr(c, arg);
        }
    }
}

static void pe_visit_expr(PeCtx *c, const Expr *e) {
    if (e == NULL) { return; }
    if (e->kind == EX_VAR && !e->is_const_ref) {
        c->escaped |= pe_lookup(c, e->u.var_name);
    } else if (e->kind == EX_FIELD) {
        pe_visit_expr(c, e->u.field.base);
    } else if (e->kind == EX_INDEX) {
        pe_visit_expr(c, e->u.index_expr.base);
        pe_visit_expr(c, e->u.index_expr.index);
    } else if (e->kind == EX_SUBSLICE) {
        pe_visit_expr(c, e->u.subslice.base);
        pe_visit_expr(c, e->u.subslice.start);
        pe_visit_expr(c, e->u.subslice.end);
    } else if (e->kind == EX_UNARY) {
        pe_visit_expr(c, e->u.unary.operand);
    } else if (e->kind == EX_BINARY) {
        pe_visit_expr(c, e->u.binary.lhs);
        pe_visit_expr(c, e->u.binary.rhs);
    } else if (e->kind == EX_TRY || e->kind == EX_OK || e->kind == EX_ERR) {
        pe_visit_expr(c, e->u.wrap.inner);
    } else if (e->kind == EX_STRUCT_LIT) {
        for (uint32_t i = 0u; i < e->u.slit.init_count; i++) {
            pe_visit_expr(c, e->u.slit.inits[i].value);
        }
    } else if (e->kind == EX_ENUM_LIT) {
        for (uint32_t i = 0u; i < e->u.elit.arg_count; i++) {
            pe_visit_expr(c, e->u.elit.args[i]);
        }
    } else if (e->kind == EX_ARRAY_LIT) {
        for (uint32_t i = 0u; i < e->u.array_lit.count; i++) {
            pe_visit_expr(c, e->u.array_lit.elems[i]);
        }
    } else {
        pe_visit_expr_compound(c, e);
    }
}

static void pe_visit_stmt_extra(PeCtx *c, const Stmt *st) {
    if (st->kind == ST_MATCH) {
        pe_visit_expr(c, st->u.match_st.scrutinee);
        for (uint32_t a = 0u; a < st->u.match_st.arm_count; a++) {
            uint32_t sv = c->count;
            for (uint32_t b = 0u; b < st->u.match_st.arms[a].bind_count; b++) {
                if (!st->u.match_st.arms[a].is_discard[b]) {
                    pe_push(c, st->u.match_st.arms[a].binds[b], 0u);
                }
            }
            pe_visit_block(c, st->u.match_st.arms[a].body, st->u.match_st.arms[a].body_count);
            c->count = sv;
        }
    } else if (st->kind == ST_WITH) {
        pe_visit_expr(c, st->u.with_st.init);
        uint32_t sv = c->count;
        pe_push(c, st->u.with_st.name, 0u);
        pe_visit_block(c, st->u.with_st.body, st->u.with_st.body_count);
        c->count = sv;
    } else if (st->kind == ST_WITH_COWN) {
        pe_visit_expr(c, st->u.with_cown_st.init);
        uint32_t sv = c->count;
        pe_push(c, st->u.with_cown_st.name, 0u);
        pe_visit_block(c, st->u.with_cown_st.body, st->u.with_cown_st.body_count);
        c->count = sv;
    } else if (st->kind == ST_WHEN) {
        for (uint32_t a = 0u; a < st->u.when_st.arm_count; a++) {
            pe_visit_block(c, st->u.when_st.arms[a].body, st->u.when_st.arms[a].body_count);
        }
    } else if (st->kind == ST_SCOPE) {
        pe_visit_block(c, st->u.scope_st.body, st->u.scope_st.body_count);
    } else if (st->kind == ST_SPAWN) {
        for (uint32_t i = 0u; i < st->u.spawn_st->capture_count; i++) {
            c->escaped |= pe_lookup(c, st->u.spawn_st->captures[i].name);
        }
        pe_visit_block(c, st->u.spawn_st->body, st->u.spawn_st->body_count);
    } else if (st->kind == ST_HANDLE) {
        pe_visit_block(c, st->u.handle_st.body, st->u.handle_st.body_count);
    }
}

static void pe_visit_block(PeCtx *c, Stmt *const *stmts, uint32_t count) {
    uint32_t sv = c->count;
    for (uint32_t i = 0u; i < count; i++) {
        const Stmt *st = stmts[i];
        if (st->kind == ST_LET) {
            const Expr *in = st->u.let_st.init;
            if (!st->u.let_st.is_mut && st->u.let_st.annot_type == NULL &&
                in->kind == EX_VAR && !in->is_const_ref) {
                pe_push(c, st->u.let_st.name, pe_lookup(c, in->u.var_name));
            } else {
                pe_visit_expr(c, in);
                pe_push(c, st->u.let_st.name, 0u);
            }
        } else if (st->kind == ST_UNPACK) {
            pe_visit_expr(c, st->u.unpack_st.init);
            for (uint32_t b = 0u; b < st->u.unpack_st.bind_count; b++) {
                if (!st->u.unpack_st.binds[b].is_discard) {
                    pe_push(c, st->u.unpack_st.binds[b].bind_name, 0u);
                }
            }
        } else if (st->kind == ST_ASSIGN) {
            pe_visit_expr(c, st->u.assign_st.lhs);
            pe_visit_expr(c, st->u.assign_st.value);
        } else if (st->kind == ST_DISCARD) {
            pe_visit_expr(c, st->u.discard_st.value);
        } else if (st->kind == ST_RETURN) {
            pe_visit_expr(c, st->u.ret_st.value);
        } else if (st->kind == ST_YIELD) {
            pe_visit_expr(c, st->u.yield_st.value);
        } else if (st->kind == ST_CALL) {
            pe_visit_expr(c, st->u.call_st.call_expr);
        } else if (st->kind == ST_IF) {
            pe_visit_expr(c, st->u.if_st.cond);
            pe_visit_block(c, st->u.if_st.then_stmts, st->u.if_st.then_count);
            pe_visit_block(c, st->u.if_st.else_stmts, st->u.if_st.else_count);
        } else if (st->kind == ST_WHILE) {
            pe_visit_expr(c, st->u.while_st.cond);
            pe_visit_block(c, st->u.while_st.body, st->u.while_st.body_count);
        } else if (st->kind == ST_FOR_RANGE) {
            pe_visit_expr(c, st->u.for_range_st.start);
            pe_visit_expr(c, st->u.for_range_st.end);
            uint32_t lv = c->count;
            pe_push(c, st->u.for_range_st.var_name, 0u);
            pe_visit_block(c, st->u.for_range_st.body, st->u.for_range_st.body_count);
            c->count = lv;
        } else if (st->kind == ST_FOR_EACH) {
            pe_visit_expr(c, st->u.for_each_st.iter);
            uint32_t lv = c->count;
            if (st->u.for_each_st.has_index) {
                pe_push(c, st->u.for_each_st.index_name, 0u);
            }
            pe_push(c, st->u.for_each_st.item_name, 0u);
            pe_visit_block(c, st->u.for_each_st.body, st->u.for_each_st.body_count);
            c->count = lv;
        } else {
            pe_visit_stmt_extra(c, st);
        }
    }
    c->count = sv;
}

static bool pe_scan_fn(const Program *prog, FnDef *fn) {
    if (fn->is_extern || fn->is_derived) { return false; }
    PeCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.prog = prog;
    ctx.origin = fn->origin_module;
    uint64_t tracked = 0u;
    for (uint32_t p = 0u; p < fn->param_count && p < 64u; p++) {
        uint64_t bit = (type_is_fn(fn->params[p].type_ref) &&
                        !type_is_extern_c_fn(fn->params[p].type_ref))
                           ? (UINT64_C(1) << p) : 0u;
        tracked |= bit;
        pe_push(&ctx, fn->params[p].name, bit);
    }
    if (tracked == 0u) { return false; }
    pe_visit_block(&ctx, fn->body, fn->body_count);
    uint64_t next = fn->param_escape_mask | (ctx.escaped & tracked);
    if (next != fn->param_escape_mask) {
        fn->param_escape_mask = next;
        return true;
    }
    return false;
}

static void compute_param_escapes(Program *prog) {
    for (uint32_t pass = 0u; pass < 64u; pass++) {
        bool changed = false;
        for (uint32_t i = 0u; i < prog->fn_count; i++) {
            if (pe_scan_fn(prog, &prog->fns[i])) { changed = true; }
        }
        for (uint32_t i = 0u; i < prog->impl_count; i++) {
            ImplDef *imp = &prog->impls[i];
            for (uint32_t m = 0u; m < imp->method_count; m++) {
                if (pe_scan_fn(prog, &imp->methods[m])) { changed = true; }
                const FnDef *lfn = find_lowered_impl_fn(prog, imp->trait_name,
                                                        imp->target_type,
                                                        imp->methods[m].name);
                if (lfn != NULL &&
                    (imp->methods[m].param_escape_mask | lfn->param_escape_mask) !=
                        imp->methods[m].param_escape_mask) {
                    imp->methods[m].param_escape_mask |= lfn->param_escape_mask;
                    changed = true;
                }
            }
        }
        if (!changed) { break; }
    }
}

void check_program(RainArena *arena, Program *prog, const char *cert_path, DiagList *dl) {
    assert(arena != NULL);
    assert(prog != NULL);
    assert(dl != NULL);
    resolve_early_consts_and_arrays(arena, prog, dl);
    if (dl->count != 0u) {
        return;
    }
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        if (prog->fns[i].is_export && prog->fns[i].type_param_count > 0u) {
            diag_add(dl, "R502", prog->fns[i].line, 1u,
                     "export fn cannot declare generic type parameters",
                     "export concrete C-ABI functions wrapping generic Rain helpers");
            return;
        }
    }
    MonoRealCounts real = {0u, 0u, 0u, 0u};
    monomorphize_program(arena, prog, &real, dl);
    if (dl->count != 0u) {
        return;
    }
    compute_sync_callgraph(arena, prog);
    Checker ck;
    memset(&ck, 0, sizeof(ck));
    ck.arena = arena;
    ck.env_arena = arena_carve_top(arena, (size_t)RAIN_ENV_SCRATCH_BYTES);
    ck.prog = prog;
    ck.dl = dl;
    check_type_decls(&ck);
    check_consts(&ck);
    for (uint32_t i = 0u; i < prog->fn_count; i++) {
        ck.in_template_dummy = (i >= real.fns);
        check_one_fn(&ck, &prog->fns[i]);
    }
    ck.in_template_dummy = false;
    ck.in_test = true;
    for (uint32_t t = 0u; t < prog->test_count; t++) {
        ck.env_arena.offset_bytes = 0u;
        Env env;
        memset(&env, 0, sizeof(env));
        bool ret = check_block(&ck, prog->tests[t].body, prog->tests[t].body_count,
                               &env, &TY_RES_UNIT, 0u, 1u);
        if (!ret) {
            check_unconsumed_from(&ck, &env, 0u, prog->tests[t].line, "test block exit");
        }
    }
    ck.in_test = false;
    arena_release_top(arena, &ck.env_arena);
    verify_post_sync_callgraph(arena, prog, dl);
    if (dl->count == 0u) {
        check_intervals_and_bounds(arena, prog, cert_path, real.fns, dl);
    }
    prog->struct_count = real.structs;
    prog->enum_count = real.enums;
    prog->fn_count = real.fns;
    prog->impl_count = real.impls;
    prog_rebuild_indexes(arena, prog);
}
