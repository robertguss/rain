#ifndef RAIN_RT_INTERNAL_H
#define RAIN_RT_INTERNAL_H
#include "rain_rt.h"
#include <sched.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <dirent.h>
#include <netdb.h>
#include <poll.h>
#include <spawn.h>
#include <signal.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <sys/mman.h>
#ifdef __APPLE__
#include <sys/event.h>
#elif defined(__linux__)
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#endif
enum {
    RAIN_FD_CAP_MAX = 1048576u,
    RAIN_FD_TO_PAGE = 4096u,
    RAIN_FD_TO_PAGES = 256u
};
_Static_assert(RAIN_FD_TO_PAGE * RAIN_FD_TO_PAGES == RAIN_FD_CAP_MAX, "fd timeout ceiling");
enum { RAIN_DECIMAL_MAX = 20u };
_Static_assert(sizeof("-9223372036854775808") - 1u == RAIN_DECIMAL_MAX, "signed decimal");
static inline Rain_Slice rain_decimal(uint8_t digits[static RAIN_DECIMAL_MAX], int64_t n) {
    uint64_t magnitude = n < 0 ? 0ull - (uint64_t)n : (uint64_t)n;
    uint32_t start = RAIN_DECIMAL_MAX;
    do {
        assert(start > 1u);
        digits[--start] = (uint8_t)('0' + magnitude % 10u);
        magnitude /= 10u;
    } while (magnitude != 0u && start > 1u);
    assert(magnitude == 0u);
    if (n < 0) digits[--start] = '-';
    assert(start < RAIN_DECIMAL_MAX);
    return (Rain_Slice){ .ptr = digits + start, .len = RAIN_DECIMAL_MAX - start };
}
static inline int64_t rain_time_add(int64_t t, int64_t advance) {
    assert(t >= 0);
    assert(advance >= 0);
    return advance > INT64_MAX - t ? INT64_MAX : t + advance;
}
static inline int64_t rain_monotonic_ms(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) abort();
    if (ts.tv_sec > INT64_MAX / 1000) return INT64_MAX;
    return rain_time_add((int64_t)ts.tv_sec * 1000, ts.tv_nsec / 1000000);
}
#ifndef __has_feature
#define __has_feature(x) 0
#endif
#if __has_feature(address_sanitizer) || defined(__SANITIZE_ADDRESS__)
#define RAIN_FIBER_ASAN 1
void __sanitizer_start_switch_fiber(void **, const void *, size_t);
void __sanitizer_finish_switch_fiber(void *, const void **, size_t *);
void __asan_unpoison_memory_region(void const volatile *, size_t);
#endif
#if __has_feature(thread_sanitizer) || defined(__SANITIZE_THREAD__)
#define RAIN_FIBER_TSAN 1
void *__tsan_get_current_fiber(void);
void *__tsan_create_fiber(unsigned);
void __tsan_switch_to_fiber(void *, unsigned);
void __tsan_destroy_fiber(void *);
#endif
#ifdef __clang__
#define RAIN_FIBER_NOINSTRUMENT __attribute__((disable_sanitizer_instrumentation))
#else
#define RAIN_FIBER_NOINSTRUMENT __attribute__((no_sanitize("address", "thread")))
#endif
enum { RAIN_FIBER_STACK_BYTES = 64u * 1024u };
typedef struct {
    void *mapping; size_t mapping_size; uint8_t *bottom; size_t size;
} Rain_FiberStack;
#if defined(__x86_64__)
typedef struct {
    uintptr_t sp, bx, bp, r12, r13, r14, r15;
    uint32_t mxcsr; uint16_t x87cw;
} Rain_FiberRegs;
#endif
#if defined(__x86_64__)
_Static_assert(offsetof(Rain_FiberRegs, r15) == 48, "fiber gpr layout");
#endif
#if defined(__x86_64__)
_Static_assert(offsetof(Rain_FiberRegs, mxcsr) == 56, "fiber mxcsr layout");
#endif
#if defined(__x86_64__)
_Static_assert(offsetof(Rain_FiberRegs, x87cw) == 60, "fiber x87cw layout");
#endif
#if defined(__aarch64__)
typedef struct {
    uintptr_t x19_x30[12]; uintptr_t sp; uint64_t fpcr; uint64_t d8_d15[8];
} Rain_FiberRegs;
#endif
#if defined(__aarch64__)
_Static_assert(offsetof(Rain_FiberRegs, sp) == 96, "fiber sp layout");
#endif
#if defined(__aarch64__)
_Static_assert(offsetof(Rain_FiberRegs, fpcr) == 104, "fiber fpcr layout");
#endif
#if defined(__aarch64__)
_Static_assert(offsetof(Rain_FiberRegs, d8_d15) == 112, "fiber fpr layout");
#endif
typedef struct {
    Rain_FiberRegs regs; const void *bottom; size_t size;
    void (*entry)(void); void *asan_fake; void *tsan_id; int error; bool ended;
} Rain_FiberContext;
typedef struct Rain_ScopeTask Rain_ScopeTask;
#ifdef RAIN_SIM_MODE
enum { SIM_TS_UNUSED, SIM_TS_READY, SIM_TS_RUNNING, SIM_TS_WAIT_COWN,
       SIM_TS_WAIT_SCOPE, SIM_TS_WAIT_ACCEPT, SIM_TS_WAIT_RECV, SIM_TS_DONE,
       SIM_TS_WAIT_UDP_RECV, SIM_TS_WAIT_TIMER, SIM_TS_WAIT_SIGNAL,
       RAIN_SIM_STACK_REUSE = 16 };
