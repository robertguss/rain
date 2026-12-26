#include "rain_rt_internal.h"

int64_t rain_args_count(void) {
    if (g_rain_caps.env_h == RAIN_CAP_OS) return (int64_t)g_rain_argc;
    return 0;
}
RainRes_Bytes_Int rain_args_get(int64_t idx) {
    if (g_rain_caps.env_h != RAIN_CAP_OS || idx < 0 || idx >= g_rain_argc)
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    const char *s = g_rain_argv[idx]; Rain_Bytes out;
    if (!rain_bytes_from_raw((const uint8_t *)s, (uint32_t)strlen(s), &out))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
RainRes_Int_Int rain_file_write_buf(const Rain_Bytes *path, const Rain_ByteBuf *b) {
    if (!rain_valid_path(path)) return (RainRes_Int_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_write_buf"))
        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS)
        return rain_sim_vfs_write(path, b->data, b->len, false);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK)
        return rain_mock_file_write_raw(path, b->data, b->len, false);
    if (g_rain_caps.files_h != RAIN_CAP_OS)
        return (RainRes_Int_Int){ .is_ok = false, .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    FILE *fp = fopen(pbuf, "wb");
    if (!fp) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    size_t nw = fwrite(b->data, 1u, b->len, fp);
    if (fclose(fp) != 0 || nw != b->len)
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)nw };
}
RainRes_ByteBuf_Int rain_file_read_buf(const Rain_Bytes *path, int64_t cap) {
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_read_buf"))
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 10 };
    RainRes_ByteBuf_Int rb = rain_buf_new(cap);
    if (!rb.is_ok) return rb;
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        int64_t n = rain_sim_vfs_read(path, rb.ok.data, rb.ok.cap);
        if (n < 0) { (void)rain_buf_free(rb.ok);
            return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 }; }
        rb.ok.len = (uint32_t)n; return rb;
    }
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        RainRes_Bytes_Int rd = rain_mock_get(path, false);
        if (!rd.is_ok) { (void)rain_buf_free(rb.ok);
            return (RainRes_ByteBuf_Int){ .is_ok = false, .err = rd.err }; }
        uint32_t rlen = rain_bytes_raw_len(&rd.ok);
        uint32_t n = rlen > rb.ok.cap ? rb.ok.cap : rlen;
        if (n > 0u) memcpy(rb.ok.data, rain_bytes_ptr(&rd.ok), n);
        rb.ok.len = n; rain_drop_Bytes(&rd.ok);
        return rb;
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS) { (void)rain_buf_free(rb.ok);
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 9 }; }
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf)) { (void)rain_buf_free(rb.ok);
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 }; }
    FILE *fp = fopen(pbuf, "rb");
    if (!fp) { (void)rain_buf_free(rb.ok);
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 1 }; }
    rb.ok.len = (uint32_t)fread(rb.ok.data, 1u, rb.ok.cap, fp);
    bool fe = ferror(fp) != 0; fclose(fp);
    if (fe) { (void)rain_buf_free(rb.ok);
        return (RainRes_ByteBuf_Int){ .is_ok = false, .err = 2 }; }
    return rb;
}
RainRes_Int_Int rain_file_append_buf(const Rain_Bytes *path, const Rain_ByteBuf *b) {
    if (!rain_valid_path(path)) return (RainRes_Int_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_append_buf"))
        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS)
        return rain_sim_vfs_append(path, b->data, b->len);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        Rain_MockStore *store = rain_mock_current(false);
        (void)pthread_mutex_lock(&g_rain_mock_mu);
        Rain_MockEntry *e = rain_mock_find_in(store, path, false, false);
        if (!e) {
            (void)pthread_mutex_unlock(&g_rain_mock_mu);
            return rain_mock_file_write_raw(path, b->data, b->len, false);
        }
        uint64_t n64 = (uint64_t)rain_bytes_raw_len(&e->value) + (uint64_t)b->len;
        if (n64 > (uint64_t)RAIN_BYTES_MAX || !rain_bytes_reserve(&e->value, (uint32_t)n64)) {
            (void)pthread_mutex_unlock(&g_rain_mock_mu);
            return (RainRes_Int_Int){ .err = 2 };
        }
        uint32_t n = (uint32_t)n64;
        uint8_t *dst = rain_bytes_mut_ptr(&e->value);
        if (b->len) memcpy(dst + n - b->len, b->data, b->len);
        dst[n] = 0u; e->tick = g_rain_mock_clock_ms;
        if (e->value.tag == RAIN_BYTES_HEAP_TAG) e->value.u.heap.len = n;
        else e->value.tag = (uint8_t)n;
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        return (RainRes_Int_Int){ .is_ok = true, .ok = b->len };
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS)
        return (RainRes_Int_Int){ .is_ok = false, .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf))
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    FILE *fp = fopen(pbuf, "ab");
    if (!fp) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    size_t nw = fwrite(b->data, 1u, b->len, fp);
    if (fclose(fp) != 0 || nw != b->len)
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)nw };
}
static inline void rain_fsync_parent_dir(const char *path) {
    const char *sl = strrchr(path, '/');
    char dir[1025];
    if (sl == NULL) { dir[0] = '.'; dir[1] = '\0'; }
    else if (sl == path) { dir[0] = '/'; dir[1] = '\0'; }
    else { size_t n = (size_t)(sl - path); if (n > 1024u) n = 1024u;
        memcpy(dir, path, n); dir[n] = '\0'; }
    int dfd = open(dir, O_RDONLY);
    if (dfd >= 0) { (void)fsync(dfd); close(dfd); }
}
static RainRes_Unit_Int rain_file_rename_impl(const Rain_Bytes *oldp, const Rain_Bytes *newp,
                                              bool sync_parent) {
    if (!rain_valid_path(oldp) || !rain_valid_path(newp)) return (RainRes_Unit_Int){ .err = 1 };
    const char *op = sync_parent ? "file_rename" : "file_rename_unsynced";
    if (rain_sim_fault(RAIN_SIM_FILES, "files", op))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS)
        return rain_sim_vfs_rename(oldp, newp);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        Rain_MockStore *store = rain_mock_current(false);
        (void)pthread_mutex_lock(&g_rain_mock_mu);
        Rain_MockEntry *src = rain_mock_find_in(store, oldp, false, false);
        if (!src || !rain_vdir_file_ok(newp, false, false)) {
            (void)pthread_mutex_unlock(&g_rain_mock_mu);
            return (RainRes_Unit_Int){ .err = 1 };
        }
        Rain_MockEntry *dst = rain_mock_find_in(store, newp, false, false);
        if (src != dst) {
            Rain_Bytes name;
            if (!rain_clone_try_Bytes(newp, &name)) {
                (void)pthread_mutex_unlock(&g_rain_mock_mu);
                return (RainRes_Unit_Int){ .err = 2 };
            }
            if (dst) rain_mock_unlink(dst);
            rain_vdir_note_parent(oldp, false); rain_vdir_note_parent(newp, false);
            rain_drop_Bytes(&src->key); src->key = name;
        }
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        return (RainRes_Unit_Int){ .is_ok = true };
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 9 };
    char ob[1025]; char nb[1025];
    if (!rain_cpath_copy(oldp, ob) || !rain_cpath_copy(newp, nb))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    if (rename(ob, nb) != 0)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    if (sync_parent) rain_fsync_parent_dir(nb);
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Unit_Int rain_file_rename(const Rain_Bytes *oldp, const Rain_Bytes *newp) {
    return rain_file_rename_impl(oldp, newp, true);
}
RainRes_Unit_Int rain_file_rename_unsynced(const Rain_Bytes *oldp, const Rain_Bytes *newp) {
    return rain_file_rename_impl(oldp, newp, false);
}
RainRes_Unit_Int rain_file_remove(const Rain_Bytes *path) {
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_remove"))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) return rain_sim_vfs_remove(path);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        Rain_MockStore *store = rain_mock_current(false);
        (void)pthread_mutex_lock(&g_rain_mock_mu);
        Rain_MockEntry *e = rain_mock_find_in(store, path, false, false);
        if (e) rain_mock_unlink(e);
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        return e ? (RainRes_Unit_Int){ .is_ok = true }
                 : (RainRes_Unit_Int){ .err = 1 };
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    if (unlink(pbuf) != 0)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
bool rain_file_exists(const Rain_Bytes *path) {
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) return rain_sim_vfs_exists(path);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        Rain_MockStore *store = rain_mock_current(false);
        (void)pthread_mutex_lock(&g_rain_mock_mu);
        bool ok = rain_mock_find_in(store, path, false, false) != NULL ||
                  rain_vdir_exists(path, false);
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        return ok;
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS) return false;
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf)) return false;
    return access(pbuf, F_OK) == 0;
}

