# Rain v0.4 Pressure-Test, Benchmarks & Blind Agent Trial Report

**Date:** 2026-12-06
**Branch:** `feat/rain-v0.4`
**Workload & Verification Scope:** `v0.4a` (Zero-Vtable Static Traits + PLDI 2025 LUF), `v0.4b` (Linear Robin Hood `Map(K, V)` / `Set(K)`), `v0.4c` (Unlimited `ByteBuf` TCP I/O, Real `kqueue`/`epoll` Reactor, `rain.toml` + `std/`, Parallel VOPR), and `v0.4d` (`examples/workloads/resp_db.rain` Persistent RESP/KV Server + 5,000-Seed VOPR Hammer + Head-to-Head Benchmarks + Blind v0.4 Agent Trial).

---

## 1. Real Bugs Caught & Fixed During `v0.4d` Pressure-Testing

### 1.1 Compiler Upfront Arena Exhaustion on Multi-Import Modules (`src/base.c`, `src/lex.c`, `src/parse.c`, `src/mono.c`, `src/check.c`)
- **Failure observed:** Compiling `examples/workloads/resp_db.rain` (459 lines importing `std.Sort` and `std.Fmt`) triggered `rainc internal error: upfront arena capacity exhausted` (exit `250`).
- **Root cause:** Every parsed `.rain` / `.raini` file permanently allocated a 5.0 MB `Token[RAIN_TOKEN_COUNT_MAX]` array plus 9.5 MB of full-capacity `StructDef[1024]` / `EnumDef[1024]` / `FnDef[1024]` tables (`14.5 MB` per file = `43.5 MB` for 1 main file + 2 std imports), leaving < 20.5 MB before `monomorphize_program` allocated another 19.0 MB (`64.5 MB > 64 MB` remaining after `RAIN_ENV_SCRATCH_BYTES = 32 MB`).
- **Fix:**
  1. Added `arena_carve_top` / `arena_release_top` in `src/base.c` (with paired assertions and zero-on-release invariant).
  2. Bounded `lex_source` allocation to `min(length_bytes + 2, RAIN_TOKEN_COUNT_MAX)` and trimmed `arena->offset_bytes` to exact `lx.token_count` right after lexing.
  3. Allocated `parse_decls` staging tables in a 16 MB top-of-arena scratch and compacted only the actual `prog->*_count` arrays into the main arena before releasing the scratch.
  4. Allocated `MonoCtx.gen_structs/enums/fns` in a 16 MB top-of-arena scratch and ran `monomorphize_program` before carving `RAIN_ENV_SCRATCH_BYTES`.
- **Result:** Peak persistent arena footprint for `resp_db.rain` + 2 `std` imports dropped from **64.5 MB (OOM)** to **~11.5 MB** inside the exact same 96 MB `RAIN_ARENA_CAP_BYTES` budget — enabling up to 32 multi-module imports cleanly.

### 1.2 Real Distributed Startup Deadlock Caught by VOPR on Seed 4 (`examples/workloads/resp_db.rain`)
- **Failure observed:** On the very first 100-seed VOPR smoke run, `rain sim` caught a real deadlock in **0.4 seconds** on seed `0x5241494e00000004` (`rc=99`, `"deadlock": true`, `"fired": [{"event": 1, "kind": "oom", "op": "set_new"}]`).
- **Root cause:** When `set_new` returned `err(2)` (injected OOM) during server startup, `run_server` unwound `kv` with zero leaks and exited early **without publishing a sentinel to `port_c`**, leaving the client fiber blocked forever in `when (read port_c) { if port_c == 0 { retry } yield port_c }`. Additionally, retrying full client sessions after mid-stream faults could double-consume the server's fixed accept slots.
- **Fix:** Always publish `port_c = -1` if `port_c == 0` when `run_server` exits, and retry only `tcp_connect_local` (never re-connecting after a stream was already accepted), pairing both sides with `tcp_set_timeout(..., 2000)`.
- **Result:** **5,000 / 5,000 parallel VOPR seeds** (`--jobs 8 --faults net,files,clock,oom,sched,crash --rate 15 --sanitize` + `RAIN_CHECK_LEAKS=1`) passed in ~12 seconds with **115,884 deterministic events observed**, **17,475 faults injected**, **0 deadlocks**, **0 ASan/UBSan violations**, and **0 leaked bytes**.

---

## 2. Head-to-Head Native Benchmarks (`Rain v0.4 --release` vs `clang -O3` vs `rustc -O`)

Measured on Apple Silicon (`Homebrew clang 18.1.8 -O3`, `rustc 1.98.1 -O`, median of 5 runs in `/tmp`, verifying identical checksums across all implementations):