#endif
#ifdef RAIN_SIM_MODE
typedef struct {
    int state, parent_id;
    Rain_Scope *group, *joining;
    Rain_FiberContext context; Rain_FiberStack stack; Rain_FiberLocals locals;
    void *(*entry)(void *); void *arg;
    Rain_CownHeader *wait_h[RAIN_SIM_WAIT_MAX];
    uint64_t wait_v[RAIN_SIM_WAIT_MAX]; uint32_t wait_n;
    int wait_fd; uint16_t bound_port; int64_t wait_deadline;
} Rain_SimTask;
#endif
#ifdef RAIN_SIM_MODE
enum { RAIN_SIM_FILE_MAX = 65536u };
#endif
#ifdef RAIN_SIM_MODE
typedef struct {
    uint8_t path[1024];
    uint32_t path_len;
    uint8_t pending[RAIN_SIM_FILE_MAX];
    uint32_t plen;
    uint8_t durable[RAIN_SIM_FILE_MAX];
    uint32_t dlen;
    bool has_dur;
    bool dirty;
    bool used;
    uint32_t refs;
    int64_t tick, durable_tick;
} Rain_SimFile;
#endif
#ifdef RAIN_SIM_MODE
typedef struct { bool used; int token; int fslot; int mode; uint32_t off; } Rain_SimOpenFile;
#endif
#ifdef RAIN_SIM_MODE
enum {
    RAIN_SIM_LST_MAX = 32u, RAIN_SIM_STR_MAX = 256u, RAIN_SIM_PKT_MAX = 256u,
    RAIN_SIM_PART_MAX = 32u, RAIN_SIM_RX_MAX = 65536u
};
#endif
#ifdef RAIN_SIM_MODE
typedef struct {
    bool used;
    bool closed;
    uint16_t port;
    char ip[64];
    int backlog[32];
    uint32_t bh;
    uint32_t bt;
} Rain_SimListener;
#endif
#ifdef RAIN_SIM_MODE
typedef struct {
    bool used;
    bool closed;
    bool peer_closed;
    bool peer_reset;
    int peer;
    uint16_t src_port;
    uint16_t dst_port;
    int64_t last_ts;
    int64_t timeout_ms;
    uint8_t rx[RAIN_SIM_RX_MAX];
    uint32_t rxh;
    uint32_t rxl;
} Rain_SimStream;
#endif
#ifdef RAIN_SIM_MODE
typedef struct {
    bool used;
    bool is_eof;
    int dst;
    uint16_t src_port;
    uint16_t dst_port;
    int64_t deliver_at;
    uint64_t seq;
    uint32_t len;
    uint8_t data[1024];
} Rain_SimPkt;
#endif
#ifdef RAIN_SIM_MODE
typedef struct { uint16_t a; uint16_t b; } Rain_SimPart;
#endif
#ifdef RAIN_SIM_MODE
typedef struct {
    bool used;
    bool closed;
    uint16_t port;
    char ip[64];
    int64_t timeout_ms;
} Rain_SimUdpSock;
#endif
#ifdef RAIN_SIM_MODE
typedef struct {
    bool used;
    bool delivered;
    char ip[64];
    uint16_t src_port;
    uint16_t dst_port;
    int64_t deliver_at;
    uint64_t seq;
    uint32_t len;
    uint8_t data[RAIN_UDP_PAYLOAD_MAX];
} Rain_SimUdpPkt;
#endif
typedef struct { Rain_Bytes key, value; int64_t tick; uint32_t refs;
    bool used; } Rain_MockEntry;
