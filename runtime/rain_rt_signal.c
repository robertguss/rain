#include "rain_rt_internal.h"

enum { RAIN_SIGNAL_OS, RAIN_SIGNAL_MOCK, RAIN_SIGNAL_COUNT };
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "signal flags require lock-free atomics");
Rain_SignalChannel g_rain_signal_channels[RAIN_SIGNAL_COUNT];
_Atomic int g_rain_signal_seq;

RAIN_FIBER_NOINSTRUMENT static inline unsigned rain_signal_bit(int64_t sig) {
    switch (sig) {
        case SIGHUP: return 1u;
        case SIGINT: return 2u;
        case SIGTERM: return 4u;
        default: return 0u;
    }
}

static inline int rain_signal_slot(unsigned bit) {
    return bit == 1u ? 0 : bit == 2u ? 1 : 2;
}

static inline int rain_signal_number(unsigned bit) {
    return bit == 1u ? SIGHUP : bit == 2u ? SIGINT : SIGTERM;
}

static inline int rain_signal_sim_id(const Rain_SignalChannel *channel) {
    if (channel->sim_id) return channel->sim_id;
    return channel == &g_rain_signal_channels[RAIN_SIGNAL_MOCK] ? 1 : 0;
}

static inline Rain_SignalChannel *rain_signal_channel(void) {
    if (g_rain_caps.signal_h == RAIN_CAP_OS)
        return &g_rain_signal_channels[RAIN_SIGNAL_OS];
    if (g_rain_caps.signal_h == RAIN_CAP_MOCK) {
        if (g_rain_caps.sig_frame && !g_rain_caps.sig_frame->is_os)
            return &g_rain_caps.sig_frame->mock;
        return &g_rain_signal_channels[RAIN_SIGNAL_MOCK];
    }
    return NULL;
}
#ifndef RAIN_SIM_MODE
pthread_once_t g_rain_signal_once = PTHREAD_ONCE_INIT;
pthread_mutex_t g_rain_signal_mu = PTHREAD_MUTEX_INITIALIZER;
struct sigaction g_rain_signal_prev[3];
unsigned g_rain_signal_refs[3];
unsigned g_rain_signal_unscoped;
bool g_rain_signal_ready;

static bool rain_signal_open_channel(Rain_SignalChannel *channel) {
    if (pipe(channel->fd) != 0) return false;
    for (unsigned i = 0; i < 2u; i++) {
        int fd = channel->fd[i];
        if (fcntl(fd, F_SETFD, FD_CLOEXEC) != 0 || fcntl(fd, F_SETFL, O_NONBLOCK) != 0) {
            (void)close(channel->fd[0]); (void)close(channel->fd[1]);
            return false;
        }
    }
    return true;
}

static void rain_signal_init(void) {
    Rain_SignalChannel *os = &g_rain_signal_channels[RAIN_SIGNAL_OS];
    os->sim_id = 0;
    g_rain_signal_channels[RAIN_SIGNAL_MOCK].sim_id = 1;
    if (!rain_signal_open_channel(os)) return;
    if (!rain_signal_open_channel(&g_rain_signal_channels[RAIN_SIGNAL_MOCK])) {
        (void)close(os->fd[0]); (void)close(os->fd[1]);
        return;
    }
    g_rain_signal_ready = true;
}

RAIN_FIBER_NOINSTRUMENT static void rain_signal_ring(
        const Rain_SignalChannel *channel) {
    int saved = errno;
    static const char byte = 1;
    ssize_t n;
    do { n = write(channel->fd[1], &byte, 1); } while (n < 0 && errno == EINTR);
    errno = saved;
}

RAIN_FIBER_NOINSTRUMENT static void rain_signal_handler(int sig) {
    Rain_SignalChannel *channel = &g_rain_signal_channels[RAIN_SIGNAL_OS];
    unsigned bit = rain_signal_bit(sig);
    atomic_fetch_or_explicit(&channel->pending, bit, memory_order_release);
    rain_signal_ring(channel);
}

static void rain_signal_drain(const Rain_SignalChannel *channel) {
    char buffer[256];
    for (unsigned i = 0; i < 4096u; ) {
        ssize_t n = read(channel->fd[0], buffer, sizeof(buffer));
        if (n < 0 && errno == EINTR) continue;
        i += 1u;
        if (n < (ssize_t)sizeof(buffer)) break;
    }
}

