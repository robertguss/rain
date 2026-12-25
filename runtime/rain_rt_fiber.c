#include "rain_rt_internal.h"

#ifndef RAIN_SIM_MODE
enum {
    RAIN_FIBER_MAX_WORKERS = 64, RAIN_FIBER_CHUNK_CAP = 256,
    RAIN_FIBER_MAX_CHUNKS = 256, RAIN_FIBER_REUSE = 64,
    RAIN_FIBER_ARG_INLINE = 256, RAIN_FIBER_IO_BUDGET = 32,
    RAIN_RUNNABLE = 0, RAIN_WAIT_FD = 1, RAIN_WAIT_TIMER = 2,
    RAIN_WAIT_COWN = 3, RAIN_WAIT_JOIN = 4, RAIN_FINISHED = 5
};
typedef struct Rain_Fiber Rain_Fiber;
struct Rain_Fiber {
    Rain_FiberContext context;
    Rain_FiberStack stack;
    Rain_FiberLocals locals;
    Rain_Fiber *next, *fd_prev, *fd_next;
    Rain_Scope *scope, *joining;
    void *(*entry)(void *);
    void *arg;
    _Alignas(max_align_t) uint8_t arg_buf[RAIN_FIBER_ARG_INLINE];
    bool arg_heap;
    Rain_CownHeader *const *heads;
    const uint64_t *versions;
    uint32_t head_count, timer_idx;
    int64_t deadline;
    int state, fd, result;
    bool write;
};
typedef struct Rain_FiberChunk {
    struct Rain_FiberChunk *next;
    Rain_Fiber items[RAIN_FIBER_CHUNK_CAP];
} Rain_FiberChunk;
typedef struct { Rain_Fiber *head, *tail; } Rain_FiberQueue;
typedef struct {
    Rain_Fiber *readers, *writers;
    uint64_t armed_gen;
    uint8_t armed_mask;
} Rain_FdSlot;
typedef struct {
    Rain_FiberContext context;
    Rain_FiberStack spare[RAIN_FIBER_REUSE];
    unsigned spare_count, id;
    Rain_FdSlot *fd_table;
    uint32_t fd_cap;
    Rain_Fiber **timers;
    uint32_t timer_count, timer_cap;
    pthread_mutex_t ready_mu;
    Rain_FiberQueue steal_ready, local_ready;
    _Atomic uint32_t steal_count;
    Rain_Fiber *cown_waiters, *join_waiters, *current;
    _Atomic uint32_t cown_wait_count, join_wait_count;
    _Atomic bool cown_dirty, join_dirty, idle;
    pthread_t thread;
#ifdef __linux__
    int reactor, wake_fd;
#else
    int reactor, wake[2];
#endif
} Rain_Worker;
static _Atomic(_Atomic uint64_t *) g_rain_fd_gen_pages[RAIN_FD_TO_PAGES];
static inline uint64_t rain_fd_gen_get(int fd) {
    if (fd < 0 || (uint32_t)fd >= RAIN_FD_CAP_MAX) return 0ull;
    uint32_t p = (uint32_t)fd / RAIN_FD_TO_PAGE;
    _Atomic uint64_t *page = atomic_load_explicit(&g_rain_fd_gen_pages[p], memory_order_acquire);
    if (!page) return 0ull;
    return atomic_load_explicit(&page[(uint32_t)fd % RAIN_FD_TO_PAGE], memory_order_acquire);
}
static inline void rain_fd_gen_bump(int fd) {
    if (fd < 0 || (uint32_t)fd >= RAIN_FD_CAP_MAX) return;
    uint32_t p = (uint32_t)fd / RAIN_FD_TO_PAGE;
    _Atomic uint64_t *page = atomic_load_explicit(&g_rain_fd_gen_pages[p], memory_order_acquire);
    if (!page) {
        _Atomic uint64_t *fresh = (_Atomic uint64_t *)calloc(RAIN_FD_TO_PAGE, sizeof(*fresh));
        if (!fresh) return;
        _Atomic uint64_t *expected = NULL;
        if (atomic_compare_exchange_strong_explicit(
                &g_rain_fd_gen_pages[p], &expected, fresh,
                memory_order_release, memory_order_acquire)) {
            page = fresh;
        } else {
            free(fresh);
            page = expected;
        }
    }
    atomic_fetch_add_explicit(&page[(uint32_t)fd % RAIN_FD_TO_PAGE], 1ull, memory_order_release);
}
static void rain_fd_gen_free_all(void) {
    for (uint32_t p = 0u; p < RAIN_FD_TO_PAGES; p++) {
        _Atomic uint64_t *page = atomic_exchange(&g_rain_fd_gen_pages[p], NULL);
        if (page) free(page);
    }
}
pthread_once_t g_rain_workers_once = PTHREAD_ONCE_INIT;
pthread_mutex_t g_rain_fiber_mu = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_rain_fiber_cv = PTHREAD_COND_INITIALIZER;
Rain_Worker *g_rain_workers;
Rain_FiberChunk *g_rain_fiber_chunks;
uint32_t g_rain_fiber_chunk_count;
Rain_Fiber *g_rain_fiber_free;
uint32_t g_rain_fiber_count;
_Atomic unsigned g_rain_worker_count;
_Atomic uint32_t g_rain_stealable;
_Atomic uint32_t g_rain_submit_rr;
_Atomic uint32_t g_rain_fiber_cown_waiters;
_Atomic uint32_t g_rain_fiber_join_waiters;
_Atomic bool g_rain_workers_stop;
_Thread_local Rain_Worker *g_rain_worker;
static inline void rain_queue_push(Rain_FiberQueue *q, Rain_Fiber *fiber) {
    fiber->next = NULL;
    if (q->tail) q->tail->next = fiber;
    else q->head = fiber;
    q->tail = fiber;
}
static inline Rain_Fiber *rain_queue_pop(Rain_FiberQueue *q) {
    Rain_Fiber *fiber = q->head;
    if (fiber) {
        q->head = fiber->next;
        if (!q->head) q->tail = NULL;
    }
    return fiber;
}
static int rain_fiber_watch_wake(Rain_Worker *worker, int fd) {
#ifdef __linux__
    struct epoll_event event = { .events = EPOLLIN, .data.u64 = 0ull };
    return epoll_ctl(worker->reactor, EPOLL_CTL_ADD, fd, &event);
#elif defined(__APPLE__)
    struct kevent event;
    EV_SET(&event, (uintptr_t)fd, EVFILT_READ, EV_ADD, 0, 0, NULL);
    int rc;
    do { rc = kevent(worker->reactor, &event, 1, NULL, 0, NULL); }
    while (rc < 0 && errno == EINTR);
    return rc;
#else
    (void)worker; (void)fd; errno = ENOSYS; return -1;
#endif
}
static int rain_fiber_fd_apply(Rain_Worker *worker, int fd, unsigned prev,
                               unsigned next) {
    if (prev == next) return 0;
#ifdef __linux__
    struct epoll_event event = {0};
    event.events = ((next & 1u) ? EPOLLIN : 0u) | ((next & 2u) ? EPOLLOUT : 0u) | EPOLLET;
    event.data.u64 = (uint64_t)(uint32_t)fd + 1ull;
    int op = prev == 0u ? EPOLL_CTL_ADD : (next == 0u ? EPOLL_CTL_DEL : EPOLL_CTL_MOD);
    int rc = epoll_ctl(worker->reactor, op, fd, &event);
    if (rc != 0 && op == EPOLL_CTL_ADD && errno == EEXIST)
        rc = epoll_ctl(worker->reactor, EPOLL_CTL_MOD, fd, &event);
    if (rc != 0 && op == EPOLL_CTL_DEL && (errno == ENOENT || errno == EBADF)) return 0;
    return rc;
#elif defined(__APPLE__)
    struct kevent evs[2];
    int count = 0;
    if ((prev & 1u) != (next & 1u)) {
        uint16_t fl = (next & 1u) ? (uint16_t)(EV_ADD | EV_CLEAR) : (uint16_t)EV_DELETE;
        EV_SET(&evs[count++], (uintptr_t)fd, EVFILT_READ, fl, 0, 0, (void *)1);
    }
    if ((prev & 2u) != (next & 2u)) {
        uint16_t fl = (next & 2u) ? (uint16_t)(EV_ADD | EV_CLEAR) : (uint16_t)EV_DELETE;
        EV_SET(&evs[count++], (uintptr_t)fd, EVFILT_WRITE, fl, 0, 0, (void *)1);
    }
    int rc;
    do { rc = kevent(worker->reactor, evs, count, NULL, 0, NULL); }
    while (rc < 0 && errno == EINTR);
    if (rc < 0 && next == 0u && (errno == ENOENT || errno == EBADF)) return 0;
    return rc;
#else
    (void)worker; (void)fd; (void)prev; (void)next; errno = ENOSYS; return -1;
#endif
}
static inline void rain_timer_swap(Rain_Worker *w, uint32_t a, uint32_t b) {
    Rain_Fiber *tmp = w->timers[a];
    w->timers[a] = w->timers[b];
    w->timers[b] = tmp;
    w->timers[a]->timer_idx = a;
    w->timers[b]->timer_idx = b;
}
static void rain_timer_sift_up(Rain_Worker *w, uint32_t idx) {
    while (idx > 0u) {
        uint32_t parent = (idx - 1u) / 2u;
        if (w->timers[parent]->deadline <= w->timers[idx]->deadline) break;
        rain_timer_swap(w, parent, idx);
        idx = parent;
    }
}
static void rain_timer_sift_down(Rain_Worker *w, uint32_t idx) {
    for (;;) {
        uint32_t left = 2u * idx + 1u;
        uint32_t best = idx;
        if (left < w->timer_count &&
            w->timers[left]->deadline < w->timers[best]->deadline) best = left;
        if (left + 1u < w->timer_count &&
            w->timers[left + 1u]->deadline < w->timers[best]->deadline)
            best = left + 1u;
        if (best == idx) break;
        rain_timer_swap(w, idx, best);
        idx = best;
    }
}
static void rain_timer_push(Rain_Worker *w, Rain_Fiber *f) {
    assert(f->timer_idx == UINT32_MAX);
    assert(f->deadline >= 0);
    if (w->timer_count == w->timer_cap) {
        uint32_t ncap = w->timer_cap ? w->timer_cap * 2u : 64u;
        Rain_Fiber **arr = realloc(w->timers, (size_t)ncap * sizeof(*arr));
        if (!arr) abort();
        w->timers = arr;
        w->timer_cap = ncap;
    }
    uint32_t idx = w->timer_count++;
    w->timers[idx] = f;
    f->timer_idx = idx;
    rain_timer_sift_up(w, idx);
}
static void rain_timer_remove(Rain_Worker *w, Rain_Fiber *f) {
    uint32_t idx = f->timer_idx;
    if (idx == UINT32_MAX) return;
    assert(idx < w->timer_count);
    assert(w->timers[idx] == f);
    uint32_t last = --w->timer_count;
    f->timer_idx = UINT32_MAX;
    if (idx < last) {
        Rain_Fiber *moved = w->timers[last];
        w->timers[idx] = moved;
        moved->timer_idx = idx;
        rain_timer_sift_up(w, idx);
        if (moved->timer_idx == idx) rain_timer_sift_down(w, idx);
    }
}
static inline int rain_timer_next_ms(const Rain_Worker *w, int64_t now) {
    if (w->timer_count == 0u) return -1;
    int64_t diff = w->timers[0]->deadline - now;
    if (diff <= 0) return 0;
    return diff > INT_MAX ? INT_MAX : (int)diff;
}
static bool rain_fiber_fd_ensure(Rain_Worker *w, int fd) {
    if (fd < 0 || (uint32_t)fd >= RAIN_FD_CAP_MAX) { errno = EBADF; return 0; }
    uint32_t need = (uint32_t)fd + 1u;
    if (need <= w->fd_cap) return true;
    uint32_t ncap = w->fd_cap ? w->fd_cap : 64u;
    while (ncap < need) ncap *= 2u;
    if (ncap > RAIN_FD_CAP_MAX) ncap = RAIN_FD_CAP_MAX;
    Rain_FdSlot *tbl = realloc(w->fd_table, (size_t)ncap * sizeof(*tbl));
    if (!tbl) { errno = ENOMEM; return false; }
    memset(tbl + w->fd_cap, 0, (size_t)(ncap - w->fd_cap) * sizeof(*tbl));
    w->fd_table = tbl;
    w->fd_cap = ncap;
    return true;
}
static inline void rain_fd_list_push(Rain_Fiber **head, Rain_Fiber *f) {
    f->fd_prev = NULL;
    f->fd_next = *head;
    if (*head) (*head)->fd_prev = f;
    *head = f;
}
static inline void rain_fd_list_unlink(Rain_Fiber **head, Rain_Fiber *f) {
    if (f->fd_prev) f->fd_prev->fd_next = f->fd_next;
    else *head = f->fd_next;
    if (f->fd_next) f->fd_next->fd_prev = f->fd_prev;
    f->fd_prev = NULL;
    f->fd_next = NULL;
}
static int rain_fiber_fd_add(Rain_Worker *w, Rain_Fiber *f) {
    if (!rain_fiber_fd_ensure(w, f->fd)) return -1;
    Rain_FdSlot *slot = &w->fd_table[f->fd];
    uint64_t gen = rain_fd_gen_get(f->fd);
    if (slot->armed_mask != 0u && slot->armed_gen != gen) slot->armed_mask = 0u;
    unsigned prev = slot->armed_mask;
    unsigned want = f->write ? 2u : 1u;
    unsigned next = prev | want;
    if (prev != next) {
        if (rain_fiber_fd_apply(w, f->fd, prev, next) != 0) return -1;
        slot->armed_mask = (uint8_t)next;
        slot->armed_gen = gen;
    }
    Rain_Fiber **list = f->write ? &slot->writers : &slot->readers;
    rain_fd_list_push(list, f);
    return 0;
}
static void rain_fiber_fd_del(Rain_Worker *w, Rain_Fiber *f) {
    assert(f->fd >= 0);
    assert((uint32_t)f->fd < w->fd_cap);
    Rain_FdSlot *slot = &w->fd_table[f->fd];
    Rain_Fiber **list = f->write ? &slot->writers : &slot->readers;
    rain_fd_list_unlink(list, f);
}
static void rain_fiber_fd_forget(int fd) {
    if (fd < 0 || (uint32_t)fd >= RAIN_FD_CAP_MAX) return;
    rain_fd_gen_bump(fd);
    Rain_Worker *w = g_rain_worker;
    if (!w || (uint32_t)fd >= w->fd_cap) return;
    Rain_FdSlot *slot = &w->fd_table[fd];
    if (slot->armed_mask == 0u) return;
    (void)rain_fiber_fd_apply(w, fd, slot->armed_mask, 0u);
    slot->armed_mask = 0u;
}
static inline void rain_fiber_waker_drain(int fd) {
#ifdef __linux__
    uint64_t val = 0ull;
    ssize_t count;
    do { count = read(fd, &val, sizeof(val)); } while (count < 0 && errno == EINTR);
#else
    char bytes[128];
    ssize_t count;
    do { count = read(fd, bytes, sizeof(bytes)); }
    while (count > 0 || (count < 0 && errno == EINTR));
#endif
}
static inline void rain_worker_wake(Rain_Worker *w) {
#ifdef __linux__
    const uint64_t one = 1ull;
    ssize_t n;
    do { n = write(w->wake_fd, &one, sizeof(one)); } while (n < 0 && errno == EINTR);
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) abort();
#else
    const char byte = 0;
    ssize_t n;
    do { n = write(w->wake[1], &byte, 1); } while (n < 0 && errno == EINTR);
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) abort();
#endif
}
static inline void rain_fiber_wake_one_idle(unsigned start) {
    unsigned workers = atomic_load(&g_rain_worker_count);
    for (unsigned i = 0; i < workers; i++) {
        Rain_Worker *w = &g_rain_workers[(start + i) % workers];
        if (atomic_load(&w->idle) && atomic_exchange(&w->idle, false)) {
            rain_worker_wake(w);
            return;
        }
    }
}
static inline void rain_fiber_notify_cowns(void) {
    if (atomic_load_explicit(&g_rain_fiber_cown_waiters, memory_order_seq_cst) == 0u) return;
    unsigned workers = atomic_load(&g_rain_worker_count);
    for (unsigned i = 0; i < workers; i++) {
        Rain_Worker *w = &g_rain_workers[i];
        if (atomic_load(&w->cown_wait_count) > 0u) {
            atomic_store(&w->cown_dirty, true);
            rain_worker_wake(w);
        }
    }
}
static inline void rain_fiber_notify_joins(void) {
    unsigned workers = atomic_load(&g_rain_worker_count);
    for (unsigned i = 0; i < workers; i++) {
        Rain_Worker *w = &g_rain_workers[i];
        if (atomic_load(&w->join_wait_count) > 0u) {
            atomic_store(&w->join_dirty, true);
            rain_worker_wake(w);
        }
    }
}
static void rain_fiber_wake_list(Rain_Worker *w, Rain_Fiber **list) {
    Rain_Fiber *f = *list;
    *list = NULL;
    while (f) {
        Rain_Fiber *nxt = f->fd_next;
        f->fd_prev = NULL;
        f->fd_next = NULL;
        rain_timer_remove(w, f);
        f->deadline = -1;
        f->result = 1;
        f->state = RAIN_RUNNABLE;
        rain_queue_push(&w->local_ready, f);
        f = nxt;
    }
}
static void rain_fiber_wake_fd(Rain_Worker *w, int fd, bool rd, bool wr) {
    if (fd < 0 || (uint32_t)fd >= w->fd_cap) return;
    Rain_FdSlot *slot = &w->fd_table[fd];
    if (rd && slot->readers) rain_fiber_wake_list(w, &slot->readers);
    if (wr && slot->writers) rain_fiber_wake_list(w, &slot->writers);
}
static void rain_fiber_events(Rain_Worker *worker, int ms) {
#ifdef __linux__
    struct epoll_event events[128];
    int count = epoll_wait(worker->reactor, events, 128, ms);
#elif defined(__APPLE__)
    struct kevent events[128];
    struct timespec ts = { .tv_sec = ms / 1000, .tv_nsec = (ms % 1000) * 1000000L };
    int count = kevent(worker->reactor, NULL, 0, events, 128, ms < 0 ? NULL : &ts);
#else
    (void)worker; (void)ms; abort();
#endif
#if defined(__linux__) || defined(__APPLE__)
    if (count < 0 && errno != EINTR) abort();
    for (int i = 0; i < count; i++) {
#ifdef __linux__
        if (events[i].data.u64 == 0ull) {
            rain_fiber_waker_drain(worker->wake_fd); continue;
        }
        int fd = (int)(events[i].data.u64 - 1ull);
        uint32_t ev = events[i].events;
        bool rd = (ev & (EPOLLIN | EPOLLERR | EPOLLHUP)) != 0u;
        bool wr = (ev & (EPOLLOUT | EPOLLERR | EPOLLHUP)) != 0u;
#else
        if (!events[i].udata) {
            rain_fiber_waker_drain(worker->wake[0]); continue;
        }
        int fd = (int)events[i].ident;
        bool rd = events[i].filter == EVFILT_READ;
        bool wr = events[i].filter == EVFILT_WRITE;
#endif
        rain_fiber_wake_fd(worker, fd, rd, wr);
    }
#endif
}
static inline bool rain_fiber_versions_changed(Rain_CownHeader *const *heads,
                                              const uint64_t *versions, uint32_t count) {
    for (uint32_t i = 0; i < count; i++)
        if (atomic_load(&heads[i]->version) != versions[i]) return true;
    return false;
}
static void rain_timer_expire(Rain_Worker *w, int64_t now) {
    while (w->timer_count > 0u && w->timers[0]->deadline <= now) {
        Rain_Fiber *f = w->timers[0];
        rain_timer_remove(w, f);
        if (f->state == RAIN_WAIT_FD) rain_fiber_fd_del(w, f);
        f->deadline = -1;
        f->state = RAIN_RUNNABLE;
        rain_queue_push(&w->local_ready, f);
    }
}
static void rain_worker_wake_cowns(Rain_Worker *w) {
    Rain_Fiber **link = &w->cown_waiters;
    while (*link) {
        Rain_Fiber *f = *link;
        if (rain_fiber_versions_changed(f->heads, f->versions, f->head_count)) {
            *link = f->next;
            atomic_fetch_sub(&g_rain_cown_waiters_total, 1u);
            atomic_fetch_sub(&g_rain_fiber_cown_waiters, 1u);
            atomic_fetch_sub(&w->cown_wait_count, 1u);
            f->state = RAIN_RUNNABLE;
            rain_queue_push(&w->local_ready, f);
        } else { link = &f->next; }
    }
}
static void rain_worker_wake_joins(Rain_Worker *w) {
    Rain_Fiber **link = &w->join_waiters;
    while (*link) {
        Rain_Fiber *f = *link;
        if (atomic_load(&f->joining->pending) == 0u) {
            *link = f->next;
            atomic_fetch_sub(&g_rain_fiber_join_waiters, 1u);
            atomic_fetch_sub(&w->join_wait_count, 1u);
            f->state = RAIN_RUNNABLE;
            rain_queue_push(&w->local_ready, f);
        } else { link = &f->next; }
    }
}
static inline void rain_worker_check_notifications(Rain_Worker *w) {
    if (atomic_load(&w->cown_dirty) && atomic_exchange(&w->cown_dirty, false))
        rain_worker_wake_cowns(w);
    if (atomic_load(&w->join_dirty) && atomic_exchange(&w->join_dirty, false))
        rain_worker_wake_joins(w);
}
static void rain_worker_suspend(bool finishing) {
    Rain_Worker *worker = g_rain_worker;
    Rain_Fiber *fiber = worker->current;
    g_rain_fiber_locals = NULL;
    rain_fiber_switch(&fiber->context, &worker->context, finishing);
}
static _Noreturn void rain_worker_entry(void) {
    Rain_Fiber *fiber = g_rain_worker->current;
    (void)fiber->entry(fiber->arg);
    fiber->state = RAIN_FINISHED;
    rain_worker_suspend(true);
    abort();
}
static void rain_worker_done(Rain_Worker *worker, Rain_Fiber *fiber) {
    Rain_Scope *scope = fiber->scope;
    rain_fiber_drop_locals(&fiber->locals);
    rain_fiber_context_destroy(&fiber->context);
    if (worker->spare_count < RAIN_FIBER_REUSE)
        worker->spare[worker->spare_count++] = fiber->stack;
    else rain_fiber_stack_unmap(&fiber->stack);
    if (fiber->arg_heap) free(fiber->arg);
    (void)pthread_mutex_lock(&g_rain_fiber_mu);
    assert(g_rain_fiber_count > 0u);
    bool was_full = g_rain_fiber_free == NULL &&
                    g_rain_fiber_chunk_count >= RAIN_FIBER_MAX_CHUNKS;
    g_rain_fiber_count -= 1u;
    fiber->next = g_rain_fiber_free;
    g_rain_fiber_free = fiber;
    bool last = atomic_fetch_sub(&scope->pending, 1u) == 1u;
    if (last || was_full) (void)pthread_cond_broadcast(&g_rain_fiber_cv);
    (void)pthread_mutex_unlock(&g_rain_fiber_mu);
    if (last && atomic_load(&g_rain_fiber_join_waiters) > 0u)
        rain_fiber_notify_joins();
}
static void rain_worker_run(Rain_Worker *worker, Rain_Fiber *fiber) {
    worker->current = fiber;
    g_rain_fiber_locals = &fiber->locals;
    rain_fiber_switch(&worker->context, &fiber->context, false);
    worker->current = NULL;
    if (fiber->state == RAIN_FINISHED) rain_worker_done(worker, fiber);
    else if (fiber->state == RAIN_RUNNABLE) rain_queue_push(&worker->local_ready, fiber);
    else if (fiber->state == RAIN_WAIT_FD) {
        if (fiber->deadline >= 0) rain_timer_push(worker, fiber);
    } else if (fiber->state == RAIN_WAIT_TIMER) rain_timer_push(worker, fiber);
    else if (fiber->state == RAIN_WAIT_COWN) {
        fiber->next = worker->cown_waiters; worker->cown_waiters = fiber;
    } else if (fiber->state == RAIN_WAIT_JOIN) {
        fiber->next = worker->join_waiters; worker->join_waiters = fiber;
    }
}
static void rain_worker_prepare(Rain_Worker *worker, Rain_Fiber *fiber) {
    if (worker->spare_count) fiber->stack = worker->spare[--worker->spare_count];
    else if (!rain_fiber_stack_map(&fiber->stack)) {
        fprintf(stderr, "RAIN_FATAL: fiber stack mmap failed (check vm.max_map_count)\n");
        abort();
    }
    rain_fiber_seed(&fiber->context, &fiber->stack, rain_worker_entry);
}
static Rain_Fiber *rain_worker_pop_steal(Rain_Worker *victim) {
    if (atomic_load(&victim->steal_count) == 0u) return NULL;
    (void)pthread_mutex_lock(&victim->ready_mu);
    Rain_Fiber *f = rain_queue_pop(&victim->steal_ready);
    if (f) {
        atomic_fetch_sub(&victim->steal_count, 1u);
        atomic_fetch_sub(&g_rain_stealable, 1u);
    }
    (void)pthread_mutex_unlock(&victim->ready_mu);
    return f;
}
static Rain_Fiber *rain_worker_next_runnable(Rain_Worker *worker) {
    Rain_Fiber *local = rain_queue_pop(&worker->local_ready);
    if (local) return local;
    Rain_Fiber *fresh = rain_worker_pop_steal(worker);
    if (!fresh && atomic_load(&g_rain_stealable) > 0u) {
        unsigned count = atomic_load(&g_rain_worker_count);
        for (unsigned i = 1u; i < count; i++) {
            Rain_Worker *victim = &g_rain_workers[(worker->id + i) % count];
            fresh = rain_worker_pop_steal(victim);
            if (fresh) break;
        }
    }
    if (fresh) {
        if (atomic_load(&g_rain_stealable) > 0u)
            rain_fiber_wake_one_idle(worker->id + 1u);
        rain_worker_prepare(worker, fresh);
        return fresh;
    }
    return NULL;
}
static void *rain_worker_main(void *raw) {
    sigset_t mask;
    (void)sigemptyset(&mask);
    (void)sigaddset(&mask, SIGHUP);
    (void)sigaddset(&mask, SIGINT);
    (void)sigaddset(&mask, SIGTERM);
    (void)pthread_sigmask(SIG_BLOCK, &mask, NULL);
    Rain_Worker *worker = raw;
    g_rain_worker = worker;
    rain_fiber_root(&worker->context);
    uint32_t budget = 0u;
    for (;;) {
        if (atomic_load(&g_rain_workers_stop)) break;
        rain_worker_check_notifications(worker);
        Rain_Fiber *next = rain_worker_next_runnable(worker);
        if (next) {
            rain_worker_run(worker, next);
            if (++budget >= RAIN_FIBER_IO_BUDGET) {
                budget = 0u;
                rain_fiber_events(worker, 0);
                rain_worker_check_notifications(worker);
                if (worker->timer_count > 0u) rain_timer_expire(worker, rain_monotonic_ms());
            }
            continue;
        }
        budget = 0u;
        int ms = -1;
        if (worker->timer_count > 0u) {
            int64_t now = rain_monotonic_ms();
            rain_timer_expire(worker, now);
            if (worker->local_ready.head != NULL) continue;
            ms = rain_timer_next_ms(worker, now);
        }
        atomic_store(&worker->idle, true);
        if (atomic_load(&g_rain_workers_stop) ||
            atomic_load(&g_rain_stealable) > 0u ||
            atomic_load(&worker->cown_dirty) || atomic_load(&worker->join_dirty)) {
            atomic_store(&worker->idle, false);
            continue;
        }
        rain_fiber_events(worker, ms);
        atomic_store(&worker->idle, false);
        rain_worker_check_notifications(worker);
        if (worker->timer_count > 0u) rain_timer_expire(worker, rain_monotonic_ms());
    }
    for (unsigned i = 0; i < worker->spare_count; i++)
        rain_fiber_stack_unmap(&worker->spare[i]);
    return NULL;
}
static void rain_workers_shutdown(void) {
    unsigned count = atomic_load(&g_rain_worker_count);
    (void)pthread_mutex_lock(&g_rain_fiber_mu);
    assert(g_rain_fiber_count == 0u);
    atomic_store(&g_rain_workers_stop, true);
    (void)pthread_mutex_unlock(&g_rain_fiber_mu);
    for (unsigned i = 0; i < count; i++) rain_worker_wake(&g_rain_workers[i]);
    for (unsigned i = 0; i < count; i++)
        if (pthread_join(g_rain_workers[i].thread, NULL) != 0) abort();
    for (unsigned i = 0; i < count; i++) {
        Rain_Worker *w = &g_rain_workers[i];
        (void)close(w->reactor);
#ifdef __linux__
        (void)close(w->wake_fd);
#else
        (void)close(w->wake[0]);
        (void)close(w->wake[1]);
#endif
        (void)pthread_mutex_destroy(&w->ready_mu);
        free(w->fd_table);
        free(w->timers);
    }
    g_rain_fiber_hooks.forget_fd = NULL;
    rain_fd_gen_free_all();
    Rain_FiberChunk *chunk = g_rain_fiber_chunks;
    while (chunk) {
        Rain_FiberChunk *nxt = chunk->next;
        free(chunk);
        chunk = nxt;
    }
    g_rain_fiber_chunks = NULL;
    g_rain_fiber_free = NULL;
    g_rain_fiber_chunk_count = 0u;
    free(g_rain_workers);
    g_rain_workers = NULL;
}
static void rain_worker_open(Rain_Worker *worker, unsigned id) {
    worker->id = id;
    if (pthread_mutex_init(&worker->ready_mu, NULL) != 0) abort();
#ifdef __linux__
    worker->reactor = epoll_create1(EPOLL_CLOEXEC);
    worker->wake_fd = eventfd(0u, EFD_NONBLOCK | EFD_CLOEXEC);
    if (worker->reactor < 0 || worker->wake_fd < 0) abort();
    if (rain_fiber_watch_wake(worker, worker->wake_fd) != 0) abort();
#elif defined(__APPLE__)
    worker->reactor = kqueue();
    if (worker->reactor >= 0 && fcntl(worker->reactor, F_SETFD, FD_CLOEXEC) != 0) abort();
    if (worker->reactor < 0 || pipe(worker->wake) != 0) abort();
    for (unsigned end = 0; end < 2; end++) {
        int fd = worker->wake[end];
        if (fcntl(fd, F_SETFL, O_NONBLOCK) != 0 || fcntl(fd, F_SETFD, FD_CLOEXEC) != 0)
            abort();
    }
    if (rain_fiber_watch_wake(worker, worker->wake[0]) != 0) abort();
#else
    worker->reactor = -1;
    abort();
#endif
}
static void rain_workers_presize_fdtable(int src_fd) {
#ifdef __linux__
    struct rlimit rl;
    if (getrlimit(RLIMIT_NOFILE, &rl) != 0) return;
    rlim_t target = 1024;
    if (rl.rlim_cur != RLIM_INFINITY && rl.rlim_cur <= target) {
        if (rl.rlim_cur <= 64) return;
        target = rl.rlim_cur - 1;
    }
    int dupfd = fcntl(src_fd, F_DUPFD_CLOEXEC, (int)target);
    if (dupfd >= 0) (void)close(dupfd);
#else
    (void)src_fd;
#endif
}
static inline int rain_fiber_wait_fd(int fd, bool write, int64_t ms);
static inline void rain_fiber_sleep_ms(int64_t ms);
static inline void rain_fiber_wait_versions(Rain_CownHeader **heads,
                                            const uint64_t *versions,
                                            uint32_t count);
