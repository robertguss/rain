# Rain Cross-Language Benchmarks

Head-to-head comparison of **Rain `0.10.0`** against **C17**, **C++20**, **Rust** (stdlib + `serde_json` / `tokio`), **Zig `0.17.1`**, and **Go `1.27.5`** across compute, sorting, hash maps, zero-copy HTTP/1.1 parsing, JSON round-tripping, and high-concurrency TCP networking.

Every benchmark is reproducible via a single command in [`benchmarks/compare_langs.py`](../benchmarks/compare_langs.py) and enforces **identical verified 64-bit output checksums** across every language on every run.

---

## Test Environment & Toolchains

Measured on a fresh, isolated **2-vCPU AMD EPYC 9554P** Linux (`x86_64`) VM (`0.00` idle load prior to launch), **7 interleaved runs** (rotating execution order per run to prevent drift), reporting medians, minimums, standalone peak RSS (`fork`/`execv`/`wait4` `ru_maxrss`), stripped binary size (`strip -s`, Go `-ldflags="-s -w"`), and build time:

| Target | Version & Compiler Flags |
| --- | --- |
| **Rain** | `rain 0.10.0` (`rain build --release`, C17 + `clang -O3`, stripped) |
| **C17** | `Ubuntu clang 18.1.3` (`-std=c17 -O3`, stripped) |
| **C++20** | `Ubuntu clang++ 18.1.3` (`-std=c++20 -O3`, stripped) |
| **Rust (stdlib)** | `rustc 1.100.1` (`-C opt-level=3`, stripped) |
| **Rust (Cargo)** | `cargo 1.100.1` (`serde`/`serde_json` & `tokio`, `--release --offline` after `cargo fetch`, stripped) |
| **Zig** | `zig 0.17.1` (`-OReleaseFast`, plus `-OReleaseSafe` on bounds loop, stripped) |
| **Go** | `go 1.27.5` (`go build -ldflags="-s -w"`) |

---

## Key Takeaways

- **Zero-overhead memory safety:** On the 100M-iteration data-dependent slice loop, Rain (`221 ms`, `14.4 KB` stripped) ties unsafe C17/C++20 `-O3` (`219–224 ms`, `14.2 KB`) and safe Rust (`219 ms`) while beating Go (`262 ms`).
- **Built-in M:N concurrency:** On 50,000 concurrent loopback TCP echo round-trips (`100` connections × `500` rounds, `TCP_NODELAY=1` everywhere), Rain's `Evented` fibers + `Cown`/`when` took **#1 (`282 ms`, `p99 280 ms`, `3.12 MB` RSS, `46.7 KB` binary, `106 ms` build)** ahead of multi-threaded Rust `tokio` (`316 ms`, `718 KB`, `7.86 s` build) and Go (`343 ms`, `2.21 MB`, `5.73 MB` RSS).
- **C-class binaries with Go-class compile times:** Across all 6 workloads, Rain produces **`14–54 KB`** stripped binaries in **`106–476 ms`** with zero GC and zero external dependencies.
- **Honest gaps:** Rain's production RFC 9112 smuggling-hardened `std.Http.parse_request` + second-pass `Http.header_get` (`80 ms`) trails single-pass parsers (`15–39 ms`), and dynamic DOM `std.Json` (`10.0 ms`, ahead of Go's `14.0 ms`) trails typed struct deserializers in Rust `serde_json` (`3.2 ms`) and Zig (`7.5 ms`). Both are concrete future stdlib optimization targets.

---

## Results (7-Run Interleaved Medians)

### 1. Concurrent TCP Echo (`tcp_conc_echo_50k`)

`100` concurrent TCP clients × `500` request/reply rounds of 16 bytes (`50,000` full loopback RTTs, `checksum = 800000`, `TCP_NODELAY=1` enabled across all implementations). Concurrency is kept at `100` (`< 128`) so Rust's hardcoded `128` listen backlog in `std::net::TcpListener::bind` never triggers Linux SYN retransmission stalls.

