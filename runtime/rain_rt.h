#ifndef RAIN_RT_H
#define RAIN_RT_H
#pragma STDC FP_CONTRACT OFF
#ifdef __linux__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif

#include "rain_rt_core.h"

typedef struct { int fd; uint16_t port; } Rain_TcpListener;
typedef struct { int fd; } Rain_TcpStream;
typedef struct { int fd; int mode; } Rain_File;
typedef struct { int fd; uint16_t port; } Rain_UdpSocket;
typedef struct { int64_t port; int64_t len; } Rain_UdpPacket;
typedef struct { int fd; char root[1025]; } Rain_Dir;
typedef struct { int fd; } Rain_UnixListener;
typedef struct { int fd; } Rain_UnixStream;
typedef struct { int64_t size; bool is_dir; int64_t mtime_ms; } Rain_FileStat;

typedef struct RainRes_TcpListener_Int {
    bool is_ok;
    Rain_TcpListener ok;
    int64_t err;
} RainRes_TcpListener_Int;
typedef struct RainRes_TcpStream_Int {
    bool is_ok;
    Rain_TcpStream ok;
    int64_t err;
} RainRes_TcpStream_Int;
typedef struct RainRes_File_Int { bool is_ok; Rain_File ok; int64_t err; } RainRes_File_Int;
typedef struct RainRes_UdpSocket_Int {
    bool is_ok;
    Rain_UdpSocket ok;
    int64_t err;
} RainRes_UdpSocket_Int;
typedef struct RainRes_UdpPacket_Int {
    bool is_ok;
    Rain_UdpPacket ok;
    int64_t err;
} RainRes_UdpPacket_Int;
typedef struct RainRes_Dir_Int { bool is_ok; Rain_Dir ok; int64_t err; } RainRes_Dir_Int;
typedef struct RainRes_UnixListener_Int {
    bool is_ok;
    Rain_UnixListener ok;
    int64_t err;
} RainRes_UnixListener_Int;
typedef struct RainRes_UnixStream_Int {
    bool is_ok;
    Rain_UnixStream ok;
    int64_t err;
} RainRes_UnixStream_Int;
typedef struct RainRes_FileStat_Int {
    bool is_ok;
    Rain_FileStat ok;
    int64_t err;
} RainRes_FileStat_Int;

enum { RAIN_CAP_NONE = 0, RAIN_CAP_OS = 1, RAIN_CAP_EVENT = 2, RAIN_CAP_MOCK = 3 };
typedef struct Rain_SignalFrame Rain_SignalFrame;
typedef struct {
    int net_h;
    int files_h;
    int clock_h;
    int env_h;
    int stdio_h;
    int entropy_h;
    int process_h;
    int signal_h;
    Rain_SignalFrame *sig_frame;
} Rain_CapCtx;