static _Atomic(_Atomic int64_t *) g_rain_fd_to_pages[RAIN_FD_TO_PAGES];
static inline int64_t rain_fd_timeout_get(int fd) {
    if (fd < 0 || (uint32_t)fd >= RAIN_FD_CAP_MAX) return 0LL;
    uint32_t p = (uint32_t)fd / RAIN_FD_TO_PAGE;
    _Atomic int64_t *page = atomic_load_explicit(&g_rain_fd_to_pages[p], memory_order_acquire);
    if (!page) return 0LL;
    return atomic_load_explicit(&page[(uint32_t)fd % RAIN_FD_TO_PAGE], memory_order_relaxed);
}
void rain_fd_timeout_set(int fd, int64_t ms) {
    if (fd < 0 || (uint32_t)fd >= RAIN_FD_CAP_MAX) return;
    uint32_t p = (uint32_t)fd / RAIN_FD_TO_PAGE;
    _Atomic int64_t *page = atomic_load_explicit(&g_rain_fd_to_pages[p], memory_order_acquire);
    if (!page) {
        if (ms == 0LL) return;
        _Atomic int64_t *fresh = (_Atomic int64_t *)calloc(RAIN_FD_TO_PAGE, sizeof(*fresh));
        if (!fresh) return;
        _Atomic int64_t *expected = NULL;
        if (atomic_compare_exchange_strong_explicit(
                &g_rain_fd_to_pages[p], &expected, fresh,
                memory_order_release, memory_order_acquire)) {
            page = fresh;
        } else {
            free(fresh);
            page = expected;
        }
    }
    atomic_store_explicit(&page[(uint32_t)fd % RAIN_FD_TO_PAGE], ms, memory_order_relaxed);
}
__attribute__((destructor)) static void rain_fd_to_dtor(void) {
    for (uint32_t p = 0u; p < RAIN_FD_TO_PAGES; p++) {
        _Atomic int64_t *page = atomic_exchange(&g_rain_fd_to_pages[p], NULL);
        if (page) free(page);
    }
}
#if !(defined(__linux__) && defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK))
static void rain_fd_setup(int fd) {
    int dfl = fcntl(fd, F_GETFD, 0);
    if (dfl >= 0) (void)fcntl(fd, F_SETFD, dfl | FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
}
#endif
static inline bool rain_fd_set_status(int fd, int flags) {
    int rc;
    do { rc = fcntl(fd, F_SETFL, flags); } while (rc < 0 && errno == EINTR);
    return rc == 0;
}
static inline bool rain_fd_set_nonblocking(int fd, bool nonblocking) {
    int flags = fcntl(fd, F_GETFL, 0);
    int want = nonblocking ? flags | O_NONBLOCK : flags & ~O_NONBLOCK;
    return flags >= 0 && (flags == want || rain_fd_set_status(fd, want));
}
int rain_socket_open(int domain, int type, int proto, bool nonblock) {
#if defined(__linux__) && defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK)
    int fl = type | SOCK_CLOEXEC | (nonblock ? SOCK_NONBLOCK : 0);
    return socket(domain, fl, proto);
#else
    int fd = socket(domain, type, proto);
    if (fd < 0) return -1;
    rain_fd_setup(fd);
    if (nonblock && !rain_fd_set_nonblocking(fd, true)) {
        close(fd);
        return -1;
    }
    return fd;
#endif
}
void rain_tcp_set_nodelay(int fd) {
#ifdef TCP_NODELAY
    int one = 1;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#else
    (void)fd;
#endif
}
static inline int rain_event_socket_flags(int flags) {
    return rain_socket_evented() ? flags | MSG_DONTWAIT : flags;
}
static inline int rain_event_wait_once(int fd, bool want_wr, int to_ms) {
#ifdef __APPLE__
    int kq = kqueue();
    if (kq < 0) return -1;
    (void)fcntl(kq, F_SETFD, FD_CLOEXEC);
    struct kevent ev; struct kevent out;
    EV_SET(&ev, (uintptr_t)fd, want_wr ? EVFILT_WRITE : EVFILT_READ,
           EV_ADD | EV_ONESHOT, 0, 0, NULL);
    struct timespec ts; struct timespec *tsp = NULL;
    if (to_ms > 0LL) {
        ts.tv_sec = (time_t)(to_ms / 1000LL);
        ts.tv_nsec = (long)((to_ms % 1000LL) * 1000000LL); tsp = &ts;
    }
    int n = kevent(kq, &ev, 1, &out, 1, tsp);
    int se = errno; close(kq); errno = se;
    if (n > 0 && (out.flags & EV_ERROR) != 0) { errno = (int)out.data; return -1; }
    return n;
#elif defined(__linux__)
    int ep = epoll_create1(EPOLL_CLOEXEC);
    if (ep < 0) return -1;
    struct epoll_event ev; memset(&ev, 0, sizeof(ev));
    ev.events = (want_wr ? EPOLLOUT : EPOLLIN) | EPOLLONESHOT;
    if (epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev) != 0) { close(ep); return -1; }
    int n = epoll_wait(ep, &ev, 1, to_ms > 0 ? to_ms : -1);
    int se = errno; close(ep); errno = se; return n;
#else
    (void)fd; (void)want_wr; (void)to_ms; return 1;
#endif
}
int rain_event_wait_fd(int fd, bool want_wr, int64_t to_ms) {
#ifndef RAIN_SIM_MODE
    if (rain_fiber_active() && g_rain_fiber_hooks.wait_fd != NULL) {
        return g_rain_fiber_hooks.wait_fd(fd, want_wr, to_ms);
    }
#endif
    int64_t deadline = to_ms > 0 ? rain_time_add(rain_monotonic_ms(), to_ms) : -1;
    for (;;) {
        int64_t remain = deadline < 0 ? 0 : deadline - rain_monotonic_ms();
        if (deadline >= 0 && remain <= 0) return 0;
        int ms = remain > INT_MAX ? INT_MAX : (int)remain;
        int n = rain_event_wait_once(fd, want_wr, ms);
        if (n < 0 && errno == EINTR) continue;
        if (n == 0 && remain > INT_MAX) continue;
        return n;
    }
}
static inline int rain_socket_accept_for(int fd, int64_t ms) {
    bool evented = rain_socket_evented();
    int64_t until = ms < 0 ? -1 : rain_time_add(rain_monotonic_ms(), ms);
    if ((evented || ms >= 0) && !rain_fd_set_nonblocking(fd, true)) return -1;
    for (;;) {
#if defined(__linux__) && defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK)
        int cfd = accept4(fd, NULL, NULL, SOCK_CLOEXEC | (evented ? SOCK_NONBLOCK : 0));
#else
        int cfd = accept(fd, NULL, NULL);
#endif
        int accept_error = errno;
        if (cfd >= 0) {
#if !(defined(__linux__) && defined(SOCK_CLOEXEC) && defined(SOCK_NONBLOCK))
            rain_fd_setup(cfd);
            if (!rain_fd_set_nonblocking(cfd, evented)) { close(cfd); return -1; }
#endif
            rain_fd_timeout_set(cfd, 0LL); return cfd;
        }
        bool interrupted = accept_error == EINTR;
        if (!interrupted && accept_error != EAGAIN && accept_error != EWOULDBLOCK) {
            errno = accept_error; return -1;
        }
        int64_t remaining = until < 0 ? 0 : until - rain_monotonic_ms();
        if (until >= 0 && remaining <= 0) { errno = ETIMEDOUT; return -1; }
        if (interrupted) continue;
        int64_t wait = remaining > INT_MAX ? INT_MAX : remaining;
        int w = rain_event_wait_fd(fd, false, wait);
        if (w < 0) return -1;
    }
}
int rain_socket_accept(int fd) {
    return rain_socket_accept_for(fd, -1);
}

