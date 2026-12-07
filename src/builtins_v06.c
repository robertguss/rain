#include "check_int.h"
#include <stdio.h>
#include <string.h>

static TypeRef *make_res_list_bytes(RainArena *arena) {
    TypeRef *lb = type_make(arena, "List", &TY_BYTES, NULL);
    return type_make(arena, "Result", lb, &TY_INT);
}

static bool require_eff_and_not_when(Checker *ck, const Expr *e, uint32_t effs,
                                     uint32_t bit, const char *ename, bool block_when) {
    assert(ck != NULL);
    assert(e != NULL);
    if (block_when && ck->when_depth > 0u) {
        char msg[160];
        snprintf(msg, sizeof(msg), "cannot call '%s' inside a 'when' block", e->u.call.callee);
        diag_add(ck->dl, "R606", e->line, e->col, msg, "perform OS I/O outside 'when' blocks");
    }
    if ((effs & bit) == 0u) {
        char msg[160];
        char hint[160];
        snprintf(msg, sizeof(msg), "builtin '%s' requires '%s' effect", e->u.call.callee, ename);
        snprintf(hint, sizeof(hint), "add 'with %s' or wrap in 'handle %s with ...'", ename, ename);
        diag_add(ck->dl, "R501", e->line, e->col, msg, hint);
        return false;
    }
    return true;
}

static void check_fixed_args(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs,
                             uint32_t count, const ParamMode *modes, TypeRef *const *types) {
    assert(ck != NULL);
    assert(e != NULL);
    if (e->u.call.arg_count != count) {
        char msg[160];
        snprintf(msg, sizeof(msg), "'%s' expects %u argument(s)", e->u.call.callee, count);
        diag_add(ck->dl, "R309", e->line, e->col, msg, "match builtin argument count");
        return;
    }
    for (uint32_t i = 0u; i < count; i++) {
        if (modes[i] == MODE_INOUT && e->u.call.args[i].expr->kind != EX_VAR) {
            diag_add(ck->dl, "R302", e->line, e->col, "inout argument must be a mutable var",
                     "bind value to 'var' or 'with var'");
        }
        TypeRef *got = check_expr(ck, e->u.call.args[i].expr, env, ret_ty, effs, modes[i]);
        if (!type_eq(got, types[i])) {
            char want_s[96], got_s[96], msg[240];
            fmt_type_ref(types[i], want_s, sizeof(want_s));
            fmt_type_ref(got, got_s, sizeof(got_s));
            snprintf(msg, sizeof(msg), "'%s' arg %u mismatch: expected %s, got %s",
                     e->u.call.callee, i, want_s, got_s);
            diag_add(ck->dl, "R303", e->line, e->col, msg, "pass matching argument type");
        }
    }
}

static TypeRef *check_v06_net_ops(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "sim_dns_register") == 0) {
        ParamMode m[2] = {MODE_READ, MODE_READ};
        TypeRef *t[2] = {&TY_BYTES, &TY_BYTES};
        check_fixed_args(ck, e, env, ret_ty, effs, 2u, m, t);
        return &TY_UNIT;
    }
    (void)require_eff_and_not_when(ck, e, effs, EFF_NET, "Net", true);
    if (strcmp(c, "tcp_listen_addr") == 0 || strcmp(c, "tcp_connect") == 0 ||
        strcmp(c, "udp_bind_addr") == 0) {
        ParamMode m[2] = {MODE_READ, MODE_READ};
        TypeRef *t[2] = {&TY_BYTES, &TY_INT};
        check_fixed_args(ck, e, env, ret_ty, effs, 2u, m, t);
        TypeRef *ok_t = strcmp(c, "tcp_listen_addr") == 0 ? &TY_TCP_LISTENER
                      : (strcmp(c, "tcp_connect") == 0 ? &TY_TCP_STREAM : &TY_UDP_SOCKET);
        return type_make(ck->arena, "Result", ok_t, &TY_INT);
    }
    if (strcmp(c, "udp_send_to_addr") == 0) {
        ParamMode m[4] = {MODE_READ, MODE_READ, MODE_READ, MODE_READ};
        TypeRef *t[4] = {&TY_UDP_SOCKET, &TY_BYTES, &TY_INT, &TY_BYTEBUF};
        check_fixed_args(ck, e, env, ret_ty, effs, 4u, m, t);
        return &TY_RES_INT;
    }
    if (strcmp(c, "dns_resolve") == 0) {
        ParamMode m[1] = {MODE_READ};
        TypeRef *t[1] = {&TY_BYTES};
        check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
        return make_res_list_bytes(ck->arena);
    }
    return &TY_UNIT;
}