Rain_CapCtx *rain_current_caps(void);
void rain_cu_cap(void *p);
int64_t rain_net_handler_kind(void);
RainRes_Bytes_Int rain_net_loopback_roundtrip(const Rain_Bytes *in);
RainRes_Bytes_Int rain_tcp_echo_roundtrip(const Rain_Bytes *in);
int64_t *rain_current_mock_clock(void);
RainRes_Unit_Int rain_file_sync(const Rain_Bytes *path);
RainRes_Int_Int rain_file_write(const Rain_Bytes *path, const Rain_Bytes *content);
RainRes_Int_Int rain_file_write_new(const Rain_Bytes *path, const Rain_Bytes *content);
RainRes_Bytes_Int rain_file_read(const Rain_Bytes *path);
int64_t rain_clock_now_ms(void);
int64_t rain_clock_now_ns(void);
int rain_clock_tick(int64_t delta_ms);
int64_t rain_process_id(void);
int rain_env_mock_set(const Rain_Bytes *k, const Rain_Bytes *v);
RainRes_Bytes_Int rain_env_get(const Rain_Bytes *k);
RainRes_Bytes_Int rain_env_cwd(void);
RainRes_Bytes_Int rain_env_exe_path(void);
int64_t rain_env_cpu_count(void);
Rain_Bytes rain_env_platform(void);
int64_t rain_stdio_write(const Rain_Bytes *msg);
int64_t rain_stdio_write_raw(const Rain_Bytes *msg);
int64_t rain_stdio_write_err(const Rain_Bytes *msg);
int64_t rain_stdio_write_err_raw(const Rain_Bytes *msg);
int64_t rain_stdio_mock_len(void);
int64_t rain_args_count(void);
RainRes_Bytes_Int rain_args_get(int64_t idx);
RainRes_Int_Int rain_file_write_buf(const Rain_Bytes *path, const Rain_ByteBuf *b);
RainRes_ByteBuf_Int rain_file_read_buf(const Rain_Bytes *path, int64_t cap);
RainRes_Int_Int rain_file_append_buf(const Rain_Bytes *path, const Rain_ByteBuf *b);
RainRes_Unit_Int rain_file_rename(const Rain_Bytes *oldp, const Rain_Bytes *newp);
RainRes_Unit_Int rain_file_rename_unsynced(const Rain_Bytes *oldp, const Rain_Bytes *newp);
RainRes_Unit_Int rain_file_remove(const Rain_Bytes *path);
bool rain_file_exists(const Rain_Bytes *path);
RainRes_TcpListener_Int rain_tcp_listen(int64_t port);
int64_t rain_tcp_local_port(const Rain_TcpListener *l);
RainRes_TcpStream_Int rain_tcp_accept(const Rain_TcpListener *l);
RainRes_TcpStream_Int rain_tcp_accept_for(const Rain_TcpListener *l, int64_t ms);
RainRes_TcpStream_Int rain_tcp_connect_local(int64_t port);
RainRes_Unit_Int rain_tcp_set_timeout(const Rain_TcpStream *s, int64_t ms);
RainRes_Int_Int rain_tcp_send(const Rain_TcpStream *s, const Rain_Bytes *b);
RainRes_Int_Int rain_tcp_send_buf(const Rain_TcpStream *s, const Rain_ByteBuf *b);
RainRes_Int_Int rain_tcp_recv_buf(const Rain_TcpStream *s, Rain_ByteBuf *buf, int64_t max_b);
RainRes_Bytes_Int rain_tcp_recv(const Rain_TcpStream *s);
int rain_tcp_close_stream(Rain_TcpStream s);
int rain_tcp_close_listener(Rain_TcpListener l);
RainRes_File_Int rain_file_open(const Rain_Bytes *path, int64_t mode);
RainRes_Int_Int rain_file_read_chunk(const Rain_File *f, Rain_ByteBuf *buf, int64_t max_b);
RainRes_Int_Int rain_file_write_chunk(const Rain_File *f, const Rain_ByteBuf *buf);
RainRes_Int_Int rain_file_seek(const Rain_File *f, int64_t off);
RainRes_Int_Int rain_file_size(const Rain_File *f);
RainRes_Unit_Int rain_file_sync_fd(const Rain_File *f);
int rain_file_close(Rain_File f);
RainRes_UdpSocket_Int rain_udp_bind(int64_t port);
int64_t rain_udp_local_port(const Rain_UdpSocket *u);
RainRes_Int_Int rain_udp_send_to(const Rain_UdpSocket *u, int64_t port, const Rain_ByteBuf *buf);
RainRes_Unit_Int rain_udp_set_timeout(const Rain_UdpSocket *u, int64_t ms);
RainRes_UdpPacket_Int rain_udp_recv_from_buf(const Rain_UdpSocket *u, Rain_ByteBuf *buf,
    int64_t max_b);
