# Rain v0.6 Pressure-Test, Benchmarks & Blind Agent Trial Report

**Date:** 2026-12-07
**Branch:** `feat/rain-v0.6`
**Workload & Verification Scope:** `v0.6a` (Second-Class Non-Escaping Closures & Effekt Contextual Capabilities + `Sort.sort_by` + Lean #29), `v0.6b` (Remote IPv4/IPv6 TCP/UDP + DNS, `UnixListener`/`UnixStream`, CWE-22-Safe `Dir` Capability, `Entropy`, `Process`, `Clock`/`Stdio` + Full VOPR + Lean #30), `v0.6c` (Boundary-Canonicalized `Float64` Fast-Path + Lean #31 + Pure-Rain `std/{math,path,cli,http}`), and `v0.6d` (`rainc inspect`, `rain lsp`, `rain.lock`, `examples/workloads/http_gateway.rain` Capstone + 5,000-Seed Parallel VOPR Hammer + Benchmarks + Blind v0.6 Agent Trial).

---

## 1. Real Engineering Findings & Fixes During `v0.6a`–`v0.6d`

### 1.1 Linux vs. macOS `openat(..., O_DIRECTORY | O_NOFOLLOW)` Symlink Semantics (`src/emit_v06.c`)
- **Finding:** On Linux, calling `openat(dir_fd, seg, O_RDONLY | O_DIRECTORY | O_NOFOLLOW)` on a symlink pointing to a directory returns `ENOTDIR` rather than `ELOOP`, whereas macOS returns `ELOOP`. Mapping only `ELOOP` to `Err(3)` caused Linux directory-symlink escapes to surface as `Err(1)` instead of `Err(3)`.
- **Fix:** Both `rain_dir_walk_parent` and `rain_dir_walk_dir` in [`src/emit_v06.c`](../../src/emit_v06.c) now explicitly check `errno == ELOOP || (fstatat(cur, seg, &st, AT_SYMLINK_NOFOLLOW) == 0 && S_ISLNK(st.st_mode))`, guaranteeing uniform `Err(3)` across Linux and macOS (verified by automated symlink-escape tests on both files and directories).

### 1.2 Capturing Outer `Cown(T)` Inside Non-Escaping Closures (`src/check_v02.c`)
- **Finding:** While dogfooding `examples/workloads/http_gateway.rain`, a closure handler passed to `Http.serve` acquired an outer `Cown(GatewayStats)` via `when (stats_c) { ... }` without referencing `stats_c` elsewhere in the closure body. `check_when_arm` verified `stats_c` as a cown binding but did not call `closure_record_capture`, tripping `emit_c.c`'s `resolve_local` assertion during closure-environment lowering.
- **Fix:** Added `closure_record_capture(ck, env, cb, false, arm->line, 1u);` inside `check_when_arm` in [`src/check_v02.c`](../../src/check_v02.c) so closures transparently capture outer `Cown(T)` handles into their stack-allocated capture frame while continuing to enforce `R606` ABBA deadlock closure.

### 1.3 Capstone VOPR Concurrency & Fault-Tolerance (`examples/workloads/http_gateway.rain`)
- **Workload:** Production HTTP/1.1 API Gateway & CWE-22 Static File Server combining `std.Cli` argument parsing, `std.Path` + linear `Dir` static asset serving (`200` on the fixture and `403` on the rejected path without faults), upstream reverse proxy (native loopback; `backend.internal` registered in simulated DNS) via `Http.request` with `clock_sleep_ms` backoff, RFC 9112 §6.3 `TE+CL` smuggling containment (`400` inside `isolate`), `UnixSocket` admin IPC stats endpoint, `Entropy` CSPRNG request IDs, `std.Math` deterministic EWMA latency scoring, `Sort.sort_by` closure leaderboard, `Cown(GatewayStats)` atomic counters, and one synced audit record. The workload checks the exact bytes written and reopens the file to verify its size and contents after simulated recovery; it does not implement a replayable WAL.
- **Historical verification (before gateway result assertions were enabled in simulation):** Passed **5,000 / 5,000 parallel VOPR seeds** (`--jobs 8 --faults net,files,clock,oom,sched,crash --rate 15 --sanitize` + `RAIN_CHECK_LEAKS=1`) with **636,553 deterministic events observed**, **95,396 faults injected**, **0 deadlocks**, **0 ASan/UBSan violations**, and **0 leaked bytes**, plus native TSan (`0` races) and `dev+sanitize`/`--release` runs.

With the result assertions and private-directory fixture enabled on macOS, the sanitized native test passed, as did **32/32 fault-free simulated seeds** (full score `1300`) and **5,000/5,000 injected seeds** (`515,294` events, `77,315` faults) with `RAIN_CHECK_LEAKS=1`. With injected faults, it checks the contents of successful static/proxy responses, rejects unexpected statuses, and requires a corresponding injected fault for errors returned by the workload. A seed is not required to complete every request when a fault interrupts it.

### 1.4 Diagnostic & Documentation Refinements Caught by the Blind v0.6 Agent
- **`src/check_v02.c` (`check_expr_enum_lit`):** When an agent writes `Math.E` (module-qualifying an imported constant), `rainc` now detects that `E` is a declared `ConstDef`, emits a single targeted `R307` diagnostic (`fix_hint: "reference imported constants unqualified: write 'E'"`), and returns `cd->type` to prevent cascading secondary `R303` errors.
- **`docs/REFERENCE.md`:** Documented unqualified imported `const` scoping (`PI`, `E`), full `HttpReqView[r]` and `HttpResView[r]` field lists, named `Http.serve`/`Http.serve_conn` closure parameters + `Http.parse_request` error codes (`err(0)` incomplete, `err(400)` malformed/smuggling), and explicit `spawn` capture rules (`R604` forbidding `Linear` captures).

---

## 2. Head-to-Head Native Benchmarks (`Rain v0.6 --release` vs `clang -O3` vs `rustc -O`)

Measured on `Linux 6.12.115 x86_64` (`Ubuntu clang 18.1.3`, `rustc 1.100.0`, median of 5 runs in `/tmp`, verifying bit-identical outputs and checksums across all implementations):

| Benchmark | Workload & Verified Bit-Identical Checksum | Rain v0.6 (`--release`) | C17 (`clang -O3`) | Rust (`rustc --edition=2021 -O`) | Honest Analysis |
| --- | --- | --- | --- | --- | --- |
| **3. Boundary-Canon `Float64` + `wire(be)` (`f32`/`f64`) Scan** | 20,480,000 24-byte big-endian `TelemetryFrame` packets (`491.52 MB`, IEEE-754 bits `4738202851007029201`) | **56–57 ms** (**365.7 M frames/s**, **8.78 GB/s**) | **60–61 ms** (`-ffp-contract=off -flto=thin`) | **72 ms** (`mul_add`) | Moving canonical NaN normalization from per-op arithmetic to observation boundaries (Lean #31 proves equivalence for NaN-invariant operators; sign negation and absolute value satisfy the premise in the model, while native `sqrt`, `fma`, and binary arithmetic are not formalized here) eliminated Rain v0.5's `1.70×` hot-loop overhead, landing at **`0.95×` C17 `-O3`** and **`0.78×` Rust `-O`** with bit-identical IEEE-754 output and zero bounds checks. |
| **4. Closure Comparator Introsort (`Sort.sort_by`)** | 200,000 pseudorandom 64-bit `Int`s sorted by captured-`mask` closure (checksum `4384957406485577727`) | **18 ms** (`90 ns/elem`) | **21 ms** (`libc qsort`) | **4 ms** (`sort_unstable_by`) | Zero-heap-allocation non-escaping closure Introsort is **`1.17×` faster than C17 `clang -O3` `qsort`** with 100% static Wuffs bounds proofs; trails Rust's `sort_unstable_by` (`4.5×`) because Rain passes a `(fn_ptr, env_ptr)` fat pointer per comparison rather than monomorphizing the closure body into the sorter. |

---

## 3. Blind v0.6 Agent Trial & Immediate Fixes

A fresh subagent (`Role: "Blind v0.6 Agent"`) was restricted strictly to reading [`docs/REFERENCE.md`](../REFERENCE.md) (zero access to `src/`, `examples/`, `std/`, `tests/`, `tools/`, `grammar/`, or `formal/`) and tasked with building a ~200–320 line program exercising every v0.6 feature (`Sort.sort_by` + mutable-capture non-escaping closure, `std.Math`, `std.Path`, `std.Cli`, CWE-22 `Dir`, `MockEntropy`/`OsEntropy`, `MockProcess`, `Http.parse_request` smuggling rejection + live `Http.serve`/`Http.request`, inline `test`, and 25-seed VOPR simulation).

### Trial Metrics
- **Final program size:** **237 lines**, zero comments (`--forbid-comments`).
- **Compile (`check --json --forbid-comments`) attempts to first green build:** **3** (down from 5 in v0.5; Attempt #1 used `let _ =` instead of `_ =` and recovered immediately from the `R002` `fix_hint`; Attempt #2 hit `Math.E` qualified-constant scoping and `R604` capturing `TcpListener` in `spawn`; green on Attempt #3).
- **`run --sanitize` (`RAIN_CHECK_LEAKS=1`) attempts to first green pass:** **1** (`0` leaks, `0` ASan/UBSan errors).
- **`test --sanitize` (`RAIN_CHECK_LEAKS=1`) attempts to first green pass:** **1** (`1 passed, 0 failed`, `0` leaks).
- **VOPR `sim` attempts to `25/25` green pass:** **1** (`25/25` seeds, `603` events, `110` faults injected across `net,files,clock,oom,sched`, `0` failures, `0` leaks).
- **Compiler reliability:** **0 compiler crashes, 0 C codegen bugs, 0 ASan/UBSan/leak failures.**

### Fixes Landed Immediately from Trial
1. Added targeted `R307` qualified-constant detection + type recovery in [`src/check_v02.c`](../../src/check_v02.c) (`"reference imported constants unqualified: write 'E'"`) with a regression test in [`tests/run_all.py`](../../tests/run_all.py).
2. Updated [`docs/REFERENCE.md`](../REFERENCE.md) with explicit unqualified `const` rules, `HttpReqView[r]`/`HttpResView[r]` fields, named `Http.serve`/`Http.serve_conn` closure parameters, `Http.parse_request` error codes (`err(0)`/`err(400)`), and `spawn` `Linear`-capture rules (`R604`).

---

## 4. Deferred Candidates for Rain v0.7+
1. **Closure Specialization (`Sort.sort_by` Monomorphization):** Optionally specialize higher-order `std` functions over static closure call-sites to close the remaining indirect-call gap vs. Rust's `sort_unstable_by`.
2. **Stage-1 Self-Hosting Catch-Up (`stage1/rainc1.rain`):** Extend Stage-1 to compile v0.3–v0.6 features (`generics`, `traits`, `derive`, `wire`, `Map`/`Set`, `Float64`, `for`, `isolate`, closures, v0.6 OS capabilities).
3. **True M:N Stackful Fiber Runtime:** Cooperative user-space fibers over `kqueue`/`epoll` under the same uncolored `handle Net with IoUring` interface.
4. **TLS Capability & Registry Tooling:** Capability-gated `Tls` handler (wrapping OS/audited TLS via SHA-256-pinned FFI) and optional decentralized package index mirroring.
