#include "rain_rt_wasm.h"

#if RAIN_WASM_WASI
__attribute__((import_module("wasi_snapshot_preview1"), import_name("args_sizes_get")))
int32_t wasi_args_sizes_get(uint32_t *argc, uint32_t *buf_size);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("args_get")))
int32_t wasi_args_get(uint8_t **argv, uint8_t *argv_buf);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("environ_sizes_get")))
int32_t wasi_environ_sizes_get(uint32_t *envc, uint32_t *buf_size);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("environ_get")))
int32_t wasi_environ_get(uint8_t **env, uint8_t *env_buf);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("clock_time_get")))
int32_t wasi_clock_time_get(uint32_t id, uint64_t precision, uint64_t *time_ns);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("random_get")))
int32_t wasi_random_get(uint8_t *buf, uint32_t buf_len);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("fd_write")))
int32_t wasi_fd_write(int32_t fd, const Rain_WasiCiovec *iovs, uint32_t len, uint32_t *nwritten);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("fd_read")))
int32_t wasi_fd_read(int32_t fd, const Rain_WasiIovec *iovs, uint32_t len, uint32_t *nread);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("poll_oneoff")))
int32_t wasi_poll_oneoff(const Rain_WasiSub *in, Rain_WasiEvent *out, uint32_t nsubs,
                         uint32_t *nevents);

__attribute__((import_module("wasi_snapshot_preview1"), import_name("proc_exit")))
_Noreturn void wasi_proc_exit(uint32_t code);

static bool g_wasi_args_ready;
static bool g_wasi_env_ready;
static uint32_t g_wasi_envc;
static char **g_wasi_environ;

static void wasi_ensure_args(void) {
    if (g_wasi_args_ready) return;
    g_wasi_args_ready = true;
    uint32_t argc = 0u;
    uint32_t bsz = 0u;
    if (wasi_args_sizes_get(&argc, &bsz) != 0 || argc == 0u) return;
    uint8_t **ptrs = (uint8_t **)rain_wasm_raw_alloc(((size_t)argc + 1u) * sizeof(uint8_t *));
    uint8_t *buf = (uint8_t *)rain_wasm_raw_alloc((size_t)bsz + 1u);
    if (!ptrs || !buf) return;
    if (wasi_args_get(ptrs, buf) != 0) return;
    ptrs[argc] = NULL;
    g_rain_argc = (int)argc;
    g_rain_argv = (char **)ptrs;
}

static void wasi_ensure_env(void) {
    if (g_wasi_env_ready) return;
    g_wasi_env_ready = true;
    uint32_t envc = 0u;
    uint32_t bsz = 0u;
    if (wasi_environ_sizes_get(&envc, &bsz) != 0 || envc == 0u) return;
    uint8_t **ptrs = (uint8_t **)rain_wasm_raw_alloc(((size_t)envc + 1u) * sizeof(uint8_t *));
    uint8_t *buf = (uint8_t *)rain_wasm_raw_alloc((size_t)bsz + 1u);
    if (!ptrs || !buf) return;
    if (wasi_environ_get(ptrs, buf) != 0) return;
    ptrs[envc] = NULL;
    g_wasi_envc = envc;
    g_wasi_environ = (char **)ptrs;
}

static uint32_t cap_cstr_len(const char *s) {
    uint32_t n = 0u;
    if (!s) return 0u;
    while (s[n] != '\0') n++;
    return n;
}
#endif

void rain_wasm_write_fd(int32_t fd, const uint8_t *data, uint32_t len) {
#if RAIN_WASM_WASI
    uint32_t off = 0u;
    while (off < len) {
        Rain_WasiCiovec iov = { .buf = data + off, .buf_len = len - off };
        uint32_t nw = 0u;
        if (wasi_fd_write(fd, &iov, 1u, &nw) != 0 || nw == 0u) break;
        off += nw;
    }
#else
    (void)fd;
    (void)data;
    (void)len;
#endif
}

const char *rain_wasm_getenv_cstr(const char *name) {
#if RAIN_WASM_WASI
    wasi_ensure_env();
    uint32_t nl = cap_cstr_len(name);
    for (uint32_t i = 0u; i < g_wasi_envc; i++) {
        const char *entry = g_wasi_environ[i];
        if (!entry) continue;
        uint32_t el = cap_cstr_len(entry);
        if (el > nl && entry[nl] == '=' && rain_mem_cmp(entry, name, nl) == 0) {
            return entry + nl + 1u;
        }
    }
#else
    (void)name;
#endif
    return NULL;
}

bool rain_wasm_csprng_fill(uint8_t *dst, uint32_t len) {
#if RAIN_WASM_WASI
    return len == 0u || wasi_random_get(dst, len) == 0;
#else
    (void)dst;
    (void)len;
    return false;
#endif
}

static int64_t g_wasm_mock_clock_ms = 1000LL;
static int64_t g_wasm_mock_stdio_bytes = 0LL;
static uint64_t g_wasm_mock_entropy = 0x853c49e6748fea9bull;

typedef struct {
    bool used;
    Rain_Bytes key;
    Rain_Bytes val;
    uint16_t mode;
    int64_t tick;
} Rain_WasmKv;

enum {
    RAIN_WASM_KV_MAX = 32u,
    RAIN_WASM_LINE_CAP = 64u,
    RAIN_WASM_LINE_MAX_B = 65536u
};

static Rain_WasmKv g_wasm_mock_env[RAIN_WASM_KV_MAX];
static Rain_WasmKv g_wasm_mock_files[RAIN_WASM_KV_MAX];

typedef struct {
    uint8_t *data;
    uint32_t len;
    uint32_t pos;
} Rain_WasmLine;

static Rain_WasmLine g_wasm_in_lines[RAIN_WASM_LINE_CAP];
static uint32_t g_wasm_in_head;
static uint32_t g_wasm_in_tail;

typedef struct {
    bool used;
    Rain_Bytes cmd;
    int64_t code;
    Rain_Bytes out;
    Rain_Bytes err;
} Rain_WasmMockProc;

static Rain_WasmMockProc g_wasm_mock_procs[16];

