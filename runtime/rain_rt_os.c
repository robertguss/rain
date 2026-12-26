#include "rain_rt_internal.h"

static inline bool rain_rel_path_safe(const uint8_t *p, uint32_t len,
                                      bool allow_dot) {
    if (len == 0u) return allow_dot;
    if (len > 512u) return false;
    if (allow_dot && len == 1u && p[0] == '.') return true;
    if (p[0] == '/' || p[len - 1u] == '/') return false;
    uint32_t seg_start = 0u;
    for (uint32_t i = 0u; i <= len; i++) {
        uint8_t c = (i < len) ? p[i] : (uint8_t)'/';
        if (i < len && (c == 0u || c == '\\')) return false;
        if (c == '/') {
            uint32_t slen = i - seg_start;
            if (slen == 0u || slen > 255u) return false;
            if (slen == 1u && p[seg_start] == '.') return false;
            if (slen == 2u && p[seg_start] == '.' && p[seg_start + 1u] == '.')
                return false;
            seg_start = i + 1u;
        }
    }
    return true;
}
static inline int64_t rain_stat_mtime_ms(const struct stat *st) {
#ifdef __APPLE__
    return (int64_t)st->st_mtimespec.tv_sec * 1000LL +
           (int64_t)(st->st_mtimespec.tv_nsec / 1000000LL);
#else
    return (int64_t)st->st_mtim.tv_sec * 1000LL +
           (int64_t)(st->st_mtim.tv_nsec / 1000000LL);
#endif
}

static int rain_dir_name_cmp(const void *a, const void *b) {
    return (int)rain___trait_Ord_Bytes_cmp(a, b);
}
static inline void rain_list_bytes_sort(Rain_List_Bytes *xs) {
    qsort(xs->items, xs->len, sizeof(*xs->items), rain_dir_name_cmp);
}
bool rain_dir_list_contains(const Rain_List_Bytes *xs, const char *s, size_t n) {
    for (uint32_t i = 0u; i < xs->len; i++) {
        if (rain_bytes_raw_len(&xs->items[i]) == (uint32_t)n &&
            (n == 0u || memcmp(rain_bytes_ptr(&xs->items[i]), s, n) == 0)) return true;
    }
    return false;
}
static bool rain_dir_append_cstr(Rain_List_Bytes *xs, const char *s, size_t n) {
    Rain_Bytes b;
    if (!rain_bytes_from_raw((const uint8_t *)s, (uint32_t)n, &b)) return false;
    RainRes_Int_Int pr = rain_list_push_Bytes(xs, b);
    return pr.is_ok;
}
static bool rain_dir_push_cstr(Rain_List_Bytes *xs, const char *s, size_t n) {
    return rain_dir_list_contains(xs, s, n) || rain_dir_append_cstr(xs, s, n);
}
static int rain_dir_lookup_error(int e) {
    if (e == ENOENT || e == ENOTDIR) return 1;
    if (e == ENOMEM) return 2;
    if (e == EACCES || e == EPERM || e == ELOOP) return 3;
    return 4;
}
static int rain_dir_walk_parent(int root_fd, const char *rel, size_t len,
                                char leaf[256], int *out_dir_fd, bool *owns_fd) {
    int cur = root_fd; bool owned = false;
    size_t pos = 0u;
    for (;;) {
        const char *sl = memchr(rel + pos, '/', len - pos);
        if (!sl) {
            size_t ll = len - pos;
            if (ll == 0u || ll >= 256u) { if (owned) close(cur); return -1; }
            memcpy(leaf, rel + pos, ll); leaf[ll] = '\0';
            *out_dir_fd = cur; *owns_fd = owned; return 0;
        }
        size_t slen = (size_t)(sl - (rel + pos));
        if (slen == 0u || slen >= 256u) { if (owned) close(cur); return -1; }
        char seg[256]; memcpy(seg, rel + pos, slen); seg[slen] = '\0';
        int nxt = openat(cur, seg, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (nxt < 0) {
            int se = errno; struct stat st;
            bool is_lnk = (se == ELOOP) ||
                (fstatat(cur, seg, &st, AT_SYMLINK_NOFOLLOW) == 0 &&
                 S_ISLNK(st.st_mode));
            if (owned) close(cur);
            return is_lnk ? -3 : -rain_dir_lookup_error(se);
        }
        if (owned) close(cur);
        cur = nxt; owned = true; pos = (size_t)(sl - rel) + 1u;
    }
}
static int rain_dir_walk_dir(int root_fd, const char *rel, size_t len) {
    if (len == 0u || (len == 1u && rel[0] == '.')) {
        int dfd = openat(root_fd, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        return dfd < 0 ? -rain_dir_lookup_error(errno) : dfd;
    }
    char leaf[256]; int pfd = -1; bool owned = false;
    int w = rain_dir_walk_parent(root_fd, rel, len, leaf, &pfd, &owned);
    if (w < 0) return w;
    int dfd = openat(pfd, leaf, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (dfd < 0) {
        int se = errno; struct stat st;
        bool is_lnk = (se == ELOOP) ||
            (fstatat(pfd, leaf, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode));
        if (owned) close(pfd);
        return is_lnk ? -3 : -1;
    }
    if (owned) close(pfd);
    return dfd;
}

static int rain_join_root_rel(const char *root, const Rain_Bytes *rel, bool allow_dot,
                              Rain_Bytes *out) {
    uint32_t rl = rain_bytes_raw_len(rel); const uint8_t *rp = rain_bytes_ptr(rel);
    if (!rain_rel_path_safe(rp, rl, allow_dot)) return 3;
    size_t n = strlen(root); char full[1025];
    memcpy(full, root, n);
    if (rl && !(rl == 1u && rp[0] == '.')) {
        if (n == 1u && full[0] == '.') n = 0u;
        if (n && full[n - 1u] != '/') {
            if (n == 1024u) return 1;
            full[n++] = '/';
        }
        if (n + rl > 1024u) return 1;
        memcpy(full + n, rp, rl); n += rl;
    }
    return rain_bytes_from_raw((const uint8_t *)full, (uint32_t)n, out) ? 0 : 2;
}

#define RAIN_VDIR_ROOTS { {true, ".", 1, 0}, {true, "/", 1, 0}, {true, "/tmp", 4, 0} }
_Thread_local Rain_VDir g_rain_mock_dirs_tls[32] = RAIN_VDIR_ROOTS;
static Rain_VDir *rain_vdir_mock(void) {
    if (!rain_fiber_active()) return g_rain_mock_dirs_tls;
    static const Rain_VDir roots[32] = RAIN_VDIR_ROOTS;
    return rain_fiber_local(RAIN_SLOT_DIR, sizeof(roots), roots, NULL);
}
#ifdef RAIN_SIM_MODE
Rain_VDir g_rain_sim_dirs[32] = RAIN_VDIR_ROOTS;
#endif
static int64_t rain_vfs_wall(int64_t tick) {
    return tick > INT64_MAX - 1700000000000LL ? INT64_MAX : 1700000000000LL + tick;
}
static void rain_norm_dir_cstr(const Rain_Bytes *p, char out[1025], uint32_t *ol) {
    uint32_t n = rain_bytes_raw_len(p); assert(n <= 1024u);
    memcpy(out, rain_bytes_ptr(p), n);
    while (n > 1u && out[n - 1u] == '/') n--;
    out[n] = '\0'; *ol = n;
}
static Rain_VDir *rain_vdir_find(Rain_VDir ds[32], const char *p, size_t n) {
    for (uint32_t i = 0; i < 32; i++)
        if (ds[i].used && ds[i].len == n && !memcmp(ds[i].path, p, n)) return &ds[i];
    return NULL;
}
static Rain_VDir *rain_vdir_parent(Rain_VDir ds[32], const char *p, size_t n) {
    size_t end = n;
    while (end && p[end - 1] != '/') end--;
    if (end == 0) return rain_vdir_find(ds, ".", 1);
    return rain_vdir_find(ds, p, end == 1 ? 1 : end - 1);
}
static const char *rain_vdir_child(const char *dir, size_t dl, const char *p, size_t n) {
    if (!p || !n) return NULL;
    if (dl == 1 && dir[0] == '.') {
        if (p[0] == '/' || (n == 1 && p[0] == '.')) return NULL;
        return p;
    }
    if (n <= dl || memcmp(p, dir, dl)) return NULL;
    if (dl == 1 && dir[0] == '/') return p + 1;
    return p[dl] == '/' && n > dl + 1 ? p + dl + 1 : NULL;
}
static const char *rain_vfile_path(bool sim, uint32_t i, uint32_t *len) {
#ifdef RAIN_SIM_MODE
    if (sim) {
        const Rain_SimFile *f = &g_rain_sim_files[i];
        *len = f->path_len; return f->used ? (const char *)f->path : NULL;
    }
#else
    (void)sim;
#endif
    if (i >= 16u) return NULL;
    const Rain_MockStore *st = rain_mock_current(false);
    if (!st || !st->files[i].used) return NULL;
    *len = rain_bytes_raw_len(&st->files[i].key);
    return (const char *)rain_bytes_ptr(&st->files[i].key);
}
static Rain_VDir *rain_vdir_table(bool sim) {
#ifdef RAIN_SIM_MODE
    if (sim) return g_rain_sim_dirs;
#else
    (void)sim;
#endif
    return rain_vdir_mock();
}
bool rain_vdir_file_ok(const Rain_Bytes *path, bool sim, bool scoped) {
    Rain_VDir *ds = rain_vdir_table(sim);
    const char *p = (const char *)rain_bytes_ptr(path);
    size_t n = rain_bytes_raw_len(path);
    return !rain_vdir_find(ds, p, n) && (!scoped || rain_vdir_parent(ds, p, n));
}
bool rain_vdir_exists(const Rain_Bytes *path, bool sim) {
    uint32_t n = rain_bytes_raw_len(path);
    if (n == 0u || n > 1024u) return false;
    char dp[1025];
    uint32_t dl = 0u;
    rain_norm_dir_cstr(path, dp, &dl);
    return rain_vdir_find(rain_vdir_table(sim), dp, dl) != NULL;
}
void rain_vdir_note_parent(const Rain_Bytes *path, bool sim) {
    Rain_VDir *d = rain_vdir_parent(rain_vdir_table(sim),
        (const char *)rain_bytes_ptr(path), rain_bytes_raw_len(path));
    if (!d) return;
#ifdef RAIN_SIM_MODE
    if (sim) { d->tick = g_rain_sim_clock; return; }
#endif
    d->tick = g_rain_mock_clock_ms;
}
static int rain_vdir_change(Rain_VDir ds[32], const char *p, uint32_t n, bool create,
                            bool sim, int64_t tick) {
    Rain_VDir *self = rain_vdir_find(ds, p, n), *parent = rain_vdir_parent(ds, p, n);
    if (create && self) return 0;
    if (!parent || (!create && (!self || self < ds + 3))) return 1;
    Rain_VDir *slot = NULL;
    for (uint32_t i = 0; i < 32; i++) {
        uint32_t fl = 0; const char *f = rain_vfile_path(sim, i, &fl);
        if (f && fl == n && !memcmp(p, f, n)) return 1;
        if (!create && (rain_vdir_child(p, n, f, fl) ||
            (ds[i].used && rain_vdir_child(p, n, ds[i].path, ds[i].len)))) return 1;
        if (!ds[i].used && !slot) slot = &ds[i];
    }
    if (create) {
        if (!slot) return 2;
        memcpy(slot->path, p, n + 1); slot->len = n; slot->used = true; slot->tick = tick;
    } else self->used = false;
    parent->tick = tick; return 0;
}
static RainRes_List_Bytes_Int rain_virtual_dir_list(const Rain_Bytes *path, bool sim) {
    char dp[1025]; uint32_t dl;
    rain_norm_dir_cstr(path, dp, &dl);
    Rain_VDir *ds = rain_vdir_table(sim);
    char (*names)[1025] = malloc(64u * sizeof(*names));
    if (!names) return (RainRes_List_Bytes_Int){ .err = 2 };
    uint32_t count = 0u;
#ifdef RAIN_SIM_MODE
    if (sim) pthread_mutex_lock(&g_rain_sim_mu);
#endif
    bool exists = rain_vdir_find(ds, dp, dl) != NULL;
    for (uint32_t i = 0; exists && i < 64; i++) {
        uint32_t n = 0; const char *p = NULL;
        if (i >= 32) p = rain_vfile_path(sim, i - 32, &n);
        else if (ds[i].used) { p = ds[i].path; n = ds[i].len; }
        const char *child = rain_vdir_child(dp, dl, p, n);
        if (!child) continue;
        size_t len = n - (size_t)(child - p);
        const char *slash = memchr(child, '/', len);
        if (slash) len = (size_t)(slash - child);
        if (!len) continue;
        memcpy(names[count], child, len); names[count++][len] = '\0';
    }
#ifdef RAIN_SIM_MODE
    if (sim) pthread_mutex_unlock(&g_rain_sim_mu);
#endif
    if (!exists) { free(names); return (RainRes_List_Bytes_Int){ .err = 1 }; }
    RainRes_List_Bytes_Int lr = rain_list_new_Bytes(8);
    if (!lr.is_ok) { free(names); return lr; }
    for (uint32_t i = 0; i < count; i++) {
        if (!rain_dir_push_cstr(&lr.ok, names[i], strlen(names[i]))) {
            free(names); rain_list_free_Bytes(lr.ok); return (RainRes_List_Bytes_Int){ .err = 2 };
        }
    }
    free(names); rain_list_bytes_sort(&lr.ok); return lr;
}
#ifdef RAIN_SIM_MODE
static RainRes_FileStat_Int rain_sim_file_stat(const Rain_Bytes *path) {
    char dp[1025]; uint32_t dl = 0u; rain_norm_dir_cstr(path, dp, &dl);
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_sim_files[i].used && rain_sim_path_eq(g_rain_sim_files[i].path,
                g_rain_sim_files[i].path_len, path)) {
            int64_t ts = rain_vfs_wall(g_rain_sim_files[i].tick);
            int64_t sz = (int64_t)g_rain_sim_files[i].plen;
            (void)pthread_mutex_unlock(&g_rain_sim_mu);
            return (RainRes_FileStat_Int){ .is_ok = true,
                .ok = { .size = sz, .is_dir = false, .mtime_ms = ts } };
        }
    }
    Rain_VDir *d = rain_vdir_find(g_rain_sim_dirs, dp, dl);
    int64_t ts = d ? rain_vfs_wall(d->tick) : 0;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    if (d) return (RainRes_FileStat_Int){ .is_ok = true,
        .ok = { .size = 0, .is_dir = true, .mtime_ms = ts } };
    return (RainRes_FileStat_Int){ .is_ok = false, .err = 1 };
}
#endif
static RainRes_List_Bytes_Int rain_os_list_fd(int dfd) {
    DIR *dir = fdopendir(dfd);
    if (!dir) { close(dfd); return (RainRes_List_Bytes_Int){ .err = 1 }; }
    rewinddir(dir);
    RainRes_List_Bytes_Int lr = rain_list_new_Bytes(8);
    if (!lr.is_ok) { closedir(dir); return lr; }
    struct dirent *ent;
    for (;;) {
        errno = 0; ent = readdir(dir);
        if (!ent) {
            if (!errno) break;
            closedir(dir); rain_list_free_Bytes(lr.ok);
            return (RainRes_List_Bytes_Int){ .err = 1 };
        }
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0)
            continue;
        if (!rain_dir_append_cstr(&lr.ok, ent->d_name, strlen(ent->d_name))) {
            closedir(dir); (void)rain_list_free_Bytes(lr.ok);
            return (RainRes_List_Bytes_Int){ .err = 2 };
        }
    }
    closedir(dir); rain_list_bytes_sort(&lr.ok); return lr;
}
RainRes_Unit_Int rain_dir_create(const Rain_Bytes *path) {
    if (!rain_valid_path(path)) return (RainRes_Unit_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "dir_create"))
        return (RainRes_Unit_Int){ .err = 10 };
    char dp[1025]; uint32_t dl = 0u; rain_norm_dir_cstr(path, dp, &dl);
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        (void)pthread_mutex_lock(&g_rain_sim_mu);
        int rc = rain_vdir_change(g_rain_sim_dirs, dp, dl, true, true, g_rain_sim_clock);
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return rc == 0 ? (RainRes_Unit_Int){ .is_ok = true }
                       : (RainRes_Unit_Int){ .err = rc };
    }
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        int rc = rain_vdir_change(rain_vdir_mock(), dp, dl, true, false, g_rain_mock_clock_ms);
        return rc == 0 ? (RainRes_Unit_Int){ .is_ok = true }
                       : (RainRes_Unit_Int){ .err = rc };
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS) return (RainRes_Unit_Int){ .err = 9 };
    if (mkdir(dp, 0755) != 0) {
        struct stat st;
        if (errno != EEXIST || stat(dp, &st) != 0 || !S_ISDIR(st.st_mode))
            return (RainRes_Unit_Int){ .err = 1 };
    }
    return (RainRes_Unit_Int){ .is_ok = true };
}
static RainRes_Bytes_Int rain_vdir_temp(bool sim, int64_t tick) {
    Rain_VDir *ds = rain_vdir_table(sim);
    for (uint32_t i = 0u; i < 65u; i++) {
        char path[24]; int n = snprintf(path, sizeof(path), "/tmp/rain-%u", i);
        if (rain_vdir_find(ds, path, (size_t)n)) continue;
        RainRes_Bytes_Int r = {0};
        if (!rain_bytes_from_raw((const uint8_t *)path, (uint32_t)n, &r.ok))
            return (RainRes_Bytes_Int){ .err = 2 };
        int rc = rain_vdir_change(ds, path, (uint32_t)n, true, sim, tick);
        if (!rc) { r.is_ok = true; return r; }
        if (rc == 2) return (RainRes_Bytes_Int){ .err = 2 };
    }
    return (RainRes_Bytes_Int){ .err = 1 };
}
RainRes_Bytes_Int rain_dir_temp(void) {
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "dir_temp"))
        return (RainRes_Bytes_Int){ .err = 10 };
    if (g_rain_caps.files_h == RAIN_CAP_MOCK)
        return rain_vdir_temp(false, g_rain_mock_clock_ms);
    if (g_rain_caps.files_h != RAIN_CAP_OS) return (RainRes_Bytes_Int){ .err = 9 };