static bool rain_signal_install(int sig, Rain_SignalChannel *channel, unsigned bit) {
    if (pthread_once(&g_rain_signal_once, rain_signal_init) != 0 || !g_rain_signal_ready)
        return false;
    if (channel != &g_rain_signal_channels[RAIN_SIGNAL_OS]) return true;
    int slot = rain_signal_slot(bit);
    Rain_SignalFrame *frame = g_rain_caps.sig_frame;
    (void)pthread_mutex_lock(&g_rain_signal_mu);
    bool ok = true;
    bool tracked = frame && frame->is_os;
    bool seen = tracked ? ((atomic_load(&frame->os_listened) & bit) != 0u)
                        : ((g_rain_signal_unscoped & bit) != 0u);
    if (g_rain_signal_refs[slot] == 0u) {
        struct sigaction action = {0};
        action.sa_handler = rain_signal_handler;
        action.sa_flags = SA_RESTART;
        (void)sigemptyset(&action.sa_mask);
        ok = sigaction(sig, &action, &g_rain_signal_prev[slot]) == 0;
    }
    if (ok) {
        if (!seen) {
            if (tracked) atomic_fetch_or(&frame->os_listened, bit);
            else g_rain_signal_unscoped |= bit;
            g_rain_signal_refs[slot] += 1u;
        }
        atomic_fetch_or(&channel->enabled, bit);
    }
    (void)pthread_mutex_unlock(&g_rain_signal_mu);
    return ok;
}
#endif
void rain_signal_scope_enter(Rain_SignalFrame *frame, bool is_os) {
    memset(frame, 0, sizeof(*frame));
    frame->prev_caps = g_rain_caps;
    frame->is_os = is_os;
    if (!is_os) {
        frame->mock.sim_id = 2 + atomic_fetch_add(&g_rain_signal_seq, 1);
#ifndef RAIN_SIM_MODE
        frame->has_pipe = rain_signal_open_channel(&frame->mock);
        if (!frame->has_pipe) abort();
#endif
    }
    g_rain_caps.signal_h = is_os ? RAIN_CAP_OS : RAIN_CAP_MOCK;
    g_rain_caps.sig_frame = frame;
}

void rain_signal_scope_exit(void *raw) {
    Rain_SignalFrame *frame = (Rain_SignalFrame *)raw;
    g_rain_caps = frame->prev_caps;
#ifndef RAIN_SIM_MODE
    if (!frame->is_os) {
        if (frame->has_pipe) {
            (void)close(frame->mock.fd[0]);
            (void)close(frame->mock.fd[1]);
            frame->has_pipe = false;
        }
        return;
    }
    unsigned listened = atomic_load(&frame->os_listened);
    if (!listened) return;
    Rain_SignalChannel *os = &g_rain_signal_channels[RAIN_SIGNAL_OS];
    (void)pthread_mutex_lock(&g_rain_signal_mu);
    for (unsigned slot = 0u; slot < 3u; slot++) {
        unsigned bit = 1u << slot;
        if ((listened & bit) == 0u || g_rain_signal_refs[slot] == 0u) continue;
        g_rain_signal_refs[slot] -= 1u;
        if (g_rain_signal_refs[slot] == 0u) {
            (void)sigaction(rain_signal_number(bit), &g_rain_signal_prev[slot], NULL);
            atomic_fetch_and(&os->enabled, ~bit);
            atomic_fetch_and(&os->pending, ~bit);
        }
    }
    if (atomic_load(&os->enabled) == 0u && g_rain_signal_ready) rain_signal_drain(os);
    (void)pthread_mutex_unlock(&g_rain_signal_mu);
#else
    if (frame->is_os) {
        unsigned listened = atomic_load(&frame->os_listened);
        if (listened) {
            Rain_SignalChannel *os = &g_rain_signal_channels[RAIN_SIGNAL_OS];
            atomic_fetch_and(&os->enabled, ~listened);
            atomic_fetch_and(&os->pending, ~listened);
        }
    }
#endif
}
RainRes_Unit_Int rain_signal_listen(int64_t sig) {
    Rain_SignalChannel *channel = rain_signal_channel();
    unsigned bit = rain_signal_bit(sig);
    if (!channel) return (RainRes_Unit_Int){ .err = 9 };
    if (!bit) return (RainRes_Unit_Int){ .err = 1 };
#ifndef RAIN_SIM_MODE
    if (!rain_signal_install((int)sig, channel, bit)) return (RainRes_Unit_Int){ .err = 1 };
#else
    if (g_rain_caps.sig_frame && g_rain_caps.sig_frame->is_os)
        atomic_fetch_or(&g_rain_caps.sig_frame->os_listened, bit);
#endif
    atomic_fetch_or(&channel->enabled, bit);
    return (RainRes_Unit_Int){ .is_ok = true };
}