void rain_wasm_mock_cleanup(void) {
    for (uint32_t i = 0u; i < RAIN_WASM_KV_MAX; i++) {
        if (g_wasm_mock_env[i].used) {
            rain_drop_Bytes(&g_wasm_mock_env[i].key);
            rain_drop_Bytes(&g_wasm_mock_env[i].val);
            g_wasm_mock_env[i].used = false;
        }
        if (g_wasm_mock_files[i].used) {
            rain_drop_Bytes(&g_wasm_mock_files[i].key);
            rain_drop_Bytes(&g_wasm_mock_files[i].val);
            g_wasm_mock_files[i].used = false;
        }
    }
    while (g_wasm_in_head != g_wasm_in_tail) {
        Rain_WasmLine *ml = &g_wasm_in_lines[g_wasm_in_head];
        rain_rt_free(ml->data);
        ml->data = NULL;
        ml->len = 0u;
        ml->pos = 0u;
        g_wasm_in_head = (g_wasm_in_head + 1u) % RAIN_WASM_LINE_CAP;
    }
    for (uint32_t i = 0u; i < 16u; i++) {
        if (g_wasm_mock_procs[i].used) {
            rain_drop_Bytes(&g_wasm_mock_procs[i].cmd);
            rain_drop_Bytes(&g_wasm_mock_procs[i].out);
            rain_drop_Bytes(&g_wasm_mock_procs[i].err);
            g_wasm_mock_procs[i].used = false;
        }
    }
}

static uint64_t wasm_step_rng(uint64_t *st) {
    uint64_t z = (*st += 0x9e3779b97f4a7c15ull);
    z = (z ^ (z >> 30u)) * 0xbf58476d1ce4e5b9ull;
    z = (z ^ (z >> 27u)) * 0x94d049bb133111ebull;
    return z ^ (z >> 31u);
}

static bool wasm_valid_path(const Rain_Bytes *p) {
    uint32_t n = rain_bytes_raw_len(p);
    return n > 0u && n <= 1024u && rain_mem_chr(rain_bytes_ptr(p), 0, n) == NULL;
}

static Rain_WasmKv *wasm_kv_find(Rain_WasmKv *tbl, const Rain_Bytes *k, bool create) {
    Rain_WasmKv *vacant = NULL;
    for (uint32_t i = 0u; i < RAIN_WASM_KV_MAX; i++) {
        if (tbl[i].used && rain_bytes_eq(&tbl[i].key, k)) return &tbl[i];
        if (!tbl[i].used && vacant == NULL) vacant = &tbl[i];
    }
    if (!create || vacant == NULL) return NULL;
    if (!rain_clone_try_Bytes(k, &vacant->key)) return NULL;
    rain_mem_set(&vacant->val, 0, sizeof(vacant->val));
    vacant->mode = 0644u;
    vacant->tick = g_wasm_mock_clock_ms;
    vacant->used = true;
    return vacant;
}

int64_t *rain_current_mock_clock(void) {
    return &g_wasm_mock_clock_ms;
}

int64_t rain_clock_now_ms(void) {
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) {
        return g_wasm_mock_clock_ms < 0LL ? 0LL : g_wasm_mock_clock_ms;
    }
#if RAIN_WASM_WASI
    if (g_rain_caps.clock_h == RAIN_CAP_OS) {
        uint64_t ns = 0ull;
        if (wasi_clock_time_get(1u, 1000000ull, &ns) != 0) return 0LL;
        return (int64_t)(ns / 1000000ull);
    }
#endif
    return 0LL;
}

int64_t rain_clock_now_ns(void) {
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) {
        int64_t ms = g_wasm_mock_clock_ms;
        if (ms <= 0LL) return 0LL;
        return ms > INT64_MAX / 1000000LL ? INT64_MAX : ms * 1000000LL;
    }
#if RAIN_WASM_WASI
    if (g_rain_caps.clock_h == RAIN_CAP_OS) {
        uint64_t ns = 0ull;
        if (wasi_clock_time_get(1u, 1ull, &ns) != 0) return 0LL;
        return ns > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)ns;
    }
#endif
    return 0LL;
}

int64_t rain_clock_wall_ms(void) {
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) {
        int64_t base = 1700000000000LL;
        int64_t d = g_wasm_mock_clock_ms < 0LL ? 0LL : g_wasm_mock_clock_ms;
        return d > INT64_MAX - base ? INT64_MAX : base + d;
    }
#if RAIN_WASM_WASI
    if (g_rain_caps.clock_h == RAIN_CAP_OS) {
        uint64_t ns = 0ull;
        if (wasi_clock_time_get(0u, 1000000ull, &ns) != 0) return 0LL;
        return (int64_t)(ns / 1000000ull);
    }
#endif
    return 0LL;
}

int rain_clock_tick(int64_t delta_ms) {
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) {
        int64_t nxt = 0LL;
        if (__builtin_add_overflow(g_wasm_mock_clock_ms, delta_ms, &nxt)) {
            nxt = delta_ms < 0LL ? 0LL : INT64_MAX;
        }
        g_wasm_mock_clock_ms = nxt < 0LL ? 0LL : nxt;
    }
    return 0;
}

int rain_clock_sleep_ms(int64_t ms) {
    if (ms <= 0LL) return 0;
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) return rain_clock_tick(ms);
    (void)rain_wasm_pump_one();
#if RAIN_WASM_WASI
    if (g_rain_caps.clock_h == RAIN_CAP_OS) {
        uint64_t lim = UINT64_MAX / 1000000ull;
        uint64_t ns = (uint64_t)ms > lim ? UINT64_MAX : (uint64_t)ms * 1000000ull;
        Rain_WasiSub sub;
        rain_mem_set(&sub, 0, sizeof(sub));
        sub.type = 0u;
        sub.clock.id = 1u;
        sub.clock.timeout = ns;
        sub.clock.precision = 1000000ull;
        sub.clock.flags = 0u;
        Rain_WasiEvent ev;
        uint32_t nev = 0u;
        (void)wasi_poll_oneoff(&sub, &ev, 1u, &nev);
    }
#endif
    return 0;
}

static int64_t wasm_stdio_emit(int32_t fd, const Rain_Bytes *msg, bool nl) {
    uint32_t ml = rain_bytes_raw_len(msg);
    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {
        g_wasm_mock_stdio_bytes += (int64_t)ml;
        return (int64_t)ml;
    }
    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return 0LL;
#if RAIN_WASM_WASI
    rain_wasm_write_fd(fd, rain_bytes_ptr(msg), ml);
    if (nl) {
        uint8_t c = (uint8_t)'\n';
        rain_wasm_write_fd(fd, &c, 1u);
    }
    return (int64_t)ml;
#else
    (void)fd;
    (void)nl;
    return -1LL;
#endif
}

