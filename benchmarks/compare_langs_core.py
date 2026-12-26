MEASURE_C_SRC = """#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc < 2) { return 2; }
    int devnull = open("/dev/null", O_RDWR);
    if (devnull < 0) { return 3; }
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    pid_t pid = fork();
    if (pid < 0) { close(devnull); return 4; }
    if (pid == 0) {
        dup2(devnull, 1);
        dup2(devnull, 2);
        close(devnull);
        execv(argv[1], &argv[1]);
        _exit(127);
    }
    close(devnull);
    int status = 0;
    struct rusage ru;
    if (wait4(pid, &status, 0, &ru) < 0) { return 5; }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) { return 6; }
    double dt_ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 +
                   (double)(t1.tv_nsec - t0.tv_nsec) / 1000000.0;
#ifdef __APPLE__
    long rss_kib = ru.ru_maxrss / 1024L;
#else
    long rss_kib = ru.ru_maxrss;
#endif
    printf("%.3f %ld %ld\\n", dt_ms, rss_kib, ru.ru_minflt);
    return 0;
}
"""

ZIG_WARM_SRC = """const std = @import("std");
pub fn main(init: std.process.Init) !void {
    const t0 = std.Io.Clock.awake.now(init.io);
    var out_buf: [64]u8 = undefined;
    var w = std.Io.File.stdout().writer(init.io, &out_buf);
    try w.interface.print("{d}\\n", .{t0.toMilliseconds()});
    try w.interface.flush();
}
"""

WUFFS_RAIN = """module BenchWuffs

fn parse_iters() -> Int with Env {
    match args_get(1) {
        ok(arg) => {
            match bytes_slice(read arg, 0, bytes_len(read arg)) {
                ok(sl) => { return unwrap_or(slice_parse_int(sl), 0) }
                err(_) => { return 0 }
            }
        }
        err(_) => { return 0 }
    }
}

fn sum_bytes(n: Int) -> Result(Int, Int) with Clock {
    with var buf = try buf_new(4096) {
        var seed = 2463534242
        for k in 0 .. 4096 {
            _ = k
            seed = (seed *% 1103515245) +% 12345
            _ = try buf_push_byte(inout buf, (seed >> 16) & 255)
        }
        let data = try buf_slice(read buf, 0, 4096)
        let len = slice_len(data)
        let t0 = clock_now_ns()
        var acc = 1469598103934665603
        var i = 0
        while i < n {
            let idx = (acc ^ i) & 4095
            if idx >= 0 and idx < len {
                acc = (acc *% 131) +% data[idx] +% 1
            }
            i = i +% 1
        }
        print_float(Float64(clock_now_ns() -% t0) / 1000000.0)
        return ok(acc)
    } close buf_free(take buf)
}

fn main() -> Int {
    var iters = 0
    handle Env with OsEnv { iters = parse_iters() }
    var acc = 0
    handle Clock with OsClock { acc = unwrap_or(sum_bytes(iters), 0) }
    print_int(acc)
    return 0
}
"""

WUFFS_C = """#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

int main(int argc, char **argv) {
    int64_t n = argc > 1 ? strtoll(argv[1], NULL, 10) : 0;
    uint8_t *data = (uint8_t *)malloc(4096);
    if (!data) { return 1; }
    int64_t seed = 2463534242LL;
    for (int i = 0; i < 4096; i++) {
        seed = (int64_t)((uint64_t)seed * 1103515245ull + 12345ull);
        data[i] = (uint8_t)((seed >> 16) & 255LL);
    }
    double t0 = now_ms();
    uint64_t acc = 1469598103934665603ull;
    for (int64_t i = 0; i < n; i++) {
        uint64_t idx = (acc ^ (uint64_t)i) & 4095ull;
        acc = acc * 131ull + (uint64_t)data[idx] + 1ull;
    }
    double dt = now_ms() - t0;
    free(data);
    printf("%.2f\\n%lld\\n", dt, (long long)(int64_t)acc);
    return 0;
}
"""

