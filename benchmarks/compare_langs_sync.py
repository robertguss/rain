from typing import Any, Dict

MUTEX_RAIN_EVENTED = """module BenchMutexEvented

fn mix(x: u64) -> u64 {
    let a = x +% 0x9e3779b97f4a7c15
    let b = (a ^ (a >> 30)) *% 0xbf58476d1ce4e5b9
    let c = (b ^ (b >> 27)) *% 0x94d049bb133111eb
    return c ^ (c >> 31)
}

value struct Counter {
    n: u64,
    acc: u64
}

fn run_mutex() -> Int with Clock, Net {
    let c0 = Counter { n: 0, acc: 0 }
    let t0 = clock_now_ns()
    var checksum: u64 = 0
    with cown ctr = c0 {
        scope {
            for t in 0 .. 64 {
                _ = t
                spawn [ctr] {
                    var i = 0
                    while i < 20000 {
                        when (inout ctr) {
                            ctr.n = ctr.n +% 1
                            ctr.acc = ctr.acc ^ mix(ctr.n)
                        }
                        i = i +% 1
                    }
                }
            }
        }
        checksum = when (read ctr) {
            yield mix(ctr.acc ^ ctr.n)
        }
    }
    let dt = clock_now_ns() -% t0
    print_float(Float64(dt) / 1000000.0)
    print_int(truncate(Int, checksum))
    return 0
}

fn main() -> Int {
    handle Clock with OsClock {
        handle Net with Evented {
            _ = run_mutex()
        }
    }
    return 0
}
"""

MUTEX_RAIN_PTHREAD = """module BenchMutexPthread

fn mix(x: u64) -> u64 {
    let a = x +% 0x9e3779b97f4a7c15
    let b = (a ^ (a >> 30)) *% 0xbf58476d1ce4e5b9
    let c = (b ^ (b >> 27)) *% 0x94d049bb133111eb
    return c ^ (c >> 31)
}

value struct Counter {
    n: u64,
    acc: u64
}

fn run_mutex() -> Int with Clock {
    let c0 = Counter { n: 0, acc: 0 }
    let t0 = clock_now_ns()
    var checksum: u64 = 0
    with cown ctr = c0 {
        scope {
            for t in 0 .. 64 {
                _ = t
                spawn [ctr] {
                    var i = 0
                    while i < 20000 {
                        when (inout ctr) {
                            ctr.n = ctr.n +% 1
                            ctr.acc = ctr.acc ^ mix(ctr.n)
                        }
                        i = i +% 1
                    }
                }
            }
        }
        checksum = when (read ctr) {
            yield mix(ctr.acc ^ ctr.n)
        }
    }
    let dt = clock_now_ns() -% t0
    print_float(Float64(dt) / 1000000.0)
    print_int(truncate(Int, checksum))
    return 0
}

fn main() -> Int {
    handle Clock with OsClock {
        _ = run_mutex()
    }
    return 0
}
"""

MUTEX_C = """#define _POSIX_C_SOURCE 200809L
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

static inline uint64_t mix(uint64_t x) {
    uint64_t a = x + 0x9e3779b97f4a7c15ull;
    uint64_t b = (a ^ (a >> 30)) * 0xbf58476d1ce4e5b9ull;
    uint64_t c = (b ^ (b >> 27)) * 0x94d049bb133111ebull;
    return c ^ (c >> 31);
}

typedef struct {
    pthread_mutex_t mu;
    uint64_t n;
    uint64_t acc;
} State;

static void *worker(void *arg) {
    State *st = (State *)arg;
    for (int i = 0; i < 20000; i++) {
        pthread_mutex_lock(&st->mu);
        st->n += 1ull;
        st->acc ^= mix(st->n);
        pthread_mutex_unlock(&st->mu);
    }
    return NULL;
}

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
}

int main(void) {
    State st;
    pthread_mutex_init(&st.mu, NULL);
    st.n = 0;
    st.acc = 0;
    pthread_t ths[64];
    double t0 = now_ms();
    for (int t = 0; t < 64; t++) {
        if (pthread_create(&ths[t], NULL, worker, &st) != 0) { return 1; }
    }
    for (int t = 0; t < 64; t++) {
        pthread_join(ths[t], NULL);
    }
    uint64_t checksum = mix(st.acc ^ st.n);
    double dt = now_ms() - t0;
    pthread_mutex_destroy(&st.mu);
    printf("%.2f\\n%lld\\n", dt, (long long)(int64_t)checksum);
    return 0;
}
"""

