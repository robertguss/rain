#include "rainc.h"

static void emit_sim_mask_helpers(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static void rain_sim_parse_mask(const char *m) {\n");
    fprintf(o, "    memset(g_rain_sim_mask, 0, sizeof(g_rain_sim_mask));\n");
    fprintf(o, "    if (!m) return;\n");
    fprintf(o, "    if (m[0] == '0' && (m[1] == 'x' || m[1] == 'X')) m += 2;\n");
    fprintf(o, "    size_t len = strlen(m);\n");
    fprintf(o, "    for (size_t i = 0u; i < len && i < 1024u; i++) {\n");
    fprintf(o, "        char c = m[len - 1u - i]; uint64_t v = 0ull;\n");
    fprintf(o, "        if (c >= '0' && c <= '9') v = (uint64_t)(c - '0');\n");
    fprintf(o, "        else if (c >= 'a' && c <= 'f') v = (uint64_t)(c - 'a' + 10);\n");
    fprintf(o, "        else if (c >= 'A' && c <= 'F') v = (uint64_t)(c - 'A' + 10);\n");
    fprintf(o, "        else continue;\n");
    fprintf(o, "        g_rain_sim_mask[i / 16u] |= (v << ((i %% 16u) * 4u));\n    }\n}\n");
    fprintf(o, "static void rain_sim_fprint_mask(FILE *fp, const uint64_t w[64]) {\n");
    fprintf(o, "    int hi = 63;\n");
    fprintf(o, "    while (hi > 0 && w[hi] == 0ull) hi--;\n");
    fprintf(o, "    fprintf(fp, \"0x%%llx\", (unsigned long long)w[hi]);\n");
    fprintf(o, "    for (int k = hi - 1; k >= 0; k--)\n");
    fprintf(o, "        fprintf(fp, \"%%016llx\", (unsigned long long)w[k]);\n}\n");
}

static void emit_scope_storage(FILE *o);

static void emit_sim_globals_and_init(FILE *o) {
    assert(o != NULL);
    fputs("static inline uint64_t rain_sim_step_rng(uint64_t *st) {\n"
          "    uint64_t z = (*st += 0x9e3779b97f4a7c15ull);\n"
          "    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;\n"
          "    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;\n"
          "    return z ^ (z >> 31);\n}\n", o);
    fprintf(o, "\nenum { RAIN_SIM_NET = 1u, RAIN_SIM_FILES = 2u, RAIN_SIM_CLOCK = 4u, "
               "RAIN_SIM_OOM = 8u, RAIN_SIM_SCHED = 16u, RAIN_SIM_CRASH = 32u, "
               "RAIN_SIM_EV_MAX = 4096u, RAIN_SIM_TASK_MAX = 4096u, "
               "RAIN_SIM_WAIT_MAX = 64u };\n");
    emit_scope_storage(o);
    fprintf(o, "#ifdef RAIN_SIM_MODE\n");
    fprintf(o, "__attribute__((weak)) pthread_mutex_t g_rain_sim_mu = "
               "PTHREAD_MUTEX_INITIALIZER;\n");
    fprintf(o, "__attribute__((weak)) bool g_rain_sim_inited = false;\n");
    fprintf(o, "__attribute__((weak)) bool g_rain_sim_deadlock = false;\n");
    fprintf(o, "__attribute__((weak)) uint64_t g_rain_sim_seed = 1ull;\n");
    fputs("__attribute__((weak)) uint64_t g_rain_sim_ent_st = 0ull;\n", o);
    fprintf(o, "__attribute__((weak)) uint64_t g_rain_sim_fault_rng = 0x9e3779b97f4a7c15ull;\n");
    fprintf(o, "__attribute__((weak)) uint64_t g_rain_sim_sched_rng = 0xbf58476d1ce4e5b9ull;\n");
    fprintf(o, "__attribute__((weak)) uint32_t g_rain_sim_kinds = 0u;\n");
    fputs("__attribute__((weak)) _Atomic uint32_t g_rain_sim_fired_kinds = 0u;\n", o);
    fprintf(o, "__attribute__((weak)) uint32_t g_rain_sim_rate = 20u;\n");
    fprintf(o, "__attribute__((weak)) bool g_rain_sim_use_mask = false;\n");
    fprintf(o, "__attribute__((weak)) uint64_t g_rain_sim_mask[64];\n");
    fprintf(o, "__attribute__((weak)) uint32_t g_rain_sim_events = 0u;\n");
    fprintf(o, "__attribute__((weak)) uint64_t g_rain_sim_fired_mask[64];\n");
    fprintf(o, "__attribute__((weak)) uint32_t g_rain_sim_fired_cnt = 0u;\n");
    fprintf(o, "__attribute__((weak)) int64_t g_rain_sim_clock = 1000LL;\n");
    fprintf(o, "__attribute__((weak)) const char *g_rain_sim_ev_kind[RAIN_SIM_EV_MAX];\n");
    fprintf(o, "__attribute__((weak)) const char *g_rain_sim_ev_op[RAIN_SIM_EV_MAX];\n");
    emit_sim_mask_helpers(o);
    fprintf(o, "static void rain_sim_dump_trace(void) {\n");
    fprintf(o, "    fprintf(stderr, \"RAIN_SIM_TRACE:{\\\"events\\\":%%u,\\\"faults\\\":%%u,"
               "\\\"deadlock\\\":%%s,\\\"mask\\\":\\\"\", g_rain_sim_events, "
               "g_rain_sim_fired_cnt, g_rain_sim_deadlock ? \"true\" : \"false\");\n");
    fprintf(o, "    rain_sim_fprint_mask(stderr, g_rain_sim_fired_mask);\n");
    fprintf(o, "    fprintf(stderr, \"\\\",\\\"fired\\\":[\");\n");
    fprintf(o, "    bool first = true;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < RAIN_SIM_EV_MAX && i < g_rain_sim_events; i++) {\n");
    fprintf(o, "        if (((g_rain_sim_fired_mask[i / 64u] >> (i %% 64u)) & 1ull) != 0ull) {\n");
    fprintf(o, "            fprintf(stderr, \"%%s{\\\"event\\\":%%u,\\\"kind\\\":\\\"%%s\\\","
               "\\\"op\\\":\\\"%%s\\\"}\", first ? \"\" : \",\", i, "
               "g_rain_sim_ev_kind[i], g_rain_sim_ev_op[i]);\n");
    fprintf(o, "            first = false;\n        }\n    }\n");
    fprintf(o, "    fprintf(stderr, \"]}\\n\");\n}\n");
    fprintf(o, "static void rain_sim_init_locked(void) {\n");
    fprintf(o, "    if (g_rain_sim_inited) return;\n    g_rain_sim_inited = true;\n");
    fprintf(o, "    const char *s = getenv(\"RAIN_SIM_SEED\");\n");
    fprintf(o, "    uint64_t seed = (s && s[0]) ? (uint64_t)strtoull(s, NULL, 0) : 1ull;\n");
    fprintf(o, "    g_rain_sim_seed = seed;\n");
    fputs("    g_rain_sim_ent_st = seed ^ 0x5241494e563036ull;\n", o);
    fprintf(o, "    g_rain_sim_fault_rng = seed ^ 0x9e3779b97f4a7c15ull;\n");
    fprintf(o, "    g_rain_sim_sched_rng = seed ^ 0xbf58476d1ce4e5b9ull;\n");
    fprintf(o, "    const char *f = getenv(\"RAIN_SIM_FAULTS\");\n");
    fprintf(o, "    if (f) {\n");
    fprintf(o, "        if (strstr(f, \"net\")) g_rain_sim_kinds |= RAIN_SIM_NET;\n");
    fprintf(o, "        if (strstr(f, \"files\")) g_rain_sim_kinds |= RAIN_SIM_FILES;\n");
    fprintf(o, "        if (strstr(f, \"clock\")) g_rain_sim_kinds |= RAIN_SIM_CLOCK;\n");
    fprintf(o, "        if (strstr(f, \"oom\")) g_rain_sim_kinds |= RAIN_SIM_OOM;\n");
    fprintf(o, "        if (strstr(f, \"sched\")) g_rain_sim_kinds |= RAIN_SIM_SCHED;\n");
    fprintf(o, "        if (strstr(f, \"crash\")) g_rain_sim_kinds |= RAIN_SIM_CRASH;\n    }\n");
    fprintf(o, "    const char *r = getenv(\"RAIN_SIM_RATE\");\n");
    fprintf(o, "    if (r && r[0]) g_rain_sim_rate = (uint32_t)strtoul(r, NULL, 10);\n");
    fprintf(o, "    const char *m = getenv(\"RAIN_SIM_FAULT_MASK\");\n");
    fprintf(o, "    if (m && m[0]) { g_rain_sim_use_mask = true; rain_sim_parse_mask(m); }\n");
    fprintf(o, "    g_rain_sim_clock = 1000LL + (int64_t)(seed %% 10000ull);\n");
    fprintf(o, "    (void)atexit(rain_sim_dump_trace);\n}\n");
}

static void emit_sim_fault_and_clock(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline uint64_t rain_sim_hash_ev(uint64_t seed, uint32_t ev) {\n");
    fprintf(o, "    uint64_t z = seed ^ ((uint64_t)(ev + 1u) * 0x9e3779b97f4a7c15ull);\n");
    fprintf(o, "    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;\n");
    fprintf(o, "    z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;\n");
    fprintf(o, "    return z ^ (z >> 31);\n}\n");
    fprintf(o, "static inline bool rain_sim_fault_locked(uint32_t kind, "
               "const char *kn, const char *op) {\n");
    fprintf(o, "    rain_sim_init_locked();\n");
    fprintf(o, "    if ((g_rain_sim_kinds & kind) == 0u && "
               "(g_rain_sim_kinds != 0u || !g_rain_sim_use_mask)) return false;\n");
    fprintf(o, "    uint32_t ev = g_rain_sim_events++;\n");
    fprintf(o, "    bool fire = false;\n");
    fprintf(o, "    if (ev < RAIN_SIM_EV_MAX) {\n");
    fprintf(o, "        g_rain_sim_ev_kind[ev] = kn; g_rain_sim_ev_op[ev] = op;\n");
    fprintf(o, "        fire = g_rain_sim_use_mask\n");
    fprintf(o, "            ? (((g_rain_sim_mask[ev / 64u] >> (ev %% 64u)) & 1ull) != 0ull)\n");
    fprintf(o, "            : ((rain_sim_step_rng(&g_rain_sim_fault_rng) %% 100ull) < "
               "(uint64_t)g_rain_sim_rate);\n    }\n");
    fprintf(o, "    if (fire) {\n");
    fputs("        atomic_fetch_or(&g_rain_sim_fired_kinds, kind);\n", o);
    fprintf(o, "        g_rain_sim_fired_cnt += 1u;\n");
    fprintf(o, "        g_rain_sim_fired_mask[ev / 64u] |= (1ull << (ev %% 64u));\n    }\n");
    fprintf(o, "    return fire;\n}\n");
    fprintf(o, "static inline bool rain_sim_fault(uint32_t kind, "
               "const char *kn, const char *op) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    bool f = rain_sim_fault_locked(kind, kn, op);\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return f;\n}\n");
    fprintf(o, "static inline int64_t rain_sim_clock_now(void) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();\n");
    fprintf(o, "    int64_t step = 1LL + "
               "(int64_t)(rain_sim_step_rng(&g_rain_sim_sched_rng) %% 25ull);\n");
    fputs("    g_rain_sim_clock = rain_time_add(g_rain_sim_clock, step);\n", o);
    fprintf(o, "    if (rain_sim_fault_locked(RAIN_SIM_CLOCK, \"clock\", \"clock_jump\"))\n");
    fprintf(o, "        g_rain_sim_clock = rain_time_add(g_rain_sim_clock, 5000);\n");
    fprintf(o, "    int64_t t = g_rain_sim_clock;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return t;\n}\n");
}

static void emit_scope_storage(FILE *o) {
    fputs(
        "#ifndef RAIN_SIM_MODE\n"
        "struct Rain_ScopeTask {\n"
        "    Rain_ScopeTask *next; pthread_t thread; void *(*entry)(void *); void *arg;\n"
        "};\n"
        "static inline Rain_ScopeTask *rain_scope_add(Rain_Scope *group,\n"
        "        void *(*fn)(void *), const void *arg, size_t size) {\n"
        "    Rain_ScopeTask *task = malloc(sizeof(*task));\n"
        "    if (!task) abort();\n"
        "    *task = (Rain_ScopeTask){ .next = group->tasks, .entry = fn,\n"
        "                             .arg = rain_fiber_copy_arg(arg, size) };\n"
        "    group->tasks = task; return task;\n"
        "}\n"
        "static inline void rain_scope_collect(Rain_Scope *group) {\n"
        "    while (group->tasks) {\n"
        "        Rain_ScopeTask *task = group->tasks; group->tasks = task->next;\n"
        "        if (pthread_join(task->thread, NULL) != 0) abort();\n"
        "        free(task->arg); free(task);\n"
        "    }\n"
        "}\n"
        "#endif\n", o);
}

static void emit_sim_sched_storage(FILE *o) {
    fputs(
        "enum { SIM_TS_UNUSED, SIM_TS_READY, SIM_TS_RUNNING, SIM_TS_WAIT_COWN,\n"
        "       SIM_TS_WAIT_SCOPE, SIM_TS_WAIT_ACCEPT, SIM_TS_WAIT_RECV, SIM_TS_DONE,\n"
        "       SIM_TS_WAIT_UDP_RECV, SIM_TS_WAIT_TIMER, SIM_TS_WAIT_SIGNAL,\n"
        "       RAIN_SIM_STACK_REUSE = 16 };\n"
        "typedef struct {\n"
        "    int state, parent_id;\n"
        "    Rain_Scope *group, *joining;\n"
        "    Rain_FiberContext context; Rain_FiberStack stack; Rain_FiberLocals locals;\n"
        "    void *(*entry)(void *); void *arg;\n"
        "    Rain_CownHeader *wait_h[RAIN_SIM_WAIT_MAX];\n"
        "    uint64_t wait_v[RAIN_SIM_WAIT_MAX]; uint32_t wait_n;\n"
        "    int wait_fd; uint16_t bound_port; int64_t wait_deadline;\n"
        "} Rain_SimTask;\n"
        "__attribute__((weak)) Rain_SimTask g_sim_tasks[RAIN_SIM_TASK_MAX];\n"
        "__attribute__((weak)) uint32_t g_sim_high = 1u, g_sim_active_tasks;\n"
        "__attribute__((weak)) int g_sim_finished = -1;\n"
        "__attribute__((weak)) _Thread_local int g_sim_my_task = -1;\n"
        "__attribute__((weak)) Rain_FiberStack g_sim_spare[RAIN_SIM_STACK_REUSE];\n"
        "__attribute__((weak)) uint32_t g_sim_spare_count;\n"
        "static void rain_sim_net_deliver_locked(void);\n"
        "static int64_t rain_sim_net_next_ts_locked(void);\n"
        "static _Noreturn void rain_sim_task_entry(void);\n"
        "static void rain_sim_reap_stacks(void) {\n"
        "    while (g_sim_spare_count) rain_fiber_stack_unmap(&g_sim_spare[--g_sim_spare_"
        "count]);\n"
        "}\n"
        "static inline int rain_sim_ensure_main_locked(void) {\n"
        "    rain_sim_init_locked();\n"
        "    if (g_sim_my_task >= 0) return g_sim_my_task;\n"
        "    if (g_sim_tasks[0].state != SIM_TS_UNUSED) abort();\n"
        "    rain_fiber_root(&g_sim_tasks[0].context);\n"
        "    if (atexit(rain_sim_reap_stacks) != 0) abort();\n"
        "    g_sim_tasks[0].state = SIM_TS_RUNNING; g_sim_tasks[0].parent_id = -1;\n"
        "    g_sim_active_tasks = 1u; g_sim_my_task = 0;\n"
        "    return 0;\n"
        "}\n", o);
}

static void emit_sim_context_switch(FILE *o) {
    fputs(
        "static void rain_sim_reap_locked(void) {\n"
        "    if (g_sim_finished < 0) return;\n"
        "    Rain_SimTask *done = &g_sim_tasks[g_sim_finished];\n"
        "    rain_fiber_context_destroy(&done->context);\n"
        "    if (g_sim_spare_count < RAIN_SIM_STACK_REUSE)\n"
        "        g_sim_spare[g_sim_spare_count++] = done->stack;\n"
        "    else rain_fiber_stack_unmap(&done->stack);\n"
        "    memset(done, 0, sizeof(*done)); g_sim_finished = -1;\n"
        "    while (g_sim_high > 1 && g_sim_tasks[g_sim_high - 1u].state == SIM_TS_UNUSED)\n"
        "        g_sim_high--;\n"
        "}\n"
        "static void rain_sim_switch_locked(int prev, int next) {\n"
        "    Rain_SimTask *target = &g_sim_tasks[next];\n"
        "    if (next > 0 && !target->stack.mapping) {\n"
        "        if (g_sim_spare_count) target->stack = g_sim_spare[--g_sim_spare_count];\n"
        "        else if (!rain_fiber_stack_map(&target->stack)) abort();\n"
        "        rain_fiber_seed(&target->context, &target->stack, rain_sim_task_entry);\n"
        "    }\n"
        "    Rain_SimTask *caller = &g_sim_tasks[prev];\n"
        "    bool finishing = caller->state == SIM_TS_DONE;\n"
        "    if (finishing) g_sim_finished = prev;\n"
        "    g_sim_my_task = next;\n"
        "    g_rain_fiber_locals = next == 0 ? NULL : &target->locals;\n"
        "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
        "    rain_fiber_switch(&caller->context, &target->context, finishing);\n"
        "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n"
        "    rain_sim_reap_locked();\n"
        "}\n", o);
}

static void emit_sim_sched_dispatch(FILE *o) {
    emit_sim_sched_storage(o);
    emit_sim_context_switch(o);
    fputs(
        "static int rain_sim_pick_ready(uint32_t count) {\n"
        "    uint32_t pick = (g_rain_sim_kinds & RAIN_SIM_SCHED)\n"
        "        ? (uint32_t)(rain_sim_step_rng(&g_rain_sim_sched_rng) % count) : 0u;\n"
        "    for (uint32_t i = 0u; i < g_sim_high; i++) {\n"
        "        if (g_sim_tasks[i].state == SIM_TS_READY && pick-- == 0u) return (int)i;\n"
        "    }\n"
        "    abort();\n"
        "}\n"
        "static void rain_sim_dispatch_locked(int caller) {\n"
        "    for (;;) {\n"
        "        rain_sim_net_deliver_locked();\n"
        "        uint32_t ready = 0u; bool waiting = false;\n"
        "        for (uint32_t i = 0u; i < g_sim_high; i++) {\n"
        "            int state = g_sim_tasks[i].state;\n"
        "            if (state == SIM_TS_READY) ready++;\n"
        "            else if (state >= SIM_TS_WAIT_COWN && state != SIM_TS_DONE) waiting "
        "= true;\n"
        "        }\n"
        "        if (ready) {\n"
        "            int next = rain_sim_pick_ready(ready);\n"
        "            g_rain_sim_clock += g_rain_sim_clock < INT64_MAX;\n"
        "            g_sim_tasks[next].state = SIM_TS_RUNNING;\n"
        "            if (next != caller) rain_sim_switch_locked(caller, next);\n"
        "            return;\n"
        "        }\n"
        "        int64_t nt = rain_sim_net_next_ts_locked();\n"
        "        if (nt >= 0) {\n"
        "            if (nt > g_rain_sim_clock) g_rain_sim_clock = nt;\n"
        "            continue;\n"
        "        }\n"
        "        if (!waiting) return;\n"
        "        g_rain_sim_deadlock = true;\n"
        "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
        "        rain_sim_dump_trace();\n"
        "        (void)fflush(stdout); (void)fflush(stderr); _exit(99);\n"
        "    }\n"
        "}\n", o);
}

static void emit_sim_sched_ops(FILE *o) {
    fputs(
        "static _Noreturn void rain_sim_task_entry(void) {\n"
        "    int id = g_sim_my_task; Rain_SimTask *task = &g_sim_tasks[id];\n"
        "    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_reap_locked();\n"
        "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
        "    (void)task->entry(task->arg);\n"
        "    g_rain_fiber_locals = NULL;\n"
        "    rain_fiber_drop_locals(&task->locals); free(task->arg);\n"
        "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n"
        "    int par = task->parent_id;\n"
        "    task->state = SIM_TS_DONE; g_sim_active_tasks--;\n"
        "    if (--task->group->pending == 0u && g_sim_tasks[par].joining == task->group)\n"
        "        g_sim_tasks[par].state = SIM_TS_READY;\n"
        "    rain_sim_dispatch_locked(id); abort();\n"
        "}\n"
        "static inline void rain_spawn_launch(Rain_Scope *group, void *(*fn)(void *),\n"
        "                                     const void *arg, size_t size) {\n"
        "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n"
        "    int par = rain_sim_ensure_main_locked();\n"
        "    uint32_t slot = 1u;\n"
        "    while (slot < g_sim_high && g_sim_tasks[slot].state != SIM_TS_UNUSED) slot++;\n"
        "    if (slot == RAIN_SIM_TASK_MAX) abort();\n"
        "    if (slot == g_sim_high) g_sim_high++;\n"
        "    Rain_SimTask *task = &g_sim_tasks[slot];\n"
        "    task->state = SIM_TS_READY; task->parent_id = par;\n"
        "    task->bound_port = g_sim_tasks[par].bound_port;\n"
        "    task->group = group; task->entry = fn; task->arg = rain_fiber_copy_arg(arg, "
        "size);\n"
        "    g_sim_active_tasks++; group->pending++;\n"
        "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
        "}\n"
        "static inline void rain_scope_join(void *raw) {\n"
        "    Rain_Scope *group = raw;\n"
        "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n"
        "    if (group->pending > 0u) {\n"
        "        int par = rain_sim_ensure_main_locked();\n"
        "        g_sim_tasks[par].joining = group; g_sim_tasks[par].state = SIM_TS_WAIT_SCOPE;\n"
        "        rain_sim_dispatch_locked(par);\n"
        "        g_sim_tasks[par].joining = NULL;\n"
        "    }\n"
        "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
        "}\n", o);
}

static void emit_sim_sleep(FILE *o) {
    fputs("static inline void rain_sim_sleep_ms(int64_t ms) {\n"
          "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n"
          "    int me = rain_sim_ensure_main_locked();\n"
          "    g_sim_tasks[me].wait_deadline = rain_time_add(g_rain_sim_clock, ms);\n"
          "    g_sim_tasks[me].state = SIM_TS_WAIT_TIMER;\n"
          "    rain_sim_dispatch_locked(me);\n"
          "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
          "}\n", o);
}

static void emit_sim_signal(FILE *o) {
    fputs("static inline int64_t rain_sim_signal_now(void) {\n"
          "    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();\n"
          "    int64_t now = g_rain_sim_clock;\n"
          "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return now;\n"
          "}\n"
          "static inline void rain_sim_signal_wake(int channel) {\n"
          "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n"
          "    for (uint32_t i = 0u; i < g_sim_high; i++) {\n"
          "        Rain_SimTask *task = &g_sim_tasks[i];\n"
          "        if (task->state == SIM_TS_WAIT_SIGNAL && task->wait_fd == channel)\n"
          "            task->state = SIM_TS_READY;\n"
          "    }\n"
          "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
          "}\n"
          "static inline void rain_sim_signal_pause(int channel, int64_t until,\n"
          "                                        const _Atomic unsigned *pending) {\n"
          "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n"
          "    int me = rain_sim_ensure_main_locked();\n"
          "    if (atomic_load(pending) == 0u && (until < 0 || until > g_rain_sim_clock)) {\n"
          "        g_sim_tasks[me].wait_fd = channel;\n"
          "        g_sim_tasks[me].wait_deadline = until;\n"
          "        g_sim_tasks[me].state = SIM_TS_WAIT_SIGNAL;\n"
          "        rain_sim_dispatch_locked(me);\n"
          "    }\n"
          "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
          "}\n", o);
}

static void emit_sim_cown_and_non_sim(FILE *o) {
    assert(o != NULL);
    emit_sim_sleep(o);
    emit_sim_signal(o);
    fprintf(o, "static inline void rain_sim_sched_yield(void) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    int me = rain_sim_ensure_main_locked();\n");
    fprintf(o, "    if (g_sim_active_tasks > 1u) {\n");
    fprintf(o, "        g_sim_tasks[me].state = SIM_TS_READY;\n");
    fprintf(o, "        rain_sim_dispatch_locked(me);\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n}\n");
    fprintf(o, "static inline int rain_sim_yield(void) { rain_sim_sched_yield(); return 0; }\n");
    fprintf(o, "static inline bool rain_sim_is_active(void) { return true; }\n");
    fputs("static inline bool rain_sim_fault_fired(int64_t code) {\n", o);
    fputs("    unsigned k = code == 2 ? RAIN_SIM_OOM : code == 10 ? RAIN_SIM_FILES :\n", o);
    fputs("                 code == 11 ? RAIN_SIM_NET : 0u;\n", o);
    fputs("    return (atomic_load(&g_rain_sim_fired_kinds) & k) != 0u;\n}\n", o);
    fprintf(o, "static inline void rain_sim_cown_wake(void) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    for (uint32_t i = 0u; i < g_sim_high; i++) {\n");
    fprintf(o, "        if (g_sim_tasks[i].state != SIM_TS_WAIT_COWN) continue;\n");
    fprintf(o, "        for (uint32_t j = 0u; j < g_sim_tasks[i].wait_n; j++) {\n");
    fprintf(o, "            if (atomic_load(&g_sim_tasks[i].wait_h[j]->version) != "
               "g_sim_tasks[i].wait_v[j]) {\n");
    fprintf(o, "                g_sim_tasks[i].state = SIM_TS_READY; break;\n            }\n");
    fprintf(o, "        }\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n}\n");
    fprintf(o, "static inline void rain_sim_cown_wait("
               "Rain_CownHeader **ptrs, const uint64_t *snaps, uint32_t count) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    int me = rain_sim_ensure_main_locked();\n");
    fprintf(o, "    for (uint32_t i = 0u; i < count; i++) {\n");
    fprintf(o, "        if (atomic_load(&ptrs[i]->version) != snaps[i]) {\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu); return;\n        }\n");
    fprintf(o, "    }\n");
    fprintf(o, "    uint32_t n = count < RAIN_SIM_WAIT_MAX ? count : RAIN_SIM_WAIT_MAX;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < n; i++) {\n");
    fprintf(o, "        g_sim_tasks[me].wait_h[i] = ptrs[i];\n");
    fprintf(o, "        g_sim_tasks[me].wait_v[i] = snaps[i];\n    }\n");
    fprintf(o, "    g_sim_tasks[me].wait_n = n;\n");
    fprintf(o, "    g_sim_tasks[me].state = SIM_TS_WAIT_COWN;\n");
    fprintf(o, "    rain_sim_dispatch_locked(me);\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n}\n");
    fprintf(o, "#else\n");
    fprintf(o, "static inline bool rain_sim_fault(uint32_t k, const char *kn, const char *op) {\n");
    fprintf(o, "    (void)k; (void)kn; (void)op; return false;\n}\n");
    fprintf(o, "static inline void rain_sim_sched_yield(void) {}\n");
    fprintf(o, "static inline int rain_sim_yield(void) { return 0; }\n");
    fprintf(o, "static inline bool rain_sim_is_active(void) { return false; }\n");
    fputs("static inline bool rain_sim_fault_fired(int64_t code) {\n"
          "    (void)code; return false;\n}\n", o);
    fprintf(o, "static inline int rain_sim_net_partition(int64_t a, int64_t b) {\n");
    fprintf(o, "    (void)a; (void)b; return 0;\n}\n");
    fprintf(o, "static inline int rain_sim_net_heal(void) { return 0; }\n");
    fprintf(o, "static inline int rain_sim_crash_recover(void) { return 0; }\n");
    fputs("static void *rain_scope_entry(void *raw) {\n"
          "    Rain_ScopeTask *task = raw; return task->entry(task->arg);\n"
          "}\n"
          "static inline void rain_spawn_launch(Rain_Scope *group, void *(*fn)(void *),\n"
          "                                     const void *arg, size_t size) {\n"
          "    if (group->fibers) { rain_fiber_submit(group, fn, arg, size); return; }\n"
          "    Rain_ScopeTask *task = rain_scope_add(group, fn, arg, size);\n"
          "    if (pthread_create(&task->thread, NULL, rain_scope_entry, task) != 0) abort();\n"
          "}\n"
          "static inline void rain_scope_join(void *raw) {\n"
          "    Rain_Scope *group = raw;\n"
          "    if (group->fibers) rain_fiber_join(group); else rain_scope_collect(group);\n"
          "}\n", o);
    fprintf(o, "#endif\n\n");
}

void emit_sim_core_runtime(FILE *o) {
    assert(o != NULL);
    emit_sim_globals_and_init(o);
    emit_sim_fault_and_clock(o);
    emit_sim_sched_dispatch(o);
    emit_sim_sched_ops(o);
    emit_sim_cown_and_non_sim(o);
}

static void emit_sim_vfs_rw(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline bool rain_sim_path_eq(const uint8_t *a, uint32_t al, "
               "const Rain_Bytes *b) {\n");
    fprintf(o, "    uint32_t bl = rain_bytes_raw_len(b);\n");
    fprintf(o, "    return al != 0u && al == bl && memcmp(a, rain_bytes_ptr(b), al) == 0;\n}\n");
    fprintf(o, "static inline void rain_sim_path_set(uint8_t dst[1024], uint32_t *dlen, "
               "const Rain_Bytes *src) {\n");
    fprintf(o, "    uint32_t n = rain_bytes_raw_len(src); assert(n > 0u && n <= 1024u);\n");
    fprintf(o, "    if (n > 0u) memcpy(dst, rain_bytes_ptr(src), n); *dlen = n;\n}\n");
    fprintf(o, "enum { RAIN_SIM_FILE_MAX = 65536u };\n");
    fprintf(o, "typedef struct { uint8_t path[1024]; uint32_t path_len; "
               "uint8_t pending[RAIN_SIM_FILE_MAX]; uint32_t plen;\n");
    fprintf(o, "    uint8_t durable[RAIN_SIM_FILE_MAX]; uint32_t dlen; bool has_dur; "
               "bool dirty; bool used; uint32_t refs; int64_t tick, durable_tick;\n");
    fprintf(o, "} Rain_SimFile;\n__attribute__((weak)) Rain_SimFile g_rain_sim_files[32];\n");
    fprintf(o, "static inline RainRes_Int_Int rain_sim_vfs_write("
               "const Rain_Bytes *path, const uint8_t *buf, uint32_t len) {\n");
    fprintf(o, "    if (len > RAIN_SIM_FILE_MAX)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fputs("    if (!rain_vdir_file_ok(path, true, false)) {\n"
          "        pthread_mutex_unlock(&g_rain_sim_mu);\n"
          "        return (RainRes_Int_Int){ .err = 1 }; }\n", o);
    fprintf(o, "    uint32_t n = len;\n");
    fprintf(o, "    int slot = -1;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (g_rain_sim_files[i].used && "
               "rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len, path)) "
               "{ slot = (int)i; break; }\n");
    fprintf(o, "        if (!g_rain_sim_files[i].used && slot < 0) slot = (int)i;\n    }\n");
    fprintf(o, "    if (slot < 0) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    Rain_SimFile *f = &g_rain_sim_files[slot];\n");
    fprintf(o, "    if (!f->used) {\n");
    fprintf(o, "        rain_vdir_note_parent(path, true); memset(f, 0, sizeof(*f));\n"
               "        rain_sim_path_set(f->path, &f->path_len, path);"
               " f->used = true;\n    }\n");
    fprintf(o, "    if (n > 0u) memcpy(f->pending, buf, n);\n");
    fprintf(o, "    f->plen = n; f->dirty = true; f->tick = g_rain_sim_clock;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n };\n}\n");
    fprintf(o, "static inline int64_t rain_sim_vfs_read("
               "const Rain_Bytes *path, uint8_t *out, uint32_t cap) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (g_rain_sim_files[i].used && "
               "rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len, path)) "
               "{\n");
    fprintf(o, "            uint32_t n = g_rain_sim_files[i].plen > cap ? cap "
               ": g_rain_sim_files[i].plen;\n");
    fprintf(o, "            if (n > 0u) memcpy(out, g_rain_sim_files[i].pending, n);\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu); return (int64_t)n;\n"
               "        }\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return -1;\n}\n");
}

static void emit_sim_vfs_sync_crash(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Unit_Int rain_sim_vfs_sync(const Rain_Bytes *path) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        Rain_SimFile *f = &g_rain_sim_files[i];\n");
    fprintf(o, "        if (f->used && rain_sim_path_eq(f->path, f->path_len, path)) {\n");
    fprintf(o, "            if (f->plen > 0u) memcpy(f->durable, f->pending, f->plen);\n");
    fprintf(o, "            f->dlen = f->plen; f->durable_tick = f->tick;\n"
               "            f->has_dur = true; f->dirty = false;\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n        }\n");
    fprintf(o, "    }\n    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n}\n");
    fprintf(o, "typedef struct { bool used; int token; int fslot; int mode; uint32_t off; } "
               "Rain_SimOpenFile;\n__attribute__((weak)) Rain_SimOpenFile "
               "g_sim_open_files[32];\n");
    fputs(
        "static Rain_SimOpenFile *rain_sim_file_lookup(int token) {\n"
        "    if (token < 0) return NULL;\n"
        "    Rain_SimOpenFile *of = &g_sim_open_files[(uint32_t)token % 32u];\n"
        "    return of->used && of->token == token ? of : NULL;\n"
        "}\n", o);
    fputs(
        "static void rain_sim_file_unlink(Rain_SimFile *f) {\n"
        "    f->path_len = 0u;\n"
        "    f->used = f->refs != 0u;\n"
        "}\n", o);
    fprintf(o, "static inline int rain_sim_crash_recover(void) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu); rain_sim_init_locked();\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        Rain_SimFile *f = &g_rain_sim_files[i];\n");
    fputs(
        "        g_sim_open_files[i].used = false;\n"
        "        f->refs = 0u;\n"
        "        if (f->path_len == 0u) f->used = false;\n", o);
    fprintf(o, "        if (!f->used || !f->dirty) continue;\n");
    fprintf(o, "        bool can_tear = (!f->has_dur && f->plen > 1u) ||\n");
    fprintf(o, "            (f->has_dur && f->plen > f->dlen + 1u &&\n");
    fprintf(o, "             (f->dlen == 0u || memcmp(f->pending, f->durable, f->dlen) == 0));\n");
    fprintf(o, "        uint32_t ev_idx = g_rain_sim_events;\n");
    fprintf(o, "        if (can_tear && rain_sim_fault_locked(RAIN_SIM_CRASH, \"crash\", "
               "\"torn_write\")) {\n");
    fprintf(o, "            uint32_t lo = f->has_dur ? (f->dlen + 1u) : 1u;\n");
    fprintf(o, "            uint32_t span = f->plen - lo;\n");
    fprintf(o, "            uint32_t cut = lo + (uint32_t)(rain_sim_hash_ev("
               "g_rain_sim_seed, ev_idx) %% (uint64_t)span);\n");
    fprintf(o, "            memcpy(f->durable, f->pending, cut);\n");
    fprintf(o, "            f->plen = cut; f->dlen = cut; f->durable_tick = f->tick;\n");
    fprintf(o, "            f->has_dur = true; f->dirty = false;\n");
    fprintf(o, "        } else if (f->has_dur) {\n");
    fprintf(o, "            if (f->dlen > 0u) memcpy(f->pending, f->durable, f->dlen);\n");
    fprintf(o, "            f->plen = f->dlen; f->tick = f->durable_tick; f->dirty = false;\n");
    fprintf(o, "        } else { f->used = false; f->plen = 0u; f->dirty = false; }\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;\n}\n");
}

static void emit_sim_vfs_ext(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Int_Int rain_sim_vfs_append("
               "const Rain_Bytes *path, const uint8_t *buf, uint32_t len) {\n");
    fputs("    if (len > RAIN_SIM_FILE_MAX) return (RainRes_Int_Int){ .err = 2 };\n", o);
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fputs("    if (!rain_vdir_file_ok(path, true, false)) {\n"
          "        pthread_mutex_unlock(&g_rain_sim_mu);\n"
          "        return (RainRes_Int_Int){ .err = 1 }; }\n", o);
    fprintf(o, "    int slot = -1;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (g_rain_sim_files[i].used && "
               "rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len, path)) "
               "{ slot = (int)i; break; }\n");
    fprintf(o, "        if (!g_rain_sim_files[i].used && slot < 0) slot = (int)i;\n    }\n");
    fprintf(o, "    if (slot < 0) { (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 }; }\n");
    fprintf(o, "    Rain_SimFile *f = &g_rain_sim_files[slot];\n");
    fprintf(o, "    if (!f->used) { rain_vdir_note_parent(path, true); memset(f, 0, sizeof(*f)); "
               "rain_sim_path_set(f->path, &f->path_len, path); f->used = true; }\n");
    fprintf(o, "    if ((uint64_t)f->plen + (uint64_t)len > (uint64_t)RAIN_SIM_FILE_MAX) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 }; }\n");
    fprintf(o, "    if (len > 0u) memcpy(f->pending + f->plen, buf, len);\n");
    fprintf(o, "    f->plen += len; f->dirty = true; f->tick = g_rain_sim_clock;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)len };\n}\n");
}

static void emit_sim_vfs_names(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Unit_Int rain_sim_vfs_rename("
               "const Rain_Bytes *oldp, const Rain_Bytes *newp) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fputs("    if (!rain_vdir_file_ok(newp, true, false)) {\n"
          "        pthread_mutex_unlock(&g_rain_sim_mu);\n"
          "        return (RainRes_Unit_Int){ .err = 1 }; }\n", o);
    fprintf(o, "    int src = -1; int dst = -1;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (!g_rain_sim_files[i].used) continue;\n");
    fprintf(o, "        if (rain_sim_path_eq(g_rain_sim_files[i].path, "
               "g_rain_sim_files[i].path_len, oldp)) src = (int)i;\n");
    fprintf(o, "        if (rain_sim_path_eq(g_rain_sim_files[i].path, "
               "g_rain_sim_files[i].path_len, newp)) dst = (int)i;\n");
    fprintf(o, "    }\n");
    fprintf(o, "    if (src < 0) { (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    if (dst >= 0 && dst != src) {\n");
    fprintf(o, "        Rain_SimFile *sf = &g_rain_sim_files[src];\n");
    fprintf(o, "        Rain_SimFile *df = &g_rain_sim_files[dst];\n");
    fprintf(o, "        if ((!sf->has_dur || sf->dirty) && df->has_dur) {\n");
    fprintf(o, "            if (df->dlen > 0u) memcpy(sf->durable, df->durable, df->dlen);\n");
    fprintf(o, "            sf->dlen = df->dlen; sf->durable_tick = df->durable_tick;\n"
               "            sf->has_dur = true; sf->dirty = true;\n");
    fprintf(o, "        }\n        rain_sim_file_unlink(df);\n    }\n");
    fputs("    if (src != dst) {\n"
          "        rain_vdir_note_parent(oldp, true); rain_vdir_note_parent(newp, true);\n"
          "    }\n", o);
    fprintf(o, "    rain_sim_path_set(g_rain_sim_files[src].path, "
               "&g_rain_sim_files[src].path_len, newp);\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_sim_vfs_remove(const Rain_Bytes *path) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (g_rain_sim_files[i].used && "
               "rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len, path)) "
               "{\n");
    fprintf(o, "            rain_vdir_note_parent(path, true);\n"
               "            rain_sim_file_unlink(&g_rain_sim_files[i]);\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n        }\n");
    fprintf(o, "    }\n    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n}\n");
    fprintf(o, "static inline bool rain_sim_vfs_exists(const Rain_Bytes *path) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    bool ok = false;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (g_rain_sim_files[i].used && "
               "rain_sim_path_eq(g_rain_sim_files[i].path, g_rain_sim_files[i].path_len, path)) "
               "{ ok = true; break; }\n");
    fprintf(o, "    }\n    (void)pthread_mutex_unlock(&g_rain_sim_mu); return ok;\n}\n");
}

static void emit_sim_net_state(FILE *o) {
    assert(o != NULL);
    fprintf(o, "enum { RAIN_SIM_LST_MAX = 32u, RAIN_SIM_STR_MAX = 256u, "
               "RAIN_SIM_PKT_MAX = 256u, RAIN_SIM_PART_MAX = 32u, "
               "RAIN_SIM_RX_MAX = 65536u };\n");
    fprintf(o, "typedef struct { bool used; bool closed; uint16_t port; "
               "char ip[64]; int backlog[32]; uint32_t bh; uint32_t bt; } Rain_SimListener;\n");
    fprintf(o, "typedef struct { bool used; bool closed; bool peer_closed; bool peer_reset; "
               "int peer; uint16_t src_port; uint16_t dst_port; int64_t last_ts; "
               "int64_t timeout_ms; uint8_t rx[RAIN_SIM_RX_MAX]; uint32_t rxh; uint32_t rxl; "
               "} Rain_SimStream;\n");
    fprintf(o, "typedef struct { bool used; bool is_eof; int dst; uint16_t src_port; "
               "uint16_t dst_port; int64_t deliver_at; uint64_t seq; uint32_t len; "
               "uint8_t data[1024]; } Rain_SimPkt;\n");
    fprintf(o, "typedef struct { uint16_t a; uint16_t b; } Rain_SimPart;\n");
    fprintf(o, "__attribute__((weak)) Rain_SimListener g_sim_lst[RAIN_SIM_LST_MAX];\n");
    fprintf(o, "__attribute__((weak)) Rain_SimStream g_sim_str[RAIN_SIM_STR_MAX];\n");
    fprintf(o, "__attribute__((weak)) Rain_SimPkt g_sim_pkts[RAIN_SIM_PKT_MAX];\n");
    fprintf(o, "__attribute__((weak)) uint64_t g_sim_pkt_seq = 0ull;\n");
    fprintf(o, "__attribute__((weak)) Rain_SimPart g_sim_parts[RAIN_SIM_PART_MAX];\n");
    fprintf(o, "__attribute__((weak)) uint32_t g_sim_part_cnt = 0u;\n");
    fprintf(o, "typedef struct { bool used; bool closed; uint16_t port; char ip[64]; "
               "int64_t timeout_ms; } "
               "Rain_SimUdpSock;\n");
    fprintf(o, "typedef struct { bool used; bool delivered; char ip[64]; "
               "uint16_t src_port; uint16_t dst_port;"
               " int64_t deliver_at; uint64_t seq; uint32_t len; "
               "uint8_t data[RAIN_UDP_PAYLOAD_MAX]; } Rain_SimUdpPkt;\n");
    fprintf(o, "__attribute__((weak)) Rain_SimUdpSock g_sim_udp[32];\n");
    fprintf(o, "__attribute__((weak)) Rain_SimUdpPkt g_sim_udp_pkts[128];\n");
    fprintf(o, "__attribute__((weak)) uint16_t g_sim_next_port = 10000u;\n");
    fprintf(o, "static bool rain_sim_is_part_locked(uint16_t src, uint16_t dst) {\n");
    fprintf(o, "    for (uint32_t i = 0u; i < g_sim_part_cnt; i++) {\n");
    fprintf(o, "        uint16_t a = g_sim_parts[i].a; uint16_t b = g_sim_parts[i].b;\n");
    fprintf(o, "        if (a == src && b == dst) return true;\n");
    fprintf(o, "        if (a == 0u && b == dst) return true;\n");
    fprintf(o, "        if (a == src && b == 0u) return true;\n");
    fprintf(o, "        if (a == b && a != 0u && (src == a || dst == a)) return true;\n    }\n");
    fprintf(o, "    return false;\n}\n");
    fprintf(o, "static inline int rain_sim_net_partition(int64_t a, int64_t b) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    if (g_sim_part_cnt < RAIN_SIM_PART_MAX) {\n");
    fprintf(o, "        g_sim_parts[g_sim_part_cnt++] = "
               "(Rain_SimPart){ (uint16_t)a, (uint16_t)b };\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;\n}\n");
    fprintf(o, "static inline int rain_sim_net_heal(void) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu); g_sim_part_cnt = 0u;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;\n}\n");
    fprintf(o, "static inline RainRes_Bytes_Int rain_sim_loopback_echo(const Rain_Bytes *in) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    int me = rain_sim_ensure_main_locked();\n");
    fprintf(o, "    uint16_t p = g_sim_tasks[me].bound_port;\n");
    fprintf(o, "    bool part = rain_sim_is_part_locked(p, p);\n");
    fprintf(o, "    g_rain_sim_clock += g_rain_sim_clock < INT64_MAX;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();\n");
    fprintf(o, "    if (part) return (RainRes_Bytes_Int){ .is_ok = false, .err = 11 };\n");
    fprintf(o, "    Rain_Bytes cp; if (!rain_clone_try_Bytes(in, &cp))\n");
    fprintf(o, "        return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    return (RainRes_Bytes_Int){ .is_ok = true, .ok = cp };\n}\n");
}

static void emit_sim_net_deliver(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static void rain_sim_udp_deliver_locked(void);\n");
    fprintf(o, "static int64_t rain_sim_udp_next_ts_locked(void);\n");
    fprintf(o, "static void rain_sim_wake_fd_locked(int st_kind, int fd) {\n");
    fprintf(o, "    for (uint32_t i = 0u; i < g_sim_high; i++) {\n");
    fprintf(o, "        if (g_sim_tasks[i].state == st_kind && g_sim_tasks[i].wait_fd == fd)\n");
    fprintf(o, "            g_sim_tasks[i].state = SIM_TS_READY;\n    }\n}\n");
    fprintf(o, "static bool rain_sim_pkt_can_deliver(const Rain_SimPkt *p) {\n");
    fprintf(o, "    if (!p->used) return false;\n");
    fprintf(o, "    if (p->dst < 0 || p->dst >= (int)RAIN_SIM_STR_MAX) return true;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < RAIN_SIM_PKT_MAX; i++) {\n");
    fprintf(o, "        if (g_sim_pkts[i].used && g_sim_pkts[i].dst == p->dst && "
               "g_sim_pkts[i].seq < p->seq) return false;\n    }\n");
    fprintf(o, "    const Rain_SimStream *s = &g_sim_str[p->dst];\n");
    fprintf(o, "    if (!s->used || s->closed || p->is_eof) return true;\n");
    fprintf(o, "    if (rain_sim_is_part_locked(p->src_port, p->dst_port)) return true;\n");
    fprintf(o, "    return s->rxl + p->len <= RAIN_SIM_RX_MAX;\n}\n");
    fprintf(o, "static void rain_sim_net_deliver_locked(void) {\n");
    fprintf(o, "    for (uint32_t step = 0u; step < RAIN_SIM_PKT_MAX; step++) {\n");
    fprintf(o, "        int best = -1;\n");
    fprintf(o, "        for (uint32_t i = 0u; i < RAIN_SIM_PKT_MAX; i++) {\n");
    fprintf(o, "            Rain_SimPkt *c = &g_sim_pkts[i];\n");
    fprintf(o, "            if (!rain_sim_pkt_can_deliver(c) || "
               "c->deliver_at > g_rain_sim_clock)\n");
    fprintf(o, "                continue;\n");
    fprintf(o, "            if (best < 0 || c->deliver_at < g_sim_pkts[best].deliver_at ||\n");
    fprintf(o, "                (c->deliver_at == g_sim_pkts[best].deliver_at && "
               "c->seq < g_sim_pkts[best].seq)) best = (int)i;\n        }\n");
    fprintf(o, "        if (best < 0) break;\n");
    fprintf(o, "        Rain_SimPkt *p = &g_sim_pkts[best]; p->used = false;\n");
    fprintf(o, "        if (p->dst < 0 || p->dst >= (int)RAIN_SIM_STR_MAX) continue;\n");
    fprintf(o, "        Rain_SimStream *s = &g_sim_str[p->dst];\n");
    fprintf(o, "        if (!s->used) continue;\n");
    fprintf(o, "        if (rain_sim_is_part_locked(p->src_port, p->dst_port)) {\n");
    fprintf(o, "            s->peer_reset = true; rain_sim_wake_fd_locked(SIM_TS_WAIT_RECV, "
               "p->dst); continue;\n        }\n");
    fprintf(o, "        if (p->is_eof) { s->peer_closed = true; }\n");
    fprintf(o, "        else if (!s->closed) {\n");
    fprintf(o, "            for (uint32_t k = 0u; k < p->len; k++) {\n");
    fprintf(o, "                s->rx[(s->rxh + s->rxl) %% RAIN_SIM_RX_MAX] = p->data[k]; "
               "s->rxl += 1u;\n");
    fprintf(o, "            }\n        }\n");
    fprintf(o, "        rain_sim_wake_fd_locked(SIM_TS_WAIT_RECV, p->dst);\n    }\n");
    fprintf(o, "    for (uint32_t i = 0u; i < g_sim_high; i++) {\n");
    fprintf(o, "        if ((g_sim_tasks[i].state == SIM_TS_WAIT_RECV ||\n"
               "             g_sim_tasks[i].state == SIM_TS_WAIT_ACCEPT ||\n");
    fputs("             g_sim_tasks[i].state == SIM_TS_WAIT_UDP_RECV ||\n"
          "             g_sim_tasks[i].state == SIM_TS_WAIT_TIMER ||\n"
          "             g_sim_tasks[i].state == SIM_TS_WAIT_SIGNAL) &&\n", o);
    fprintf(o, "            g_sim_tasks[i].wait_deadline > 0LL &&\n");
    fprintf(o, "            g_rain_sim_clock >= g_sim_tasks[i].wait_deadline)\n");
    fprintf(o, "            g_sim_tasks[i].state = SIM_TS_READY;\n    }\n");
    fprintf(o, "    rain_sim_udp_deliver_locked();\n}\n");
    fprintf(o, "static int64_t rain_sim_net_next_ts_locked(void) {\n");
    fprintf(o, "    int64_t best = rain_sim_udp_next_ts_locked();\n");
    fprintf(o, "    for (uint32_t i = 0u; i < RAIN_SIM_PKT_MAX; i++) {\n");
    fprintf(o, "        if (rain_sim_pkt_can_deliver(&g_sim_pkts[i]) && "
               "(best < 0 || g_sim_pkts[i].deliver_at < best))\n");
    fprintf(o, "            best = g_sim_pkts[i].deliver_at;\n    }\n");
    fprintf(o, "    for (uint32_t i = 0u; i < g_sim_high; i++) {\n");
    fprintf(o, "        if ((g_sim_tasks[i].state == SIM_TS_WAIT_RECV ||\n"
               "             g_sim_tasks[i].state == SIM_TS_WAIT_ACCEPT ||\n");
    fputs("             g_sim_tasks[i].state == SIM_TS_WAIT_UDP_RECV ||\n"
          "             g_sim_tasks[i].state == SIM_TS_WAIT_TIMER ||\n"
          "             g_sim_tasks[i].state == SIM_TS_WAIT_SIGNAL) &&\n", o);
    fprintf(o, "            g_sim_tasks[i].wait_deadline > 0LL &&\n");
    fprintf(o, "            (best < 0 || g_sim_tasks[i].wait_deadline < best))\n");
    fprintf(o, "            best = g_sim_tasks[i].wait_deadline;\n    }\n    return best;\n}\n");
}

static void emit_sim_addr_match(FILE *o) {
    assert(o != NULL);
    fputs("static bool rain_sim_covers(const char *bound, const char *ip) {\n"
          "    if (strcmp(bound, ip) == 0) return true;\n"
          "    if (strcmp(ip, \"unix\") == 0) return false;\n"
          "    return strchr(ip, ':') ? strcmp(bound, \"::\") == 0\n"
          "                           : strcmp(bound, \"0.0.0.0\") == 0;\n}\n", o);
}

static void emit_sim_pick_port_fn(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static uint16_t rain_sim_pick_port_locked(void) {\n");
    fprintf(o, "    for (uint32_t k = 0u; k < 55000u; k++) {\n");
    fprintf(o, "        uint16_t cand = g_sim_next_port++;\n");
    fprintf(o, "        if (cand < 10000u) { cand = 10000u; g_sim_next_port = 10001u; }\n");
    fprintf(o, "        bool taken = false;\n");
    fprintf(o, "        for (uint32_t i = 0u; i < RAIN_SIM_LST_MAX; i++)\n");
    fprintf(o, "            if (g_sim_lst[i].used && !g_sim_lst[i].closed && "
               "g_sim_lst[i].port == cand) taken = true;\n");
    fprintf(o, "        for (uint32_t i = 0u; i < 32u; i++)\n");
    fprintf(o, "            if (g_sim_udp[i].used && !g_sim_udp[i].closed && "
               "g_sim_udp[i].port == cand) taken = true;\n");
    fprintf(o, "        if (!taken) return cand;\n    }\n    return 0u;\n}\n");
}

static void emit_sim_tcp_listen(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static int rain_sim_alloc_stream_locked(void) {\n");
    fprintf(o, "    for (uint32_t i = 0u; i < RAIN_SIM_STR_MAX; i++) {\n");
    fprintf(o, "        if (!g_sim_str[i].used) return (int)i;\n    }\n");
    fprintf(o, "    for (uint32_t i = 0u; i < RAIN_SIM_STR_MAX; i++) {\n");
    fprintf(o, "        if (g_sim_str[i].closed && "
               "(g_sim_str[i].peer_closed || g_sim_str[i].peer_reset)) {\n");
    fprintf(o, "            bool busy = false;\n");
    fprintf(o, "            int pr = g_sim_str[i].peer;\n");
    fprintf(o, "            if (pr >= 0 && pr < (int)RAIN_SIM_STR_MAX && g_sim_str[pr].used && "
               "!g_sim_str[pr].closed && g_sim_str[pr].peer == (int)i) busy = true;\n");
    fprintf(o, "            for (uint32_t p = 0u; !busy && p < RAIN_SIM_PKT_MAX; p++)\n");
    fprintf(o, "                if (g_sim_pkts[p].used && g_sim_pkts[p].dst == (int)i)\n");
    fprintf(o, "                    busy = true;\n");
    fprintf(o, "            if (!busy) { g_sim_str[i].used = false; return (int)i; }\n        }\n");
    fprintf(o, "    }\n    return -1;\n}\n");
    emit_sim_pick_port_fn(o);
    fprintf(o, "static inline RainRes_TcpListener_Int rain_sim_tcp_listen("
               "const char *ip, int64_t port) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    int me = rain_sim_ensure_main_locked();\n");
    fprintf(o, "    uint16_t p = (port == 0) ? rain_sim_pick_port_locked() : (uint16_t)port;\n");
    fprintf(o, "    if (p == 0u) { (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_TcpListener_Int){ .is_ok = false, .err = 2 }; }\n");
    fprintf(o, "    int slot = -1;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < RAIN_SIM_LST_MAX; i++) {\n");
    fprintf(o, "        if (g_sim_lst[i].used && !g_sim_lst[i].closed && "
               "g_sim_lst[i].port == p && "
               "(rain_sim_covers(g_sim_lst[i].ip, ip) || "
               "rain_sim_covers(ip, g_sim_lst[i].ip))) {\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_TcpListener_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "        }\n");
    fprintf(o, "        if (!g_sim_lst[i].used && slot < 0) slot = (int)i;\n    }\n");
    fprintf(o, "    if (slot < 0) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_TcpListener_Int){ .is_ok = false, .err = 1 };\n    }\n");
    fprintf(o, "    memset(&g_sim_lst[slot], 0, sizeof(g_sim_lst[slot]));\n");
    fprintf(o, "    g_sim_lst[slot].used = true; g_sim_lst[slot].port = p;\n");
    fprintf(o, "    strcpy(g_sim_lst[slot].ip, ip);\n");
    fprintf(o, "    g_sim_tasks[me].bound_port = p;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_TcpListener_Int){ .is_ok = true, "
               ".ok = { .fd = slot, .port = p } };\n}\n");
}

static void emit_sim_tcp_accept(FILE *o) {
    fprintf(o, "static inline RainRes_TcpStream_Int rain_sim_tcp_accept_for("
               "const Rain_TcpListener *l, int64_t ms) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    int me = rain_sim_ensure_main_locked();\n");
    fputs("    int64_t until = ms < 0 ? -1 : rain_time_add(g_rain_sim_clock, ms);\n", o);
    fprintf(o, "    for (;;) {\n");
    fprintf(o, "        if (l->fd < 0 || l->fd >= (int)RAIN_SIM_LST_MAX || "
               "!g_sim_lst[l->fd].used || g_sim_lst[l->fd].closed) {\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_TcpStream_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "        }\n");
    fprintf(o, "        Rain_SimListener *ls = &g_sim_lst[l->fd];\n");
    fprintf(o, "        if (ls->bh != ls->bt) {\n");
    fprintf(o, "            int cfd = ls->backlog[ls->bh]; ls->bh = (ls->bh + 1u) %% 32u;\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            rain_sim_sched_yield();\n");
    fprintf(o, "            return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = cfd } };\n"
               "        }\n");
    fputs("        if (until >= 0 && until <= g_rain_sim_clock) {\n"
          "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
          "            return (RainRes_TcpStream_Int){ .err = 12 };\n"
          "        }\n"
          "        g_sim_tasks[me].state = SIM_TS_WAIT_ACCEPT;\n"
          "        g_sim_tasks[me].wait_deadline = until;\n", o);
    fprintf(o, "        g_sim_tasks[me].wait_fd = l->fd;\n");
    fprintf(o, "        rain_sim_dispatch_locked(me);\n    }\n}\n");
    fputs("static inline RainRes_TcpStream_Int rain_sim_tcp_accept(const Rain_TcpListener *l) {\n"
          "    return rain_sim_tcp_accept_for(l, -1);\n"
          "}\n", o);
}

static void emit_sim_tcp_connect_send(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_TcpStream_Int rain_sim_tcp_connect("
               "const char *ip, int64_t port) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    int me = rain_sim_ensure_main_locked();\n");
    fprintf(o, "    uint16_t sp = g_sim_tasks[me].bound_port; uint16_t dp = (uint16_t)port;\n");
    fprintf(o, "    if (rain_sim_is_part_locked(sp, dp)) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 11 };\n    }\n");
    fprintf(o, "    int lid = -1;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < RAIN_SIM_LST_MAX; i++) {\n");
    fprintf(o, "        if (g_sim_lst[i].used && !g_sim_lst[i].closed && "
               "g_sim_lst[i].port == dp && rain_sim_covers(g_sim_lst[i].ip, ip)) {\n"
               "            lid = (int)i; break; }\n    }\n");
    fprintf(o, "    if (lid >= 0 && ((g_sim_lst[lid].bt + 1u) %% 32u) == g_sim_lst[lid].bh) "
               "lid = -1;\n");
    fprintf(o, "    int c0 = (lid >= 0) ? rain_sim_alloc_stream_locked() : -1;\n");
    fputs("    if (c0 >= 0) {\n"
          "        memset(&g_sim_str[c0], 0, sizeof(g_sim_str[c0]));\n"
          "        g_sim_str[c0].used = true;\n"
          "    }\n", o);
    fprintf(o, "    int c1 = (c0 >= 0) ? rain_sim_alloc_stream_locked() : -1;\n");
    fprintf(o, "    if (c1 < 0) {\n");
    fprintf(o, "        if (c0 >= 0) g_sim_str[c0].used = false;\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_TcpStream_Int){ .is_ok = false, .err = 2 };\n    }\n");
    fprintf(o, "    memset(&g_sim_str[c1], 0, sizeof(g_sim_str[c1]));\n");
    fprintf(o, "    g_sim_str[c0].used = true; g_sim_str[c0].peer = c1;\n");
    fprintf(o, "    g_sim_str[c0].src_port = sp; g_sim_str[c0].dst_port = dp;\n");
    fprintf(o, "    g_sim_str[c1].used = true; g_sim_str[c1].peer = c0;\n");
    fprintf(o, "    g_sim_str[c1].src_port = dp; g_sim_str[c1].dst_port = sp;\n");
    fprintf(o, "    Rain_SimListener *ls = &g_sim_lst[lid];\n");
    fprintf(o, "    ls->backlog[ls->bt] = c1; ls->bt = (ls->bt + 1u) %% 32u;\n");
    fprintf(o, "    rain_sim_wake_fd_locked(SIM_TS_WAIT_ACCEPT, lid);\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();\n");
    fprintf(o, "    return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = c0 } };\n}\n");
    fprintf(o, "static bool rain_sim_enqueue_pkt_locked(Rain_SimStream *s, const uint8_t *p, "
               "uint32_t len, bool is_eof) {\n");
    fprintf(o, "    int slot = -1;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < RAIN_SIM_PKT_MAX; i++) {\n");
    fprintf(o, "        if (!g_sim_pkts[i].used) { slot = (int)i; break; }\n    }\n");
    fprintf(o, "    if (slot < 0) return false;\n");
    fprintf(o, "    uint64_t lat = 1ull + (rain_sim_step_rng(&g_rain_sim_sched_rng) %% "
               "(((g_rain_sim_kinds & RAIN_SIM_NET) != 0u) ? 40ull : 12ull));\n");
    fprintf(o, "    int64_t ts = rain_time_add(g_rain_sim_clock, (int64_t)lat);\n");
    fprintf(o, "    if (ts < s->last_ts) ts = s->last_ts;\n    s->last_ts = ts;\n");
    fprintf(o, "    Rain_SimPkt *pk = &g_sim_pkts[slot];\n");
    fprintf(o, "    pk->used = true; pk->is_eof = is_eof; pk->dst = s->peer;\n");
    fprintf(o, "    pk->src_port = s->src_port; pk->dst_port = s->dst_port;\n");
    fprintf(o, "    pk->deliver_at = ts; pk->seq = ++g_sim_pkt_seq; pk->len = len;\n");
    fprintf(o, "    if (len > 0u) memcpy(pk->data, p, len);\n    return true;\n}\n");
}

static void emit_sim_tcp_send_fn(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Int_Int rain_sim_tcp_send_raw("
               "int fd, const uint8_t *p, uint32_t len) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    (void)rain_sim_ensure_main_locked();\n");
    fprintf(o, "    if (fd < 0 || fd >= (int)RAIN_SIM_STR_MAX || !g_sim_str[fd].used || "
               "g_sim_str[fd].closed) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n    }\n");
    fprintf(o, "    Rain_SimStream *s = &g_sim_str[fd];\n");
    fprintf(o, "    if (rain_sim_is_part_locked(s->src_port, s->dst_port)) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 11 };\n    }\n");
    fprintf(o, "    uint32_t need = (len + 1023u) / 1024u; uint32_t free_n = 0u;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < RAIN_SIM_PKT_MAX; i++)\n");
    fprintf(o, "        if (!g_sim_pkts[i].used) free_n += 1u;\n");
    fprintf(o, "    if (free_n < need) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n    }\n");
    fprintf(o, "    uint32_t off = 0u;\n");
    fprintf(o, "    while (off < len) {\n");
    fprintf(o, "        uint32_t chunk = (len - off) > 1024u ? 1024u : (len - off);\n");
    fprintf(o, "        (void)rain_sim_enqueue_pkt_locked(s, p + off, chunk, false);\n");
    fprintf(o, "        off += chunk;\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)len };\n}\n");
}

static void emit_sim_tcp_recv(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Bytes_Int rain_sim_tcp_recv(const Rain_TcpStream *st) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    int me = rain_sim_ensure_main_locked();\n");
    fprintf(o, "    int64_t start_c = g_rain_sim_clock;\n");
    fprintf(o, "    for (;;) {\n");
    fprintf(o, "        rain_sim_net_deliver_locked();\n");
    fprintf(o, "        if (st->fd < 0 || st->fd >= (int)RAIN_SIM_STR_MAX || "
               "!g_sim_str[st->fd].used) {\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = false, .err = 1 };\n        }\n");
    fprintf(o, "        Rain_SimStream *s = &g_sim_str[st->fd];\n");
    fprintf(o, "        if (s->rxl > 0u) {\n");
    fputs(
        "            uint32_t n = s->rxl > 4096u ? 4096u : s->rxl;\n"
        "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
        "            Rain_Bytes out = {0};\n"
        "            if (!rain_bytes_reserve(&out, n))\n"
        "                return (RainRes_Bytes_Int){ .is_ok = false, .err = 2 };\n"
        "            (void)pthread_mutex_lock(&g_rain_sim_mu);\n"
        "            assert(s->rxl >= n);\n"
        "            uint8_t *dst = rain_bytes_mut_ptr(&out);\n"
        "            for (uint32_t k = 0; k < n; k++) {\n"
        "                dst[k] = s->rx[s->rxh];\n"
        "                s->rxh = (s->rxh + 1u) % RAIN_SIM_RX_MAX;\n"
        "            }\n"
        "            dst[n] = 0u;\n"
        "            if (out.tag == RAIN_BYTES_HEAP_TAG) out.u.heap.len = n;\n"
        "            else out.tag = (uint8_t)n;\n"
        "            s->rxl -= n; rain_sim_net_deliver_locked();\n"
        "            (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();\n", o);
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n        }\n");
    fprintf(o, "        if (s->peer_reset) {\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = false, .err = 11 };\n        }\n");
    fprintf(o, "        if (s->peer_closed) {\n");
    fprintf(o, "            Rain_Bytes out; memset(&out, 0, sizeof(out));\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };\n        }\n");
    fprintf(o, "        int64_t dl = 0LL;\n");
    fprintf(o, "        if (s->timeout_ms > 0LL && __builtin_add_overflow(start_c, "
               "s->timeout_ms, &dl)) dl = INT64_MAX;\n");
    fprintf(o, "        if (dl > 0LL && g_rain_sim_clock >= dl) {\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Bytes_Int){ .is_ok = false, .err = 12 };\n        }\n");
    fprintf(o, "        g_sim_tasks[me].state = SIM_TS_WAIT_RECV;\n");
    fprintf(o, "        g_sim_tasks[me].wait_fd = st->fd; g_sim_tasks[me].wait_deadline = dl;\n");
    fprintf(o, "        rain_sim_dispatch_locked(me);\n    }\n}\n");
}

static void emit_sim_tcp_close(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline int rain_sim_tcp_close_stream(Rain_TcpStream st) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    if (st.fd >= 0 && st.fd < (int)RAIN_SIM_STR_MAX && g_sim_str[st.fd].used) {\n");
    fprintf(o, "        Rain_SimStream *s = &g_sim_str[st.fd]; s->closed = true;\n");
    fprintf(o, "        if (!rain_sim_enqueue_pkt_locked(s, NULL, 0u, true)) {\n");
    fprintf(o, "            g_sim_str[s->peer].peer_closed = true;\n");
    fprintf(o, "            rain_sim_wake_fd_locked(SIM_TS_WAIT_RECV, s->peer);\n");
    fprintf(o, "        }\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;\n}\n");
    fprintf(o, "static inline int rain_sim_tcp_close_listener(Rain_TcpListener l) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    if (l.fd >= 0 && l.fd < (int)RAIN_SIM_LST_MAX && g_sim_lst[l.fd].used) {\n");
    fprintf(o, "        Rain_SimListener *ls = &g_sim_lst[l.fd];\n");
    fprintf(o, "        while (ls->bh != ls->bt) {\n");
    fprintf(o, "            int cfd = ls->backlog[ls->bh]; ls->bh = (ls->bh + 1u) %% 32u;\n");
    fprintf(o, "            if (cfd >= 0 && cfd < (int)RAIN_SIM_STR_MAX && "
               "g_sim_str[cfd].used) {\n");
    fprintf(o, "                int pr = g_sim_str[cfd].peer; g_sim_str[cfd].closed = true;\n");
    fprintf(o, "                if (pr >= 0 && pr < (int)RAIN_SIM_STR_MAX) {\n");
    fprintf(o, "                    g_sim_str[pr].peer_reset = true;\n");
    fprintf(o, "                    rain_sim_wake_fd_locked(SIM_TS_WAIT_RECV, pr);\n");
    fprintf(o, "                }\n            }\n        }\n");
    fprintf(o, "        ls->closed = true; ls->used = false;\n");
    fprintf(o, "        rain_sim_wake_fd_locked(SIM_TS_WAIT_ACCEPT, l.fd);\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;\n}\n");
}

static void emit_sim_tcp_recv_buf_fn(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline bool rain_buf_grow(Rain_ByteBuf *b, uint32_t add);\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_sim_tcp_set_timeout("
               "const Rain_TcpStream *st, int64_t ms) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    if (st->fd < 0 || st->fd >= (int)RAIN_SIM_STR_MAX || "
               "!g_sim_str[st->fd].used || ms < 0) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    g_sim_str[st->fd].timeout_ms = ms;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_sim_tcp_recv_buf("
               "const Rain_TcpStream *st, Rain_ByteBuf *buf, int64_t max_b) {\n");
    fprintf(o, "    if (max_b <= 0 || max_b > 16777216)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    int me = rain_sim_ensure_main_locked();\n");
    fprintf(o, "    int64_t start_c = g_rain_sim_clock;\n");
    fprintf(o, "    for (;;) {\n        rain_sim_net_deliver_locked();\n");
    fprintf(o, "        if (st->fd < 0 || st->fd >= (int)RAIN_SIM_STR_MAX || "
               "!g_sim_str[st->fd].used) {\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "        Rain_SimStream *s = &g_sim_str[st->fd];\n");
    fprintf(o, "        if (s->rxl > 0u) {\n");
    fprintf(o, "            uint32_t n = s->rxl > (uint32_t)max_b ? (uint32_t)max_b : s->rxl;\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            if (!rain_buf_grow(buf, n))\n");
    fprintf(o, "                return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "            (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "            s = &g_sim_str[st->fd];\n");
    fprintf(o, "            uint32_t take = s->rxl < n ? s->rxl : n;\n");
    fprintf(o, "            for (uint32_t k = 0u; k < take; k++) {\n");
    fprintf(o, "                buf->data[buf->len++] = s->rx[s->rxh];\n");
    fprintf(o, "                s->rxh = (s->rxh + 1u) %% RAIN_SIM_RX_MAX;\n            }\n");
    fprintf(o, "            s->rxl -= take; rain_sim_net_deliver_locked();\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)take }; }\n");
    fprintf(o, "        if (s->peer_reset) { (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 11 }; }\n");
    fprintf(o, "        if (s->peer_closed) { (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL }; }\n");
    fprintf(o, "        int64_t dl = 0LL;\n");
    fprintf(o, "        if (s->timeout_ms > 0LL && __builtin_add_overflow(start_c, "
               "s->timeout_ms, &dl)) dl = INT64_MAX;\n");
    fprintf(o, "        if (dl > 0LL && g_rain_sim_clock >= dl) {\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_Int_Int){ .is_ok = false, .err = 12 }; }\n");
    fprintf(o, "        g_sim_tasks[me].state = SIM_TS_WAIT_RECV;\n");
    fprintf(o, "        g_sim_tasks[me].wait_fd = st->fd; g_sim_tasks[me].wait_deadline = dl;\n");
    fprintf(o, "        rain_sim_dispatch_locked(me);\n    }\n}\n");
}

static void emit_sim_vfs_stream_open(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_File_Int rain_sim_file_open_impl("
               "const Rain_Bytes *path, int64_t mode, bool scoped) {\n");
    fprintf(o, "    if (mode < 0 || mode > 3)\n");
    fprintf(o, "        return (RainRes_File_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fputs(
        "    if (!rain_vdir_file_ok(path, true, scoped)) {\n"
        "        pthread_mutex_unlock(&g_rain_sim_mu); return (RainRes_File_Int){ .err = 1 }; }\n"
        "    int fd = -1;\n"
        "    for (int i = 0; i < 32; i++) {\n"
        "        if (!g_sim_open_files[i].used && g_sim_open_files[i].token <= INT32_MAX - 32) {\n"
        "            fd = i; break;\n"
        "        }\n"
        "    }\n"
        "    if (fd < 0) { (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
        "        return (RainRes_File_Int){ .is_ok = false, .err = 2 }; }\n", o);
    fprintf(o, "    int fslot = -1; int free_f = -1;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (g_rain_sim_files[i].used && rain_sim_path_eq("
               "g_rain_sim_files[i].path, g_rain_sim_files[i].path_len, path)) "
               "{ fslot = (int)i; break; }\n");
    fprintf(o, "        if (!g_rain_sim_files[i].used && free_f < 0) free_f = (int)i;\n    }\n");
    fprintf(o, "    if (fslot < 0) {\n");
    fprintf(o, "        if (mode == 0 || free_f < 0) { (void)pthread_mutex_unlock(&g_rain_sim_mu);"
               "\n            return (RainRes_File_Int){ .is_ok = false, .err = 1 }; }\n");
    fputs("        rain_vdir_note_parent(path, true);\n", o);
    fprintf(o, "        fslot = free_f; memset(&g_rain_sim_files[fslot], 0, "
               "sizeof(g_rain_sim_files[fslot]));\n");
    fprintf(o, "        rain_sim_path_set(g_rain_sim_files[fslot].path, "
               "&g_rain_sim_files[fslot].path_len, path);\n");
    fputs("        g_rain_sim_files[fslot].tick = g_rain_sim_clock;\n", o);
    fprintf(o, "        g_rain_sim_files[fslot].used = true; "
               "g_rain_sim_files[fslot].dirty = true;\n    }\n");
    fprintf(o, "    if (mode == 1) { g_rain_sim_files[fslot].tick = g_rain_sim_clock;\n"
               "        g_rain_sim_files[fslot].plen = 0u; "
               "g_rain_sim_files[fslot].dirty = true; }\n");
    fputs(
        "    int prev = g_sim_open_files[fd].token;\n"
        "    int token = prev == 0 ? fd + 32 : prev + 32;\n"
        "    g_sim_open_files[fd].token = token;\n"
        "    g_rain_sim_files[fslot].refs++;\n", o);
    fprintf(o, "    g_sim_open_files[fd].used = true; g_sim_open_files[fd].fslot = fslot;\n");
    fprintf(o, "    g_sim_open_files[fd].mode = (int)mode;\n");
    fprintf(o, "    g_sim_open_files[fd].off = (mode == 2) ? g_rain_sim_files[fslot].plen : 0u;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_File_Int){ .is_ok = true, "
               ".ok = { .fd = token, .mode = (int)mode } };\n}\n");
    fputs("static RainRes_File_Int rain_sim_file_open(const Rain_Bytes *p, int64_t m) {\n"
          "    return rain_sim_file_open_impl(p, m, false);\n}\n", o);
}

static void emit_sim_vfs_stream_read(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Int_Int rain_sim_file_read_chunk("
               "const Rain_File *f, Rain_ByteBuf *buf, int64_t max_b) {\n");
    fprintf(o, "    if (max_b <= 0 || max_b > 16777216 || f->fd < 0)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    Rain_SimOpenFile *of = rain_sim_file_lookup(f->fd);\n");
    fprintf(o, "    if (!of || (of->mode != 0 && of->mode != 3) ||\n");
    fprintf(o, "        !g_rain_sim_files[of->fslot].used) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    Rain_SimFile *sf = &g_rain_sim_files[of->fslot];\n");
    fprintf(o, "    uint32_t avail = of->off < sf->plen ? (sf->plen - of->off) : 0u;\n");
    fprintf(o, "    uint32_t n = avail < (uint32_t)max_b ? avail : (uint32_t)max_b;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    if (n > 0u && !rain_buf_grow(buf, n))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 };\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    of = rain_sim_file_lookup(f->fd);\n");
    fprintf(o, "    if (!of) { (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    uint32_t rem = of->off < sf->plen ? (sf->plen - of->off) : 0u;\n");
    fprintf(o, "    uint32_t take = rem < n ? rem : n;\n");
    fprintf(o, "    if (take > 0u) { memcpy(buf->data + buf->len, sf->pending + of->off, take);\n");
    fprintf(o, "        buf->len += take; of->off += take; }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)take };\n}\n");
}

static void emit_sim_vfs_stream_ops(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Int_Int rain_sim_file_write_chunk("
               "const Rain_File *f, const Rain_ByteBuf *buf) {\n");
    fprintf(o, "    if (f->fd < 0)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    Rain_SimOpenFile *of = rain_sim_file_lookup(f->fd);\n");
    fprintf(o, "    if (!of || of->mode == 0 || !g_rain_sim_files[of->fslot].used) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    Rain_SimFile *sf = &g_rain_sim_files[of->fslot];\n");
    fputs(
        "    if (buf->len == 0u) { (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
        "        return (RainRes_Int_Int){ .is_ok = true, .ok = 0 }; }\n", o);
    fprintf(o, "    if (of->mode == 2) of->off = sf->plen;\n");
    fprintf(o, "    if ((uint64_t)of->off + (uint64_t)buf->len > (uint64_t)RAIN_SIM_FILE_MAX) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 2 }; }\n");
    fprintf(o, "    if (of->off > sf->plen) memset(sf->pending + sf->plen, 0, of->off - sf->plen);"
               "\n");
    fprintf(o, "    if (buf->len > 0u) memcpy(sf->pending + of->off, buf->data, buf->len);\n");
    fprintf(o, "    of->off += buf->len;\n");
    fprintf(o, "    if (of->off > sf->plen) sf->plen = of->off;\n"
               "    sf->dirty = true; sf->tick = g_rain_sim_clock;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)buf->len };\n}\n");
    fprintf(o, "static inline RainRes_Int_Int rain_sim_file_seek("
               "const Rain_File *f, int64_t off) {\n");
    fprintf(o, "    if (f->fd < 0 || off < 0 || "
               "off > (int64_t)RAIN_SIM_FILE_MAX)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    Rain_SimOpenFile *of = rain_sim_file_lookup(f->fd);\n    if (!of) {\n"
               "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n"
               "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    of->off = (uint32_t)off;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = off };\n}\n");
}

static void emit_sim_vfs_stream_stat(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Int_Int rain_sim_file_size(const Rain_File *f) {\n");
    fprintf(o, "    if (f->fd < 0)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    Rain_SimOpenFile *of = rain_sim_file_lookup(f->fd);\n");
    fprintf(o, "    if (!of || !g_rain_sim_files[of->fslot].used) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    int64_t sz = (int64_t)g_rain_sim_files[of->fslot].plen;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = sz };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_sim_file_sync_fd(const Rain_File *f) {\n");
    fprintf(o, "    if (f->fd < 0)\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    Rain_SimOpenFile *of = rain_sim_file_lookup(f->fd);\n");
    fprintf(o, "    if (!of || !g_rain_sim_files[of->fslot].used) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    Rain_SimFile *sf = &g_rain_sim_files[of->fslot];\n");
    fprintf(o, "    if (sf->plen > 0u) memcpy(sf->durable, sf->pending, sf->plen);\n");
    fprintf(o, "    sf->dlen = sf->plen; sf->durable_tick = sf->tick;\n"
               "    sf->has_dur = true; sf->dirty = false;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline int rain_sim_file_close(Rain_File f) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fputs(
        "    Rain_SimOpenFile *of = rain_sim_file_lookup(f.fd);\n"
        "    if (of) {\n"
        "        Rain_SimFile *sf = &g_rain_sim_files[of->fslot];\n"
        "        assert(sf->used && sf->refs > 0u);\n"
        "        sf->refs--;\n"
        "        if (sf->refs == 0u && sf->path_len == 0u) sf->used = false;\n"
        "        of->used = false;\n"
        "    }\n", o);
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;\n}\n");
}

static void emit_sim_udp_deliver_and_bind(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static void rain_sim_udp_deliver_locked(void) {\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 128u; i++) {\n");
    fprintf(o, "        Rain_SimUdpPkt *p = &g_sim_udp_pkts[i];\n");
    fprintf(o, "        if (!p->used || p->delivered || p->deliver_at > g_rain_sim_clock) "
               "continue;\n");
    fprintf(o, "        int dst_s = -1;\n");
    fprintf(o, "        for (uint32_t s = 0u; s < 32u; s++) {\n");
    fprintf(o, "            if (g_sim_udp[s].used && !g_sim_udp[s].closed &&\n");
    fprintf(o, "                g_sim_udp[s].port == p->dst_port &&\n"
               "                rain_sim_covers(g_sim_udp[s].ip, p->ip)) {\n"
               "                dst_s = (int)s; break; }\n");
    fprintf(o, "        }\n");
    fprintf(o, "        if (dst_s < 0 || rain_sim_is_part_locked(p->src_port, p->dst_port)) {\n");
    fprintf(o, "            p->used = false; continue;\n        }\n");
    fprintf(o, "        p->delivered = true;\n");
    fprintf(o, "        rain_sim_wake_fd_locked(SIM_TS_WAIT_UDP_RECV, dst_s);\n    }\n}\n");
    fprintf(o, "static int64_t rain_sim_udp_next_ts_locked(void) {\n");
    fprintf(o, "    int64_t best = -1;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 128u; i++) {\n");
    fprintf(o, "        if (g_sim_udp_pkts[i].used && !g_sim_udp_pkts[i].delivered &&\n");
    fprintf(o, "            (best < 0 || g_sim_udp_pkts[i].deliver_at < best))\n");
    fprintf(o, "            best = g_sim_udp_pkts[i].deliver_at;\n    }\n    return best;\n}\n");
    fprintf(o, "static inline RainRes_UdpSocket_Int rain_sim_udp_bind("
               "const char *ip, int64_t port) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    int me = rain_sim_ensure_main_locked();\n");
    fprintf(o, "    uint16_t p = (port == 0) ? rain_sim_pick_port_locked() : (uint16_t)port;\n");
    fprintf(o, "    if (p == 0u) { (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 2 }; }\n");
    fprintf(o, "    int slot = -1;\n");
    fprintf(o, "    for (uint32_t i = 0u; i < 32u; i++) {\n");
    fprintf(o, "        if (g_sim_udp[i].used && !g_sim_udp[i].closed && g_sim_udp[i].port == p && "
               "(rain_sim_covers(g_sim_udp[i].ip, ip) || rain_sim_covers(ip, g_sim_udp[i].ip))) {"
               "\n            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 2 }; }\n");
    fprintf(o, "        if (!g_sim_udp[i].used && slot < 0) slot = (int)i;\n    }\n");
    fprintf(o, "    if (slot < 0) { (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_UdpSocket_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    memset(&g_sim_udp[slot], 0, sizeof(g_sim_udp[slot]));\n");
    fprintf(o, "    g_sim_udp[slot].used = true; g_sim_udp[slot].port = p;\n");
    fprintf(o, "    strcpy(g_sim_udp[slot].ip, ip);\n");
    fprintf(o, "    if (g_sim_tasks[me].bound_port == 0u) g_sim_tasks[me].bound_port = p;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_UdpSocket_Int){ .is_ok = true, "
               ".ok = { .fd = slot, .port = p } };\n}\n");
}

static void emit_sim_udp_io(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_Int_Int rain_sim_udp_send_to("
               "const Rain_UdpSocket *u, const char *ip, int64_t dst_port, "
               "const Rain_ByteBuf *buf) {\n");
    fprintf(o, "    if (u->fd < 0 || u->fd >= 32)\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 };\n");
    fprintf(o, "    if (rain_sim_fault(RAIN_SIM_NET, \"net\", \"udp_drop\"))\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)buf->len };\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    (void)rain_sim_ensure_main_locked();\n");
    fprintf(o, "    if (!g_sim_udp[u->fd].used || g_sim_udp[u->fd].closed) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    uint16_t sp = g_sim_udp[u->fd].port; uint16_t dp = (uint16_t)dst_port;\n");
    fprintf(o, "    bool v6 = strchr(g_sim_udp[u->fd].ip, ':') != NULL;\n");
    fprintf(o, "    if (strcmp(ip, \"localhost\") == 0) ip = v6 ? \"::1\" : \"127.0.0.1\";\n");
    fprintf(o, "    if ((strchr(ip, ':') != NULL) != v6) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Int_Int){ .err = 1 };\n    }\n");
    fprintf(o, "    if (!rain_sim_is_part_locked(sp, dp)) {\n");
    fprintf(o, "        int slot = -1;\n");
    fprintf(o, "        for (uint32_t i = 0u; i < 128u; i++)\n");
    fprintf(o, "            if (!g_sim_udp_pkts[i].used) { slot = (int)i; break; }\n");
    fprintf(o, "        if (slot >= 0) {\n");
    fprintf(o, "            uint64_t lat = 1ull + (rain_sim_step_rng(&g_rain_sim_sched_rng) %% "
               "(((g_rain_sim_kinds & RAIN_SIM_NET) != 0u) ? 40ull : 12ull));\n");
    fprintf(o, "            Rain_SimUdpPkt *pk = &g_sim_udp_pkts[slot];\n");
    fprintf(o, "            pk->used = true; pk->delivered = false; pk->src_port = sp;\n");
    fprintf(o, "            strcpy(pk->ip, ip); pk->dst_port = dp; "
               "pk->deliver_at = rain_time_add(g_rain_sim_clock, (int64_t)lat);\n");
    fprintf(o, "            pk->seq = ++g_sim_pkt_seq; pk->len = buf->len;\n");
    fprintf(o, "            if (buf->len > 0u) memcpy(pk->data, buf->data, buf->len);\n"
               "        }\n");
    fprintf(o, "    }\n    (void)pthread_mutex_unlock(&g_rain_sim_mu); rain_sim_sched_yield();\n");
    fprintf(o, "    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)buf->len };\n}\n");
    fprintf(o, "static inline RainRes_Unit_Int rain_sim_udp_set_timeout("
               "const Rain_UdpSocket *u, int64_t ms) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    if (u->fd < 0 || u->fd >= 32 || !g_sim_udp[u->fd].used || ms < 0) {\n");
    fprintf(o, "        (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "        return (RainRes_Unit_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "    g_sim_udp[u->fd].timeout_ms = ms;\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "    return (RainRes_Unit_Int){ .is_ok = true, .ok = 0 };\n}\n");
    fprintf(o, "static inline int rain_sim_udp_close(Rain_UdpSocket u) {\n");
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    if (u.fd >= 0 && u.fd < 32 && g_sim_udp[u.fd].used) {\n");
    fprintf(o, "        uint16_t p = g_sim_udp[u.fd].port;\n");
    fprintf(o, "        g_sim_udp[u.fd].closed = true; g_sim_udp[u.fd].used = false;\n");
    fprintf(o, "        for (uint32_t i = 0u; i < 128u; i++)\n");
    fprintf(o, "            if (g_sim_udp_pkts[i].used && g_sim_udp_pkts[i].dst_port == p &&\n"
               "                rain_sim_covers(g_sim_udp[u.fd].ip, g_sim_udp_pkts[i].ip))\n");
    fprintf(o, "                g_sim_udp_pkts[i].used = false;\n");
    fprintf(o, "        rain_sim_wake_fd_locked(SIM_TS_WAIT_UDP_RECV, u.fd);\n    }\n");
    fprintf(o, "    (void)pthread_mutex_unlock(&g_rain_sim_mu); return 0;\n}\n");
}

static void emit_sim_udp_recv_fn(FILE *o) {
    assert(o != NULL);
    fprintf(o, "static inline RainRes_UdpPacket_Int rain_sim_udp_recv_from_buf("
               "const Rain_UdpSocket *u, Rain_ByteBuf *buf, int64_t max_b) {\n");
    fprintf(o, "    if (max_b <= 0 || max_b > 65535 || u->fd < 0 || u->fd >= 32)\n");
    fprintf(o, "        return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 1 };\n");
    fputs(
        "    if (!rain_buf_grow(buf, (uint32_t)max_b))\n"
        "        return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 2 };\n", o);
    fprintf(o, "    (void)pthread_mutex_lock(&g_rain_sim_mu);\n");
    fprintf(o, "    int me = rain_sim_ensure_main_locked();\n");
    fprintf(o, "    int64_t start_c = g_rain_sim_clock;\n");
    fprintf(o, "    for (;;) {\n        rain_sim_net_deliver_locked();\n");
    fprintf(o, "        if (!g_sim_udp[u->fd].used || g_sim_udp[u->fd].closed) {\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 1 }; }\n");
    fprintf(o, "        uint16_t myp = g_sim_udp[u->fd].port; int best = -1;\n");
    fprintf(o, "        for (uint32_t i = 0u; i < 128u; i++) {\n");
    fprintf(o, "            Rain_SimUdpPkt *pk = &g_sim_udp_pkts[i];\n");
    fprintf(o, "            if (!pk->used || !pk->delivered || pk->dst_port != myp ||\n"
               "                !rain_sim_covers(g_sim_udp[u->fd].ip, pk->ip)) continue;\n");
    fprintf(o, "            if (best < 0 || pk->deliver_at < g_sim_udp_pkts[best].deliver_at ||\n");
    fprintf(o, "                (pk->deliver_at == g_sim_udp_pkts[best].deliver_at &&\n");
    fprintf(o, "                 pk->seq < g_sim_udp_pkts[best].seq)) best = (int)i;\n        }\n");
    fprintf(o, "        if (best >= 0) {\n");
    fprintf(o, "            uint32_t plen = g_sim_udp_pkts[best].len;\n");
    fprintf(o, "            uint32_t take = plen < (uint32_t)max_b ? plen : (uint32_t)max_b;\n");
    fprintf(o, "            uint16_t sp = g_sim_udp_pkts[best].src_port;\n");
    fputs(
        "            if (take) memcpy(buf->data + buf->len, g_sim_udp_pkts[best].data, take);\n"
        "            buf->len += take;\n"
        "            g_sim_udp_pkts[best].used = false;\n"
        "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n", o);
    fprintf(o, "            rain_sim_sched_yield();\n");
    fprintf(o, "            return (RainRes_UdpPacket_Int){ .is_ok = true,\n");
    fprintf(o, "                .ok = { .port = (int64_t)sp, .len = (int64_t)take } };\n"
               "        }\n");
    fprintf(o, "        int64_t tms = g_sim_udp[u->fd].timeout_ms; int64_t dl = 0LL;\n");
    fprintf(o, "        if (tms > 0LL && __builtin_add_overflow(start_c, tms, &dl)) "
               "dl = INT64_MAX;\n");
    fprintf(o, "        if (dl > 0LL && g_rain_sim_clock >= dl) {\n");
    fprintf(o, "            (void)pthread_mutex_unlock(&g_rain_sim_mu);\n");
    fprintf(o, "            return (RainRes_UdpPacket_Int){ .is_ok = false, .err = 12 }; }\n");
    fprintf(o, "        g_sim_tasks[me].state = SIM_TS_WAIT_UDP_RECV;\n");
    fprintf(o, "        g_sim_tasks[me].wait_fd = u->fd; g_sim_tasks[me].wait_deadline = dl;\n");
    fprintf(o, "        rain_sim_dispatch_locked(me);\n    }\n}\n");
}

void emit_sim_io_runtime(FILE *o) {
    assert(o != NULL);
    fputs("static void rain_vdir_note_parent(const Rain_Bytes *, bool);\n"
          "static bool rain_vdir_file_ok(const Rain_Bytes *, bool, bool);\n", o);
    fputs("enum { RAIN_UDP_PAYLOAD_MAX = 65507u };\n", o);
    fprintf(o, "#ifdef RAIN_SIM_MODE\n#include <assert.h>\n");
    emit_sim_vfs_rw(o);
    emit_sim_vfs_sync_crash(o);
    emit_sim_vfs_ext(o);
    emit_sim_vfs_names(o);
    emit_sim_addr_match(o);
    emit_sim_net_state(o);
    emit_sim_net_deliver(o);
    emit_sim_tcp_listen(o);
    emit_sim_tcp_accept(o);
    emit_sim_tcp_connect_send(o);
    emit_sim_tcp_send_fn(o);
    emit_sim_tcp_recv(o);
    emit_sim_tcp_close(o);
    emit_sim_tcp_recv_buf_fn(o);
    emit_sim_vfs_stream_open(o);
    emit_sim_vfs_stream_read(o);
    emit_sim_vfs_stream_ops(o);
    emit_sim_vfs_stream_stat(o);
    emit_sim_udp_deliver_and_bind(o);
    emit_sim_udp_io(o);
    emit_sim_udp_recv_fn(o);
    fprintf(o, "#endif\n\n");
}