static void rain_workers_init(void) {
    g_rain_fiber_hooks.notify_cowns = rain_fiber_notify_cowns;
    g_rain_fiber_hooks.wait_versions = rain_fiber_wait_versions;
    g_rain_fiber_hooks.wait_fd = rain_fiber_wait_fd;
    g_rain_fiber_hooks.sleep_ms = rain_fiber_sleep_ms;
    g_rain_fiber_hooks.forget_fd = rain_fiber_fd_forget;
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    unsigned count = cpus < 1 ? 1u :
                     cpus > RAIN_FIBER_MAX_WORKERS ? RAIN_FIBER_MAX_WORKERS :
                     (unsigned)cpus;
    g_rain_workers = calloc(count, sizeof(*g_rain_workers));
    if (!g_rain_workers) abort();
    for (unsigned i = 0; i < count; i++) rain_worker_open(&g_rain_workers[i], i);
    rain_workers_presize_fdtable(g_rain_workers[0].reactor);
    atomic_store(&g_rain_worker_count, count);
    for (unsigned i = 0; i < count; i++)
        if (pthread_create(&g_rain_workers[i].thread, NULL, rain_worker_main,
                           &g_rain_workers[i]) != 0) abort();
    if (atexit(rain_workers_shutdown) != 0) abort();
}
static Rain_Fiber *rain_fiber_alloc_locked(void) {
    if (!g_rain_fiber_free) {
        if (g_rain_fiber_chunk_count >= RAIN_FIBER_MAX_CHUNKS) return NULL;
        Rain_FiberChunk *chunk = calloc(1, sizeof(*chunk));
        if (!chunk) abort();
        for (unsigned i = 0; i + 1u < RAIN_FIBER_CHUNK_CAP; i++)
            chunk->items[i].next = &chunk->items[i + 1u];
        chunk->next = g_rain_fiber_chunks;
        g_rain_fiber_chunks = chunk;
        g_rain_fiber_chunk_count += 1u;
        g_rain_fiber_free = &chunk->items[0];
    }
    Rain_Fiber *fiber = g_rain_fiber_free;
    g_rain_fiber_free = fiber->next;
    g_rain_fiber_count += 1u;
    return fiber;
}
static inline void rain_fiber_submit(Rain_Scope *scope, void *(*entry)(void *),
                                     const void *arg, size_t size) {
    if (pthread_once(&g_rain_workers_once, rain_workers_init) != 0) abort();
    (void)pthread_mutex_lock(&g_rain_fiber_mu);
    Rain_Fiber *fiber = rain_fiber_alloc_locked();
    while (!fiber) {
        if (rain_fiber_active()) abort();
        (void)pthread_cond_wait(&g_rain_fiber_cv, &g_rain_fiber_mu);
        fiber = rain_fiber_alloc_locked();
    }
    atomic_fetch_add(&scope->pending, 1u);
    (void)pthread_mutex_unlock(&g_rain_fiber_mu);
    memset(fiber, 0, sizeof(*fiber));
    fiber->scope = scope;
    fiber->entry = entry;
    if (size <= RAIN_FIBER_ARG_INLINE) {
        memcpy(fiber->arg_buf, arg, size);
        fiber->arg = fiber->arg_buf;
    } else {
        fiber->arg = rain_fiber_copy_arg(arg, size);
        fiber->arg_heap = true;
    }
    fiber->timer_idx = UINT32_MAX;
    fiber->deadline = -1;
    fiber->state = RAIN_RUNNABLE;
    unsigned count = atomic_load(&g_rain_worker_count);
    unsigned target = g_rain_worker ? g_rain_worker->id :
                      (atomic_fetch_add(&g_rain_submit_rr, 1u) % count);
    Rain_Worker *w = &g_rain_workers[target];
    (void)pthread_mutex_lock(&w->ready_mu);
    rain_queue_push(&w->steal_ready, fiber);
    atomic_fetch_add(&w->steal_count, 1u);
    atomic_fetch_add(&g_rain_stealable, 1u);
    (void)pthread_mutex_unlock(&w->ready_mu);
    rain_fiber_wake_one_idle(target);
}
static inline void rain_fiber_join(Rain_Scope *scope) {
    if (atomic_load(&scope->pending) == 0u) return;
    if (rain_fiber_active()) {
        Rain_Worker *w = g_rain_worker;
        atomic_fetch_add(&w->join_wait_count, 1u);
        atomic_fetch_add(&g_rain_fiber_join_waiters, 1u);
        if (atomic_load(&scope->pending) == 0u) {
            atomic_fetch_sub(&g_rain_fiber_join_waiters, 1u);
            atomic_fetch_sub(&w->join_wait_count, 1u);
            return;
        }
        Rain_Fiber *fiber = w->current;
        fiber->joining = scope;
        fiber->deadline = -1;
        fiber->state = RAIN_WAIT_JOIN;
        rain_worker_suspend(false);
        return;
    }
    (void)pthread_mutex_lock(&g_rain_fiber_mu);
    while (atomic_load(&scope->pending) != 0u)
        (void)pthread_cond_wait(&g_rain_fiber_cv, &g_rain_fiber_mu);
    (void)pthread_mutex_unlock(&g_rain_fiber_mu);
}
static inline int rain_fiber_wait_fd(int fd, bool write, int64_t ms) {
    Rain_Worker *worker = g_rain_worker;
    Rain_Fiber *fiber = worker->current;
    fiber->fd = fd;
    fiber->write = write;
    fiber->result = 0;
    fiber->deadline = ms > 0 ? rain_time_add(rain_monotonic_ms(), ms) : -1;
    if (rain_fiber_fd_add(worker, fiber) != 0) {
        fiber->deadline = -1;
        return -1;
    }
    fiber->state = RAIN_WAIT_FD;
    rain_worker_suspend(false);
    return fiber->result;
}
static inline void rain_fiber_sleep_ms(int64_t ms) {
    Rain_Fiber *fiber = g_rain_worker->current;
    if (ms <= 0) {
        fiber->state = RAIN_RUNNABLE;
        rain_worker_suspend(false);
        return;
    }
    fiber->deadline = rain_time_add(rain_monotonic_ms(), ms);
    fiber->state = RAIN_WAIT_TIMER;
    rain_worker_suspend(false);
}
static inline void rain_fiber_wait_versions(Rain_CownHeader **heads,
                                            const uint64_t *versions, uint32_t count) {
    Rain_Worker *w = g_rain_worker;
    atomic_fetch_add(&w->cown_wait_count, 1u);
    atomic_fetch_add(&g_rain_fiber_cown_waiters, 1u);
    atomic_fetch_add(&g_rain_cown_waiters_total, 1u);
    if (rain_fiber_versions_changed(heads, versions, count)) {
        atomic_fetch_sub(&g_rain_cown_waiters_total, 1u);
        atomic_fetch_sub(&g_rain_fiber_cown_waiters, 1u);
        atomic_fetch_sub(&w->cown_wait_count, 1u);
        return;
    }
    Rain_Fiber *fiber = w->current;
    fiber->heads = heads;
    fiber->versions = versions;
    fiber->head_count = count;
    fiber->deadline = -1;
    fiber->state = RAIN_WAIT_COWN;
    rain_worker_suspend(false);
}
#endif
uint64_t rain_sim_step_rng(uint64_t *st) {
    uint64_t z = (*st += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
#ifndef RAIN_SIM_MODE
struct Rain_ScopeTask {
    Rain_ScopeTask *next; pthread_t thread; void *(*entry)(void *); void *arg;
};
static inline Rain_ScopeTask *rain_scope_add(Rain_Scope *group,
        void *(*fn)(void *), const void *arg, size_t size) {
    Rain_ScopeTask *task = malloc(sizeof(*task));
    if (!task) abort();
    *task = (Rain_ScopeTask){ .next = group->tasks, .entry = fn,
                             .arg = rain_fiber_copy_arg(arg, size) };
    group->tasks = task; return task;
}
static inline void rain_scope_collect(Rain_Scope *group) {
    while (group->tasks) {
        Rain_ScopeTask *task = group->tasks; group->tasks = task->next;
        if (pthread_join(task->thread, NULL) != 0) abort();
        free(task->arg); free(task);
    }
}
#endif
#ifndef RAIN_SIM_MODE
static void *rain_scope_entry(void *raw) {
    Rain_ScopeTask *task = raw; return task->entry(task->arg);
}
void rain_spawn_launch(Rain_Scope *group, void *(*fn)(void *),
                                     const void *arg, size_t size) {
    if (group->fibers) { rain_fiber_submit(group, fn, arg, size); return; }
    Rain_ScopeTask *task = rain_scope_add(group, fn, arg, size);
    if (pthread_create(&task->thread, NULL, rain_scope_entry, task) != 0) abort();
}
void rain_scope_join(void *raw) {
    Rain_Scope *group = raw;
    if (group->fibers) rain_fiber_join(group); else rain_scope_collect(group);
}
#endif
