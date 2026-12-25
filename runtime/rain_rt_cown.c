#include "rain_rt_internal.h"
#if defined(RAIN_COWN_USE_FUTEX)
#include <linux/futex.h>
#endif

pthread_mutex_t g_rain_wait_mu = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_rain_wait_cv = PTHREAD_COND_INITIALIZER;
_Atomic uint32_t g_rain_waiters = 0u;
_Atomic uint64_t g_rain_cown_seq = 1ull;
_Alignas(64) _Atomic uint32_t g_rain_cown_waiters_total = 0u;
static inline void rain_cpu_pause(void) {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#endif
}
#if defined(RAIN_COWN_USE_FUTEX)
static long rain_cown_futex_wait(_Atomic uint32_t *m, uint32_t val) {
    return syscall(SYS_futex, (uint32_t *)m, FUTEX_WAIT_PRIVATE, val, NULL, NULL, 0);
}
void rain_cown_wake_one(_Atomic uint32_t *m) {
    uint32_t s = atomic_load_explicit(m, memory_order_relaxed);
    for (;;) {
        if (s < 4u || (s & 3u) != 0u) return;
        uint32_t marked = s | 2u;
        if (atomic_compare_exchange_weak_explicit(
                m, &s, marked, memory_order_relaxed, memory_order_relaxed)) {
            long rc = syscall(SYS_futex, (uint32_t *)m, FUTEX_WAKE_PRIVATE, 1, NULL, NULL, 0);
            if (rc > 0) return;
            uint32_t prev = atomic_fetch_and_explicit(m, ~2u, memory_order_relaxed);
            if (prev == marked) return;
            s = prev & ~2u;
        }
    }
}
void rain_cown_lock_one(Rain_CownHeader *h) {
    bool awoke = false;
    for (;;) {
        uint32_t s = atomic_load_explicit(&h->mu, memory_order_relaxed);
        for (uint32_t spin = 0u; spin < 40u && (s & 1u) != 0u; spin++) {
            rain_cpu_pause();
            s = atomic_load_explicit(&h->mu, memory_order_relaxed);
        }
        if ((s & 1u) == 0u) {
            uint32_t next = (awoke ? (s & ~2u) : s) | 1u;
            if (atomic_compare_exchange_weak_explicit(
                    &h->mu, &s, next, memory_order_acquire, memory_order_relaxed)) {
                return;
            }
            continue;
        }
        uint32_t next = (awoke ? (s & ~2u) : s) + 4u;
        if (!atomic_compare_exchange_weak_explicit(
                &h->mu, &s, next, memory_order_relaxed, memory_order_relaxed)) {
            continue;
        }
        awoke = false;
        long rc = rain_cown_futex_wait(&h->mu, next);
        (void)atomic_fetch_sub_explicit(&h->mu, 4u, memory_order_relaxed);
        if (rc == 0) awoke = true;
    }
}
#elif defined(RAIN_COWN_USE_UNFAIR)
void rain_cown_lock_one(Rain_CownHeader *h) {
    os_unfair_lock_lock(&h->mu);
}
#else
void rain_cown_lock_one(Rain_CownHeader *h) {
    for (uint32_t s = 0u; s < 16u; s++) {
        if (pthread_mutex_trylock(&h->mu) == 0) return;
        uint32_t spins = 1u << (s < 4u ? s : 4u);
        for (uint32_t p = 0u; p < spins; p++) rain_cpu_pause();
    }
    (void)pthread_mutex_lock(&h->mu);
}
#endif
uint32_t rain_cown_acquire_all(Rain_CownHeader **ptrs, uint32_t count) {
    rain_sim_sched_yield();
    for (uint32_t i = 1u; i < count; i++) {
        Rain_CownHeader *key = ptrs[i]; uint32_t j = i;
        while (j > 0u && (ptrs[j - 1u]->cid > key->cid ||
               (ptrs[j - 1u]->cid == key->cid && (uintptr_t)ptrs[j - 1u] > (uintptr_t)key))) {
            ptrs[j] = ptrs[j - 1u]; j -= 1u;
        }
        ptrs[j] = key;
    }
    uint32_t uniq = 0u;
    for (uint32_t i = 0u; i < count; i++) {
        if (uniq == 0u || ptrs[i] != ptrs[uniq - 1u]) ptrs[uniq++] = ptrs[i];
    }
    for (uint32_t i = 0u; i < uniq; i++) rain_cown_lock_one(ptrs[i]);
    return uniq;
}
void rain_cown_release_all(Rain_CownHeader **ptrs, uint32_t uniq) {
    for (uint32_t i = uniq; i > 0u; i--) rain_cown_unlock_one(&ptrs[i - 1u]->mu);
    rain_sim_sched_yield();
}
void rain_cu_when(void *p) {
    Rain_WhenLockCtx *w = (Rain_WhenLockCtx *)p;
    rain_cown_release_all(w->ptrs, w->uniq);
}
void rain_cu_when_one(void *p) {
    Rain_CownHeader *h = (Rain_CownHeader *)p;
    rain_cown_unlock_one(&h->mu);
    rain_sim_sched_yield();
}
#ifdef RAIN_SIM_MODE
void rain_cown_acquire_one(Rain_CownHeader *h) {
    rain_sim_sched_yield();
    rain_cown_lock_one(h);
}
void rain_cown_unlock_one_hdr(Rain_CownHeader *h) {
    rain_cown_unlock_one(&h->mu);
    rain_sim_sched_yield();
}
void rain_cown_release_one(Rain_CownHeader *h, bool is_mut) {
    if (is_mut) atomic_fetch_add(&h->version, 1ull);
    rain_cown_unlock_one(&h->mu);
    rain_sim_sched_yield();
    if (is_mut) rain_cown_broadcast_if_waiters();
}
#endif
bool rain_cown_bump_versions(Rain_CownHeader **ptrs, const bool *is_mut, uint32_t count) {
    bool any = false;
    for (uint32_t i = 0u; i < count; i++) {
        if (is_mut[i]) {
            uint64_t v = atomic_load_explicit(&ptrs[i]->version, memory_order_relaxed);
            atomic_store_explicit(&ptrs[i]->version, v + 1ull, memory_order_release);
            any = true;
        }
    }
    return any;
}
void rain_cown_broadcast_if_waiters(void) {
#ifdef RAIN_SIM_MODE
    rain_sim_cown_wake();
#else
    atomic_thread_fence(memory_order_seq_cst);
    if (g_rain_fiber_hooks.notify_cowns != NULL) {
        g_rain_fiber_hooks.notify_cowns();
    }
    if (atomic_load(&g_rain_waiters) > 0u) {
        (void)pthread_mutex_lock(&g_rain_wait_mu);
        (void)pthread_cond_broadcast(&g_rain_wait_cv);
        (void)pthread_mutex_unlock(&g_rain_wait_mu);
    }
#endif
}
void rain_cown_wait_versions(Rain_CownHeader **ptrs, const uint64_t *snaps, uint32_t count) {
#ifdef RAIN_SIM_MODE
    rain_sim_cown_wait(ptrs, snaps, count);
#else
    if (rain_fiber_active() && g_rain_fiber_hooks.wait_versions != NULL) {
        g_rain_fiber_hooks.wait_versions(ptrs, snaps, count);
        return;
    }
    (void)pthread_mutex_lock(&g_rain_wait_mu);
    atomic_fetch_add(&g_rain_waiters, 1u);
    atomic_fetch_add(&g_rain_cown_waiters_total, 1u);
    bool changed = false;
    for (uint32_t i = 0u; i < count; i++) {
        if (atomic_load(&ptrs[i]->version) != snaps[i]) { changed = true; break; }
    }
    if (!changed) (void)pthread_cond_wait(&g_rain_wait_cv, &g_rain_wait_mu);
    atomic_fetch_sub(&g_rain_cown_waiters_total, 1u);
    atomic_fetch_sub(&g_rain_waiters, 1u);
    (void)pthread_mutex_unlock(&g_rain_wait_mu);
#endif
}
