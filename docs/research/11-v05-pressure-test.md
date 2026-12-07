# Rain v0.5 Pressure-Test, Benchmarks & Blind Agent Trial Report

**Date:** 2026-12-07
**Branch:** `feat/rain-v0.5`
**Workload & Verification Scope:** `v0.5a` (32B SSO Auto-Reclaimed `Owned` `Bytes`, Structural `for` Loops & Linear-Safe `break`/`continue`), `v0.5b` (Deterministic IEEE-754 `Float64` + `f32`/`f64` Storage/Wire Widths + Compiler-Intrinsic `derive(Eq, Hash, Ord)`), `v0.5c` (Streaming Linear `File`, `UdpSocket`/`UdpPacket` over `kqueue`/`epoll` + VOPR, `std/{utf8,crypto,json,sort}` with Zero-Alloc Non-Recursive Introsort, C17 `#line` DWARF Mapping & GitHub Actions Dual-OS CI), and `v0.5d` (`examples/workloads/telemetry_node.rain` Capstone + 5,000-Seed Parallel VOPR Hammer + Head-to-Head Benchmarks + Blind v0.5 Agent Trial).

---

## 1. Real Engineering Findings & Fixes During `v0.5c`–`v0.5d`

### 1.1 Cross-Module Generic `pub fn` Encapsulation (`std/sort.rain`)
- **Finding:** When `Sort.sort_list[T: Ord]` in `std/sort.rain` was upgraded from Shellsort to Introsort, importing `std.Sort` from another module monomorphized `Sort.sort_list` inside the importing module where private (`fn`) helpers of `Sort` are intentionally not exported in `.raini`.
- **Fix:** Made `Sort.sort_list[T: Ord]` 100% self-contained using a bit-packed 20-slot on-stack frame (`(lo << 27) | (hi << 6) | (depth & 63)`) combining median-of-3 Hoare partitioning, insertion sort for runs `<= 20`, and a $2\lfloor\log_2 n\rfloor$ heapsort fallback — achieving zero heap allocation, zero recursion, zero extra `pub` API surface, and 100% static Wuffs bounds proofs across cross-module imports.

### 1.2 Capstone VOPR Concurrency & Fault-Tolerance (`examples/workloads/telemetry_node.rain`)
- **Workload:** Authenticated Telemetry Ingestion & Segmented Log Node combining UDP HMAC-SHA256-signed JSON ingestion (`std.Utf8` + `std.Crypto` + `std.Json` inside `isolate`), TCP binary `wire(be)` (`f32`/`f64`) frame ingestion (`float_fma`), `derive(Eq, Hash, Ord)` `MetricKey` with both inline (`<= 23B`) and heap (`> 23B`) SSO `Bytes` keys inside `Map(MetricKey, MetricAgg)`, `Sort.sort_list` deterministic log ordering, streaming linear `File` writes + `file_sync_fd`, simulated unsynced tail corruption + `sim_crash_recover()`, and chunked `file_seek` + `file_read_chunk` replay (`2225`).
- **Verification:** Passed **5,000 / 5,000 parallel VOPR seeds** (`--jobs 8 --faults net,files,clock,oom,sched,crash --rate 15 --sanitize` + `RAIN_CHECK_LEAKS=1`) with **68,353 deterministic events observed**, **10,174 faults injected**, **0 deadlocks**, **0 ASan/UBSan violations**, and **0 leaked bytes**, plus native TSan (`0` races) and `dev+sanitize`/`--release` runs.