#ifdef RAIN_SIM_MODE
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    RainRes_Bytes_Int r = rain_vdir_temp(true, g_rain_sim_clock);
    (void)pthread_mutex_unlock(&g_rain_sim_mu); return r;
#else
    char path[] = "/tmp/rain-XXXXXX"; RainRes_Bytes_Int r = {0};
    if (!mkdtemp(path)) return (RainRes_Bytes_Int){ .err = 1 };
    if (!rain_bytes_from_raw((const uint8_t *)path, sizeof(path) - 1u, &r.ok)) {
        (void)rmdir(path); return (RainRes_Bytes_Int){ .err = 2 };
    }
    r.is_ok = true; return r;
#endif
}
RainRes_Unit_Int rain_dir_remove(const Rain_Bytes *path) {
    if (!rain_valid_path(path)) return (RainRes_Unit_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "dir_remove"))
        return (RainRes_Unit_Int){ .err = 10 };
    char dp[1025]; uint32_t dl = 0u; rain_norm_dir_cstr(path, dp, &dl);
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        (void)pthread_mutex_lock(&g_rain_sim_mu);
        bool ok = !rain_vdir_change(g_rain_sim_dirs, dp, dl, false, true, g_rain_sim_clock);
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        return ok ? (RainRes_Unit_Int){ .is_ok = true }
                  : (RainRes_Unit_Int){ .err = 1 };
    }
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK)
        return !rain_vdir_change(rain_vdir_mock(), dp, dl, false, false, g_rain_mock_clock_ms)
                   ? (RainRes_Unit_Int){ .is_ok = true }
                   : (RainRes_Unit_Int){ .err = 1 };
    if (g_rain_caps.files_h != RAIN_CAP_OS) return (RainRes_Unit_Int){ .err = 9 };
    if (rmdir(dp) != 0) return (RainRes_Unit_Int){ .err = 1 };
    return (RainRes_Unit_Int){ .is_ok = true };
}
RainRes_List_Bytes_Int rain_dir_list(const Rain_Bytes *path) {
    if (!rain_valid_path(path)) return (RainRes_List_Bytes_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "dir_list"))
        return (RainRes_List_Bytes_Int){ .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) return rain_virtual_dir_list(path, true);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) return rain_virtual_dir_list(path, false);
    if (g_rain_caps.files_h != RAIN_CAP_OS) return (RainRes_List_Bytes_Int){ .err = 9 };
    char pbuf[1025];
    if (!rain_cpath_copy(path, pbuf)) return (RainRes_List_Bytes_Int){ .err = 1 };
    int dfd = open(pbuf, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd < 0) return (RainRes_List_Bytes_Int){ .err = 1 };
    return rain_os_list_fd(dfd);
}
RainRes_FileStat_Int rain_file_stat(const Rain_Bytes *path) {
    if (!rain_valid_path(path)) return (RainRes_FileStat_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "file_stat"))
        return (RainRes_FileStat_Int){ .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) return rain_sim_file_stat(path);
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        Rain_MockStore *store = rain_mock_current(false);
        (void)pthread_mutex_lock(&g_rain_mock_mu);
        Rain_MockEntry *e = rain_mock_find_in(store, path, false, false);
        if (e) {
            RainRes_FileStat_Int r = { .is_ok = true,
                .ok = { .size = (int64_t)rain_bytes_raw_len(&e->value), .is_dir = false,
                        .mtime_ms = rain_vfs_wall(e->tick) } };
            (void)pthread_mutex_unlock(&g_rain_mock_mu);
            return r;
        }
        (void)pthread_mutex_unlock(&g_rain_mock_mu);
        char dp[1025]; uint32_t dl = 0u; rain_norm_dir_cstr(path, dp, &dl);
        Rain_VDir *dir = rain_vdir_find(rain_vdir_mock(), dp, dl);
        if (dir)
            return (RainRes_FileStat_Int){ .is_ok = true,
                .ok = { .size = 0, .is_dir = true,
                        .mtime_ms = rain_vfs_wall(dir->tick) } };
        return (RainRes_FileStat_Int){ .err = 1 };
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS) return (RainRes_FileStat_Int){ .err = 9 };
    char pbuf[1025]; struct stat st;
    if (!rain_cpath_copy(path, pbuf) || stat(pbuf, &st) != 0)
        return (RainRes_FileStat_Int){ .err = 1 };
    if (!S_ISREG(st.st_mode) && !S_ISDIR(st.st_mode))
        return (RainRes_FileStat_Int){ .err = 1 };
    return (RainRes_FileStat_Int){ .is_ok = true,
        .ok = { .size = (int64_t)st.st_size, .is_dir = S_ISDIR(st.st_mode),
                .mtime_ms = rain_stat_mtime_ms(&st) } };
}
RainRes_Dir_Int rain_dir_open(const Rain_Bytes *path) {
    if (!rain_valid_path(path)) return (RainRes_Dir_Int){ .err = 1 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "dir_open"))
        return (RainRes_Dir_Int){ .err = 10 };
    char dp[1025]; uint32_t dl = 0u; rain_norm_dir_cstr(path, dp, &dl);
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        (void)pthread_mutex_lock(&g_rain_sim_mu);
        bool ok = rain_vdir_find(g_rain_sim_dirs, dp, dl);
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        if (!ok) return (RainRes_Dir_Int){ .err = 1 };
        Rain_Dir d = { .fd = -1 }; memcpy(d.root, dp, dl + 1u);
        return (RainRes_Dir_Int){ .is_ok = true, .ok = d };
    }
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        if (!rain_vdir_find(rain_vdir_mock(), dp, dl))
            return (RainRes_Dir_Int){ .err = 1 };
        Rain_Dir d = { .fd = -1 }; memcpy(d.root, dp, dl + 1u);
        return (RainRes_Dir_Int){ .is_ok = true, .ok = d };
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS) return (RainRes_Dir_Int){ .err = 9 };
    int fd = open(dp, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) return (RainRes_Dir_Int){ .err = 1 };
    Rain_Dir d = { .fd = fd }; memcpy(d.root, dp, dl + 1u);
    return (RainRes_Dir_Int){ .is_ok = true, .ok = d };
}
int rain_dir_close(Rain_Dir d) {
    if (d.fd >= 0) close(d.fd);
    return 0;
}
RainRes_File_Int rain_dir_open_file(
        const Rain_Dir *d, const Rain_Bytes *rel, int64_t mode) {
    if (mode < 0 || mode > 3) return (RainRes_File_Int){ .err = 1 };
    uint32_t rl = rain_bytes_raw_len(rel); const uint8_t *rp = rain_bytes_ptr(rel);
    if (!rain_rel_path_safe(rp, rl, false)) return (RainRes_File_Int){ .err = 3 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "dir_open_file"))
        return (RainRes_File_Int){ .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        Rain_Bytes full; int rc = rain_join_root_rel(d->root, rel, false, &full);
        if (rc) return (RainRes_File_Int){ .err = rc };
        RainRes_File_Int r = rain_sim_file_open_impl(&full, mode, true);
        rain_drop_Bytes(&full); return r;
    }
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        Rain_Bytes full; int rc = rain_join_root_rel(d->root, rel, false, &full);
        if (rc) return (RainRes_File_Int){ .err = rc };
        RainRes_File_Int r = rain_mock_stream_open(&full, mode);
        rain_drop_Bytes(&full); return r;
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS || d->fd < 0)
        return (RainRes_File_Int){ .err = g_rain_caps.files_h != RAIN_CAP_OS ? 9 : 1 };
    char leaf[256]; int pfd = -1; bool owned = false;
    int w = rain_dir_walk_parent(d->fd, (const char *)rp, rl, leaf, &pfd, &owned);
    if (w < 0) return (RainRes_File_Int){ .err = -w };
    int fl = (mode == 0) ? O_RDONLY : (mode == 1) ? (O_WRONLY | O_CREAT | O_TRUNC)
           : (mode == 2) ? (O_WRONLY | O_CREAT | O_APPEND) : (O_RDWR | O_CREAT);
    int fd = openat(pfd, leaf, fl | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0644);
    int se = errno;
    if (owned) close(pfd);
    if (fd < 0) return (RainRes_File_Int){ .err = rain_dir_lookup_error(se) };
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        bool is_dir = (fstat(fd, &st) == 0 && S_ISDIR(st.st_mode));
        close(fd);
        return (RainRes_File_Int){ .err = is_dir ? 1 : 3 };
    }
    int cur_fl = fcntl(fd, F_GETFL);
    if (cur_fl >= 0 && (cur_fl & O_NONBLOCK) != 0) {
        (void)fcntl(fd, F_SETFL, cur_fl & ~O_NONBLOCK);
    }
    return (RainRes_File_Int){ .is_ok = true, .ok = { .fd = fd, .mode = (int)mode } };
}
RainRes_FileStat_Int rain_dir_stat(
        const Rain_Dir *d, const Rain_Bytes *rel) {
    uint32_t rl = rain_bytes_raw_len(rel); const uint8_t *rp = rain_bytes_ptr(rel);
    if (!rain_rel_path_safe(rp, rl, false)) return (RainRes_FileStat_Int){ .err = 3 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "dir_stat"))
        return (RainRes_FileStat_Int){ .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        Rain_Bytes full; int rc = rain_join_root_rel(d->root, rel, false, &full);
        if (rc) return (RainRes_FileStat_Int){ .err = rc };
        RainRes_FileStat_Int r = rain_sim_file_stat(&full);
        rain_drop_Bytes(&full); return r;
    }
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        Rain_Bytes full; int rc = rain_join_root_rel(d->root, rel, false, &full);
        if (rc) return (RainRes_FileStat_Int){ .err = rc };
        RainRes_FileStat_Int r = rain_file_stat(&full);
        rain_drop_Bytes(&full); return r;
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS || d->fd < 0)
        return (RainRes_FileStat_Int){ .err = 9 };
    char leaf[256]; int pfd = -1; bool owned = false;
    int w = rain_dir_walk_parent(d->fd, (const char *)rp, rl, leaf, &pfd, &owned);
    if (w < 0) return (RainRes_FileStat_Int){ .err = -w };
    struct stat st;
    int rc = fstatat(pfd, leaf, &st, AT_SYMLINK_NOFOLLOW);
    int se = errno;
    if (owned) close(pfd);
    if (rc != 0) return (RainRes_FileStat_Int){ .err = rain_dir_lookup_error(se) };
    if (S_ISLNK(st.st_mode)) return (RainRes_FileStat_Int){ .err = 3 };
    return (RainRes_FileStat_Int){ .is_ok = true,
        .ok = { .size = (int64_t)st.st_size, .is_dir = S_ISDIR(st.st_mode),
                .mtime_ms = rain_stat_mtime_ms(&st) } };
}
RainRes_List_Bytes_Int rain_dir_list_dir(
        const Rain_Dir *d, const Rain_Bytes *rel) {
    uint32_t rl = rain_bytes_raw_len(rel); const uint8_t *rp = rain_bytes_ptr(rel);
    if (!rain_rel_path_safe(rp, rl, true)) return (RainRes_List_Bytes_Int){ .err = 3 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "dir_list_dir"))
        return (RainRes_List_Bytes_Int){ .err = 10 };
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        Rain_Bytes full; int rc = rain_join_root_rel(d->root, rel, true, &full);
        if (rc) return (RainRes_List_Bytes_Int){ .err = rc };
        RainRes_List_Bytes_Int r = rain_virtual_dir_list(&full, true);
        rain_drop_Bytes(&full); return r;
    }
