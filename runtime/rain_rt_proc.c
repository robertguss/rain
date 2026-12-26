#include "rain_rt_internal.h"
#if defined(__linux__) || defined(__APPLE__)
#include <sys/xattr.h>
#endif

extern char **environ;

RainRes_Bytes_Int rain_env_cwd(void) {
    if (g_rain_caps.env_h == RAIN_CAP_MOCK) {
        Rain_Bytes out;
        if (!rain_bytes_from_raw((const uint8_t *)".", 1u, &out))
            return (RainRes_Bytes_Int){ .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
    }
    if (g_rain_caps.env_h != RAIN_CAP_OS) return (RainRes_Bytes_Int){ .err = 9 };
#ifdef RAIN_SIM_MODE
    Rain_Bytes out;
    if (!rain_bytes_from_raw((const uint8_t *)".", 1u, &out))
        return (RainRes_Bytes_Int){ .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
#else
    char buf[4096];
    if (getcwd(buf, sizeof(buf)) == NULL) return (RainRes_Bytes_Int){ .err = 1 };
    Rain_Bytes out;
    if (!rain_bytes_from_raw((const uint8_t *)buf, (uint32_t)strlen(buf), &out))
        return (RainRes_Bytes_Int){ .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
#endif
}

RainRes_Bytes_Int rain_env_exe_path(void) {
    if (g_rain_caps.env_h == RAIN_CAP_MOCK) {
        Rain_Bytes out;
        if (!rain_bytes_from_raw((const uint8_t *)"/mock/exe", 9u, &out))
            return (RainRes_Bytes_Int){ .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
    }
    if (g_rain_caps.env_h != RAIN_CAP_OS) return (RainRes_Bytes_Int){ .err = 9 };
#ifdef RAIN_SIM_MODE
    Rain_Bytes out;
    if (!rain_bytes_from_raw((const uint8_t *)"/mock/exe", 9u, &out))
        return (RainRes_Bytes_Int){ .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
#else
    char raw[4096];
#ifdef __APPLE__
    uint32_t sz = (uint32_t)sizeof(raw);
    if (_NSGetExecutablePath(raw, &sz) != 0) return (RainRes_Bytes_Int){ .err = 1 };
    char resolved[4096];
    const char *src = realpath(raw, resolved) ? resolved : raw;
#elif defined(__linux__)
    ssize_t n = readlink("/proc/self/exe", raw, sizeof(raw) - 1u);
    if (n <= 0 || (size_t)n >= sizeof(raw)) return (RainRes_Bytes_Int){ .err = 1 };
    raw[n] = '\0';
    const char *src = raw;
#else
    return (RainRes_Bytes_Int){ .err = 1 };
#endif
    Rain_Bytes out;
    if (!rain_bytes_from_raw((const uint8_t *)src, (uint32_t)strlen(src), &out))
        return (RainRes_Bytes_Int){ .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
#endif
}

int64_t rain_env_cpu_count(void) {
    if (g_rain_caps.env_h != RAIN_CAP_OS) return 1LL;
#ifdef RAIN_SIM_MODE
    return 1LL;
#else
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < 1L) return 1LL;
    if (n > 1024L) return 1024LL;
    return (int64_t)n;
#endif
}

Rain_Bytes rain_env_platform(void) {
#if defined(__APPLE__) && defined(__aarch64__)
    const char *s = "macos-aarch64";
#elif defined(__APPLE__) && defined(__x86_64__)
    const char *s = "macos-x86_64";
#elif defined(__linux__) && defined(__x86_64__)
    const char *s = "linux-x86_64";
#elif defined(__linux__) && defined(__aarch64__)
    const char *s = "linux-aarch64";
#else
    const char *s = "unknown";
#endif
    Rain_Bytes out;
    bool ok = rain_bytes_from_raw((const uint8_t *)s, (uint32_t)strlen(s), &out);
    assert(ok);
    return out;
}

RainRes_Bytes_Int rain_file_realpath(const Rain_Bytes *path) {
    if (!rain_valid_path(path)) return (RainRes_Bytes_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_realpath"))
        return (RainRes_Bytes_Int){ .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        if (!rain_file_exists(path)) return (RainRes_Bytes_Int){ .err = 1 };
        Rain_Bytes cp;
        if (!rain_clone_try_Bytes(path, &cp)) return (RainRes_Bytes_Int){ .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = cp };
    }
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        if (!rain_file_exists(path)) return (RainRes_Bytes_Int){ .err = 1 };
        Rain_Bytes cp;
        if (!rain_clone_try_Bytes(path, &cp)) return (RainRes_Bytes_Int){ .err = 2 };
        return (RainRes_Bytes_Int){ .is_ok = true, .ok = cp };
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS) return (RainRes_Bytes_Int){ .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf)) return (RainRes_Bytes_Int){ .err = 1 };
    char resolved[4096];
    if (realpath(pbuf, resolved) == NULL) return (RainRes_Bytes_Int){ .err = 1 };
    Rain_Bytes out;
    if (!rain_bytes_from_raw((const uint8_t *)resolved, (uint32_t)strlen(resolved), &out))
        return (RainRes_Bytes_Int){ .err = 2 };
    return (RainRes_Bytes_Int){ .is_ok = true, .ok = out };
}

typedef enum { RAIN_CHMOD, RAIN_TOUCH, RAIN_EXECUTABLE } Rain_MetaOp;

static bool rain_virtual_file_op(const Rain_Bytes *path, Rain_MetaOp op, uint16_t mode) {
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        (void)pthread_mutex_lock(&g_rain_sim_mu);
        bool ok = false;
        for (uint32_t i = 0u; i < 32u; i++) {
            Rain_SimFile *f = &g_rain_sim_files[i];
            if (!f->used || !rain_sim_path_eq(f->path, f->path_len, path)) continue;
            if (op == RAIN_CHMOD) f->mode = mode;
            if (op == RAIN_TOUCH) f->tick = g_rain_sim_clock;
            if (op != RAIN_EXECUTABLE) f->dirty = true;
            ok = op != RAIN_EXECUTABLE || (f->mode & 0111u) != 0u;
            break;
        }
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return ok;
    }
#endif
    Rain_MockStore *store = rain_mock_current(false);
    (void)pthread_mutex_lock(&g_rain_mock_mu);
    Rain_MockEntry *e = rain_mock_find_in(store, path, false, false);
    if (e && op == RAIN_CHMOD) e->mode = mode;
    if (e && op == RAIN_TOUCH) e->tick = g_rain_mock_clock_ms;
    bool ok = e && (op != RAIN_EXECUTABLE || (e->mode & 0111u) != 0u);
    (void)pthread_mutex_unlock(&g_rain_mock_mu);
    return ok;
}

static bool rain_virtual_files(void) {
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) return true;
#endif
    return g_rain_caps.files_h == RAIN_CAP_MOCK;
}

RainRes_Unit_Int rain_file_chmod(const Rain_Bytes *path, int64_t mode) {
    if (!rain_valid_path(path) || mode < 0 || mode > 07777LL)
        return (RainRes_Unit_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_chmod"))
        return (RainRes_Unit_Int){ .err = 10 };
    if (rain_virtual_files()) {
        if (!rain_virtual_file_op(path, RAIN_CHMOD, (uint16_t)mode))
            return (RainRes_Unit_Int){ .err = 1 };
        return (RainRes_Unit_Int){ .is_ok = true };
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS) return (RainRes_Unit_Int){ .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf)) return (RainRes_Unit_Int){ .err = 1 };
    if (chmod(pbuf, (mode_t)(mode & 07777LL)) != 0) return (RainRes_Unit_Int){ .err = 1 };
    return (RainRes_Unit_Int){ .is_ok = true };
}

RainRes_Unit_Int rain_file_touch(const Rain_Bytes *path) {
    if (!rain_valid_path(path)) return (RainRes_Unit_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_touch"))
        return (RainRes_Unit_Int){ .err = 10 };
    if (rain_virtual_files()) {
        if (!rain_virtual_file_op(path, RAIN_TOUCH, 0u)) return (RainRes_Unit_Int){ .err = 1 };
        return (RainRes_Unit_Int){ .is_ok = true };
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS) return (RainRes_Unit_Int){ .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf)) return (RainRes_Unit_Int){ .err = 1 };
    if (utimensat(AT_FDCWD, pbuf, NULL, 0) != 0) return (RainRes_Unit_Int){ .err = 1 };
    return (RainRes_Unit_Int){ .is_ok = true };
}

RainRes_Bool_Int rain_file_is_symlink(const Rain_Bytes *path) {
    if (!rain_valid_path(path)) return (RainRes_Bool_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_is_symlink"))
        return (RainRes_Bool_Int){ .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        return rain_file_exists(path) ? (RainRes_Bool_Int){ .is_ok = true, .ok = false }
                                      : (RainRes_Bool_Int){ .err = 1 };
    }
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        return rain_file_exists(path) ? (RainRes_Bool_Int){ .is_ok = true, .ok = false }
                                      : (RainRes_Bool_Int){ .err = 1 };
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS) return (RainRes_Bool_Int){ .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf)) return (RainRes_Bool_Int){ .err = 1 };
    struct stat st;
    if (lstat(pbuf, &st) != 0) return (RainRes_Bool_Int){ .err = 1 };
    return (RainRes_Bool_Int){ .is_ok = true, .ok = S_ISLNK(st.st_mode) };
}

bool rain_file_is_executable(const Rain_Bytes *path) {
    if (!rain_valid_path(path)) return false;
    if (rain_virtual_files()) return rain_virtual_file_op(path, RAIN_EXECUTABLE, 0u);
    if (g_rain_caps.files_h != RAIN_CAP_OS) return false;
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf)) return false;
    struct stat st;
    if (stat(pbuf, &st) != 0 || S_ISDIR(st.st_mode)) return false;
    return access(pbuf, X_OK) == 0;
}

