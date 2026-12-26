#include "rain_rt_internal.h"

#ifdef RAIN_SIM_MODE
pthread_mutex_t g_rain_sim_mu = PTHREAD_MUTEX_INITIALIZER;
bool g_rain_sim_inited = false;
bool g_rain_sim_deadlock = false;
bool g_rain_sim_overflow = false;
uint64_t g_rain_sim_seed = 1ull;
uint64_t g_rain_sim_ent_st = 0ull;
uint64_t g_rain_sim_fault_rng = 0x9e3779b97f4a7c15ull;
uint64_t g_rain_sim_sched_rng = 0xbf58476d1ce4e5b9ull;
uint32_t g_rain_sim_kinds = 0u;
_Atomic uint32_t g_rain_sim_fired_kinds = 0u;
uint32_t g_rain_sim_rate = 20u;
bool g_rain_sim_use_mask = false;
uint32_t g_rain_sim_ev_max = RAIN_SIM_EV_MAX;
uint32_t g_rain_sim_mask_words = RAIN_SIM_EV_MAX / 64u;
uint32_t g_rain_sim_file_max = RAIN_SIM_FILE_MAX;
uint64_t *g_rain_sim_mask = NULL;
uint32_t g_rain_sim_events = 0u;
uint64_t *g_rain_sim_fired_mask = NULL;
uint32_t g_rain_sim_fired_cnt = 0u;
int64_t g_rain_sim_clock = 1000LL;
const char **g_rain_sim_ev_kind = NULL;
const char **g_rain_sim_ev_op = NULL;
static bool g_rain_sim_dumped = false;
static uint32_t rain_sim_parse_limit(const char *env_name, uint32_t def_val,
                                     uint32_t lo, uint32_t hi) {
    const char *raw = getenv(env_name);
    if (!raw || !raw[0]) return def_val;
    char *end = NULL;
    unsigned long long v = strtoull(raw, &end, 0);
    if (!end || *end != '\0' || v < (unsigned long long)lo || v > (unsigned long long)hi) {
        fprintf(stderr, "RAIN_SIM_CONFIG_ERROR: %s=%s outside [%u, %u]\n",
                env_name, raw, (unsigned)lo, (unsigned)hi);
        fflush(stderr);
        _Exit(98);
    }
    return (uint32_t)v;
}
static void rain_sim_parse_mask(const char *m) {
    memset(g_rain_sim_mask, 0, (size_t)g_rain_sim_mask_words * sizeof(uint64_t));
    if (!m) return;
    if (m[0] == '0' && (m[1] == 'x' || m[1] == 'X')) m += 2;
    size_t len = strlen(m);
    size_t max_hex = (size_t)g_rain_sim_mask_words * 16u;
    for (size_t i = 0u; i < len && i < max_hex; i++) {
        char c = m[len - 1u - i]; uint64_t v = 0ull;
        if (c >= '0' && c <= '9') v = (uint64_t)(c - '0');
        else if (c >= 'a' && c <= 'f') v = (uint64_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v = (uint64_t)(c - 'A' + 10);
        else continue;
        g_rain_sim_mask[i / 16u] |= (v << ((i % 16u) * 4u));
    }
}
static void rain_sim_fprint_mask(FILE *fp, const uint64_t *w, uint32_t words) {
    if (!w || words == 0u) { fprintf(fp, "0x0"); return; }
    int hi = (int)words - 1;
    while (hi > 0 && w[hi] == 0ull) hi--;
    fprintf(fp, "0x%llx", (unsigned long long)w[hi]);
    for (int k = hi - 1; k >= 0; k--)
        fprintf(fp, "%016llx", (unsigned long long)w[k]);
}
static void rain_sim_file_reset(Rain_SimFile *f);
static void rain_sim_cleanup_allocs(void) {
    for (uint32_t i = 0u; i < 32u; i++) {
        rain_sim_file_reset(&g_rain_sim_files[i]);
    }
    free(g_rain_sim_mask); g_rain_sim_mask = NULL;
    free(g_rain_sim_fired_mask); g_rain_sim_fired_mask = NULL;
    free(g_rain_sim_ev_kind); g_rain_sim_ev_kind = NULL;
    free(g_rain_sim_ev_op); g_rain_sim_ev_op = NULL;
}
static void rain_sim_dump_trace(void) {
    if (g_rain_sim_dumped) return;
    g_rain_sim_dumped = true;
    fprintf(stderr,
        "RAIN_SIM_TRACE:{\"events\":%u,\"faults\":%u,\"deadlock\":%s,\"overflow\":%s,\"mask\":\"",
        g_rain_sim_events, g_rain_sim_fired_cnt,
        g_rain_sim_deadlock ? "true" : "false",
        g_rain_sim_overflow ? "true" : "false");
    rain_sim_fprint_mask(stderr, g_rain_sim_fired_mask, g_rain_sim_mask_words);
    fprintf(stderr, "\",\"fired\":[");
    bool first = true;
    for (uint32_t i = 0u; i < g_rain_sim_ev_max && i < g_rain_sim_events; i++) {
        if (g_rain_sim_fired_mask &&
            ((g_rain_sim_fired_mask[i / 64u] >> (i % 64u)) & 1ull) != 0ull) {
            fprintf(stderr, "%s{\"event\":%u,\"kind\":\"%s\",\"op\":\"%s\"}", first ? "" : ",",
                i, g_rain_sim_ev_kind[i], g_rain_sim_ev_op[i]);
            first = false;
        }
    }
    fprintf(stderr, "]}\n");
    rain_sim_cleanup_allocs();
}
void rain_sim_init_locked(void) {
    if (g_rain_sim_inited) return;
    g_rain_sim_inited = true;
    uint32_t ev_req = rain_sim_parse_limit("RAIN_SIM_MAX_EVENTS", RAIN_SIM_EV_MAX,
                                           RAIN_SIM_EV_MIN, RAIN_SIM_EV_HARD_MAX);
    g_rain_sim_ev_max = (ev_req + 63u) & ~63u;
    g_rain_sim_mask_words = g_rain_sim_ev_max / 64u;
    g_rain_sim_file_max = rain_sim_parse_limit("RAIN_SIM_MAX_FILE_BYTES", RAIN_SIM_FILE_MAX,
                                               RAIN_SIM_FILE_MIN, RAIN_SIM_FILE_HARD_MAX);
    g_rain_sim_mask = (uint64_t *)calloc(g_rain_sim_mask_words, sizeof(uint64_t));
    g_rain_sim_fired_mask = (uint64_t *)calloc(g_rain_sim_mask_words, sizeof(uint64_t));
    g_rain_sim_ev_kind = (const char **)calloc(g_rain_sim_ev_max, sizeof(const char *));
    g_rain_sim_ev_op = (const char **)calloc(g_rain_sim_ev_max, sizeof(const char *));
    if (!g_rain_sim_mask || !g_rain_sim_fired_mask || !g_rain_sim_ev_kind || !g_rain_sim_ev_op) {
        abort();
    }
    const char *s = getenv("RAIN_SIM_SEED");
    uint64_t seed = (s && s[0]) ? (uint64_t)strtoull(s, NULL, 0) : 1ull;
    g_rain_sim_seed = seed;
    g_rain_sim_ent_st = seed ^ 0x5241494e563036ull;
    g_rain_sim_fault_rng = seed ^ 0x9e3779b97f4a7c15ull;
    g_rain_sim_sched_rng = seed ^ 0xbf58476d1ce4e5b9ull;
    const char *f = getenv("RAIN_SIM_FAULTS");
    if (f) {
        if (strstr(f, "net")) g_rain_sim_kinds |= RAIN_SIM_NET;
        if (strstr(f, "files")) g_rain_sim_kinds |= RAIN_SIM_FILES;
        if (strstr(f, "clock")) g_rain_sim_kinds |= RAIN_SIM_CLOCK;
        if (strstr(f, "oom")) g_rain_sim_kinds |= RAIN_SIM_OOM;
        if (strstr(f, "sched")) g_rain_sim_kinds |= RAIN_SIM_SCHED;
        if (strstr(f, "crash")) g_rain_sim_kinds |= RAIN_SIM_CRASH;
    }
    const char *r = getenv("RAIN_SIM_RATE");
    if (r && r[0]) g_rain_sim_rate = (uint32_t)strtoul(r, NULL, 10);
    const char *m = getenv("RAIN_SIM_FAULT_MASK");
    if (m && m[0]) { g_rain_sim_use_mask = true; rain_sim_parse_mask(m); }
    g_rain_sim_clock = 1000LL + (int64_t)(seed % 10000ull);
    (void)atexit(rain_sim_dump_trace);
}
static inline uint64_t rain_sim_hash_ev(uint64_t seed, uint32_t ev) {
    uint64_t z = seed ^ ((uint64_t)(ev + 1u) * 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31);
}
static inline bool rain_sim_fault_locked(uint32_t kind, const char *kn, const char *op) {
    rain_sim_init_locked();
    if ((g_rain_sim_kinds & kind) == 0u && (g_rain_sim_kinds != 0u ||
        !g_rain_sim_use_mask)) return false;
    uint32_t ev = g_rain_sim_events++;
    if (ev >= g_rain_sim_ev_max) {
        g_rain_sim_overflow = true;
        fprintf(stderr, "RAIN_SIM_OVERFLOW: event count exceeded RAIN_SIM_EV_MAX (%u)\n",
                (unsigned)g_rain_sim_ev_max);
        rain_sim_dump_trace();
        fflush(stderr);
        _Exit(98);
    }
    g_rain_sim_ev_kind[ev] = kn; g_rain_sim_ev_op[ev] = op;
    bool fire = g_rain_sim_use_mask
        ? (((g_rain_sim_mask[ev / 64u] >> (ev % 64u)) & 1ull) != 0ull)
        : ((rain_sim_step_rng(&g_rain_sim_fault_rng) % 100ull) < (uint64_t)g_rain_sim_rate);
    if (fire) {
        atomic_fetch_or(&g_rain_sim_fired_kinds, kind);
        g_rain_sim_fired_cnt += 1u;
        g_rain_sim_fired_mask[ev / 64u] |= (1ull << (ev % 64u));
    }
    return fire;
}
bool rain_sim_fault(uint32_t kind, const char *kn, const char *op) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    bool f = rain_sim_fault_locked(kind, kn, op);
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return f;
}
int64_t rain_sim_clock_now(void) {
    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();
    int64_t step = 1LL + (int64_t)(rain_sim_step_rng(&g_rain_sim_sched_rng) % 25ull);
    g_rain_sim_clock = rain_time_add(g_rain_sim_clock, step);
    if (rain_sim_fault_locked(RAIN_SIM_CLOCK, "clock", "clock_jump"))
        g_rain_sim_clock = rain_time_add(g_rain_sim_clock, 5000);
    int64_t t = g_rain_sim_clock;
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return t;
}













