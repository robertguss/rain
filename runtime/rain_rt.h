#ifndef RAIN_RT_H
#define RAIN_RT_H
#pragma STDC FP_CONTRACT OFF
#ifdef __linux__
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#endif
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <math.h>
#include <setjmp.h>
#include <pthread.h>
#include <stdatomic.h>
#if !defined(__x86_64__) && !defined(__aarch64__)
#include <fenv.h>
#endif

typedef struct { pthread_mutex_t mu; _Atomic uint64_t version; uint64_t cid; } Rain_CownHeader;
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
enum {
    RAIN_SIM_NET = 1u, RAIN_SIM_FILES = 2u, RAIN_SIM_CLOCK = 4u, RAIN_SIM_OOM = 8u,
    RAIN_SIM_SCHED = 16u, RAIN_SIM_CRASH = 32u, RAIN_SIM_EV_MIN = 64u,
    RAIN_SIM_EV_MAX = 4096u, RAIN_SIM_EV_HARD_MAX = 262144u,
    RAIN_SIM_TASK_MAX = 4096u, RAIN_SIM_WAIT_MAX = 64u
};
enum { RAIN_ISOLATE_MAX = 32u, RAIN_CLEANUP_MAX = 512u };
typedef void (*Rain_CleanupFn)(void *);
typedef struct { Rain_CleanupFn fn; void *ctx; } Rain_CleanupEntry;
typedef struct { bool *armed; void *val; Rain_CleanupFn fn; } Rain_ErrDeferCtx;
void rain_cu_errdefer(void *ctx);
typedef struct {
    jmp_buf jb;
    uint32_t cleanup_mark;
    int64_t trap_code;
    bool unwinding;
} Rain_IsolateFrame;
typedef struct {
    Rain_CleanupEntry inl_cleanups[RAIN_CLEANUP_MAX];
    Rain_CleanupEntry *heap_cleanups;
    Rain_IsolateFrame isolates[RAIN_ISOLATE_MAX];
    uint32_t cleanup_top, cleanup_cap, isolate_top, foreign_floor;
} Rain_Unwind;
enum { RAIN_BYTES_SSO_MAX = 23u, RAIN_BYTES_HEAP_TAG = 0xFFu };
#define RAIN_BYTES_MAX 2147483647u
#define RAIN_LIST_MAX 2147483647u
#define RAIN_MAP_MAX_CAP 1073741824u
#define RAIN_MAP_MAX_LEN 939524096u
typedef struct {
    union { struct { uint8_t *ptr;
    uint32_t len;
    uint32_t cap;
    } heap;
    uint8_t inl[RAIN_BYTES_SSO_MAX+1u];
    } u;
    uint8_t pad[7];
    uint8_t tag;
} Rain_Bytes;
_Static_assert(sizeof(Rain_Bytes) == 32u, "Rain_Bytes must be 32 bytes");
typedef struct { const uint8_t *ptr; uint32_t len; } Rain_Slice;
typedef struct { const uint8_t *ptr; } Rain_WireView;
typedef void *Rain_ExternPtr;
typedef struct { uint8_t *data; uint32_t len; uint32_t cap; } Rain_ByteBuf;
typedef struct { int fd; uint16_t port; } Rain_TcpListener;
typedef struct { int fd; } Rain_TcpStream;
typedef struct { int fd; int mode; } Rain_File;
typedef struct { int fd; uint16_t port; } Rain_UdpSocket;
typedef struct { int64_t port; int64_t len; } Rain_UdpPacket;
typedef struct { int fd; char root[1025]; } Rain_Dir;
typedef struct { int fd; } Rain_UnixListener;
typedef struct { int fd; } Rain_UnixStream;
typedef struct { int64_t size; bool is_dir; int64_t mtime_ms; } Rain_FileStat;

