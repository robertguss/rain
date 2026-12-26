# Rain Cross-Language Benchmarks

Head-to-head comparison of **Rain `0.14.0`** (`t3/perf-dx-sprint2`, `6217741`) against **C17**, **C++20**, **Rust** (`stdlib` + `serde_json` / `tokio`), **Zig `0.17.1`** (`-OReleaseFast` & `-OReleaseSafe`), **Go `1.27.5`**, and **Blood `0.0.23`** across **8 checksum-verified runtime workloads** and **2 fresh-edit Developer Experience (`--dx`) suites**, tested symmetrically on **both portable `x86-64` (`--isa generic`) and matched `x86-64-v3` (`--isa v3`)**.

These measurements describe commit `6217741`. Subsequent review changes updated the Linux Cown lock, swap certificates, HTTP scan bounds and build cache behavior. The timings below predate those changes.

Every single number on this page comes from [`benchmarks/compare_langs.py`](../benchmarks/compare_langs.py) and enforces **identical verified 64-bit output checksums** across every language on every run. Nothing is cherry-picked, and every workload where Rain trails or exhibits scheduling variance is highlighted directly alongside where it leads.

---

## Test Environment & Symmetric Compiler Flags

Measured on a fresh, dedicated **8-vCPU AMD EPYC 9554P** Linux (`x86_64`) KVM VM (**15 GiB RAM**, `0 B` swap, single NUMA node, `Ubuntu 24.04.5 LTS`, kernel `7.0.0-1018-exe`, `somaxconn = 4096`, `0` competing user processes). Runtime benchmarks ran **7 interleaved rounds** (rotating and alternating execution order each round to prevent thermal or scheduling bias), reporting **median**, **minimum**, **IQR** ($Q_3 - Q_1$), standalone **peak RSS** (`fork`/`execv`/`wait4` `ru_maxrss`), and **stripped binary size** (`strip -s`, Go `-ldflags="-s -w"`). All 7 languages now measure elapsed wall time at **sub-millisecond monotonic nanosecond precision** (`clock_now_ns()` in Rain).

| Language | Version | Tier 1: Portable `x86-64` (`--isa generic`, Headline) | Tier 2: Matched `x86-64-v3` (`--isa v3`) |
| --- | --- | --- | --- |
| **Rain** | `rain 0.14.0` (`6217741`) | `rain build --release --cpu generic` (`clang -O3` + `lld`, stripped) | `rain build --release --cpu v3` (`clang -O3 -march=x86-64-v3` + `lld`, stripped) |
| **C17** | `Ubuntu clang 18.1.3` | `clang -std=c17 -O3` (stripped) | `clang -std=c17 -O3 -march=x86-64-v3` (stripped) |
| **C++20** | `Ubuntu clang++ 18.1.3` | `clang++ -std=c++20 -O3` (stripped) | `clang++ -std=c++20 -O3 -march=x86-64-v3` (stripped) |
| **Rust (stdlib)** | `rustc 1.101.0` | `rustc -C opt-level=3` (stripped) | `rustc -C opt-level=3 -C target-cpu=x86-64-v3` (stripped) |
| **Rust (Cargo)** | `cargo 1.101.0` | `cargo build --release --offline` (stripped) | `RUSTFLAGS='-C target-cpu=x86-64-v3' cargo build --release --offline` |
| **Zig** | `zig 0.17.1` | `zig build-exe -OReleaseFast -mcpu=x86_64` (`-OReleaseSafe` on bounds) | `zig build-exe -OReleaseFast -mcpu=x86_64_v3` (`-OReleaseSafe` on bounds) |
| **Go** | `go 1.27.5` | `GOAMD64=v1 go build -ldflags="-s -w"` | `GOAMD64=v3 go build -ldflags="-s -w"` |
| **Blood** | `blood 0.0.23` (`#304e45c1`) | `BLOOD_CC=clang BLOOD_CPU=generic blood build` (stripped) | `BLOOD_CC=clang blood build` (default `x86-64-v3`, stripped) |

*Why two ISA tiers?* Blood defaults to `x86-64-v3` (AVX2/BMI2) and Zig defaults to `-mcpu=native`, while Rain, C17, C++20, Rust, and Go default to portable baseline `x86-64`. Pinning every compiler to `-mcpu=x86_64` / `BLOOD_CPU=generic` / `GOAMD64=v1` in Tier 1 and `x86-64-v3` in Tier 2 eliminates silent ISA asymmetry.

---

## Sprint 1 (`0.14.0-dev`) -> Sprint 2 (`0.14.0`) Rain Gains

Five targeted compiler, runtime, and CLI improvements (barging TTAS futex `Cown`, Wuffs-proved `list_swap` + branchless `cswap` networks in `std.Sort`, cached Clang PCH + `lld` ThinLTO + probe caches, freestanding SWAR `slice_first_ctrl` + `.rodata` `TCHAR_LUT` in `std.Http`, and SWAR `derive(Json)` + canonical struct fast path + `clock_now_ns()`) measured on identical isolated 8-vCPU EPYC 9554P hardware:

