#if !defined(__APPLE__)
#define _XOPEN_SOURCE 700
#endif
#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef RAIN_FAST_VERSION_STR
#define RAIN_FAST_VERSION_STR "rain 0.14.0"
#endif

enum {
    FAST_MAX_LINE = 4608,
    FAST_MAX_IFACES = 256,
    FAST_MAX_FILE_BYTES = 16 * 1024 * 1024
};

static void fnv128_step(uint64_t *h1, uint64_t *h2, const uint8_t *p, size_t n) {
    assert(h1 != NULL);
    assert(h2 != NULL);
    uint64_t a = *h1;
    uint64_t b = *h2;
    for (size_t i = 0u; i < n; i++) {
        a = (a ^ (uint64_t)p[i]) * 1099511628211ull;
        b = (b ^ (uint64_t)(p[i] ^ 0x5Au)) * 1099511628211ull;
    }
    *h1 = a;
    *h2 = b;
}

static void fnv128_hex_str(const char *s, char out[33]) {
    assert(s != NULL);
    uint64_t h1 = 14695981039346656037ull;
    uint64_t h2 = 7809847782465536322ull;
    fnv128_step(&h1, &h2, (const uint8_t *)s, strlen(s));
    (void)snprintf(out, 33u, "%016llx%016llx",
                   (unsigned long long)h1, (unsigned long long)h2);
}

static void stat_mtime_parts(const struct stat *st, int64_t *sec, int64_t *nsec) {
#if defined(__APPLE__)
    *sec = (int64_t)st->st_mtimespec.tv_sec;
    *nsec = (int64_t)st->st_mtimespec.tv_nsec;
#else
    *sec = (int64_t)st->st_mtim.tv_sec;
    *nsec = (int64_t)st->st_mtim.tv_nsec;
#endif
}

static bool mtime_newer(const struct stat *a, const struct stat *b) {
    int64_t as = 0, an = 0, bs = 0, bn = 0;
    stat_mtime_parts(a, &as, &an);
    stat_mtime_parts(b, &bs, &bn);
    return as > bs || (as == bs && an > bn);
}

static bool is_binary_fresh(const char *self_path, const char *prefix) {
    struct stat self_st;
    if (stat(self_path, &self_st) != 0) { return false; }
    char p[PATH_MAX];
    struct stat src_st;
    int n1 = snprintf(p, sizeof(p), "%s/tools/rain_fast.c", prefix);
    if (n1 > 0 && (size_t)n1 < sizeof(p) && stat(p, &src_st) == 0) {
        if (mtime_newer(&src_st, &self_st)) { return false; }
    }
    int n2 = snprintf(p, sizeof(p), "%s/tools/rain.py", prefix);
    if (n2 > 0 && (size_t)n2 < sizeof(p) && stat(p, &src_st) == 0) {
        if (mtime_newer(&src_st, &self_st)) { return false; }
    }
    return true;
}

static bool resolve_cache_dir(char out[PATH_MAX]) {
    const char *env = getenv("RAIN_CACHE_DIR");
    if (env != NULL && env[0] != '\0') {
        int n = snprintf(out, PATH_MAX, "%s", env);
        return n > 0 && (size_t)n < PATH_MAX;
    }
    const char *home = getenv("HOME");
    if (home == NULL || home[0] == '\0') { return false; }
    int n = snprintf(out, PATH_MAX, "%s/.cache/rain", home);
    return n > 0 && (size_t)n < PATH_MAX;
}

static const char *effective_cc_env(void) {
    const char *cc = getenv("RAIN_CC");
    return (cc != NULL && cc[0] != '\0') ? cc : "default";
}

static const char *effective_cpu_env(const char *explicit_cpu) {
    if (explicit_cpu != NULL) { return explicit_cpu; }
    const char *env = getenv("RAIN_CPU");
    return (env != NULL && env[0] != '\0') ? env : "generic";
}