typedef struct Rain_List_Bytes { Rain_Bytes *items; uint32_t len; uint32_t cap; } Rain_List_Bytes;
typedef struct RainRes_Int_Int { bool is_ok; int64_t ok; int64_t err; } RainRes_Int_Int;
typedef struct RainRes_u64_Int { bool is_ok; uint64_t ok; int64_t err; } RainRes_u64_Int;
typedef struct RainRes_Float64_Int { bool is_ok; double ok; int64_t err; } RainRes_Float64_Int;
typedef struct RainRes_f32_Int { bool is_ok; float ok; int64_t err; } RainRes_f32_Int;
typedef struct RainRes_Unit_Int { bool is_ok; int ok; int64_t err; } RainRes_Unit_Int;
typedef struct RainRes_Slice_Int { bool is_ok; Rain_Slice ok; int64_t err; } RainRes_Slice_Int;
typedef struct RainRes_Bytes_Int { bool is_ok; Rain_Bytes ok; int64_t err; } RainRes_Bytes_Int;
typedef struct RainRes_Bool_Int { bool is_ok; bool ok; int64_t err; } RainRes_Bool_Int;
typedef struct RainRes_ByteBuf_Int {
    bool is_ok;
    Rain_ByteBuf ok;
    int64_t err;
} RainRes_ByteBuf_Int;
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
typedef struct RainRes_List_Bytes_Int {
    bool is_ok;
    Rain_List_Bytes ok;
    int64_t err;
} RainRes_List_Bytes_Int;
typedef struct { Rain_CownHeader **ptrs; uint32_t uniq; } Rain_WhenLockCtx;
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
#ifndef RAIN_SIM_MODE
static inline bool rain_sim_fault(uint32_t k, const char *kn, const char *op) {
    (void)k; (void)kn; (void)op; return false;
}
static inline void rain_sim_sched_yield(void) {}
static inline int rain_sim_yield(void) { return 0; }
static inline bool rain_sim_is_active(void) { return false; }
static inline bool rain_sim_fault_fired(int64_t code) {
    (void)code; return false;
}
static inline int rain_sim_net_partition(int64_t a, int64_t b) {
    (void)a; (void)b; return 0;
}
static inline int rain_sim_net_heal(void) { return 0; }
static inline int rain_sim_crash_recover(void) { return 0; }
#endif
extern _Thread_local int64_t g_rain_test_exp;
extern _Thread_local int64_t g_rain_test_got;
extern _Thread_local int64_t g_rain_test_fail_line;
extern _Thread_local bool g_rain_test_has_eq;
extern _Thread_local Rain_FiberLocals *g_rain_fiber_locals;
extern _Thread_local Rain_Unwind g_rain_thread_unwind;
extern _Thread_local Rain_CapCtx g_rain_thread_caps;
static inline bool rain_fiber_active(void) { return g_rain_fiber_locals != NULL; }
static inline Rain_Unwind *rain_existing_unwind(void) {
    if (__builtin_expect(g_rain_fiber_locals == NULL, 1)) return &g_rain_thread_unwind;
    return (Rain_Unwind *)g_rain_fiber_locals->slots[RAIN_SLOT_UNWIND].data;
}
Rain_Unwind *rain_current_unwind(void);
#ifdef RAIN_RELEASE
static inline void rain_alloc_inc(void) {}
static inline void rain_alloc_dec(void) {}
#else
void rain_alloc_inc(void);
void rain_alloc_dec(void);
#endif
bool rain_unwind_grow(Rain_Unwind *unwind);
static inline Rain_CleanupEntry *rain_unwind_entries(Rain_Unwind *u) {
    return u->heap_cleanups != NULL ? u->heap_cleanups : u->inl_cleanups;
}
static inline uint32_t rain_cleanup_push(Rain_CleanupFn fn, void *ctx) {
    Rain_Unwind *unwind = rain_existing_unwind();
    if (__builtin_expect(!unwind || unwind->isolate_top == 0u, 1)) return 0u;
    uint32_t mark = unwind->cleanup_top;
    uint32_t cap = unwind->cleanup_cap ? unwind->cleanup_cap : RAIN_CLEANUP_MAX;
    if (__builtin_expect(mark >= cap, 0)) {
        if (!rain_unwind_grow(unwind)) abort();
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
_Noreturn void rain_trap(int64_t code);
int rain_panic(int64_t code);
uint64_t rain_map_next_seed(void);
bool rain_buf_grow(Rain_ByteBuf *b, uint32_t add);
RainRes_ByteBuf_Int rain_buf_new(int64_t cap);
int rain_buf_free(Rain_ByteBuf b);
static inline void rain_drop_ByteBuf(Rain_ByteBuf *b) {
    if (b->data != NULL) { free(b->data); rain_alloc_dec(); }
    b->data = NULL; b->len = 0u; b->cap = 0u;
}
static inline void rain_cu_drop_ByteBuf(void *p) { rain_drop_ByteBuf((Rain_ByteBuf *)p); }
static inline void rain_drop_Res_ByteBuf_Int(RainRes_ByteBuf_Int *p) {
    if (p->is_ok) rain_drop_ByteBuf(&p->ok);
    memset(p, 0, sizeof(*p));
}
static inline void rain_cu_drop_Res_ByteBuf_Int(void *p) {
    rain_drop_Res_ByteBuf_Int((RainRes_ByteBuf_Int *)p);
}
static inline bool rain_clone_try_ByteBuf(const Rain_ByteBuf *s, Rain_ByteBuf *o) {
    uint32_t cap = s->len > 0u ? s->len : (s->cap > 0u ? s->cap : 16u);
    RainRes_ByteBuf_Int r = rain_buf_new((int64_t)cap);
    if (!r.is_ok) { memset(o, 0, sizeof(*o)); return false; }
    if (s->len > 0u) memcpy(r.ok.data, s->data, s->len);
    r.ok.len = s->len;
    *o = r.ok;
    return true;
}
static inline bool rain_clone_try_Res_ByteBuf_Int(const RainRes_ByteBuf_Int *s,
                                                  RainRes_ByteBuf_Int *o) {
    *o = *s;
    if (s->is_ok) return rain_clone_try_ByteBuf(&s->ok, &o->ok);
    return true;
}
static inline int64_t rain_buf_len(const Rain_ByteBuf *b) { return (int64_t)b->len; }
static inline int64_t rain_buf_cap(const Rain_ByteBuf *b) { return (int64_t)b->cap; }
static inline int rain_buf_clear(Rain_ByteBuf *b) { b->len = 0u; return 0; }
static inline RainRes_Unit_Int rain_buf_consume_front(Rain_ByteBuf *b, int64_t n) {
    if (n < 0 || (uint64_t)n > (uint64_t)b->len)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    if (n > 0) {
        uint32_t rem = b->len - (uint32_t)n;
        if (rem > 0u) memmove(b->data, b->data + (uint32_t)n, rem);
        b->len = rem;
    }
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Int_Int rain_buf_byte_at(const Rain_ByteBuf *b, int64_t i) {
    if (i < 0 || (uint64_t)i >= (uint64_t)b->len)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)b->data[i] };
}
static inline RainRes_Unit_Int rain_buf_push_byte(Rain_ByteBuf *b, int64_t v) {
    if (__builtin_expect((uint64_t)v > 255ull, 0))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    if (__builtin_expect(b->len >= b->cap, 0)) {
        if (!rain_buf_grow(b, 1u)) return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    }
    b->data[b->len++] = (uint8_t)v;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Unit_Int rain_buf_append_raw(Rain_ByteBuf *b, const uint8_t *p, uint32_t n) {
    if (__builtin_expect(b->cap - b->len < n, 0)) {
        if (!rain_buf_grow(b, n)) return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    }
    if (n > 0u) memcpy(b->data + b->len, p, n);
    b->len += n;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Unit_Int rain_buf_append_slice(Rain_ByteBuf *b, Rain_Slice s) {
    return rain_buf_append_raw(b, s.ptr, s.len);
}
static inline RainRes_Slice_Int rain_raw_slice(const uint8_t *p, uint32_t bl,
                                               int64_t s, int64_t n) {
    if (s < 0 || n < 0 || (uint64_t)s + (uint64_t)n > (uint64_t)bl)
        return (RainRes_Slice_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Slice_Int){ .is_ok = true,
        .ok = { .ptr = p + (uint32_t)s, .len = (uint32_t)n } };
}
static inline RainRes_Slice_Int rain_buf_slice(const Rain_ByteBuf *b, int64_t s, int64_t n) {
    return rain_raw_slice(b->data, b->len, s, n);
}
RainRes_Unit_Int rain_buf_append_u64(Rain_ByteBuf *b, uint64_t x);
RainRes_Unit_Int rain_buf_append_float(Rain_ByteBuf *b, double x);
RainRes_Unit_Int rain_buf_append_f32(Rain_ByteBuf *b, float x);
RainRes_Unit_Int rain_buf_append_json_float(Rain_ByteBuf *b, double x);
RainRes_Unit_Int rain_buf_append_json_f32(Rain_ByteBuf *b, float x);
RainRes_Float64_Int rain_slice_parse_float(Rain_Slice s);
RainRes_f32_Int rain_slice_parse_f32(Rain_Slice s);
extern int g_rain_argc;
extern char **g_rain_argv;
extern _Atomic uint64_t g_rain_cown_seq;
void rain_cown_lock_one(Rain_CownHeader *h);
uint32_t rain_cown_acquire_all(Rain_CownHeader **ptrs, uint32_t count);
void rain_cown_release_all(Rain_CownHeader **ptrs, uint32_t uniq);
void rain_cu_when(void *p);
bool rain_cown_bump_versions(Rain_CownHeader **ptrs, const bool *is_mut, uint32_t count);
void rain_cown_broadcast_if_waiters(void);
void rain_cown_wait_versions(Rain_CownHeader **ptrs, const uint64_t *snaps, uint32_t count);
#ifndef RAIN_SIM_MODE
void rain_spawn_launch(Rain_Scope *group, void *(*fn)(void *), const void *arg, size_t size);
#endif
#ifndef RAIN_SIM_MODE
void rain_scope_join(void *raw);
#endif
#ifdef RAIN_SIM_MODE
extern uint32_t g_rain_sim_kinds;
#endif
#ifdef RAIN_SIM_MODE
extern uint32_t g_rain_sim_rate;
#endif
#ifdef RAIN_SIM_MODE
extern bool g_rain_sim_use_mask;
#endif
#ifdef RAIN_SIM_MODE
extern uint64_t *g_rain_sim_mask;
#endif
#ifdef RAIN_SIM_MODE
extern uint32_t g_rain_sim_ev_max;
#endif
#ifdef RAIN_SIM_MODE
extern uint32_t g_rain_sim_events;
#endif
#ifdef RAIN_SIM_MODE
extern int64_t g_rain_sim_clock;
#endif
#ifdef RAIN_SIM_MODE
bool rain_sim_fault(uint32_t kind, const char *kn, const char *op);
#endif
#ifdef RAIN_SIM_MODE
void rain_spawn_launch(Rain_Scope *group, void *(*fn)(void *), const void *arg, size_t size);
#endif
#ifdef RAIN_SIM_MODE
void rain_scope_join(void *raw);
#endif
#ifdef RAIN_SIM_MODE
void rain_sim_sched_yield(void);
#endif
#ifdef RAIN_SIM_MODE
int rain_sim_yield(void);
#endif
#ifdef RAIN_SIM_MODE
bool rain_sim_is_active(void);
#endif
#ifdef RAIN_SIM_MODE
bool rain_sim_fault_fired(int64_t code);
#endif
#ifdef RAIN_SIM_MODE
int rain_sim_crash_recover(void);
#endif
#ifdef RAIN_SIM_MODE
int rain_sim_net_partition(int64_t a, int64_t b);
#endif
#ifdef RAIN_SIM_MODE
int rain_sim_net_heal(void);
#endif
Rain_CapCtx *rain_current_caps(void);
void rain_cu_cap(void *p);
int64_t rain_net_handler_kind(void);
RainRes_Bytes_Int rain_net_loopback_roundtrip(const Rain_Bytes *in);
RainRes_Bytes_Int rain_tcp_echo_roundtrip(const Rain_Bytes *in);
int64_t *rain_current_mock_clock(void);
RainRes_Unit_Int rain_file_sync(const Rain_Bytes *path);
RainRes_Int_Int rain_file_write(const Rain_Bytes *path, const Rain_Bytes *content);
RainRes_Bytes_Int rain_file_read(const Rain_Bytes *path);
int64_t rain_clock_now_ms(void);
int rain_clock_tick(int64_t delta_ms);
int64_t rain_process_id(void);
int rain_env_mock_set(const Rain_Bytes *k, const Rain_Bytes *v);
RainRes_Bytes_Int rain_env_get(const Rain_Bytes *k);
int64_t rain_stdio_write(const Rain_Bytes *msg);
int64_t rain_stdio_write_raw(const Rain_Bytes *msg);
int64_t rain_stdio_write_err(const Rain_Bytes *msg);
int64_t rain_stdio_write_err_raw(const Rain_Bytes *msg);
int64_t rain_stdio_mock_len(void);
bool rain_slice_ct_eq(Rain_Slice a, Rain_Slice b);
int64_t rain_args_count(void);
RainRes_Bytes_Int rain_args_get(int64_t idx);
RainRes_Int_Int rain_file_write_buf(const Rain_Bytes *path, const Rain_ByteBuf *b);
RainRes_ByteBuf_Int rain_file_read_buf(const Rain_Bytes *path, int64_t cap);
RainRes_Int_Int rain_file_append_buf(const Rain_Bytes *path, const Rain_ByteBuf *b);
RainRes_Unit_Int rain_file_rename(const Rain_Bytes *oldp, const Rain_Bytes *newp);
RainRes_Unit_Int rain_file_remove(const Rain_Bytes *path);
bool rain_file_exists(const Rain_Bytes *path);
RainRes_TcpListener_Int rain_tcp_listen(int64_t port);
int64_t rain_tcp_local_port(const Rain_TcpListener *l);
RainRes_TcpStream_Int rain_tcp_accept(const Rain_TcpListener *l);
RainRes_TcpStream_Int rain_tcp_accept_for( const Rain_TcpListener *l, int64_t ms);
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
RainRes_Dir_Int rain_dir_open(const Rain_Bytes *path);
int rain_dir_close(Rain_Dir d);
RainRes_File_Int rain_dir_open_file( const Rain_Dir *d, const Rain_Bytes *rel, int64_t mode);
RainRes_FileStat_Int rain_dir_stat( const Rain_Dir *d, const Rain_Bytes *rel);
RainRes_List_Bytes_Int rain_dir_list_dir( const Rain_Dir *d, const Rain_Bytes *rel);
RainRes_Unit_Int rain_dir_create_sub( const Rain_Dir *d, const Rain_Bytes *rel);
int rain_sim_dns_register(const Rain_Bytes *host, const Rain_Bytes *ip);
RainRes_List_Bytes_Int rain_dns_resolve(const Rain_Bytes *host);
RainRes_TcpListener_Int rain_tcp_listen_addr( const Rain_Bytes *host, int64_t port);
RainRes_TcpStream_Int rain_tcp_connect( const Rain_Bytes *host, int64_t port);
RainRes_UdpSocket_Int rain_udp_bind_addr( const Rain_Bytes *host, int64_t port);
RainRes_Int_Int rain_udp_send_to_addr( const Rain_UdpSocket *u, const Rain_Bytes *host,
    int64_t port, const Rain_ByteBuf *buf);
RainRes_UnixListener_Int rain_unix_listen(const Rain_Bytes *path);
RainRes_UnixStream_Int rain_unix_accept(const Rain_UnixListener *l);
RainRes_UnixStream_Int rain_unix_connect(const Rain_Bytes *path);
RainRes_Int_Int rain_unix_send_buf( const Rain_UnixStream *s, const Rain_ByteBuf *b);
RainRes_Int_Int rain_unix_recv_buf( const Rain_UnixStream *s, Rain_ByteBuf *b, int64_t max_b);
RainRes_Unit_Int rain_unix_set_timeout( const Rain_UnixStream *s, int64_t ms);
int rain_unix_close_stream(Rain_UnixStream s);
int rain_unix_close_listener(Rain_UnixListener l);
int rain_entropy_mock_seed(int64_t seed);
int64_t rain_entropy_u64(void);
RainRes_Int_Int rain_entropy_fill(Rain_ByteBuf *buf, int64_t len);
int64_t rain_clock_wall_ms(void);
int rain_clock_sleep_ms(int64_t ms);
int rain_proc_mock_register( const Rain_Bytes *cmd, int64_t code, const Rain_Bytes *out,
    const Rain_Bytes *err);
RainRes_Int_Int rain_proc_run( const Rain_Bytes *cmd, const Rain_List_Bytes *args,
    Rain_ByteBuf *ob, Rain_ByteBuf *eb);
int rain_stdio_mock_push_input(const Rain_Bytes *line);
RainRes_Int_Int rain_stdio_read_line(Rain_ByteBuf *buf, int64_t max_b);
void rain_signal_scope_enter(Rain_SignalFrame *frame, bool is_os);
void rain_signal_scope_exit(void *raw);
RainRes_Unit_Int rain_signal_listen(int64_t sig);
int rain_signal_mock_raise(int64_t sig);
int64_t rain_signal_poll(void);
RainRes_Int_Int rain_signal_wait(int64_t ms);
#define g_rain_cleanup_top (rain_current_unwind()->cleanup_top)
#define g_rain_isolates (rain_current_unwind()->isolates)
#define g_rain_isolate_top (rain_current_unwind()->isolate_top)
#define g_rain_caps (*rain_current_caps())
#define g_rain_mock_clock_ms (*rain_current_mock_clock())
static inline int rain_print_int(int64_t x) {
    printf("%lld\n", (long long)x); return 0;
}
static inline int rain_print_u64(uint64_t x) {
    printf("%llu\n", (unsigned long long)x); return 0;
}
static inline RainRes_Int_Int rain_div_checked(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = a / b };
}
static inline RainRes_Int_Int rain_rem_checked(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = a % b };
}
static inline RainRes_Int_Int rain_div_floor(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    int64_t q = a / b; int64_t r = a % b;
    if (r != 0 && ((r < 0) != (b < 0))) q -= 1;
    return (RainRes_Int_Int){ .is_ok = true, .ok = q };
}
static inline RainRes_Int_Int rain_div_ceil(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    int64_t q = a / b; int64_t r = a % b;
    if (r != 0 && ((r < 0) == (b < 0))) q += 1;
    return (RainRes_Int_Int){ .is_ok = true, .ok = q };
}
static inline RainRes_Int_Int rain_div_exact(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    if (a % b != 0) return (RainRes_Int_Int){ .is_ok = false, .err = 3 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = a / b };
}
static inline RainRes_Int_Int rain_add_checked(int64_t a, int64_t b) {
    int64_t r = 0; if (__builtin_add_overflow(a, b, &r))
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = r };
}
static inline RainRes_Int_Int rain_sub_checked(int64_t a, int64_t b) {
    int64_t r = 0; if (__builtin_sub_overflow(a, b, &r))
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = r };
}
static inline RainRes_Int_Int rain_mul_checked(int64_t a, int64_t b) {
    int64_t r = 0; if (__builtin_mul_overflow(a, b, &r))
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = r };
}
static inline int64_t rain_div_unchecked(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1)) rain_trap(90LL);
    return a / b;
}
static inline int64_t rain_mod_trap(int64_t a, int64_t b) {
    if (b == 0 || (a == INT64_MIN && b == -1)) rain_trap(90LL);
    return a % b;
}
static inline int64_t rain_add_trap(int64_t a, int64_t b) {
    int64_t r = 0; if (__builtin_add_overflow(a, b, &r)) rain_trap(91LL);
    return r;
}
static inline int64_t rain_sub_trap(int64_t a, int64_t b) {
    int64_t r = 0; if (__builtin_sub_overflow(a, b, &r)) rain_trap(91LL);
    return r;
}
static inline int64_t rain_mul_trap(int64_t a, int64_t b) {
    int64_t r = 0; if (__builtin_mul_overflow(a, b, &r)) rain_trap(91LL);
    return r;
}
static inline int64_t rain_neg_trap(int64_t a) {
    if (a == INT64_MIN) rain_trap(91LL); return -a;
}
static inline int64_t rain_shl(int64_t a, int64_t b) {
    if (b < 0 || b >= 64) return 0;
    return (int64_t)((uint64_t)a << (uint32_t)b);
}
static inline int64_t rain_shr(int64_t a, int64_t b) {
    if (b < 0 || b >= 64) return a < 0 ? -1 : 0;
    uint64_t u = (uint64_t)a >> (uint32_t)b;
    if (a < 0 && b > 0) u |= (~0ULL << (64u - (uint32_t)b));
    return (int64_t)u;
}
static inline uint8_t rain_byte_trap(int64_t v) {
    if (v < 0 || v > 255) rain_trap(92LL); return (uint8_t)v;
}

