#include "rain_rt_internal.h"

pthread_mutex_t g_rain_wait_mu = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_rain_wait_cv = PTHREAD_COND_INITIALIZER;
_Atomic uint32_t g_rain_waiters = 0u;
_Atomic uint32_t g_rain_cown_waiters_total = 0u;
_Atomic uint64_t g_rain_cown_seq = 1ull;
static inline void rain_cpu_pause(void) {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ volatile("yield" ::: "memory");
#endif
}
void rain_cown_lock_one(Rain_CownHeader *h) {
    for (uint32_t s = 0u; s < 16u; s++) {
        if (pthread_mutex_trylock(&h->mu) == 0) return;
        uint32_t spins = 1u << (s < 4u ? s : 4u);
        for (uint32_t p = 0u; p < spins; p++) rain_cpu_pause();
    }
    (void)pthread_mutex_lock(&h->mu);
}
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
    for (uint32_t i = uniq; i > 0u; i--)
        (void)pthread_mutex_unlock(&ptrs[i - 1u]->mu);
    rain_sim_sched_yield();
}
void rain_cu_when(void *p) {
    Rain_WhenLockCtx *w = (Rain_WhenLockCtx *)p;
    rain_cown_release_all(w->ptrs, w->uniq);
}
void rain_cu_when_one(void *p) {
    Rain_CownHeader *h = (Rain_CownHeader *)p;
    (void)pthread_mutex_unlock(&h->mu);
    rain_sim_sched_yield();
}
#ifdef RAIN_SIM_MODE
void rain_cown_acquire_one(Rain_CownHeader *h) {
    rain_sim_sched_yield();
    rain_cown_lock_one(h);
}
void rain_cown_unlock_one_hdr(Rain_CownHeader *h) {
    (void)pthread_mutex_unlock(&h->mu);
    rain_sim_sched_yield();
}
void rain_cown_release_one(Rain_CownHeader *h, bool is_mut) {
    if (is_mut) atomic_fetch_add(&h->version, 1ull);
    (void)pthread_mutex_unlock(&h->mu);
    rain_sim_sched_yield();
    if (is_mut) rain_cown_broadcast_if_waiters();
}
#endif
bool rain_cown_bump_versions(Rain_CownHeader **ptrs, const bool *is_mut, uint32_t count) {
    bool any = false;
    for (uint32_t i = 0u; i < count; i++) {
        if (is_mut[i]) { atomic_fetch_add(&ptrs[i]->version, 1ull); any = true; }
    }
    return any;
}
void rain_cown_broadcast_if_waiters(void) {
#ifdef RAIN_SIM_MODE
    rain_sim_cown_wake();
#else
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