int rain_udp_close(Rain_UdpSocket u);
bool rain_dir_list_contains(const Rain_List_Bytes *xs, const char *s, size_t n);
RainRes_Unit_Int rain_dir_create(const Rain_Bytes *path);
RainRes_Bytes_Int rain_dir_temp(void);
RainRes_Unit_Int rain_dir_remove(const Rain_Bytes *path);
RainRes_List_Bytes_Int rain_dir_list(const Rain_Bytes *path);
RainRes_FileStat_Int rain_file_stat(const Rain_Bytes *path);
RainRes_Bytes_Int rain_file_realpath(const Rain_Bytes *path);
RainRes_Unit_Int rain_file_chmod(const Rain_Bytes *path, int64_t mode);
RainRes_Unit_Int rain_file_touch(const Rain_Bytes *path);
RainRes_Bool_Int rain_file_is_symlink(const Rain_Bytes *path);
bool rain_file_is_executable(const Rain_Bytes *path);
bool rain_file_matches_regular(const Rain_Bytes *path, const Rain_Bytes *data, int64_t mode);
RainRes_Dir_Int rain_dir_open(const Rain_Bytes *path);
int rain_dir_close(Rain_Dir d);
RainRes_File_Int rain_dir_open_file(const Rain_Dir *d, const Rain_Bytes *rel, int64_t mode);
RainRes_FileStat_Int rain_dir_stat(const Rain_Dir *d, const Rain_Bytes *rel);
RainRes_List_Bytes_Int rain_dir_list_dir(const Rain_Dir *d, const Rain_Bytes *rel);
RainRes_Unit_Int rain_dir_create_sub(const Rain_Dir *d, const Rain_Bytes *rel);
int rain_sim_dns_register(const Rain_Bytes *host, const Rain_Bytes *ip);
RainRes_List_Bytes_Int rain_dns_resolve(const Rain_Bytes *host);
RainRes_TcpListener_Int rain_tcp_listen_addr(const Rain_Bytes *host, int64_t port);
RainRes_TcpStream_Int rain_tcp_connect(const Rain_Bytes *host, int64_t port);
RainRes_UdpSocket_Int rain_udp_bind_addr(const Rain_Bytes *host, int64_t port);
RainRes_Int_Int rain_udp_send_to_addr(const Rain_UdpSocket *u, const Rain_Bytes *host,
    int64_t port, const Rain_ByteBuf *buf);
RainRes_UnixListener_Int rain_unix_listen(const Rain_Bytes *path);
RainRes_UnixStream_Int rain_unix_accept(const Rain_UnixListener *l);
RainRes_UnixStream_Int rain_unix_connect(const Rain_Bytes *path);
RainRes_Int_Int rain_unix_send_buf(const Rain_UnixStream *s, const Rain_ByteBuf *b);
RainRes_Int_Int rain_unix_recv_buf(const Rain_UnixStream *s, Rain_ByteBuf *b, int64_t max_b);
RainRes_Unit_Int rain_unix_set_timeout(const Rain_UnixStream *s, int64_t ms);
int rain_unix_close_stream(Rain_UnixStream s);
int rain_unix_close_listener(Rain_UnixListener l);
int rain_entropy_mock_seed(int64_t seed);
int64_t rain_entropy_u64(void);
RainRes_Int_Int rain_entropy_fill(Rain_ByteBuf *buf, int64_t len);
int64_t rain_clock_wall_ms(void);
int rain_clock_sleep_ms(int64_t ms);
int rain_proc_mock_register(const Rain_Bytes *cmd, int64_t code, const Rain_Bytes *out,
    const Rain_Bytes *err);
RainRes_Int_Int rain_proc_run(const Rain_Bytes *cmd, const Rain_List_Bytes *args,
    Rain_ByteBuf *ob, Rain_ByteBuf *eb);
RainRes_Int_Int rain_proc_run_inherit(const Rain_Bytes *cmd, const Rain_List_Bytes *args,
    const Rain_Bytes *cwd, const Rain_List_Bytes *env);
RainRes_Int_Int rain_proc_run_ex(const Rain_Bytes *cmd, const Rain_List_Bytes *args,
    const Rain_List_Bytes *opts, const Rain_Bytes *stdin_data,
    Rain_ByteBuf *ob, Rain_ByteBuf *eb);
int rain_stdio_mock_push_input(const Rain_Bytes *line);
RainRes_Int_Int rain_stdio_read_line(Rain_ByteBuf *buf, int64_t max_b);
RainRes_Int_Int rain_stdio_read_bytes(Rain_ByteBuf *buf, int64_t max_b);
RainRes_Bool_Int rain_stdio_poll_readable(int64_t timeout_ms);
void rain_signal_scope_enter(Rain_SignalFrame *frame, bool is_os);
void rain_signal_scope_exit(void *raw);
RainRes_Unit_Int rain_signal_listen(int64_t sig);
int rain_signal_mock_raise(int64_t sig);
int64_t rain_signal_poll(void);
RainRes_Int_Int rain_signal_wait(int64_t ms);

#define g_rain_caps (*rain_current_caps())
#define g_rain_mock_clock_ms (*rain_current_mock_clock())

#include <stdatomic.h>
#ifndef __has_feature
#define __has_feature(x) 0
#endif