static bool imports_hash_file(const char *path, char out[33]) {
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) { return false; }
    if (st.st_size < 0 || st.st_size > FAST_MAX_FILE_BYTES) { return false; }
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) { return false; }
    uint64_t h1 = 14695981039346656037ull;
    uint64_t h2 = 7809847782465536322ull;
    char line[FAST_MAX_LINE];
    while (fgets(line, sizeof(line), fp) != NULL) {
        size_t len = strlen(line);
        if (len == sizeof(line) - 1u && line[len - 1u] != '\n') {
            (void)fclose(fp);
            return false;
        }
        size_t s = 0u;
        while (s < len && (line[s] == ' ' || line[s] == '\t')) { s += 1u; }
        if (len - s >= 7u && memcmp(line + s, "import", 6u) == 0 &&
            (line[s + 6u] == ' ' || line[s + 6u] == '\t')) {
            size_t e = len;
            while (e > s && (line[e - 1u] == '\n' || line[e - 1u] == '\r' ||
                             line[e - 1u] == ' ' || line[e - 1u] == '\t')) {
                e -= 1u;
            }
            fnv128_step(&h1, &h2, (const uint8_t *)(line + s), e - s);
            const uint8_t nl = (uint8_t)'\n';
            fnv128_step(&h1, &h2, &nl, 1u);
        }
    }
    (void)fclose(fp);
    (void)snprintf(out, 33u, "%016llx%016llx",
                   (unsigned long long)h1, (unsigned long long)h2);
    return true;
}

static bool check_watch_line(const char *rest) {
    char *p1 = NULL;
    char *p2 = NULL;
    char *p3 = NULL;
    long long want_sec = strtoll(rest, &p1, 10);
    if (p1 == rest || *p1 != ' ') { return false; }
    long long want_nsec = strtoll(p1 + 1, &p2, 10);
    if (p2 == p1 + 1 || *p2 != ' ') { return false; }
    long long want_sz = strtoll(p2 + 1, &p3, 10);
    if (p3 == p2 + 1 || *p3 != ' ') { return false; }
    const char *path = p3 + 1;
    struct stat st;
    if (stat(path, &st) != 0) { return false; }
    int64_t got_sec = 0, got_nsec = 0;
    stat_mtime_parts(&st, &got_sec, &got_nsec);
    return got_sec == (int64_t)want_sec && got_nsec == (int64_t)want_nsec &&
           (int64_t)st.st_size == (int64_t)want_sz;
}

static void strip_eol(char *line) {
    size_t n = strlen(line);
    while (n > 0u && (line[n - 1u] == '\n' || line[n - 1u] == '\r')) {
        line[--n] = '\0';
    }
}

static bool check_stamp_prefix_ok(const char *line, const char *key, const char *want) {
    size_t kl = strlen(key);
    return strncmp(line, key, kl) == 0 && line[kl] == ' ' && strcmp(line + kl + 1u, want) == 0;
}

typedef struct {
    char rainc[PATH_MAX];
    char *ifaces[FAST_MAX_IFACES];
    uint32_t iface_count;
    bool ok;
} CheckStamp;

static void free_check_stamp(CheckStamp *cs) {
    for (uint32_t i = 0u; i < cs->iface_count; i++) {
        free(cs->ifaces[i]);
        cs->ifaces[i] = NULL;
    }
    cs->iface_count = 0u;
}

static bool parse_check_stamp(const char *stamp_path, const char *prefix,
                              const char *entry_real, bool forbid_comments,
                              const char *cc_env, const char *imp_hash, CheckStamp *cs) {
    FILE *fp = fopen(stamp_path, "rb");
    if (fp == NULL) { return false; }
    char line[FAST_MAX_LINE];
    uint32_t seen = 0u;
    const char *want_forbid = forbid_comments ? "1" : "0";
    bool ok = true;
    while (ok && fgets(line, sizeof(line), fp) != NULL) {
        strip_eol(line);
        if (strcmp(line, "V1") == 0) { seen |= 1u; }
        else if (check_stamp_prefix_ok(line, "KIND", "chk")) { seen |= 2u; }
        else if (check_stamp_prefix_ok(line, "PREFIX", prefix)) { seen |= 4u; }
        else if (check_stamp_prefix_ok(line, "ENTRY", entry_real)) { seen |= 8u; }
        else if (check_stamp_prefix_ok(line, "FORBID", want_forbid)) { seen |= 16u; }
        else if (check_stamp_prefix_ok(line, "CC", cc_env)) { seen |= 32u; }
        else if (check_stamp_prefix_ok(line, "IMPHASH", imp_hash)) { seen |= 64u; }
        else if (strncmp(line, "RAINC ", 6u) == 0) {
            int n = snprintf(cs->rainc, sizeof(cs->rainc), "%s", line + 6u);
            ok = n > 0 && (size_t)n < sizeof(cs->rainc) && access(cs->rainc, X_OK) == 0;
            seen |= 128u;
        } else if (strncmp(line, "IFACE ", 6u) == 0) {
            if (cs->iface_count >= FAST_MAX_IFACES) { ok = false; break; }
            size_t ilen = strlen(line + 6u) + 1u;
            char *cp = (char *)malloc(ilen);
            if (cp == NULL) { ok = false; break; }
            memcpy(cp, line + 6u, ilen);
            cs->ifaces[cs->iface_count++] = cp;
        } else if (strncmp(line, "WATCH ", 6u) == 0) {
            ok = check_watch_line(line + 6u);
        } else if (strncmp(line, "ABSENT ", 7u) == 0) {
            struct stat st;
            ok = stat(line + 7u, &st) != 0;
        } else {
            ok = false;
        }
    }
    (void)fclose(fp);
    cs->ok = ok && seen == 255u;
    return cs->ok;
}