RainRes_TcpListener_Int rain_tcp_listen(int64_t port) {
    if (g_rain_caps.net_h != RAIN_CAP_OS && g_rain_caps.net_h != RAIN_CAP_EVENT)
        return (RainRes_TcpListener_Int){ .is_ok = false, .err = 9 };
    if (port < 0 || port > 65535)
        return (RainRes_TcpListener_Int){ .is_ok = false, .err = 1 };
#ifdef RAIN_SIM_MODE
    return rain_sim_tcp_listen("127.0.0.1", port);
#endif
    int fd = rain_socket_open(AF_INET, SOCK_STREAM, 0, rain_socket_evented());
    if (fd < 0) return (RainRes_TcpListener_Int){ .is_ok = false, .err = 1 };
    int one = 1; (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a; memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 ||
        listen(fd, SOMAXCONN > 1024 ? SOMAXCONN : 1024) != 0) {
        close(fd); return (RainRes_TcpListener_Int){ .is_ok = false, .err = 2 };
    }
    socklen_t alen = sizeof(a);
    (void)getsockname(fd, (struct sockaddr *)&a, &alen);
    return (RainRes_TcpListener_Int){ .is_ok = true,
        .ok = { .fd = fd, .port = ntohs(a.sin_port) } };
}
int64_t rain_tcp_local_port(const Rain_TcpListener *l) {
    return (int64_t)l->port;
}
static inline RainRes_TcpStream_Int rain_tcp_accept_wait(
        const Rain_TcpListener *l, int64_t ms) {
#ifdef RAIN_SIM_MODE
    return rain_sim_tcp_accept_for(l, ms);
#else
    int cfd = rain_socket_accept_for(l->fd, ms);
    if (cfd < 0) return (RainRes_TcpStream_Int){ .err = errno == ETIMEDOUT ? 12 : 1 };
    rain_tcp_set_nodelay(cfd);
    return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = cfd } };