static TypeRef *check_v06_unix_ops(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    (void)require_eff_and_not_when(ck, e, effs, EFF_NET, "Net", true);
    if (strcmp(c, "unix_listen") == 0 || strcmp(c, "unix_connect") == 0) {
        ParamMode m[1] = {MODE_READ};
        TypeRef *t[1] = {&TY_BYTES};
        check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
        TypeRef *ok_t = strcmp(c, "unix_listen") == 0 ? &TY_UNIX_LISTENER : &TY_UNIX_STREAM;
        return type_make(ck->arena, "Result", ok_t, &TY_INT);
    }
    if (strcmp(c, "unix_accept") == 0) {
        ParamMode m[1] = {MODE_READ};
        TypeRef *t[1] = {&TY_UNIX_LISTENER};
        check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
        return type_make(ck->arena, "Result", &TY_UNIX_STREAM, &TY_INT);
    }
    if (strcmp(c, "unix_send_buf") == 0) {
        ParamMode m[2] = {MODE_READ, MODE_READ};
        TypeRef *t[2] = {&TY_UNIX_STREAM, &TY_BYTEBUF};
        check_fixed_args(ck, e, env, ret_ty, effs, 2u, m, t);
        return &TY_RES_INT;
    }
    if (strcmp(c, "unix_recv_buf") == 0) {
        ParamMode m[3] = {MODE_READ, MODE_INOUT, MODE_READ};
        TypeRef *t[3] = {&TY_UNIX_STREAM, &TY_BYTEBUF, &TY_INT};
        check_fixed_args(ck, e, env, ret_ty, effs, 3u, m, t);
        return &TY_RES_INT;
    }
    if (strcmp(c, "unix_set_timeout") == 0) {
        ParamMode m[2] = {MODE_READ, MODE_READ};
        TypeRef *t[2] = {&TY_UNIX_STREAM, &TY_INT};
        check_fixed_args(ck, e, env, ret_ty, effs, 2u, m, t);
        return &TY_RES_UNIT;
    }
    ParamMode m[1] = {MODE_TAKE};
    TypeRef *t[1] = {strcmp(c, "unix_close_listener") == 0 ? &TY_UNIX_LISTENER : &TY_UNIX_STREAM};
    check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
    return &TY_UNIT;
}

static TypeRef *check_v06_dir_ops(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    (void)require_eff_and_not_when(ck, e, effs, EFF_FILES, "Files", true);
    if (strcmp(c, "dir_create") == 0 || strcmp(c, "dir_remove") == 0) {
        ParamMode m[1] = {MODE_READ};
        TypeRef *t[1] = {&TY_BYTES};
        check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
        return &TY_RES_UNIT;
    }
    if (strcmp(c, "dir_list") == 0) {
        ParamMode m[1] = {MODE_READ};
        TypeRef *t[1] = {&TY_BYTES};
        check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
        return make_res_list_bytes(ck->arena);
    }
    if (strcmp(c, "file_stat") == 0 || strcmp(c, "dir_open") == 0) {
        ParamMode m[1] = {MODE_READ};
        TypeRef *t[1] = {&TY_BYTES};
        check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
        TypeRef *ok_t = strcmp(c, "file_stat") == 0 ? &TY_FILE_STAT : &TY_DIR;
        return type_make(ck->arena, "Result", ok_t, &TY_INT);
    }
    if (strcmp(c, "dir_open_file") == 0) {
        ParamMode m[3] = {MODE_READ, MODE_READ, MODE_READ};
        TypeRef *t[3] = {&TY_DIR, &TY_BYTES, &TY_INT};
        check_fixed_args(ck, e, env, ret_ty, effs, 3u, m, t);
        return type_make(ck->arena, "Result", &TY_FILE, &TY_INT);
    }
    if (strcmp(c, "dir_stat") == 0 || strcmp(c, "dir_list_dir") == 0 ||
        strcmp(c, "dir_create_sub") == 0) {
        ParamMode m[2] = {MODE_READ, MODE_READ};
        TypeRef *t[2] = {&TY_DIR, &TY_BYTES};
        check_fixed_args(ck, e, env, ret_ty, effs, 2u, m, t);
        if (strcmp(c, "dir_stat") == 0) {
            return type_make(ck->arena, "Result", &TY_FILE_STAT, &TY_INT);
        }
        return strcmp(c, "dir_list_dir") == 0 ? make_res_list_bytes(ck->arena) : &TY_RES_UNIT;
    }
    ParamMode m[1] = {MODE_TAKE};
    TypeRef *t[1] = {&TY_DIR};
    check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
    return &TY_UNIT;
}