Rain_SimTask g_sim_tasks[RAIN_SIM_TASK_MAX];
uint32_t g_sim_high = 1u, g_sim_active_tasks;
int g_sim_finished = -1;
_Thread_local int g_sim_my_task = -1;
Rain_FiberStack g_sim_spare[RAIN_SIM_STACK_REUSE];
uint32_t g_sim_spare_count;
static void rain_sim_net_deliver_locked(void);
static int64_t rain_sim_net_next_ts_locked(void);
static _Noreturn void rain_sim_task_entry(void);
static void rain_sim_reap_stacks(void) {
    while (g_sim_spare_count) rain_fiber_stack_unmap(&g_sim_spare[--g_sim_spare_count]);
}
static inline int rain_sim_ensure_main_locked(void) {
    rain_sim_init_locked();
    if (g_sim_my_task >= 0) return g_sim_my_task;
    if (g_sim_tasks[0].state != SIM_TS_UNUSED) abort();
    rain_fiber_root(&g_sim_tasks[0].context);
    if (atexit(rain_sim_reap_stacks) != 0) abort();
    g_sim_tasks[0].state = SIM_TS_RUNNING; g_sim_tasks[0].parent_id = -1;
    g_sim_active_tasks = 1u; g_sim_my_task = 0;
    return 0;
}
static void rain_sim_reap_locked(void) {
    if (g_sim_finished < 0) return;
    Rain_SimTask *done = &g_sim_tasks[g_sim_finished];
    rain_fiber_context_destroy(&done->context);
    if (g_sim_spare_count < RAIN_SIM_STACK_REUSE)
        g_sim_spare[g_sim_spare_count++] = done->stack;
    else rain_fiber_stack_unmap(&done->stack);
    memset(done, 0, sizeof(*done)); g_sim_finished = -1;
    while (g_sim_high > 1 && g_sim_tasks[g_sim_high - 1u].state == SIM_TS_UNUSED)
        g_sim_high--;
}
static void rain_sim_switch_locked(int prev, int next) {
    Rain_SimTask *target = &g_sim_tasks[next];
    if (next > 0 && !target->stack.mapping) {
        if (g_sim_spare_count) target->stack = g_sim_spare[--g_sim_spare_count];
        else if (!rain_fiber_stack_map(&target->stack)) abort();
        rain_fiber_seed(&target->context, &target->stack, rain_sim_task_entry);
    }
    Rain_SimTask *caller = &g_sim_tasks[prev];
    bool finishing = caller->state == SIM_TS_DONE;
    if (finishing) g_sim_finished = prev;
    g_sim_my_task = next;
    g_rain_fiber_locals = next == 0 ? NULL : &target->locals;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    rain_fiber_switch(&caller->context, &target->context, finishing);
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    rain_sim_reap_locked();
}
static int rain_sim_pick_ready(uint32_t count) {
    uint32_t pick = (g_rain_sim_kinds & RAIN_SIM_SCHED)
        ? (uint32_t)(rain_sim_step_rng(&g_rain_sim_sched_rng) % count) : 0u;
    for (uint32_t i = 0u; i < g_sim_high; i++) {
        if (g_sim_tasks[i].state == SIM_TS_READY && pick-- == 0u) return (int)i;
    }
    abort();
}
static void rain_sim_dispatch_locked(int caller) {
    for (;;) {
        rain_sim_net_deliver_locked();
        uint32_t ready = 0u; bool waiting = false;
        for (uint32_t i = 0u; i < g_sim_high; i++) {
            int state = g_sim_tasks[i].state;
            if (state == SIM_TS_READY) ready++;
            else if (state >= SIM_TS_WAIT_COWN && state != SIM_TS_DONE) waiting = true;
        }
        if (ready) {
            int next = rain_sim_pick_ready(ready);
            g_rain_sim_clock += g_rain_sim_clock < INT64_MAX;
            g_sim_tasks[next].state = SIM_TS_RUNNING;
            if (next != caller) rain_sim_switch_locked(caller, next);
            return;
        }
        int64_t nt = rain_sim_net_next_ts_locked();
        if (nt >= 0) {
            if (nt > g_rain_sim_clock) g_rain_sim_clock = nt;
            continue;
        }
        if (!waiting) return;
        g_rain_sim_deadlock = true;
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        rain_sim_dump_trace();
        (void)fflush(stdout); (void)fflush(stderr); _exit(99);
    }
}
static _Noreturn void rain_sim_task_entry(void) {
    int id = g_sim_my_task; Rain_SimTask *task = &g_sim_tasks[id];
    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_reap_locked();
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    (void)task->entry(task->arg);
    g_rain_fiber_locals = NULL;
    rain_fiber_drop_locals(&task->locals); free(task->arg);
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int par = task->parent_id;
    task->state = SIM_TS_DONE; g_sim_active_tasks--;
    if (--task->group->pending == 0u && g_sim_tasks[par].joining == task->group)
        g_sim_tasks[par].state = SIM_TS_READY;
    rain_sim_dispatch_locked(id); abort();
}
void rain_spawn_launch(Rain_Scope *group, void *(*fn)(void *),
                                     const void *arg, size_t size) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int par = rain_sim_ensure_main_locked();
    uint32_t slot = 1u;
    while (slot < g_sim_high && g_sim_tasks[slot].state != SIM_TS_UNUSED) slot++;
    if (slot == RAIN_SIM_TASK_MAX) abort();
    if (slot == g_sim_high) g_sim_high++;
    Rain_SimTask *task = &g_sim_tasks[slot];
    task->state = SIM_TS_READY; task->parent_id = par;
    task->bound_port = g_sim_tasks[par].bound_port;
    task->group = group; task->entry = fn; task->arg = rain_fiber_copy_arg(arg, size);
    g_sim_active_tasks++; group->pending++;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
}
void rain_scope_join(void *raw) {
    Rain_Scope *group = raw;
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    if (group->pending > 0u) {
        int par = rain_sim_ensure_main_locked();
        g_sim_tasks[par].joining = group; g_sim_tasks[par].state = SIM_TS_WAIT_SCOPE;
        rain_sim_dispatch_locked(par);
        g_sim_tasks[par].joining = NULL;
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
}
void rain_sim_sleep_ms(int64_t ms) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    g_sim_tasks[me].wait_deadline = rain_time_add(g_rain_sim_clock, ms);
    g_sim_tasks[me].state = SIM_TS_WAIT_TIMER;
    rain_sim_dispatch_locked(me);
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
}
int64_t rain_sim_signal_now(void) {
    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();
    int64_t now = g_rain_sim_clock;
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return now;
}
void rain_sim_signal_wake(int channel) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    for (uint32_t i = 0u; i < g_sim_high; i++) {
        Rain_SimTask *task = &g_sim_tasks[i];
        if (task->state == SIM_TS_WAIT_SIGNAL && task->wait_fd == channel)
            task->state = SIM_TS_READY;
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
}
void rain_sim_signal_pause(int channel, int64_t until,
                                        const _Atomic unsigned *pending) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    if (atomic_load(pending) == 0u && (until < 0 || until > g_rain_sim_clock)) {
        g_sim_tasks[me].wait_fd = channel;
        g_sim_tasks[me].wait_deadline = until;
        g_sim_tasks[me].state = SIM_TS_WAIT_SIGNAL;
        rain_sim_dispatch_locked(me);
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
}
void rain_sim_sched_yield(void) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    if (g_sim_active_tasks > 1u) {
        g_sim_tasks[me].state = SIM_TS_READY;
        rain_sim_dispatch_locked(me);
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
}
int rain_sim_yield(void) { rain_sim_sched_yield(); return 0; }
bool rain_sim_is_active(void) { return true; }
bool rain_sim_fault_fired(int64_t code) {
    unsigned k = code == 2 ? RAIN_SIM_OOM : code == 10 ? RAIN_SIM_FILES :
                 code == 11 ? RAIN_SIM_NET : 0u;
    return (atomic_load(&g_rain_sim_fired_kinds) & k) != 0u;
}
void rain_sim_cown_wake(void) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    for (uint32_t i = 0u; i < g_sim_high; i++) {
        if (g_sim_tasks[i].state != SIM_TS_WAIT_COWN) continue;
        for (uint32_t j = 0u; j < g_sim_tasks[i].wait_n; j++) {
            if (atomic_load(&g_sim_tasks[i].wait_h[j]->version) != g_sim_tasks[i].wait_v[j]) {
                g_sim_tasks[i].state = SIM_TS_READY; break;
            }
        }
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
}
void rain_sim_cown_wait(Rain_CownHeader **ptrs, const uint64_t *snaps, uint32_t count) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    for (uint32_t i = 0u; i < count; i++) {
        if (atomic_load(&ptrs[i]->version) != snaps[i]) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu); return;
        }
    }
    uint32_t n = count < RAIN_SIM_WAIT_MAX ? count : RAIN_SIM_WAIT_MAX;
    for (uint32_t i = 0u; i < n; i++) {
        g_sim_tasks[me].wait_h[i] = ptrs[i];
        g_sim_tasks[me].wait_v[i] = snaps[i];
    }
    g_sim_tasks[me].wait_n = n;
    g_sim_tasks[me].state = SIM_TS_WAIT_COWN;
    rain_sim_dispatch_locked(me);
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
}
#endif
#ifdef RAIN_SIM_MODE
#include <assert.h>
bool rain_sim_path_eq(const uint8_t *a, uint32_t al, const Rain_Bytes *b) {
    uint32_t bl = rain_bytes_raw_len(b);
    return al != 0u && al == bl && memcmp(a, rain_bytes_ptr(b), al) == 0;
}
static inline void rain_sim_path_set(uint8_t dst[1024], uint32_t *dlen, const Rain_Bytes *src) {
    uint32_t n = rain_bytes_raw_len(src); assert(n > 0u);
    assert(n <= 1024u);
    if (n > 0u) memcpy(dst, rain_bytes_ptr(src), n); *dlen = n;
}




