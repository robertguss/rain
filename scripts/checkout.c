#define _POSIX_C_SOURCE 200809L
#include "rainc.h"
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint8_t source[16 * 1024 * 1024 + 1];
static uint8_t cached[128 * 1024];
static char manifest[65536];
static size_t used;

static bool transfer(int fd, const void *bytes, size_t len, bool save) {
    assert(fd >= 0);
    assert(bytes != NULL);
    const uint8_t *p = bytes;
    while (len > 0) {
        size_t n = len < sizeof(cached) ? len : sizeof(cached);
        if (save) {
            if (write(fd, p, n) != (ssize_t)n) return false;
        } else {
            if (read(fd, cached, n) != (ssize_t)n || memcmp(p, cached, n) != 0) return false;
        }
        p += n;
        len -= n;
    }
    return true;
}

static bool compare_file(int snapshot, const char *path, bool save) {
    assert(snapshot >= 0);
    assert(path != NULL);
    if (!transfer(snapshot, path, strlen(path) + 1, save)) return false;
    int fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) return false;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size >= 0 &&
              (uint64_t)st.st_size < sizeof(source);
    size_t n = ok ? (size_t)st.st_size : 0;
    ok = ok && transfer(snapshot, &n, sizeof(n), save) &&
         read(fd, source, n + 1) == (ssize_t)n &&
         transfer(snapshot, source, n, save);
    if (close(fd) != 0 || !ok) return false;
    if (save) {
        char hex[65];
        rain_sha256_hex(source, n, hex);
        size_t left = sizeof(manifest) - used;
        int written = snprintf(manifest + used, left, "%s  %s\n", hex, path);
        if (written < 0 || (size_t)written >= left) return false;
        used += (size_t)written;
    }
    return true;
}

int main(int argc, char **argv) {
    if (argc < 6 || strlen(argv[3]) != 64) return 1;
    bool save = strcmp(argv[1], "save") == 0;
    if (!save && strcmp(argv[1], "check") != 0) return 1;
    int fd = open(argv[2], save ? O_WRONLY | O_TRUNC : O_RDONLY | O_NONBLOCK);
    if (fd < 0) return 1;
    struct stat st;
    bool ok = fstat(fd, &st) == 0 && S_ISREG(st.st_mode) &&
              transfer(fd, argv[3], 64, save) && transfer(fd, "\n", 1, save) &&
              transfer(fd, argv[4], strlen(argv[4]) + 1, save);
    for (int i = 5; ok && i < argc; ++i) ok = compare_file(fd, argv[i], save);
    if (ok && save) {
        size_t left = sizeof(manifest) - used;
        int written = snprintf(manifest + used, left, "\n%s\n", argv[4]);
        if (written < 0 || (size_t)written >= left) return 1;
        char key[65];
        rain_sha256_hex((const uint8_t *)manifest, used + (size_t)written, key);
        ok = strcmp(key, argv[3]) == 0;
    } else if (ok) {
        uint8_t extra;
        ok = read(fd, &extra, 1) == 0;
    }
    return close(fd) == 0 && ok ? 0 : 1;
}