WUFFS_CPP = """#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <span>
#include <vector>

int main(int argc, char **argv) {
    int64_t n = argc > 1 ? std::strtoll(argv[1], nullptr, 10) : 0;
    std::vector<uint8_t> storage(4096);
    int64_t seed = 2463534242LL;
    for (size_t i = 0; i < storage.size(); ++i) {
        seed = static_cast<int64_t>(static_cast<uint64_t>(seed) * 1103515245ull + 12345ull);
        storage[i] = static_cast<uint8_t>((seed >> 16) & 255LL);
    }
    std::span<const uint8_t> data(storage);
    auto t0 = std::chrono::steady_clock::now();
    uint64_t acc = 1469598103934665603ull;
    for (int64_t i = 0; i < n; ++i) {
        size_t idx = static_cast<size_t>((acc ^ static_cast<uint64_t>(i)) & 4095ull);
        acc = acc * 131ull + static_cast<uint64_t>(data[idx]) + 1ull;
    }
    double dt = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    std::printf("%.2f\\n%lld\\n", dt, static_cast<long long>(static_cast<int64_t>(acc)));
    return 0;
}
"""

WUFFS_RS = """use std::time::Instant;

fn main() {
    let n: i64 = std::env::args()
        .nth(1)
        .and_then(|s| s.parse().ok())
        .unwrap_or(0);
    let mut data = vec![0u8; 4096];
    let mut seed: i64 = 2463534242;
    for slot in &mut data {
        seed = seed.wrapping_mul(1103515245).wrapping_add(12345);
        *slot = ((seed >> 16) & 255) as u8;
    }
    let slice: &[u8] = &data;
    let t0 = Instant::now();
    let mut acc: i64 = 1469598103934665603;
    let mut i: i64 = 0;
    while i < n {
        let idx = ((acc ^ i) & 4095) as usize;
        acc = acc
            .wrapping_mul(131)
            .wrapping_add(slice[idx] as i64)
            .wrapping_add(1);
        i = i.wrapping_add(1);
    }
    let dt = t0.elapsed().as_secs_f64() * 1000.0;
    println!("{:.2}\\n{}", dt, acc);
}
"""

WUFFS_ZIG = """const std = @import("std");

pub fn main(init: std.process.Init) !void {
    var it = init.minimal.args.iterate();
    _ = it.skip();
    const n_str = it.next() orelse "0";
    const n: i64 = try std.fmt.parseInt(i64, n_str, 10);
    const data = try init.gpa.alloc(u8, 4096);
    defer init.gpa.free(data);
    var seed: i64 = 2463534242;
    for (data) |*slot| {
        seed = seed *% 1103515245 +% 12345;
        slot.* = @intCast((seed >> 16) & 255);
    }
    const t0 = std.Io.Clock.awake.now(init.io);
    var acc: i64 = 1469598103934665603;
    var i: i64 = 0;
    while (i < n) : (i +%= 1) {
        const idx: usize = @intCast((acc ^ i) & 4095);
        acc = acc *% 131 +% @as(i64, data[idx]) +% 1;
    }
    const t1 = std.Io.Clock.awake.now(init.io);
    const dt_ms: f64 = @as(f64, @floatFromInt(t0.durationTo(t1).toNanoseconds())) / 1_000_000.0;
    var out_buf: [256]u8 = undefined;
    var w = std.Io.File.stdout().writer(init.io, &out_buf);
    try w.interface.print("{d:.2}\\n{d}\\n", .{ dt_ms, acc });
    try w.interface.flush();
}
"""

WUFFS_GO = """package main

import (
    "fmt"
    "os"
    "strconv"
    "time"
)

func main() {
    var n int64
    if len(os.Args) > 1 {
        if v, err := strconv.ParseInt(os.Args[1], 10, 64); err == nil {
            n = v
        }
    }
    data := make([]byte, 4096)
    var seed int64 = 2463534242
    for i := 0; i < 4096; i++ {
        seed = seed*1103515245 + 12345
        data[i] = byte((seed >> 16) & 255)
    }
    t0 := time.Now()
    var acc int64 = 1469598103934665603
    for i := int64(0); i < n; i++ {
        idx := (acc ^ i) & 4095
        acc = acc*131 + int64(data[idx]) + 1
    }
    dt := float64(time.Since(t0).Nanoseconds()) / 1e6
    fmt.Printf("%.2f\\n%d\\n", dt, acc)
}
"""