| Language | Median (ms) | Min (ms) | Conn p50 (ms) | Conn p99 (ms) | Peak RSS | Stripped Bin | Build |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| **Rain (`Evented` fibers)** | **282.0** | **264.0** | **267.0** | **280.0** | 3.12 MB | 46.7 KB | 106 ms |
| Rust (`tokio` multi-thread) | 315.6 | 304.2 | 311.1 | 315.2 | 3.36 MB | 717.6 KB | 7.86 s |
| Go (goroutines) | 343.1 | 337.6 | 333.6 | 341.3 | 5.73 MB | 2.16 MB | 160 ms |
| Rust (`std::thread`) | 413.5 | 396.4 | 364.3 | 404.7 | 4.29 MB | 421.8 KB | 288 ms |
| Zig (`epoll` `EPOLLET`, 1-thread) | 479.6 | 453.9 | 478.2 | 478.3 | **0.65 MB** | 608.0 KB | 15.88 s |
| C17 (`epoll` `EPOLLET`, 1-thread) | 492.8 | 483.7 | 491.3 | 491.5 | 1.66 MB | **14.3 KB** | **100 ms** |
| C++20 (`epoll` `EPOLLET`, 1-thread) | 503.8 | 485.7 | 502.3 | 502.5 | 3.78 MB | 18.4 KB | 1.12 s |