static bool try_fast_check(const char *prefix, int uargc, char **uargv) {
    bool as_json = false;
    bool forbid_comments = false;
    const char *file_arg = NULL;
    for (int i = 1; i < uargc; i++) {
        if (strcmp(uargv[i], "--json") == 0) { as_json = true; }
        else if (strcmp(uargv[i], "--forbid-comments") == 0) { forbid_comments = true; }
        else if (uargv[i][0] == '-') { return false; }
        else if (file_arg == NULL) { file_arg = uargv[i]; }
        else { return false; }
    }
    if (file_arg == NULL) { return false; }
    char entry_real[PATH_MAX];
    if (realpath(file_arg, entry_real) == NULL) { return false; }
    char imp_hash[33];
    if (!imports_hash_file(entry_real, imp_hash)) { return false; }
    char cache_dir[PATH_MAX];
    if (!resolve_cache_dir(cache_dir)) { return false; }
    const char *cc_env = effective_cc_env();
    char key_buf[PATH_MAX + 256];
    int kn = snprintf(key_buf, sizeof(key_buf), "chk\n%s\n%d\n%s",
                      entry_real, forbid_comments ? 1 : 0, cc_env);
    if (kn <= 0 || (size_t)kn >= sizeof(key_buf)) { return false; }
    char key_hex[33];
    fnv128_hex_str(key_buf, key_hex);
    char stamp_path[PATH_MAX];
    int sn = snprintf(stamp_path, sizeof(stamp_path), "%s/fast_stamps/chk-%s.stamp",
                      cache_dir, key_hex);
    if (sn <= 0 || (size_t)sn >= sizeof(stamp_path)) { return false; }
    CheckStamp cs;
    memset(&cs, 0, sizeof(cs));
    if (!parse_check_stamp(stamp_path, prefix, entry_real, forbid_comments,
                           cc_env, imp_hash, &cs)) {
        free_check_stamp(&cs);
        return false;
    }
    char *args[FAST_MAX_IFACES * 2 + 8];
    uint32_t ac = 0u;
    args[ac++] = cs.rainc;
    args[ac++] = "check";
    if (as_json) { args[ac++] = "--json"; }
    if (forbid_comments) { args[ac++] = "--forbid-comments"; }
    for (uint32_t i = 0u; i < cs.iface_count; i++) {
        args[ac++] = "-I";
        args[ac++] = cs.ifaces[i];
    }
    args[ac++] = (char *)file_arg;
    args[ac] = NULL;
    execv(cs.rainc, args);
    free_check_stamp(&cs);
    return false;
}

typedef struct {
    bool is_run;
    bool release;
    bool forbid_comments;
    const char *cpu;
    const char *out_arg;
    const char *file_arg;
    int prog_idx;
} BuildArgs;

static bool parse_build_or_run_args(int uargc, char **uargv, BuildArgs *ba) {
    memset(ba, 0, sizeof(*ba));
    ba->is_run = strcmp(uargv[0], "run") == 0;
    ba->prog_idx = uargc;
    for (int i = 1; i < uargc; i++) {
        if (ba->is_run && strcmp(uargv[i], "--") == 0) { ba->prog_idx = i + 1; break; }
        if (strcmp(uargv[i], "--release") == 0) { ba->release = true; }
        else if (strcmp(uargv[i], "--forbid-comments") == 0) { ba->forbid_comments = true; }
        else if (strcmp(uargv[i], "--cpu") == 0 && i + 1 < uargc) { ba->cpu = uargv[++i]; }
        else if (!ba->is_run && strcmp(uargv[i], "-o") == 0 && i + 1 < uargc) {
            ba->out_arg = uargv[++i];
        } else if (uargv[i][0] == '-') {
            return false;
        } else if (ba->file_arg == NULL) {
            ba->file_arg = uargv[i];
        } else {
            return false;
        }
    }
    return ba->file_arg != NULL;
}