Rain_SimFile g_rain_sim_files[32];
static void rain_sim_file_reset(Rain_SimFile *f) {
    free(f->pending);
    free(f->durable);
    memset(f, 0, sizeof(*f));
    f->mode = 0644u;
}
static bool rain_sim_buf_ensure(uint8_t **buf, uint32_t *cap, uint32_t need) {
    if (need == 0u || need <= *cap) return true;
    if (need > g_rain_sim_file_max) return false;
    uint32_t ncap = *cap ? *cap : 4096u;
    if (ncap > g_rain_sim_file_max) ncap = g_rain_sim_file_max;
    while (ncap < need) {
        ncap = (ncap > g_rain_sim_file_max / 2u) ? g_rain_sim_file_max : ncap * 2u;
    }
    uint8_t *nb = (uint8_t *)realloc(*buf, ncap);
    if (!nb) abort();
    *buf = nb;
    *cap = ncap;
    return true;
}
RainRes_Int_Int rain_sim_vfs_write(const Rain_Bytes *path, const uint8_t *buf,
                                    uint32_t len, bool exclusive) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    rain_sim_init_locked();
    if (len > g_rain_sim_file_max) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    }
    if (!rain_vdir_file_ok(path, true, exclusive)) {
        pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .err = 1 }; }
    uint32_t n = len;
    int slot = -1;
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_sim_files[i].used &&
            rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len,
                path)) { slot = (int)i; break; }
        if (!g_rain_sim_files[i].used && slot < 0) slot = (int)i;
    }
    if (slot < 0) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    }
    Rain_SimFile *f = &g_rain_sim_files[slot];
    if (exclusive && f->used) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .err = 1 };
    }
    if (!f->used) {
        rain_vdir_note_parent(path, true); rain_sim_file_reset(f);
        rain_sim_path_set(f->path, &f->path_len, path); f->used = true;
    }
    if (!rain_sim_buf_ensure(&f->pending, &f->pcap, n)) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    }
    if (n > 0u) memcpy(f->pending, buf, n);
    f->plen = n; f->dirty = true; f->tick = g_rain_sim_clock;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n };
}
int64_t rain_sim_vfs_read(const Rain_Bytes *path, uint8_t *out, uint32_t cap) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_sim_files[i].used &&
            rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len, path)) {
            uint32_t n = g_rain_sim_files[i].plen > cap ? cap : g_rain_sim_files[i].plen;
            if (n > 0u) memcpy(out, g_rain_sim_files[i].pending, n);
            (void)pthread_mutex_unlock(&g_rain_sim_mu); return (int64_t)n;
        }
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return -1;
}
RainRes_Bytes_Int rain_sim_vfs_read_bytes(const Rain_Bytes *path) {
    uint32_t want = 0u; bool found = false;
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_sim_files[i].used &&
            rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len, path)) {
            want = g_rain_sim_files[i].plen; found = true; break;
        }
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    if (!found) return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
    Rain_Bytes out = {0};
    if (!rain_bytes_reserve(&out, want)) return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    found = false; uint32_t n = 0u;
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_sim_files[i].used &&
            rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len, path)) {
            n = g_rain_sim_files[i].plen < want ? g_rain_sim_files[i].plen : want;
            uint8_t *dst = rain_bytes_mut_ptr(&out);
            if (n > 0u) memcpy(dst, g_rain_sim_files[i].pending, n);
            dst[n] = 0u; found = true; break;
        }
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    if (!found) { rain_drop_Bytes(&out); return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 }; }
    if (out.tag == RAIN_BYTES_HEAP_TAG) out.u.heap.len = n;
    else out.tag = (uint8_t)n;
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}
RainRes_Unit_Int rain_sim_vfs_sync(const Rain_Bytes *path) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    for (uint32_t i = 0u; i < 32u; i++) {
        Rain_SimFile *f = &g_rain_sim_files[i];
        if (f->used && rain_sim_path_eq(f->path, f->path_len, path)) {
            if (!rain_sim_buf_ensure(&f->durable, &f->dcap, f->plen)) {
                (void)pthread_mutex_unlock(&g_rain_sim_mu);
                return (RainRes_Unit_Int){ .is_ok = false, .err = 2 };
            }
            if (f->plen > 0u) memcpy(f->durable, f->pending, f->plen);
            f->dlen = f->plen; f->durable_tick = f->tick;
            f->durable_mode = f->mode;
            f->has_dur = true; f->dirty = false;
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
        }
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
}

