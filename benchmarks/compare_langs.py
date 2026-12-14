import argparse
import json
import os
import pathlib
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from typing import Any, Dict, List, Optional, Tuple

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"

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
        let t0 = clock_now_ms()
        var acc = 1469598103934665603
        var i = 0
        while i < n {
            let idx = (acc ^ i) & 4095
            if idx >= 0 and idx < len {
                acc = (acc *% 131) +% data[idx] +% 1
            }
            i = i +% 1
        }
        print_int(clock_now_ms() -% t0)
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

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

int main(int argc, char **argv) {
    int64_t n = argc > 1 ? strtoll(argv[1], NULL, 10) : 0;
    uint8_t data[4096];
    int64_t seed = 2463534242LL;
    for (int i = 0; i < 4096; i++) {
        seed = (int64_t)((uint64_t)seed * 1103515245ull + 12345ull);
        data[i] = (uint8_t)((seed >> 16) & 255LL);
    }
    int64_t t0 = now_ms();
    uint64_t acc = 1469598103934665603ull;
    for (int64_t i = 0; i < n; i++) {
        uint64_t idx = (acc ^ (uint64_t)i) & 4095ull;
        acc = acc * 131ull + (uint64_t)data[idx] + 1ull;
    }
    int64_t dt = now_ms() - t0;
    printf("%lld\\n%lld\\n", (long long)dt, (long long)(int64_t)acc);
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
    let t0 = Instant::now();
    let mut acc: i64 = 1469598103934665603;
    let mut i: i64 = 0;
    while i < n {
        let idx = ((acc ^ i) & 4095) as usize;
        acc = acc.wrapping_mul(131).wrapping_add(data[idx] as i64).wrapping_add(1);
        i = i.wrapping_add(1);
    }
    let dt = t0.elapsed().as_millis();
    println!("{}\\n{}", dt, acc);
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
        n, _ = strconv.ParseInt(os.Args[1], 10, 64)
    }
    data := make([]byte, 4096)
    var seed int64 = 2463534242
    for k := 0; k < 4096; k++ {
        seed = seed*1103515245 + 12345
        data[k] = byte((seed >> 16) & 255)
    }
    t0 := time.Now()
    var acc int64 = 1469598103934665603
    for i := int64(0); i < n; i++ {
        idx := (acc ^ i) & 4095
        acc = acc*131 + int64(data[idx]) + 1
    }
    dt := time.Since(t0).Milliseconds()
    fmt.Printf("%d\\n%d\\n", dt, acc)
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

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

int main(int argc, char **argv) {
    int64_t count = argc > 1 ? strtoll(argv[1], NULL, 10) : 200000;
    int64_t *nums = (int64_t *)malloc((size_t)count * sizeof(int64_t));
    if (!nums) { return 1; }
    int64_t seed = 123456789LL;
    for (int64_t i = 0; i < count; i++) {
        seed = (int64_t)((uint64_t)seed * 6364136223846793005ull + 1442695040888963407ull);
        nums[i] = seed;
    }
    int64_t t0 = now_ms();
    qsort(nums, (size_t)count, sizeof(int64_t), cmp_xor);
    int64_t dt = now_ms() - t0;
    uint64_t checksum = 0;
    for (int64_t i = 0; i < count; i++) {
        checksum = (checksum * 1099511628211ull) ^ (uint64_t)nums[i];
    }
    free(nums);
    printf("%lld\\n%lld\\n", (long long)dt, (long long)(int64_t)checksum);
    return 0;
}
"""

SORT_RS = """use std::time::Instant;