SORT_RAIN = """module BenchSort

import std.Sort

fn run_sort(count: Int) -> Result(Int, Int) with Clock {
    with var numbers = try list_new(Int, count) {
        var seed = 123456789
        for i in 0 .. count {
            _ = i
            seed = (seed *% 6364136223846793005) +% 1442695040888963407
            _ = try list_push(inout numbers, seed)
        }
        let mask = 1431655765
        let t0 = clock_now_ns()
        Sort.sort_by(inout numbers, |a, b| {
            let left = a ^ mask
            let right = b ^ mask
            if left < right {
                return -1
            }
            if left > right {
                return 1
            }
            return 0
        })
        print_float(Float64(clock_now_ns() -% t0) / 1000000.0)
        var checksum = 0
        for n in read numbers {
            checksum = (checksum *% 1099511628211) ^ n
        }
        return ok(checksum)
    } close list_free(take numbers)
}

fn main() -> Int {
    var count = 2000000
    handle Env with OsEnv {
        if args_count() == 2 {
            match args_get(1) {
                ok(arg) => {
                    match bytes_slice(read arg, 0, bytes_len(read arg)) {
                        ok(sl) => { count = unwrap_or(slice_parse_int(sl), 2000000) }
                        err(_) => {}
                    }
                }
                err(_) => {}
            }
        }
    }
    handle Clock with OsClock {
        match run_sort(count) {
            ok(chk) => {
                print_int(chk)
                return 0
            }
            err(code) => { return code }
        }
    }
}
"""

SORT_C = """#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static const int64_t MASK = 1431655765LL;

static int cmp_xor(const void *pa, const void *pb) {
    int64_t a = (*(const int64_t *)pa) ^ MASK;
    int64_t b = (*(const int64_t *)pb) ^ MASK;
    return (a > b) - (a < b);
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

int main(int argc, char **argv) {
    int64_t count = argc > 1 ? strtoll(argv[1], NULL, 10) : 500000;
    int64_t *nums = (int64_t *)malloc((size_t)count * sizeof(int64_t));
    if (!nums) { return 1; }
    int64_t seed = 123456789LL;
    for (int64_t i = 0; i < count; i++) {
        seed = (int64_t)((uint64_t)seed * 6364136223846793005ull + 1442695040888963407ull);
        nums[i] = seed;
    }
    double t0 = now_ms();
    qsort(nums, (size_t)count, sizeof(int64_t), cmp_xor);
    double dt = now_ms() - t0;
    uint64_t checksum = 0;
    for (int64_t i = 0; i < count; i++) {
        checksum = (checksum * 1099511628211ull) ^ (uint64_t)nums[i];
    }
    free(nums);
    printf("%.2f\\n%lld\\n", dt, (long long)(int64_t)checksum);
    return 0;
}
"""

SORT_CPP = """#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

int main(int argc, char **argv) {
    size_t count = argc > 1 ? static_cast<size_t>(std::strtoll(argv[1], nullptr, 10)) : 500000;
    std::vector<int64_t> nums(count);
    int64_t seed = 123456789LL;
    for (size_t i = 0; i < count; ++i) {
        seed = static_cast<int64_t>(
            static_cast<uint64_t>(seed) * 6364136223846793005ull + 1442695040888963407ull);
        nums[i] = seed;
    }
    constexpr int64_t MASK = 1431655765LL;
    auto t0 = std::chrono::steady_clock::now();
    std::sort(nums.begin(), nums.end(), [](int64_t a, int64_t b) {
        return (a ^ MASK) < (b ^ MASK);
    });
    double dt = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    uint64_t checksum = 0;
    for (int64_t v : nums) {
        checksum = (checksum * 1099511628211ull) ^ static_cast<uint64_t>(v);
    }
    std::printf("%.2f\\n%lld\\n", dt, static_cast<long long>(static_cast<int64_t>(checksum)));
    return 0;
}
"""