int64_t rain_stdio_write(const Rain_Bytes *msg) { return wasm_stdio_emit(1, msg, true); }
int64_t rain_stdio_write_raw(const Rain_Bytes *msg) { return wasm_stdio_emit(1, msg, false); }
int64_t rain_stdio_write_err(const Rain_Bytes *msg) { return wasm_stdio_emit(2, msg, true); }
int64_t rain_stdio_write_err_raw(const Rain_Bytes *msg) { return wasm_stdio_emit(2, msg, false); }
int64_t rain_stdio_mock_len(void) { return g_wasm_mock_stdio_bytes; }

int rain_stdio_mock_push_input(const Rain_Bytes *line) {
    uint32_t next = (g_wasm_in_tail + 1u) % RAIN_WASM_LINE_CAP;
    if (next == g_wasm_in_head) return 0;
    uint32_t n = rain_bytes_raw_len(line);
    if (n > RAIN_WASM_LINE_MAX_B) n = RAIN_WASM_LINE_MAX_B;
    Rain_WasmLine *slot = &g_wasm_in_lines[g_wasm_in_tail];
    rain_rt_free(slot->data);
    slot->data = NULL;
    if (n > 0u) {
        slot->data = (uint8_t *)rain_rt_malloc((size_t)n);
        if (!slot->data) return 0;
        rain_mem_copy(slot->data, rain_bytes_ptr(line), n);
    }
    slot->pos = 0u;
    slot->len = n;
    g_wasm_in_tail = next;
    return 0;
}

RainRes_Int_Int rain_stdio_read_line(Rain_ByteBuf *buf, int64_t max_b) {
    if (max_b <= 0 || max_b > (int64_t)RAIN_BYTES_MAX) return (RainRes_Int_Int){ .err = 1 };
    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {
        if (g_wasm_in_head == g_wasm_in_tail) return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL };
        Rain_WasmLine *ml = &g_wasm_in_lines[g_wasm_in_head];
        uint32_t left = ml->len - ml->pos;
        uint32_t n = left < (uint32_t)max_b ? left : (uint32_t)max_b;
        const uint8_t *start = ml->data ? ml->data + ml->pos : NULL;
        const uint8_t *nl = (start && n > 0u)
                                ? (const uint8_t *)rain_mem_chr(start, '\n', n)
                                : NULL;
        if (nl != NULL) n = (uint32_t)(nl - start) + 1u;
        if (!rain_buf_grow(buf, n)) return (RainRes_Int_Int){ .err = 2 };
        if (n > 0u) rain_mem_copy(buf->data + buf->len, start, n);
        buf->len += n;
        ml->pos += n;
        if (ml->pos == ml->len) {
            rain_rt_free(ml->data);
            ml->data = NULL;
            ml->len = 0u;
            ml->pos = 0u;
            g_wasm_in_head = (g_wasm_in_head + 1u) % RAIN_WASM_LINE_CAP;
        }
        return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n };
    }
    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return (RainRes_Int_Int){ .err = 9 };
#if RAIN_WASM_WASI
    uint32_t got = 0u;
    while (got < (uint32_t)max_b) {
        uint8_t ch = 0u;
        Rain_WasiIovec iov = { .buf = &ch, .buf_len = 1u };
        uint32_t nr = 0u;
        if (wasi_fd_read(0, &iov, 1u, &nr) != 0) return (RainRes_Int_Int){ .err = 1 };
        if (nr == 0u) break;
        if (!rain_buf_grow(buf, 1u)) return (RainRes_Int_Int){ .err = 2 };
        buf->data[buf->len++] = ch;
        got += 1u;
        if (ch == (uint8_t)'\n') break;
    }
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)got };
#else
    return (RainRes_Int_Int){ .err = 9 };
#endif
}

RainRes_Int_Int rain_stdio_read_bytes(Rain_ByteBuf *buf, int64_t max_b) {
    if (max_b <= 0 || max_b > (int64_t)RAIN_BYTES_MAX) return (RainRes_Int_Int){ .err = 1 };
    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {
        if (g_wasm_in_head == g_wasm_in_tail) return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL };
        Rain_WasmLine *ml = &g_wasm_in_lines[g_wasm_in_head];
        uint32_t left = ml->len - ml->pos;
        uint32_t n = left < (uint32_t)max_b ? left : (uint32_t)max_b;
        if (!rain_buf_grow(buf, n)) return (RainRes_Int_Int){ .err = 2 };
        if (n > 0u) rain_mem_copy(buf->data + buf->len, ml->data + ml->pos, n);
        buf->len += n;
        ml->pos += n;
        if (ml->pos == ml->len) {
            rain_rt_free(ml->data);
            ml->data = NULL;
            ml->len = 0u;
            ml->pos = 0u;
            g_wasm_in_head = (g_wasm_in_head + 1u) % RAIN_WASM_LINE_CAP;
        }
        return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n };
    }
    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return (RainRes_Int_Int){ .err = 9 };
#if RAIN_WASM_WASI
    uint32_t req = (uint32_t)max_b > 4096u ? 4096u : (uint32_t)max_b;
    uint8_t tmp[4096];
    Rain_WasiIovec iov = { .buf = tmp, .buf_len = req };
    uint32_t nr = 0u;
    if (wasi_fd_read(0, &iov, 1u, &nr) != 0) return (RainRes_Int_Int){ .err = 1 };
    if (nr == 0u) return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL };
    if (!rain_buf_grow(buf, nr)) return (RainRes_Int_Int){ .err = 2 };
    rain_mem_copy(buf->data + buf->len, tmp, nr);
    buf->len += nr;
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)nr };
#else
    return (RainRes_Int_Int){ .err = 9 };
#endif
}

RainRes_Bool_Int rain_stdio_poll_readable(int64_t timeout_ms) {
    if (timeout_ms < -1) return (RainRes_Bool_Int){ .err = 1 };
    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {
        return (RainRes_Bool_Int){ .is_ok = true, .ok = g_wasm_in_head != g_wasm_in_tail };
    }
    return (RainRes_Bool_Int){ .err = 9 };
}