| Benchmark | Workload & Verified Checksum | Rain v0.4 (`--release`) | C17 (`clang -O3`) | Rust (`rustc -O`) | Honest Analysis |
| --- | --- | --- | --- | --- | --- |
| **1. `Map(Int, Int)` Throughput** | 500k insert + 500k get + 250k backward-shift delete + 500k has (`1.75M` ops, checksum `446198416`) | **47.18 ms** (`27.0 ns/op`, `37.1M ops/s`) | — | **30.46 ms** (`17.4 ns/op`, `57.5M ops/s`) | **1.55× Rust SIMD `hashbrown` SwissTable** using portable scalar C17 Robin Hood + zero-tombstone backward-shift deletion + OS CSPRNG keyed hashing. |
| **2. Generic `Ord` Sort** | 200,000 pseudorandom 64-bit `Int`s (`Sort.sort_list[Int]`, checksum `822426420`) | **24.97 ms** (`125 ns/elem`) | **17.35 ms** (`libc qsort`) | **5.03 ms** (`sort_unstable` ipnsort) | Zero-vtable monomorphized `Ord.cmp` shellsort in `std/sort.rain` has zero recursion and zero allocation, ~1.44× C `qsort` and ~5× Rust `ipnsort` (good candidate for introsort/pdqsort in v0.5). |
| **3. Zero-Copy `wire(be)` + LUF** | 20,480,000 16-byte big-endian packets (`327.7 MB` scanned, checksum `392888320`) | **20.23 ms** (**1.01B pkts/s**, **16.2 GB/s**) | **12.34 ms** (`1.66B pkts/s`, `26.6 GB/s`) | **16.08 ms** (`1.27B pkts/s`, `20.4 GB/s`) | **1.26× Rust** and **1.64× raw C17 `-O3`** — over **1 billion packets/second** with 100% static bounds safety, zero `unsafe`, and zero runtime bounds checks. |

---

## 3. Blind v0.4 Agent Trial & Immediate Fixes

A blind subagent (`Role: "Blind v0.4 Agent"`) was restricted strictly to reading [`docs/REFERENCE.md`](../REFERENCE.md) (zero access to `src/`, `examples/`, `std/`, or `tests/`) and tasked with building a ~370-line persistent Metrics/Event Aggregator exercising custom `Eq`/`Hash`/`Ord` + user `trait Summarizable`, `Map(MetricKey, Int)` + `Set(MetricKey)`, `std.Sort` + `std.Fmt`, `wire(be)` + LUF zero-copy decoding, atomic `file_sync`/`file_rename` persistence, `isolate` panic unwinding, inline `test`, and 25-seed VOPR simulation (`files,oom,crash`).

### Trial Results
- **Compile attempts to first green build:** **4** (3 of the 4 errors were caused by stale/inaccurate signatures in `docs/REFERENCE.md`, NOT compiler bugs!).
- **Attempts to first green VOPR simulation:** **1** (`25/25` seeds, `156` events, `25` faults injected, `0` leaks on the very first run after compile!).
- **Zero compiler crashes, zero C codegen bugs, zero ASan/UBSan/leak errors.**

### Exact Findings & Immediate Fixes Applied in `v0.4d`
1. **3 doc-vs-code mismatches in `docs/REFERENCE.md` (FIXED):**
   - Corrected `map_remove(inout Map(K, V), read K) -> Result(V, Int)` (was erroneously documented as `-> Bool`).
   - Corrected `Sort.binary_search[T: Ord](xs: read List(T), needle: read T) -> Int` (was erroneously documented as `-> Result(Int, Int)`).
   - Replaced stale/underspecified `std.Fmt` export list with the exact full signatures of all 9 `pub fn`s in `std/fmt.rain` (`append_str`, `append_crlf`, `append_kv_line`, `resp_simple`, `resp_err`, `resp_int`, `resp_nil`, `resp_bulk`, `resp_bulk_slice`).
   - Clarified bare string literal `"..."` type (`Bytes`), `file_read_buf(path, max_bytes)` parameter meaning, canonical `wire_view` loop idiom, and `test` block effect/VOPR rules.
2. **Wuffs / LUF `raw[0 .. total]` subslice length propagation (`src/interval.c`, FIXED):**
   - `let total = buf_len(read raw); let sl = raw[0 .. total]; if end <= total { sl[off .. end] }` previously failed `R504` until re-binding `let total = slice_len(sl)`.
   - Fixed by recording `RF_VAR_LE_LEN(end_var, sl, 0)` on `0 .. end_var` subslices and adding transitive `RF_VAR_LE_VAR`/`RF_VAR_LT_VAR` closure in `has_var_le_len_off`.
3. **Concrete variable names & parameterized types in diagnostics (`src/interval.c`, `src/check.c`, FIXED):**
   - Upgraded `R504` index/subslice `fix_hint`s to emit actual variable names and container length functions (e.g. `guard with 'if start_pos >= 0 and start_pos <= end_pos and end_pos <= buf_len(mybuf)' before mybuf[start_pos .. end_pos]`) instead of placeholder `xs[a .. b]`.
   - Added `fmt_type_ref` in `src/check.c` so `R303` (`let/var` annotation & boolean op mismatches) and `R306` (`'try' requires Result(T, E), got Int`) report complete parameterized types (`Result(Int, Int)` instead of `Result`).
   - Improved `R402` hint to direct the caller to `check exported 'pub fn' declarations in module '<Mod>'`.

---

## 4. Deferred Candidates for Rain v0.5
1. **Stage-1 Self-Hosting Catch-Up (`stage1/rainc1.rain`):** Extend Stage-1 to compile v0.3–v0.4 features (generics, traits, `wire`, `Map`/`Set`, `isolate`).
2. **Faster `std.Sort` (`std/sort.rain`):** Upgrade shellsort to bounded non-recursive introsort/timsort to close the 5× gap to Rust's `ipnsort`.
3. **Ergonomic Trait Extensions:** `derive(Eq, Hash, Ord)` for plain `value` structs and multi-parameter traits (`trait From[T]`) if real workloads demand them.