*Fairness note:* Rain, Rust `tokio`, and Go automatically utilize both VM vCPUs via their M:N work-stealing schedulers, whereas the hand-written C17/C++20/Zig `epoll` loops are single-threaded (which accounts for their ~480–504 ms wall time and Zig's minimal `0.65 MB` RSS).

### 2. Wuffs Bounds-Checked Loop (`wuffs_bounds_100m`)

`100,000,000` data-dependent iterations (`(acc ^ i) & 4095`) over a runtime-initialized 4 KiB buffer (`checksum = -5298199156239214167`). Tests whether compile-time memory safety incurs any inner-loop penalty.

| Language | Median (ms) | Min (ms) | Peak RSS | Stripped Bin | Build |
| --- | ---: | ---: | ---: | ---: | ---: |
| C++20 (`std::span`, unchecked) | **218.9** | **216.9** | 3.93 MB | **14.2 KB** | 933 ms |
| Rust (safe slice) | 219.4 | 217.1 | 2.13 MB | 360.7 KB | 88 ms |
| **Rain (Wuffs-proved safe slice)** | **221.0** | 218.0 | 2.04 MB | 14.4 KB | 216 ms |
| C17 (unchecked pointer) | 223.6 | 218.0 | 1.73 MB | **14.2 KB** | **58 ms** |
| Zig (`-OReleaseSafe`, safe slice) | 226.3 | 220.2 | 0.84 MB | 621.9 KB | 14.24 s |
| Zig (`-OReleaseFast`, unchecked) | 232.7 | 219.7 | **0.56 MB** | 590.1 KB | 14.72 s |
| Go (safe slice) | 261.8 | 246.4 | 1.83 MB | 1.46 MB | 97 ms |

### 3. Custom-Comparator Sort (`sort_500k`)

Sort `500,000` LCG-generated `int64` values by `(a ^ 1431655765) < (b ^ 1431655765)` (`checksum = 93217112692345238`). Tests closure specialization and stdlib sorting algorithms.

| Language | Median (ms) | Min (ms) | Peak RSS | Stripped Bin | Build |
| --- | ---: | ---: | ---: | ---: | ---: |
| Rust (`sort_unstable_by` driftsort) | **7.58** | **7.55** | 5.86 MB | 366.4 KB | 211 ms |
| **Rain (`Sort.sort_by` specialized)** | **14.00** | 13.00 | 5.47 MB | 18.4 KB | 476 ms |
| Zig (`std.sort.pdq`) | 27.12 | 26.60 | **4.54 MB** | 597.2 KB | 15.34 s |
| C++20 (`std::sort` lambda) | 28.58 | 28.36 | 7.40 MB | **14.2 KB** | 1.39 s |
| Go (`slices.SortFunc`) | 53.21 | 52.31 | 5.84 MB | 1.47 MB | 101 ms |
| C17 (`qsort` function pointer) | 57.91 | 57.01 | 9.04 MB | **14.2 KB** | **71 ms** |

### 4. String HashMap Churn (`hashmap_churn_100k`)

Insert `100,000` `"key-N"` string key-value pairs followed by two full lookup-and-verify passes (`200,000` lookups, `checksum = 1777780`).

| Language | Median (ms) | Min (ms) | Peak RSS | Stripped Bin | Build |
| --- | ---: | ---: | ---: | ---: | ---: |
| Zig (`StringHashMap` + arena) | **17.42** | **16.51** | **5.70 MB** | 594.8 KB | 14.93 s |
| C17 (custom fixed-slot FNV-1a) | 19.73 | 18.65 | 17.29 MB | **14.2 KB** | **94 ms** |
| Go (`map[string]string`, AES-NI) | 20.35 | 19.32 | 7.96 MB | 1.46 MB | 95 ms |
| **Rain (`Map` Robin Hood + 32B SSO)** | **26.00** | 23.00 | 10.86 MB | 22.4 KB | 407 ms |
| C++20 (`std::unordered_map`) | 26.45 | 24.70 | 13.56 MB | 18.4 KB | 1.13 s |
| Rust (`HashMap`, SipHash-1-3 default) | 27.20 | 25.31 | 14.31 MB | 371.0 KB | 192 ms |

*Fairness note:* Rust defaults to DoS-resistant SipHash-1-3; Go uses hardware AES-NI hashing; Zig allocates keys into an arena; C17 uses a hand-written fixed-24-byte-slot table; Rain and C++20 use their standard library hash tables with SSO strings.

### 5. JSON Round-Trip (`json_roundtrip_20k`)

20 rounds of parsing a 1,000-object JSON array (`20,000` objects), summing `(id & 65535) + score`, and serializing back to compact JSON (`checksum = 1301746320`). C17 and C++20 are omitted as neither ships a stdlib JSON parser.

| Language | Median (ms) | Min (ms) | Peak RSS | Stripped Bin | Build |
| --- | ---: | ---: | ---: | ---: | ---: |
| Rust (`serde` + `serde_json`, typed) | **3.23** | **3.06** | 2.29 MB | 434.2 KB | 4.74 s |
| Zig (`std.json`, typed) | 7.50 | 7.25 | **0.89 MB** | 653.0 KB | 16.96 s |
| **Rain (`std.Json` DOM, zero deps)** | **10.00** | 10.00 | 2.26 MB | **54.4 KB** | **116 ms** |
| Go (`encoding/json`, typed) | 14.02 | 12.57 | 6.75 MB | 2.45 MB | 138 ms |

### 6. Zero-Copy HTTP/1.1 Request Parse (`http_parse_200k`)

`200,000` data-dependent parses over a pre-built 16-request corpus (alternating `GET` and `POST`, varying `Host` header digits to prevent compiler hoisting, `checksum = -6231256208927589821`).

| Language | Median (ms) | Min (ms) | Peak RSS | Stripped Bin | Build |
| --- | ---: | ---: | ---: | ---: | ---: |
| C++20 (`std::string_view::find`) | **15.19** | **14.93** | 3.94 MB | 18.3 KB | 1.25 s |
| Go (`bytes.Index`, AVX2) | 33.59 | 32.73 | 1.84 MB | 1.47 MB | 112 ms |
| C17 (byte scan) | 34.89 | 33.36 | 1.67 MB | **18.2 KB** | 114 ms |
| Rust (slice scan) | 39.08 | 37.58 | 2.07 MB | 365.5 KB | 206 ms |
| Zig (`std.mem.indexOf`) | 39.12 | 36.90 | **0.63 MB** | 596.0 KB | 15.10 s |
| **Rain (`std.Http.parse_request` + `header_get`)** | **80.00** | 76.00 | 2.04 MB | 22.4 KB | **107 ms** |

*Fairness note:* The `v0.10.0` snapshot above ran Rain's multi-pass RFC 9112 smuggling-hardened `std.Http.parse_request` plus a second scan in `Http.header_get`. On `main` (post-`v0.10.0`), fusing `std/http.rain` into a single pass with 64-bit bitmask `is_tchar`, length-dispatched header matching, and `memchr`-backed `header_get` (retaining 100% of RFC 9112 checks) cuts `http_parse_200k` from **`83.0 ms` to `30.0 ms`** (`2.77×` faster, ahead of C17 `34.1 ms`, Go `35.7 ms`, and Rust `40.7 ms` on the same AMD EPYC 9554P CPU).

---

## `0.14.0-dev` Performance & DX Sprint (AMD EPYC 9554P, 8 vCPU, `clang 18.1.3`)

Measured across 7 runs with identical verified checksums (portable `--cpu generic` vs opt-in `--cpu v3`, plus `bin/rain` CLI latency via `tools/rain_fast.c`):

| Workload / DX Metric | Before (`0.13.0`) | After (`0.14.0-dev`) | Speedup | Key Mechanism |
| --- | ---: | ---: | ---: | --- |
| `json_derive_100k` (100K typed structs) | `68.0 ms` (`78.5 KB`) | **`10.0 ms`** (`42.4 KB`) | **`6.80×`** | Zero-DOM streaming `RainJsonCur`, zero-copy `ByteBuf -> Bytes`, `Json.to_json_buf` |
| `hashmap_200k` (200K put + 400K view) | `81.0 ms` (`19.73 MiB`) | **`35.0 ms`** (`v3`) / **`36.0 ms`** (`16.73 MiB`) | **`2.31×`** | Keyed 8-way SWAR SwissTable + dense 64B `entries` + parallel `RainSwissMeta` |
| `mutex_storm_64t` (`Evented` fibers) | `200.0 ms` | **`72.0 ms`** (`v3`) / **`76.0 ms`** | **`2.78×`** | Single-cown inline `when`, waiter-guard notify, exponential spin backoff |
| `mutex_storm_64t` (`pthread` OS threads) | `196.0 ms` | **`48.0 ms`** (min `27.0 ms`) | **`4.08×`** | Same single-cown fast path without `qsort`/multi-lock overhead |
| `tcp_conc_50k` (100c × 500 RTTs) | `294.0 ms` | **`262.0 ms`** (`v3`) / **`266.0 ms`** (`50.7 KB`) | **`1.12×`** | Waiter-guarded cown notifications + `--cpu v3` |
| `rain check` (edited file + `std.Json`) | `101.7 ms` | **`6.09 ms`** (`5.90 ms` no-op) | **`16.7×`** | Fail-closed C17 `rain-fast` launcher with import-hash stamp validation |
| `rain build --release` (no-op) | `120.7 ms` | **`3.49 ms`** | **`34.6×`** | Stamp-verified `WATCH`/`ABSENT` bypass directly in `rain-fast` |

---

## Methodology Notes

- **Backend transparency:** Rain Stage-0 lowers to C17 compiled by `clang -O3`. Matching C17/C++20 `-O3` on tight loops demonstrates zero-overhead safety (Wuffs bounds proofs, region inference, linear resources) rather than out-optimizing `clang`.
- **Warm caches vs. per-target build times:** `rainc` (`$RAIN_CACHE_DIR`), Go's stdlib cache, and Zig's global cache (`ZIG_WARM_SRC`) are warmed once before timing individual benchmark builds. For Cargo targets (`rust_serde`, `rust_tokio`), `cargo fetch` runs outside the timer so network latency is excluded; `Build` measures offline `cargo build --release --offline` from a clean `target/` directory.
- **Reproduce on your machine:**

```bash
# Run all 6 benchmarks across all installed compilers (7 interleaved runs)
python3 -B benchmarks/compare_langs.py --runs 7

# Skip Cargo crate benchmarks if offline
python3 -B benchmarks/compare_langs.py --runs 7 --no-cargo

# Machine-readable JSON output
python3 -B benchmarks/compare_langs.py --runs 7 --json
```