static TypeRef *check_v06_misc_ops(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty, uint32_t effs) {
    const char *c = e->u.call.callee;
    if (strcmp(c, "entropy_fill") == 0) {
        (void)require_eff_and_not_when(ck, e, effs, EFF_ENTROPY, "Entropy", false);
        ParamMode m[2] = {MODE_INOUT, MODE_READ};
        TypeRef *t[2] = {&TY_BYTEBUF, &TY_INT};
        check_fixed_args(ck, e, env, ret_ty, effs, 2u, m, t);
        return &TY_RES_INT;
    }
    if (strcmp(c, "entropy_u64") == 0) {
        (void)require_eff_and_not_when(ck, e, effs, EFF_ENTROPY, "Entropy", false);
        check_fixed_args(ck, e, env, ret_ty, effs, 0u, NULL, NULL);
        return &TY_INT;
    }
    if (strcmp(c, "entropy_mock_seed") == 0) {
        (void)require_eff_and_not_when(ck, e, effs, EFF_ENTROPY, "Entropy", false);
        ParamMode m[1] = {MODE_READ};
        TypeRef *t[1] = {&TY_INT};
        check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
        return &TY_UNIT;
    }
    if (strcmp(c, "proc_run") == 0) {
        (void)require_eff_and_not_when(ck, e, effs, EFF_PROCESS, "Process", true);
        TypeRef *lb = type_make(ck->arena, "List", &TY_BYTES, NULL);
        ParamMode m[4] = {MODE_READ, MODE_READ, MODE_INOUT, MODE_INOUT};
        TypeRef *t[4] = {&TY_BYTES, lb, &TY_BYTEBUF, &TY_BYTEBUF};
        check_fixed_args(ck, e, env, ret_ty, effs, 4u, m, t);
        return &TY_RES_INT;
    }
    if (strcmp(c, "proc_mock_register") == 0) {
        (void)require_eff_and_not_when(ck, e, effs, EFF_PROCESS, "Process", false);
        ParamMode m[4] = {MODE_READ, MODE_READ, MODE_READ, MODE_READ};
        TypeRef *t[4] = {&TY_BYTES, &TY_INT, &TY_BYTES, &TY_BYTES};
        check_fixed_args(ck, e, env, ret_ty, effs, 4u, m, t);
        return &TY_UNIT;
    }
    if (strcmp(c, "clock_wall_ms") == 0) {
        (void)require_eff_and_not_when(ck, e, effs, EFF_CLOCK, "Clock", false);
        check_fixed_args(ck, e, env, ret_ty, effs, 0u, NULL, NULL);
        return &TY_INT;
    }
    if (strcmp(c, "clock_sleep_ms") == 0) {
        (void)require_eff_and_not_when(ck, e, effs, EFF_CLOCK, "Clock", true);
        ParamMode m[1] = {MODE_READ};
        TypeRef *t[1] = {&TY_INT};
        check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
        return &TY_UNIT;
    }
    if (strcmp(c, "stdio_read_line") == 0) {
        (void)require_eff_and_not_when(ck, e, effs, EFF_STDIO, "Stdio", true);
        ParamMode m[2] = {MODE_INOUT, MODE_READ};
        TypeRef *t[2] = {&TY_BYTEBUF, &TY_INT};
        check_fixed_args(ck, e, env, ret_ty, effs, 2u, m, t);
        return &TY_RES_INT;
    }
    (void)require_eff_and_not_when(ck, e, effs, EFF_STDIO, "Stdio", false);
    ParamMode m[1] = {MODE_READ};
    TypeRef *t[1] = {&TY_BYTES};
    check_fixed_args(ck, e, env, ret_ty, effs, 1u, m, t);
    return &TY_UNIT;
}

bool check_v06_builtin_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                            uint32_t effs, TypeRef **out_type) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(out_type != NULL);
    const char *c = e->u.call.callee;
    if (strcmp(c, "tcp_listen_addr") == 0 || strcmp(c, "tcp_connect") == 0 ||
        strcmp(c, "udp_bind_addr") == 0 || strcmp(c, "udp_send_to_addr") == 0 ||
        strcmp(c, "dns_resolve") == 0 || strcmp(c, "sim_dns_register") == 0) {
        *out_type = check_v06_net_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "unix_listen") == 0 || strcmp(c, "unix_accept") == 0 ||
        strcmp(c, "unix_connect") == 0 || strcmp(c, "unix_send_buf") == 0 ||
        strcmp(c, "unix_recv_buf") == 0 || strcmp(c, "unix_set_timeout") == 0 ||
        strcmp(c, "unix_close_listener") == 0 || strcmp(c, "unix_close_stream") == 0) {
        *out_type = check_v06_unix_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "dir_create") == 0 || strcmp(c, "dir_remove") == 0 ||
        strcmp(c, "dir_list") == 0 || strcmp(c, "file_stat") == 0 ||
        strcmp(c, "dir_open") == 0 || strcmp(c, "dir_open_file") == 0 ||
        strcmp(c, "dir_stat") == 0 || strcmp(c, "dir_list_dir") == 0 ||
        strcmp(c, "dir_create_sub") == 0 || strcmp(c, "dir_close") == 0) {
        *out_type = check_v06_dir_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    if (strcmp(c, "entropy_fill") == 0 || strcmp(c, "entropy_u64") == 0 ||
        strcmp(c, "entropy_mock_seed") == 0 || strcmp(c, "proc_run") == 0 ||
        strcmp(c, "proc_mock_register") == 0 || strcmp(c, "clock_wall_ms") == 0 ||
        strcmp(c, "clock_sleep_ms") == 0 || strcmp(c, "stdio_read_line") == 0 ||
        strcmp(c, "stdio_mock_push_input") == 0) {
        *out_type = check_v06_misc_ops(ck, e, env, ret_ty, effs);
        return true;
    }
    return false;
}