static inline double rain_float_canon(double x) {
    if (isnan(x)) { uint64_t b = 0x7ff8000000000000ull; double d;
        memcpy(&d, &b, 8u); return d; }
    return x;
}
static inline int64_t rain_float_to_bits(double x) {
    double c = rain_float_canon(x); uint64_t b = 0ull;
    memcpy(&b, &c, 8u); return (int64_t)b;
}
static inline double rain_float_from_bits(int64_t bits) {
    uint64_t b = (uint64_t)bits; double d = 0.0;
    memcpy(&d, &b, 8u); return rain_float_canon(d);
}
static inline uint64_t rain_float64_order_key(double x) {
    uint64_t b = 0ull;
    if (isnan(x)) { b = 0x7ff8000000000000ull; }
    else if (x == 0.0) { b = 0ull; }
    else { memcpy(&b, &x, 8u); }
    return (b >> 63u) ? ~b : (b ^ 0x8000000000000000ull);
}
static inline double rain_int_to_float(int64_t x) { return (double)x; }
static inline RainRes_Int_Int rain_float_to_int(double x) {
    if (isnan(x) || isinf(x) || x < -9223372036854775808.0 ||
        x >= 9223372036854775808.0)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)x };
}
static inline bool rain_float_is_nan(double x) { return isnan(x) != 0; }
static inline bool rain_float_is_finite(double x) { return isfinite(x) != 0; }
static inline double rain_float_abs(double x) { return fabs(x); }
static inline double rain_float_sqrt(double x) { return sqrt(x); }
static inline double rain_float_floor(double x) { return floor(x); }
static inline double rain_float_ceil(double x) { return ceil(x); }
static inline double rain_float_trunc(double x) { return trunc(x); }
static inline double rain_float_min(double a, double b) {
    if (isnan(a) || isnan(b)) return rain_float_canon(NAN);
    if (a == 0.0 && b == 0.0) return signbit(a) ? a : b;
    return a < b ? a : b;
}
static inline double rain_float_max(double a, double b) {
    if (isnan(a) || isnan(b)) return rain_float_canon(NAN);
    if (a == 0.0 && b == 0.0) return signbit(a) ? b : a;
    return a > b ? a : b;
}
static inline double rain_float_fma(double a, double b, double c) {
    return fma(a, b, c);
}
static inline int rain_print_float(double x) {
    if (isnan(x)) { puts("NaN"); return 0; }
    if (isinf(x)) { puts(signbit(x) ? "-Inf" : "Inf"); return 0; }
    printf("%.17g\n", x == 0.0 ? 0.0 : x); return 0;
}
static inline float rain_f32_canon(float x) {
    if (isnan(x)) {
        uint32_t b = 0x7fc00000u; float f = 0.0f;
        memcpy(&f, &b, 4u); return f;
    }
    return x;
}
static inline uint32_t rain_f32_to_bits(float x) {
    float c = rain_f32_canon(x); uint32_t b = 0u;
    memcpy(&b, &c, 4u); return b;
}
static inline float rain_f32_from_bits(uint32_t b) {
    float f = 0.0f; memcpy(&f, &b, 4u); return rain_f32_canon(f);
}
static inline uint32_t rain_f32_order_key(float x) {
    uint32_t b = 0u;
    if (isnan(x)) { b = 0x7fc00000u; }
    else if (x == 0.0f) { b = 0u; }
    else { memcpy(&b, &x, 4u); }
    return (b >> 31u) ? ~b : (b ^ 0x80000000u);
}
static inline bool rain_f32_is_nan(float x) { return isnan(x) != 0; }
static inline bool rain_f32_is_finite(float x) { return isfinite(x) != 0; }
static inline float rain_f32_abs(float x) { return fabsf(x); }
static inline float rain_f32_sqrt(float x) { return rain_f32_canon(sqrtf(x)); }
static inline float rain_f32_floor(float x) { return rain_f32_canon(floorf(x)); }
static inline float rain_f32_ceil(float x) { return rain_f32_canon(ceilf(x)); }
static inline float rain_f32_trunc(float x) { return rain_f32_canon(truncf(x)); }
static inline float rain_f32_min(float a, float b) {
    if (isnan(a) || isnan(b)) return rain_f32_canon(NAN);
    if (a == 0.0f && b == 0.0f) return signbit(a) ? a : b;
    return a < b ? a : b;
}
static inline float rain_f32_max(float a, float b) {
    if (isnan(a) || isnan(b)) return rain_f32_canon(NAN);
    if (a == 0.0f && b == 0.0f) return signbit(a) ? b : a;
    return a > b ? a : b;
}
static inline float rain_f32_fma(float a, float b, float c) {
    return rain_f32_canon(fmaf(a, b, c));
}
static inline int rain_print_f32(float x) {
    if (isnan(x)) { puts("NaN"); return 0; }
    if (isinf(x)) { puts(signbit(x) ? "-Inf" : "Inf"); return 0; }
    printf("%.9g\n", x == 0.0f ? 0.0 : (double)x); return 0;
}
#if defined(__x86_64__)
typedef struct { uint32_t mxcsr; uint16_t x87cw; } Rain_FpState;
static inline Rain_FpState rain_fp_save(void) {
    Rain_FpState s = {0};
    __asm__ volatile("stmxcsr %0" : "=m"(s.mxcsr) : : "memory");
    __asm__ volatile("fnstcw %0" : "=m"(s.x87cw) : : "memory");
    return s;
}
static inline void rain_fp_restore(Rain_FpState s) {
    __asm__ volatile("ldmxcsr %0" : : "m"(s.mxcsr) : "memory");
    __asm__ volatile("fldcw %0" : : "m"(s.x87cw) : "memory");
}
static inline void rain_fp_set_canonical(void) {
    Rain_FpState s = { .mxcsr = 0x1F80u, .x87cw = 0x037Fu };
    rain_fp_restore(s);
}
#elif defined(__aarch64__)
typedef struct { uint64_t fpcr; } Rain_FpState;
static inline Rain_FpState rain_fp_save(void) {
    Rain_FpState s = {0};
    __asm__ volatile("mrs %0, fpcr" : "=r"(s.fpcr) : : "memory");
    return s;
}
static inline void rain_fp_restore(Rain_FpState s) {
    __asm__ volatile("msr fpcr, %0" : : "r"(s.fpcr) : "memory");
}
static inline void rain_fp_set_canonical(void) {
    Rain_FpState s = { .fpcr = 0ULL };
    rain_fp_restore(s);
}
#else
typedef fenv_t Rain_FpState;
static inline Rain_FpState rain_fp_save(void) {
    Rain_FpState s; (void)fegetenv(&s); return s;
}
static inline void rain_fp_restore(Rain_FpState s) { (void)fesetenv(&s); }
static inline void rain_fp_set_canonical(void) { (void)fesetenv(FE_DFL_ENV); }
#endif
typedef struct {
    Rain_FiberLocals *prev_fiber;
    Rain_CapCtx prev_caps;
    Rain_FpState host_fp;
    uint32_t prev_floor;
} Rain_ForeignEntryGuard;
Rain_ForeignEntryGuard rain_foreign_enter(void);
void rain_foreign_exit(const Rain_ForeignEntryGuard *g);