Rain_SimOpenFile g_sim_open_files[32];
static Rain_SimOpenFile *rain_sim_file_lookup(int token) {
    if (token < 0) return NULL;
    Rain_SimOpenFile *of = &g_sim_open_files[(uint32_t)token % 32u];
    return of->used && of->token == token ? of : NULL;
}
static void rain_sim_file_unlink(Rain_SimFile *f) {
    f->path_len = 0u;
    f->used = f->refs != 0u;
}
int rain_sim_crash_recover(void) {
    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();
    for (uint32_t i = 0u; i < 32u; i++) {
        Rain_SimFile *f = &g_rain_sim_files[i];
        g_sim_open_files[i].used = false;
        f->refs = 0u;
        if (f->path_len == 0u) f->used = false;
        if (!f->used || !f->dirty) continue;
        bool can_tear = (!f->has_dur && f->plen > 1u) ||
            (f->has_dur && f->plen > f->dlen + 1u &&
             (f->dlen == 0u || memcmp(f->pending, f->durable, f->dlen) == 0));
        uint32_t ev_idx = g_rain_sim_events;
        if (can_tear && rain_sim_fault_locked(RAIN_SIM_CRASH, "crash", "torn_write")) {
            uint32_t lo = f->has_dur ? (f->dlen + 1u) : 1u;
            uint32_t span = f->plen - lo;
            uint32_t cut = lo + (uint32_t)(rain_sim_hash_ev(g_rain_sim_seed,
                ev_idx) % (uint64_t)span);
            if (!rain_sim_buf_ensure(&f->durable, &f->dcap, cut)) abort();
            memcpy(f->durable, f->pending, cut);
            f->plen = cut; f->dlen = cut; f->durable_tick = f->tick;
            f->durable_mode = f->mode;
            f->has_dur = true; f->dirty = false;
        } else if (f->has_dur) {
            if (f->dlen > 0u) {
                if (!rain_sim_buf_ensure(&f->pending, &f->pcap, f->dlen)) abort();
                memcpy(f->pending, f->durable, f->dlen);
            }
            f->plen = f->dlen; f->tick = f->durable_tick; f->dirty = false;
            f->mode = f->durable_mode;
        } else { f->used = false; f->plen = 0u; f->dirty = false; }
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;
}
RainRes_Int_Int rain_sim_vfs_append(const Rain_Bytes *path, const uint8_t *buf, uint32_t len) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    rain_sim_init_locked();
    if (len > g_rain_sim_file_max) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .err = 2 };
    }
    if (!rain_vdir_file_ok(path, true, false)) {
        pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .err = 1 }; }
    int slot = -1;
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_sim_files[i].used &&
            rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len,
                path)) { slot = (int)i; break; }
        if (!g_rain_sim_files[i].used && slot < 0) slot = (int)i;
    }
    if (slot < 0) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 }; }
    Rain_SimFile *f = &g_rain_sim_files[slot];
    if (!f->used) { rain_vdir_note_parent(path, true); rain_sim_file_reset(f);
        rain_sim_path_set(f->path, &f->path_len, path); f->used = true; }
    if ((uint64_t)f->plen + (uint64_t)len > (uint64_t)g_rain_sim_file_max ||
        !rain_sim_buf_ensure(&f->pending, &f->pcap, f->plen + len)) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 }; }
    if (len > 0u) memcpy(f->pending + f->plen, buf, len);
    f->plen += len; f->dirty = true; f->tick = g_rain_sim_clock;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)len };
}
RainRes_Unit_Int rain_sim_vfs_rename(const Rain_Bytes *oldp, const Rain_Bytes *newp) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    if (!rain_vdir_file_ok(newp, true, false)) {
        pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Unit_Int){ .err = 1 }; }
    int src = -1; int dst = -1;
    for (uint32_t i = 0u; i < 32u; i++) {
        if (!g_rain_sim_files[i].used) continue;
        if (rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len,
            oldp)) src = (int)i;
        if (rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len,
            newp)) dst = (int)i;
    }
    if (src < 0) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 }; }
    if (dst >= 0 && dst != src) {
        Rain_SimFile *sf = &g_rain_sim_files[src];
        Rain_SimFile *df = &g_rain_sim_files[dst];
        if ((!sf->has_dur || sf->dirty) && df->has_dur) {
            if (df->dlen > 0u) {
                if (!rain_sim_buf_ensure(&sf->durable, &sf->dcap, df->dlen)) abort();
                memcpy(sf->durable, df->durable, df->dlen);
            }
            sf->dlen = df->dlen; sf->durable_tick = df->durable_tick;
            sf->durable_mode = df->durable_mode;
            sf->has_dur = true; sf->dirty = true;
        }
        rain_sim_file_unlink(df);
    }
    if (src != dst) {
        rain_vdir_note_parent(oldp, true); rain_vdir_note_parent(newp, true);
    }
    rain_sim_path_set(g_rain_sim_files[src].path, &g_rain_sim_files[src].path_len, newp);
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Unit_Int rain_sim_vfs_remove(const Rain_Bytes *path) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_sim_files[i].used &&
            rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len, path)) {
            rain_vdir_note_parent(path, true);
            rain_sim_file_unlink(&g_rain_sim_files[i]);
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
        }
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
}
bool rain_sim_vfs_exists(const Rain_Bytes *path) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    bool ok = false;
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_sim_files[i].used &&
            rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len,
                path)) { ok = true; break; }
    }
    if (!ok) ok = rain_vdir_exists(path, true);
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return ok;
}
static bool rain_sim_covers(const char *bound, const char *ip) {
    if (strcmp(bound, ip) == 0) return true;
    if (strcmp(ip, "unix") == 0) return false;
    return strchr(ip, ':') ? strcmp(bound, "::") == 0
                           : strcmp(bound, "0.0.0.0") == 0;
}





Rain_SimListener g_sim_lst[RAIN_SIM_LST_MAX];
Rain_SimStream g_sim_str[RAIN_SIM_STR_MAX];
Rain_SimPkt g_sim_pkts[RAIN_SIM_PKT_MAX];
uint64_t g_sim_pkt_seq = 0ull;
Rain_SimPart g_sim_parts[RAIN_SIM_PART_MAX];
uint32_t g_sim_part_cnt = 0u;