#endif
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        Rain_Bytes full; int rc = rain_join_root_rel(d->root, rel, true, &full);
        if (rc) return (RainRes_List_Bytes_Int){ .err = rc };
        RainRes_List_Bytes_Int r = rain_virtual_dir_list(&full, false);
        rain_drop_Bytes(&full); return r;
    }
    if (g_rain_caps.files_h != RAIN_CAP_OS || d->fd < 0)
        return (RainRes_List_Bytes_Int){ .err = 9 };
    int dfd = rain_dir_walk_dir(d->fd, (const char *)rp, rl);
    if (dfd < 0) return (RainRes_List_Bytes_Int){ .err = dfd == -3 ? 3 : 1 };
    return rain_os_list_fd(dfd);
}
RainRes_Unit_Int rain_dir_create_sub(
        const Rain_Dir *d, const Rain_Bytes *rel) {
    uint32_t rl = rain_bytes_raw_len(rel); const uint8_t *rp = rain_bytes_ptr(rel);
    if (!rain_rel_path_safe(rp, rl, false)) return (RainRes_Unit_Int){ .err = 3 };
    if (rain_sim_fault(RAIN_SIM_FILES, "files", "dir_create_sub"))
        return (RainRes_Unit_Int){ .err = 10 };
    if (g_rain_caps.files_h == RAIN_CAP_MOCK) {
        Rain_Bytes full; int rc = rain_join_root_rel(d->root, rel, false, &full);
        if (rc) return (RainRes_Unit_Int){ .err = rc };
        RainRes_Unit_Int r = rain_dir_create(&full); rain_drop_Bytes(&full); return r;
    }
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.files_h == RAIN_CAP_OS) {
        Rain_Bytes full; int rc = rain_join_root_rel(d->root, rel, false, &full);
        if (rc) return (RainRes_Unit_Int){ .err = rc };
        RainRes_Unit_Int r = rain_dir_create(&full); rain_drop_Bytes(&full); return r;
    }