#if !RAIN_IS_FREESTANDING && !defined(RAIN_WASM_RT)
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#define RAIN_TLS _Thread_local
typedef jmp_buf Rain_JmpBuf;
#define RAIN_ISO_SETJMP(jb) setjmp(jb)
#if !defined(RAIN_SIM_MODE) && !defined(__SANITIZE_THREAD__) && !__has_feature(thread_sanitizer)
#if defined(__linux__)
#define RAIN_COWN_USE_FUTEX 1
typedef _Atomic uint32_t Rain_CownMutex;
_Static_assert(sizeof(Rain_CownMutex) == 4u, "futex word size");
_Static_assert(_Alignof(Rain_CownMutex) >= 4u, "futex word alignment");
enum { RAIN_COWN_UNLOCKED, RAIN_COWN_LOCKED, RAIN_COWN_CONTENDED };
void rain_cown_wake_one(Rain_CownMutex *m);
static inline void rain_cown_hdr_init(Rain_CownMutex *m) { atomic_init(m, RAIN_COWN_UNLOCKED); }
static inline void rain_cown_hdr_destroy(Rain_CownMutex *m) { (void)m; }
static inline bool rain_cown_try_lock(Rain_CownMutex *m) {
    uint32_t expected = RAIN_COWN_UNLOCKED;
    return atomic_compare_exchange_strong_explicit(
        m, &expected, RAIN_COWN_LOCKED, memory_order_acquire, memory_order_relaxed);
}
static inline void rain_cown_futex_unlock(Rain_CownMutex *m, memory_order order) {
    uint32_t prev = atomic_exchange_explicit(m, RAIN_COWN_UNLOCKED, order);
    assert(prev != RAIN_COWN_UNLOCKED);
    if (__builtin_expect(prev == RAIN_COWN_CONTENDED, 0)) rain_cown_wake_one(m);
}
static inline void rain_cown_unlock_one(Rain_CownMutex *m) {
    rain_cown_futex_unlock(m, memory_order_release);
}
#elif defined(__APPLE__)
#include <os/lock.h>
#define RAIN_COWN_USE_UNFAIR 1
typedef os_unfair_lock Rain_CownMutex;
static inline void rain_cown_hdr_init(Rain_CownMutex *m) { *m = OS_UNFAIR_LOCK_INIT; }
static inline void rain_cown_hdr_destroy(Rain_CownMutex *m) { (void)m; }
static inline void rain_cown_unlock_one(Rain_CownMutex *m) { os_unfair_lock_unlock(m); }
#endif
#endif
#if !defined(RAIN_COWN_USE_FUTEX) && !defined(RAIN_COWN_USE_UNFAIR)
typedef pthread_mutex_t Rain_CownMutex;
static inline void rain_cown_hdr_init(Rain_CownMutex *m) { (void)pthread_mutex_init(m, NULL); }
static inline void rain_cown_hdr_destroy(Rain_CownMutex *m) { (void)pthread_mutex_destroy(m); }
static inline void rain_cown_unlock_one(Rain_CownMutex *m) { (void)pthread_mutex_unlock(m); }
#endif
#else
#define RAIN_TLS
typedef uint32_t Rain_CownMutex;
typedef uintptr_t Rain_JmpBuf;
#define RAIN_ISO_SETJMP(jb) ((void)(jb), 0)
static inline void rain_cown_hdr_init(Rain_CownMutex *m) { *m = 0u; }
static inline void rain_cown_hdr_destroy(Rain_CownMutex *m) { (void)m; }
static inline void rain_cown_unlock_one(Rain_CownMutex *m) { *m = 0u; }
#endif

typedef struct { Rain_CownMutex mu; _Atomic uint64_t version; uint64_t cid; } Rain_CownHeader;
typedef struct Rain_ScopeTask Rain_ScopeTask;
typedef struct {
    Rain_ScopeTask *tasks;
    _Atomic uint32_t pending;
    bool fibers;
} Rain_Scope;
typedef struct { void *data; void (*drop)(void *); } Rain_FiberSlot;
enum {
    RAIN_SLOT_CAPS, RAIN_SLOT_UNWIND, RAIN_SLOT_STORE, RAIN_SLOT_CLOCK, RAIN_SLOT_DIR,
    RAIN_SLOT_PROC, RAIN_SLOT_STDIO, RAIN_SLOT_INPUT, RAIN_SLOT_ENTROPY, RAIN_SLOT_COUNT
};
typedef struct { Rain_FiberSlot slots[RAIN_SLOT_COUNT]; } Rain_FiberLocals;
typedef struct {
    Rain_JmpBuf jb;
    uint32_t cleanup_mark;
    int64_t trap_code;
    bool unwinding;
} Rain_IsolateFrame;
typedef struct {
    Rain_CleanupEntry inl_cleanups[RAIN_CLEANUP_MAX];
    Rain_CleanupEntry *heap_cleanups;
    Rain_IsolateFrame isolates[RAIN_ISOLATE_MAX];
    uint32_t cleanup_top, cleanup_cap, isolate_top, foreign_floor, cu_floor;
} Rain_Unwind;