| Benchmark | Rain Before (`631e565`, generic / v3) | Rain After (`6217741`, generic / v3) | Speedup (generic / v3) |
| --- | ---: | ---: | ---: |
| `json_roundtrip_100k` | `10.00 / 10.00 ms` | **`7.58 / 7.57 ms`** *(min `6.99 ms`)* | **`1.32× / 1.32×`** (#1 overall) |
| `http_parse_200k` | `36.00 / 33.00 ms` | **`24.38 / 24.49 ms`** *(RFC 9112)* | **`1.48× / 1.35×`** (#2 overall) |
| `sort_2m` | `61.00 / 61.00 ms` | **`47.65 / 54.14 ms`** *(min `46.61 ms`)* | **`1.28× / 1.13×`** (#2 generic) |
| `mutex_storm_64t` (`pthread`) | `105.00 / 123.00 ms` | **`68.75 / 64.67 ms`** | **`1.53× / 1.90×`** |
| `mutex_storm_64t` (`Evented`) | `96.00 / 117.00 ms` | **`77.06 / 70.08 ms`** *(min `24.55 ms`)* | **`1.25× / 1.67×`** |
| `dx_http_zero_dep` `edit_dev` / `edit_release` | `279.5 / 579.2 ms` | **`194.3 / 336.5 ms`** | **`1.44× / 1.72×`** |
| `dx_json_typed` `edit_dev` / `edit_release` | `337.1 / 857.1 ms` | **`209.5 / 553.7 ms`** | **`1.61× / 1.55×`** |

---

## Brutally Honest Scorecard

### Where Rain Wins

- **Zero-dependency streaming JSON (#1 in both tiers):** **`7.58 ms`** (`generic`, min `6.99 ms`, IQR `0.52 ms`, `38.3 KB` binary, `0` external crates) and **`7.57 ms`** (`v3`) — **24% faster than Blood `0.0.23`** (`9.95 / 10.88 ms`, `210 KB`), **`2.4×` faster than Rust `serde_json`** (`18.24 / 18.01 ms`, `437 KB`, `3.87 s` clean build), **`4.9×` faster than Zig `std.json`** (`37.39 / 39.64 ms`), and **`8.6×` faster than Go `encoding/json`** (`65.08 / 70.86 ms`, `2.51 MB`).
- **Built-in M:N fiber networking (#1 in both tiers on both 100c and 500c):** **`91.39 ms`** (`100c × 500`, `generic`, p99 `90.7 ms`, `2.95 MB` RSS, `50.3 KB` binary; `109.23 ms` `v3`) and **`107.41 ms`** (`500c × 100`, `generic`, p99 `98.1 ms`; **`100.97 ms`** `v3`, p99 `95.4 ms`), beating Rust `tokio` (`140.3 / 121.3 ms` generic, `152.3 / 126.2 ms` v3), Rust `std::thread` (`118.5 / 126.0 ms`), and Go (`119.6 / 132.6 ms` generic, `6.2–11.4 MB` RSS), while Blood's bounded blocking `PoolTasks` deadlocks past 255 threads (`timeout_15s` at 500c).
- **Production RFC 9112 HTTP/1.1 parsing (#2 overall, #1 among hardened/Go/C17/Zig/Rust/Blood):** **`24.38 ms`** (`generic`) / **`24.49 ms`** (`v3`, `0.79 ms` IQR, `28.4 KB` binary) via freestanding SWAR `slice_first_ctrl` + `.rodata` `TCHAR_LUT` — beating minimal benchmark parsers in Go (`33.19 ms`), C17 (`33.78 ms`), Zig (`34.67 / 31.50 ms`), Rust (`39.92 ms`), and Blood (`43.91 ms`) while enforcing full RFC 9112 request-smuggling checks.
- **HashMap churn (#1 in `v3`, tied min in `generic`):** **`38.01 ms`** (`v3`, IQR `1.52 ms`, `26.0 KB` binary) ahead of Blood `0.0.23` (`45.56 ms`), C17 (`79.43 ms`), Zig (`86.20 ms`), Go (`94.04 ms`), C++20 (`123.89 ms`), and Rust (`136.73 ms`). In `generic`, Rain matches Blood's best run (`35.31` vs `35.26 ms` min) while trailing on median (`41.98` vs `36.63 ms`) and staying ahead of Zig (`47.01 ms`), Go (`47.14 ms`), C17 (`64.13 ms`), C++20 (`77.95 ms`), and Rust (`107.28 ms`).
- **Zero-overhead compile-time bounds safety:** **`220.96 ms`** (`generic`, min `217.03 ms`, IQR `4.93 ms`) on 100M data-dependent slice accesses — statistically tied with unchecked C17 (`221.28 ms`), C++20 (`219.53 ms`), Zig (`218.60–221.22 ms`), Blood (`220.92 ms`), and Rust (`222.73 ms`), ahead of Go (`249.74 ms`).
- **Fastest edit-check, fastest no-op release, and tiny C-class binaries:** `rain check` finishes in **`4.80–5.41 ms`** after a 1-line edit (`5.2×` faster than `clang -fsyntax-only` and `rustc`, `9.6–11×` faster than `go vet` / `cargo check`, `13–14.6×` faster than `blood check`, `51–56×` faster than `zig`), no-op release builds finish in **`2.09–2.13 ms`**, warm HTTP release rebuilds (`336.5 ms`) now edge out Blood (`338.2 ms`), and stripped binaries stay **`17.2–51.5 KB`** (`6–11×` smaller than Blood, `10–21×` smaller than Rust, `44–87×` smaller than Go).

### Where Rain Trails (and Why)

- **Extreme 64-way single-lock contention (`mutex_storm_64t`):** Although the barging TTAS futex cut Rain's median latency by `1.25×–1.90×` (`rain_pthread` `68.75 / 64.67 ms`, edging out Rust `69.32 ms` in `generic`; `Evented` `77.06 / 70.08 ms`, min `24.55 ms`), Rain still trails raw OS/futex mutexes in Zig (`10.95 / 27.53 ms`, `17.0 MB` RSS), Go (`44.66 / 46.13 ms`), C17 (`57.84 / 53.38 ms`), C++20 (`59.85 / 58.33 ms`), and Blood (`63.15 / 63.32 ms`). Under 64-way single-lock contention on virtualized KVM vCPUs, both Zig (`8.1–41.4 ms`, IQR `24–27 ms`) and Rain `Evented` (`24.6–155.3 ms`, IQR `42–82 ms`) exhibit bimodal barging variance when a lock holder is preempted. `Cown`/`when` guarantees compile-time deadlock-free multi-resource locking and cooperative fiber integration rather than minimum raw single-mutex throughput.
- **Custom-comparator sort (`sort_2m`):** Rain's Wuffs-proved `list_swap` + branchless `cswap` networks cut sort time from `61.0 ms` to **`47.65 ms`** (`generic`, #2 overall ahead of Blood `58.24 ms`) and **`54.14 ms`** (`v3`), but Rain still trails Rust's branchless `driftsort` (`34.04 / 37.51 ms`, `1.4×` faster) and Blood under `v3` (`46.11 ms`).
- **Raw HTTP/1.1 header scanning vs C++20 (`http_parse_200k`):** Rain (`24.38 / 24.49 ms`) beats every other language, but still trails C++20 `std::string_view::find` (`14.89 / 15.56 ms`), which dispatches directly to glibc's AVX2 `memmem`/`memchr` with zero RFC 9112 smuggling validation.
- **HashMap median in `generic` vs Blood `0.0.23` (`hashmap_churn_200k`):** Blood `0.0.23` improved its generic median to `36.63 ms` (IQR `1.25 ms`) vs Rain's `41.98 ms` (min `35.31 ms`, IQR `7.22 ms`), while Rain stays #1 in `v3` (`38.01` vs `45.56 ms`).
- **500-connection stack RSS vs stackless Rust `tokio`:** At 500 concurrent connections (`1,000` live sockets), Rain's 2-VMA stackful fibers use `6.53–6.99 MB` peak RSS (lower than Go's `11.35 MB` goroutines, but higher than Rust `tokio`'s `3.57–3.92 MB` stackless async state machines).
- **Warm 1-line edit-to-binary compile time (`--dx`):** Cached Clang PCH, disk-memoized probes, and `lld` ThinLTO cut Rain's warm builds by `30–42%` (`194–209 ms` dev, `336–554 ms` `--release`, matching Blood on HTTP release), but full-TU C17 recompilation via `clang` still trails Go (`96–106 ms`), C17 (`115 ms`), single-file `rustc` (`171 ms`), and incremental Cargo (`316 ms` once crates are built), while beating C++20 (`1,105 ms`) and Zig `-OReleaseFast` (`13.0–13.2 s`).

---

## Tier 1 Results: Portable `x86-64` (`--isa generic`, 7 Interleaved Runs)

*(Sorted fastest median first per workload. `RSS` is standalone `wait4` `ru_maxrss`; `Bin` is stripped release binary size. VM `loadavg`: `0.26 -> 2.30`.)*

### 1a. Concurrent TCP Echo — 100 Clients × 500 RTTs (`tcp_conc_echo_50k`)

`50,000` full loopback 16-byte echo round-trips (`checksum = 800000`, `TCP_NODELAY=1`).

| Language | Median (ms) | Min (ms) | IQR (ms) | Conn p50 (ms) | Conn p99 (ms) | Peak RSS | Stripped Bin |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Rain (`Evented` fibers, M:N)** | **91.39** | **84.33** | 12.78 | **76.7** | **90.7** | 2.95 MB | 50.3 KB |
| Rust (`std::thread`, 1:1 OS threads) | 118.45 | 108.91 | 24.47 | 89.0 | 110.9 | 4.17 MB | 420.8 KB |
| Go (goroutines, M:N) | 119.55 | 111.87 | **7.80** | 109.9 | 117.4 | 6.23 MB | 2.16 MB |
| Rust (`tokio` multi-thread, M:N) | 140.32 | 117.67 | 37.95 | 130.9 | 139.6 | 3.35 MB | 728.6 KB |
| Blood (`PoolTasks` + `Channel`) | 183.60 | 174.24 | 15.77 | 158.5 | 180.6 | 5.73 MB | 459.8 KB |
| Zig (`epoll` `EPOLLET`, 1-thread) | 485.53 | 456.56 | 64.61 | 484.2 | 484.3 | **0.59 MB** | 530.1 KB |
| C17 (`epoll` `EPOLLET`, 1-thread) | 514.34 | 483.19 | 136.19 | 512.8 | 512.9 | 1.66 MB | **14.3 KB** |
| C++20 (`epoll` `EPOLLET`, 1-thread) | 524.95 | 491.82 | 41.65 | 523.5 | 523.7 | 3.84 MB | 18.4 KB |
| Blood (`std.sys.Poll`, 1-thread) | 588.17 | 553.80 | 26.76 | 586.6 | 586.8 | 2.05 MB | 406.9 KB |

*Fairness note:* Hand-written C17, C++20, Zig, and Blood `Poll` loops are single-threaded `epoll` reactors; Rain, Go, Rust `tokio`, Rust `std::thread`, and Blood `PoolTasks` utilize all 8 vCPUs. Blood's `PoolTasks` rejects direct linear `Fd` capture in `fork`, so accepted sockets are passed over `std.sync.Channel<std.os.Fd>`.

### 1b. Concurrent TCP Fan-Out Stress — 500 Clients × 100 RTTs (`tcp_fanout_500c`)

`1,000` simultaneous sockets (`500` clients + `500` server handlers), `50,000` full loopback RTTs (`checksum = 800000`, `backlog = 1024` / `SOMAXCONN = 4096`).

| Language | Median (ms) | Min (ms) | IQR (ms) | Conn p50 (ms) | Conn p99 (ms) | Peak RSS | Stripped Bin |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Rain (`Evented` fibers, M:N)** | **107.41** | **96.89** | 18.27 | **79.5** | **98.1** | 6.53 MB | 50.3 KB |
| Rust (`tokio` `TcpSocket::listen(1024)`) | 121.33 | 119.23 | 7.29 | 98.7 | 120.3 | 3.57 MB | 711.7 KB |
| Go (goroutines, M:N) | 132.56 | 128.09 | **5.85** | 105.6 | 126.6 | 11.35 MB | 2.16 MB |
| Zig (`epoll` `EPOLLET`, 1-thread) | 502.51 | 489.09 | 23.36 | 495.5 | 496.4 | **0.67 MB** | 554.4 KB |
| C17 (`epoll` `EPOLLET`, 1-thread) | 541.29 | 515.93 | 29.83 | 534.0 | 534.6 | 1.85 MB | **14.3 KB** |
| C++20 (`epoll` `EPOLLET`, 1-thread) | 547.49 | 516.91 | 51.04 | 539.2 | 539.8 | 4.01 MB | 18.4 KB |
| Blood (`std.sys.Poll`, 1-thread) | 638.15 | 592.38 | 57.32 | 629.7 | 630.7 | 2.18 MB | 406.9 KB |
| Blood (`PoolTasks` + `Channel`) | `timeout >15s` | — | — | — | — | — | 461.2 KB |

*Fairness note:* Rust `std::thread` is omitted from `tcp_fanout_500c` because `std::net::TcpListener::bind` hardcodes a `128` listen backlog in `libstd` (triggering Linux SYN retransmit stalls at 500 simultaneous connects without external crates); `rust_tokio` uses `tokio::net::TcpSocket::listen(1024)`. Blood's `PoolTasks` consistently deadlocks (`timeout >15s`) at 500 clients because its bounded blocking OS thread pool exhausts all worker threads on client connects before server handlers can run — highlighting the architectural gap between M:N cooperative fibers (`Rain`/`Go`/`tokio`) and bounded OS thread pools.

### 2. Wuffs Bounds-Checked Loop — 100M Iterations (`wuffs_bounds_100m`)

`100,000,000` data-dependent iterations (`(acc ^ i) & 4095`) over a runtime-initialized 4 KiB buffer (`checksum = -5298199156239214167`).

| Language | Median (ms) | Min (ms) | IQR (ms) | Peak RSS | Stripped Bin |
| --- | ---: | ---: | ---: | ---: | ---: |
| Zig (`-OReleaseSafe`, safe slice) | **218.60** | 217.68 | 7.87 | 0.79 MB | 603.6 KB |
| C++20 (`std::span`, unchecked) | 219.53 | 217.35 | 5.65 | 3.77 MB | **14.2 KB** |
| Blood (safe `[u8]` slice) | 220.92 | **216.97** | 17.97 | 1.79 MB | 135.6 KB |
| **Rain (Wuffs-proved safe slice)** | **220.96** | 217.03 | 4.93 | 1.83 MB | 17.2 KB |
| Zig (`-OReleaseFast`, unchecked) | 221.22 | 219.38 | 5.18 | **0.56 MB** | 511.3 KB |
| C17 (unchecked pointer) | 221.28 | 217.26 | 9.38 | 1.66 MB | **14.2 KB** |
| Rust (safe slice) | 222.73 | 218.10 | **4.45** | 2.19 MB | 360.9 KB |
| Go (safe slice) | 249.74 | 244.75 | 13.46 | 1.83 MB | 1.46 MB |

*Fairness note:* All 6 LLVM-backed languages (Zig, C++20, Blood, Rain, C17, Rust) converge within 4 ms on the exact same `217–219 ms` hardware dependency-chain floor (`~2.2 ns/iter`), proving Rain's Wuffs interval bounds proofs eliminate runtime checks with zero inner-loop tax.

### 3. Zero-Copy HTTP/1.1 Request Parse — 200K Parses (`http_parse_200k`)

`200,000` data-dependent parses over a 16-request `GET`/`POST` corpus (`checksum = -6231256208927589821`).

| Language | Median (ms) | Min (ms) | IQR (ms) | Peak RSS | Stripped Bin |
| --- | ---: | ---: | ---: | ---: | ---: |
| C++20 (`std::string_view::find`) | **14.89** | **14.64** | 2.17 | 3.75 MB | 18.3 KB |
| **Rain (`std.Http.parse_request` + `header_get`)** | **24.38** | 22.70 | 3.72 | 1.84 MB | 28.4 KB |
| Go (`bytes.Index`, minimal parser) | 33.19 | 32.73 | 3.99 | 1.97 MB | 1.47 MB |
| C17 (byte scan, minimal parser) | 33.78 | 33.35 | 1.78 | 1.67 MB | **18.2 KB** |
| Zig (`std.mem.indexOf`, minimal parser) | 34.67 | 33.09 | 1.76 | **0.56 MB** | 517.3 KB |
| Rust (slice scan, minimal parser) | 39.92 | 38.83 | 6.69 | 2.02 MB | 365.7 KB |
| Blood (byte scan, minimal parser) | 43.91 | 43.38 | **0.69** | 1.80 MB | 145.2 KB |

*Fairness note:* Rain executes its production, RFC 9112 smuggling-hardened `std.Http.parse_request` (checking `.rodata` `TCHAR_LUT` bitmasks, freestanding 8-byte SWAR control-byte scans via `slice_first_ctrl`, duplicate `Content-Length`, bare `CR`/`LF`, and header whitespace rules) followed by `Http.header_get`, whereas the other 6 entries are minimal single-pass benchmark parsers without smuggling validation. C++20's `14.89 ms` reflects glibc's SIMD `memmem`/`memchr` inside `std::string_view::find`.

### 4. Typed JSON Round-Trip — 100K Structs (`json_roundtrip_100k`)

`100` rounds × `1,000`-object typed `Batch { items: Item[] }` decode, field fold, and compact re-encode (`100,000` typed objects, `checksum = 6509132600`). C17 and C++20 are omitted because neither ships a standard-library JSON codec.

| Language | Median (ms) | Min (ms) | IQR (ms) | Peak RSS | Stripped Bin | Clean Build |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Rain (`derive(Json)` SWAR + canonical fast path)** | **7.58** | **6.99** | **0.52** | 2.04 MB | **38.3 KB** | *(see DX)* |
| Blood (`@derive(std.Json)`) | 9.95 | 9.44 | 1.18 | 2.05 MB | 210.1 KB | 1.97 s |
| Rust (`serde` + `serde_json`, `to_writer`) | 18.24 | 17.05 | 3.48 | 2.56 MB | 437.1 KB | 3.87 s |
| Zig (`std.json.parseFromSlice` + `Stringify`) | 37.39 | 34.99 | 14.40 | **0.93 MB** | 574.0 KB | 14.21 s |
| Go (`encoding/json`) | 65.08 | 59.34 | 16.43 | 7.88 MB | 2.45 MB | 951 ms |

*Fairness note:* Rain, Rust (`serde_json::to_writer`), and Zig (`std.Io.Writer.Allocating`) reuse their output encode buffer across rounds; Go (`json.Marshal`) and Blood (`std.json.encode`) allocate per encode as their idiomatic compact stdlib APIs. Rain's `derive(Json)` uses 8-byte SWAR string/UTF-8 scans and a speculative canonical field-order decoder that falls back immediately to the full unordered loop on any mismatch, whitespace, or trailing/duplicate keys while compiling with zero external crates.

### 5. String HashMap Churn — 200K Insert + 400K Lookup (`hashmap_churn_200k`)

Insert `200,000` `"key-N"` string pairs followed by two full lookup-and-verify passes (`400,000` lookups, `checksum = 3777780`).

| Language | Median (ms) | Min (ms) | IQR (ms) | Peak RSS | Stripped Bin |
| --- | ---: | ---: | ---: | ---: | ---: |
| Blood (`Map<str, str>` + `get_view`) | **36.63** | **35.26** | **1.25** | 13.04 MB | 133.8 KB |
| **Rain (`Map` keyed SWAR SwissTable + SSO)** | **41.98** | 35.31 | 7.22 | 16.62 MB | 25.4 KB |
| Zig (`StringHashMap` + arena) | 47.01 | 41.18 | 6.29 | **10.80 MB** | 514.4 KB |
| Go (`map[string]string`) | 47.14 | 44.50 | 5.03 | 14.33 MB | 1.46 MB |
| C17 (custom fixed-24B-slot FNV-1a) | 64.13 | 57.83 | 11.18 | 33.29 MB | **14.2 KB** |
| C++20 (`std::unordered_map` + SSO) | 77.95 | 70.45 | 20.52 | 23.49 MB | 18.4 KB |
| Rust (`HashMap`, SipHash-1-3 default) | 107.28 | 89.20 | 26.30 | 26.51 MB | 371.0 KB |

*Fairness note:* Rain uses a per-table randomized 64-bit keyed hash inside a keyed 8-way SWAR SwissTable with dense 64-byte entries and 23-byte SSO `Bytes` plus zero-copy `map_get_view`. Blood `0.0.23` improved over `0.0.22` (`41.86 -> 36.63 ms`) and edges out Rain's `generic` median (`41.98 ms`, though Rain's best run `35.31 ms` matches Blood's `35.26 ms`), while Rain leads decisively in `v3` (`38.01` vs `45.56 ms`). Rust defaults to cryptographically stronger SipHash-1-3 and allocates heap `String`s (`q.clone()`); Zig arena-allocates keys for the lowest peak RSS (`10.80 MB`).

### 6. Custom-Comparator Sort — 2M Int64s (`sort_2m`)

Sort `2,000,000` LCG-generated `int64` values by `(a ^ 1431655765) < (b ^ 1431655765)` (`checksum = 8751318037196822926`).

| Language | Median (ms) | Min (ms) | IQR (ms) | Peak RSS | Stripped Bin |
| --- | ---: | ---: | ---: | ---: | ---: |
| Rust (`sort_unstable_by` driftsort) | **34.04** | **33.48** | **0.80** | 17.39 MB | 366.6 KB |
| **Rain (`Sort.sort_by`, Wuffs `swap`/`cswap` + zero-stall Lomuto)** | **47.65** | 46.61 | 2.63 | 16.99 MB | 22.3 KB |
| Blood (`sort_unstable_by`) | 58.24 | 56.84 | 3.77 | 17.04 MB | 139.6 KB |
| Zig (`std.sort.pdq`) | 116.21 | 113.80 | 11.15 | **15.80 MB** | 517.6 KB |
| C++20 (`std::sort` lambda) | 131.46 | 127.81 | 6.47 | 18.75 MB | **14.2 KB** |
| Go (`slices.SortFunc`) | 238.71 | 235.52 | 92.28 | 17.46 MB | 1.47 MB |
| C17 (`qsort` function pointer) | 254.87 | 247.76 | 2.73 | 31.91 MB | **14.2 KB** |

### 7. Contended Synchronization — 64 Tasks × 20K Ops (`mutex_storm_64t`)

`64` concurrent tasks contending on a single shared counter (`1,280,000` locked updates computing order-independent `acc ^= mix(n)`, `checksum = 8019868315163855111`).

| Language | Median (ms) | Min (ms) | IQR (ms) | Peak RSS | Stripped Bin |
| --- | ---: | ---: | ---: | ---: | ---: |
| Zig (`std.Thread` + `std.Io.Mutex`) | **10.95** | **8.25** | 27.36 | 17.05 MB | 512.1 KB |
| Go (64 goroutines + `sync.Mutex`) | 44.66 | 35.64 | **7.62** | 2.09 MB | 1.46 MB |
| C17 (`pthread_t` + `pthread_mutex_t`) | 57.84 | 55.27 | 11.08 | **1.98 MB** | **14.2 KB** |
| C++20 (`std::thread` + `std::mutex`) | 59.85 | 51.92 | 18.26 | 3.87 MB | 14.5 KB |
| Blood (`PoolTasks` + `std.sync.Mutex`) | 63.15 | 59.28 | 10.72 | 2.98 MB | 402.3 KB |
| **Rain (OS `pthread` + `Cown`/`when`)** | **68.75** | 64.02 | 25.64 | 3.38 MB | 34.3 KB |
| Rust (`std::thread` + `Arc<Mutex>`) | 69.32 | 59.99 | 9.09 | 2.65 MB | 387.4 KB |
| **Rain (`Evented` fibers + `Cown`/`when`)** | **77.06** | 24.55 | 42.45 | 2.50 MB | 34.6 KB |

*Honest note:* Rain's barging TTAS futex cut `rain_pthread` from `105.0 -> 68.75 ms` (`generic`, edging out Rust `69.32 ms`) and `123.0 -> 64.67 ms` (`v3`), and lowered `Evented` from `96.0 -> 77.06 ms` (`min 24.55 ms`), yet Rain still trails Zig, Go, C17, C++20, and Blood on raw single-lock throughput. Notice the bimodal variance shared by barging futexes under KVM virtualization: Zig's 7 runs spanned `8.25–37.82 ms` (`IQR 27.36 ms`) and Rain `Evented` spanned `24.55–136.48 ms` (`IQR 42.45 ms`) depending on whether the lock holder is preempted on a vCPU.

---

## Tier 2 Results: Matched `x86-64-v3` (`--isa v3`, 7 Interleaved Runs)

Every compiler targeting AVX2/BMI2 (`-march=x86-64-v3`, `-C target-cpu=x86-64-v3`, `-mcpu=x86_64_v3`, `GOAMD64=v3`, Blood default `v3`) on the exact same 8-vCPU AMD EPYC 9554P VM (identical verified 64-bit checksums; VM `loadavg`: `2.12 -> 1.19`):

| Workload | Rain (`--cpu v3`) | C17 | C++20 | Rust | Zig | Go | Blood (default `v3`) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `tcp_conc_echo_50k` (100c×500) | **109.2 ms** *(min 99.3, p99 108.4)* | 531.5 ms *(1T)* | 511.4 ms *(1T)* | 126.0 ms *(thr)* / 152.3 ms *(tokio)* | 510.6 ms *(1T)* | 124.2 ms | 194.3 ms *(Pool)* / 609.8 ms *(1T)* |
| `tcp_fanout_500c` (500c×100) | **101.0 ms** *(p99 95.4)* | 556.5 ms *(1T)* | 557.8 ms *(1T)* | 126.2 ms *(tokio, p99 122.6)* | 512.4 ms *(1T)* | 134.2 ms | `timeout >15s` *(Pool)* / 619.7 ms *(1T)* |
| `wuffs_bounds_100m` (100M) | 249.4 ms | 244.3 ms | **232.5 ms** | 249.2 ms | 251.3 ms *(Fast)* / 238.8 ms *(Safe)* | 286.7 ms | 275.7 ms |
| `http_parse_200k` (200K) | 24.5 ms *(RFC 9112, IQR 0.8)* | 36.3 ms | **15.6 ms** | 40.4 ms | 31.5 ms | 34.6 ms | 48.0 ms |
| `json_roundtrip_100k` (100K) | **7.57 ms** *(min 7.03)* | — | — | 18.0 ms *(serde)* | 39.6 ms | 70.9 ms | 10.9 ms |
| `hashmap_churn_200k` (200K/400K) | **38.0 ms** *(IQR 1.5)* | 79.4 ms | 123.9 ms | 136.7 ms | 86.2 ms | 94.0 ms | 45.6 ms |
| `sort_2m` (2M ints) | 54.1 ms *(min 48.7)* | 272.0 ms | 134.9 ms | **37.5 ms** | 125.6 ms | 247.3 ms | 46.1 ms |
| `mutex_storm_64t` (1.28M ops) | 70.1 ms *(Ev)* / 64.7 ms *(pth)* | 53.4 ms | 58.3 ms | 55.1 ms | **27.5 ms** | 46.1 ms | 63.3 ms |

*Variance note:* The `v3` window immediately followed `generic` (`loadavg_before = 2.12`), adding host scheduling noise to `wuffs_bounds_100m` (IQR `20–146 ms` across languages) and two outlier rounds on Rain `tcp_conc_echo_50k` (`341.6` & `282.1 ms`, IQR `180.4 ms`, while the other 5 rounds clustered at `99.3–167.5 ms`). Rain still finished **#1 in `v3`** on `json_roundtrip_100k` (`7.57 ms`), `hashmap_churn_200k` (`38.0 ms`), `tcp_conc_echo_50k` (`109.2 ms`), and `tcp_fanout_500c` (`101.0 ms`), and **#2** on `http_parse_200k` (`24.5 ms`).

---

## 8. Developer Experience (`--dx`, 5 Fresh-Edit Runs per Language)

Every `edit_*` timing applies a **distinct 1-line source edit** immediately before invoking that specific command so `edit_release` can never silently reuse artifacts from `edit_check` or `edit_dev`. Rain is invoked via `bin/rain` (exercising the C17 `rain-fast` launcher, cached Clang PCH for `rain_rt.h`, disk-memoized toolchain probes, and `lld` ThinLTO cache).

### 8a. Zero-Dependency Stdlib Program (`http_parse_200k`, all 7 languages)

| Language | Edit-Check (ms) | No-Op Check (ms) | No-Op Release (ms) | Edit Dev Build (ms) | Edit Release Build (ms) | Stripped Bin |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Rain (`bin/rain`)** | **5.41** | **4.90** | **2.09** | 194.30 | 336.50 | 28.4 KB |
| Rust (`rustc`) | 28.06 | n/a | n/a | 74.76 | 170.58 | 365.7 KB |
| C17 (`clang`) | 28.17 | n/a | n/a | **57.69** | 115.16 | **18.2 KB** |
| Go (`go`) | 51.77 | 42.67 | 31.40 | 118.19 | **96.17** | 1.47 MB |
| Blood (`blood`) | 70.10 | 5.29 | 5.01 | 183.94 | 338.20 | 145.2 KB |
| Zig (`zig build-exe`) | 278.42 | n/a | n/a | 381.59 | 13,016.42 | 517.3 KB |
| C++20 (`clang++`) | 812.68 | n/a | n/a | 974.10 | 1,105.38 | 18.3 KB |

### 8b. Typed JSON Program (`json_roundtrip_100k`, 5 languages with typed JSON)

| Language | Edit-Check (ms) | No-Op Check (ms) | No-Op Release (ms) | Edit Dev Build (ms) | Edit Release Build (ms) | Stripped Bin |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| **Rain (`bin/rain`)** | **4.80** | 4.34 | **2.13** | 209.49 | 553.65 | **38.3 KB** |
| Rust (`cargo` + `serde_json` incremental) | 48.72 | 17.58 | 18.03 | **96.56** | 316.03 | 437.1 KB |
| Go (`go`) | 52.53 | 41.40 | 31.25 | 137.01 | **105.61** | 2.45 MB |
| Blood (`blood` + `@derive(std.Json)`) | 70.26 | **3.83** | 4.44 | 187.27 | 508.51 | 210.1 KB |
| Zig (`zig build-exe` + `std.json`) | 270.35 | n/a | n/a | 352.05 | 13,162.22 | 574.0 KB |

*Fairness note:* `n/a` marks single-file compiler drivers (`clang`, `clang++`, `rustc`, `zig build-exe`) without an incremental no-op build manifest. Cargo's `316.03 ms` `edit_release` is an incremental rebuild of `src/main.rs` after `serde`/`serde_json` are already compiled; a clean offline Cargo build takes **`3.87 s`** (`generic`) / **`3.88 s`** (`v3`). Rain's cached Clang PCH + `lld` ThinLTO + probe caches cut warm `edit_release` by `35–42%` (from `579 -> 336.5 ms` on HTTP and `857 -> 553.7 ms` on JSON), and unchanged builds skip `clang` completely in `2.09–2.13 ms` via `rain-fast`'s import-hash stamp verification.

---

## Methodology & Reproduction

- **Backend transparency:** Rain Stage-0 lowers to C17 compiled by `clang -O3` (linked with `lld` when installed). Matching C17/C++20 `-O3` on tight loops proves zero-overhead static safety (Wuffs bounds proofs, lexical regions, linear resources) rather than out-optimizing `clang`.
- **Timer granularity:** All 7 languages — including Rain via `clock_now_ns()` — measure elapsed wall time using monotonic nanosecond clocks and report sub-millisecond floating-point durations (`0.01 ms`).
- **Cache transparency:** Runtime builds warm `rainc`/`rain-fast` (and Rain's runtime PCH), Zig's global cache, Blood's stdlib, and Cargo's offline crate cache (`cargo fetch` runs outside timing). Because Rain uses a content-addressed binary cache in `$RAIN_CACHE_DIR`, compile times are benchmarked authoritatively in the `--dx` suite (which forces a fresh 1-line edit before every build), not from runtime build timings.
- **Zero repo bloat:** All temporary sources, Cargo targets, Blood databases, and binaries are built inside `tempfile.TemporaryDirectory` and `$RAIN_CACHE_DIR`, leaving `0` bytes in the repository.

```bash
# Tier 1: Symmetric portable x86-64 (7 interleaved runs across all installed compilers)
python3 -B benchmarks/compare_langs.py --isa generic --runs 7

# Tier 2: Symmetric matched x86-64-v3
python3 -B benchmarks/compare_langs.py --isa v3 --runs 7

# Developer Experience: Fresh-edit check, dev/release build, no-op rebuild, binary size
python3 -B benchmarks/compare_langs.py --dx --runs 5

# Machine-readable JSON output (includes raw per-run samples, IQR, RSS, flags, versions)
python3 -B benchmarks/compare_langs.py --isa generic --runs 7 --json

# Optional flags when offline or without Blood installed
python3 -B benchmarks/compare_langs.py --runs 7 --no-cargo --no-blood
```