RainRes_Bytes_Int rain_env_cwd(void) {
    if (g_rain_caps.env_h == RAIN_CAP_MOCK) {
        Rain_Bytes out;
        if (!rain_bytes_from_raw((const uint8_t *)".", 1u, &out))
            return (RainRes_Bytes_Int){ .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
    }
    return (RainRes_Bytes_Int){ .err = 9 };
}

RainRes_Bytes_Int rain_env_exe_path(void) {
    if (g_rain_caps.env_h == RAIN_CAP_MOCK) {
        Rain_Bytes out;
        if (!rain_bytes_from_raw((const uint8_t *)"/mock/exe", 9u, &out))
            return (RainRes_Bytes_Int){ .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
    }
    return (RainRes_Bytes_Int){ .err = 9 };
}

int64_t rain_env_cpu_count(void) { return 1LL; }

Rain_Bytes rain_env_platform(void) {
    Rain_Bytes out = {0};
    (void)rain_bytes_from_raw((const uint8_t *)"wasm32", 6u, &out);
    return out;
}

int64_t rain_process_id(void) { return 1LL; }

int64_t rain_args_count(void) {
#if RAIN_WASM_WASI
    if (g_rain_caps.env_h == RAIN_CAP_OS) {
        wasi_ensure_args();
        return (int64_t)g_rain_argc;
    }
#endif
    return 0LL;
}

RainRes_Bytes_Int rain_args_get(int64_t idx) {
#if RAIN_WASM_WASI
    if (g_rain_caps.env_h == RAIN_CAP_OS) {
        wasi_ensure_args();
        if (idx < 0 || idx >= (int64_t)g_rain_argc) return (RainRes_Bytes_Int){ .err = 1 };
        const char *s = g_rain_argv[idx];
        Rain_Bytes out;
        if (!rain_bytes_from_raw((const uint8_t *)s, cap_cstr_len(s), &out)) {
            return (RainRes_Bytes_Int){ .err = 2 };
        }
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
    }
#else
    (void)idx;
#endif
    return (RainRes_Bytes_Int){ .err = 1 };
}

int rain_env_mock_set(const Rain_Bytes *k, const Rain_Bytes *v) {
    if (g_rain_caps.env_h != RAIN_CAP_MOCK) return 0;
    Rain_Bytes cp;
    if (!rain_clone_try_Bytes(v, &cp)) return 0;
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_env, k, true);
    if (!e) {
        rain_drop_Bytes(&cp);
        return 0;
    }
    rain_drop_Bytes(&e->val);
    e->val = cp;
    return 0;
}

RainRes_Bytes_Int rain_env_get(const Rain_Bytes *k) {
    if (g_rain_caps.env_h == RAIN_CAP_MOCK) {
        Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_env, k, false);
        if (!e) return (RainRes_Bytes_Int){ .err = 1 };
        Rain_Bytes out;
        if (!rain_clone_try_Bytes(&e->val, &out)) return (RainRes_Bytes_Int){ .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
    }
    if (g_rain_caps.env_h != RAIN_CAP_OS) return (RainRes_Bytes_Int){ .err = 9 };
#if RAIN_WASM_WASI
    if (!wasm_valid_path(k)) return (RainRes_Bytes_Int){ .err = 1 };
    char kbuf[1025];
    uint32_t kl = rain_bytes_raw_len(k);
    rain_mem_copy(kbuf, rain_bytes_ptr(k), kl);
    kbuf[kl] = '\0';
    const char *val = rain_wasm_getenv_cstr(kbuf);
    if (!val) return (RainRes_Bytes_Int){ .err = 1 };
    Rain_Bytes out;
    if (!rain_bytes_from_raw((const uint8_t *)val, cap_cstr_len(val), &out)) {
        return (RainRes_Bytes_Int){ .err = 2 };
    }
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
#else
    return (RainRes_Bytes_Int){ .err = 9 };
#endif
}

int rain_entropy_mock_seed(int64_t seed) {
    g_wasm_mock_entropy = (uint64_t)seed;
    return 0;
}

int64_t rain_entropy_u64(void) {
    if (g_rain_caps.entropy_h == RAIN_CAP_MOCK) {
        return (int64_t)wasm_step_rng(&g_wasm_mock_entropy);
    }
    if (g_rain_caps.entropy_h != RAIN_CAP_OS) rain_trap(9LL);
    uint64_t v = 0ull;
    if (!rain_wasm_csprng_fill((uint8_t *)&v, 8u)) rain_trap(9LL);
    return (int64_t)v;
}

RainRes_Int_Int rain_entropy_fill(Rain_ByteBuf *buf, int64_t len) {
    if (len < 0 || len > (int64_t)RAIN_BYTES_MAX) return (RainRes_Int_Int){ .err = 1 };
    if (g_rain_caps.entropy_h != RAIN_CAP_OS && g_rain_caps.entropy_h != RAIN_CAP_MOCK) {
        return (RainRes_Int_Int){ .err = 9 };
    }
    if (!rain_buf_grow(buf, (uint32_t)len)) return (RainRes_Int_Int){ .err = 2 };
    if (len == 0) return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL };
    uint8_t *dst = buf->data + buf->len;
    if (g_rain_caps.entropy_h == RAIN_CAP_MOCK) {
        for (uint32_t i = 0u; i < (uint32_t)len; i += 8u) {
            uint64_t w = wasm_step_rng(&g_wasm_mock_entropy);
            uint32_t rem = (uint32_t)len - i;
            rain_mem_copy(dst + i, &w, rem < 8u ? rem : 8u);
        }
        buf->len += (uint32_t)len;
        return (RainRes_Int_Int){ .is_ok = true, .ok = len };
    }
    if (!rain_wasm_csprng_fill(dst, (uint32_t)len)) return (RainRes_Int_Int){ .err = 9 };
    buf->len += (uint32_t)len;
    return (RainRes_Int_Int){ .is_ok = true, .ok = len };
}

static RainRes_Int_Int wasm_mock_write_file(const Rain_Bytes *path, const uint8_t *p,
                                            uint32_t n, bool exclusive) {
    if (!wasm_valid_path(path)) return (RainRes_Int_Int){ .err = 1 };
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return (RainRes_Int_Int){ .err = 9 };
    if (exclusive && rain_file_exists(path)) return (RainRes_Int_Int){ .err = 1 };
    Rain_Bytes data;
    if (!rain_bytes_from_raw(p, n, &data)) return (RainRes_Int_Int){ .err = 2 };
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_files, path, true);
    if (!e) {
        rain_drop_Bytes(&data);
        return (RainRes_Int_Int){ .err = 2 };
    }
    rain_drop_Bytes(&e->val);
    e->val = data;
    e->tick = g_wasm_mock_clock_ms;
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n };
}