#endif
    if (g_rain_caps.files_h != RAIN_CAP_OS || d->fd < 0)
        return (RainRes_Unit_Int){ .err = 9 };
    char leaf[256]; int pfd = -1; bool owned = false;
    int w = rain_dir_walk_parent(d->fd, (const char *)rp, rl, leaf, &pfd, &owned);
    if (w < 0) return (RainRes_Unit_Int){ .err = w == -3 ? 3 : 1 };
    int rc = mkdirat(pfd, leaf, 0755);
    int err = rc ? 1 : 0;
    if (rc && errno == EEXIST) {
        struct stat st;
        if (fstatat(pfd, leaf, &st, AT_SYMLINK_NOFOLLOW) == 0)
            err = S_ISDIR(st.st_mode) ? 0 : S_ISLNK(st.st_mode) ? 3 : 1;
    }
    if (owned) close(pfd);
    if (err) return (RainRes_Unit_Int){ .err = err };
    return (RainRes_Unit_Int){ .is_ok = true };
}
static bool rain_numeric_ip(const char *host, char out[64]) {
    struct in6_addr ip;
    int af = strchr(host, ':') ? AF_INET6 : AF_INET;
    return inet_pton(af, host, &ip) == 1 && inet_ntop(af, &ip, out, 64u) != NULL;
}
typedef struct { bool used; char host[256]; char ip[64]; } Rain_DnsRec;
Rain_DnsRec g_rain_dns[32];
pthread_mutex_t g_rain_dns_mu = PTHREAD_MUTEX_INITIALIZER;
int rain_sim_dns_register(const Rain_Bytes *host, const Rain_Bytes *ip) {
    uint32_t hl = rain_bytes_raw_len(host); uint32_t il = rain_bytes_raw_len(ip);
    if (hl == 0u || hl >= 256u || il == 0u || il >= 64u) return 0;
    if (memchr(rain_bytes_ptr(host), 0, hl) ||
        memchr(rain_bytes_ptr(ip), 0, il)) return 0;
    char raw[64], addr[64]; memcpy(raw, rain_bytes_ptr(ip), il); raw[il] = 0;
    if (!rain_numeric_ip(raw, addr)) return 0;
    (void)pthread_mutex_lock(&g_rain_dns_mu);
    int slot = -1;
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_dns[i].used && strlen(g_rain_dns[i].host) == hl &&
            memcmp(g_rain_dns[i].host, rain_bytes_ptr(host), hl) == 0) {
            slot = (int)i; break;
        }
        if (!g_rain_dns[i].used && slot < 0) slot = (int)i;
    }
    if (slot >= 0) {
        g_rain_dns[slot].used = true;
        memcpy(g_rain_dns[slot].host, rain_bytes_ptr(host), hl);
        g_rain_dns[slot].host[hl] = '\0';
        strcpy(g_rain_dns[slot].ip, addr);
    }
    (void)pthread_mutex_unlock(&g_rain_dns_mu);
    return 0;
}
static int rain_dns_lookup_reg(const char *host, char out[64]) {
    if (rain_numeric_ip(host, out)) return 1;
    (void)pthread_mutex_lock(&g_rain_dns_mu);
    for (uint32_t i = 0u; i < 32u; i++) {
        if (g_rain_dns[i].used && strcmp(g_rain_dns[i].host, host) == 0) {
            snprintf(out, 64u, "%s", g_rain_dns[i].ip);
            (void)pthread_mutex_unlock(&g_rain_dns_mu); return 1;
        }
    }
    (void)pthread_mutex_unlock(&g_rain_dns_mu);
    if (strcmp(host, "localhost") != 0) return 0;
    strcpy(out, "127.0.0.1"); return 2;
}
#ifndef RAIN_SIM_MODE
enum { RAIN_DNS_WORKERS = 4 };
typedef struct Rain_DnsJob {
    struct Rain_DnsJob *next;
    const char *host, *serv;
    struct addrinfo hints;
    struct addrinfo *res;
    int rc, done_fd;
    _Atomic bool done;
} Rain_DnsJob;
pthread_once_t g_rain_dns_once = PTHREAD_ONCE_INIT;
pthread_mutex_t g_rain_dns_pool_mu = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t g_rain_dns_pool_cv = PTHREAD_COND_INITIALIZER;
Rain_DnsJob *g_rain_dns_head;
Rain_DnsJob *g_rain_dns_tail;
pthread_t g_rain_dns_threads[RAIN_DNS_WORKERS];
bool g_rain_dns_stop;
static void *rain_dns_worker_main(void *unused) {
    (void)unused;
    sigset_t mask;
    (void)sigemptyset(&mask);
    (void)sigaddset(&mask, SIGHUP);
    (void)sigaddset(&mask, SIGINT);
    (void)sigaddset(&mask, SIGTERM);
    (void)pthread_sigmask(SIG_BLOCK, &mask, NULL);
    for (;;) {
        (void)pthread_mutex_lock(&g_rain_dns_pool_mu);
        while (!g_rain_dns_head && !g_rain_dns_stop)
            (void)pthread_cond_wait(&g_rain_dns_pool_cv, &g_rain_dns_pool_mu);
        Rain_DnsJob *job = g_rain_dns_head;
        if (job) {
            g_rain_dns_head = job->next;
            if (!g_rain_dns_head) g_rain_dns_tail = NULL;
        }
        bool stop = !job && g_rain_dns_stop;
        (void)pthread_mutex_unlock(&g_rain_dns_pool_mu);
        if (stop) break;
        int fd = job->done_fd;
        struct addrinfo *res = NULL;
        int rc = getaddrinfo(job->host, job->serv, &job->hints, &res);
        job->res = res;
        job->rc = rc;
        atomic_store(&job->done, true);
        const char byte = 1;
        ssize_t n;
        do { n = write(fd, &byte, 1); } while (n < 0 && errno == EINTR);
        (void)close(fd);
    }
    return NULL;
}
static void rain_dns_pool_shutdown(void) {
    (void)pthread_mutex_lock(&g_rain_dns_pool_mu);
    g_rain_dns_stop = true;
    (void)pthread_cond_broadcast(&g_rain_dns_pool_cv);
    (void)pthread_mutex_unlock(&g_rain_dns_pool_mu);
    for (unsigned i = 0u; i < RAIN_DNS_WORKERS; i++)
        if (pthread_join(g_rain_dns_threads[i], NULL) != 0) abort();
}
static void rain_dns_pool_init(void) {
    for (unsigned i = 0u; i < RAIN_DNS_WORKERS; i++)
        if (pthread_create(&g_rain_dns_threads[i], NULL,
                           rain_dns_worker_main, NULL) != 0) abort();
    if (atexit(rain_dns_pool_shutdown) != 0) abort();
}
static int rain_dns_getaddrinfo_fiber(const char *host, const char *serv,
                                      const struct addrinfo *hints,
                                      struct addrinfo **out) {
    if (pthread_once(&g_rain_dns_once, rain_dns_pool_init) != 0) abort();
    int pfd[2];
    if (pipe(pfd) != 0) return getaddrinfo(host, serv, hints, out);
    for (unsigned end = 0u; end < 2u; end++) {
        if (fcntl(pfd[end], F_SETFL, O_NONBLOCK) != 0 ||
            fcntl(pfd[end], F_SETFD, FD_CLOEXEC) != 0) {
            (void)close(pfd[0]); (void)close(pfd[1]);
            return getaddrinfo(host, serv, hints, out);
        }
    }
    Rain_DnsJob job;
    memset(&job, 0, sizeof(job));
    job.host = host;
    job.serv = serv;
    job.hints = *hints;
    job.done_fd = pfd[1];
    (void)pthread_mutex_lock(&g_rain_dns_pool_mu);
    if (g_rain_dns_tail) g_rain_dns_tail->next = &job;
    else g_rain_dns_head = &job;
    g_rain_dns_tail = &job;
    (void)pthread_cond_signal(&g_rain_dns_pool_cv);
    (void)pthread_mutex_unlock(&g_rain_dns_pool_mu);
    for (;;) {
        char b = 0;
        ssize_t n = read(pfd[0], &b, 1);
        if (n >= 0) break;
        if (errno == EINTR) continue;
        if (errno != EAGAIN && errno != EWOULDBLOCK) break;
        if (g_rain_fiber_hooks.wait_fd != NULL &&
            g_rain_fiber_hooks.wait_fd(pfd[0], false, -1) < 0) break;
    }
    while (!atomic_load(&job.done)) {
        if (g_rain_fiber_hooks.sleep_ms != NULL) g_rain_fiber_hooks.sleep_ms(1);
        else sched_yield();
    }
    rain_event_forget_fd(pfd[0]);
    (void)close(pfd[0]);
    *out = job.res;
    return job.rc;
}
#endif
#ifndef RAIN_SIM_MODE
static int rain_getaddrinfo_dispatch(const char *host, const char *serv,
                                     const struct addrinfo *hints,
                                     struct addrinfo **out) {
    char num_ip[64];
    if (rain_fiber_active() && !rain_numeric_ip(host, num_ip))
        return rain_dns_getaddrinfo_fiber(host, serv, hints, out);
    return getaddrinfo(host, serv, hints, out);
}
#endif
RainRes_List_Bytes_Int rain_dns_resolve(const Rain_Bytes *host) {
    if (rain_sim_fault(RAIN_SIM_NET, "net", "dns_resolve"))
        return (RainRes_List_Bytes_Int){ .err = 11 };
    if (g_rain_caps.net_h == RAIN_CAP_NONE) return (RainRes_List_Bytes_Int){ .err = 9 };
    char hbuf[1025];
    if (!rain_cpath_copy(host, hbuf)) return (RainRes_List_Bytes_Int){ .err = 1 };
    if (rain_sim_is_active() || g_rain_caps.net_h == RAIN_CAP_MOCK) {
        char ip[64]; int count = rain_dns_lookup_reg(hbuf, ip);
        if (!count) return (RainRes_List_Bytes_Int){ .err = 1 };
        RainRes_List_Bytes_Int lr = rain_list_new_Bytes(4);
        if (!lr.is_ok) return lr;
        if (!rain_dir_push_cstr(&lr.ok, ip, strlen(ip)) ||
            (count == 2 && !rain_dir_push_cstr(&lr.ok, "::1", 3))) {
            (void)rain_list_free_Bytes(lr.ok);
            return (RainRes_List_Bytes_Int){ .err = 2 };
        }
        return lr;
    }
    struct addrinfo hints; memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
#ifndef RAIN_SIM_MODE
    int grc = rain_getaddrinfo_dispatch(hbuf, NULL, &hints, &res);
#else
    int grc = getaddrinfo(hbuf, NULL, &hints, &res);
#endif
    if (grc != 0 || !res)
        return (RainRes_List_Bytes_Int){ .err = 1 };
    RainRes_List_Bytes_Int lr = rain_list_new_Bytes(4);
    if (!lr.is_ok) { freeaddrinfo(res); return lr; }
    for (struct addrinfo *p = res; p; p = p->ai_next) {
        char ip[INET6_ADDRSTRLEN]; const void *addr = NULL;
        if (p->ai_family == AF_INET)
            addr = &((struct sockaddr_in *)p->ai_addr)->sin_addr;
        else if (p->ai_family == AF_INET6)
            addr = &((struct sockaddr_in6 *)p->ai_addr)->sin6_addr;
        if (addr && inet_ntop(p->ai_family, addr, ip, sizeof(ip))) {
            if (!rain_dir_push_cstr(&lr.ok, ip, strlen(ip))) {
                freeaddrinfo(res); (void)rain_list_free_Bytes(lr.ok);
                return (RainRes_List_Bytes_Int){ .err = 2 };
            }
        }
    }
    freeaddrinfo(res); rain_list_bytes_sort(&lr.ok); return lr;
}
RainRes_TcpListener_Int rain_tcp_listen_addr(
        const Rain_Bytes *host, int64_t port) {
    if (g_rain_caps.net_h != RAIN_CAP_OS && g_rain_caps.net_h != RAIN_CAP_EVENT)
        return (RainRes_TcpListener_Int){ .err = 9 };
    if (port < 0 || port > 65535) return (RainRes_TcpListener_Int){ .err = 1 };
    char hbuf[1025];
    if (!rain_cpath_copy(host, hbuf)) return (RainRes_TcpListener_Int){ .err = 1 };
#ifdef RAIN_SIM_MODE
    char rip[64];
    if (!rain_dns_lookup_reg(hbuf, rip)) return (RainRes_TcpListener_Int){ .err = 2 };
    return rain_sim_tcp_listen(rip, port);
#else
    char pstr[16]; snprintf(pstr, sizeof(pstr), "%lld", (long long)port);
    struct addrinfo hints; memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    struct addrinfo *res = NULL;
    if (rain_getaddrinfo_dispatch(hbuf, pstr, &hints, &res) != 0 || !res)
        return (RainRes_TcpListener_Int){ .err = 1 };
    int fd = -1;
    bool evented = rain_socket_evented();
    for (struct addrinfo *p = res; p; p = p->ai_next) {
        fd = rain_socket_open(p->ai_family, p->ai_socktype, p->ai_protocol, evented);
        if (fd < 0) continue;
        int one = 1; (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
        if (bind(fd, p->ai_addr, p->ai_addrlen) == 0 &&
            listen(fd, SOMAXCONN > 1024 ? SOMAXCONN : 1024) == 0) break;
        close(fd); fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) return (RainRes_TcpListener_Int){ .err = 2 };
    struct sockaddr_storage ss; socklen_t sl = sizeof(ss); uint16_t lp = 0u;
    if (getsockname(fd, (struct sockaddr *)&ss, &sl) == 0)
        lp = ss.ss_family == AF_INET6 ? ntohs(((struct sockaddr_in6 *)&ss)->sin6_port)
                                      : ntohs(((struct sockaddr_in *)&ss)->sin_port);
    return (RainRes_TcpListener_Int){ .is_ok = true, .ok = { .fd = fd, .port = lp } };
#endif
}
RainRes_TcpStream_Int rain_tcp_connect(
        const Rain_Bytes *host, int64_t port) {
    if (rain_sim_fault(RAIN_SIM_NET, "net", "tcp_connect"))
        return (RainRes_TcpStream_Int){ .err = 11 };
    if (g_rain_caps.net_h != RAIN_CAP_OS && g_rain_caps.net_h != RAIN_CAP_EVENT)
        return (RainRes_TcpStream_Int){ .err = 9 };
    if (port <= 0 || port > 65535) return (RainRes_TcpStream_Int){ .err = 1 };
    char hbuf[1025];
    if (!rain_cpath_copy(host, hbuf)) return (RainRes_TcpStream_Int){ .err = 1 };
#ifdef RAIN_SIM_MODE
    char rip[64]; int count = rain_dns_lookup_reg(hbuf, rip);
    if (!count) return (RainRes_TcpStream_Int){ .err = 2 };
    RainRes_TcpStream_Int r = rain_sim_tcp_connect(rip, port);
    if (count == 2 && !r.is_ok && r.err == 2)
        return rain_sim_tcp_connect("::1", port);
    return r;
#else
    char pstr[16]; snprintf(pstr, sizeof(pstr), "%lld", (long long)port);
    struct addrinfo hints; memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    int grc = rain_getaddrinfo_dispatch(hbuf, pstr, &hints, &res);
    if (grc != 0 || !res)
        return (RainRes_TcpStream_Int){ .err = 2 };
    int fd = -1;
    bool evented = rain_socket_evented();
    for (struct addrinfo *p = res; p; p = p->ai_next) {
        fd = rain_socket_open(p->ai_family, p->ai_socktype, p->ai_protocol, evented);
        if (fd < 0) continue;
        int rc; do { rc = connect(fd, p->ai_addr, p->ai_addrlen); }
        while (rc != 0 && errno == EINTR);
        if (rc != 0 && errno == EINPROGRESS) {
            int ev = 0; socklen_t el = sizeof(ev);
            if (rain_event_wait_fd(fd, true, 5000LL) > 0 &&
                getsockopt(fd, SOL_SOCKET, SO_ERROR, &ev, &el) == 0 && ev == 0) rc = 0;
        }
        if (rc == 0) break;
        rain_event_forget_fd(fd);
        close(fd); fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) return (RainRes_TcpStream_Int){ .err = 2 };
    rain_tcp_set_nodelay(fd);
    rain_fd_timeout_set(fd, 0LL);
    return (RainRes_TcpStream_Int){ .is_ok = true, .ok = { .fd = fd } };
#endif
}
RainRes_UdpSocket_Int rain_udp_bind_addr(
        const Rain_Bytes *host, int64_t port) {
    if (rain_sim_fault(RAIN_SIM_NET, "net", "udp_bind"))
        return (RainRes_UdpSocket_Int){ .err = 11 };
    if (g_rain_caps.net_h != RAIN_CAP_OS && g_rain_caps.net_h != RAIN_CAP_EVENT)
        return (RainRes_UdpSocket_Int){ .err = 9 };
    if (port < 0 || port > 65535) return (RainRes_UdpSocket_Int){ .err = 1 };
    char hbuf[1025];
    if (!rain_cpath_copy(host, hbuf)) return (RainRes_UdpSocket_Int){ .err = 1 };
#ifdef RAIN_SIM_MODE
    char rip[64];
    if (!rain_dns_lookup_reg(hbuf, rip)) return (RainRes_UdpSocket_Int){ .err = 2 };
    return rain_sim_udp_bind(rip, port);
#else
    char pstr[16]; snprintf(pstr, sizeof(pstr), "%lld", (long long)port);
    struct addrinfo hints; memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_DGRAM;
    hints.ai_flags = AI_PASSIVE;
    struct addrinfo *res = NULL;
    if (rain_getaddrinfo_dispatch(hbuf, pstr, &hints, &res) != 0 || !res)
        return (RainRes_UdpSocket_Int){ .err = 1 };
    int fd = -1;
    bool evented = rain_socket_evented();
    for (struct addrinfo *p = res; p; p = p->ai_next) {
        fd = rain_socket_open(p->ai_family, p->ai_socktype, p->ai_protocol, evented);
        if (fd < 0) continue;
        if (rain_udp_send_buffer(fd) && bind(fd, p->ai_addr, p->ai_addrlen) == 0) break;
        close(fd); fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) return (RainRes_UdpSocket_Int){ .err = 2 };
    struct sockaddr_storage ss; socklen_t sl = sizeof(ss); uint16_t lp = 0u;
    if (getsockname(fd, (struct sockaddr *)&ss, &sl) == 0)
        lp = ss.ss_family == AF_INET6 ? ntohs(((struct sockaddr_in6 *)&ss)->sin6_port)
                                      : ntohs(((struct sockaddr_in *)&ss)->sin_port);
    rain_fd_timeout_set(fd, 0LL);
    return (RainRes_UdpSocket_Int){ .is_ok = true, .ok = { .fd = fd, .port = lp } };
#endif
}
RainRes_Int_Int rain_udp_send_to_addr(
        const Rain_UdpSocket *u, const Rain_Bytes *host, int64_t port,
        const Rain_ByteBuf *buf) {
    if (u->fd < 0 || port <= 0 || port > 65535 || buf->len > RAIN_UDP_PAYLOAD_MAX)
        return (RainRes_Int_Int){ .err = 1 };
    char hbuf[1025];
    if (!rain_cpath_copy(host, hbuf)) return (RainRes_Int_Int){ .err = 1 };
#ifdef RAIN_SIM_MODE
    char rip[64]; int count = rain_dns_lookup_reg(hbuf, rip);
    if (!count) return (RainRes_Int_Int){ .err = 2 };
    return rain_sim_udp_send_to(u, count == 2 ? "localhost" : rip, port, buf);
#else
    char pstr[16]; snprintf(pstr, sizeof(pstr), "%lld", (long long)port);
    struct addrinfo hints; memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC; hints.ai_socktype = SOCK_DGRAM;
    struct addrinfo *res = NULL;
    if (rain_getaddrinfo_dispatch(hbuf, pstr, &hints, &res) != 0 || !res)
        return (RainRes_Int_Int){ .err = 1 };
    RainRes_Int_Int sent = { .err = 1 };
    for (struct addrinfo *p = res; p; p = p->ai_next) {
        sent = rain_udp_send_addr(u->fd, buf, p->ai_addr, p->ai_addrlen);
        if (sent.is_ok || sent.err == 12) break;
    }
    freeaddrinfo(res);
    return sent;
#endif
}
#ifdef RAIN_SIM_MODE
typedef struct { bool used; char path[108]; int fd; uint16_t port; } Rain_SimUnixLst;
Rain_SimUnixLst g_sim_unix_lst[16];
#endif
RainRes_UnixListener_Int rain_unix_listen(const Rain_Bytes *path) {
    if (g_rain_caps.net_h != RAIN_CAP_OS && g_rain_caps.net_h != RAIN_CAP_EVENT)
        return (RainRes_UnixListener_Int){ .err = 9 };
    uint32_t pl = rain_bytes_raw_len(path);
    if (pl == 0u || pl >= 104u || memchr(rain_bytes_ptr(path), 0, pl))
        return (RainRes_UnixListener_Int){ .err = 1 };
    char pbuf[108]; memcpy(pbuf, rain_bytes_ptr(path), pl); pbuf[pl] = '\0';
#ifdef RAIN_SIM_MODE
    RainRes_TcpListener_Int tr = rain_sim_tcp_listen("unix", 0);
    if (!tr.is_ok) return (RainRes_UnixListener_Int){ .err = tr.err };
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    int slot = -1;
    for (uint32_t i = 0u; i < 16u; i++) {
        if (g_sim_unix_lst[i].used && strcmp(g_sim_unix_lst[i].path, pbuf) == 0) {
            slot = -1; break;
        }
        if (!g_sim_unix_lst[i].used && slot < 0) slot = (int)i;
    }
    if (slot < 0) {
        (void)pthread_mutex_unlock(&g_rain_sim_mu);
        (void)rain_sim_tcp_close_listener(tr.ok);
        return (RainRes_UnixListener_Int){ .err = 2 };
    }
    g_sim_unix_lst[slot].used = true; memcpy(g_sim_unix_lst[slot].path, pbuf, pl + 1u);
    g_sim_unix_lst[slot].fd = tr.ok.fd; g_sim_unix_lst[slot].port = tr.ok.port;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    Rain_UnixListener ul = { .fd = tr.ok.fd };
    return (RainRes_UnixListener_Int){ .is_ok = true, .ok = ul };
#else
    int fd = rain_socket_open(AF_UNIX, SOCK_STREAM, 0, rain_socket_evented());
    if (fd < 0) return (RainRes_UnixListener_Int){ .err = 1 };
    struct sockaddr_un sa; memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX; memcpy(sa.sun_path, pbuf, pl + 1u);
    if (bind(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0 ||
        listen(fd, SOMAXCONN > 1024 ? SOMAXCONN : 1024) != 0) {
        close(fd); return (RainRes_UnixListener_Int){ .err = 2 };
    }
    Rain_UnixListener ul = { .fd = fd };
    return (RainRes_UnixListener_Int){ .is_ok = true, .ok = ul };
#endif
}
RainRes_UnixStream_Int rain_unix_accept(const Rain_UnixListener *l) {
#ifdef RAIN_SIM_MODE
    Rain_TcpListener tl = { .fd = l->fd, .port = 0u };
    RainRes_TcpStream_Int tr = rain_sim_tcp_accept(&tl);
    if (!tr.is_ok) return (RainRes_UnixStream_Int){ .err = tr.err };
    return (RainRes_UnixStream_Int){ .is_ok = true,
        .ok = { .fd = tr.ok.fd } };
#else
    int cfd = rain_socket_accept(l->fd);
    if (cfd < 0) return (RainRes_UnixStream_Int){ .err = 1 };
    return (RainRes_UnixStream_Int){ .is_ok = true, .ok = { .fd = cfd } };
#endif
}
RainRes_UnixStream_Int rain_unix_connect(const Rain_Bytes *path) {
    if (rain_sim_fault(RAIN_SIM_NET, "net", "unix_connect"))
        return (RainRes_UnixStream_Int){ .err = 11 };
    if (g_rain_caps.net_h != RAIN_CAP_OS && g_rain_caps.net_h != RAIN_CAP_EVENT)
        return (RainRes_UnixStream_Int){ .err = 9 };
    uint32_t pl = rain_bytes_raw_len(path);
    if (pl == 0u || pl >= 104u || memchr(rain_bytes_ptr(path), 0, pl))
        return (RainRes_UnixStream_Int){ .err = 1 };
    char pbuf[108]; memcpy(pbuf, rain_bytes_ptr(path), pl); pbuf[pl] = '\0';
#ifdef RAIN_SIM_MODE
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    uint16_t port = 0u;
    for (uint32_t i = 0u; i < 16u; i++)
        if (g_sim_unix_lst[i].used && strcmp(g_sim_unix_lst[i].path, pbuf) == 0) {
            port = g_sim_unix_lst[i].port; break;
        }
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    if (port == 0u) return (RainRes_UnixStream_Int){ .err = 2 };
    RainRes_TcpStream_Int tr = rain_sim_tcp_connect("unix", (int64_t)port);
    if (!tr.is_ok) return (RainRes_UnixStream_Int){ .err = tr.err };
    return (RainRes_UnixStream_Int){ .is_ok = true,
        .ok = { .fd = tr.ok.fd } };
#else
    int fd = rain_socket_open(AF_UNIX, SOCK_STREAM, 0, rain_socket_evented());
    if (fd < 0) return (RainRes_UnixStream_Int){ .err = 1 };
    struct sockaddr_un sa; memset(&sa, 0, sizeof(sa));
    sa.sun_family = AF_UNIX; memcpy(sa.sun_path, pbuf, pl + 1u);
    int rc; do { rc = connect(fd, (struct sockaddr *)&sa, sizeof(sa)); }
    while (rc != 0 && errno == EINTR);
    if (rc != 0 && errno == EINPROGRESS) {
        int ev = 0; socklen_t el = sizeof(ev);
        if (rain_event_wait_fd(fd, true, 5000LL) > 0 &&
            getsockopt(fd, SOL_SOCKET, SO_ERROR, &ev, &el) == 0 && ev == 0) rc = 0;
    }
    if (rc != 0) {
        rain_event_forget_fd(fd); close(fd);
        return (RainRes_UnixStream_Int){ .err = 2 };
    }
    rain_fd_timeout_set(fd, 0LL);
    return (RainRes_UnixStream_Int){ .is_ok = true,
        .ok = { .fd = fd } };
#endif
}
RainRes_Int_Int rain_unix_send_buf(
        const Rain_UnixStream *s, const Rain_ByteBuf *b) {
    return rain_tcp_send_raw(s->fd, b->data, b->len);
}
RainRes_Int_Int rain_unix_recv_buf(
        const Rain_UnixStream *s, Rain_ByteBuf *b, int64_t max_b) {
    Rain_TcpStream ts = { .fd = s->fd };
    return rain_tcp_recv_buf(&ts, b, max_b);
}
RainRes_Unit_Int rain_unix_set_timeout(
        const Rain_UnixStream *s, int64_t ms) {
    Rain_TcpStream ts = { .fd = s->fd };
    return rain_tcp_set_timeout(&ts, ms);
}
int rain_unix_close_stream(Rain_UnixStream s) {
    Rain_TcpStream ts = { .fd = s.fd }; return rain_tcp_close_stream(ts);
}
int rain_unix_close_listener(Rain_UnixListener l) {
#ifdef RAIN_SIM_MODE
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    for (uint32_t i = 0u; i < 16u; i++)
        if (g_sim_unix_lst[i].used && g_sim_unix_lst[i].fd == l.fd)
            g_sim_unix_lst[i].used = false;
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    Rain_TcpListener tl = { .fd = l.fd, .port = 0u };
    return rain_sim_tcp_close_listener(tl);
#else
    if (l.fd >= 0) { rain_event_forget_fd(l.fd); close(l.fd); }
    return 0;
#endif
}
#define RAIN_ENTROPY_MOCK_INITIAL 0x5241494e563036ull
_Thread_local uint64_t g_rain_mock_entropy_tls = RAIN_ENTROPY_MOCK_INITIAL;
static uint64_t *rain_mock_entropy_state(void) {
    if (!rain_fiber_active()) return &g_rain_mock_entropy_tls;
    static const uint64_t initial = RAIN_ENTROPY_MOCK_INITIAL;
    return rain_fiber_local(RAIN_SLOT_ENTROPY, sizeof(initial), &initial, NULL);
}
#ifdef RAIN_SIM_MODE
static uint64_t rain_sim_ent_next(void) {
    (void)pthread_mutex_lock(&g_rain_sim_mu);
    rain_sim_init_locked();
    uint64_t v = rain_sim_step_rng(&g_rain_sim_ent_st);
    (void)pthread_mutex_unlock(&g_rain_sim_mu);
    return v;
}
#endif
int rain_entropy_mock_seed(int64_t seed) {
    *rain_mock_entropy_state() = (uint64_t)seed;
    return 0;
}
static bool rain_os_csprng(uint8_t *dst, size_t len) {
#ifdef __APPLE__
    arc4random_buf(dst, len); return true;
#elif defined(__linux__)
    size_t off = 0u;
    while (off < len) {
        ssize_t n = getrandom(dst + off, len - off, 0);
        if (n > 0) { off += (size_t)n; continue; }
        if (n < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
#else
    (void)dst; (void)len; return false;
#endif
}
int64_t rain_entropy_u64(void) {
    if (g_rain_caps.entropy_h == RAIN_CAP_MOCK)
        return (int64_t)rain_sim_step_rng(rain_mock_entropy_state());
    if (g_rain_caps.entropy_h != RAIN_CAP_OS) rain_trap(9);
#ifdef RAIN_SIM_MODE
    return (int64_t)rain_sim_ent_next();
#else
    uint64_t v = 0ull;
    if (!rain_os_csprng((uint8_t *)&v, sizeof(v))) rain_trap(1);
    return (int64_t)v;
#endif
}
RainRes_Int_Int rain_entropy_fill(Rain_ByteBuf *buf, int64_t len) {
    if (len < 0 || len > (int64_t)RAIN_BYTES_MAX) return (RainRes_Int_Int){ .err = 1 };
    if (g_rain_caps.entropy_h != RAIN_CAP_OS && g_rain_caps.entropy_h != RAIN_CAP_MOCK)
        return (RainRes_Int_Int){ .err = 9 };
    if (!rain_buf_grow(buf, (uint32_t)len)) return (RainRes_Int_Int){ .err = 2 };
    if (len == 0) return (RainRes_Int_Int){ .is_ok = true };
    uint8_t *dst = buf->data + buf->len;
    if (g_rain_caps.entropy_h == RAIN_CAP_MOCK) {
        uint64_t *state = rain_mock_entropy_state();
        for (uint32_t i = 0u; i < (uint32_t)len; i += 8u) {
            uint64_t w = rain_sim_step_rng(state);
            uint32_t rem = (uint32_t)len - i;
            memcpy(dst + i, &w, rem < 8u ? rem : 8u);
        }
        buf->len += (uint32_t)len;
        return (RainRes_Int_Int){ .is_ok = true, .ok = len };
    }
#ifdef RAIN_SIM_MODE
    for (uint32_t i = 0u; i < (uint32_t)len; i += 8u) {
        uint64_t w = rain_sim_ent_next();
        uint32_t rem = (uint32_t)len - i;
        memcpy(dst + i, &w, rem < 8u ? rem : 8u);
    }
    buf->len += (uint32_t)len;
    return (RainRes_Int_Int){ .is_ok = true, .ok = len };
#else
    if (!rain_os_csprng(dst, (size_t)len)) return (RainRes_Int_Int){ .err = 1 };
    buf->len += (uint32_t)len;
    return (RainRes_Int_Int){ .is_ok = true, .ok = len };
#endif
}
int64_t rain_clock_wall_ms(void) {
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.clock_h == RAIN_CAP_OS)
        return rain_time_add(1700000000000LL, rain_sim_clock_now());
#endif
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK)
        return rain_time_add(1700000000000LL, g_rain_mock_clock_ms);
    if (g_rain_caps.clock_h != RAIN_CAP_OS) return 0LL;
    struct timespec ts;
    if (clock_gettime(CLOCK_REALTIME, &ts) != 0) return 0LL;
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000LL);
}
int rain_clock_sleep_ms(int64_t ms) {
    if (ms <= 0LL) return 0;
#ifdef RAIN_SIM_MODE
    if (g_rain_caps.clock_h == RAIN_CAP_OS) {
        rain_sim_sleep_ms(ms); return 0;
    }
#endif
    if (g_rain_caps.clock_h == RAIN_CAP_MOCK) return rain_clock_tick(ms);
    if (g_rain_caps.clock_h != RAIN_CAP_OS) return 0;
#ifndef RAIN_SIM_MODE
    if (rain_fiber_active() && g_rain_fiber_hooks.sleep_ms != NULL) {
        g_rain_fiber_hooks.sleep_ms(ms); return 0;
    }
#endif
    struct timespec req, rem;
    req.tv_sec = (time_t)(ms / 1000LL);
    req.tv_nsec = (long)((ms % 1000LL) * 1000000LL);
    while (nanosleep(&req, &rem) != 0 && errno == EINTR) req = rem;
    return 0;
}
extern char **environ;
typedef struct { bool used; char cmd[256]; int64_t code; uint8_t out[1024];
    uint32_t out_len; uint8_t err[1024]; uint32_t err_len; } Rain_MockProc;
_Thread_local Rain_MockProc g_rain_mock_procs_tls[16];
static Rain_MockProc *rain_mock_proc_table(void) {
    if (!rain_fiber_active()) return g_rain_mock_procs_tls;
    return rain_fiber_local(RAIN_SLOT_PROC, sizeof(g_rain_mock_procs_tls), NULL, NULL);
}
int rain_proc_mock_register(
        const Rain_Bytes *cmd, int64_t code, const Rain_Bytes *out,
        const Rain_Bytes *err) {
    uint32_t cl = rain_bytes_raw_len(cmd);
    if (cl == 0u || cl >= 256u || memchr(rain_bytes_ptr(cmd), 0, cl)) return 0;
    Rain_MockProc *procs = rain_mock_proc_table();
    int slot = -1;
    for (uint32_t i = 0u; i < 16u; i++) {
        if (procs[i].used && strlen(procs[i].cmd) == cl &&
            memcmp(procs[i].cmd, rain_bytes_ptr(cmd), cl) == 0) {
            slot = (int)i; break;
        }
        if (!procs[i].used && slot < 0) slot = (int)i;
    }
    if (slot < 0) return 0;
    Rain_MockProc *mp = &procs[slot];
    mp->used = true; memcpy(mp->cmd, rain_bytes_ptr(cmd), cl); mp->cmd[cl] = '\0';
    mp->code = code;
    mp->out_len = rain_bytes_raw_len(out);
    if (mp->out_len > 1024u) mp->out_len = 1024u;
    if (mp->out_len > 0u) memcpy(mp->out, rain_bytes_ptr(out), mp->out_len);
    mp->err_len = rain_bytes_raw_len(err);
    if (mp->err_len > 1024u) mp->err_len = 1024u;
    if (mp->err_len > 0u) memcpy(mp->err, rain_bytes_ptr(err), mp->err_len);
    return 0;
}
RainRes_Int_Int rain_proc_run_mock(const Rain_Bytes *cmd,
                                   Rain_ByteBuf *ob, Rain_ByteBuf *eb) {
    uint32_t cl = rain_bytes_raw_len(cmd);
    Rain_MockProc *procs = rain_mock_proc_table();
    for (uint32_t i = 0u; i < 16u; i++) {
        Rain_MockProc *mp = &procs[i];
        if (!mp->used || strlen(mp->cmd) != cl ||
            memcmp(mp->cmd, rain_bytes_ptr(cmd), cl) != 0) continue;
        if (ob != NULL && mp->out_len > 0u) {
            if (!rain_buf_grow(ob, mp->out_len)) return (RainRes_Int_Int){ .err = 2 };
            memcpy(ob->data + ob->len, mp->out, mp->out_len); ob->len += mp->out_len;
        }
        if (eb != NULL && mp->err_len > 0u) {
            if (!rain_buf_grow(eb, mp->err_len)) return (RainRes_Int_Int){ .err = 2 };
            memcpy(eb->data + eb->len, mp->err, mp->err_len); eb->len += mp->err_len;
        }
        return (RainRes_Int_Int){ .is_ok = true, .ok = mp->code };
    }
    return (RainRes_Int_Int){ .err = 1 };
}
static int rain_proc_drain(int fd_out, int fd_err, Rain_ByteBuf *ob, Rain_ByteBuf *eb) {
    struct pollfd pf[2];
    pf[0].fd = fd_out; pf[0].events = POLLIN;
    pf[1].fd = fd_err; pf[1].events = POLLIN;
    int open_n = 2; int err = 0; uint8_t tmp[4096];
    while (open_n > 0) {
        int pr = poll(pf, 2u, -1);
        if (pr < 0 && errno == EINTR) continue;
        if (pr < 0) { err = 1; break; }
        for (int k = 0; k < 2; k++) {
            if (pf[k].fd < 0 || pf[k].revents == 0) continue;
            ssize_t n = read(pf[k].fd, tmp, sizeof(tmp));
            if (n > 0) {
                Rain_ByteBuf *dst = (k == 0) ? ob : eb;
                if (!rain_buf_grow(dst, (uint32_t)n)) { err = 2; }
                else { memcpy(dst->data + dst->len, tmp, (size_t)n);
                       dst->len += (uint32_t)n; }
            } else if (n == 0 || (n < 0 && errno != EINTR)) {
                if (n < 0) err = 1;
                close(pf[k].fd); pf[k].fd = -1; open_n -= 1;
            }
        }
    }
    if (pf[0].fd >= 0) close(pf[0].fd);
    if (pf[1].fd >= 0) close(pf[1].fd);
    return err;
}
#ifndef RAIN_SIM_MODE
int rain_proc_pipe(int p[2]) {
#ifdef __linux__
    if (pipe2(p, O_CLOEXEC) != 0) return -1;
#else
    if (pipe(p) != 0) return -1;
#endif
    for (int i = 0; i < 2; i++) {
        if (p[i] <= STDERR_FILENO) {
            int high = fcntl(p[i], F_DUPFD_CLOEXEC, 3);
            if (high < 0) goto fail;
            close(p[i]); p[i] = high;
        } else if (fcntl(p[i], F_SETFD, FD_CLOEXEC) != 0) goto fail;
    }
    return 0;
fail:
    close(p[0]); close(p[1]); return -1;
}
void rain_proc_close_fds_from(int lowfd) {
#ifdef SYS_close_range
    if (syscall(SYS_close_range, (unsigned)lowfd, ~0u, 0u) == 0) return;
#endif
#ifdef __APPLE__
    const char *fd_dir = "/dev/fd";
#else
    const char *fd_dir = "/proc/self/fd";
#endif
    int dfd = open(fd_dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
        DIR *dir = fdopendir(dfd);
        if (dir) {
            struct dirent *de;
            while ((de = readdir(dir)) != NULL) {
                char *end = NULL;
                long v = strtol(de->d_name, &end, 10);
                if (end && *end == '\0' && v >= (long)lowfd && v != (long)dfd && v <= INT_MAX)
                    close((int)v);
            }
            closedir(dir);
            return;
        }
        close(dfd);
    }
    long lim = sysconf(_SC_OPEN_MAX);
    if (lim < 1024L) lim = 1024L;
    if (lim > 65536L) lim = 65536L;
    for (int fd = lowfd; fd < (int)lim; fd++) close(fd);
}
#if defined(__linux__)
extern int posix_spawn_file_actions_addclosefrom_np(posix_spawn_file_actions_t *, int)
    __attribute__((weak));
static int rain_proc_spawn_fork(pid_t *pid, char **argv, int out, int err) {
    pid_t child = fork();
    if (child < 0) return errno ? errno : EAGAIN;
    if (child == 0) {
        sigset_t empty_mask;
        sigemptyset(&empty_mask);
        (void)sigprocmask(SIG_SETMASK, &empty_mask, NULL);
        int devnull = open("/dev/null", O_RDONLY);
        if (devnull < 0 || dup2(devnull, STDIN_FILENO) < 0 ||
            dup2(out, STDOUT_FILENO) < 0 || dup2(err, STDERR_FILENO) < 0) _exit(127);
        rain_proc_close_fds_from(3);
        execvp(argv[0], argv);
        _exit(127);
    }
    *pid = child;
    return 0;
}
#endif
static int rain_proc_spawn(pid_t *pid, char **argv, int out, int err) {
#if defined(__linux__)
#ifndef RAIN_FORCE_PROC_FORK
    if (!posix_spawn_file_actions_addclosefrom_np)
        return rain_proc_spawn_fork(pid, argv, out, err);
#else
    return rain_proc_spawn_fork(pid, argv, out, err);
#endif
#endif
    posix_spawn_file_actions_t fa; posix_spawnattr_t attr;
    int rc = posix_spawn_file_actions_init(&fa);
    if (rc != 0) return rc;
    rc = posix_spawnattr_init(&attr);
    if (rc != 0) { posix_spawn_file_actions_destroy(&fa); return rc; }
    sigset_t empty_mask;
    sigemptyset(&empty_mask);
    rc = posix_spawnattr_setsigmask(&attr, &empty_mask);
    if (!rc) rc = posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    if (!rc) rc = posix_spawn_file_actions_adddup2(&fa, out, STDOUT_FILENO);
    if (!rc) rc = posix_spawn_file_actions_adddup2(&fa, err, STDERR_FILENO);
#ifdef __APPLE__
    if (!rc) rc = posix_spawnattr_setflags(&attr,
        POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGMASK);
#elif defined(__linux__)
    if (!rc) rc = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
    if (!rc) rc = posix_spawn_file_actions_addclosefrom_np(&fa, 3);
#else
    rc = ENOTSUP;
#endif
    if (!rc) rc = posix_spawnp(pid, argv[0], &fa, &attr, argv, environ);
    posix_spawnattr_destroy(&attr); posix_spawn_file_actions_destroy(&fa); return rc;
}
#endif
RainRes_Int_Int rain_proc_run(
        const Rain_Bytes *cmd, const Rain_List_Bytes *args,
        Rain_ByteBuf *ob, Rain_ByteBuf *eb) {
    if (g_rain_caps.process_h != RAIN_CAP_MOCK && g_rain_caps.process_h != RAIN_CAP_OS)
        return (RainRes_Int_Int){ .err = 9 };
    if (!rain_valid_path(cmd) || args->len > 4096u) return (RainRes_Int_Int){ .err = 1 };
    for (uint32_t i = 0u; i < args->len; i++) {
        const Rain_Bytes *a = &args->items[i];
        if (memchr(rain_bytes_ptr(a), 0, rain_bytes_raw_len(a)))
            return (RainRes_Int_Int){ .err = 1 };
    }
    if (g_rain_caps.process_h == RAIN_CAP_MOCK) return rain_proc_run_mock(cmd, ob, eb);
#ifdef RAIN_SIM_MODE
    return rain_proc_run_mock(cmd, ob, eb);
#else
    char **argv = (char **)calloc((size_t)args->len + 2u, sizeof(char *));
    if (!argv) return (RainRes_Int_Int){ .err = 2 };
    uint32_t ac = 0u;
    uint32_t cl = rain_bytes_raw_len(cmd);
    argv[ac] = (char *)malloc((size_t)cl + 1u);
    if (!argv[ac]) { free(argv); return (RainRes_Int_Int){ .err = 2 }; }
    memcpy(argv[ac], rain_bytes_ptr(cmd), cl); argv[ac][cl] = '\0'; ac += 1u;
    bool arg_ok = true;
    for (uint32_t i = 0u; i < args->len; i++) {
        uint32_t al = rain_bytes_raw_len(&args->items[i]);
        const uint8_t *ap = rain_bytes_ptr(&args->items[i]);
        argv[ac] = (char *)malloc((size_t)al + 1u);
        if (!argv[ac]) { arg_ok = false; break; }
        if (al > 0u) memcpy(argv[ac], ap, al); argv[ac][al] = '\0'; ac += 1u;
    }
    argv[ac] = NULL;
    int op[2], ep[2]; int rc = 1; pid_t pid = 0;
    if (arg_ok && rain_proc_pipe(op) == 0) {
        if (rain_proc_pipe(ep) == 0) {
            rc = rain_proc_spawn(&pid, argv, op[1], ep[1]);
            close(ep[1]); if (rc) close(ep[0]);
        }
        close(op[1]); if (rc) close(op[0]);
    }
    for (uint32_t i = 0u; i < ac; i++) free(argv[i]);
    free(argv);
    if (rc != 0) return (RainRes_Int_Int){ .err = arg_ok ? 1 : 2 };
    int derr = rain_proc_drain(op[0], ep[0], ob, eb);
    int st = 0;
    pid_t waited;
    do { waited = waitpid(pid, &st, 0); } while (waited < 0 && errno == EINTR);
    if (waited != pid || !(WIFEXITED(st) || WIFSIGNALED(st)))
        return (RainRes_Int_Int){ .err = 1 };
    if (derr != 0) return (RainRes_Int_Int){ .err = derr };
    int64_t code = WIFEXITED(st) ? (int64_t)WEXITSTATUS(st)
                                 : (128LL + (int64_t)WTERMSIG(st));
    return (RainRes_Int_Int){ .is_ok = true, .ok = code };
#endif
}
enum { RAIN_MOCK_LINE_CAP = 64u, RAIN_MOCK_LINE_MAX_BYTES = RAIN_BYTES_MAX };
typedef struct { uint8_t *data; uint32_t len, pos; } Rain_MockLine;
typedef struct {
    Rain_MockLine lines[RAIN_MOCK_LINE_CAP]; uint32_t head, tail;
} Rain_MockInput;
static pthread_key_t g_rain_mock_input_key;
static pthread_once_t g_rain_mock_input_once = PTHREAD_ONCE_INIT;
static Rain_MockInput g_rain_mock_input_main;
static pthread_t g_rain_mock_main_tid;
static bool g_rain_mock_main_init = false;
static void rain_mock_input_clear(Rain_MockInput *input) {
    if (!input) return;
    for (uint32_t i = 0u; i < RAIN_MOCK_LINE_CAP; i++) {
        free(input->lines[i].data);
        input->lines[i].data = NULL;
        input->lines[i].len = 0u;
        input->lines[i].pos = 0u;
    }
    input->head = 0u;
    input->tail = 0u;
}
static void rain_mock_input_drop(void *p) {
    rain_mock_input_clear((Rain_MockInput *)p);
    free(p);
}
static void rain_mock_input_atexit(void) { rain_mock_input_clear(&g_rain_mock_input_main); }
static void rain_mock_input_key_init(void) {
    (void)pthread_key_create(&g_rain_mock_input_key, rain_mock_input_drop);
    g_rain_mock_main_tid = pthread_self();
    g_rain_mock_main_init = true;
    (void)atexit(rain_mock_input_atexit);
}
static Rain_MockInput *rain_stdio_mock_input(void) {
    if (rain_fiber_active()) {
        return rain_fiber_local(RAIN_SLOT_INPUT, sizeof(Rain_MockInput),
                                NULL, rain_mock_input_drop);
    }
    (void)pthread_once(&g_rain_mock_input_once, rain_mock_input_key_init);
    if (g_rain_mock_main_init && pthread_equal(pthread_self(), g_rain_mock_main_tid)) {
        return &g_rain_mock_input_main;
    }
    Rain_MockInput *in = (Rain_MockInput *)pthread_getspecific(g_rain_mock_input_key);
    if (!in) {
        in = (Rain_MockInput *)calloc(1u, sizeof(Rain_MockInput));
        if (!in) abort();
        (void)pthread_setspecific(g_rain_mock_input_key, in);
    }
    return in;
}
int rain_stdio_mock_push_input(const Rain_Bytes *line) {
    Rain_MockInput *input = rain_stdio_mock_input();
    uint32_t next = (input->tail + 1u) % RAIN_MOCK_LINE_CAP;
    if (next == input->head) return 0;
    uint32_t n = rain_bytes_raw_len(line);
    if (n > RAIN_MOCK_LINE_MAX_BYTES) n = RAIN_MOCK_LINE_MAX_BYTES;
    Rain_MockLine *tail = &input->lines[input->tail];
    free(tail->data);
    tail->data = NULL;
    if (n > 0u) {
        tail->data = (uint8_t *)malloc((size_t)n);
        if (!tail->data) return 0;
        memcpy(tail->data, rain_bytes_ptr(line), n);
    }
    tail->pos = 0u; tail->len = n; input->tail = next;
    return 0;
}
RainRes_Int_Int rain_stdio_read_line(Rain_ByteBuf *buf, int64_t max_b) {
    if (max_b <= 0 || max_b > (int64_t)RAIN_BYTES_MAX) return (RainRes_Int_Int){ .err = 1 };
    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {
        Rain_MockInput *input = rain_stdio_mock_input();
        if (input->head == input->tail)
            return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL };
        Rain_MockLine *ml = &input->lines[input->head];
        uint32_t left = ml->len - ml->pos;
        uint32_t n = left < (uint32_t)max_b ? left : (uint32_t)max_b;
        const uint8_t *start = ml->data ? ml->data + ml->pos : NULL;
        const uint8_t *nl = (start && n > 0u) ? memchr(start, '\n', n) : NULL;
        if (nl) n = (uint32_t)(nl - start) + 1u;
        if (!rain_buf_grow(buf, n)) return (RainRes_Int_Int){ .err = 2 };
        if (n > 0u) memcpy(buf->data + buf->len, start, n);
        buf->len += n; ml->pos += n;
        if (ml->pos == ml->len) {
            free(ml->data);
            ml->data = NULL;
            ml->len = 0u;
            ml->pos = 0u;
            input->head = (input->head + 1u) % RAIN_MOCK_LINE_CAP;
        }
        return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n };
    }
    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return (RainRes_Int_Int){ .err = 9 };