#endif
}
RainRes_TcpStream_Int rain_tcp_accept(const Rain_TcpListener *l) {
    return rain_tcp_accept_wait(l, -1);
}
RainRes_TcpStream_Int rain_tcp_accept_for(
        const Rain_TcpListener *l, int64_t ms) {
    if (ms < 0) return (RainRes_TcpStream_Int){ .err = 1 };
    return rain_tcp_accept_wait(l, ms);
}
RainRes_TcpStream_Int rain_tcp_connect_local(int64_t port) {
    if (rain_sim_fault(RAIN_SIM_NET, "net", "tcp_connect"))
        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 11 };
    if (g_rain_caps.net_h != RAIN_CAP_OS && g_rain_caps.net_h != RAIN_CAP_EVENT)
        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 9 };
    if (port <= 0 || port > 65535)
        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 1 };
#ifdef RAIN_SIM_MODE
    return rain_sim_tcp_connect("127.0.0.1", port);
#endif
    int fd = rain_socket_open(AF_INET, SOCK_STREAM, 0, rain_socket_evented());
    if (fd < 0) return (RainRes_TcpStream_Int){ .is_ok = false, .err = 1 };
    struct sockaddr_in a; memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET; a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    int rc; do { rc = connect(fd, (struct sockaddr *)&a, sizeof(a)); }
    while (rc != 0 && errno == EINTR);
    if (rc != 0 && errno == EINPROGRESS) {
        int errv = 0; socklen_t elen = sizeof(errv);
        if (rain_event_wait_fd(fd, true, 5000LL) > 0 &&
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &errv, &elen) == 0 && errv == 0) rc = 0;
    }
    if (rc != 0) {
        rain_event_forget_fd(fd);
        close(fd); return (RainRes_TcpStream_Int){ .is_ok = false, .err = 2 };
    }
    rain_tcp_set_nodelay(fd);
    rain_fd_timeout_set(fd, 0LL);
    return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = fd } };
}
RainRes_Unit_Int rain_tcp_set_timeout(const Rain_TcpStream *s, int64_t ms) {
    if (s->fd < 0 || ms < 0 || ms > 3600000LL ||
        (rain_socket_evented() && (uint32_t)s->fd >= RAIN_FD_CAP_MAX))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
#ifdef RAIN_SIM_MODE
    return rain_sim_tcp_set_timeout(s, ms);
#endif
    rain_fd_timeout_set(s->fd, ms);
    struct timeval tv;
    tv.tv_sec = (time_t)(ms / 1000LL);
    tv.tv_usec = (suseconds_t)((ms % 1000LL) * 1000LL);
    if (setsockopt(s->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0 ||
        setsockopt(s->fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv)) != 0)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Int_Int rain_tcp_send_raw(int fd, const uint8_t *p, uint32_t len) {
    if (rain_sim_fault(RAIN_SIM_NET, "net", "tcp_send"))
        return (RainRes_Int_Int){ .is_ok = false, .err = 11 };
#ifdef RAIN_SIM_MODE
    return rain_sim_tcp_send_raw(fd, p, len);
#endif
#ifdef MSG_NOSIGNAL
    int sfl = MSG_NOSIGNAL;
#else
    int sfl = 0;
#endif
    sfl = rain_event_socket_flags(sfl);
    int64_t to_ms = rain_fd_timeout_get(fd);
    int64_t until = to_ms > 0 ? rain_time_add(rain_monotonic_ms(), to_ms) : -1;
    uint32_t sent = 0u;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, sfl);
        if (n > 0) { sent += (uint32_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (rain_socket_evented()) {
                int64_t rem = until < 0 ? 0 : until - rain_monotonic_ms();
                if (until >= 0 && rem <= 0)
                    return (RainRes_Int_Int){ .is_ok = false, .err = 12 };
                int w = rain_event_wait_fd(fd, true, until < 0 ? 0 : rem);
                if (w > 0) continue;
                return (RainRes_Int_Int){ .is_ok = false, .err = w == 0 ? 12 : 1 };
            }
            return (RainRes_Int_Int){ .is_ok = false, .err = 12 };
        }
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    }
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)sent };
}
RainRes_Int_Int rain_tcp_send(const Rain_TcpStream *s, const Rain_Bytes *b) {
    return rain_tcp_send_raw(s->fd, rain_bytes_ptr(b), rain_bytes_raw_len(b));
}
RainRes_Int_Int rain_tcp_send_buf(const Rain_TcpStream *s, const Rain_ByteBuf *b) {
    return rain_tcp_send_raw(s->fd, b->data, b->len);
}
static RainRes_Int_Int rain_tcp_read(int fd, uint8_t *p, uint32_t n, int flags) {
    flags = rain_event_socket_flags(flags);
    int64_t to_ms = rain_fd_timeout_get(fd);
    int64_t until = to_ms > 0 ? rain_time_add(rain_monotonic_ms(), to_ms) : -1;
    for (;;) {
        ssize_t r = recv(fd, p, n, flags);
        if (r >= 0) return (RainRes_Int_Int){ .is_ok = true, .ok = r };
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) return (RainRes_Int_Int){ .err = 1 };
        if (!rain_socket_evented()) return (RainRes_Int_Int){ .err = 12 };
        int64_t rem = until < 0 ? 0 : until - rain_monotonic_ms();
        if (until >= 0 && rem <= 0) return (RainRes_Int_Int){ .err = 12 };
        int w = rain_event_wait_fd(fd, false, until < 0 ? 0 : rem);
        if (w <= 0) return (RainRes_Int_Int){ .err = w == 0 ? 12 : 1 };
    }
}
RainRes_Int_Int rain_tcp_recv_buf(const Rain_TcpStream *s, Rain_ByteBuf *buf, int64_t max_b) {
#ifdef RAIN_SIM_MODE
    return rain_sim_tcp_recv_buf(s, buf, max_b);
#endif
    if (max_b <= 0 || max_b > (int64_t)RAIN_BYTES_MAX)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    uint32_t want = (uint32_t)max_b;
    if (!rain_buf_grow(buf, want))
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    RainRes_Int_Int r = rain_tcp_read(s->fd, buf->data + buf->len, want, 0);
    if (r.is_ok) buf->len += (uint32_t)r.ok;
    return r;
}
RainRes_Bytes_Int rain_tcp_recv(const Rain_TcpStream *s) {
#ifdef RAIN_SIM_MODE
    return rain_sim_tcp_recv(s);
#endif
    uint8_t probe[4096];
    RainRes_Int_Int want = rain_tcp_read(s->fd, probe, sizeof(probe), MSG_PEEK);
    if (!want.is_ok) return (RainRes_Bytes_Int){ .err = want.err };
    Rain_Bytes out = {0};
    if (want.ok == 0) return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
    if (!rain_bytes_reserve(&out, (uint32_t)want.ok)) return (RainRes_Bytes_Int){ .err = 2 };
    uint8_t *dst = rain_bytes_mut_ptr(&out);
    RainRes_Int_Int r = rain_tcp_read(s->fd, dst, (uint32_t)want.ok, 0);
    if (!r.is_ok) { rain_drop_Bytes(&out); return (RainRes_Bytes_Int){ .err = r.err }; }
    dst[r.ok] = 0u;
    if (out.tag == RAIN_BYTES_HEAP_TAG) out.u.heap.len = (uint32_t)r.ok;
    else out.tag = (uint8_t)r.ok;
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
int rain_tcp_close_stream(Rain_TcpStream s) {
#ifdef RAIN_SIM_MODE
    return rain_sim_tcp_close_stream(s);
#endif
    if (s.fd >= 0) {
        rain_event_forget_fd(s.fd);
        rain_fd_timeout_set(s.fd, 0LL);
        close(s.fd);
    }
    return 0;
}
int rain_tcp_close_listener(Rain_TcpListener l) {
#ifdef RAIN_SIM_MODE
    return rain_sim_tcp_close_listener(l);
#endif
    if (l.fd >= 0) { rain_event_forget_fd(l.fd); close(l.fd); }
    return 0;
}
typedef struct { Rain_MockStore *store; Rain_MockEntry *e; uint32_t off; }
    Rain_MockOpen;
Rain_MockOpen g_rain_mock_open[128];
static Rain_MockOpen *rain_mock_stream_locked(int fd) {
    if (fd > -2 || fd < -129) return NULL;
    Rain_MockOpen *of = &g_rain_mock_open[-2 - fd];
    return of->e ? of : NULL;
}
RainRes_File_Int rain_mock_stream_open(const Rain_Bytes *path, int64_t mode) {
    if (mode < 0 || mode > 3 || !rain_vdir_file_ok(path, false, true))
        return (RainRes_File_Int){ .err = 1 };
    Rain_MockStore *store = rain_mock_current(mode != 0);
    if (!store) return (RainRes_File_Int){ .err = mode == 0 ? 1 : 2 };
    (void)pthread_mutex_lock(&g_rain_mock_mu);
    for (int i = 0; i < 128; i++) {
        Rain_MockOpen *of = &g_rain_mock_open[i];
        if (of->e) continue;
        Rain_MockEntry *e = rain_mock_find_in(store, path, false, mode != 0);
        if (!e) {
            (void)pthread_mutex_unlock(&g_rain_mock_mu);
            return (RainRes_File_Int){ .err = mode == 0 ? 1 : 2 };
        }
        if (mode == 1) { rain_drop_Bytes(&e->value); e->tick = g_rain_mock_clock_ms; }
        of->store = store; atomic_fetch_add(&store->refs, 1u);
        of->e = e; e->refs++;
        of->off = mode == 2 ? rain_bytes_raw_len(&e->value) : 0;
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        return (RainRes_File_Int){ .is_ok = true, .ok = { .fd = -2 - i, .mode = (int)mode } };
    }
    (void)pthread_mutex_unlock(&g_rain_mock_mu);
    return (RainRes_File_Int){ .err = 2 };
}
static int rain_mock_stream_close_fd(int fd) {
    (void)pthread_mutex_lock(&g_rain_mock_mu);
    Rain_MockOpen *of = rain_mock_stream_locked(fd);
    if (!of) { (void)pthread_mutex_unlock(&g_rain_mock_mu); return -1; }
    Rain_MockEntry *e = of->e; Rain_MockStore *store = of->store;
    assert(e != NULL);
    assert(e->refs > 0u);
    of->e = NULL; of->store = NULL; e->refs--;
    if (!e->refs && !e->used) rain_drop_Bytes(&e->value);
    (void)pthread_mutex_unlock(&g_rain_mock_mu);
    rain_mock_store_release(store);
    return 0;
}
static bool rain_mock_stream_meta_fd(int fd, int op, int64_t off,
                                     RainRes_Int_Int *out) {
    (void)pthread_mutex_lock(&g_rain_mock_mu);
    Rain_MockOpen *of = rain_mock_stream_locked(fd);
    if (!of) { (void)pthread_mutex_unlock(&g_rain_mock_mu); return false; }
    if (op == 0) {
        if (off < 0 || off > (int64_t)RAIN_BYTES_MAX) *out = (RainRes_Int_Int){ .err = 1 };
        else { of->off = (uint32_t)off; *out = (RainRes_Int_Int){ .is_ok = true,
            .ok = off }; }
    } else if (op == 1) {
        *out = (RainRes_Int_Int){ .is_ok = true,
            .ok = rain_bytes_raw_len(&of->e->value) };
    }
    (void)pthread_mutex_unlock(&g_rain_mock_mu);
    return true;
}
static bool rain_mock_stream_read_fd(int fd, int mode, Rain_ByteBuf *b,
                                     int64_t max_b, RainRes_Int_Int *out) {
    (void)pthread_mutex_lock(&g_rain_mock_mu);
    Rain_MockOpen *of = rain_mock_stream_locked(fd);
    if (!of) { (void)pthread_mutex_unlock(&g_rain_mock_mu); return false; }
    if ((mode != 0 && mode != 3) || max_b <= 0 || max_b > (int64_t)RAIN_BYTES_MAX) {
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        *out = (RainRes_Int_Int){ .err = 1 }; return true;
    }
    Rain_Bytes *v = &of->e->value; uint32_t n = rain_bytes_raw_len(v);
    n = of->off < n ? n - of->off : 0;
    if (n > (uint32_t)max_b) n = (uint32_t)max_b;
    if (!rain_buf_grow(b, n)) {
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        *out = (RainRes_Int_Int){ .err = 2 }; return true;
    }
    if (n) memcpy(b->data + b->len, rain_bytes_ptr(v) + of->off, n);
    b->len += n; of->off += n;
    (void)pthread_mutex_unlock(&g_rain_mock_mu);
    *out = (RainRes_Int_Int){ .is_ok = true, .ok = n }; return true;
}
static bool rain_mock_stream_write_fd(int fd, int mode, const Rain_ByteBuf *b,
                                      RainRes_Int_Int *out) {
    (void)pthread_mutex_lock(&g_rain_mock_mu);
    Rain_MockOpen *of = rain_mock_stream_locked(fd);
    if (!of) { (void)pthread_mutex_unlock(&g_rain_mock_mu); return false; }
    if (!mode) {
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        *out = (RainRes_Int_Int){ .err = 1 }; return true;
    }
    if (!b->len) {
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        *out = (RainRes_Int_Int){ .is_ok = true }; return true;
    }
    Rain_Bytes *v = &of->e->value; uint32_t n = rain_bytes_raw_len(v);
    uint32_t off = mode == 2 ? n : of->off;
    if (b->len > RAIN_BYTES_MAX - off || !rain_bytes_reserve(v, off + b->len > n ?
        off + b->len : n)) {
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        *out = (RainRes_Int_Int){ .err = 2 }; return true;
    }
    uint32_t end = off + b->len, size = end > n ? end : n;
    uint8_t *data = rain_bytes_mut_ptr(v);
    if (off > n) memset(data + n, 0, off - n);
    memcpy(data + off, b->data, b->len); data[size] = 0;
    if (v->tag == RAIN_BYTES_HEAP_TAG) v->u.heap.len = size;
    else v->tag = (uint8_t)size;
    of->off = end; of->e->tick = g_rain_mock_clock_ms;
    (void)pthread_mutex_unlock(&g_rain_mock_mu);
    *out = (RainRes_Int_Int){ .is_ok = true, .ok = b->len }; return true;
}

RainRes_File_Int rain_file_open(const Rain_Bytes *path, int64_t mode) {
    if (!rain_valid_path(path)) return (RainRes_File_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_open"))
        return (RainRes_File_Int){ .is_ok = false, .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) return rain_sim_file_open(path, mode);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK)
        return rain_mock_stream_open(path, mode);
    if (g_rain_caps.files_h != RAIN_CAP_OS)
        return (RainRes_File_Int){ .is_ok = false, .err = 9 };
    if (mode < 0 || mode > 3)
        return (RainRes_File_Int){ .is_ok = false, .err = 1 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf))
        return (RainRes_File_Int){ .is_ok = false, .err = 1 };
    int fl = (mode == 0) ? O_RDONLY :
             (mode == 1) ? (O_WRONLY|O_CREAT|O_TRUNC) :
             (mode == 2) ? (O_WRONLY|O_CREAT|O_APPEND) : (O_RDWR|O_CREAT);
    int fd = open(pbuf, fl, 0644);
    if (fd < 0) return (RainRes_File_Int){ .is_ok = false, .err = 1 };
    return (RainRes_File_Int){ .is_ok = true, .ok = { .fd = fd, .mode = (int)mode } };
}
RainRes_Int_Int rain_file_read_chunk(const Rain_File *f, Rain_ByteBuf *buf, int64_t max_b) {
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_read_chunk"))
        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };
    RainRes_Int_Int mres = {0};
    if (rain_mock_stream_read_fd(f->fd, f->mode, buf, max_b, &mres)) return mres;