### 1.3 Diagnostic & Documentation Refinements Caught by the Blind v0.5 Agent
- **`src/check.c` (`check_user_call_arg`):** Replaced hardcoded column `1u` and bare `expected->name`/`at->name` on `R303` call-argument mismatches with the exact argument column (`arg->expr->col`) and full parameterized `fmt_type_ref` strings (e.g., `expected Slice(r), got Result(Slice(r), Int)`).
- **`src/parse.c` (`report_bad_primary`):** Added targeted `R002` diagnostics and `fix_hint`s when `match`, `when`, or `isolate` appear in nested expression positions.
- **`docs/REFERENCE.md`:** Expanded Section 4 with full parameter-mode + return-type signatures for `Bytes`, `Slice(r)`, `List(T)`, `ByteBuf`, `Map(K, V)`, `Set(K)`, and whole-file `Files` builtins, explicit `R503` wrapping/checked integer rules (`+%`, `-%`, `*%`, `*_checked`), statement-vs-expression rules (`match`/`when`/`isolate`), imported type qualification rules, and the `rain sim` (`"mode": "test"`, `sim_is_active()`, heap SSO literal OOM) contract.

---

## 2. Head-to-Head Native Benchmarks (`Rain v0.5 --release` vs `Rain v0.4` vs `clang -O3` vs `rustc -O`)

Measured on Apple M3 Max (`Homebrew clang 18.1.8 -O3`, `rustc 1.98.1 -O`, median of 5 runs in `/tmp`, verifying bit-identical outputs and checksums across all implementations; RSS measured via `/usr/bin/time -l`):

| Benchmark | Workload & Verified Checksum | Rain v0.5 (`--release`) | Rain v0.4 (`--release`) | C17 (`clang -O3`) | Rust (`rustc -O`) | Honest Analysis |
| --- | --- | --- | --- | --- | --- | --- |
| **1. `Map(Bytes, Bytes)` SSO Memory & Throughput** | 50,000 short `Bytes` inserts + 50,000 lookups (65,536-bucket table, checksum `338890`) | **19.92 ms**, **10.81 MiB RSS** (`11.34 MB`) | ~135+ MiB bucket table (`1,028 B` inline `Rain_Bytes`) | — | **16.22 ms**, **9.64 MiB RSS** (`10.11 MB`) | 32B SSO `Bytes` cuts per-`Bytes` size **32×** (`1,028 B -> 32 B`) and bucket memory **>12×**, landing within **1.12× Rust's peak RSS** and **1.23× Rust's runtime** with zero heap allocations for all 100k short strings. |
| **2. Generic `Ord` Introsort (`std.Sort`)** | 200,000 pseudorandom 64-bit `Int`s (`Sort.sort_list[Int]`, checksum `966898865`) | **14.97 ms** (`74.9 ns/elem`) | **24.97 ms** (v0.4 Shellsort) | **19.50 ms** (`libc qsort`) | **7.32 ms** (`sort_unstable` ipnsort) | Zero-alloc non-recursive Introsort in pure Rain is **1.67× faster than v0.4 Shellsort**, **1.30× faster than C17 `clang -O3` `qsort`**, and **2.05×** behind Rust's branchless `ipnsort`, with 100% static Wuffs bounds proofs. |
| **3. Deterministic `Float64` + `wire(be)` (`f32`/`f64`) Scan** | 20,480,000 20-byte big-endian `TelemetryBinFrame` packets (`409.6 MB`, bit-identical IEEE-754 `4760607543342923776`) | **60.00 ms** (**341.3 M frames/s**, **6.67 GB/s**) | N/A (`Float64` new in v0.5) | **35.38 ms** (`578.9 M/s`, `11.31 GB/s`, `-ffp-contract=off`) | **36.25 ms** (`565.0 M/s`, `11.04 GB/s`, `mul_add`) | `1.70×` raw C17 `-O3` due to per-op canonical NaN normalization (`rain_f64_canon`) on the loop-carried FP accumulator; guarantees bit-identical IEEE-754 results across ARM64/x86_64 with zero runtime bounds checks. |

---

## 3. Blind v0.5 Agent Trial & Immediate Fixes