#ifdef RAIN_SIM_MODE
    return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL };
#else
    uint32_t got = 0u;
    while (got < (uint32_t)max_b) {
        uint8_t ch = 0u;
        ssize_t nr = read(STDIN_FILENO, &ch, 1u);
        if (nr < 0) {
            if (errno == EINTR) continue;
            (void)fgetc(stdin);
            return (RainRes_Int_Int){ .err = 1 };
        }
        if (nr == 0) break;
        if (!rain_buf_grow(buf, 1u)) return (RainRes_Int_Int){ .err = 2 };
        buf->data[buf->len++] = ch;
        got += 1u;
        if (ch == (uint8_t)'\n') break;
    }
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)got };
#endif
}
RainRes_Int_Int rain_stdio_read_bytes(Rain_ByteBuf *buf, int64_t max_b) {
    if (max_b <= 0 || max_b > (int64_t)RAIN_BYTES_MAX) return (RainRes_Int_Int){ .err = 1 };
    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {
        Rain_MockInput *input = rain_stdio_mock_input();
        if (input->head == input->tail)
            return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL };
        Rain_MockLine *ml = &input->lines[input->head];
        uint32_t left = ml->len - ml->pos;
        uint32_t n = left < (uint32_t)max_b ? left : (uint32_t)max_b;
        if (!rain_buf_grow(buf, n)) return (RainRes_Int_Int){ .err = 2 };
        if (n > 0u) memcpy(buf->data + buf->len, ml->data + ml->pos, n);
        buf->len += n;
        ml->pos += n;
        if (ml->pos == ml->len) {
            free(ml->data);
            ml->data = NULL;
            ml->len = 0u;
            ml->pos = 0u;
            input->head = (input->head + 1u) % RAIN_MOCK_LINE_CAP;
        }
        return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)n };
    }
    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return (RainRes_Int_Int){ .err = 9 };
