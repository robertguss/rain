#include "builtins_v06.h"
#include "check_int.h"
#include <stdio.h>
#include <string.h>

static TypeRef list_bytes = {.name = "List", .arg0 = &TY_BYTES};

typedef struct {
    const char *name;
    const char *effect;
    bool blocks_when;
    bool fallible;
    TypeRef *result;
    TypeRef *args[4];
} BuiltinSig;

static const BuiltinSig signatures[] = {
    {"tcp_listen_addr", "Net", true, true, &TY_TCP_LISTENER, {&TY_BYTES, &TY_INT}},
    {"tcp_connect", "Net", true, true, &TY_TCP_STREAM, {&TY_BYTES, &TY_INT}},
    {"tcp_accept_for", "Net", true, true, &TY_TCP_STREAM, {&TY_TCP_LISTENER, &TY_INT}},
    {"udp_bind_addr", "Net", true, true, &TY_UDP_SOCKET, {&TY_BYTES, &TY_INT}},
    {"udp_send_to_addr", "Net", true, true, &TY_INT, {&TY_UDP_SOCKET, &TY_BYTES, &TY_INT,
                                                     &TY_BYTEBUF}},
    {"dns_resolve", "Net", true, true, &list_bytes, {&TY_BYTES}},
    {"sim_dns_register", NULL, false, false, &TY_UNIT, {&TY_BYTES, &TY_BYTES}},
    {"unix_listen", "Net", true, true, &TY_UNIX_LISTENER, {&TY_BYTES}},
    {"unix_accept", "Net", true, true, &TY_UNIX_STREAM, {&TY_UNIX_LISTENER}},
    {"unix_connect", "Net", true, true, &TY_UNIX_STREAM, {&TY_BYTES}},
    {"unix_send_buf", "Net", true, true, &TY_INT, {&TY_UNIX_STREAM, &TY_BYTEBUF}},
    {"unix_recv_buf", "Net", true, true, &TY_INT, {&TY_UNIX_STREAM, &TY_BYTEBUF, &TY_INT}},
    {"unix_set_timeout", "Net", true, true, &TY_UNIT, {&TY_UNIX_STREAM, &TY_INT}},
    {"unix_close_listener", "Net", true, false, &TY_UNIT, {&TY_UNIX_LISTENER}},
    {"unix_close_stream", "Net", true, false, &TY_UNIT, {&TY_UNIX_STREAM}},
    {"dir_create", "Files", true, true, &TY_UNIT, {&TY_BYTES}},
    {"dir_temp", "Files", true, true, &TY_BYTES, {NULL}},
    {"dir_remove", "Files", true, true, &TY_UNIT, {&TY_BYTES}},
    {"dir_list", "Files", true, true, &list_bytes, {&TY_BYTES}},
    {"file_stat", "Files", true, true, &TY_FILE_STAT, {&TY_BYTES}},
    {"dir_open", "Files", true, true, &TY_DIR, {&TY_BYTES}},
    {"dir_open_file", "Files", true, true, &TY_FILE, {&TY_DIR, &TY_BYTES, &TY_INT}},
    {"dir_stat", "Files", true, true, &TY_FILE_STAT, {&TY_DIR, &TY_BYTES}},
    {"dir_list_dir", "Files", true, true, &list_bytes, {&TY_DIR, &TY_BYTES}},
    {"dir_create_sub", "Files", true, true, &TY_UNIT, {&TY_DIR, &TY_BYTES}},
    {"dir_close", "Files", true, false, &TY_UNIT, {&TY_DIR}},
    {"entropy_fill", "Entropy", false, true, &TY_INT, {&TY_BYTEBUF, &TY_INT}},
    {"entropy_u64", "Entropy", false, false, &TY_INT, {NULL}},
    {"entropy_mock_seed", "Entropy", false, false, &TY_UNIT, {&TY_INT}},
    {"proc_run", "Process", true, true, &TY_INT, {&TY_BYTES, &list_bytes, &TY_BYTEBUF,
                                                 &TY_BYTEBUF}},
    {"proc_mock_register", "Process", false, false, &TY_UNIT, {&TY_BYTES, &TY_INT, &TY_BYTES,
                                                              &TY_BYTES}},
    {"clock_wall_ms", "Clock", false, false, &TY_INT, {NULL}},
    {"clock_sleep_ms", "Clock", true, false, &TY_UNIT, {&TY_INT}},
    {"stdio_read_line", "Stdio", true, true, &TY_INT, {&TY_BYTEBUF, &TY_INT}},
    {"stdio_mock_push_input", "Stdio", false, false, &TY_UNIT, {&TY_BYTES}},
    {"signal_listen", "Signal", false, true, &TY_UNIT, {&TY_INT}},
    {"signal_poll", "Signal", false, false, &TY_INT, {NULL}},
    {"signal_wait", "Signal", true, true, &TY_INT, {&TY_INT}},
    {"signal_mock_raise", "Signal", false, false, &TY_UNIT, {&TY_INT}},
};