static bool rain_virtual_file_matches(const Rain_Bytes *path, const Rain_Bytes *data,
                                      uint16_t mode) {
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        bool ok = false;
        (void)pthread_mutex_lock(&g_rain_sim_mu);
        for (uint32_t i = 0; i < 32u; i++) {
            Rain_SimFile *f = &g_rain_sim_files[i];
            if (!f->used || !rain_sim_path_eq(f->path, f->path_len, path)) continue;
            ok = f->mode == mode && f->plen == rain_bytes_raw_len(data) &&
                 (!f->plen || memcmp(f->pending, rain_bytes_ptr(data), f->plen) == 0);
            break;
        }
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return ok;
    }
#endif
    assert(g_rain_caps.files_h == RAIN_CAP_MOCK);
    Rain_MockStore *store = rain_mock_current(false);
    (void)pthread_mutex_lock(&g_rain_mock_mu);
    Rain_MockEntry *e = rain_mock_find_in(store, path, false, false);
    bool ok = e && e->mode == mode && rain_bytes_eq(&e->value, data);
    (void)pthread_mutex_unlock(&g_rain_mock_mu);
    return ok;
}

static bool rain_file_unchanged(const struct stat *a, const struct stat *b) {
    if (a->st_dev != b->st_dev || a->st_ino != b->st_ino || a->st_size != b->st_size ||
        a->st_uid != b->st_uid || a->st_gid != b->st_gid || a->st_mode != b->st_mode ||
        a->st_nlink != b->st_nlink) return false;
#ifdef __APPLE__
    return a->st_flags == 0 && b->st_flags == 0 &&
           a->st_ctimespec.tv_sec == b->st_ctimespec.tv_sec &&
           a->st_ctimespec.tv_nsec == b->st_ctimespec.tv_nsec;
#else
    return a->st_ctim.tv_sec == b->st_ctim.tv_sec && a->st_ctim.tv_nsec == b->st_ctim.tv_nsec;
#endif
}