SORT_RS = """use std::time::Instant;

fn main() {
    let count: usize = std::env::args()
        .nth(1)
        .and_then(|s| s.parse().ok())
        .unwrap_or(500_000);
    let mut nums = Vec::with_capacity(count);
    let mut seed: i64 = 123456789;
    for _ in 0..count {
        seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        nums.push(seed);
    }
    let mask: i64 = 1431655765;
    let t0 = Instant::now();
    nums.sort_unstable_by(|a, b| (a ^ mask).cmp(&(b ^ mask)));
    let dt = t0.elapsed().as_secs_f64() * 1000.0;
    let mut checksum: i64 = 0;
    for &n in &nums {
        checksum = checksum.wrapping_mul(1099511628211) ^ n;
    }
    println!("{:.2}\\n{}", dt, checksum);
}
"""

SORT_ZIG = """const std = @import("std");

fn lessThan(mask: i64, a: i64, b: i64) bool {
    return (a ^ mask) < (b ^ mask);
}

pub fn main(init: std.process.Init) !void {
    var it = init.minimal.args.iterate();
    _ = it.skip();
    const c_str = it.next() orelse "500000";
    const count: usize = try std.fmt.parseInt(usize, c_str, 10);
    const nums = try init.gpa.alloc(i64, count);
    defer init.gpa.free(nums);
    var seed: i64 = 123456789;
    for (nums) |*slot| {
        seed = seed *% 6364136223846793005 +% 1442695040888963407;
        slot.* = seed;
    }
    const mask: i64 = 1431655765;
    const t0 = std.Io.Clock.awake.now(init.io);
    std.sort.pdq(i64, nums, mask, lessThan);
    const t1 = std.Io.Clock.awake.now(init.io);
    const dt_ms: f64 = @as(f64, @floatFromInt(t0.durationTo(t1).toNanoseconds())) / 1_000_000.0;
    var checksum: i64 = 0;
    for (nums) |n| {
        checksum = (checksum *% 1099511628211) ^ n;
    }
    var out_buf: [256]u8 = undefined;
    var w = std.Io.File.stdout().writer(init.io, &out_buf);
    try w.interface.print("{d:.2}\\n{d}\\n", .{ dt_ms, checksum });
    try w.interface.flush();
}
"""

SORT_GO = """package main

import (
    "cmp"
    "fmt"
    "os"
    "slices"
    "strconv"
    "time"
)

func main() {
    count := 500000
    if len(os.Args) > 1 {
        if v, err := strconv.Atoi(os.Args[1]); err == nil {
            count = v
        }
    }
    nums := make([]int64, count)
    var seed int64 = 123456789
    for i := 0; i < count; i++ {
        seed = seed*6364136223846793005 + 1442695040888963407
        nums[i] = seed
    }
    const mask int64 = 1431655765
    t0 := time.Now()
    slices.SortFunc(nums, func(a, b int64) int {
        return cmp.Compare(a^mask, b^mask)
    })
    dt := float64(time.Since(t0).Nanoseconds()) / 1e6
    var checksum int64
    for _, n := range nums {
        checksum = (checksum * 1099511628211) ^ n
    }
    fmt.Printf("%.2f\\n%d\\n", dt, checksum)
}
"""