#ifdef RAIN_SIM_MODE
    return rain_sim_file_read_chunk(f, buf, max_b);
#endif
    if (f->fd < 0 || max_b <= 0 || max_b > (int64_t)RAIN_BYTES_MAX)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    if (f->mode != 0 && f->mode != 3) return (RainRes_Int_Int){ .err = 1 };
    if ((uint64_t)buf->len + (uint64_t)max_b > buf->cap) {
        struct stat st;
        off_t off = lseek(f->fd, 0, SEEK_CUR);
        if (off >= 0 && fstat(f->fd, &st) == 0 && S_ISREG(st.st_mode)) {
            if (off >= st.st_size) {
                uint8_t byte; ssize_t n;
                do { n = pread(f->fd, &byte, 1, off); } while (n < 0 && errno == EINTR);
                if (n == 0) return (RainRes_Int_Int){ .is_ok = true, .ok = 0 };
                if (n < 0) return (RainRes_Int_Int){ .err = 1 };
            } else if (st.st_size - off < max_b) max_b = st.st_size - off;
        }
    }
    if (!rain_buf_grow(buf, (uint32_t)max_b))
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    for (;;) {
        ssize_t n = read(f->fd, buf->data + buf->len, (size_t)max_b);
        if (n >= 0) { buf->len += (uint32_t)n;
            return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n }; }
        if (errno == EINTR) continue;
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    }
}
RainRes_Int_Int rain_file_write_chunk(const Rain_File *f, const Rain_ByteBuf *buf) {
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_write_chunk"))
        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };
    RainRes_Int_Int mres = {0};
    if (rain_mock_stream_write_fd(f->fd, f->mode, buf, &mres)) return mres;