static bool rain_plain_file_bytes(int fd, const Rain_Bytes *data) {
    assert(fd >= 0);
#if defined(__linux__)
    if (flistxattr(fd, NULL, 0) != 0) return false;
#elif defined(__APPLE__)
    if (flistxattr(fd, NULL, 0, 0) != 0) return false;
#else
    return false;
#endif
    uint8_t block[8192];
    const uint8_t *bytes = rain_bytes_ptr(data);
    uint32_t count = rain_bytes_raw_len(data);
    for (uint32_t offset = 0; offset < count;) {
        size_t n = count - offset;
        if (n > sizeof(block)) n = sizeof(block);
        ssize_t got = read(fd, block, n);
        if (got <= 0 || memcmp(block, bytes + offset, (size_t)got) != 0) return false;
        assert((size_t)got <= n);
        offset += (uint32_t)got;
    }
    return read(fd, block, 1) == 0;
}

bool rain_file_matches_regular(const Rain_Bytes *path, const Rain_Bytes *data, int64_t mode) {
    if (!rain_valid_path(path) || mode < 0 || mode > 07777) return false;
    if (rain_virtual_files()) return rain_virtual_file_matches(path, data, (uint16_t)mode);
    if (g_rain_caps.files_h != RAIN_CAP_OS) return false;
    char pbuf[1025];
    struct stat before, opened, after;
    if (!rain_cpath_copy(path, pbuf) || lstat(pbuf, &before) != 0) return false;
    if (!S_ISREG(before.st_mode) || before.st_nlink != 1 || (before.st_mode & 07777) != mode ||
        before.st_uid != geteuid() || before.st_gid != getegid() ||
        before.st_size != rain_bytes_raw_len(data)) return false;
    int fd = open(pbuf, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC | O_NOCTTY);
    if (fd < 0) return false;
    bool ok = fstat(fd, &opened) == 0 && rain_file_unchanged(&before, &opened) &&
              rain_plain_file_bytes(fd, data) && lstat(pbuf, &after) == 0 &&
              rain_file_unchanged(&opened, &after);
    return close(fd) == 0 && ok;
}