typedef struct { _Atomic uint32_t refs; Rain_MockEntry files[16], env[16]; }
    Rain_MockStore;
typedef struct { bool used; char path[1025]; uint32_t len; int64_t tick; } Rain_VDir;
extern Rain_FiberHooks g_rain_fiber_hooks;
extern _Thread_local Rain_FiberLocals *g_rain_fiber_locals;
void *rain_fiber_local(unsigned key, size_t size, const void *init, void (*drop)(void *));
void rain_fiber_drop_locals(Rain_FiberLocals *locals);
void *rain_fiber_copy_arg(const void *arg, size_t size);
bool rain_fiber_stack_map(Rain_FiberStack *stack);
void rain_fiber_stack_unmap(Rain_FiberStack *stack);
void rain_fiber_root(Rain_FiberContext *root);
void rain_fiber_seed(Rain_FiberContext *ctx, const Rain_FiberStack *stack, void (*entry)(void));
void rain_fiber_switch( Rain_FiberContext *from, Rain_FiberContext *to, bool finishing);
void rain_fiber_context_destroy(Rain_FiberContext *ctx);
uint64_t rain_sim_step_rng(uint64_t *st);
#ifdef RAIN_SIM_MODE
extern pthread_mutex_t g_rain_sim_mu;
#endif
#ifdef RAIN_SIM_MODE
extern uint64_t g_rain_sim_seed;
#endif
#ifdef RAIN_SIM_MODE
extern uint64_t g_rain_sim_ent_st;
#endif
#ifdef RAIN_SIM_MODE
void rain_sim_init_locked(void);
#endif
#ifdef RAIN_SIM_MODE
int64_t rain_sim_clock_now(void);
#endif
#ifdef RAIN_SIM_MODE
void rain_sim_sleep_ms(int64_t ms);
#endif
#ifdef RAIN_SIM_MODE
int64_t rain_sim_signal_now(void);
#endif
#ifdef RAIN_SIM_MODE
void rain_sim_signal_wake(int channel);
#endif
#ifdef RAIN_SIM_MODE
void rain_sim_signal_pause(int channel, int64_t until, const _Atomic unsigned *pending);
#endif
#ifdef RAIN_SIM_MODE
void rain_sim_cown_wake(void);
#endif
#ifdef RAIN_SIM_MODE
void rain_sim_cown_wait(Rain_CownHeader **ptrs, const uint64_t *snaps, uint32_t count);
#endif
#ifdef RAIN_SIM_MODE
bool rain_sim_path_eq(const uint8_t *a, uint32_t al, const Rain_Bytes *b);
#endif
#ifdef RAIN_SIM_MODE
extern Rain_SimFile g_rain_sim_files[32];
#endif
#ifdef RAIN_SIM_MODE
RainRes_Int_Int rain_sim_vfs_write(const Rain_Bytes *path, const uint8_t *buf, uint32_t len);
#endif
#ifdef RAIN_SIM_MODE
int64_t rain_sim_vfs_read(const Rain_Bytes *path, uint8_t *out, uint32_t cap);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Unit_Int rain_sim_vfs_sync(const Rain_Bytes *path);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Int_Int rain_sim_vfs_append(const Rain_Bytes *path, const uint8_t *buf, uint32_t len);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Unit_Int rain_sim_vfs_rename(const Rain_Bytes *oldp, const Rain_Bytes *newp);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Unit_Int rain_sim_vfs_remove(const Rain_Bytes *path);
#endif
#ifdef RAIN_SIM_MODE
bool rain_sim_vfs_exists(const Rain_Bytes *path);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Bytes_Int rain_sim_loopback_echo(const Rain_Bytes *in);
#endif
#ifdef RAIN_SIM_MODE
RainRes_TcpListener_Int rain_sim_tcp_listen(const char *ip, int64_t port);
#endif
#ifdef RAIN_SIM_MODE
RainRes_TcpStream_Int rain_sim_tcp_accept_for(const Rain_TcpListener *l, int64_t ms);
#endif
#ifdef RAIN_SIM_MODE
RainRes_TcpStream_Int rain_sim_tcp_accept(const Rain_TcpListener *l);
#endif
#ifdef RAIN_SIM_MODE
RainRes_TcpStream_Int rain_sim_tcp_connect(const char *ip, int64_t port);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Int_Int rain_sim_tcp_send_raw(int fd, const uint8_t *p, uint32_t len);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Bytes_Int rain_sim_tcp_recv(const Rain_TcpStream *st);
#endif
#ifdef RAIN_SIM_MODE
int rain_sim_tcp_close_stream(Rain_TcpStream st);
#endif
#ifdef RAIN_SIM_MODE
int rain_sim_tcp_close_listener(Rain_TcpListener l);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Unit_Int rain_sim_tcp_set_timeout(const Rain_TcpStream *st, int64_t ms);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Int_Int rain_sim_tcp_recv_buf(const Rain_TcpStream *st, Rain_ByteBuf *buf, int64_t max_b);
#endif
#ifdef RAIN_SIM_MODE
RainRes_File_Int rain_sim_file_open_impl(const Rain_Bytes *path, int64_t mode, bool scoped);
#endif
#ifdef RAIN_SIM_MODE
RainRes_File_Int rain_sim_file_open(const Rain_Bytes *p, int64_t m);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Int_Int rain_sim_file_read_chunk(const Rain_File *f, Rain_ByteBuf *buf, int64_t max_b);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Int_Int rain_sim_file_write_chunk(const Rain_File *f, const Rain_ByteBuf *buf);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Int_Int rain_sim_file_seek(const Rain_File *f, int64_t off);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Int_Int rain_sim_file_size(const Rain_File *f);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Unit_Int rain_sim_file_sync_fd(const Rain_File *f);
#endif
#ifdef RAIN_SIM_MODE
int rain_sim_file_close(Rain_File f);
#endif
#ifdef RAIN_SIM_MODE
RainRes_UdpSocket_Int rain_sim_udp_bind(const char *ip, int64_t port);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Int_Int rain_sim_udp_send_to(const Rain_UdpSocket *u, const char *ip, int64_t dst_port,
    const Rain_ByteBuf *buf);