fn main() {
    let count: usize = std::env::args()
        .nth(1)
        .and_then(|s| s.parse().ok())
        .unwrap_or(200000);
    let mut nums = Vec::with_capacity(count);
    let mut seed: i64 = 123456789;
    for _ in 0..count {
        seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        nums.push(seed);
    }
    let mask: i64 = 1431655765;
    let t0 = Instant::now();
    nums.sort_unstable_by(|a, b| (a ^ mask).cmp(&(b ^ mask)));
    let dt = t0.elapsed().as_millis();
    let mut checksum: i64 = 0;
    for &n in &nums {
        checksum = checksum.wrapping_mul(1099511628211) ^ n;
    }
    println!("{}\\n{}", dt, checksum);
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
    count := 200000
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
    dt := time.Since(t0).Milliseconds()
    var checksum int64
    for _, n := range nums {
        checksum = (checksum * 1099511628211) ^ n
    }
    fmt.Printf("%d\\n%d\\n", dt, checksum)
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

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

int main(void) {
    const size_t cap = 262144;
    const size_t mask = cap - 1;
    Slot *tab = (Slot *)calloc(cap, sizeof(Slot));
    if (!tab) { return 1; }
    int64_t t0 = now_ms();
    char buf[24];
    for (int i = 0; i < 100000; i++) {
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
        for (int i = 0; i < 100000; i++) {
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
    int64_t dt = now_ms() - t0;
    free(tab);
    printf("%lld\\n%lld\\n", (long long)dt, (long long)checksum);
    return checksum == 1777780 ? 0 : 1;
}
"""

HASHMAP_RS = """use std::collections::HashMap;
use std::fmt::Write;
use std::time::Instant;

fn main() {
    let mut m: HashMap<String, String> = HashMap::with_capacity(100_000);
    let mut checksum: i64 = 0;
    let mut q = String::with_capacity(24);
    let t0 = Instant::now();
    for i in 0..100_000i64 {
        q.clear();
        let _ = write!(&mut q, "key-{}", i);
        m.insert(q.clone(), q.clone());
    }
    for _ in 0..2 {
        for i in 0..100_000i64 {
            q.clear();
            let _ = write!(&mut q, "key-{}", i);
            match m.get(q.as_str()) {
                Some(v) if v == &q => checksum = checksum.wrapping_add(v.len() as i64),
                _ => std::process::exit(3),
            }
        }
    }
    let dt = t0.elapsed().as_millis();
    println!("{}\\n{}", dt, checksum);
    if checksum != 1777780 {
        std::process::exit(1);
    }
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
    m := make(map[string]string, 100000)
    var checksum int64
    buf := make([]byte, 0, 24)
    t0 := time.Now()
    for i := int64(0); i < 100000; i++ {
        buf = append(buf[:0], "key-"...)
        buf = strconv.AppendInt(buf, i, 10)
        k := string(buf)
        m[k] = k
    }
    for pass := 0; pass < 2; pass++ {
        for i := int64(0); i < 100000; i++ {
            buf = append(buf[:0], "key-"...)
            buf = strconv.AppendInt(buf, i, 10)
            v, ok := m[string(buf)]
            if !ok || v != string(buf) {
                os.Exit(3)
            }
            checksum += int64(len(v))
        }
    }
    dt := time.Since(t0).Milliseconds()
    fmt.Printf("%d\\n%d\\n", dt, checksum)
    if checksum != 1777780 {
        os.Exit(1)
    }
}
"""

JSON_RAIN = """module BenchJson

import std.Json

fn jcode(e: JsonError) -> Int {
    return 1
}

fn build_payload(out: inout ByteBuf) -> Result(Unit, Int) {
    try buf_push_byte(inout out, 91)
    for i in 0 .. 1000 {
        if i > 0 {
            try buf_push_byte(inout out, 44)
        }
        try buf_append_slice(inout out, str_slice("{\\"id\\":"))
        try buf_append_int(inout out, 9007199254740000 +% i)
        try buf_append_slice(inout out, str_slice(",\\"name\\":\\"node-"))
        try buf_append_int(inout out, i)
        try buf_append_slice(inout out, str_slice("\\",\\"ok\\":true,\\"score\\":"))
        try buf_append_int(inout out, (i *% 17) & 1023)
        try buf_push_byte(inout out, 125)
    }
    return buf_push_byte(inout out, 93)
}

fn run_bench() -> Result(Int, Int) with Clock {
    with var raw = try buf_new(65536) {
        try build_payload(inout raw)
        let sl = try buf_slice(read raw, 0, buf_len(read raw))
        let t0 = clock_now_ms()
        var checksum = 0
        with var out = try buf_new(65536) {
            for r in 0 .. 20 {
                _ = r
                with var doc = try map_err(Json.parse(sl), jcode) {
                    let root = Json.root_idx(read doc)
                    let n = try map_err(Json.arr_len(read doc, root), jcode)
                    for i in 0 .. n {
                        let oi = try map_err(Json.arr_get(read doc, root, i), jcode)
                        let idi = try map_err(Json.obj_get(read doc, oi, "id"), jcode)
                        let sci = try map_err(Json.obj_get(read doc, oi, "score"), jcode)
                        let idn = try map_err(Json.get_node(read doc, idi), jcode)
                        let idv = try map_err(Json.as_int(idn), jcode)
                        let scn = try map_err(Json.get_node(read doc, sci), jcode)
                        let scv = try map_err(Json.as_int(scn), jcode)
                        checksum +%= (idv & 65535) +% scv
                    }
                    buf_clear(inout out)
                    try map_err(Json.encode(read doc, inout out), jcode)
                    checksum +%= buf_len(read out)
                } close Json.free_doc(take doc)
            }
        } close buf_free(take out)
        print_int(clock_now_ms() -% t0)
        return ok(checksum)
    } close buf_free(take raw)
}

fn main() -> Int {
    var sum = 0
    handle Clock with OsClock {
        sum = unwrap_or(run_bench(), -1)
    }
    print_int(sum)
    return 0
}
"""

JSON_GO = """package main

import (
    "bytes"
    "encoding/json"
    "fmt"
    "os"
    "strconv"
    "time"
)

type Item struct {
    ID    int64  `json:"id"`
    Name  string `json:"name"`
    OK    bool   `json:"ok"`
    Score int64  `json:"score"`
}

func buildPayload() []byte {
    var b bytes.Buffer
    b.Grow(65536)
    b.WriteByte('[')
    for i := int64(0); i < 1000; i++ {
        if i > 0 {
            b.WriteByte(',')
        }
        b.WriteString(`{"id":`)
        b.WriteString(strconv.FormatInt(9007199254740000+i, 10))
        b.WriteString(`,"name":"node-`)
        b.WriteString(strconv.FormatInt(i, 10))
        b.WriteString(`","ok":true,"score":`)
        b.WriteString(strconv.FormatInt((i*17)&1023, 10))
        b.WriteByte('}')
    }
    b.WriteByte(']')
    return b.Bytes()
}

func main() {
    raw := buildPayload()
    t0 := time.Now()
    var checksum int64
    for r := 0; r < 20; r++ {
        var items []Item
        if err := json.Unmarshal(raw, &items); err != nil {
            os.Exit(1)
        }
        for _, it := range items {
            checksum += (it.ID & 65535) + it.Score
        }
        enc, err := json.Marshal(items)
        if err != nil {
            os.Exit(2)
        }
        checksum += int64(len(enc))
    }
    dt := time.Since(t0).Milliseconds()
    fmt.Printf("%d\\n%d\\n", dt, checksum)
}
"""

TCP_RAIN = """module BenchTcp

fn recv_exact(s: read TcpStream, buf: inout ByteBuf, want: Int) -> Result(Int, Int) with Net {
    buf_clear(inout buf)
    while buf_len(read buf) < want {
        let rem = want -% buf_len(read buf)
        let got = try tcp_recv_buf(read s, inout buf, rem)
        if got == 0 {
            return err(1)
        }
    }
    return ok(buf_len(read buf))
}

fn serve_client(s: take TcpStream, rounds: Int) -> Unit with Net {
    with conn = s {
        match buf_new(64) {
            ok(b0) => {
                with var buf = b0 {
                    var i = 0
                    while i < rounds {
                        match recv_exact(read conn, inout buf, 16) {
                            ok(_) => {
                                _ = tcp_send_buf(read conn, read buf)
                            }
                            err(_) => {
                                break
                            }
                        }
                        i = i +% 1
                    }
                } close buf_free(take buf)
            }
            err(_) => {}
        }
    } close tcp_close_stream(take conn)
}

fn run_tcp() -> Result(Int, Int) with Net, Clock {
    let clients = 100
    let rounds = 50
    let lst = try tcp_listen(0)
    let port = tcp_local_port(read lst)
    let t0 = clock_now_ms()
    with cown total = 0 {
        scope {
            spawn [take lst, clients, rounds] {
                with l = lst {
                    scope {
                        var a = 0
                        while a < clients {
                            match tcp_accept(read l) {
                                ok(c) => {
                                    spawn [take c, rounds] {
                                        serve_client(take c, rounds)
                                    }
                                }
                                err(_) => {}
                            }
                            a = a +% 1
                        }
                    }
                } close tcp_close_listener(take l)
            }
            var k = 0
            while k < clients {
                spawn [port, rounds, total] {
                    match tcp_connect_local(port) {
                        ok(c0) => {
                            with c = c0 {
                                match buf_new(64) {
                                    ok(rx0) => {
                                        with var rx = rx0 {
                                            var got_bytes = 0
                                            let msg: Bytes = "0123456789abcdef"
                                            var r = 0
                                            while r < rounds {
                                                _ = tcp_send(read c, read msg)
                                                let rxr = recv_exact(read c, inout rx, 16)
                                                got_bytes +%= unwrap_or(rxr, 0)
                                                r = r +% 1
                                            }
                                            let gb = got_bytes
                                            when (inout total) {
                                                total = total +% gb
                                            }
                                        } close buf_free(take rx)
                                    }
                                    err(_) => {}
                                }
                            } close tcp_close_stream(take c)
                        }
                        err(_) => {}
                    }
                }
                k = k +% 1
            }
        }
        let dt = clock_now_ms() -% t0
        print_int(dt)
        let out = when (read total) {
            yield total
        }
        return ok(out)
    }
}

fn main() -> Int {
    var sum = 0
    handle Clock with OsClock {
        handle Net with Evented {
            sum = unwrap_or(run_tcp(), -1)
        }
    }
    print_int(sum)
    return 0
}
"""

TCP_GO = """package main

import (
    "fmt"
    "io"
    "net"
    "os"
    "sync"
    "sync/atomic"
    "time"
)

func main() {
    const clients = 100
    const rounds = 50
    ln, err := net.Listen("tcp", "127.0.0.1:0")
    if err != nil {
        os.Exit(1)
    }
    addr := ln.Addr().String()
    t0 := time.Now()
    var total int64
    var srvWg sync.WaitGroup
    srvWg.Add(1)
    go func() {
        defer srvWg.Done()
        var cwg sync.WaitGroup
        for i := 0; i < clients; i++ {
            c, err := ln.Accept()
            if err != nil {
                continue
            }
            cwg.Add(1)
            go func(conn net.Conn) {
                defer cwg.Done()
                defer conn.Close()
                var buf [16]byte
                for r := 0; r < rounds; r++ {
                    if _, err := io.ReadFull(conn, buf[:]); err != nil {
                        return
                    }
                    if _, err := conn.Write(buf[:]); err != nil {
                        return
                    }
                }
            }(c)
        }
        cwg.Wait()
        ln.Close()
    }()
    var cliWg sync.WaitGroup
    msg := []byte("0123456789abcdef")
    for k := 0; k < clients; k++ {
        cliWg.Add(1)
        go func() {
            defer cliWg.Done()
            c, err := net.Dial("tcp", addr)
            if err != nil {
                return
            }
            defer c.Close()
            var rx [16]byte
            var got int64
            for r := 0; r < rounds; r++ {
                if _, err := c.Write(msg); err != nil {
                    break
                }
                if _, err := io.ReadFull(c, rx[:]); err != nil {
                    break
                }
                got += 16
            }
            atomic.AddInt64(&total, got)
        }()
    }
    cliWg.Wait()
    srvWg.Wait()
    dt := time.Since(t0).Milliseconds()
    fmt.Printf("%d\\n%d\\n", dt, total)
}
"""

TCP_RS = """use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::sync::atomic::{AtomicI64, Ordering};
use std::sync::Arc;
use std::thread;
use std::time::Instant;

fn main() {
    const CLIENTS: usize = 100;
    const ROUNDS: usize = 50;
    let ln = TcpListener::bind("127.0.0.1:0").unwrap();
    let addr = ln.local_addr().unwrap();
    let t0 = Instant::now();
    let srv = thread::spawn(move || {
        let mut hs = Vec::with_capacity(CLIENTS);
        for _ in 0..CLIENTS {
            let (mut s, _) = ln.accept().unwrap();
            hs.push(thread::spawn(move || {
                let mut buf = [0u8; 16];
                for _ in 0..ROUNDS {
                    if s.read_exact(&mut buf).is_err() {
                        break;
                    }
                    if s.write_all(&buf).is_err() {
                        break;
                    }
                }
            }));
        }
        for h in hs {
            let _ = h.join();
        }
    });
    let total = Arc::new(AtomicI64::new(0));
    let mut cs = Vec::with_capacity(CLIENTS);
    for _ in 0..CLIENTS {
        let tot = Arc::clone(&total);
        cs.push(thread::spawn(move || {
            let mut s = TcpStream::connect(addr).unwrap();
            let msg = b"0123456789abcdef";
            let mut rx = [0u8; 16];
            let mut got: i64 = 0;
            for _ in 0..ROUNDS {
                if s.write_all(msg).is_err() || s.read_exact(&mut rx).is_err() {
                    break;
                }
                got += 16;
            }
            tot.fetch_add(got, Ordering::Relaxed);
        }));
    }
    for h in cs {
        let _ = h.join();
    }
    let _ = srv.join();
    let dt = t0.elapsed().as_millis();
    println!("{}\\n{}", dt, total.load(Ordering::Relaxed));
}
"""

TCP_C = """#define _POSIX_C_SOURCE 200809L
#include <arpa/inet.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum { CLIENTS = 100, ROUNDS = 50 };
static _Atomic int64_t g_total = 0;

static int read_full(int fd, uint8_t *buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t r = read(fd, buf + off, n - off);
        if (r <= 0) { return 0; }
        off += (size_t)r;
    }
    return 1;
}

static int write_full(int fd, const uint8_t *buf, size_t n) {
    size_t off = 0;
    while (off < n) {
        ssize_t w = write(fd, buf + off, n - off);
        if (w <= 0) { return 0; }
        off += (size_t)w;
    }
    return 1;
}

static void *srv_conn(void *arg) {
    int fd = (int)(intptr_t)arg;
    uint8_t buf[16];
    for (int r = 0; r < ROUNDS; r++) {
        if (!read_full(fd, buf, 16) || !write_full(fd, buf, 16)) { break; }
    }
    close(fd);
    return NULL;
}

static void *srv_loop(void *arg) {
    int lfd = (int)(intptr_t)arg;
    pthread_t ts[CLIENTS];
    int cnt = 0;
    for (int i = 0; i < CLIENTS; i++) {
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) { continue; }
        if (pthread_create(&ts[cnt], NULL, srv_conn, (void *)(intptr_t)cfd) == 0) { cnt++; }
        else { close(cfd); }
    }
    for (int i = 0; i < cnt; i++) { pthread_join(ts[i], NULL); }
    close(lfd);
    return NULL;
}

static void *cli_fn(void *arg) {
    int port = (int)(intptr_t)arg;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { return NULL; }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &sa.sin_addr);
    if (connect(fd, (struct sockaddr *)&sa, sizeof(sa)) != 0) { close(fd); return NULL; }
    const uint8_t msg[16] = "0123456789abcdef";
    uint8_t rx[16];
    int64_t got = 0;
    for (int r = 0; r < ROUNDS; r++) {
        if (!write_full(fd, msg, 16) || !read_full(fd, rx, 16)) { break; }
        got += 16;
    }
    close(fd);
    atomic_fetch_add_explicit(&g_total, got, memory_order_relaxed);
    return NULL;
}

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

int main(void) {
    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { return 1; }
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(lfd, (struct sockaddr *)&sa, sizeof(sa)) != 0 || listen(lfd, 256) != 0) {
        close(lfd);
        return 2;
    }
    socklen_t sl = sizeof(sa);
    getsockname(lfd, (struct sockaddr *)&sa, &sl);
    int port = ntohs(sa.sin_port);
    int64_t t0 = now_ms();
    pthread_t srv;
    pthread_create(&srv, NULL, srv_loop, (void *)(intptr_t)lfd);
    pthread_t cs[CLIENTS];
    for (int i = 0; i < CLIENTS; i++) {
        pthread_create(&cs[i], NULL, cli_fn, (void *)(intptr_t)port);
    }
    for (int i = 0; i < CLIENTS; i++) { pthread_join(cs[i], NULL); }
    pthread_join(srv, NULL);
    int64_t dt = now_ms() - t0;
    printf("%lld\\n%lld\\n", (long long)dt, (long long)atomic_load(&g_total));
    return 0;
}
"""


def find_go_bin() -> Optional[str]:
    direct = shutil.which("go")
    if direct:
        return direct
    for pattern in ("~/.local/share/mise/installs/go/*/bin/go", "/usr/local/go/bin/go"):
        expanded = pathlib.Path(pattern).expanduser()
        matches = sorted(expanded.parent.parent.glob("*/bin/go")) if "*" in pattern else [expanded]
        for m in reversed(matches):
            if m.is_file() and os.access(m, os.X_OK):
                return str(m)
    return None


def run_checked(cmd: List[str], env: Dict[str, str], cwd: Optional[pathlib.Path] = None) -> str:
    res = subprocess.run(
        cmd, cwd=cwd or REPO, env=env, text=True, capture_output=True, timeout=180
    )
    if res.returncode != 0:
        raise RuntimeError(f"command failed ({res.returncode}): {cmd}\n{res.stdout}\n{res.stderr}")
    return res.stdout


def tool_version(cmd: List[str], env: Dict[str, str]) -> str:
    res = subprocess.run(cmd, env=env, text=True, capture_output=True, timeout=15)
    out = (res.stdout or res.stderr).strip().splitlines()
    return out[0] if out else "unknown"


def measure_rss(
    helper: pathlib.Path, cmd: List[str], env: Dict[str, str]
) -> Tuple[float, int, int]:
    out = run_checked([str(helper), *cmd], env).strip()
    dt_s, rss_s, flt_s = out.split()
    return float(dt_s), int(rss_s), int(flt_s)


def build_target(
    lang: str,
    name: str,
    src_text: Optional[str],
    src_path: Optional[pathlib.Path],
    tmp: pathlib.Path,
    env: Dict[str, str],
    tools: Dict[str, Optional[str]],
) -> Tuple[pathlib.Path, float, int]:
    bdir = tmp / f"{name}_{lang}"
    bdir.mkdir(parents=True, exist_ok=True)
    exe = bdir / f"{name}_{lang}_bin"
    t0 = time.monotonic()
    if lang == "rain":
        sp = src_path if src_path is not None else bdir / f"{name}.rain"
        if src_path is None:
            assert src_text is not None
            sp.write_text(src_text, encoding="utf-8")
        run_checked(
            [sys.executable, "-B", str(RAIN), "build", "--release", str(sp), "-o", str(exe)], env
        )
    elif lang == "c17":
        sp = bdir / f"{name}.c"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        cc = tools["c17"]
        assert cc is not None
        extra = ["-pthread"] if name == "tcp_echo_conc" else []
        run_checked([cc, "-std=c17", "-O3", *extra, str(sp), "-o", str(exe)], env)
    elif lang == "rust":
        sp = bdir / f"{name}.rs"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        rustc = tools["rust"]
        assert rustc is not None
        run_checked([rustc, "-C", "opt-level=3", str(sp), "-o", str(exe)], env)
    elif lang == "go":
        sp = bdir / "main.go"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        (bdir / "go.mod").write_text("module bench\n\ngo 1.22\n", encoding="utf-8")
        gobin = tools["go"]
        assert gobin is not None
        run_checked([gobin, "build", "-o", str(exe), "."], env, cwd=bdir)
    else:
        raise ValueError(lang)
    build_ms = round((time.monotonic() - t0) * 1000.0, 1)
    size_kib = round(exe.stat().st_size / 1024.0, 1)
    return exe, build_ms, int(round(size_kib))


def run_benchmark(
    name: str,
    specs: Dict[str, Tuple[Optional[str], Optional[pathlib.Path]]],
    args: List[str],
    runs: int,
    tmp: pathlib.Path,
    env: Dict[str, str],
    tools: Dict[str, Optional[str]],
    helper: pathlib.Path,
    want_checksum: Optional[int] = None,
) -> Dict[str, Any]:
    active = [lg for lg in ("rain", "c17", "rust", "go") if lg in specs and tools.get(lg)]
    built: Dict[str, Tuple[pathlib.Path, float, int]] = {}
    for lg in active:
        src_text, src_path = specs[lg]
        built[lg] = build_target(lg, name, src_text, src_path, tmp, env, tools)

    times: Dict[str, List[float]] = {lg: [] for lg in active}
    checksums: Dict[str, int] = {}
    rss_map: Dict[str, int] = {}
    for lg in active:
        exe = built[lg][0]
        _, rss_kib, _ = measure_rss(helper, [str(exe), *args], env)
        rss_map[lg] = rss_kib

    for r in range(runs):
        order = active[r % len(active) :] + active[: r % len(active)]
        for lg in order:
            exe = built[lg][0]
            raw = run_checked([str(exe), *args], env)
            lines = [ln.strip() for ln in raw.splitlines() if ln.strip()]
            dt = float(lines[0])
            csum = int(lines[1])
            if want_checksum is not None and csum != want_checksum:
                raise AssertionError(f"{name}/{lg}: checksum {csum} != {want_checksum}")
            if lg in checksums and checksums[lg] != csum:
                raise AssertionError(f"{name}/{lg}: non-deterministic checksum {csum}")
            checksums[lg] = csum
            times[lg].append(dt)

    uniq = set(checksums.values())
    if len(uniq) != 1:
        raise AssertionError(f"{name}: cross-language checksum mismatch: {checksums}")
    csum_val = next(iter(uniq))
    rain_med = statistics.median(times["rain"])
    langs_out: Dict[str, Any] = {}
    for lg in active:
        med = round(statistics.median(times[lg]), 2)
        langs_out[lg] = {
            "median_ms": med,
            "build_ms": built[lg][1],
            "binary_kib": built[lg][2],
            "peak_rss_kib": rss_map[lg],
            "ratio_rain_vs_lang": round(rain_med / max(med, 0.1), 2),
        }
    return {"name": name, "runs": runs, "checksum": csum_val, "languages": langs_out}


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--runs", type=int, default=5)
    args = parser.parse_args()

    env = os.environ.copy()
    cc = env.get("RAIN_CC", "clang")
    tools: Dict[str, Optional[str]] = {
        "rain": str(RAIN),
        "c17": shutil.which(cc),
        "rust": shutil.which("rustc"),
        "go": find_go_bin(),
    }
    sys.path.insert(0, str(REPO / "tools"))
    import rain

    versions = {
        "rain": f"rain {rain.RAIN_VERSION}",
        "c17": tool_version([tools["c17"], "--version"], env) if tools["c17"] else "missing",
        "rust": tool_version([tools["rust"], "--version"], env) if tools["rust"] else "missing",
        "go": tool_version([tools["go"], "version"], env) if tools["go"] else "missing",
    }

    with tempfile.TemporaryDirectory(prefix="rain-compare-") as td:
        tmp = pathlib.Path(td)
        if "RAIN_CACHE_DIR" not in env:
            env["RAIN_CACHE_DIR"] = str(tmp / "cache")
        rain.ensure_rainc(pathlib.Path(env["RAIN_CACHE_DIR"]), sanitize=False)
        m_src = tmp / "measure_exec.c"
        helper = tmp / "measure_exec"
        m_src.write_text(MEASURE_C_SRC, encoding="utf-8")
        assert tools["c17"] is not None
        run_checked([tools["c17"], "-std=c17", "-O2", str(m_src), "-o", str(helper)], env)

        results = [
            run_benchmark(
                "wuffs_loop_100m",
                {
                    "rain": (WUFFS_RAIN, None),
                    "c17": (WUFFS_C, None),
                    "rust": (WUFFS_RS, None),
                    "go": (WUFFS_GO, None),
                },
                ["100000000"],
                args.runs,
                tmp,
                env,
                tools,
                helper,
                want_checksum=-5298199156239214167,
            ),
            run_benchmark(
                "sort_500k",
                {
                    "rain": (None, REPO / "examples/v07b_closure_spec.rain"),
                    "c17": (SORT_C, None),
                    "rust": (SORT_RS, None),
                    "go": (SORT_GO, None),
                },
                ["500000"],
                args.runs,
                tmp,
                env,
                tools,
                helper,
                want_checksum=93217112692345238,
            ),
            run_benchmark(
                "hashmap_100k",
                {
                    "rain": (None, REPO / "tests/v09/hashmap.rain"),
                    "c17": (HASHMAP_C, None),
                    "rust": (HASHMAP_RS, None),
                    "go": (HASHMAP_GO, None),
                },
                [],
                args.runs,
                tmp,
                env,
                tools,
                helper,
                want_checksum=1777780,
            ),
            run_benchmark(
                "json_roundtrip_20k",
                {
                    "rain": (JSON_RAIN, None),
                    "go": (JSON_GO, None),
                },
                [],
                args.runs,
                tmp,
                env,
                tools,
                helper,
            ),
            run_benchmark(
                "tcp_echo_conc_5k",
                {
                    "rain": (TCP_RAIN, None),
                    "c17": (TCP_C, None),
                    "rust": (TCP_RS, None),
                    "go": (TCP_GO, None),
                },
                [],
                args.runs,
                tmp,
                env,
                tools,
                helper,
                want_checksum=80000,
            ),
        ]

    payload = {
        "platform": f"{platform.system().lower()}-{platform.machine().lower()}",
        "versions": versions,
        "runs": args.runs,
        "benchmarks": results,
    }
    if args.json:
        print(json.dumps(payload, indent=2))
    else:
        print(f"Rain vs C17 vs Rust vs Go ({payload['platform']}, {args.runs}-run median)")
        for b in results:
            print(f"\n[{b['name']}] checksum={b['checksum']}")
            for lg, row in b["languages"].items():
                print(
                    f"  {lg:5s}: {row['median_ms']:7.1f} ms | "
                    f"RSS={row['peak_rss_kib']:6d} KiB | "
                    f"bin={row['binary_kib']:5d} KiB | build={row['build_ms']:6.1f} ms"
                )
    return 0


if __name__ == "__main__":
    sys.exit(main())