#ifndef RAIN_SIM_MODE
static void rain_strv_free(char **v) {
    if (!v) return;
    for (size_t i = 0u; v[i] != NULL; i++) free(v[i]);
    free(v);
}

static char **rain_proc_build_argv(const Rain_Bytes *cmd, const Rain_List_Bytes *args,
                                   int *err_out) {
    if (!rain_valid_path(cmd) || args->len > 4096u) { *err_out = 1; return NULL; }
    for (uint32_t i = 0u; i < args->len; i++) {
        const Rain_Bytes *a = &args->items[i];
        if (memchr(rain_bytes_ptr(a), 0, rain_bytes_raw_len(a))) { *err_out = 1; return NULL; }
    }
    char **argv = (char **)calloc((size_t)args->len + 2u, sizeof(char *));
    if (!argv) { *err_out = 2; return NULL; }
    uint32_t cl = rain_bytes_raw_len(cmd);
    argv[0] = (char *)malloc((size_t)cl + 1u);
    if (!argv[0]) { free(argv); *err_out = 2; return NULL; }
    memcpy(argv[0], rain_bytes_ptr(cmd), cl);
    argv[0][cl] = '\0';
    for (uint32_t i = 0u; i < args->len; i++) {
        uint32_t al = rain_bytes_raw_len(&args->items[i]);
        argv[i + 1u] = (char *)malloc((size_t)al + 1u);
        if (!argv[i + 1u]) { rain_strv_free(argv); *err_out = 2; return NULL; }
        if (al > 0u) memcpy(argv[i + 1u], rain_bytes_ptr(&args->items[i]), al);
        argv[i + 1u][al] = '\0';
    }
    *err_out = 0;
    return argv;
}

typedef struct {
    const uint8_t *ptr;
    uint32_t len;
    bool is_unset;
} Rain_EnvMod;

static bool rain_env_key_match(const char *entry, const uint8_t *key, uint32_t klen) {
    return strncmp(entry, (const char *)key, (size_t)klen) == 0 && entry[klen] == '=';
}

static bool rain_env_mod_touched(const Rain_EnvMod *mods, uint32_t nmods, const char *entry) {
    for (uint32_t i = 0u; i < nmods; i++) {
        const uint8_t *p = mods[i].ptr;
        uint32_t klen = mods[i].len;
        if (!mods[i].is_unset) {
            const uint8_t *eq = (const uint8_t *)memchr(p, '=', klen);
            if (!eq) continue;
            klen = (uint32_t)(eq - p);
        }
        if (rain_env_key_match(entry, p, klen)) return true;
    }
    return false;
}