Rain_SimUdpSock g_sim_udp[32];
Rain_SimUdpPkt g_sim_udp_pkts[128];
uint16_t g_sim_next_port = 10000u;
static bool rain_sim_is_part_locked(uint16_t src, uint16_t dst) {
    for (uint32_t i = 0u; i < g_sim_part_cnt; i++) {
        uint16_t a = g_sim_parts[i].a; uint16_t b = g_sim_parts[i].b;
        if (a == src && b == dst) return true;
        if (a == 0u && b == dst) return true;
        if (a == src && b == 0u) return true;
        if (a == b && a != 0u && (src == a || dst == a)) return true;
    }
    return false;
}
int rain_sim_net_partition(int64_t a, int64_t b) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    if (g_sim_part_cnt < RAIN_SIM_PART_MAX) {
        g_sim_parts[g_sim_part_cnt++] = (Rain_SimPart){ (uint16_t)a, (uint16_t)b };
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;
}
int rain_sim_net_heal(void) {
    (void)pthread_mutex_lock(&g_rain_sim_mu); g_sim_part_cnt = 0u;
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;
}
RainRes_Bytes_Int rain_sim_loopback_echo(const Rain_Bytes *in) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    uint16_t p = g_sim_tasks[me].bound_port;
    bool part = rain_sim_is_part_locked(p, p);
    g_rain_sim_clock += g_rain_sim_clock < INT64_MAX;
    (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();
    if (part) return (RainRes_Bytes_Int){ .is_ok = false, .err = 11 };
    Rain_Bytes cp; if (!rain_clone_try_Bytes(in, &cp))
        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = cp };
}
static void rain_sim_udp_deliver_locked(void);
static int64_t rain_sim_udp_next_ts_locked(void);
static void rain_sim_wake_fd_locked(int st_kind, int fd) {
    for (uint32_t i = 0u; i < g_sim_high; i++) {
        if (g_sim_tasks[i].state == st_kind && g_sim_tasks[i].wait_fd == fd)
            g_sim_tasks[i].state = SIM_TS_READY;
    }
}
static bool rain_sim_pkt_can_deliver(const Rain_SimPkt *p) {
    if (!p->used) return false;
    if (p->dst < 0 || p->dst >= (int)RAIN_SIM_STR_MAX) return true;
    for (uint32_t i = 0u; i < RAIN_SIM_PKT_MAX; i++) {
        if (g_sim_pkts[i].used && g_sim_pkts[i].dst == p->dst &&
            g_sim_pkts[i].seq < p->seq) return false;
    }
    const Rain_SimStream *s = &g_sim_str[p->dst];
    if (!s->used || s->closed || p->is_eof) return true;
    if (rain_sim_is_part_locked(p->src_port, p->dst_port)) return true;
    return s->rxl + p->len <= RAIN_SIM_RX_MAX;
}
static void rain_sim_net_deliver_locked(void) {
    for (uint32_t step = 0u; step < RAIN_SIM_PKT_MAX; step++) {
        int best = -1;
        for (uint32_t i = 0u; i < RAIN_SIM_PKT_MAX; i++) {
            Rain_SimPkt *c = &g_sim_pkts[i];
            if (!rain_sim_pkt_can_deliver(c) || c->deliver_at > g_rain_sim_clock)
                continue;
            if (best < 0 || c->deliver_at < g_sim_pkts[best].deliver_at ||
                (c->deliver_at == g_sim_pkts[best].deliver_at &&
                    c->seq < g_sim_pkts[best].seq)) best = (int)i;
        }
        if (best < 0) break;
        Rain_SimPkt *p = &g_sim_pkts[best]; p->used = false;
        if (p->dst < 0 || p->dst >= (int)RAIN_SIM_STR_MAX) continue;
        Rain_SimStream *s = &g_sim_str[p->dst];
        if (!s->used) continue;
        if (rain_sim_is_part_locked(p->src_port, p->dst_port)) {
            s->peer_reset = true; rain_sim_wake_fd_locked(SIM_TS_WAIT_RECV, p->dst); continue;
        }
        if (p->is_eof) { s->peer_closed = true; }
        else if (!s->closed) {
            for (uint32_t k = 0u; k < p->len; k++) {
                s->rx[(s->rxh + s->rxl) % RAIN_SIM_RX_MAX] = p->data[k]; s->rxl += 1u;
            }
        }
        rain_sim_wake_fd_locked(SIM_TS_WAIT_RECV, p->dst);
    }
    for (uint32_t i = 0u; i < g_sim_high; i++) {
        if ((g_sim_tasks[i].state == SIM_TS_WAIT_RECV ||
             g_sim_tasks[i].state == SIM_TS_WAIT_ACCEPT ||
             g_sim_tasks[i].state == SIM_TS_WAIT_UDP_RECV ||
             g_sim_tasks[i].state == SIM_TS_WAIT_TIMER ||
             g_sim_tasks[i].state == SIM_TS_WAIT_SIGNAL) &&
            g_sim_tasks[i].wait_deadline > 0LL &&
            g_rain_sim_clock >= g_sim_tasks[i].wait_deadline)
            g_sim_tasks[i].state = SIM_TS_READY;
    }
    rain_sim_udp_deliver_locked();
}
static int64_t rain_sim_net_next_ts_locked(void) {
    int64_t best = rain_sim_udp_next_ts_locked();
    for (uint32_t i = 0u; i < RAIN_SIM_PKT_MAX; i++) {
        if (rain_sim_pkt_can_deliver(&g_sim_pkts[i]) && (best < 0 ||
            g_sim_pkts[i].deliver_at < best))
            best = g_sim_pkts[i].deliver_at;
    }
    for (uint32_t i = 0u; i < g_sim_high; i++) {
        if ((g_sim_tasks[i].state == SIM_TS_WAIT_RECV ||
             g_sim_tasks[i].state == SIM_TS_WAIT_ACCEPT ||
             g_sim_tasks[i].state == SIM_TS_WAIT_UDP_RECV ||
             g_sim_tasks[i].state == SIM_TS_WAIT_TIMER ||
             g_sim_tasks[i].state == SIM_TS_WAIT_SIGNAL) &&
            g_sim_tasks[i].wait_deadline > 0LL &&
            (best < 0 || g_sim_tasks[i].wait_deadline < best))
            best = g_sim_tasks[i].wait_deadline;
    }
    return best;
}
static int rain_sim_alloc_stream_locked(void) {
    for (uint32_t i = 0u; i < RAIN_SIM_STR_MAX; i++) {
        if (!g_sim_str[i].used) return (int)i;
    }
    for (uint32_t i = 0u; i < RAIN_SIM_STR_MAX; i++) {
        if (g_sim_str[i].closed && (g_sim_str[i].peer_closed || g_sim_str[i].peer_reset)) {
            bool busy = false;
            int pr = g_sim_str[i].peer;
            if (pr >= 0 && pr < (int)RAIN_SIM_STR_MAX && g_sim_str[pr].used &&
                !g_sim_str[pr].closed && g_sim_str[pr].peer == (int)i) busy = true;
            for (uint32_t p = 0u; !busy && p < RAIN_SIM_PKT_MAX; p++)
                if (g_sim_pkts[p].used && g_sim_pkts[p].dst == (int)i)
                    busy = true;
            if (!busy) { g_sim_str[i].used = false; return (int)i; }
        }
    }
    return -1;
}
static uint16_t rain_sim_pick_port_locked(void) {
    for (uint32_t k = 0u; k < 55000u; k++) {
        uint16_t cand = g_sim_next_port++;
        if (cand < 10000u) { cand = 10000u; g_sim_next_port = 10001u; }
        bool taken = false;
        for (uint32_t i = 0u; i < RAIN_SIM_LST_MAX; i++)
            if (g_sim_lst[i].used && !g_sim_lst[i].closed &&
                g_sim_lst[i].port == cand) taken = true;
        for (uint32_t i = 0u; i < 32u; i++)
            if (g_sim_udp[i].used && !g_sim_udp[i].closed &&
                g_sim_udp[i].port == cand) taken = true;
        if (!taken) return cand;
    }
    return 0u;
}
RainRes_TcpListener_Int rain_sim_tcp_listen(const char *ip, int64_t port) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    uint16_t p = (port == 0) ? rain_sim_pick_port_locked() : (uint16_t)port;
    if (p == 0u) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_TcpListener_Int){ .is_ok = false, .err = 2 }; }
    int slot = -1;
    for (uint32_t i = 0u; i < RAIN_SIM_LST_MAX; i++) {
        if (g_sim_lst[i].used && !g_sim_lst[i].closed && g_sim_lst[i].port == p &&
            (rain_sim_covers(g_sim_lst[i].ip, ip) || rain_sim_covers(ip, g_sim_lst[i].ip))) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_TcpListener_Int){ .is_ok = false, .err = 2 };
        }
        if (!g_sim_lst[i].used && slot < 0) slot = (int)i;
    }
    if (slot < 0) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_TcpListener_Int){ .is_ok = false, .err = 1 };
    }
    memset(&g_sim_lst[slot], 0, sizeof(g_sim_lst[slot]));
    g_sim_lst[slot].used = true; g_sim_lst[slot].port = p;
    strcpy(g_sim_lst[slot].ip, ip);
    g_sim_tasks[me].bound_port = p;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_TcpListener_Int){ .is_ok = true, .ok = { .fd = slot, .port = p } };
}
RainRes_TcpStream_Int rain_sim_tcp_accept_for(const Rain_TcpListener *l, int64_t ms) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    int64_t until = ms < 0 ? -1 : rain_time_add(g_rain_sim_clock, ms);
    for (;;) {
        if (l->fd < 0 || l->fd >= (int)RAIN_SIM_LST_MAX || !g_sim_lst[l->fd].used ||
            g_sim_lst[l->fd].closed) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_TcpStream_Int){ .is_ok = false, .err = 1 };
        }
        Rain_SimListener *ls = &g_sim_lst[l->fd];
        if (ls->bh != ls->bt) {
            int cfd = ls->backlog[ls->bh]; ls->bh = (ls->bh + 1u) % 32u;
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            rain_sim_sched_yield();
            return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = cfd } };
        }
        if (until >= 0 && until <= g_rain_sim_clock) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_TcpStream_Int){ .err = 12 };
        }
        g_sim_tasks[me].state = SIM_TS_WAIT_ACCEPT;
        g_sim_tasks[me].wait_deadline = until;
        g_sim_tasks[me].wait_fd = l->fd;
        rain_sim_dispatch_locked(me);
    }
}
RainRes_TcpStream_Int rain_sim_tcp_accept(const Rain_TcpListener *l) {
    return rain_sim_tcp_accept_for(l, -1);
}
RainRes_TcpStream_Int rain_sim_tcp_connect(const char *ip, int64_t port) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    uint16_t sp = g_sim_tasks[me].bound_port; uint16_t dp = (uint16_t)port;
    if (rain_sim_is_part_locked(sp, dp)) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 11 };
    }
    int lid = -1;
    for (uint32_t i = 0u; i < RAIN_SIM_LST_MAX; i++) {
        if (g_sim_lst[i].used && !g_sim_lst[i].closed && g_sim_lst[i].port == dp &&
            rain_sim_covers(g_sim_lst[i].ip, ip)) {
            lid = (int)i; break; }
    }
    if (lid >= 0 && ((g_sim_lst[lid].bt + 1u) % 32u) == g_sim_lst[lid].bh) lid = -1;
    int c0 = (lid >= 0) ? rain_sim_alloc_stream_locked() : -1;
    if (c0 >= 0) {
        memset(&g_sim_str[c0], 0, sizeof(g_sim_str[c0]));
        g_sim_str[c0].used = true;
    }
    int c1 = (c0 >= 0) ? rain_sim_alloc_stream_locked() : -1;
    if (c1 < 0) {
        if (c0 >= 0) g_sim_str[c0].used = false;
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 2 };
    }
    memset(&g_sim_str[c1], 0, sizeof(g_sim_str[c1]));
    g_sim_str[c0].used = true; g_sim_str[c0].peer = c1;
    g_sim_str[c0].src_port = sp; g_sim_str[c0].dst_port = dp;
    g_sim_str[c1].used = true; g_sim_str[c1].peer = c0;
    g_sim_str[c1].src_port = dp; g_sim_str[c1].dst_port = sp;
    Rain_SimListener *ls = &g_sim_lst[lid];
    ls->backlog[ls->bt] = c1; ls->bt = (ls->bt + 1u) % 32u;
    rain_sim_wake_fd_locked(SIM_TS_WAIT_ACCEPT, lid);
    (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();
    return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = c0 } };
}
static bool rain_sim_enqueue_pkt_locked(Rain_SimStream *s, const uint8_t *p, uint32_t len,
    bool is_eof) {
    int slot = -1;
    for (uint32_t i = 0u; i < RAIN_SIM_PKT_MAX; i++) {
        if (!g_sim_pkts[i].used) { slot = (int)i; break; }
    }
    if (slot < 0) return false;
    uint64_t lat = 1ull + (rain_sim_step_rng(&g_rain_sim_sched_rng) %
                 (((g_rain_sim_kinds & RAIN_SIM_NET) != 0u) ? 40ull : 12ull));
    int64_t ts = rain_time_add(g_rain_sim_clock, (int64_t)lat);
    if (ts < s->last_ts) ts = s->last_ts;
    s->last_ts = ts;
    Rain_SimPkt *pk = &g_sim_pkts[slot];
    pk->used = true; pk->is_eof = is_eof; pk->dst = s->peer;
    pk->src_port = s->src_port; pk->dst_port = s->dst_port;
    pk->deliver_at = ts; pk->seq = ++g_sim_pkt_seq; pk->len = len;
    if (len > 0u) memcpy(pk->data, p, len);
    return true;
}
RainRes_Int_Int rain_sim_tcp_send_raw(int fd, const uint8_t *p, uint32_t len) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    (void)rain_sim_ensure_main_locked();
    if (fd < 0 || fd >= (int)RAIN_SIM_STR_MAX || !g_sim_str[fd].used || g_sim_str[fd].closed) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    }
    Rain_SimStream *s = &g_sim_str[fd];
    if (rain_sim_is_part_locked(s->src_port, s->dst_port)) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 11 };
    }
    uint32_t need = (len + 1023u) / 1024u; uint32_t free_n = 0u;
    for (uint32_t i = 0u; i < RAIN_SIM_PKT_MAX; i++)
        if (!g_sim_pkts[i].used) free_n += 1u;
    if (free_n < need) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    }
    uint32_t off = 0u;
    while (off < len) {
        uint32_t chunk = (len - off) > 1024u ? 1024u : (len - off);
        (void)rain_sim_enqueue_pkt_locked(s, p + off, chunk, false);
        off += chunk;
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)len };
}
RainRes_Bytes_Int rain_sim_tcp_recv(const Rain_TcpStream *st) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    int64_t start_c = g_rain_sim_clock;
    for (;;) {
        rain_sim_net_deliver_locked();
        if (st->fd < 0 || st->fd >= (int)RAIN_SIM_STR_MAX || !g_sim_str[st->fd].used) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };
        }
        Rain_SimStream *s = &g_sim_str[st->fd];
        if (s->rxl > 0u) {
            uint32_t n = s->rxl > 4096u ? 4096u : s->rxl;
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            Rain_Bytes out = {0};
            if (!rain_bytes_reserve(&out, n))
                return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };
            (void)pthread_mutex_lock(&g_rain_sim_mu);
            assert(s->rxl >= n);
            uint8_t *dst = rain_bytes_mut_ptr(&out);
            for (uint32_t k = 0; k < n; k++) {
                dst[k] = s->rx[s->rxh];
                s->rxh = (s->rxh + 1u) % RAIN_SIM_RX_MAX;
            }
            dst[n] = 0u;
            if (out.tag == RAIN_BYTES_HEAP_TAG) out.u.heap.len = n;
            else out.tag = (uint8_t)n;
            s->rxl -= n; rain_sim_net_deliver_locked();
            (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();
            return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
        }
        if (s->peer_reset) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_Bytes_Int){ .is_ok = false, .err = 11 };
        }
        if (s->peer_closed) {
            Rain_Bytes out; memset(&out, 0, sizeof(out));
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
        }
        int64_t dl = 0LL;
        if (s->timeout_ms > 0LL &&
            __builtin_add_overflow(start_c, s->timeout_ms, &dl)) dl = INT64_MAX;
        if (dl > 0LL && g_rain_sim_clock >= dl) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_Bytes_Int){ .is_ok = false, .err = 12 };
        }
        g_sim_tasks[me].state = SIM_TS_WAIT_RECV;
        g_sim_tasks[me].wait_fd = st->fd; g_sim_tasks[me].wait_deadline = dl;
        rain_sim_dispatch_locked(me);
    }
}
int rain_sim_tcp_close_stream(Rain_TcpStream st) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    if (st.fd >= 0 && st.fd < (int)RAIN_SIM_STR_MAX && g_sim_str[st.fd].used) {
        Rain_SimStream *s = &g_sim_str[st.fd]; s->closed = true;
        if (!rain_sim_enqueue_pkt_locked(s, NULL, 0u, true)) {
            g_sim_str[s->peer].peer_closed = true;
            rain_sim_wake_fd_locked(SIM_TS_WAIT_RECV, s->peer);
        }
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;
}
int rain_sim_tcp_close_listener(Rain_TcpListener l) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    if (l.fd >= 0 && l.fd < (int)RAIN_SIM_LST_MAX && g_sim_lst[l.fd].used) {
        Rain_SimListener *ls = &g_sim_lst[l.fd];
        while (ls->bh != ls->bt) {
            int cfd = ls->backlog[ls->bh]; ls->bh = (ls->bh + 1u) % 32u;
            if (cfd >= 0 && cfd < (int)RAIN_SIM_STR_MAX && g_sim_str[cfd].used) {
                int pr = g_sim_str[cfd].peer; g_sim_str[cfd].closed = true;
                if (pr >= 0 && pr < (int)RAIN_SIM_STR_MAX) {
                    g_sim_str[pr].peer_reset = true;
                    rain_sim_wake_fd_locked(SIM_TS_WAIT_RECV, pr);
                }
            }
        }
        ls->closed = true; ls->used = false;
        rain_sim_wake_fd_locked(SIM_TS_WAIT_ACCEPT, l.fd);
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;
}
RainRes_Unit_Int rain_sim_tcp_set_timeout(const Rain_TcpStream *st, int64_t ms) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    if (st->fd < 0 || st->fd >= (int)RAIN_SIM_STR_MAX || !g_sim_str[st->fd].used || ms < 0) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 }; }
    g_sim_str[st->fd].timeout_ms = ms;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