#ifdef RAIN_SIM_MODE
    return rain_sim_file_write_chunk(f, buf);
#endif
    if (f->fd < 0 || f->mode == 0) return (RainRes_Int_Int){ .err = 1 };
    uint32_t wr = 0u;
    while (wr < buf->len) {
        ssize_t n = write(f->fd, buf->data + wr, buf->len - wr);
        if (n > 0) { wr += (uint32_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        if (wr > 0u) break;
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    }
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)wr };
}
RainRes_Int_Int rain_file_seek(const Rain_File *f, int64_t off) {
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_seek"))
        return (RainRes_Int_Int){ .is_ok = false, .err = 10 };
    RainRes_Int_Int mres = {0};
    if (rain_mock_stream_meta_fd(f->fd, 0, off, &mres)) return mres;
#ifdef RAIN_SIM_MODE
    return rain_sim_file_seek(f, off);
#endif
    if (f->fd < 0 || off < 0)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    off_t r = lseek(f->fd, (off_t)off, SEEK_SET);
    if (r < 0) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)r };
}
RainRes_Int_Int rain_file_size(const Rain_File *f) {
    RainRes_Int_Int mres = {0};
    if (rain_mock_stream_meta_fd(f->fd, 1, 0, &mres)) return mres;
#ifdef RAIN_SIM_MODE
    return rain_sim_file_size(f);
#endif
    if (f->fd < 0) return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    struct stat st;
    if (fstat(f->fd, &st) != 0)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)st.st_size };
}
RainRes_Unit_Int rain_file_sync_fd(const Rain_File *f) {
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_sync_fd"))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 10 };
    RainRes_Int_Int mres = {0};
    if (rain_mock_stream_meta_fd(f->fd, 2, 0, &mres))
        return (RainRes_Unit_Int){ .is_ok = true };
#ifdef RAIN_SIM_MODE
    return rain_sim_file_sync_fd(f);
#endif
    if (f->fd < 0) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    int rc; do { rc = fsync(f->fd); } while (rc < 0 && errno == EINTR);
    if (rc != 0) return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
int rain_file_close(Rain_File f) {
    if (rain_mock_stream_close_fd(f.fd) == 0) return 0;
#ifdef RAIN_SIM_MODE
    return rain_sim_file_close(f);
#endif
    if (f.fd >= 0) close(f.fd); return 0;
}
bool rain_udp_send_buffer(int fd) {
    int size = 0, target = 65535; socklen_t n = sizeof(size);
    return getsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, &n) == 0 &&
           (size >= target || setsockopt(fd, SOL_SOCKET, SO_SNDBUF,
                                        &target, sizeof(target)) == 0);
}