static char **rain_proc_build_envp(const Rain_EnvMod *mods, uint32_t nmods, int *err_out) {
    size_t base_n = 0u;
    if (environ != NULL) {
        while (environ[base_n] != NULL) base_n += 1u;
    }
    char **out = (char **)calloc(base_n + (size_t)nmods + 1u, sizeof(char *));
    if (!out) { *err_out = 2; return NULL; }
    size_t pos = 0u;
    for (size_t i = 0u; i < base_n; i++) {
        if (rain_env_mod_touched(mods, nmods, environ[i])) continue;
        size_t sl = strlen(environ[i]);
        out[pos] = (char *)malloc(sl + 1u);
        if (!out[pos]) { rain_strv_free(out); *err_out = 2; return NULL; }
        memcpy(out[pos], environ[i], sl + 1u);
        pos += 1u;
    }
    for (uint32_t i = 0u; i < nmods; i++) {
        const uint8_t *p = mods[i].ptr;
        const uint8_t *eq = (const uint8_t *)memchr(p, '=', mods[i].len);
        assert((eq == NULL) == mods[i].is_unset);
        uint32_t klen = eq ? (uint32_t)(eq - p) : mods[i].len;
        size_t j = 0u;
        while (j < pos && !rain_env_key_match(out[j], p, klen)) j++;
        if (mods[i].is_unset) {
            if (j < pos) {
                free(out[j]);
                memmove(out + j, out + j + 1u, (pos - j) * sizeof(*out));
                pos--;
            }
            continue;
        }
        char *cp = (char *)malloc((size_t)mods[i].len + 1u);
        if (!cp) { rain_strv_free(out); *err_out = 2; return NULL; }
        memcpy(cp, p, mods[i].len);
        cp[mods[i].len] = '\0';
        free(out[j]);
        out[j] = cp;
        if (j == pos) pos++;
    }
    *err_out = 0;
    return out;
}

typedef struct {
    char cwd[1025];
    bool has_cwd;
    int64_t timeout_ms;
    Rain_EnvMod *mods;
    uint32_t nmods;
} Rain_ProcOpts;

static bool rain_parse_pos_i64(const uint8_t *p, uint32_t n, int64_t *out) {
    if (n == 0u || n > 18u) return false;
    int64_t v = 0;
    for (uint32_t i = 0u; i < n; i++) {
        if (p[i] < (uint8_t)'0' || p[i] > (uint8_t)'9') return false;
        v = v * 10LL + (int64_t)(p[i] - (uint8_t)'0');
    }
    *out = v;
    return true;
}

static int rain_proc_parse_opts(const Rain_List_Bytes *opts, Rain_ProcOpts *po) {
    memset(po, 0, sizeof(*po));
    if (opts->len > 512u) return 1;
    if (opts->len > 0u) {
        po->mods = (Rain_EnvMod *)calloc(opts->len, sizeof(Rain_EnvMod));
        if (!po->mods) return 2;
    }
    for (uint32_t i = 0u; i < opts->len; i++) {
        const Rain_Bytes *it = &opts->items[i];
        const uint8_t *p = rain_bytes_ptr(it);
        uint32_t n = rain_bytes_raw_len(it);
        if (memchr(p, 0, n) != NULL) return 1;
        if (n >= 4u && memcmp(p, "cwd=", 4u) == 0) {
            uint32_t cl = n - 4u;
            if (cl == 0u || cl > 1024u) return 1;
            memcpy(po->cwd, p + 4u, cl);
            po->cwd[cl] = '\0';
            po->has_cwd = true;
        } else if (n >= 11u && memcmp(p, "timeout_ms=", 11u) == 0) {
            if (!rain_parse_pos_i64(p + 11u, n - 11u, &po->timeout_ms)) return 1;
        } else if (n > 4u && memcmp(p, "env:", 4u) == 0) {
            const uint8_t *eq = (const uint8_t *)memchr(p + 4u, '=', n - 4u);
            if (!eq || eq == p + 4u) return 1;
            po->mods[po->nmods++] = (Rain_EnvMod){ p + 4u, n - 4u, false };
        } else if (n > 6u && memcmp(p, "unset:", 6u) == 0) {
            if (memchr(p + 6u, '=', n - 6u) != NULL) return 1;
            po->mods[po->nmods++] = (Rain_EnvMod){ p + 6u, n - 6u, true };
        } else {
            return 1;
        }
    }
    return 0;
}