RainRes_Unit_Int rain_file_sync(const Rain_Bytes *path) {
    if (!wasm_valid_path(path)) return (RainRes_Unit_Int){ .err = 1 };
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) return (RainRes_Unit_Int){ .is_ok = true };
    return (RainRes_Unit_Int){ .err = 9 };
}

RainRes_Int_Int rain_file_write(const Rain_Bytes *path, const Rain_Bytes *content) {
    return wasm_mock_write_file(path, rain_bytes_ptr(content), rain_bytes_raw_len(content), false);
}

RainRes_Int_Int rain_file_write_new(const Rain_Bytes *path, const Rain_Bytes *content) {
    return wasm_mock_write_file(path, rain_bytes_ptr(content), rain_bytes_raw_len(content), true);
}

RainRes_Int_Int rain_file_write_buf(const Rain_Bytes *path, const Rain_ByteBuf *b) {
    return wasm_mock_write_file(path, b->data, b->len, false);
}

RainRes_Bytes_Int rain_file_read(const Rain_Bytes *path) {
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return (RainRes_Bytes_Int){ .err = 9 };
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_files, path, false);
    if (!e) return (RainRes_Bytes_Int){ .err = 1 };
    Rain_Bytes out;
    if (!rain_clone_try_Bytes(&e->val, &out)) return (RainRes_Bytes_Int){ .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}

RainRes_ByteBuf_Int rain_file_read_buf(const Rain_Bytes *path, int64_t cap) {
    if (cap < 0 || cap > (int64_t)RAIN_BYTES_MAX) return (RainRes_ByteBuf_Int){ .err = 1 };
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return (RainRes_ByteBuf_Int){ .err = 9 };
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_files, path, false);
    if (!e) return (RainRes_ByteBuf_Int){ .err = 1 };
    uint32_t n = rain_bytes_raw_len(&e->val);
    if ((int64_t)n > cap) return (RainRes_ByteBuf_Int){ .err = 3 };
    RainRes_ByteBuf_Int rb = rain_buf_new(n == 0u ? 1LL : (int64_t)n);
    if (!rb.is_ok) return rb;
    if (n > 0u) {
        rain_mem_copy(rb.ok.data, rain_bytes_ptr(&e->val), n);
        rb.ok.len = n;
    }
    return rb;
}

RainRes_Int_Int rain_file_append_buf(const Rain_Bytes *path, const Rain_ByteBuf *b) {
    if (!wasm_valid_path(path)) return (RainRes_Int_Int){ .err = 1 };
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return (RainRes_Int_Int){ .err = 9 };
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_files, path, true);
    if (!e) return (RainRes_Int_Int){ .err = 2 };
    uint32_t old_n = rain_bytes_raw_len(&e->val);
    if ((uint64_t)old_n + (uint64_t)b->len > (uint64_t)RAIN_BYTES_MAX ||
        !rain_bytes_reserve(&e->val, old_n + b->len)) {
        return (RainRes_Int_Int){ .err = 2 };
    }
    uint8_t *dst = rain_bytes_mut_ptr(&e->val);
    if (b->len > 0u) rain_mem_copy(dst + old_n, b->data, b->len);
    uint32_t tot = old_n + b->len;
    dst[tot] = 0u;
    if (e->val.tag == RAIN_BYTES_HEAP_TAG) e->val.u.heap.len = tot;
    else e->val.tag = (uint8_t)tot;
    e->tick = g_wasm_mock_clock_ms;
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)b->len };
}

RainRes_Unit_Int rain_file_rename_unsynced(const Rain_Bytes *oldp, const Rain_Bytes *newp) {
    return rain_file_rename(oldp, newp);
}
RainRes_Unit_Int rain_file_rename(const Rain_Bytes *oldp, const Rain_Bytes *newp) {
    if (!wasm_valid_path(oldp) || !wasm_valid_path(newp)) return (RainRes_Unit_Int){ .err = 1 };
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return (RainRes_Unit_Int){ .err = 9 };
    Rain_WasmKv *src = wasm_kv_find(g_wasm_mock_files, oldp, false);
    if (!src) return (RainRes_Unit_Int){ .err = 1 };
    Rain_WasmKv *dst = wasm_kv_find(g_wasm_mock_files, newp, true);
    if (!dst) return (RainRes_Unit_Int){ .err = 2 };
    if (src != dst) {
        rain_drop_Bytes(&dst->val);
        dst->val = src->val;
        dst->tick = src->tick;
        dst->mode = src->mode;
        rain_mem_set(&src->val, 0, sizeof(src->val));
        rain_drop_Bytes(&src->key);
        src->used = false;
    }
    return (RainRes_Unit_Int){ .is_ok = true };
}

RainRes_Unit_Int rain_file_remove(const Rain_Bytes *path) {
    if (!wasm_valid_path(path)) return (RainRes_Unit_Int){ .err = 1 };
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return (RainRes_Unit_Int){ .err = 9 };
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_files, path, false);
    if (!e) return (RainRes_Unit_Int){ .err = 1 };
    rain_drop_Bytes(&e->key);
    rain_drop_Bytes(&e->val);
    e->used = false;
    return (RainRes_Unit_Int){ .is_ok = true };
}

bool rain_file_exists(const Rain_Bytes *path) {
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return false;
    return wasm_kv_find(g_wasm_mock_files, path, false) != NULL;
}

RainRes_File_Int rain_file_open(const Rain_Bytes *p, int64_t m) {
    (void)p; (void)m; return (RainRes_File_Int){ .err = 9 };
}
RainRes_Int_Int rain_file_read_chunk(const Rain_File *f, Rain_ByteBuf *b, int64_t m) {
    (void)f; (void)b; (void)m; return (RainRes_Int_Int){ .err = 9 };
}
RainRes_Int_Int rain_file_write_chunk(const Rain_File *f, const Rain_ByteBuf *b) {
    (void)f; (void)b; return (RainRes_Int_Int){ .err = 9 };
}
RainRes_Int_Int rain_file_seek(const Rain_File *f, int64_t o) {
    (void)f; (void)o; return (RainRes_Int_Int){ .err = 9 };
}
RainRes_Int_Int rain_file_size(const Rain_File *f) {
    (void)f; return (RainRes_Int_Int){ .err = 9 };
}
RainRes_Unit_Int rain_file_sync_fd(const Rain_File *f) {
    (void)f; return (RainRes_Unit_Int){ .err = 9 };
}
int rain_file_close(Rain_File f) { (void)f; return 0; }