RainRes_Int_Int rain_sim_tcp_recv_buf(const Rain_TcpStream *st, Rain_ByteBuf *buf, int64_t max_b) {
    if (max_b <= 0 || max_b > (int64_t)RAIN_BYTES_MAX)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    int64_t start_c = g_rain_sim_clock;
    for (;;) {
        rain_sim_net_deliver_locked();
        if (st->fd < 0 || st->fd >= (int)RAIN_SIM_STR_MAX || !g_sim_str[st->fd].used) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }
        Rain_SimStream *s = &g_sim_str[st->fd];
        if (s->rxl > 0u) {
            uint32_t n = s->rxl > (uint32_t)max_b ? (uint32_t)max_b : s->rxl;
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            if (!rain_buf_grow(buf, n))
                return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
            (void)pthread_mutex_lock(&g_rain_sim_mu);
            s = &g_sim_str[st->fd];
            uint32_t take = s->rxl < n ? s->rxl : n;
            for (uint32_t k = 0u; k < take; k++) {
                buf->data[buf->len++] = s->rx[s->rxh];
                s->rxh = (s->rxh + 1u) % RAIN_SIM_RX_MAX;
            }
            s->rxl -= take; rain_sim_net_deliver_locked();
            (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();
            return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)take }; }
        if (s->peer_reset) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_Int_Int){ .is_ok = false, .err = 11 }; }
        if (s->peer_closed) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL }; }
        int64_t dl = 0LL;
        if (s->timeout_ms > 0LL &&
            __builtin_add_overflow(start_c, s->timeout_ms, &dl)) dl = INT64_MAX;
        if (dl > 0LL && g_rain_sim_clock >= dl) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_Int_Int){ .is_ok = false, .err = 12 }; }
        g_sim_tasks[me].state = SIM_TS_WAIT_RECV;
        g_sim_tasks[me].wait_fd = st->fd; g_sim_tasks[me].wait_deadline = dl;
        rain_sim_dispatch_locked(me);
    }
}
RainRes_File_Int rain_sim_file_open_impl(const Rain_Bytes *path, int64_t mode, bool scoped) {
    if (mode < 0 || mode > 3)
        return (RainRes_File_Int){ .is_ok = false, .err = 1 };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    if (!rain_vdir_file_ok(path, true, scoped)) {
        pthread_mutex_unlock(&g_rain_sim_mu); return (RainRes_File_Int){ .err = 1 }; }
    int fd = -1;
    for (int i = 0; i < 32; i++) {
        if (!g_sim_open_files[i].used && g_sim_open_files[i].token <= INT32_MAX - 32) {
            fd = i; break;
        }
    }
    if (fd < 0) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_File_Int){ .is_ok = false, .err = 2 }; }
    int fslot = -1; int free_f = -1;
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_sim_files[i].used &&
            rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len,
                path)) { fslot = (int)i; break; }
        if (!g_rain_sim_files[i].used && free_f < 0) free_f = (int)i;
    }
    if (fslot < 0) {
        if (mode == 0 || free_f < 0) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_File_Int){ .is_ok = false, .err = 1 }; }
        rain_vdir_note_parent(path, true);
        fslot = free_f; rain_sim_file_reset(&g_rain_sim_files[fslot]);
        rain_sim_path_set(g_rain_sim_files[fslot].path, &g_rain_sim_files[fslot].path_len, path);
        g_rain_sim_files[fslot].tick = g_rain_sim_clock;
        g_rain_sim_files[fslot].used = true; g_rain_sim_files[fslot].dirty = true;
    }
    if (mode == 1) { g_rain_sim_files[fslot].tick = g_rain_sim_clock;
        g_rain_sim_files[fslot].plen = 0u; g_rain_sim_files[fslot].dirty = true; }
    int prev = g_sim_open_files[fd].token;
    int token = prev == 0 ? fd + 32 : prev + 32;
    g_sim_open_files[fd].token = token;
    g_rain_sim_files[fslot].refs++;
    g_sim_open_files[fd].used = true; g_sim_open_files[fd].fslot = fslot;
    g_sim_open_files[fd].mode = (int)mode;
    g_sim_open_files[fd].off = (mode == 2) ? g_rain_sim_files[fslot].plen : 0u;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_File_Int){ .is_ok = true, .ok = { .fd = token, .mode = (int)mode } };
}
RainRes_File_Int rain_sim_file_open(const Rain_Bytes *p, int64_t m) {
    return rain_sim_file_open_impl(p, m, false);
}
RainRes_Int_Int rain_sim_file_read_chunk(const Rain_File *f, Rain_ByteBuf *buf, int64_t max_b) {
    if (max_b <= 0 || max_b > (int64_t)RAIN_BYTES_MAX || f->fd < 0)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    Rain_SimOpenFile *of = rain_sim_file_lookup(f->fd);
    if (!of || (of->mode != 0 && of->mode != 3) ||
        !g_rain_sim_files[of->fslot].used) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }
    Rain_SimFile *sf = &g_rain_sim_files[of->fslot];
    uint32_t avail = of->off < sf->plen ? (sf->plen - of->off) : 0u;
    uint32_t n = avail < (uint32_t)max_b ? avail : (uint32_t)max_b;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    if (n > 0u && !rain_buf_grow(buf, n))
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    of = rain_sim_file_lookup(f->fd);
    if (!of) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }
    uint32_t rem = of->off < sf->plen ? (sf->plen - of->off) : 0u;
    uint32_t take = rem < n ? rem : n;
    if (take > 0u) { memcpy(buf->data + buf->len, sf->pending + of->off, take);
        buf->len += take; of->off += take; }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)take };
}
RainRes_Int_Int rain_sim_file_write_chunk(const Rain_File *f, const Rain_ByteBuf *buf) {
    if (f->fd < 0)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    rain_sim_init_locked();
    Rain_SimOpenFile *of = rain_sim_file_lookup(f->fd);
    if (!of || of->mode == 0 || !g_rain_sim_files[of->fslot].used) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }
    Rain_SimFile *sf = &g_rain_sim_files[of->fslot];
    if (buf->len == 0u) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = true, .ok = 0 }; }
    if (of->mode == 2) of->off = sf->plen;
    uint64_t end_off = (uint64_t)of->off + (uint64_t)buf->len;
    if (end_off > (uint64_t)g_rain_sim_file_max ||
        !rain_sim_buf_ensure(&sf->pending, &sf->pcap, (uint32_t)end_off)) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 2 }; }
    if (of->off > sf->plen) memset(sf->pending + sf->plen, 0, of->off - sf->plen);
    if (buf->len > 0u) memcpy(sf->pending + of->off, buf->data, buf->len);
    of->off += buf->len;
    if (of->off > sf->plen) sf->plen = of->off;
    sf->dirty = true; sf->tick = g_rain_sim_clock;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)buf->len };
}
RainRes_Int_Int rain_sim_file_seek(const Rain_File *f, int64_t off) {
    if (f->fd < 0 || off < 0)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    rain_sim_init_locked();
    if (off > (int64_t)g_rain_sim_file_max) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }
    Rain_SimOpenFile *of = rain_sim_file_lookup(f->fd);
    if (!of) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }
    of->off = (uint32_t)off;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Int_Int){ .is_ok = true, .ok = off };
}
RainRes_Int_Int rain_sim_file_size(const Rain_File *f) {
    if (f->fd < 0)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    Rain_SimOpenFile *of = rain_sim_file_lookup(f->fd);
    if (!of || !g_rain_sim_files[of->fslot].used) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }
    int64_t sz = (int64_t)g_rain_sim_files[of->fslot].plen;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Int_Int){ .is_ok = true, .ok = sz };
}
RainRes_Unit_Int rain_sim_file_sync_fd(const Rain_File *f) {
    if (f->fd < 0)
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    Rain_SimOpenFile *of = rain_sim_file_lookup(f->fd);
    if (!of || !g_rain_sim_files[of->fslot].used) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 }; }
    Rain_SimFile *sf = &g_rain_sim_files[of->fslot];
    if (!rain_sim_buf_ensure(&sf->durable, &sf->dcap, sf->plen)) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Unit_Int){ .is_ok = false, .err = 2 }; }
    if (sf->plen > 0u) memcpy(sf->durable, sf->pending, sf->plen);
    sf->dlen = sf->plen; sf->durable_tick = sf->tick;
    sf->durable_mode = sf->mode;
    sf->has_dur = true; sf->dirty = false;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