static int rain_proc_stdin_pair(int sp[2]) {
    if (socketpair(AF_UNIX, SOCK_STREAM, 0, sp) != 0) return -1;
    for (int i = 0; i < 2; i++) {
        if (sp[i] <= STDERR_FILENO) {
            int hi = fcntl(sp[i], F_DUPFD_CLOEXEC, 3);
            if (hi < 0) goto fail;
            close(sp[i]);
            sp[i] = hi;
        } else if (fcntl(sp[i], F_SETFD, FD_CLOEXEC) != 0) {
            goto fail;
        }
    }
    int fl = fcntl(sp[1], F_GETFL, 0);
    if (fl < 0 || fcntl(sp[1], F_SETFL, fl | O_NONBLOCK) != 0) goto fail;
#ifdef SO_NOSIGPIPE
    int one = 1;
    (void)setsockopt(sp[1], SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    return 0;
fail:
    close(sp[0]);
    close(sp[1]);
    return -1;
}

static int rain_proc_fork_exec(pid_t *pid_out, char **argv, char **envp,
                               const char *cwd, int in_fd, int out_fd, int err_fd,
                               bool new_pgroup) {
    pid_t child = fork();
    if (child < 0) return 1;
    if (child == 0) {
        if (new_pgroup) (void)setpgid(0, 0);
        sigset_t empty_mask;
        sigemptyset(&empty_mask);
        (void)sigprocmask(SIG_SETMASK, &empty_mask, NULL);
        if (cwd != NULL && chdir(cwd) != 0) _exit(127);
        if (in_fd >= 0) {
            if (dup2(in_fd, STDIN_FILENO) < 0) _exit(127);
        } else if (out_fd >= 0 || err_fd >= 0) {
            int dn = open("/dev/null", O_RDONLY);
            if (dn < 0 || dup2(dn, STDIN_FILENO) < 0) _exit(127);
        }
        if (out_fd >= 0 && dup2(out_fd, STDOUT_FILENO) < 0) _exit(127);
        if (err_fd >= 0 && dup2(err_fd, STDERR_FILENO) < 0) _exit(127);
        rain_proc_close_fds_from(3);
        if (envp != NULL) environ = envp;
        execvp(argv[0], argv);
        _exit(127);
    }
    *pid_out = child;
    return 0;
}

static void rain_proc_kill_tree(pid_t pid) {
    (void)kill(-pid, SIGKILL);
    (void)kill(pid, SIGKILL);
}

static int rain_proc_pump_io(pid_t pid, int in_fd, const uint8_t *in_p, uint32_t in_len,
                             int out_fd, int err_fd, Rain_ByteBuf *ob, Rain_ByteBuf *eb,
                             int64_t deadline, bool *timed_out) {
    struct pollfd pf[3];
    pf[0].fd = out_fd; pf[0].events = POLLIN;
    pf[1].fd = err_fd; pf[1].events = POLLIN;
    pf[2].fd = in_fd; pf[2].events = POLLOUT;
    int open_n = (out_fd >= 0 ? 1 : 0) + (err_fd >= 0 ? 1 : 0) + (in_fd >= 0 ? 1 : 0);
    uint32_t in_off = 0u;
    int err = 0;
    uint8_t tmp[4096];
#ifdef MSG_NOSIGNAL
    int sflags = MSG_NOSIGNAL;
#else
    int sflags = 0;
#endif
    while (open_n > 0) {
        int wait_ms = -1;
        if (deadline > 0) {
            int64_t rem = deadline - rain_monotonic_ms();
            if (rem <= 0) { *timed_out = true; rain_proc_kill_tree(pid); break; }
            wait_ms = rem > (int64_t)INT_MAX ? INT_MAX : (int)rem;
        }
        int pr = poll(pf, 3u, wait_ms);
        if (pr < 0 && errno == EINTR) continue;
        if (pr < 0) { err = 1; break; }
        if (pr == 0) continue;
        if (pf[2].fd >= 0 && (pf[2].revents & (POLLOUT | POLLERR | POLLHUP)) != 0) {
            ssize_t nw = send(pf[2].fd, in_p + in_off, (size_t)(in_len - in_off), sflags);
            if (nw > 0) {
                in_off += (uint32_t)nw;
                if (in_off >= in_len) { close(pf[2].fd); pf[2].fd = -1; open_n -= 1; }
            } else if (nw < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)) {
                (void)0;
            } else {
                close(pf[2].fd); pf[2].fd = -1; open_n -= 1;
            }
        }
        for (int k = 0; k < 2; k++) {
            if (pf[k].fd < 0 || pf[k].revents == 0) continue;
            ssize_t n = read(pf[k].fd, tmp, sizeof(tmp));
            if (n > 0) {
                Rain_ByteBuf *dst = (k == 0) ? ob : eb;
                if (!rain_buf_grow(dst, (uint32_t)n)) { err = 2; }
                else { memcpy(dst->data + dst->len, tmp, (size_t)n); dst->len += (uint32_t)n; }
            } else if (n == 0 || (n < 0 && errno != EINTR)) {
                if (n < 0) err = 1;
                close(pf[k].fd); pf[k].fd = -1; open_n -= 1;
            }
        }
    }
    for (int k = 0; k < 3; k++) { if (pf[k].fd >= 0) close(pf[k].fd); }
    return err;
}