#ifdef RAIN_SIM_MODE
    return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL };
#else
    uint32_t req = (uint32_t)max_b > 65536u ? 65536u : (uint32_t)max_b;
    uint8_t tmp[4096];
    uint32_t chunk = req > (uint32_t)sizeof(tmp) ? (uint32_t)sizeof(tmp) : req;
    ssize_t nr;
    do { nr = read(STDIN_FILENO, tmp, chunk); } while (nr < 0 && errno == EINTR);
    if (nr < 0) return (RainRes_Int_Int){ .err = 1 };
    if (nr == 0) return (RainRes_Int_Int){ .is_ok = true, .ok = 0LL };
    if (!rain_buf_grow(buf, (uint32_t)nr)) return (RainRes_Int_Int){ .err = 2 };
    memcpy(buf->data + buf->len, tmp, (size_t)nr);
    buf->len += (uint32_t)nr;
    return (RainRes_Int_Int){ .is_ok = true, .ok = (int64_t)nr };
#endif
}
RainRes_Bool_Int rain_stdio_poll_readable(int64_t timeout_ms) {
    if (timeout_ms < -1 || timeout_ms > (int64_t)INT_MAX)
        return (RainRes_Bool_Int){ .err = 1 };
    if (g_rain_caps.stdio_h == RAIN_CAP_MOCK) {
        Rain_MockInput *input = rain_stdio_mock_input();
        return (RainRes_Bool_Int){ .is_ok = true, .ok = input->head != input->tail };
    }
    if (g_rain_caps.stdio_h != RAIN_CAP_OS) return (RainRes_Bool_Int){ .err = 9 };
#ifdef RAIN_SIM_MODE
    return (RainRes_Bool_Int){ .is_ok = true, .ok = false };
#else
    int64_t deadline = timeout_ms > 0 ? rain_time_add(rain_monotonic_ms(), timeout_ms) : 0;
    for (;;) {
        int wait_ms = (int)timeout_ms;
        if (timeout_ms > 0) {
            int64_t rem = deadline - rain_monotonic_ms();
            if (rem <= 0) return (RainRes_Bool_Int){ .is_ok = true, .ok = false };
            wait_ms = rem > (int64_t)INT_MAX ? INT_MAX : (int)rem;
        }
        struct pollfd pfd;
        pfd.fd = STDIN_FILENO;
        pfd.events = POLLIN;
        pfd.revents = 0;
        int pr = poll(&pfd, 1u, wait_ms);
        if (pr < 0 && errno == EINTR) continue;
        if (pr < 0) return (RainRes_Bool_Int){ .err = 1 };
        bool ready = pr > 0 && (pfd.revents & (POLLIN | POLLHUP | POLLERR)) != 0;
        return (RainRes_Bool_Int){ .is_ok = true, .ok = ready };
    }
#endif
}