static inline const uint8_t *rain_bytes_ptr(const Rain_Bytes *b) {
    return b->tag == RAIN_BYTES_HEAP_TAG ? b->u.heap.ptr : b->u.inl;
}
static inline uint8_t *rain_bytes_mut_ptr(Rain_Bytes *b) {
    return b->tag == RAIN_BYTES_HEAP_TAG ? b->u.heap.ptr : b->u.inl;
}
static inline uint32_t rain_bytes_raw_len(const Rain_Bytes *b) {
    return b->tag == RAIN_BYTES_HEAP_TAG ? b->u.heap.len : (uint32_t)b->tag;
}
static inline void rain_drop_Bytes(Rain_Bytes *b) {
    if (__builtin_expect(b->tag == RAIN_BYTES_HEAP_TAG, 0)) {
        if (b->u.heap.ptr != NULL) { free(b->u.heap.ptr); rain_alloc_dec(); }
        b->u.heap.ptr = NULL; b->u.heap.len = 0u; b->u.heap.cap = 0u;
    }
    b->tag = 0u;
}
static inline void rain_cu_drop_Bytes(void *p) { rain_drop_Bytes((Rain_Bytes *)p); }
static inline bool rain_bytes_reserve(Rain_Bytes *b, uint32_t need) {
    if (need > RAIN_BYTES_MAX) return false;
    if (b->tag != RAIN_BYTES_HEAP_TAG) {
        if (need <= RAIN_BYTES_SSO_MAX) return true;
        if (rain_sim_fault(RAIN_SIM_OOM, "oom", "bytes_grow"))
            return false;
        uint64_t nc = 32ull;
        while (nc < (uint64_t)need && nc < (uint64_t)RAIN_BYTES_MAX) nc *= 2ull;
        if (nc > (uint64_t)RAIN_BYTES_MAX) nc = (uint64_t)RAIN_BYTES_MAX;
        uint8_t *p = (uint8_t *)malloc((size_t)nc + 1u);
        if (!p) return false;
        uint32_t old_n = (uint32_t)b->tag;
        if (old_n > 0u) memcpy(p, b->u.inl, old_n);
        p[old_n] = 0u; rain_alloc_inc();
        memset(b, 0, sizeof(*b)); b->u.heap.ptr = p;
        b->u.heap.len = old_n; b->u.heap.cap = (uint32_t)nc;
        b->tag = RAIN_BYTES_HEAP_TAG; return true;
    }
    if (need <= b->u.heap.cap) return true;
    if (rain_sim_fault(RAIN_SIM_OOM, "oom", "bytes_grow")) return false;
    uint64_t nc = b->u.heap.cap < 32u ? 32ull : (uint64_t)b->u.heap.cap;
    while (nc < (uint64_t)need && nc < (uint64_t)RAIN_BYTES_MAX) nc *= 2ull;
    if (nc > (uint64_t)RAIN_BYTES_MAX) nc = (uint64_t)RAIN_BYTES_MAX;
    uint8_t *np = (uint8_t *)realloc(b->u.heap.ptr, (size_t)nc + 1u);
    if (!np) return false;
    b->u.heap.ptr = np; b->u.heap.cap = (uint32_t)nc; return true;
}
static inline bool rain_bytes_from_raw(const uint8_t *s, uint32_t n, Rain_Bytes *out) {
    memset(out, 0, sizeof(*out));
    if (n <= RAIN_BYTES_SSO_MAX) {
        if (n > 0u) memcpy(out->u.inl, s, n);
        out->u.inl[n] = 0u; out->tag = (uint8_t)n; return true;
    }
    if (!rain_bytes_reserve(out, n)) return false;
    memcpy(out->u.heap.ptr, s, n); out->u.heap.ptr[n] = 0u;
    out->u.heap.len = n; return true;
}
static inline bool rain_clone_try_Bytes(const Rain_Bytes *s, Rain_Bytes *o) {
    if (__builtin_expect(s->tag != RAIN_BYTES_HEAP_TAG, 1)) { *o = *s; return true; }
    return rain_bytes_from_raw(s->u.heap.ptr, s->u.heap.len, o);
}
static inline RainRes_Bytes_Int rain_bytes_clone(const Rain_Bytes *s) {
    Rain_Bytes out;
    if (!rain_clone_try_Bytes(s, &out))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
static inline Rain_Bytes rain_bytes_lit(const char *s, uint32_t n) {
    Rain_Bytes b; memset(&b, 0, sizeof(b));
    if (n <= RAIN_BYTES_SSO_MAX) {
        if (n > 0u) memcpy(b.u.inl, s, n);
        b.u.inl[n] = 0u; b.tag = (uint8_t)n; return b;
    }
    uint8_t *p = (uint8_t *)malloc((size_t)n + 1u); if (!p) abort();
    memcpy(p, s, n); p[n] = 0u; rain_alloc_inc();
    b.u.heap.ptr = p; b.u.heap.len = n; b.u.heap.cap = n;
    b.tag = RAIN_BYTES_HEAP_TAG; return b;
}
static inline Rain_Bytes rain_clone_Bytes(const Rain_Bytes *s) {
    if (s->tag != RAIN_BYTES_HEAP_TAG) return *s;
    return rain_bytes_lit((const char *)s->u.heap.ptr, s->u.heap.len);
}
static inline int64_t rain_bytes_len(const Rain_Bytes *b) {
    return (int64_t)rain_bytes_raw_len(b);
}
static inline int rain_bytes_print(const Rain_Bytes *b) {
    fwrite(rain_bytes_ptr(b), 1, rain_bytes_raw_len(b), stdout);
    putchar('\n'); return 0;
}
static inline RainRes_Unit_Int rain_bytes_push_byte(Rain_Bytes *b, int64_t v) {
    uint32_t n = rain_bytes_raw_len(b);
    if (v < 0 || v > 255 || n >= RAIN_BYTES_MAX || !rain_bytes_reserve(b, n + 1u))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    uint8_t *p = rain_bytes_mut_ptr(b); p[n] = (uint8_t)v; p[n + 1u] = 0u;
    if (b->tag == RAIN_BYTES_HEAP_TAG) b->u.heap.len = n + 1u;
    else b->tag = (uint8_t)(n + 1u);
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Slice_Int rain_bytes_slice(const Rain_Bytes *b, int64_t s, int64_t n) {
    uint32_t bl = rain_bytes_raw_len(b);
    if (s < 0 || n < 0 || (uint64_t)s + (uint64_t)n > (uint64_t)bl)
        return (RainRes_Slice_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Slice_Int){ .is_ok = true,
        .ok = { .ptr = rain_bytes_ptr(b) + (uint32_t)s, .len = (uint32_t)n } };
}
static inline int64_t rain_slice_len(Rain_Slice s) { return (int64_t)s.len; }
static inline int rain_slice_print(Rain_Slice s) {
    fwrite(s.ptr, 1, s.len, stdout); putchar('\n'); return 0;
}
static inline RainRes_Int_Int rain_slice_byte_at(Rain_Slice s, int64_t i) {
    if (i < 0 || (uint64_t)i >= (uint64_t)s.len)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)s.ptr[i] };
}
static inline bool rain_slice_eq(Rain_Slice a, Rain_Slice b) {
    if (a.len != b.len) return false;
    return a.len == 0u || memcmp(a.ptr, b.ptr, a.len) == 0;
}
static inline void rain_drop_Res_Bytes_Int(RainRes_Bytes_Int *p);
static inline bool rain_clone_try_Res_Bytes_Int(const RainRes_Bytes_Int *s, RainRes_Bytes_Int *o);
static inline RainRes_Bytes_Int rain_clone_Res_Bytes_Int(const RainRes_Bytes_Int *s);
static inline void rain_drop_Res_Bytes_Int(RainRes_Bytes_Int *p) {
    if (p->is_ok) rain_drop_Bytes(&p->ok);
    memset(p, 0, sizeof(*p));
}
static inline bool rain_clone_try_Res_Bytes_Int(const RainRes_Bytes_Int *s, RainRes_Bytes_Int *o) {
    *o = *s;
    if (s->is_ok) return rain_clone_try_Bytes(&s->ok, &o->ok);
    return true;
}
static inline RainRes_Bytes_Int rain_clone_Res_Bytes_Int(const RainRes_Bytes_Int *s) {
    RainRes_Bytes_Int o = *s;
    if (s->is_ok) o.ok = rain_clone_Bytes(&s->ok);
    return o;
}
static inline void rain_cu_drop_Res_Bytes_Int(void *p) {
    rain_drop_Res_Bytes_Int((RainRes_Bytes_Int *)p);
}