static int rain_proc_wait_child(pid_t pid, int64_t deadline, bool *timed_out, int *st_out) {
    if (deadline <= 0 || *timed_out) {
        pid_t w;
        do { w = waitpid(pid, st_out, 0); } while (w < 0 && errno == EINTR);
        return w == pid ? 0 : 1;
    }
    for (;;) {
        pid_t w = waitpid(pid, st_out, WNOHANG);
        if (w == pid) return 0;
        if (w < 0) {
            if (errno == EINTR) continue;
            return 1;
        }
        if (rain_monotonic_ms() >= deadline) {
            *timed_out = true;
            rain_proc_kill_tree(pid);
            do { w = waitpid(pid, st_out, 0); } while (w < 0 && errno == EINTR);
            return w == pid ? 0 : 1;
        }
        struct timespec ts = { .tv_sec = 0, .tv_nsec = 5000000L };
        (void)nanosleep(&ts, NULL);
    }
}
#endif

RainRes_Int_Int rain_proc_run_inherit(const Rain_Bytes *cmd, const Rain_List_Bytes *args,
                                      const Rain_Bytes *cwd, const Rain_List_Bytes *env) {
    if (g_rain_caps.process_h != RAIN_CAP_MOCK && g_rain_caps.process_h != RAIN_CAP_OS)
        return (RainRes_Int_Int){ .err = 9 };
    if (g_rain_caps.process_h == RAIN_CAP_MOCK) return rain_proc_run_mock(cmd, NULL, NULL);
#ifdef RAIN_SIM_MODE
    (void)args; (void)cwd; (void)env;
    return rain_proc_run_mock(cmd, NULL, NULL);
#else
    char cwd_buf[1025];
    const char *cwd_ptr = NULL;
    if (rain_bytes_raw_len(cwd) > 0u) {
        if (!rain_cpath_copy(cwd, cwd_buf)) return (RainRes_Int_Int){ .err = 1 };
        cwd_ptr = cwd_buf;
    }
    if (env->len > 512u) return (RainRes_Int_Int){ .err = 1 };
    int aerr = 0;
    char **argv = rain_proc_build_argv(cmd, args, &aerr);
    if (!argv) return (RainRes_Int_Int){ .err = aerr };
    Rain_EnvMod *mods = env->len ? (Rain_EnvMod *)calloc(env->len, sizeof(Rain_EnvMod)) : NULL;
    if (env->len && !mods) { rain_strv_free(argv); return (RainRes_Int_Int){ .err = 2 }; }
    for (uint32_t i = 0u; i < env->len; i++) {
        const uint8_t *p = rain_bytes_ptr(&env->items[i]);
        uint32_t n = rain_bytes_raw_len(&env->items[i]);
        if (n == 0u || memchr(p, 0, n) != NULL) {
            free(mods); rain_strv_free(argv); return (RainRes_Int_Int){ .err = 1 };
        }
        const uint8_t *eq = (const uint8_t *)memchr(p, '=', n);
        if (eq == p) { free(mods); rain_strv_free(argv); return (RainRes_Int_Int){ .err = 1 }; }
        mods[i] = (Rain_EnvMod){ p, n, eq == NULL };
    }
    int eerr = 0;
    char **envp = env->len ? rain_proc_build_envp(mods, env->len, &eerr) : NULL;
    free(mods);
    if (env->len && !envp) { rain_strv_free(argv); return (RainRes_Int_Int){ .err = eerr }; }
    pid_t pid = 0;
    int frc = rain_proc_fork_exec(&pid, argv, envp, cwd_ptr, -1, -1, -1, false);
    rain_strv_free(argv);
    rain_strv_free(envp);
    if (frc != 0) return (RainRes_Int_Int){ .err = 1 };
    int st = 0;
    pid_t w;
    do { w = waitpid(pid, &st, 0); } while (w < 0 && errno == EINTR);
    if (w != pid || !(WIFEXITED(st) || WIFSIGNALED(st))) return (RainRes_Int_Int){ .err = 1 };
    int64_t code = WIFEXITED(st) ? (int64_t)WEXITSTATUS(st) : (128LL + (int64_t)WTERMSIG(st));
    return (RainRes_Int_Int){ .is_ok = true, .ok = code };
#endif
}