HASHMAP_RAIN = """module BenchHashmap

fn benchmark(count: Int) -> Result(Int, Int) with Clock {
    var m = try map_new(Bytes, Bytes, count)
    defer map_free(take m)
    var checksum = 0
    let start = clock_now_ns()
    for i in 0 .. count {
        var key = "key-"
        try bytes_append_int(inout key, i)
        _ = try map_put(inout m, read key, read key)
    }
    for pass in 0 .. 2 {
        _ = pass
        for i in 0 .. count {
            var key = "key-"
            try bytes_append_int(inout key, i)
            let query = try bytes_slice(read key, 0, bytes_len(read key))
            let found = try map_get_view(read m, query)
            if not slice_eq(found, query) {
                return err(3)
            }
            checksum +%= slice_len(found)
        }
    }
    print_float(Float64(clock_now_ns() -% start) / 1000000.0)
    return ok(checksum)
}

fn main() -> Int {
    handle Clock with OsClock {
        let sum = unwrap_or(benchmark(200000), -1)
        print_int(sum)
        if sum != 3777780 {
            return 1
        }
    }
    return 0
}
"""

HASHMAP_C = """#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    char key[24];
    char val[24];
    uint8_t klen;
    uint8_t vlen;
    uint8_t used;
    uint64_t hash;
} Slot;

static uint64_t fnv1a(const char *s, size_t n) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < n; i++) {
        h ^= (uint8_t)s[i];
        h *= 1099511628211ull;
    }
    return h;
}

static size_t fmt_key(char dst[24], int i) {
    dst[0] = 'k'; dst[1] = 'e'; dst[2] = 'y'; dst[3] = '-';
    char tmp[16];
    int n = 0;
    int v = i;
    if (v == 0) { tmp[n++] = '0'; }
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    for (int j = 0; j < n; j++) { dst[4 + j] = tmp[n - 1 - j]; }
    return (size_t)(4 + n);
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

int main(void) {
    const size_t cap = 524288;
    const size_t mask = cap - 1;
    Slot *tab = (Slot *)calloc(cap, sizeof(Slot));
    if (!tab) { return 1; }
    double t0 = now_ms();
    char buf[24];
    for (int i = 0; i < 200000; i++) {
        size_t len = fmt_key(buf, i);
        uint64_t h = fnv1a(buf, len);
        size_t idx = (size_t)h & mask;
        while (tab[idx].used) {
            if (tab[idx].hash == h && tab[idx].klen == len &&
                memcmp(tab[idx].key, buf, len) == 0) { break; }
            idx = (idx + 1) & mask;
        }
        tab[idx].used = 1;
        tab[idx].hash = h;
        tab[idx].klen = (uint8_t)len;
        tab[idx].vlen = (uint8_t)len;
        memcpy(tab[idx].key, buf, len);
        memcpy(tab[idx].val, buf, len);
    }
    int64_t checksum = 0;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < 200000; i++) {
            size_t len = fmt_key(buf, i);
            uint64_t h = fnv1a(buf, len);
            size_t idx = (size_t)h & mask;
            while (tab[idx].used) {
                if (tab[idx].hash == h && tab[idx].klen == len &&
                    memcmp(tab[idx].key, buf, len) == 0) {
                    if (tab[idx].vlen != len || memcmp(tab[idx].val, buf, len) != 0) {
                        free(tab);
                        return 3;
                    }
                    checksum += (int64_t)tab[idx].vlen;
                    break;
                }
                idx = (idx + 1) & mask;
            }
        }
    }
    double dt = now_ms() - t0;
    free(tab);
    printf("%.2f\\n%lld\\n", dt, (long long)checksum);
    return checksum == 3777780 ? 0 : 1;
}
"""

HASHMAP_CPP = """#include <charconv>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>

static void fmt_key(std::string &out, int i) {
    char tmp[24];
    tmp[0] = 'k'; tmp[1] = 'e'; tmp[2] = 'y'; tmp[3] = '-';
    auto res = std::to_chars(tmp + 4, tmp + sizeof(tmp), i);
    out.assign(tmp, static_cast<size_t>(res.ptr - tmp));
}

int main() {
    std::unordered_map<std::string, std::string> m;
    m.reserve(200000);
    std::string q;
    q.reserve(24);
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 200000; ++i) {
        fmt_key(q, i);
        m.emplace(q, q);
    }
    int64_t checksum = 0;
    for (int pass = 0; pass < 2; ++pass) {
        for (int i = 0; i < 200000; ++i) {
            fmt_key(q, i);
            auto it = m.find(q);
            if (it == m.end() || it->second != q) {
                return 3;
            }
            checksum += static_cast<int64_t>(it->second.size());
        }
    }
    double dt = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    std::printf("%.2f\\n%lld\\n", dt, static_cast<long long>(checksum));
    return checksum == 3777780 ? 0 : 1;
}
"""