typedef struct { Rain_CownHeader **ptrs; uint32_t uniq; } Rain_WhenLockCtx;
typedef struct {
    _Atomic unsigned pending, enabled;
    int sim_id;
#ifndef RAIN_SIM_MODE
    int fd[2];
#endif
} Rain_SignalChannel;

struct Rain_SignalFrame {
    Rain_CapCtx prev_caps;
    Rain_SignalChannel mock;
    _Atomic unsigned os_listened;
    bool is_os, has_pipe;
};

typedef struct {
    void (*notify_cowns)(void);
    void (*wait_versions)(Rain_CownHeader **ptrs, const uint64_t *snaps, uint32_t count);
    int (*wait_fd)(int fd, bool want_wr, int64_t to_ms);
    void (*sleep_ms)(int64_t ms);
    void (*forget_fd)(int fd);
} Rain_FiberHooks;
extern Rain_FiberHooks g_rain_fiber_hooks;

extern RAIN_TLS int64_t g_rain_test_exp;
extern RAIN_TLS int64_t g_rain_test_got;
extern RAIN_TLS int64_t g_rain_test_fail_line;
extern RAIN_TLS bool g_rain_test_has_eq;
extern RAIN_TLS bool g_rain_test_eq_unsigned;
extern RAIN_TLS Rain_FiberLocals *g_rain_fiber_locals;
extern RAIN_TLS Rain_Unwind g_rain_thread_unwind;
extern RAIN_TLS Rain_CapCtx g_rain_thread_caps;

bool rain_test_should_run(const char *tname);
void rain_test_json_begin(const char *mod_name);
void rain_test_json_case(bool first, const char *tname, bool is_ok, int64_t code,
    int64_t line, bool has_eq, bool eq_unsigned, int64_t exp_v, int64_t got_v);
void rain_test_json_end(uint32_t passed, uint32_t failed, uint32_t skipped);

#if RAIN_IS_FREESTANDING && !defined(RAIN_WASM_RT)
static inline bool rain_fiber_active(void) { return false; }
#else
static inline bool rain_fiber_active(void) { return g_rain_fiber_locals != NULL; }
static inline Rain_Unwind *rain_existing_unwind(void) {
    if (__builtin_expect(g_rain_fiber_locals == NULL, 1)) return &g_rain_thread_unwind;
    return (Rain_Unwind *)g_rain_fiber_locals->slots[RAIN_SLOT_UNWIND].data;
}
Rain_Unwind *rain_current_unwind(void);
bool rain_unwind_grow(Rain_Unwind *unwind);
static inline Rain_CleanupEntry *rain_unwind_entries(Rain_Unwind *u) {
    return u->heap_cleanups != NULL ? u->heap_cleanups : u->inl_cleanups;
}
static inline uint32_t rain_cleanup_push(Rain_CleanupFn fn, void *ctx) {
    Rain_Unwind *unwind = rain_existing_unwind();
#if !defined(RAIN_WASM_RT)
    if (__builtin_expect(!unwind || unwind->isolate_top == 0u, 1)) return 0u;
#else
    if (__builtin_expect(!unwind, 0)) return 0u;
#endif
    uint32_t mark = unwind->cleanup_top;
    uint32_t cap = unwind->cleanup_cap ? unwind->cleanup_cap : RAIN_CLEANUP_MAX;
    if (__builtin_expect(mark >= cap, 0)) {
        if (!rain_unwind_grow(unwind)) rain_core_abort();
    }
    rain_unwind_entries(unwind)[mark] = (Rain_CleanupEntry){ fn, ctx };
    unwind->cleanup_top = mark + 1u;
    return mark;
}
static inline void rain_cleanup_pop_to(uint32_t mark) {
    Rain_Unwind *unwind = rain_existing_unwind();
    if (__builtin_expect(!unwind || unwind->cleanup_top <= mark, 1)) return;
    unwind->cleanup_top = mark;
}