RainRes_Int_Int rain_proc_run_ex(const Rain_Bytes *cmd, const Rain_List_Bytes *args,
                                 const Rain_List_Bytes *opts, const Rain_Bytes *stdin_data,
                                 Rain_ByteBuf *ob, Rain_ByteBuf *eb) {
    if (g_rain_caps.process_h != RAIN_CAP_MOCK && g_rain_caps.process_h != RAIN_CAP_OS)
        return (RainRes_Int_Int){ .err = 9 };
    if (g_rain_caps.process_h == RAIN_CAP_MOCK) return rain_proc_run_mock(cmd, ob, eb);
#ifdef RAIN_SIM_MODE
    (void)args; (void)opts; (void)stdin_data;
    return rain_proc_run_mock(cmd, ob, eb);
#else
    Rain_ProcOpts po;
    int perr = rain_proc_parse_opts(opts, &po);
    if (perr != 0) { free(po.mods); return (RainRes_Int_Int){ .err = perr }; }
    int aerr = 0;
    char **argv = rain_proc_build_argv(cmd, args, &aerr);
    if (!argv) { free(po.mods); return (RainRes_Int_Int){ .err = aerr }; }
    int eerr = 0;
    char **envp = po.nmods ? rain_proc_build_envp(po.mods, po.nmods, &eerr) : NULL;
    free(po.mods);
    if (po.nmods && !envp) { rain_strv_free(argv); return (RainRes_Int_Int){ .err = eerr }; }
    uint32_t in_len = rain_bytes_raw_len(stdin_data);
    int op[2] = {-1, -1}, ep[2] = {-1, -1}, ip[2] = {-1, -1};
    int frc = 1;
    pid_t pid = 0;
    if (rain_proc_pipe(op) == 0 && rain_proc_pipe(ep) == 0 &&
        (in_len == 0u || rain_proc_stdin_pair(ip) == 0)) {
        frc = rain_proc_fork_exec(&pid, argv, envp, po.has_cwd ? po.cwd : NULL,
                                  ip[0], op[1], ep[1], po.timeout_ms > 0);
    }
    if (op[1] >= 0) close(op[1]);
    if (ep[1] >= 0) close(ep[1]);
    if (ip[0] >= 0) close(ip[0]);
    rain_strv_free(argv);
    rain_strv_free(envp);
    if (frc != 0) {
        if (op[0] >= 0) close(op[0]);
        if (ep[0] >= 0) close(ep[0]);
        if (ip[1] >= 0) close(ip[1]);
        return (RainRes_Int_Int){ .err = 1 };
    }
    int64_t dl = po.timeout_ms > 0 ? rain_time_add(rain_monotonic_ms(), po.timeout_ms) : 0;
    bool timed_out = false;
    int derr = rain_proc_pump_io(pid, ip[1], rain_bytes_ptr(stdin_data), in_len,
                                 op[0], ep[0], ob, eb, dl, &timed_out);
    int st = 0;
    int werr = rain_proc_wait_child(pid, dl, &timed_out, &st);
    if (timed_out) return (RainRes_Int_Int){ .err = 11 };
    if (werr != 0 || !(WIFEXITED(st) || WIFSIGNALED(st))) return (RainRes_Int_Int){ .err = 1 };
    if (derr != 0) return (RainRes_Int_Int){ .err = derr };
    int64_t code = WIFEXITED(st) ? (int64_t)WEXITSTATUS(st) : (128LL + (int64_t)WTERMSIG(st));
    return (RainRes_Int_Int){ .is_ok = true, .ok = code };
#endif
}