MUTEX_CPP = """#include <chrono>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

static inline uint64_t mix(uint64_t x) {
    uint64_t a = x + 0x9e3779b97f4a7c15ull;
    uint64_t b = (a ^ (a >> 30)) * 0xbf58476d1ce4e5b9ull;
    uint64_t c = (b ^ (b >> 27)) * 0x94d049bb133111ebull;
    return c ^ (c >> 31);
}

struct State {
    std::mutex mu;
    uint64_t n = 0;
    uint64_t acc = 0;
};

int main() {
    State st;
    std::vector<std::thread> ths;
    ths.reserve(64);
    auto t0 = std::chrono::steady_clock::now();
    for (int t = 0; t < 64; ++t) {
        ths.emplace_back([&st]() {
            for (int i = 0; i < 20000; ++i) {
                std::lock_guard<std::mutex> lk(st.mu);
                st.n += 1ull;
                st.acc ^= mix(st.n);
            }
        });
    }
    for (auto &th : ths) {
        th.join();
    }
    uint64_t checksum = mix(st.acc ^ st.n);
    double dt = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    std::printf("%.2f\\n%lld\\n", dt, static_cast<long long>(static_cast<int64_t>(checksum)));
    return 0;
}
"""

MUTEX_RS = """use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Instant;

#[inline]
fn mix(x: u64) -> u64 {
    let a = x.wrapping_add(0x9e3779b97f4a7c15);
    let b = (a ^ (a >> 30)).wrapping_mul(0xbf58476d1ce4e5b9);
    let c = (b ^ (b >> 27)).wrapping_mul(0x94d049bb133111eb);
    c ^ (c >> 31)
}

struct Counter {
    n: u64,
    acc: u64,
}

fn main() {
    let st = Arc::new(Mutex::new(Counter { n: 0, acc: 0 }));
    let t0 = Instant::now();
    let mut hs = Vec::with_capacity(64);
    for _ in 0..64 {
        let s = Arc::clone(&st);
        hs.push(thread::spawn(move || {
            for _ in 0..20_000 {
                let mut g = s.lock().unwrap();
                g.n = g.n.wrapping_add(1);
                g.acc ^= mix(g.n);
            }
        }));
    }
    for h in hs {
        let _ = h.join();
    }
    let g = st.lock().unwrap();
    let checksum = mix(g.acc ^ g.n) as i64;
    let dt = t0.elapsed().as_secs_f64() * 1000.0;
    println!("{:.2}\\n{}", dt, checksum);
}
"""

MUTEX_ZIG = """const std = @import("std");

inline fn mix(x: u64) u64 {
    const a = x +% 0x9e3779b97f4a7c15;
    const b = (a ^ (a >> 30)) *% 0xbf58476d1ce4e5b9;
    const c = (b ^ (b >> 27)) *% 0x94d049bb133111eb;
    return c ^ (c >> 31);
}

const State = struct {
    io: std.Io,
    mu: std.Io.Mutex = .init,
    n: u64 = 0,
    acc: u64 = 0,
};

fn worker(st: *State) void {
    var i: usize = 0;
    while (i < 20_000) : (i += 1) {
        st.mu.lockUncancelable(st.io);
        st.n +%= 1;
        st.acc ^= mix(st.n);
        st.mu.unlock(st.io);
    }
}

pub fn main(init: std.process.Init) !void {
    var st = State{ .io = init.io };
    var ths: [64]std.Thread = undefined;
    const t0 = std.Io.Clock.awake.now(init.io);
    for (&ths) |*slot| {
        slot.* = try std.Thread.spawn(.{}, worker, .{&st});
    }
    for (ths) |th| {
        th.join();
    }
    const checksum: i64 = @bitCast(mix(st.acc ^ st.n));
    const t1 = std.Io.Clock.awake.now(init.io);
    const dt_ms: f64 = @as(f64, @floatFromInt(t0.durationTo(t1).toNanoseconds())) / 1_000_000.0;
    var out_buf: [256]u8 = undefined;
    var w = std.Io.File.stdout().writer(init.io, &out_buf);
    try w.interface.print("{d:.2}\\n{d}\\n", .{ dt_ms, checksum });
    try w.interface.flush();
}
"""