#endif
#ifdef RAIN_SIM_MODE
RainRes_Unit_Int rain_sim_udp_set_timeout(const Rain_UdpSocket *u, int64_t ms);
#endif
#ifdef RAIN_SIM_MODE
int rain_sim_udp_close(Rain_UdpSocket u);
#endif
#ifdef RAIN_SIM_MODE
RainRes_UdpPacket_Int rain_sim_udp_recv_from_buf(const Rain_UdpSocket *u, Rain_ByteBuf *buf,
    int64_t max_b);
#endif
bool rain_socket_evented(void);
extern pthread_mutex_t g_rain_mock_mu;
void rain_mock_unlink(Rain_MockEntry *e);
void rain_mock_store_release(Rain_MockStore *store);
Rain_MockStore *rain_mock_current(bool create);
Rain_MockEntry *rain_mock_find_in(Rain_MockStore *store, const Rain_Bytes *key, bool env,
    bool create);
RainRes_Bytes_Int rain_mock_get(const Rain_Bytes *key, bool env);
bool rain_valid_path(const Rain_Bytes *p);
bool rain_cpath_copy(const Rain_Bytes *p, char out[1025]);
RainRes_Int_Int rain_mock_file_write_raw(const Rain_Bytes *path, const uint8_t *buf, uint32_t len);
void rain_fd_timeout_set(int fd, int64_t ms);
int rain_socket_open(int domain, int type, int proto, bool nonblock);
void rain_tcp_set_nodelay(int fd);
int rain_event_wait_fd(int fd, bool want_wr, int64_t to_ms);
static inline void rain_event_forget_fd(int fd) {
    if (fd >= 0 && g_rain_fiber_hooks.forget_fd != NULL)
        g_rain_fiber_hooks.forget_fd(fd);
}
int rain_socket_accept(int fd);
RainRes_Int_Int rain_tcp_send_raw(int fd, const uint8_t *p, uint32_t len);
RainRes_File_Int rain_mock_stream_open(const Rain_Bytes *path, int64_t mode);
bool rain_udp_send_buffer(int fd);
RainRes_Int_Int rain_udp_send_addr(int fd, const Rain_ByteBuf *buf,
    const struct sockaddr *addr, socklen_t addr_len);
bool rain_vdir_file_ok(const Rain_Bytes *path, bool sim, bool scoped);
void rain_vdir_note_parent(const Rain_Bytes *path, bool sim);
#endif