static bool check_tool_path(const char *tool, const char *want) {
    assert(tool != NULL);
    assert(want != NULL);
    if (strchr(tool, '/') != NULL) { return strcmp(tool, want) == 0; }
    const char *dir = getenv("PATH");
    if (dir == NULL || dir[0] == '\0') { return false; }
    for (;;) {
        size_t len = strcspn(dir, ":");
        if (len >= PATH_MAX) { return false; }
        const char *sep = len == 0u || dir[len - 1u] == '/' ? "" : "/";
        char cand[PATH_MAX];
        int n = snprintf(cand, sizeof(cand), "%.*s%s%s", (int)len, dir, sep, tool);
        if (n <= 0 || (size_t)n >= sizeof(cand)) { return false; }
        struct stat st;
        if (access(cand, X_OK) == 0 && stat(cand, &st) == 0 && S_ISREG(st.st_mode)) {
            return strcmp(cand, want) == 0;
        }
        if (dir[len] == '\0') { return strcmp(want, "-") == 0; }
        dir += len + 1u;
    }
}

static bool check_lld_choice(const char *want) {
    const char *no_lld = getenv("RAIN_NO_LLD");
    if (no_lld != NULL && strcmp(no_lld, "1") == 0) { return strcmp(want, "off") == 0; }
#if defined(__linux__)
    return check_tool_path("ld.lld", want);
#else
    return strcmp(want, "-") == 0;
#endif
}

static bool parse_bld_stamp(const char *stamp_path, const char *prefix,
                            const char *entry_real, const BuildArgs *ba,
                            const char *cpu, const char *out_real,
                            const char *cc_env, char bin_out[PATH_MAX]) {
    FILE *fp = fopen(stamp_path, "rb");
    if (fp == NULL) { return false; }
    char line[FAST_MAX_LINE];
    uint32_t seen = 0u;
    const char *want_rel = ba->release ? "1" : "0";
    const char *want_forbid = ba->forbid_comments ? "1" : "0";
    const char *cc = strcmp(cc_env, "default") == 0 ? "clang" : cc_env;
#if defined(__APPLE__)
    if (strcmp(cc_env, "default") == 0 && access("/usr/bin/clang", X_OK) == 0) {
        cc = "/usr/bin/clang";
    }
#endif
    bool ok = true;
    while (ok && fgets(line, sizeof(line), fp) != NULL) {
        strip_eol(line);
        if (strcmp(line, "V1") == 0) { seen |= 1u; }
        else if (check_stamp_prefix_ok(line, "KIND", "bld")) { seen |= 2u; }
        else if (check_stamp_prefix_ok(line, "PREFIX", prefix)) { seen |= 4u; }
        else if (check_stamp_prefix_ok(line, "ENTRY", entry_real)) { seen |= 8u; }
        else if (check_stamp_prefix_ok(line, "REL", want_rel)) { seen |= 16u; }
        else if (check_stamp_prefix_ok(line, "CPU", cpu)) { seen |= 32u; }
        else if (check_stamp_prefix_ok(line, "FORBID", want_forbid)) { seen |= 64u; }
        else if (check_stamp_prefix_ok(line, "OUT", out_real)) { seen |= 128u; }
        else if (check_stamp_prefix_ok(line, "CC", cc_env)) { seen |= 256u; }
        else if (strncmp(line, "CC_PATH ", 8u) == 0) {
            ok = check_tool_path(cc, line + 8u);
            seen |= 1024u;
        } else if (strncmp(line, "LLD ", 4u) == 0) {
            ok = check_lld_choice(line + 4u);
            seen |= 2048u;
        } else if (strncmp(line, "LD_PATH ", 8u) == 0) {
            ok = check_tool_path("ld", line + 8u);
            seen |= 4096u;
        } else if (strncmp(line, "BIN ", 4u) == 0) {
            int n = snprintf(bin_out, PATH_MAX, "%s", line + 4u);
            ok = n > 0 && (size_t)n < PATH_MAX && access(bin_out, X_OK) == 0;
            seen |= 512u;
        } else if (strncmp(line, "WATCH ", 6u) == 0) {
            ok = check_watch_line(line + 6u);
        } else if (strncmp(line, "ABSENT ", 7u) == 0) {
            struct stat st;
            ok = stat(line + 7u, &st) != 0;
        } else {
            ok = false;
        }
    }
    (void)fclose(fp);
    return ok && seen == 8191u;
}