int rain_signal_mock_raise(int64_t sig) {
    Rain_SignalChannel *channel = rain_signal_channel();
#ifndef RAIN_SIM_MODE
    if (!channel || channel == &g_rain_signal_channels[RAIN_SIGNAL_OS]) return 0;
#endif
    unsigned bit = rain_signal_bit(sig);
    if (!channel || !bit || !(atomic_load(&channel->enabled) & bit)) return 0;
    atomic_fetch_or(&channel->pending, bit);
#ifdef RAIN_SIM_MODE
    rain_sim_signal_wake(rain_signal_sim_id(channel));
#else
    rain_signal_ring(channel);
#endif
    return 0;
}

static int64_t rain_signal_pop(Rain_SignalChannel *channel) {
#ifndef RAIN_SIM_MODE
    rain_signal_drain(channel);
#endif
    unsigned pending = atomic_load(&channel->pending);
    while (pending) {
        unsigned bit = pending & (0u - pending);
        unsigned rest = pending ^ bit;
        if (atomic_compare_exchange_weak(&channel->pending, &pending, rest)) {
#ifndef RAIN_SIM_MODE
            if (rest) rain_signal_ring(channel);
#endif
            return rain_signal_number(bit);
        }
    }
    return 0;
}

int64_t rain_signal_poll(void) {
    Rain_SignalChannel *channel = rain_signal_channel();
    if (!channel || atomic_load(&channel->enabled) == 0u) return 0;
    return rain_signal_pop(channel);
}
static inline int64_t rain_signal_now(void) {
#ifdef RAIN_SIM_MODE
    return rain_sim_signal_now();
#else
    return rain_monotonic_ms();
#endif
}

static RainRes_Int_Int rain_signal_wait_on(Rain_SignalChannel *channel, int fd,
                                          int64_t until) {
    for (;;) {
        int64_t received = rain_signal_pop(channel);
        if (received) return (RainRes_Int_Int){ .is_ok = true, .ok = received };
        int64_t now = rain_signal_now();
        if (until >= 0 && until <= now) return (RainRes_Int_Int){ .err = 12 };
#ifdef RAIN_SIM_MODE
        (void)fd;
        rain_sim_signal_pause(rain_signal_sim_id(channel), until, &channel->pending);
#else
        int64_t left = until < 0 ? 0 : until - now;
        int64_t timeout = left > INT_MAX ? INT_MAX : left;
        if (rain_event_wait_fd(fd, false, timeout) < 0)
            return (RainRes_Int_Int){ .err = 1 };
#endif
    }
}

RainRes_Int_Int rain_signal_wait(int64_t ms) {
    Rain_SignalChannel *channel = rain_signal_channel();
    if (!channel || atomic_load(&channel->enabled) == 0u)
        return (RainRes_Int_Int){ .err = 9 };
    if (ms < -1) return (RainRes_Int_Int){ .err = 1 };
    int64_t until = ms < 0 ? -1 : rain_time_add(rain_signal_now(), ms);
#ifdef RAIN_SIM_MODE
    return rain_signal_wait_on(channel, -1, until);
#else
    if (ms == 0) return rain_signal_wait_on(channel, -1, until);
    int fd = fcntl(channel->fd[0], F_DUPFD_CLOEXEC, 0);
    if (fd < 0) return (RainRes_Int_Int){ .err = 1 };
    RainRes_Int_Int result = rain_signal_wait_on(channel, fd, until);
    rain_event_forget_fd(fd);
    (void)close(fd);
    return result;
#endif
}