static const BuiltinSig *lookup_signature(const char *name) {
    assert(name != NULL);
    for (size_t i = 0u; i < sizeof(signatures) / sizeof(signatures[0]); i++) {
        if (strcmp(name, signatures[i].name) == 0) { return &signatures[i]; }
    }
    return NULL;
}

static TypeRef *signature_result(RainArena *arena, const BuiltinSig *sig) {
    assert(arena != NULL);
    assert(sig != NULL);
    assert(sig->result != NULL);
    if (!sig->fallible) { return sig->result; }
    if (sig->result == &TY_INT) { return &TY_RES_INT; }
    if (sig->result == &TY_UNIT) { return &TY_RES_UNIT; }
    return type_make(arena, "Result", sig->result, &TY_INT);
}

TypeRef *v06_builtin_result(RainArena *arena, const char *name) {
    assert(arena != NULL);
    const BuiltinSig *sig = lookup_signature(name);
    return sig == NULL ? NULL : signature_result(arena, sig);
}

TypeRef *file_stat_field_type(const char *name) {
    assert(name != NULL);
    if (strcmp(name, "is_dir") == 0) { return &TY_BOOL; }
    if (strcmp(name, "size") == 0 || strcmp(name, "mtime_ms") == 0) { return &TY_INT; }
    return NULL;
}

static void check_effect(Checker *ck, const Expr *e, uint32_t effs, const BuiltinSig *sig) {
    assert(ck != NULL);
    assert(e != NULL);
    if (sig->blocks_when && ck->when_depth > 0u) {
        char msg[160];
        snprintf(msg, sizeof(msg), "cannot call '%s' inside a 'when' block", sig->name);
        diag_add(ck->dl, "R606", e->line, e->col, msg, "perform OS I/O outside 'when' blocks");
    }
    if (sig->effect == NULL) { return; }
    uint32_t bit = effect_bit_by_name(sig->effect);
    assert(bit != 0u);
    if ((effs & bit) == 0u) {
        char msg[160];
        char hint[160];
        snprintf(msg, sizeof(msg), "builtin '%s' requires '%s' effect", sig->name, sig->effect);
        snprintf(hint, sizeof(hint), "add 'with %s' or wrap in 'handle %s with ...'",
                 sig->effect, sig->effect);
        diag_add(ck->dl, "R501", e->line, e->col, msg, hint);
    }
}

bool check_v06_builtin_call(Checker *ck, Expr *e, Env *env, TypeRef *ret_ty,
                            uint32_t effs, TypeRef **out_type) {
    assert(ck != NULL);
    assert(e != NULL);
    assert(out_type != NULL);
    const BuiltinSig *sig = lookup_signature(e->u.call.callee);
    if (sig == NULL) { return false; }
    check_effect(ck, e, effs, sig);
    *out_type = signature_result(ck->arena, sig);
    uint32_t count = 0u;
    while (count < sizeof(sig->args) / sizeof(sig->args[0]) && sig->args[count] != NULL) {
        count++;
    }
    if (e->u.call.arg_count != count) {
        char msg[160];
        snprintf(msg, sizeof(msg), "'%s' expects %u argument(s)", sig->name, count);
        diag_add(ck->dl, "R309", e->line, e->col, msg, "match builtin argument count");
        return true;
    }
    for (uint32_t i = 0u; i < count; i++) {
        const CallArg *arg = &e->u.call.args[i];
        ParamMode mode = builtin_param_mode(sig->name, i);
        if (mode == MODE_INOUT && arg->expr->kind != EX_VAR) {
            diag_add(ck->dl, "R302", e->line, e->col, "inout argument must be a mutable var",
                     "bind value to 'var' or 'with var'");
        }
        TypeRef *got = check_expr(ck, arg->expr, env, ret_ty, effs, mode);
        if (!type_eq(got, sig->args[i])) {
            char want_s[96], got_s[96], msg[240];
            fmt_type_ref(sig->args[i], want_s, sizeof(want_s));
            fmt_type_ref(got, got_s, sizeof(got_s));
            snprintf(msg, sizeof(msg), "'%s' arg %u mismatch: expected %s, got %s",
                     sig->name, i, want_s, got_s);
            diag_add(ck->dl, "R303", e->line, e->col, msg, "pass matching argument type");
        }
    }
    return true;
}