RainRes_UdpSocket_Int rain_udp_bind(int64_t port) {
    if (rain_sim_fault(RAIN_SIM_NET, "net", "udp_bind"))
        return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 11 };
    if (g_rain_caps.net_h != RAIN_CAP_OS && g_rain_caps.net_h != RAIN_CAP_EVENT)
        return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 9 };
    if (port < 0 || port > 65535)
        return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 1 };
#ifdef RAIN_SIM_MODE
    return rain_sim_udp_bind("127.0.0.1", port);
#endif
    int fd = rain_socket_open(AF_INET, SOCK_DGRAM, 0, rain_socket_evented());
    if (fd < 0) return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 1 };
    if (!rain_udp_send_buffer(fd)) {
        close(fd); return (RainRes_UdpSocket_Int){ .err = 1 };
    }
    struct sockaddr_in sa; memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET; sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) {
        close(fd); return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 2 };
    }
    socklen_t sl = sizeof(sa);
    if (getsockname(fd, (struct sockaddr *)&sa, &sl) != 0) {
        close(fd); return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 3 };
    }
    rain_fd_timeout_set(fd, 0LL);
    return (RainRes_UdpSocket_Int){ .is_ok = true,
        .ok = { .fd = fd, .port = ntohs(sa.sin_port) } };
}
int64_t rain_udp_local_port(const Rain_UdpSocket *u) {
    return (int64_t)u->port;
}
RainRes_Int_Int rain_udp_send_addr(int fd, const Rain_ByteBuf *buf,
        const struct sockaddr *addr, socklen_t addr_len) {
    int flags = rain_event_socket_flags(0);
    for (;;) {
        ssize_t n = sendto(fd, buf->data, buf->len, flags, addr, addr_len);
        if (n >= 0) return (RainRes_Int_Int){ .is_ok = true, .ok = n };
        if (errno == EINTR) continue;
        if (rain_socket_evented() &&
            (errno == EAGAIN || errno == EWOULDBLOCK)) {
            int w = rain_event_wait_fd(fd, true, rain_fd_timeout_get(fd));
            if (w > 0) continue;
            return (RainRes_Int_Int){ .err = w == 0 ? 12 : 1 };
        }
        return (RainRes_Int_Int){ .err = 1 };
    }
}
RainRes_Int_Int rain_udp_send_to(const Rain_UdpSocket *u, int64_t port, const Rain_ByteBuf *buf) {
    if (u->fd < 0 || port <= 0 || port > 65535 || buf->len > RAIN_UDP_PAYLOAD_MAX)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
#ifdef RAIN_SIM_MODE
    return rain_sim_udp_send_to(u, "127.0.0.1", port, buf);
#endif
    struct sockaddr_in sa; memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET; sa.sin_port = htons((uint16_t)port);
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    return rain_udp_send_addr(u->fd, buf, (struct sockaddr *)&sa, sizeof(sa));
}
RainRes_Unit_Int rain_udp_set_timeout(const Rain_UdpSocket *u, int64_t ms) {
    if (u->fd < 0 || ms < 0 || ms > 3600000LL ||
        (rain_socket_evented() && (uint32_t)u->fd >= RAIN_FD_CAP_MAX))
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
#ifdef RAIN_SIM_MODE
    return rain_sim_udp_set_timeout(u, ms);
#endif
    rain_fd_timeout_set(u->fd, ms);
    struct timeval tv; tv.tv_sec = (time_t)(ms / 1000LL);
    tv.tv_usec = (suseconds_t)((ms % 1000LL) * 1000LL);
    if (setsockopt(u->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) != 0)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_UdpPacket_Int rain_udp_recv_from_buf(const Rain_UdpSocket *u, Rain_ByteBuf *buf,
    int64_t max_b) {
#ifdef RAIN_SIM_MODE
    return rain_sim_udp_recv_from_buf(u, buf, max_b);
#endif
    if (u->fd < 0 || max_b <= 0 || max_b > 65535)
        return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 1 };
    if (!rain_buf_grow(buf, (uint32_t)max_b))
        return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 2 };
    int flags = rain_event_socket_flags(0);
    for (;;) {
        struct sockaddr_storage sa; socklen_t sl = sizeof(sa);
        ssize_t n = recvfrom(u->fd, buf->data + buf->len, (size_t)max_b, flags,
                             (struct sockaddr *)&sa, &sl);
        if (n >= 0) {
            uint16_t sp = sa.ss_family == AF_INET6
                ? ntohs(((struct sockaddr_in6 *)&sa)->sin6_port)
                : ntohs(((struct sockaddr_in *)&sa)->sin_port);
            buf->len += (uint32_t)n;
            return (RainRes_UdpPacket_Int){ .is_ok = true,
                .ok = { .port = (int64_t)sp, .len = (int64_t)n } };
        }
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) {
            if (rain_socket_evented()) {
                int w = rain_event_wait_fd(u->fd, false, rain_fd_timeout_get(u->fd));
                if (w > 0) continue;
                return (RainRes_UdpPacket_Int){ .is_ok = false,
                    .err = w == 0 ? 12 : 1 };
            }
            return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 12 };
        }
        return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 1 };
    }
}
int rain_udp_close(Rain_UdpSocket u) {
#ifdef RAIN_SIM_MODE
    return rain_sim_udp_close(u);
#endif
    if (u.fd >= 0) {
        rain_event_forget_fd(u.fd);
        rain_fd_timeout_set(u.fd, 0LL);
        close(u.fd);
    }
    return 0;
}