int rain_sim_file_close(Rain_File f) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    Rain_SimOpenFile *of = rain_sim_file_lookup(f.fd);
    if (of) {
        Rain_SimFile *sf = &g_rain_sim_files[of->fslot];
        assert(sf->used);
    assert(sf->refs > 0u);
        sf->refs--;
        if (sf->refs == 0u && sf->path_len == 0u) sf->used = false;
        of->used = false;
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;
}
static void rain_sim_udp_deliver_locked(void) {
    for (uint32_t i = 0u; i < 128u; i++) {
        Rain_SimUdpPkt *p = &g_sim_udp_pkts[i];
        if (!p->used || p->delivered || p->deliver_at > g_rain_sim_clock) continue;
        int dst_s = -1;
        for (uint32_t s = 0u; s < 32u; s++) {
            if (g_sim_udp[s].used && !g_sim_udp[s].closed &&
                g_sim_udp[s].port == p->dst_port &&
                rain_sim_covers(g_sim_udp[s].ip, p->ip)) {
                dst_s = (int)s; break; }
        }
        if (dst_s < 0 || rain_sim_is_part_locked(p->src_port, p->dst_port)) {
            p->used = false; continue;
        }
        p->delivered = true;
        rain_sim_wake_fd_locked(SIM_TS_WAIT_UDP_RECV, dst_s);
    }
}
static int64_t rain_sim_udp_next_ts_locked(void) {
    int64_t best = -1;
    for (uint32_t i = 0u; i < 128u; i++) {
        if (g_sim_udp_pkts[i].used && !g_sim_udp_pkts[i].delivered &&
            (best < 0 || g_sim_udp_pkts[i].deliver_at < best))
            best = g_sim_udp_pkts[i].deliver_at;
    }
    return best;
}
RainRes_UdpSocket_Int rain_sim_udp_bind(const char *ip, int64_t port) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    uint16_t p = (port == 0) ? rain_sim_pick_port_locked() : (uint16_t)port;
    if (p == 0u) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 2 }; }
    int slot = -1;
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_sim_udp[i].used && !g_sim_udp[i].closed && g_sim_udp[i].port == p &&
            (rain_sim_covers(g_sim_udp[i].ip, ip) || rain_sim_covers(ip, g_sim_udp[i].ip))) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 2 }; }
        if (!g_sim_udp[i].used && slot < 0) slot = (int)i;
    }
    if (slot < 0) { (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 1 }; }
    memset(&g_sim_udp[slot], 0, sizeof(g_sim_udp[slot]));
    g_sim_udp[slot].used = true; g_sim_udp[slot].port = p;
    strcpy(g_sim_udp[slot].ip, ip);
    if (g_sim_tasks[me].bound_port == 0u) g_sim_tasks[me].bound_port = p;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_UdpSocket_Int){ .is_ok = true, .ok = { .fd = slot, .port = p } };
}
RainRes_Int_Int rain_sim_udp_send_to(const Rain_UdpSocket *u, const char *ip, int64_t dst_port,
    const Rain_ByteBuf *buf) {
    if (u->fd < 0 || u->fd >= 32)
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };
    if (rain_sim_fault(RAIN_SIM_NET, "net", "udp_drop"))
        return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)buf->len };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    (void)rain_sim_ensure_main_locked();
    if (!g_sim_udp[u->fd].used || g_sim_udp[u->fd].closed) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }
    uint16_t sp = g_sim_udp[u->fd].port; uint16_t dp = (uint16_t)dst_port;
    bool v6 = strchr(g_sim_udp[u->fd].ip, ':') != NULL;
    if (strcmp(ip, "localhost") == 0) ip = v6 ? "::1" : "127.0.0.1";
    if ((strchr(ip, ':') != NULL) != v6) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Int_Int){ .err = 1 };
    }
    if (!rain_sim_is_part_locked(sp, dp)) {
        int slot = -1;
        for (uint32_t i = 0u; i < 128u; i++)
            if (!g_sim_udp_pkts[i].used) { slot = (int)i; break; }
        if (slot >= 0) {
            uint64_t lat = 1ull + (rain_sim_step_rng(&g_rain_sim_sched_rng) %
                 (((g_rain_sim_kinds & RAIN_SIM_NET) != 0u) ? 40ull : 12ull));
            Rain_SimUdpPkt *pk = &g_sim_udp_pkts[slot];
            pk->used = true; pk->delivered = false; pk->src_port = sp;
            strcpy(pk->ip, ip);
            pk->dst_port = dp;
            pk->deliver_at = rain_time_add(g_rain_sim_clock, (int64_t)lat);
            pk->seq = ++g_sim_pkt_seq; pk->len = buf->len;
            if (buf->len > 0u) memcpy(pk->data, buf->data, buf->len);
        }
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)buf->len };
}
RainRes_Unit_Int rain_sim_udp_set_timeout(const Rain_UdpSocket *u, int64_t ms) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    if (u->fd < 0 || u->fd >= 32 || !g_sim_udp[u->fd].used || ms < 0) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 }; }
    g_sim_udp[u->fd].timeout_ms = ms;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };
}
int rain_sim_udp_close(Rain_UdpSocket u) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    if (u.fd >= 0 && u.fd < 32 && g_sim_udp[u.fd].used) {
        uint16_t p = g_sim_udp[u.fd].port;
        g_sim_udp[u.fd].closed = true; g_sim_udp[u.fd].used = false;
        for (uint32_t i = 0u; i < 128u; i++)
            if (g_sim_udp_pkts[i].used && g_sim_udp_pkts[i].dst_port == p &&
                rain_sim_covers(g_sim_udp[u.fd].ip, g_sim_udp_pkts[i].ip))
                g_sim_udp_pkts[i].used = false;
        rain_sim_wake_fd_locked(SIM_TS_WAIT_UDP_RECV, u.fd);
    }
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;
}
RainRes_UdpPacket_Int rain_sim_udp_recv_from_buf(const Rain_UdpSocket *u, Rain_ByteBuf *buf,
    int64_t max_b) {
    if (max_b <= 0 || max_b > 65535 || u->fd < 0 || u->fd >= 32)
        return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 1 };
    if (!rain_buf_grow(buf, (uint32_t)max_b))
        return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 2 };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int me = rain_sim_ensure_main_locked();
    int64_t start_c = g_rain_sim_clock;
    for (;;) {
        rain_sim_net_deliver_locked();
        if (!g_sim_udp[u->fd].used || g_sim_udp[u->fd].closed) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 1 }; }
        uint16_t myp = g_sim_udp[u->fd].port; int best = -1;
        for (uint32_t i = 0u; i < 128u; i++) {
            Rain_SimUdpPkt *pk = &g_sim_udp_pkts[i];
            if (!pk->used || !pk->delivered || pk->dst_port != myp ||
                !rain_sim_covers(g_sim_udp[u->fd].ip, pk->ip)) continue;
            if (best < 0 || pk->deliver_at < g_sim_udp_pkts[best].deliver_at ||
                (pk->deliver_at == g_sim_udp_pkts[best].deliver_at &&
                 pk->seq < g_sim_udp_pkts[best].seq)) best = (int)i;
        }
        if (best >= 0) {
            uint32_t plen = g_sim_udp_pkts[best].len;
            uint32_t take = plen < (uint32_t)max_b ? plen : (uint32_t)max_b;
            uint16_t sp = g_sim_udp_pkts[best].src_port;
            if (take) memcpy(buf->data + buf->len, g_sim_udp_pkts[best].data, take);
            buf->len += take;
            g_sim_udp_pkts[best].used = false;
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            rain_sim_sched_yield();
            return (RainRes_UdpPacket_Int){ .is_ok = true,
                .ok = { .port = (int64_t)sp, .len = (int64_t)take } };
        }
        int64_t tms = g_sim_udp[u->fd].timeout_ms; int64_t dl = 0LL;
        if (tms > 0LL && __builtin_add_overflow(start_c, tms, &dl)) dl = INT64_MAX;
        if (dl > 0LL && g_rain_sim_clock >= dl) {
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 12 }; }
        g_sim_tasks[me].state = SIM_TS_WAIT_UDP_RECV;
        g_sim_tasks[me].wait_fd = u->fd; g_sim_tasks[me].wait_deadline = dl;
        rain_sim_dispatch_locked(me);
    }
}
#endif
typedef int rain_rt_sim_unit_t;