HASHMAP_RS = """use std::collections::HashMap;
use std::fmt::Write;
use std::time::Instant;

fn main() {
    let mut m: HashMap<String, String> = HashMap::with_capacity(200_000);
    let mut checksum: i64 = 0;
    let mut q = String::with_capacity(24);
    let t0 = Instant::now();
    for i in 0..200_000i64 {
        q.clear();
        let _ = write!(&mut q, "key-{}", i);
        m.insert(q.clone(), q.clone());
    }
    for _ in 0..2 {
        for i in 0..200_000i64 {
            q.clear();
            let _ = write!(&mut q, "key-{}", i);
            match m.get(q.as_str()) {
                Some(v) if v == &q => checksum = checksum.wrapping_add(v.len() as i64),
                _ => std::process::exit(3),
            }
        }
    }
    let dt = t0.elapsed().as_secs_f64() * 1000.0;
    println!("{:.2}\\n{}", dt, checksum);
    if checksum != 3777780 {
        std::process::exit(1);
    }
}
"""

HASHMAP_ZIG = """const std = @import("std");

pub fn main(init: std.process.Init) !void {
    const arena = init.arena.allocator();
    var m = std.StringHashMap([]const u8).init(init.gpa);
    defer m.deinit();
    try m.ensureTotalCapacity(200_000);
    var qbuf: [24]u8 = undefined;
    const t0 = std.Io.Clock.awake.now(init.io);
    var i: usize = 0;
    while (i < 200_000) : (i += 1) {
        const s = try std.fmt.bufPrint(&qbuf, "key-{d}", .{i});
        const owned = try arena.dupe(u8, s);
        try m.put(owned, owned);
    }
    var checksum: i64 = 0;
    var pass: usize = 0;
    while (pass < 2) : (pass += 1) {
        i = 0;
        while (i < 200_000) : (i += 1) {
            const s = try std.fmt.bufPrint(&qbuf, "key-{d}", .{i});
            const v = m.get(s) orelse return error.MissingKey;
            if (!std.mem.eql(u8, v, s)) return error.BadValue;
            checksum += @intCast(v.len);
        }
    }
    const t1 = std.Io.Clock.awake.now(init.io);
    const dt_ms: f64 = @as(f64, @floatFromInt(t0.durationTo(t1).toNanoseconds())) / 1_000_000.0;
    var out_buf: [256]u8 = undefined;
    var w = std.Io.File.stdout().writer(init.io, &out_buf);
    try w.interface.print("{d:.2}\\n{d}\\n", .{ dt_ms, checksum });
    try w.interface.flush();
    if (checksum != 3777780) return error.BadChecksum;
}
"""

HASHMAP_GO = """package main

import (
    "fmt"
    "os"
    "strconv"
    "time"
)

func main() {
    m := make(map[string]string, 200000)
    var checksum int64
    buf := make([]byte, 0, 24)
    t0 := time.Now()
    for i := int64(0); i < 200000; i++ {
        buf = append(buf[:0], "key-"...)
        buf = strconv.AppendInt(buf, i, 10)
        k := string(buf)
        m[k] = k
    }
    for pass := 0; pass < 2; pass++ {
        for i := int64(0); i < 200000; i++ {
            buf = append(buf[:0], "key-"...)
            buf = strconv.AppendInt(buf, i, 10)
            v, ok := m[string(buf)]
            if !ok || v != string(buf) {
                os.Exit(3)
            }
            checksum += int64(len(v))
        }
    }
    dt := float64(time.Since(t0).Nanoseconds()) / 1e6
    fmt.Printf("%.2f\\n%d\\n", dt, checksum)
    if checksum != 3777780 {
        os.Exit(1)
    }
}
"""