static bool try_fast_build_or_run(const char *prefix, int uargc, char **uargv) {
    BuildArgs ba;
    if (!parse_build_or_run_args(uargc, uargv, &ba)) { return false; }
    char entry_real[PATH_MAX];
    if (realpath(ba.file_arg, entry_real) == NULL) { return false; }
    char out_real[PATH_MAX];
    out_real[0] = '-';
    out_real[1] = '\0';
    if (ba.out_arg != NULL) {
        if (realpath(ba.out_arg, out_real) == NULL) { return false; }
    }
    char cache_dir[PATH_MAX];
    if (!resolve_cache_dir(cache_dir)) { return false; }
    const char *cpu = effective_cpu_env(ba.cpu);
    const char *cc_env = effective_cc_env();
    char key_buf[PATH_MAX * 2 + 256];
    int kn = snprintf(key_buf, sizeof(key_buf), "bld\n%s\n%d\n%s\n%d\n%s\n%s",
                      entry_real, ba.release ? 1 : 0, cpu,
                      ba.forbid_comments ? 1 : 0, out_real, cc_env);
    if (kn <= 0 || (size_t)kn >= sizeof(key_buf)) { return false; }
    char key_hex[33];
    fnv128_hex_str(key_buf, key_hex);
    char stamp_path[PATH_MAX];
    int sn = snprintf(stamp_path, sizeof(stamp_path), "%s/fast_stamps/bld-%s.stamp",
                      cache_dir, key_hex);
    if (sn <= 0 || (size_t)sn >= sizeof(stamp_path)) { return false; }
    char bin_path[PATH_MAX];
    if (!parse_bld_stamp(stamp_path, prefix, entry_real, &ba, cpu,
                         out_real, cc_env, bin_path)) {
        return false;
    }
    if (!ba.is_run) {
        (void)printf("BUILT %s\n", ba.out_arg != NULL ? ba.out_arg : bin_path);
        return true;
    }
    int extra = uargc - ba.prog_idx;
    if (extra < 0) { extra = 0; }
    char **args = (char **)malloc(((size_t)extra + 2u) * sizeof(char *));
    if (args == NULL) { return false; }
    args[0] = bin_path;
    for (int i = 0; i < extra; i++) { args[1 + i] = uargv[ba.prog_idx + i]; }
    args[1 + extra] = NULL;
    execv(bin_path, args);
    free(args);
    return false;
}

static int fallback_python(const char *script, int uargc, char **uargv) {
    const char *py = getenv("RAIN_PYTHON");
    if (py == NULL || py[0] == '\0') { py = "python3"; }
    char **args = (char **)malloc(((size_t)uargc + 4u) * sizeof(char *));
    if (args == NULL) { return 1; }
    args[0] = (char *)py;
    args[1] = "-B";
    args[2] = (char *)script;
    for (int i = 0; i < uargc; i++) { args[3 + i] = uargv[i]; }
    args[3 + uargc] = NULL;
    execvp(py, args);
    perror(py);
    free(args);
    return 127;
}

int main(int argc, char **argv) {
    if (argc < 3) { return 2; }
    const char *prefix = argv[1];
    const char *script = argv[2];
    int uargc = argc - 3;
    char **uargv = argv + 3;
    const char *no_fast = getenv("RAIN_NO_FAST_CLI");
    const char *stats = getenv("RAIN_CACHE_STATS");
    const char *rhome = getenv("RAIN_HOME");
    bool allow = (no_fast == NULL || strcmp(no_fast, "1") != 0) &&
                 (stats == NULL || strcmp(stats, "1") != 0) &&
                 (rhome == NULL || rhome[0] == '\0') &&
                 is_binary_fresh(argv[0], prefix);
    if (allow && uargc >= 1) {
        if (uargc == 1 && (strcmp(uargv[0], "version") == 0 ||
                           strcmp(uargv[0], "--version") == 0 ||
                           strcmp(uargv[0], "-V") == 0)) {
            (void)printf("%s\n", RAIN_FAST_VERSION_STR);
            return 0;
        }
        if (strcmp(uargv[0], "check") == 0 && try_fast_check(prefix, uargc, uargv)) {
            return 0;
        }
        if ((strcmp(uargv[0], "build") == 0 || strcmp(uargv[0], "run") == 0) &&
            try_fast_build_or_run(prefix, uargc, uargv)) {
            return 0;
        }
    }
    return fallback_python(script, uargc, uargv);
}