bool rain_dir_list_contains(const Rain_List_Bytes *xs, const char *s, size_t n) {
    for (uint32_t i = 0u; i < xs->len; i++) {
        if (rain_bytes_raw_len(&xs->items[i]) == n &&
            rain_mem_cmp(rain_bytes_ptr(&xs->items[i]), s, n) == 0) {
            return true;
        }
    }
    return false;
}
RainRes_Unit_Int rain_dir_create(const Rain_Bytes *p) {
    (void)p; return (RainRes_Unit_Int){ .err = 9 };
}
RainRes_Bytes_Int rain_dir_temp(void) { return (RainRes_Bytes_Int){ .err = 9 }; }
RainRes_Unit_Int rain_dir_remove(const Rain_Bytes *p) {
    (void)p; return (RainRes_Unit_Int){ .err = 9 };
}
RainRes_List_Bytes_Int rain_dir_list(const Rain_Bytes *p) {
    (void)p; return (RainRes_List_Bytes_Int){ .err = 9 };
}
RainRes_FileStat_Int rain_file_stat(const Rain_Bytes *p) {
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return (RainRes_FileStat_Int){ .err = 9 };
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_files, p, false);
    if (!e) return (RainRes_FileStat_Int){ .err = 1 };
    int64_t base = 1700000000000LL;
    int64_t mtime = e->tick > INT64_MAX - base ? INT64_MAX : base + e->tick;
    return (RainRes_FileStat_Int){ .is_ok = true,
        .ok = { .size = (int64_t)rain_bytes_raw_len(&e->val), .mtime_ms = mtime } };
}
RainRes_Bytes_Int rain_file_realpath(const Rain_Bytes *p) {
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        if (!rain_file_exists(p)) return (RainRes_Bytes_Int){ .err = 1 };
        Rain_Bytes cp;
        if (!rain_clone_try_Bytes(p, &cp)) return (RainRes_Bytes_Int){ .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = cp };
    }
    return (RainRes_Bytes_Int){ .err = 9 };
}
RainRes_Unit_Int rain_file_chmod(const Rain_Bytes *p, int64_t m) {
    if (m < 0 || m > 07777LL) return (RainRes_Unit_Int){ .err = 1 };
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return (RainRes_Unit_Int){ .err = 9 };
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_files, p, false);
    if (!e) return (RainRes_Unit_Int){ .err = 1 };
    e->mode = (uint16_t)m;
    return (RainRes_Unit_Int){ .is_ok = true };
}
RainRes_Unit_Int rain_file_touch(const Rain_Bytes *p) {
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return (RainRes_Unit_Int){ .err = 9 };
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_files, p, false);
    if (!e) return (RainRes_Unit_Int){ .err = 1 };
    e->tick = g_wasm_mock_clock_ms;
    return (RainRes_Unit_Int){ .is_ok = true };
}
RainRes_Bool_Int rain_file_is_symlink(const Rain_Bytes *p) {
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        return rain_file_exists(p) ? (RainRes_Bool_Int){ .is_ok = true, .ok = false }
                                   : (RainRes_Bool_Int){ .err = 1 };
    }
    return (RainRes_Bool_Int){ .err = 9 };
}
bool rain_file_is_executable(const Rain_Bytes *p) {
    if (g_rain_caps.files_h != RAIN_CAP_MOCK) return false;
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_files, p, false);
    return e && (e->mode & 0111u) != 0u;
}
bool rain_file_matches_regular(const Rain_Bytes *path, const Rain_Bytes *data, int64_t mode) {
    if (g_rain_caps.files_h != RAIN_CAP_MOCK || mode < 0 || mode > 07777) return false;
    Rain_WasmKv *e = wasm_kv_find(g_wasm_mock_files, path, false);
    return e && e->mode == mode && rain_bytes_eq(&e->val, data);
}
RainRes_Dir_Int rain_dir_open(const Rain_Bytes *p) {
    (void)p; return (RainRes_Dir_Int){ .err = 9 };
}
int rain_dir_close(Rain_Dir d) { (void)d; return 0; }
RainRes_File_Int rain_dir_open_file(const Rain_Dir *d, const Rain_Bytes *r, int64_t m) {
    (void)d; (void)r; (void)m; return (RainRes_File_Int){ .err = 9 };
}
RainRes_FileStat_Int rain_dir_stat(const Rain_Dir *d, const Rain_Bytes *r) {
    (void)d; (void)r; return (RainRes_FileStat_Int){ .err = 9 };
}
RainRes_List_Bytes_Int rain_dir_list_dir(const Rain_Dir *d, const Rain_Bytes *r) {
    (void)d; (void)r; return (RainRes_List_Bytes_Int){ .err = 9 };
}
RainRes_Unit_Int rain_dir_create_sub(const Rain_Dir *d, const Rain_Bytes *r) {
    (void)d; (void)r; return (RainRes_Unit_Int){ .err = 9 };
}