MUTEX_GO = """package main

import (
    "fmt"
    "sync"
    "time"
)

func mix(x uint64) uint64 {
    a := x + 0x9e3779b97f4a7c15
    b := (a ^ (a >> 30)) * 0xbf58476d1ce4e5b9
    c := (b ^ (b >> 27)) * 0x94d049bb133111eb
    return c ^ (c >> 31)
}

func main() {
    var mu sync.Mutex
    var n uint64
    var acc uint64
    var wg sync.WaitGroup
    t0 := time.Now()
    for t := 0; t < 64; t++ {
        wg.Add(1)
        go func() {
            defer wg.Done()
            for i := 0; i < 20000; i++ {
                mu.Lock()
                n++
                acc ^= mix(n)
                mu.Unlock()
            }
        }()
    }
    wg.Wait()
    checksum := int64(mix(acc ^ n))
    dt := float64(time.Since(t0).Nanoseconds()) / 1e6
    fmt.Printf("%.2f\\n%d\\n", dt, checksum)
}
"""


def make_tcp_fanout_specs(io_src: Any) -> Dict[str, Dict[str, Any]]:
    rain_500 = (
        io_src.TCP_RAIN.replace("let clients = 100", "let clients = 500")
        .replace("let rounds = 500", "let rounds = 100")
        .replace("list_new(Int, 100)", "list_new(Int, 500)")
    )
    c_500 = (
        io_src.TCP_C_EPOLL.replace(
            "enum { CLIENTS = 100, ROUNDS = 500, MAX_EV = 128 };",
            "enum { CLIENTS = 500, ROUNDS = 100, MAX_EV = 256 };",
        ).replace("listen(lfd, 512)", "listen(lfd, 1024)")
    )
    cpp_500 = (
        io_src.TCP_CPP_EPOLL.replace("constexpr int CLIENTS = 100;", "constexpr int CLIENTS = 500;")
        .replace("constexpr int ROUNDS = 500;", "constexpr int ROUNDS = 100;")
        .replace("constexpr int MAX_EV = 128;", "constexpr int MAX_EV = 256;")
        .replace("listen(lfd, 512)", "listen(lfd, 1024)")
    )
    zig_500 = (
        io_src.TCP_ZIG_EPOLL.replace("const CLIENTS = 100;", "const CLIENTS = 500;")
        .replace("const ROUNDS = 500;", "const ROUNDS = 100;")
        .replace("const MAX_EV = 128;", "const MAX_EV = 256;")
        .replace("linux.listen(lfd, 512)", "linux.listen(lfd, 1024)")
    )
    go_500 = io_src.TCP_GO.replace("const clients = 100", "const clients = 500").replace(
        "const rounds = 500", "const rounds = 100"
    )
    tokio_500 = (
        io_src.TCP_RS_TOKIO.replace(
            "use tokio::net::{TcpListener, TcpStream};",
            "use tokio::net::{TcpSocket, TcpStream};",
        )
        .replace("const CLIENTS: usize = 100;", "const CLIENTS: usize = 500;")
        .replace("const ROUNDS: usize = 500;", "const ROUNDS: usize = 100;")
        .replace(
            'let ln = TcpListener::bind("127.0.0.1:0").await.unwrap();',
            'let sock = TcpSocket::new_v4().unwrap();\n'
            '    sock.bind("127.0.0.1:0".parse().unwrap()).unwrap();\n'
            '    let ln = sock.listen(1024).unwrap();',
        )
    )
    return {
        "rain": {"src": rain_500},
        "c17": {"src": c_500},
        "cpp20": {"src": cpp_500},
        "rust_tokio": {"src": tokio_500, "toml": io_src.TCP_RS_TOKIO_TOML},
        "zig": {"src": zig_500},
        "go": {"src": go_500},
    }