typedef struct {
    Rain_FiberLocals *prev_fiber;
    Rain_CapCtx prev_caps;
    Rain_FpState host_fp;
    uint32_t prev_floor;
    uint32_t prev_cu_floor;
} Rain_ForeignEntryGuard;
Rain_ForeignEntryGuard rain_foreign_enter(void);
void rain_foreign_exit(const Rain_ForeignEntryGuard *g);
#endif

extern int g_rain_argc;
extern char **g_rain_argv;
extern _Atomic uint64_t g_rain_cown_seq;
extern _Atomic uint32_t g_rain_cown_waiters_total;
void rain_cown_lock_one(Rain_CownHeader *h);
uint32_t rain_cown_acquire_all(Rain_CownHeader **ptrs, uint32_t count);
void rain_cown_release_all(Rain_CownHeader **ptrs, uint32_t uniq);
void rain_cu_when(void *p);
void rain_cu_when_one(void *p);
bool rain_cown_bump_versions(Rain_CownHeader **ptrs, const bool *is_mut, uint32_t count);
void rain_cown_broadcast_if_waiters(void);
void rain_cown_wait_versions(Rain_CownHeader **ptrs, const uint64_t *snaps, uint32_t count);
#if !defined(RAIN_SIM_MODE) && !defined(RAIN_WASM_RT) && !RAIN_IS_FREESTANDING
static inline void rain_cown_acquire_one(Rain_CownHeader *h) {
#if defined(RAIN_COWN_USE_FUTEX)
    if (__builtin_expect(!rain_cown_try_lock(&h->mu), 0)) rain_cown_lock_one(h);
#elif defined(RAIN_COWN_USE_UNFAIR)
    os_unfair_lock_lock(&h->mu);
#else
    if (__builtin_expect(pthread_mutex_trylock(&h->mu) != 0, 0)) {
        rain_cown_lock_one(h);
    }
#endif
}
static inline void rain_cown_unlock_one_hdr(Rain_CownHeader *h) {
    rain_cown_unlock_one(&h->mu);
}
static inline void rain_cown_release_one(Rain_CownHeader *h, bool is_mut) {
    if (is_mut) {
        uint64_t v = atomic_load_explicit(&h->version, memory_order_relaxed);
        atomic_store_explicit(&h->version, v + 1ull, memory_order_release);
    }
#if defined(RAIN_COWN_USE_FUTEX)
    rain_cown_futex_unlock(&h->mu, is_mut ? memory_order_seq_cst : memory_order_release);
#if !defined(__x86_64__) && !defined(__i386__)
    if (is_mut) atomic_thread_fence(memory_order_seq_cst);
#endif
#else
    rain_cown_unlock_one(&h->mu);
    if (is_mut) atomic_thread_fence(memory_order_seq_cst);
#endif
    if (is_mut && __builtin_expect(
            atomic_load_explicit(&g_rain_cown_waiters_total, memory_order_seq_cst) > 0u, 0)) {
        rain_cown_broadcast_if_waiters();
    }
}
#else
void rain_cown_acquire_one(Rain_CownHeader *h);
void rain_cown_unlock_one_hdr(Rain_CownHeader *h);
void rain_cown_release_one(Rain_CownHeader *h, bool is_mut);
#endif
void rain_spawn_launch(Rain_Scope *group, void *(*fn)(void *), const void *arg, size_t size);
void rain_scope_join(void *raw);

#ifdef RAIN_SIM_MODE
extern uint32_t g_rain_sim_kinds;
extern uint32_t g_rain_sim_rate;
extern bool g_rain_sim_use_mask;
extern uint64_t *g_rain_sim_mask;
extern uint32_t g_rain_sim_ev_max;
extern uint32_t g_rain_sim_events;
extern int64_t g_rain_sim_clock;
#endif

#if RAIN_IS_FREESTANDING && !defined(RAIN_WASM_RT)
extern Rain_Unwind g_rain_bare_unwind;
#define g_rain_cleanup_top (g_rain_bare_unwind.cleanup_top)
#define g_rain_isolates (g_rain_bare_unwind.isolates)
#define g_rain_isolate_top (g_rain_bare_unwind.isolate_top)
#else
#define g_rain_cleanup_top (rain_current_unwind()->cleanup_top)
#define g_rain_isolates (rain_current_unwind()->isolates)
#define g_rain_isolate_top (rain_current_unwind()->isolate_top)
#endif

#endif