int64_t rain_net_handler_kind(void) { return (int64_t)g_rain_caps.net_h; }
RainRes_Bytes_Int rain_net_loopback_roundtrip(const Rain_Bytes *in) {
    if (g_rain_caps.net_h == RAIN_CAP_MOCK) {
        Rain_Bytes cp;
        if (!rain_clone_try_Bytes(in, &cp)) return (RainRes_Bytes_Int){ .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = cp };
    }
    return (RainRes_Bytes_Int){ .err = 9 };
}
RainRes_Bytes_Int rain_tcp_echo_roundtrip(const Rain_Bytes *in) {
    return rain_net_loopback_roundtrip(in);
}
RainRes_TcpListener_Int rain_tcp_listen(int64_t p) {
    (void)p; return (RainRes_TcpListener_Int){ .err = 9 };
}
int64_t rain_tcp_local_port(const Rain_TcpListener *l) { return l ? (int64_t)l->port : 0LL; }
RainRes_TcpStream_Int rain_tcp_accept(const Rain_TcpListener *l) {
    (void)l; return (RainRes_TcpStream_Int){ .err = 9 };
}
RainRes_TcpStream_Int rain_tcp_accept_for(const Rain_TcpListener *l, int64_t ms) {
    (void)l; (void)ms; return (RainRes_TcpStream_Int){ .err = 9 };
}
RainRes_TcpStream_Int rain_tcp_connect_local(int64_t p) {
    (void)p; return (RainRes_TcpStream_Int){ .err = 9 };
}
RainRes_Unit_Int rain_tcp_set_timeout(const Rain_TcpStream *s, int64_t ms) {
    (void)s; (void)ms; return (RainRes_Unit_Int){ .err = 9 };
}
RainRes_Int_Int rain_tcp_send(const Rain_TcpStream *s, const Rain_Bytes *b) {
    (void)s; (void)b; return (RainRes_Int_Int){ .err = 9 };
}
RainRes_Int_Int rain_tcp_send_buf(const Rain_TcpStream *s, const Rain_ByteBuf *b) {
    (void)s; (void)b; return (RainRes_Int_Int){ .err = 9 };
}
RainRes_Int_Int rain_tcp_recv_buf(const Rain_TcpStream *s, Rain_ByteBuf *b, int64_t m) {
    (void)s; (void)b; (void)m; return (RainRes_Int_Int){ .err = 9 };
}
RainRes_Bytes_Int rain_tcp_recv(const Rain_TcpStream *s) {
    (void)s; return (RainRes_Bytes_Int){ .err = 9 };
}
int rain_tcp_close_stream(Rain_TcpStream s) { (void)s; return 0; }
int rain_tcp_close_listener(Rain_TcpListener l) { (void)l; return 0; }

RainRes_UdpSocket_Int rain_udp_bind(int64_t p) {
    (void)p; return (RainRes_UdpSocket_Int){ .err = 9 };
}
int64_t rain_udp_local_port(const Rain_UdpSocket *u) { return u ? (int64_t)u->port : 0LL; }
RainRes_Int_Int rain_udp_send_to(const Rain_UdpSocket *u, int64_t p, const Rain_ByteBuf *b) {
    (void)u; (void)p; (void)b; return (RainRes_Int_Int){ .err = 9 };
}
RainRes_Unit_Int rain_udp_set_timeout(const Rain_UdpSocket *u, int64_t ms) {
    (void)u; (void)ms; return (RainRes_Unit_Int){ .err = 9 };
}
RainRes_UdpPacket_Int rain_udp_recv_from_buf(const Rain_UdpSocket *u, Rain_ByteBuf *b, int64_t m) {
    (void)u; (void)b; (void)m; return (RainRes_UdpPacket_Int){ .err = 9 };
}
int rain_udp_close(Rain_UdpSocket u) { (void)u; return 0; }

int rain_sim_dns_register(const Rain_Bytes *h, const Rain_Bytes *ip) {
    (void)h; (void)ip; return 0;
}
RainRes_List_Bytes_Int rain_dns_resolve(const Rain_Bytes *h) {
    (void)h; return (RainRes_List_Bytes_Int){ .err = 9 };
}
RainRes_TcpListener_Int rain_tcp_listen_addr(const Rain_Bytes *h, int64_t p) {
    (void)h; (void)p; return (RainRes_TcpListener_Int){ .err = 9 };
}
RainRes_TcpStream_Int rain_tcp_connect(const Rain_Bytes *h, int64_t p) {
    (void)h; (void)p; return (RainRes_TcpStream_Int){ .err = 9 };
}
RainRes_UdpSocket_Int rain_udp_bind_addr(const Rain_Bytes *h, int64_t p) {
    (void)h; (void)p; return (RainRes_UdpSocket_Int){ .err = 9 };
}
RainRes_Int_Int rain_udp_send_to_addr(const Rain_UdpSocket *u, const Rain_Bytes *h, int64_t p,
                                      const Rain_ByteBuf *b) {
    (void)u; (void)h; (void)p; (void)b; return (RainRes_Int_Int){ .err = 9 };
}

RainRes_UnixListener_Int rain_unix_listen(const Rain_Bytes *p) {
    (void)p; return (RainRes_UnixListener_Int){ .err = 9 };
}
RainRes_UnixStream_Int rain_unix_accept(const Rain_UnixListener *l) {
    (void)l; return (RainRes_UnixStream_Int){ .err = 9 };
}
RainRes_UnixStream_Int rain_unix_connect(const Rain_Bytes *p) {
    (void)p; return (RainRes_UnixStream_Int){ .err = 9 };
}
RainRes_Int_Int rain_unix_send_buf(const Rain_UnixStream *s, const Rain_ByteBuf *b) {
    (void)s; (void)b; return (RainRes_Int_Int){ .err = 9 };
}
RainRes_Int_Int rain_unix_recv_buf(const Rain_UnixStream *s, Rain_ByteBuf *b, int64_t m) {
    (void)s; (void)b; (void)m; return (RainRes_Int_Int){ .err = 9 };
}
RainRes_Unit_Int rain_unix_set_timeout(const Rain_UnixStream *s, int64_t ms) {
    (void)s; (void)ms; return (RainRes_Unit_Int){ .err = 9 };
}
int rain_unix_close_stream(Rain_UnixStream s) { (void)s; return 0; }
int rain_unix_close_listener(Rain_UnixListener l) { (void)l; return 0; }

int rain_proc_mock_register(const Rain_Bytes *cmd, int64_t code, const Rain_Bytes *out,
                            const Rain_Bytes *err) {
    Rain_WasmMockProc *slot = NULL;
    for (uint32_t i = 0u; i < 16u; i++) {
        if (g_wasm_mock_procs[i].used && rain_bytes_eq(&g_wasm_mock_procs[i].cmd, cmd)) {
            slot = &g_wasm_mock_procs[i];
            break;
        }
        if (!g_wasm_mock_procs[i].used && slot == NULL) slot = &g_wasm_mock_procs[i];
    }
    if (!slot) return 0;
    Rain_Bytes kc = {0}, oc = {0}, ec = {0};
    if (!rain_clone_try_Bytes(cmd, &kc) || !rain_clone_try_Bytes(out, &oc) ||
        !rain_clone_try_Bytes(err, &ec)) {
        rain_drop_Bytes(&kc);
        rain_drop_Bytes(&oc);
        rain_drop_Bytes(&ec);
        return 0;
    }
    if (slot->used) {
        rain_drop_Bytes(&slot->cmd);
        rain_drop_Bytes(&slot->out);
        rain_drop_Bytes(&slot->err);
    }
    slot->used = true;
    slot->cmd = kc;
    slot->code = code;
    slot->out = oc;
    slot->err = ec;
    return 0;
}