A fresh subagent (`Role: "Blind v0.5 Agent"`) was restricted strictly to reading [`docs/REFERENCE.md`](../REFERENCE.md) (zero access to `src/`, `examples/`, `std/`, `tests/`, `tools/`, `grammar/`, or `formal/`) and tasked with building a ~220–320 line sensor-batch log & UDP/File pipeline exercising every v0.5 feature (32B SSO inline + heap `Bytes`, `for` + `break`/`continue`, `Float64` + `f32`/`f64` `wire(be)`, `derive(Eq, Hash, Ord)` on struct & enum in `Map`/`Set`/`Sort`, streaming `File`, `UdpSocket` + `scope`/`spawn`/`Cown`, `std/{utf8,crypto,json,sort}`, `isolate`, inline `test`, and 25-seed VOPR simulation).

### Trial Metrics
- **Final program size:** **315 lines**, zero comments (`--forbid-comments`).
- **Compile (`check --json`) attempts to first green build:** **5** (Attempts 2, 3, and 4 were caused by underspecified built-in signatures / `R503` / `when` rules in `docs/REFERENCE.md`; Attempt 1 was using `match` as an expression).
- **`run --sanitize` (`RAIN_CHECK_LEAKS=1`) attempts to first green pass:** **1** (`86740`, exit `0`, `0` leaks).
- **`test --sanitize` (`RAIN_CHECK_LEAKS=1`) attempts to first green pass:** **1** (`2 passed, 0 failed`, `0` leaks).
- **VOPR `sim` attempts to `25/25` green pass:** **2** (`25/25` seeds, `395` events, `71` faults injected across `net,files,clock,oom,sched,crash`, `0` failures, `0` leaks; Attempt 1 missed that `rain sim` runs in `"mode": "test"` when inline tests exist).
- **Compiler reliability:** **0 compiler crashes, 0 C codegen bugs, 0 ASan/UBSan/leak failures.**

### Fixes Landed Immediately from Trial
1. Documented full parameter modes & return types for `Bytes`, `Slice(r)`, `List(T)`, `ByteBuf`, `Map(K, V)`, `Set(K)`, and whole-file `Files` builtins in [`docs/REFERENCE.md`](../REFERENCE.md).
2. Documented `R503` wrapping/checked integer operators (`+%`, `-%`, `*%`, `*_checked`), statement-vs-expression rules (`match`/`when`/`isolate`), imported type qualification (`JsonVal.JNum`), and `rain sim` `"mode": "test"` + heap SSO literal OOM behavior in [`docs/REFERENCE.md`](../REFERENCE.md).
3. Fixed `R303` call-argument column (`arg->expr->col`) and full parameterized `fmt_type_ref` formatting in [`src/check.c`](../../src/check.c) and added targeted `R002` `match`/`when`/`isolate` hints in [`src/parse.c`](../../src/parse.c), with automated regression tests in [`tests/run_all.py`](../../tests/run_all.py).

---

## 4. Deferred Candidates for Rain v0.6+
1. **Stage-1 Self-Hosting Catch-Up (`stage1/rainc1.rain`):** Extend Stage-1 to compile v0.3–v0.5 features (`generics`, `traits`, `derive`, `wire`, `Map`/`Set`, `Float64`, `for`/`break`/`continue`, `isolate`).
2. **Deterministic Fast-Path Float NaN Hoisting:** Elide redundant `rain_f64_canon` checks in hot loops when Wuffs proves inputs are finite (`float_is_finite`), closing the remaining `1.70×` gap to C17 `-O3` on Benchmark 3 without sacrificing bit-identical determinism.
3. **True M:N Stackful Fiber Runtime & `rain lsp`:** Cooperative user-space fibers over `kqueue`/`epoll` + Language Server Protocol diagnostics for human IDE workflows.
4. **Package Registry / `rain.lock` & Pure-Rain Deterministic Transcendentals (`std/math.rain`):** Bit-reproducible IEEE-754 `sin`/`cos`/`exp`/`log` (CORE-MATH style) and pinned dependency lockfiles.