enum { RAIN_DECIMAL_MAX = 20u };
_Static_assert(sizeof("-9223372036854775808") - 1u == RAIN_DECIMAL_MAX, "signed decimal");
static inline Rain_Slice rain_decimal(uint8_t digits[static RAIN_DECIMAL_MAX], int64_t n) {
    static const char pairs[201] =
        "00010203040506070809101112131415161718192021222324252627282930313233343536373839"
        "40414243444546474849505152535455565758596061626364656667686970717273747576777879"
        "8081828384858687888990919293949596979899";
    uint64_t magnitude = n < 0 ? 0ull - (uint64_t)n : (uint64_t)n;
    uint32_t start = RAIN_DECIMAL_MAX;
    while (magnitude >= 100ull) {
        uint64_t q = magnitude / 100ull;
        uint32_t r = (uint32_t)(magnitude - q * 100ull) * 2u;
        magnitude = q;
        start -= 2u;
        digits[start] = (uint8_t)pairs[r];
        digits[start + 1u] = (uint8_t)pairs[r + 1u];
    }
    if (magnitude >= 10ull) {
        uint32_t r = (uint32_t)magnitude * 2u;
        start -= 2u;
        digits[start] = (uint8_t)pairs[r];
        digits[start + 1u] = (uint8_t)pairs[r + 1u];
    } else {
        digits[--start] = (uint8_t)('0' + magnitude);
    }
    if (n < 0) digits[--start] = '-';
    assert(start < RAIN_DECIMAL_MAX);
    return (Rain_Slice){ .ptr = digits + start, .len = RAIN_DECIMAL_MAX - start };
}
static inline RainRes_Unit_Int rain_buf_append_bytes(Rain_ByteBuf *b, const Rain_Bytes *s) {
    return rain_buf_append_raw(b, rain_bytes_ptr(s), rain_bytes_raw_len(s));
}
static inline RainRes_Unit_Int rain_buf_append_int(Rain_ByteBuf *b, int64_t n) {
    uint8_t digits[RAIN_DECIMAL_MAX];
    Rain_Slice text = rain_decimal(digits, n);
    return rain_buf_append_raw(b, text.ptr, text.len);
}
static inline RainRes_Int_Int rain_bytes_byte_at(const Rain_Bytes *b, int64_t i) {
    uint32_t bl = rain_bytes_raw_len(b);
    if (i < 0 || (uint64_t)i >= (uint64_t)bl)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)rain_bytes_ptr(b)[i] };
}
static inline bool rain_bytes_eq(const Rain_Bytes *a, const Rain_Bytes *b) {
    uint32_t al = rain_bytes_raw_len(a); uint32_t bl = rain_bytes_raw_len(b);
    return al == bl && (al == 0u || memcmp(rain_bytes_ptr(a), rain_bytes_ptr(b), al) == 0);
}
static inline RainRes_Unit_Int rain_bytes_append(Rain_Bytes *d, const Rain_Bytes *s) {
    uint32_t dl = rain_bytes_raw_len(d); uint32_t sl = rain_bytes_raw_len(s);
    if ((uint64_t)dl + (uint64_t)sl > (uint64_t)RAIN_BYTES_MAX || !rain_bytes_reserve(d, dl + sl))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    uint8_t *dp = rain_bytes_mut_ptr(d);
    if (sl > 0u) memcpy(dp + dl, rain_bytes_ptr(s), sl);
    dp[dl + sl] = 0u;
    if (d->tag == RAIN_BYTES_HEAP_TAG) d->u.heap.len = dl + sl;
    else d->tag = (uint8_t)(dl + sl);
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Unit_Int rain_bytes_append_int(Rain_Bytes *d, int64_t n) {
    uint8_t digits[RAIN_DECIMAL_MAX];
    Rain_Slice text = rain_decimal(digits, n);
    uint32_t length = rain_bytes_raw_len(d);
    if ((uint64_t)length + (uint64_t)text.len > (uint64_t)RAIN_BYTES_MAX ||
        !rain_bytes_reserve(d, length + text.len))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
    uint8_t *dest = rain_bytes_mut_ptr(d);
    memcpy(dest + length, text.ptr, text.len);
    length += text.len;
    dest[length] = 0u;
    if (d->tag == RAIN_BYTES_HEAP_TAG) d->u.heap.len = length;
    else d->tag = (uint8_t)length;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Bytes_Int rain_bytes_from_slice(Rain_Slice s) {
    Rain_Bytes b;
    if (!rain_bytes_from_raw(s.ptr, s.len, &b))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = b };
}
static inline bool rain_slice_eq_bytes(Rain_Slice s, const Rain_Bytes *b) {
    uint32_t bl = rain_bytes_raw_len(b);
    return s.len == bl && (s.len == 0u || memcmp(s.ptr, rain_bytes_ptr(b), s.len) == 0);
}
static inline RainRes_Int_Int rain_slice_find_byte(Rain_Slice s, int64_t start, int64_t ch) {
    if (start < 0 || (uint64_t)start >= (uint64_t)s.len || ch < 0 || ch > 255)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    const void *hit = memchr(s.ptr + (uint32_t)start, (int)ch, (size_t)(s.len - (uint32_t)start));
    if (!hit) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)((const uint8_t *)hit - s.ptr) };
}
static inline RainRes_Int_Int rain_slice_parse_int(Rain_Slice s) {
    if (s.len == 0u) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    uint32_t i = 0u; bool neg = false;
    if (s.ptr[0] == '-') { neg = true; i = 1u; }
    if (i >= s.len) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    int64_t acc = 0;
    for (; i < s.len; i++) {
        uint8_t c = s.ptr[i];
        if (c < '0' || c > '9') return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
        int64_t d = (int64_t)(c - '0');
        if (__builtin_mul_overflow(acc, 10, &acc) ||
            __builtin_add_overflow(acc, neg ? -d : d, &acc))
            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    }
    return (RainRes_Int_Int){ .is_ok = true, .ok = acc };
}
static inline RainRes_u64_Int rain_slice_parse_u64(Rain_Slice s) {
    if (s.len == 0u) return (RainRes_u64_Int){ .is_ok = false, .err = 1 };
    uint64_t acc = 0ull;
    for (uint32_t i = 0u; i < s.len; i++) {
        uint8_t c = s.ptr[i];
        if (c < '0' || c > '9') return (RainRes_u64_Int){ .is_ok = false, .err = 1 };
        uint64_t d = (uint64_t)(c - '0');
        if (__builtin_mul_overflow(acc, 10ull, &acc) ||
            __builtin_add_overflow(acc, d, &acc))
            return (RainRes_u64_Int){ .is_ok = false, .err = 2 };
    }
    return (RainRes_u64_Int){ .is_ok = true, .ok = acc };
}
static inline uint64_t rain_mix_u64(uint64_t z) {
    z += 0x9e3779b97f4a7c15ull;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
static inline uint64_t rain_wymix(uint64_t a, uint64_t b) {
#ifdef __SIZEOF_INT128__
    __uint128_t p = (__uint128_t)a * (__uint128_t)b;
    return (uint64_t)p ^ (uint64_t)(p >> 64);
#else
    return rain_mix_u64(a ^ b);
#endif
}
static inline uint64_t rain_load_u64(const uint8_t *p) {
    uint64_t v = 0ull; memcpy(&v, p, 8u); return v;
}
static inline uint32_t rain_load_u32(const uint8_t *p) {
    uint32_t v = 0u; memcpy(&v, p, 4u); return v;
}
static inline uint64_t rain_hash_bytes_keyed(const uint8_t *p, uint32_t n, uint64_t seed) {
    const uint64_t k0 = 0xa0761d6478bd642full;
    const uint64_t k1 = 0xe7037ed1a0b428dbull;
    const uint64_t k2 = 0x8ebc6af09c88c6e3ull;
    uint64_t s = seed ^ rain_wymix(seed ^ k0, k1);
    uint64_t a = 0ull, b = 0ull;
    if (n <= 16u) {
        if (n >= 4u) {
            uint32_t m = (n >> 3u) << 2u;
            a = ((uint64_t)rain_load_u32(p) << 32u) | (uint64_t)rain_load_u32(p + m);
            b = ((uint64_t)rain_load_u32(p + n - 4u) << 32u) |
                (uint64_t)rain_load_u32(p + n - 4u - m);
        } else if (n > 0u) {
            a = ((uint64_t)p[0] << 16u) | ((uint64_t)p[n >> 1u] << 8u) | (uint64_t)p[n - 1u];
        }
    } else {
        uint32_t rem = n;
        const uint8_t *q = p;
        while (rem > 16u) {
            s = rain_wymix(rain_load_u64(q) ^ k1, rain_load_u64(q + 8u) ^ s);
            q += 16u; rem -= 16u;
        }
        a = rain_load_u64(p + n - 16u);
        b = rain_load_u64(p + n - 8u);
    }
    return rain_wymix(k1 ^ (uint64_t)n, rain_wymix(a ^ k1, b ^ s) ^ k2);
}
static inline int64_t rain_hash_raw_bytes(const uint8_t *p, uint32_t n) {
    return (int64_t)rain_hash_bytes_keyed(p, n, 0x5241494e563039ull);
}
static inline int64_t rain_cmp_raw_bytes(const uint8_t *a, uint32_t an, const uint8_t *b,
    uint32_t bn) {
    uint32_t mn = an < bn ? an : bn;
    if (mn > 0u) { int c = memcmp(a, b, mn); if (c != 0) return c < 0 ? -1LL : 1LL; }
    return an < bn ? -1LL : (an > bn ? 1LL : 0LL);
}
static inline bool rain___trait_Eq_Int_eq(const int64_t *a, const int64_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_Bool_eq(const bool *a, const bool *b) { return *a == *b; }
static inline bool rain___trait_Eq_Bytes_eq(const Rain_Bytes *a, const Rain_Bytes *b) {
    uint32_t al = rain_bytes_raw_len(a); uint32_t bl = rain_bytes_raw_len(b);
    return al == bl && (al == 0u || memcmp(rain_bytes_ptr(a), rain_bytes_ptr(b), al) == 0);
}
static inline bool rain___trait_Eq_Slice_eq(const Rain_Slice *a, const Rain_Slice *b) {
    return a->len == b->len && (a->len == 0u || memcmp(a->ptr, b->ptr, a->len) == 0);
}
static inline int64_t rain___trait_Hash_Int_hash(
    const int64_t *x) { return (int64_t)rain_mix_u64((uint64_t)(*x)); }
static inline int64_t rain___trait_Hash_Bool_hash(
    const bool *x) { return (int64_t)rain_mix_u64(*x ? 1ull : 0ull); }
static inline int64_t rain___trait_Hash_Bytes_hash(
    const Rain_Bytes *x) { return rain_hash_raw_bytes(rain_bytes_ptr(x), rain_bytes_raw_len(x)); }
static inline int64_t rain___trait_Hash_Slice_hash(
    const Rain_Slice *x) { return rain_hash_raw_bytes(x->ptr, x->len); }
static inline int64_t rain___trait_Ord_Int_cmp(const int64_t *a,
    const int64_t *b) { return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL); }
static inline int64_t rain___trait_Ord_Bool_cmp(const bool *a,
    const bool *b) { return ((int64_t)*a) - ((int64_t)*b); }
static inline int64_t rain___trait_Ord_Bytes_cmp(const Rain_Bytes *a,
    const Rain_Bytes *b) { return rain_cmp_raw_bytes(rain_bytes_ptr(a), rain_bytes_raw_len(a),
        rain_bytes_ptr(b), rain_bytes_raw_len(b)); }
static inline int64_t rain___trait_Ord_Slice_cmp(const Rain_Slice *a,
    const Rain_Slice *b) { return rain_cmp_raw_bytes(a->ptr, a->len, b->ptr, b->len); }
static inline bool rain___trait_Eq_Float64_eq(const double *a,
    const double *b) { return rain_float64_order_key(*a) == rain_float64_order_key(*b); }
static inline int64_t rain___trait_Hash_Float64_hash(
    const double *x) { return (int64_t)rain_mix_u64(rain_float64_order_key(*x)); }
static inline int64_t rain___trait_Ord_Float64_cmp(const double *a, const double *b) {
    uint64_t ka = rain_float64_order_key(*a);
    uint64_t kb = rain_float64_order_key(*b);
    return ka < kb ? -1LL : (ka > kb ? 1LL : 0LL);
}
static inline bool rain___trait_Eq_f32_eq(const float *a, const float *b) {
    return rain_f32_order_key(*a) == rain_f32_order_key(*b);
}
static inline int64_t rain___trait_Hash_f32_hash(const float *x) {
    return (int64_t)rain_mix_u64((uint64_t)rain_f32_order_key(*x));
}
static inline int64_t rain___trait_Ord_f32_cmp(const float *a, const float *b) {
    uint32_t ka = rain_f32_order_key(*a);
    uint32_t kb = rain_f32_order_key(*b);
    return ka < kb ? -1LL : (ka > kb ? 1LL : 0LL);
}
static inline bool rain___trait_Eq_u8_eq(const uint8_t *a, const uint8_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_u16_eq(const uint16_t *a, const uint16_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_u32_eq(const uint32_t *a, const uint32_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_u64_eq(const uint64_t *a, const uint64_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_i8_eq(const int8_t *a, const int8_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_i16_eq(const int16_t *a, const int16_t *b) { return *a == *b; }
static inline bool rain___trait_Eq_i32_eq(const int32_t *a, const int32_t *b) { return *a == *b; }
static inline int64_t rain___trait_Hash_u8_hash(const uint8_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(*x));
}
static inline int64_t rain___trait_Hash_u16_hash(const uint16_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(*x));
}
static inline int64_t rain___trait_Hash_u32_hash(const uint32_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(*x));
}
static inline int64_t rain___trait_Hash_u64_hash(const uint64_t *x) {
    return (int64_t)rain_mix_u64(*x);
}
static inline int64_t rain___trait_Hash_i8_hash(const int8_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(int64_t)(*x));
}
static inline int64_t rain___trait_Hash_i16_hash(const int16_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(int64_t)(*x));
}
static inline int64_t rain___trait_Hash_i32_hash(const int32_t *x) {
    return (int64_t)rain_mix_u64((uint64_t)(int64_t)(*x));
}
static inline int64_t rain___trait_Ord_u8_cmp(const uint8_t *a, const uint8_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_u16_cmp(const uint16_t *a, const uint16_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_u32_cmp(const uint32_t *a, const uint32_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_u64_cmp(const uint64_t *a, const uint64_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_i8_cmp(const int8_t *a, const int8_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_i16_cmp(const int16_t *a, const int16_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline int64_t rain___trait_Ord_i32_cmp(const int32_t *a, const int32_t *b) {
    return (*a > *b) ? 1LL : ((*a < *b) ? -1LL : 0LL);
}
static inline bool rain___trait_Eq_ExternPtr_eq(const Rain_ExternPtr *a,
                                                const Rain_ExternPtr *b) {
    return (uintptr_t)*a == (uintptr_t)*b;
}
static inline int64_t rain___trait_Hash_ExternPtr_hash(const Rain_ExternPtr *x) {
    return (int64_t)rain_mix_u64((uint64_t)(uintptr_t)*x);
}

static inline uint32_t rain_map_round_cap(int64_t cap) {
    if (cap < 0 || cap > (int64_t)RAIN_MAP_MAX_LEN) return 0u;
    uint64_t want = cap <= 4 ? 8ull : (uint64_t)cap;
    uint64_t c = 8ull;
    while (c < want && c < (uint64_t)RAIN_MAP_MAX_CAP) c <<= 1u;
    if (want * 8ull > c * 7ull && c < (uint64_t)RAIN_MAP_MAX_CAP) c <<= 1u;
    return (uint32_t)c;
}
static inline uint16_t rain_rd_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8u));
}
static inline uint16_t rain_rd_u16_be(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8u) | (uint16_t)p[1]);
}
static inline uint32_t rain_rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8u) |
           ((uint32_t)p[2] << 16u) | ((uint32_t)p[3] << 24u);
}
static inline uint32_t rain_rd_u32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24u) | ((uint32_t)p[1] << 16u) |
           ((uint32_t)p[2] << 8u) | (uint32_t)p[3];
}
static inline uint64_t rain_rd_u64_le(const uint8_t *p) {
    return (uint64_t)rain_rd_u32_le(p) |
           ((uint64_t)rain_rd_u32_le(p + 4u) << 32u);
}
static inline uint64_t rain_rd_u64_be(const uint8_t *p) {
    return ((uint64_t)rain_rd_u32_be(p) << 32u) |
           (uint64_t)rain_rd_u32_be(p + 4u);
}
static inline void rain_wr_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8u);
}
static inline void rain_wr_u16_be(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8u); p[1] = (uint8_t)v;
}
static inline void rain_wr_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8u);
    p[2] = (uint8_t)(v >> 16u); p[3] = (uint8_t)(v >> 24u);
}
static inline void rain_wr_u32_be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24u); p[1] = (uint8_t)(v >> 16u);
    p[2] = (uint8_t)(v >> 8u); p[3] = (uint8_t)v;
}
static inline void rain_wr_u64_le(uint8_t *p, uint64_t v) {
    rain_wr_u32_le(p, (uint32_t)v);
    rain_wr_u32_le(p + 4u, (uint32_t)(v >> 32u));
}
static inline void rain_wr_u64_be(uint8_t *p, uint64_t v) {
    rain_wr_u32_be(p, (uint32_t)(v >> 32u));
    rain_wr_u32_be(p + 4u, (uint32_t)v);
}
static inline float rain_rd_f32_le(const uint8_t *p) {
    uint32_t b = rain_rd_u32_le(p); float f; memcpy(&f, &b, 4u); return rain_f32_canon(f);
}
static inline float rain_rd_f32_be(const uint8_t *p) {
    uint32_t b = rain_rd_u32_be(p); float f; memcpy(&f, &b, 4u); return rain_f32_canon(f);
}
static inline double rain_rd_f64_le(const uint8_t *p) {
    uint64_t b = rain_rd_u64_le(p); double d; memcpy(&d, &b, 8u); return rain_float_canon(d);
}
static inline double rain_rd_f64_be(const uint8_t *p) {
    uint64_t b = rain_rd_u64_be(p); double d; memcpy(&d, &b, 8u); return rain_float_canon(d);
}
static inline void rain_wr_f32_le(uint8_t *p, float v) {
    uint32_t b = 0x7fc00000u;
    if (!isnan(v)) memcpy(&b, &v, 4u);
    rain_wr_u32_le(p, b);
}
static inline void rain_wr_f32_be(uint8_t *p, float v) {
    uint32_t b = 0x7fc00000u;
    if (!isnan(v)) memcpy(&b, &v, 4u);
    rain_wr_u32_be(p, b);
}
static inline void rain_wr_f64_le(uint8_t *p, double v) {
    double c = rain_float_canon(v); uint64_t b = 0ull; memcpy(&b, &c, 8u);
    rain_wr_u64_le(p, b);
}
static inline void rain_wr_f64_be(uint8_t *p, double v) {
    double c = rain_float_canon(v); uint64_t b = 0ull; memcpy(&b, &c, 8u);
    rain_wr_u64_be(p, b);
}
enum { RAIN_UDP_PAYLOAD_MAX = 65507u };
static inline RainRes_List_Bytes_Int rain_list_new_Bytes(int64_t cap) {
    if (cap <= 0 || cap > (int64_t)RAIN_LIST_MAX)
        return (RainRes_List_Bytes_Int){ .is_ok = false, .err = 1 };
    if ((uint64_t)cap > SIZE_MAX / sizeof(Rain_Bytes) ||
        rain_sim_fault(RAIN_SIM_OOM, "oom", "list_new"))
        return (RainRes_List_Bytes_Int){ .is_ok = false, .err = 2 };
    Rain_Bytes *p = (Rain_Bytes *)malloc((size_t)cap * sizeof(Rain_Bytes));
    if (!p) return (RainRes_List_Bytes_Int){ .is_ok = false, .err = 2 };
    rain_alloc_inc();
    return (RainRes_List_Bytes_Int){ .is_ok = true,
        .ok = { .items = p, .len = 0u, .cap = (uint32_t)cap } };
}
static inline int rain_list_free_Bytes(Rain_List_Bytes xs) {
    if (xs.items) { for (uint32_t i = 0u; i < xs.len; i++) rain_drop_Bytes(&xs.items[i]); }
    if (xs.items) rain_alloc_dec();
    free(xs.items); return 0;
}
static inline void rain_drop_List_Bytes(Rain_List_Bytes *p) {
    (void)rain_list_free_Bytes(*p);
    memset(p, 0, sizeof(*p));
}
static inline void rain_cu_drop_List_Bytes(void *p) {
    rain_drop_List_Bytes((Rain_List_Bytes *)p);
}
static inline void rain_drop_Res_List_Bytes_Int(RainRes_List_Bytes_Int *p) {
    if (p->is_ok) rain_drop_List_Bytes(&p->ok);
    memset(p, 0, sizeof(*p));
}
static inline void rain_cu_drop_Res_List_Bytes_Int(void *p) {
    rain_drop_Res_List_Bytes_Int((RainRes_List_Bytes_Int *)p);
}
static inline bool rain_clone_try_List_Bytes(const Rain_List_Bytes *s, Rain_List_Bytes *o) {
    uint32_t cap = s->len > 0u ? s->len : (s->cap > 0u ? s->cap : 4u);
    RainRes_List_Bytes_Int r = rain_list_new_Bytes((int64_t)cap);
    if (!r.is_ok) { memset(o, 0, sizeof(*o)); return false; }
    for (uint32_t i = 0u; i < s->len; i++) {
        if (!rain_clone_try_Bytes(&s->items[i], &r.ok.items[i])) {
            r.ok.len = i;
            rain_drop_List_Bytes(&r.ok);
            memset(o, 0, sizeof(*o));
            return false;
        }
    }
    r.ok.len = s->len;
    *o = r.ok;
    return true;
}
static inline bool rain_clone_try_Res_List_Bytes_Int(const RainRes_List_Bytes_Int *s,
                                                     RainRes_List_Bytes_Int *o) {
    *o = *s;
    if (s->is_ok) return rain_clone_try_List_Bytes(&s->ok, &o->ok);
    return true;
}
static inline int64_t rain_list_len_Bytes(const Rain_List_Bytes *xs) {
    return (int64_t)xs->len;
}
static inline int64_t rain_list_cap_Bytes(const Rain_List_Bytes *xs) {
    return (int64_t)xs->cap;
}
static inline int rain_list_clear_Bytes(Rain_List_Bytes *xs) {
    for (uint32_t i = 0u; i < xs->len; i++) rain_drop_Bytes(&xs->items[i]);
    xs->len = 0u; return 0;
}
static inline RainRes_Int_Int rain_list_push_Bytes(Rain_List_Bytes *xs, Rain_Bytes v) {
    if (xs->len >= xs->cap) {
        uint64_t nc = xs->cap == 0u ? 8ull : (uint64_t)xs->cap * 2ull;
        if (nc > (uint64_t)RAIN_LIST_MAX) nc = (uint64_t)RAIN_LIST_MAX;
        if ((uint64_t)xs->len >= nc || nc > SIZE_MAX / sizeof(Rain_Bytes) ||
            rain_sim_fault(RAIN_SIM_OOM, "oom", "list_grow")) {
            rain_drop_Bytes(&v);
            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
        }
        bool was_null = (xs->items == NULL);
        Rain_Bytes *np = (Rain_Bytes *)realloc(xs->items, (size_t)nc * sizeof(Rain_Bytes));
        if (!np) {
            rain_drop_Bytes(&v);
            return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
        }
        if (was_null) rain_alloc_inc();
        xs->items = np; xs->cap = (uint32_t)nc;
    }
    uint32_t idx = xs->len++; xs->items[idx] = v;
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)idx };
}
static inline RainRes_Unit_Int rain_list_swap_Bytes(Rain_List_Bytes *xs, int64_t i, int64_t j) {
    if ((uint64_t)i >= xs->len || (uint64_t)j >= xs->len)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    Rain_Bytes tmp = xs->items[i]; xs->items[i] = xs->items[j]; xs->items[j] = tmp;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Bytes_Int rain_list_get_Bytes(const Rain_List_Bytes *xs, int64_t i) {
    if (i < 0 || (uint64_t)i >= (uint64_t)xs->len)
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    Rain_Bytes out; if (!rain_clone_try_Bytes(&xs->items[i], &out))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
static inline RainRes_Unit_Int rain_list_set_Bytes(Rain_List_Bytes *xs, int64_t i, Rain_Bytes v) {
    if (i < 0 || (uint64_t)i >= (uint64_t)xs->len) {
        rain_drop_Bytes(&v);
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    }
    rain_drop_Bytes(&xs->items[i]);
    xs->items[i] = v;
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
static inline RainRes_Bytes_Int rain_list_pop_Bytes(Rain_List_Bytes *xs) {
    if (xs->len == 0u)
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    xs->len -= 1u;
    Rain_Bytes out = xs->items[xs->len];
    memset(&xs->items[xs->len], 0, sizeof(out));
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
#endif