RainRes_Int_Int rain_proc_run(const Rain_Bytes *cmd, const Rain_List_Bytes *args,
                              Rain_ByteBuf *ob, Rain_ByteBuf *eb) {
    (void)args;
    if (g_rain_caps.process_h == RAIN_CAP_MOCK) {
        for (uint32_t i = 0u; i < 16u; i++) {
            Rain_WasmMockProc *p = &g_wasm_mock_procs[i];
            if (p->used && rain_bytes_eq(&p->cmd, cmd)) {
                uint32_t ol = rain_bytes_raw_len(&p->out);
                uint32_t el = rain_bytes_raw_len(&p->err);
                if (!rain_buf_grow(ob, ol) || !rain_buf_grow(eb, el)) {
                    return (RainRes_Int_Int){ .err = 2 };
                }
                if (ol > 0u) rain_mem_copy(ob->data + ob->len, rain_bytes_ptr(&p->out), ol);
                if (el > 0u) rain_mem_copy(eb->data + eb->len, rain_bytes_ptr(&p->err), el);
                ob->len += ol;
                eb->len += el;
                return (RainRes_Int_Int){ .is_ok = true, .ok = p->code };
            }
        }
        return (RainRes_Int_Int){ .err = 1 };
    }
    return (RainRes_Int_Int){ .err = 9 };
}

RainRes_Int_Int rain_proc_run_inherit(const Rain_Bytes *cmd, const Rain_List_Bytes *args,
                                      const Rain_Bytes *cwd, const Rain_List_Bytes *env) {
    (void)args; (void)cwd; (void)env;
    if (g_rain_caps.process_h == RAIN_CAP_MOCK) {
        for (uint32_t i = 0u; i < 16u; i++) {
            Rain_WasmMockProc *p = &g_wasm_mock_procs[i];
            if (p->used && rain_bytes_eq(&p->cmd, cmd)) {
                return (RainRes_Int_Int){ .is_ok = true, .ok = p->code };
            }
        }
        return (RainRes_Int_Int){ .err = 1 };
    }
    return (RainRes_Int_Int){ .err = 9 };
}

RainRes_Int_Int rain_proc_run_ex(const Rain_Bytes *cmd, const Rain_List_Bytes *args,
                                 const Rain_List_Bytes *opts, const Rain_Bytes *stdin_data,
                                 Rain_ByteBuf *ob, Rain_ByteBuf *eb) {
    (void)opts; (void)stdin_data;
    return rain_proc_run(cmd, args, ob, eb);
}

void rain_signal_scope_enter(Rain_SignalFrame *frame, bool is_os) {
    rain_mem_set(frame, 0, sizeof(*frame));
    frame->prev_caps = g_rain_caps;
    frame->is_os = is_os;
    g_rain_caps.signal_h = is_os ? RAIN_CAP_OS : RAIN_CAP_MOCK;
    g_rain_caps.sig_frame = frame;
}

void rain_signal_scope_exit(void *raw) {
    Rain_SignalFrame *frame = (Rain_SignalFrame *)raw;
    g_rain_caps = frame->prev_caps;
}

RainRes_Unit_Int rain_signal_listen(int64_t sig) {
    if (sig <= 0LL || sig >= 32LL || g_rain_caps.sig_frame == NULL) {
        return (RainRes_Unit_Int){ .err = 1 };
    }
    if (g_rain_caps.signal_h == RAIN_CAP_MOCK) {
        atomic_fetch_or(&g_rain_caps.sig_frame->mock.enabled, 1u << (unsigned)sig);
        return (RainRes_Unit_Int){ .is_ok = true };
    }
    return (RainRes_Unit_Int){ .err = 9 };
}

int rain_signal_mock_raise(int64_t sig) {
    if (sig > 0LL && sig < 32LL && g_rain_caps.signal_h == RAIN_CAP_MOCK &&
        g_rain_caps.sig_frame != NULL) {
        unsigned bit = 1u << (unsigned)sig;
        if ((atomic_load(&g_rain_caps.sig_frame->mock.enabled) & bit) != 0u) {
            atomic_fetch_or(&g_rain_caps.sig_frame->mock.pending, bit);
        }
    }
    return 0;
}

int64_t rain_signal_poll(void) {
    if (g_rain_caps.signal_h != RAIN_CAP_MOCK || g_rain_caps.sig_frame == NULL) return 0LL;
    unsigned pend = atomic_load(&g_rain_caps.sig_frame->mock.pending);
    if (pend == 0u) return 0LL;
    for (unsigned s = 1u; s < 32u; s++) {
        unsigned bit = 1u << s;
        if ((pend & bit) != 0u) {
            atomic_fetch_and(&g_rain_caps.sig_frame->mock.pending, ~bit);
            return (int64_t)s;
        }
    }
    return 0LL;
}

RainRes_Int_Int rain_signal_wait(int64_t ms) {
    (void)ms;
    if (g_rain_caps.signal_h != RAIN_CAP_MOCK) return (RainRes_Int_Int){ .err = 9 };
    int64_t got = rain_signal_poll();
    if (got > 0LL) return (RainRes_Int_Int){ .is_ok = true, .ok = got };
    return (RainRes_Int_Int){ .err = 4 };
}

#if RAIN_WASM_WASI
extern int main(int argc, char **argv);

__attribute__((weak)) int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    return 0;
}

__attribute__((weak, visibility("default"))) void _start(void) {
    wasi_ensure_args();
    int rc = main(g_rain_argc, g_rain_argv);
    rain_wasm_mock_cleanup();
    const char *chk = rain_wasm_getenv_cstr("RAIN_CHECK_LEAKS");
    int64_t live = rain_wasm_live_allocs();
    if (chk && chk[0] == '1' && live != 0LL) {
        const char *msg = "RAIN_LEAK_DETECTED\n";
        rain_wasm_write_fd(2, (const uint8_t *)msg, cap_cstr_len(msg));
        wasi_proc_exit(99u);
    }
    wasi_proc_exit((uint32_t)rc);
}
#endif
