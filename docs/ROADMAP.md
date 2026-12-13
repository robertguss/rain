# Rain Roadmap

Execution proceeds in order, one verified slice at a time. No phase advances until every exit gate passes honestly with zero skipped checks. Rain follows unbounded pre-1.0 SemVer (`0.<minor>.<patch>` — `0.9` advances to `0.10`, `0.11`, …; `1.0.0` requires an explicit graduation gate per [`docs/CHARTER.md`](CHARTER.md#3-versioning-policy)).

---

## Phase 0 — Empirical Spike Lab *(Complete)*
- [x] Research archive covering 2024–2026 memory safety, concurrency/effects, fast compilation/caching, and `formal-papers`/`CSLib` ([`docs/research/`](research/)).
- [x] Spike 1: Variant A vs. Variant B checkers, 6 workloads, 22 safety tests, 8 zero-`sorry` Lean 4 theorems ([`spikes/01-memory-and-views/`](../spikes/01-memory-and-views/REPORT.md)).
- [x] Spike 2: BoC + lexical effects checker, 4 TLA+ TLC configs, 3 zero-`sorry` Lean 4 theorems, M3 Max native concurrency benchmark ([`spikes/02-concurrency-and-effects/`](../spikes/02-concurrency-and-effects/REPORT.md)).
- [x] Spike 3: Global content-addressed LRU cache + 20-module C17/Rust/Zig parity benchmarks ([`spikes/03-codegen-and-cache/`](../spikes/03-codegen-and-cache/REPORT.md)).
- [x] Spike 4: Unified prototype + blind fresh AI-agent trial with telemetry + `Handle` vs. `Slice` split ([`spikes/04-agent-convergence/`](../spikes/04-agent-convergence/REPORT.md)).

---

## Phase 1 — Foundation: Grammar, Hardened Formal Core & Stage-0 Vertical Slice *(Complete)*
- [x] Lock `docs/CHARTER.md`, `docs/ROADMAP.md`, and `docs/REFERENCE.md`.
- [x] **M1.1 — Unambiguous Bison LR(1) Grammar (`grammar/`):**
  - `grammar/rain.y` (`%define lr.type ielr`, `%expect 0`, 0 shift/reduce and 0 reduce/reduce conflicts), C17 lexer + driver compiled to `/tmp`, acceptance & rejection fixture suite covering all Rain v0.1 syntax (including rejecting comments) plus all `examples/*.rain`.
- [x] **M1.2 — Hardened Lean 4 Core + Anti-Cheating `KernelCheck` (`formal/`):**
  - `formal/RainCore.lean` proving region-depth safety, pointer-view vs. arena-handle soundness, wrong-arena impossibility, linear non-leak, `Panic`-free non-trapping, effect handler discharge, and unbounded BoC deadlock-freedom (`0 sorry`, constructive/`propext`).
  - `formal/kernel_check.py` enforcing `-DwarningAsError=true -DautoImplicit=false`, rejecting `sorryAx`/`unsafe`/`@[implemented_by]`/`@[csimp]`/`@[extern]`/`import all`, and checking locked theorem signatures against `formal/baseline.json` (plus automated `--test-tamper` checks).
- [x] **M1.3 — Stage-0 C17 Compiler Vertical Slice (`src/` + `tools/rain.py`):**
  - Zero-dependency C17 compiler (`rainc`) built with `-std=c17 -Wall -Wextra -Werror` and tested under ASan + UBSan into `/tmp` / global cache (**0 bytes** in repo).
  - Supports `rain check --json`, `rain build [--release]`, and `rain run` via the global content-addressed LRU cache (`~/.cache/rain`), compiling real `.rain` programs (owned/`value`/`linear` structs, exhaustive linear destructuring, `read`/`inout`/`take` aliasing checks, checked arithmetic, `Result`/`try`/`is_ok`/`unwrap_or`/`unwrap_err_or`, `if`/`else`, `while`, linear `with [var] ... close`, and `with Net, Alloc, Panic` / `handle` lexical effects) to native Apple Silicon / x86-64 executables. (Inferred regions/`Arena`/`Slice` land in Phase 2; native `Cown`/`when`/`scope` runtime lands in Phase 3.)
  - End-to-end test suite (`tests/run_all.py`) verifying grammar, Lean + `KernelCheck`, ASan/UBSan `rainc`, native dev & ThinLTO release execution of `examples/*.rain`, 24 positive/negative safety & JSON diagnostic cases, LRU eviction, zero-comment audit, and 0-byte workspace bloat.

---

## Phase 2 — Full Ownership, Arenas, `Slice(r)`, Checked Math & Multi-Module Cache *(Complete)*
- [x] **M2.0 — Rain TigerStyle Hygiene (`docs/STYLE.md` + `src/` refactor):**
  - Lock Rain TigerStyle (`<= 70`-line functions, `<= 100`-column lines, upfront `RainArena` bump allocation, bounded recursion `RAIN_MAX_AST_DEPTH`, paired assertions + `_Static_assert`, explicit widths, zero code comments) and enforce automatically in `tests/run_all.py`.
- [x] **M2.1 — Inferred Regions, `Bytes`/`Slice(r)`, `Arena(T)`/`Handle(T, r)` & Explicit Math:**
  - Call-site-inferred lexical regions (`[r]`, `read[r]`, `inout[r]`), interior pointer views (`Bytes`, `Slice(r)`, region-parameterized structs `struct View[r]`) blocking owner mutation/move while live, and arena handles (`Arena(T)`, `Handle(T, r)`) permitting `inout` arena mutation while statically blocking `take`, escape, and cross-arena `R109` misuse.
  - Native C17 runtime lowering for `Bytes`, `Slice(r)`, `Arena(T)` (bounded bump/slab with generation safety), `Handle(T, r)`, plus explicit division intent (`div_floor`, `div_ceil`, `div_exact`).
- [x] **M2.2 — Multi-Module Compilation, Interface-Hash Cache Cutoff & Inline Tests:**
  - Multi-module `module`/`import`/`pub` compilation with per-module interface-hash cutoff inside the global LRU cache, plus inline `test "..." { ... }` blocks and `rain test --json`.
- [x] **M2.3 — Lean 4 `cslib` & `PaperLib` Formal Expansion:**
  - Expanded `formal/RainCore.lean` with `TombstoneCell` separation algebra (`tombstone_sep_comm`, `stale_handle_fails_after_remove_and_reuse`), `ReductionSystem` small-step preservation & progress (`multistep_preserves_effect_safety`, `panic_free_multistep_progress`), and a computable reference checker oracle (`oracle_sound_and_complete`) — **12/12 locked theorems** verified under `formal/kernel_check.py --test-tamper`.

---

## Phase 3 — Native Concurrency Runtime (`Cown`, `when`, `scope`, Effects) & TLA+ Sync *(Complete)*
- [x] **M3.1 — Native `Cown(T)` & `when (a, b)` Runtime:** Adaptive spin-then-park canonical `Cown(T)` acquisition (zero recursion, zero post-init dynamic allocation via static bounded pools), static capture/duplicate/non-cown checks (`R601`/`R602`/`R603`/`R605`), and 8-thread 96,000-transfer TSan + ASan/UBSan conservation proof (`examples/boc_bank.rain`).
- [x] **M3.2 — Native Structured `scope { spawn ... }` Fork-Join Runtime:** Zero-heap stack-framed OS fork-join threads, static sibling capture-race & unlisted-capture rejection (`R604`), and pure-Rain 4-thread parallel BoC conservation verified under TSan + ASan/UBSan (`examples/boc_parallel.rain`).
- [x] **M3.3 — Lexical `Net` Effect Handlers, TLA+ TLC Sync & Lean Linearizability:** Native thread-local lexical `handle Net with Blocking / IoUring / MockNet` dispatch (real POSIX blocking sockets, macOS `kqueue`/`kevent` non-blocking I/O, and deterministic offline mock, inherited cleanly across `scope`/`spawn`, `examples/net_effects.rain`), synced TLA+ TLC verification (`formal/tla/RainCownRuntime.tla` — 0 deadlocks, canonical lock order, conservation, liveness), and Lean 4 `canonical_lock_order_acyclic` + `serialized_boc_transfers_linearizable` (**14/14 locked theorems**).

---

## Phase 4 — Audited C-ABI FFI, Capabilities & Systems Standard Library *(Complete)*
- [x] **M4.1 — Zero-Ambient-Authority OS Capability Layer:** First-class `Files`, `Clock`, `Env`, `Stdio`, and `Net` (including IPv4 loopback TCP) capabilities with lexical thread-local OS handlers (`OsFiles`, `OsClock`, `OsEnv`, `OsStdio`, `Blocking`/`IoUring`) and deterministic offline mocks (`MockFiles`, `MockClock`, `MockEnv`, `MockStdio`, `MockNet`) for hermetic `rain test` (`examples/os_capabilities.rain`).
- [x] **M4.2 — Audited C-ABI FFI Boundary:** Explicit `with Ffi` effect gating C-ABI `extern fn`, SHA-256-pinned native library manifest (`rain.ffi.json`) verified before static `.a` archiving & linking in global cache, `R502` static barrier blocking linear/region-borrowed types from crossing the C-ABI boundary, and tamper/unlisted-symbol rejection tests (`examples/ffi_demo/`).
- [x] **M4.3 — Agent-First Tooling (`rain format`, `rain diff`, `rain mcp`):** Canonical zero-comment Rain formatter (`tools/rain_format.py`, idempotent across all 13 examples), semantic `rain diff` capability/effect/FFI/public-API delta auditor (`tools/rain_diff.py`), and zero-dependency stdio JSON-RPC 2.0 MCP server (`tools/rain_mcp.py`, exposing `rain_check`, `rain_test`, `rain_diff`, `rain_format`).

---

## Phase 5 — Real-World Pressure Testing & Stage-1 Self-Hosting *(Complete)*
- [x] **M5.1 — Linear Systems Primitives & Real-World Workloads:** Added leak-proof linear `List(T)`, `ByteBuf`, `TcpListener`/`TcpStream`, `cown_read(c)` (`Free`-only snapshot), `Bytes`/`Slice` helpers, and CLI `args_*` (`with Env`); fixed escaped string literal length under ASan; shipped and TSan+ASan/UBSan verified a 4-shard concurrent BoC KV engine with linear WAL (`examples/workloads/kv_store.rain`) and a 5-thread concurrent HTTP/1.1 TCP server with zero-copy routing (`examples/workloads/http_server.rain`).
- [x] **M5.2 — Stage-1 Self-Hosted Rain Compiler (`stage1/rainc1.rain`) & Fixed-Point Parity:** Self-hosted Rain→C17 compiler written in 100% pure, zero-comment, panic-free, leak-proof Rain (also moved Stage-0 branch `Env` clones onto `RainArena` to eliminate ASan stack overflow on deep `else if` chains). Compiles `fibonacci.rain`, `panic_free_math.rain`, and `linear_ledger.rain` identically to Stage-0 under ASan/UBSan, enforces JSON diagnostics (`R001`, `R201`, `R203`, `R206`, `R303`, `R501`), parses cleanly under Bison IELR(1) and `rain format --check`, and achieves **bit-for-bit Stage-2 == Stage-3 fixed-point parity** (`sha256` identical) compiling itself under ASan/UBSan.
- [ ] *(Deferred)* Optional TPDE / Cranelift dev JIT runner for `< 20 ms` `rain test` loops.

---

## Phase 6 — Rain v0.2 Architecture & Production Foundations *(Complete)*
Backed by [`docs/research/05-v02-architecture-review.md`](research/05-v02-architecture-review.md):
- [x] **v0.2-0 — Charter Amendment & Comment Policy:** Allow single-form `//` line comments in the Rain language spec while shipping first-class `--forbid-comments` across `rainc`, `tools/rain.py`, and `rain format` (strictly enforced across this repo).
- [x] **v0.2a-1 — ABBA Deadlock Closure & Wuffs $O(n)$ Interval/Bounds Prover:**
  - Closed nested-`when`, `scope`-in-`when`, `cown_read`-in-`when`, blocking `Net`/`Files`/`Ffi`-in-`when`, and transitive call-graph ABBA deadlocks statically (`R606`).
  - Eliminated C signed overflow UB via a Wuffs-style $O(n)$ forward 128-bit interval & relational flow-fact prover (`src/interval.c`), proving zero-bounds-check `xs[i]` (`R504`) and loop/guarded arithmetic (`R503`), plus explicit wrapping `+%`/`-%`/`*%` and trapping `with Panic` runtime helpers (`examples/wuffs_bounds.rain`).
- [x] **v0.2a-2 — Stage-1-Proven Ergonomics:**
  - In-place field/index mutation (`st.pos = ...`, `st.pos += 1`, `st.pos +%= 1`, `xs[i] = v`, `buf[i] = 'H'`), data-carrying `enum` + exhaustive `match` (covering enums, `Result`, `Bool`, `Int` with `R312` exhaustiveness & `R203` linear-arm consistency), `()` unit literal, char literals (`' '`, `'\n'`), zero-UB bitwise ops (`&`, `|`, `^`, `<<`, `>>`, `~`), top-level `const`, `'static` zero-copy string slices (`str_slice("...")` -> `Slice(static)`), and flat linear-checked LIFO `defer` (`examples/ergonomics_v02.rain`).
- [x] **v0.2b-1 — Region-First Memory:**
  - Monotonic infallible `Arena(T)` indexing (`a[h]`, `a[h].f = v`, `a[h].f +%= 1` with zero `Result`/generation check, enforced monotonic vs. `arena_remove` via `R109`), removable generational `Pool(T)` + `PoolHandle(T, r)` with immediate ABA-safe slot reuse, $O(1)$ `freeze(take a)` -> `FrozenArena(T)` shareable read-only across `scope`/`spawn` (verified race-free under TSan + ASan/UBSan), local field-path disjointness (`inout p.a, inout p.b`), non-lexical last-use borrow release (`examples/region_memory_v02.rain`), and 2 new constructive Lean 4 locked theorems (`monotonic_arena_lookup_always_live`, `frozen_arena_read_preserves_state`; 16/16 total).
- [x] **v0.2b-2 — Scoped Cowns & Composable Concurrency:**
  - Stack-framed scoped `with cown name = init { ... } [close fn(take name)]` (eliminating the fixed 1024-slot leaking `abort()` pool for new workloads, enforcing non-escape via `R101`, and letting Cowns own linear `List`/`Arena`/`Pool`/`ByteBuf` with guaranteed cleanup).
  - Mode-annotated `when (read a, inout b)`, Guard-Before-Mutate `retry` (`R607`), multi-arm `when ... or when ...`, expression-valued `when` (`yield`), and zero-spin 64-bit monotonic `version` wait-ticket + Dekker `waiters` broadcast protocol (`examples/boc_retry_or.rain`).
  - Upgraded `formal/tla/RainCownRuntime.tla` modeling the real multi-arm `when`/`retry`/`version`/`waiters`/`waitMu` protocol (TLC verified: 480 states / 247 distinct, 0 deadlocks, 0 lost wakeups, `LockHierarchyDisjoint`, `EventuallyAllDone`) + constructive Lean 4 `version_bump_prevents_lost_wakeup` theorem (17/17 locked theorems) + upgraded `examples/workloads/kv_store.rain` (dynamic `List(KvEntry)` inside scoped Cowns) and `examples/workloads/http_server.rain` (zero-spin `when (read port_box) { if port_box.port == 0 { retry } yield port_box.port }`).
- [x] **v0.2c — Built-In Deterministic Simulation (`rain sim`):** Zero-overhead `-DRAIN_SIM_MODE` deterministic runtime (64-bit SplitMix64 PRNG, virtual monotonic clock with fault jumps, isolated VFS + `files`/`net`/`oom` fault injection, Fisher-Yates `spawn` launch permutation + `when` lock jitter, exact 64-bit seed + fault-mask replay, 1-minimal delta-debugging trace shrinker, and `rain_sim` MCP tool) verified across 100 fault-injected `examples/sim_kv_cluster.rain` seeds, 50 adversarial-schedule `kv_store.rain`/`boc_retry_or.rain` seeds, and automated bug-finding + shrinking to a 1-fault minimal reproducer.
- [x] **v0.2d — Full v0.2 Stage-1 Compiler Upgrade & Lean Differential Oracle Fuzzing:** Upgraded `stage1/rainc1.rain` to support and dogfood v0.2 Rain (`defer`, in-place field mutation & compound ops `st.pos = ...`/`st.tmp_id +%= 1`, `()` unit literals, char literals `'a'`/`'\n'`, and Wuffs-proved `src[i]`/`syms[i]` direct indexing) with bit-for-bit **Stage-2 == Stage-3** fixed-point parity under ASan/UBSan + Bison IELR(1) + `rain format --check`, and wired 200-program automated differential oracle fuzzing comparing `rainc check --json` against the kernel-proved Lean 4 `RainCore.checkEffectBool` oracle (`200/200` exact agreement).

---

## Phase 7 — Rain v0.3: Generics, Zero-Copy Wire Structs, VOPR Simulation & Fault Containment *(Complete)*
- [x] **v0.3a — Monomorphized Generics, Growable Containers, Wuffs Subslices & Storage-Width / `wire(le/be)` Structs:**
  - Monomorphized generic `struct Name[T]`, `enum Name[T]`, and `fn name[T]` (mixing type params `T` and region params `r` in `[...]`, plus optional `let x: Type = ...` / `var x: Type = ...` annotations and `Option(Int).None` / `Pair(Int, Bool) { ... }` explicit instantiation).
  - Auto-growing linear `List(T)` and `ByteBuf` (geometric 2x growth with bounded cap and simulated `oom` fault injection, plus `list_cap`/`list_clear`/`buf_cap`/`buf_clear`).
  - Wuffs-proved zero-bounds-check subslicing `xs[a .. b]` on `Slice(r)`, `Bytes`, and `ByteBuf` (`R504`, propagating exact `b - a` length facts and borrow regions).
  - Option 3 storage-only compact integer widths (`u8`, `u16`, `u32`, `i8`, `i16`, `i32`, `i64`) on both normal structs and packed endian-explicit `wire(le)` / `wire(be)` structs: expressions stay pure cast-free `Int`, reads seed exact Wuffs intervals, writes require Wuffs range proof (`R505`), plus zero-copy `WireView(T, r)` (`wire_view`, `wire_view_checked`, `wire_size`, `wire_append`, `wire_to_bytes`, `wire_decode`).
- [x] **v0.3b — VOPR-Grade Single-Token Deterministic Multi-Task Simulator (`-DRAIN_SIM_MODE`):**
  - Single-token cooperative lockstep scheduler over `scope`/`spawn` and `when`/`retry`/`or` eliminating OS thread-scheduler nondeterminism (100% bit-for-bit reproducible schedules across runs and instant deterministic deadlock detection).
  - In-memory simulated TCP network (`tcp_listen`/`accept`/`connect`/`send`/`recv`) with deterministic latency, message reordering, drops, POSIX-faithful listener-close backlog RST, and symmetric/asymmetric partitions (`sim_net_partition`, `sim_net_heal`).
  - Durable-vs-pending WAL VFS with `file_sync(read path)` and deterministic crash / power-loss / torn-write fault injection (`sim_crash_recover`, `--faults ...,crash`).
- [x] **v0.3c — Zero-GC Fault Containment (`isolate { ... }`):**
  - Lexical `isolate { ... yield val }` returning `Result(T, Int)` that discharges `with Panic`, enforces static isolation barriers (no outer `var`/field mutation, no outer `Arena` `freeze`, no `retry` inside `when`, no outer `Cown` acquisition/capture, no `scope`, no escaping region/linear return — `R608`, plus `R201` zero-leak proof across panic-capable ops and pending linear temporaries), unwinds all local `with`/`defer`/`with cown` resources and `when` locks in exact LIFO order on trap via a thread-local cleanup stack (0 bytes leaked under ASan/UBSan + `RAIN_CHECK_LEAKS=1`), plus diverging `panic(code)` and 5 constructive Lean 4 locked theorems (`22/22` total + `71/71` SHA-256-locked definitions) + expanded 250-program differential oracle.
- [x] **v0.3d — Multi-Node Raft-Lite Workload, Expanded Lean Oracle & Adversarial Verification:**
  - 3-node Raft-lite consensus cluster (`examples/workloads/raft_lite.rain`) combining monomorphized generics, compact `LogEntry` storage, `wire(be)` RPC/WAL framing, Wuffs subslices, scoped Cowns, contested multi-candidate elections, `Clock` monotonicity, `prev_log_term` log matching, simulated TCP partitions + split-brain minority write rejection + log conflict overwrite + torn-write WAL crashes + `oom` injection, and `isolate` packet sandboxing — verified across **1,000/1,000 deterministic `rain sim` seeds** (`44,512` injected faults / `298,008` events, `0` deadlocks, `0` election/log/WAL violations) plus TSan & ASan/UBSan.
  - Expanded Lean 4 kernel-checked oracle (`250/250` static + `28` dynamic incl. `isolate`) & `22/22` locked theorems + `71/71` SHA-256-locked definitions (`formal/RainCore.lean`, `formal/baseline.json`, `formal/kernel_check.py`), Stage-2 == Stage-3 fixed-point parity, and full TigerStyle/sanitizers verification.

---

## Phase 8 — Rain v0.4: Real Systems Completeness *(Complete)*
Backed by [`docs/research/08-v04-architecture-plan.md`](research/08-v04-architecture-plan.md) and [`docs/research/09-v04-pressure-test.md`](research/09-v04-pressure-test.md):
- [x] **v0.4a — Zero-Vtable Static Traits & PLDI 2025 Labeled Union-Find Wuffs:**
  - Unambiguous Bison IELR(1) grammar (`trait`, `impl`, `for`, `[T: Eq + Hash]`, dotted `import std.Sort` paths; 0 conflicts).
  - Static monomorphized traits (`Eq`, `Hash`, `Ord` + user traits, qualified `Trait.method(...)` dispatch, built-in impls for `Int`/`Bool`/`Bytes`/`Slice(r)`, decidable single-impl coherence & orphan rule `R315`, zero vtables).
  - PLDI 2025 Labeled Union-Find additive affine equality domain (`x = y + c`) in `src/interval.c` proving `let end = off + hdr_sz; buf[off .. end]` + `wire_view` in $O(n \cdot \alpha(n))$, plus constructive Lean 4 theorem #23 (`luf_path_compression_preserves_affine_diff`).
- [x] **v0.4b — Linear Zero-GC `Map(K, V)` & `Set(K)` (Robin Hood + Backward-Shift Deletion):**
  - Portable C17 Robin Hood open addressing with zero tombstones (backward-shift deletion), 87.5% load factor, geometric 2x growth with `RAIN_SIM_OOM` fault injection, OS CSPRNG / VOPR-seed deterministic keyed hashing, `K: Eq + Hash` trait bounds, and `defer`/`with`/`with cown` integration, plus constructive Lean 4 theorem #24 (`robin_hood_backshift_preserves_lookup`).
- [x] **v0.4c — Unlimited `ByteBuf` I/O, Real `kqueue`/`epoll` Uncolored Reactor, `rain.toml` + `std/` & Parallel VOPR:**
  - Unlimited `tcp_recv_buf(read s, inout buf, max)` + `tcp_set_timeout(read s, ms)`, atomic `file_rename`/`file_remove`/`file_append_buf`/`file_exists` (OS + sim VFS with `--faults files,crash`), real non-blocking `kqueue` (macOS) / `epoll` (Linux) reactor behind `handle Net with IoUring`, minimal `rain.toml` + `std/` modules (`std/sort.rain`, `std/fmt.rain`), `sim_is_active() -> Bool`, rich `rain test --json` (`line`/`expected`/`actual`), parallel `rain sim --jobs N`, plus constructive Lean 4 theorem #25 (`atomic_rename_preserves_durable_snapshot`).
- [x] **v0.4d — Persistent RESP/KV Server, 5,000-Seed Parallel VOPR Hammer, Benchmarks & Blind Trial:**
  - Multi-client Redis-protocol (RESP) persistent KV server (`examples/workloads/resp_db.rain`) combining `std.Sort`/`std.Fmt`, `Map(Bytes, Bytes)`/`Set(Bytes)`, streaming `tcp_recv_buf` (>1 KB bulk strings), `handle Net with IoUring`, `wire(be)` + PLDI 2025 LUF WAL replay + atomic `file_rename` compaction, `isolate` untrusted RESP parser, **5,000/5,000 parallel VOPR seeds** (`115,884` events / `17,475` faults, 0 deadlocks, 0 leaks) + TSan + ASan/UBSan.
  - Compiler arena scratch-compaction (`arena_carve_top`/`arena_release_top`), head-to-head Rain vs C17/Rust benchmarks, Blind v0.4 Agent trial (`docs/research/09-v04-pressure-test.md`), LUF `raw[0 .. total]` subslice propagation, and concrete parameterized diagnostics.

---

## Phase 9 — Rain v0.5: Memory-Dense Strings, Structural Loops, Deterministic Floats, `derive`, Streaming I/O & Core Stdlib *(Complete)*
Backed by [`docs/research/10-v05-architecture-plan.md`](research/10-v05-architecture-plan.md) and [`docs/research/11-v05-pressure-test.md`](research/11-v05-pressure-test.md):
- [x] **v0.5a — 32B SSO Auto-Reclaimed `Owned` `Bytes` + Structural `for` & Linear-Safe `break`/`continue`:**
  - Replaced fixed 1,028-byte `Rain_Bytes` with a 32-byte inline/heap SSO representation (`<= 23` bytes inline, zero heap allocations; `> 23` bytes auto-growing heap with `RAIN_SIM_OOM` fault injection and automatic LIFO drop on scope exit, overwrite, `return`, `try`, `break`/`continue`, and `isolate` unwind), while retaining linear `ByteBuf` for streaming I/O.
  - Added structural `for i in a .. b` (seeding Wuffs `a <= i < b` and `i < len(xs)`) and `for [i,] x in [read] xs` over `Slice(r)`/`Bytes`/`ByteBuf`/`List(T)` (excluding unordered `Map`/`Set` for VOPR determinism) plus linear-safe `break`/`continue` (`R201`/`R208`/`R605`/`R608`), verified by Lean 4 theorems #26 (`sso_move_drop_zero_leak`) & #27 (`loop_break_preserves_lifo_cleanup`).
- [x] **v0.5b — Deterministic IEEE-754 `Float64`, `f32`/`f64` Storage/Wire Widths & Compiler-Intrinsic `derive(Eq, Hash, Ord)`:**
  - Added deterministic IEEE-754 binary64 `Float64` (`#pragma STDC FP_CONTRACT OFF` + `-ffp-contract=off`, canonical quiet NaN `0x7ff8000000000000`, UB-free `float_to_int -> Result(Int, Int)`, explicit `float_fma`/`float_sqrt`/`float_min`/`float_max`, canonical `totalOrder` `Eq`/`Hash`/`Ord`) and compact `f32`/`f64` fields on `struct`/`wire(le/be) struct`.
  - Added Bison IELR(1) `%expect 0` prefix `derive(Eq, Hash, Ord)` generating zero-copy C17 trait impls for structs, value structs, wire structs, enums, and generic structs/enums (respecting `R315` coherence, `.raini` export, `rain format`, and `rain diff`), verified by Lean 4 theorem #28 (`float_total_order_sound`, `28/28` locked theorems + `110/110` SHA-256-locked definitions).
- [x] **v0.5c — Streaming Linear `File` & `UdpSocket`, Pure-Rain `std/{utf8,crypto,json,sort}` (Introsort), `#line` DWARF & Dual-OS CI:**
  - Added streaming linear `File` (`file_open`/`file_read_chunk`/`file_write_chunk`/`file_seek`/`file_size`/`file_sync_fd`/`file_close`) and `UdpSocket` + `Free` `UdpPacket` (`udp_bind`/`udp_local_port`/`udp_send_to`/`udp_recv_from_buf`/`udp_set_timeout`/`udp_close`) over both OS (`kqueue`/`epoll` under `IoUring`, POSIX fds) and VOPR simulation (`net,files,clock,oom,sched,crash`).
  - Shipped pure-Rain `std/utf8.rain` (strict RFC 3629), `std/crypto.rain` (FIPS 180-4 SHA-256 + RFC 2104 HMAC-SHA256 + `ct_eq`), `std/json.rain` (linear arena-backed RFC 8259 parser/encoder), and upgraded `std/sort.rain` to self-contained zero-allocation non-recursive Introsort.
  - Added C17 `#line` DWARF source mapping (`--emit-lines` + `-g` verified via `dwarfdump`/`readelf`) and `.github/workflows/ci.yml` (`ubuntu-latest` + `macos-latest`).
- [x] **v0.5d — Telemetry Ingestion Node Capstone, 5,000-Seed Parallel VOPR Hammer, Benchmarks & Blind v0.5 Trial:**
  - Built `examples/workloads/telemetry_node.rain` exercising every v0.5 feature end-to-end and verified across **5,000/5,000 parallel VOPR seeds** (`68,353` events, `10,174` faults, `0` leaks, `0` deadlocks) + TSan + ASan/UBSan.
  - Verified head-to-head benchmarks (`Map(Bytes, Bytes)` `10.81 MiB` peak RSS vs Rust `9.64 MiB`; `std.Sort` Introsort `14.97 ms` beating C17 `qsort` at `19.50 ms`; `wire(be)` `f32`/`f64` scan `341M frames/s` / `6.67 GB/s`), completed the Blind v0.5 Agent Trial (`docs/research/11-v05-pressure-test.md`), and landed immediate `docs/REFERENCE.md` + diagnostic column/hint fixes.

---

## Phase 10 — Rain v0.6: Closures, Full Capability-Safe OS, HTTP/Math Stdlib & IDE/Package Ecosystem *(Complete)*
Backed by [`docs/research/12-v06-architecture-plan.md`](research/12-v06-architecture-plan.md) and [`docs/research/13-v06-pressure-test.md`](research/13-v06-pressure-test.md):
- [x] **v0.6a — Second-Class Non-Escaping Closures & Effekt Contextual Capabilities:**
  - Unambiguous Bison IELR(1) `%expect 0` closure syntax (`|x, y| { ... }`), immutable local `let` bindings for closures, and `fn(Int, Int) -> Int` parameter types (`R105` on closure escape), with zero heap allocation (stack-framed capture structs), automatic borrow/linear/aliasing/NLL checking of captures, Effekt contextual effect polymorphism (callees cannot store or spawn closures, so closure bodies transparently inherit caller effects while respecting `when`/`isolate` barriers `R606`/`R608`), `Sort.sort_by`, `examples/v06a_closures.rain`, and constructive Lean 4 theorem #29 (`non_escaping_closure_frame_sound`).
- [x] **v0.6b — Capability-Safe Production OS Layer (`Net`+DNS, `UnixSocket`, CWE-22 `Dir`, `Entropy`, `Process`, `Clock`/`Stdio`):**
  - Added remote IPv4/IPv6 TCP/UDP & DNS (`tcp_listen_addr`, `tcp_connect`, `udp_bind_addr`, `udp_send_to_addr`, `dns_resolve`, `sim_dns_register`), `UnixListener`/`UnixStream`, capability-scoped `Dir` (`dir_open`/`dir_open_file`/`dir_stat`/`dir_list_dir`/`dir_create_sub`/`dir_close` with runtime rejection of `..`, absolute paths, and symlink traversal in relative operations, returning `err(3)`), `Entropy` (`OsEntropy`/`MockEntropy`), `Process` (`OsProcess` via `posix_spawnp` + `poll`, `MockProcess`), `clock_wall_ms`/`clock_sleep_ms`, `stdio_read_line`/`stdio_mock_push_input`, full VOPR simulation across all primitives, `examples/v06b_os_caps.rain`, and constructive Lean 4 theorem #30 (`dir_cap_path_confinement`).
- [x] **v0.6c — Boundary-Canonicalized `Float64` Fast-Path & Pure-Rain `std/{math,path,cli,http}`:**
  - Moved `Float64` canonical quiet-NaN normalization from per-op arithmetic to observation boundaries (`float_to_bits`, `wire_append` `f32`/`f64`, `float_min`/`max`, `float_eq`/`ord`/`hash`, `print_float`/`buf_append_float`), closing the v0.5 `1.70×` hot-loop gap to `~0.95×` C17 `-O3 -flto=thin -ffp-contract=off` with bit-identical IEEE-754 results and constructive Lean 4 theorem #31 (`float_boundary_canon_equiv`, **`31/31` locked theorems + `128/128` SHA-256-locked definitions**).
  - Shipped pure-Rain `std/math.rain` (bit-deterministic `exp`/`log`/`sin`/`cos`/`atan`/`pow`), `std/path.rain` (CWE-22-safe path normalization & join), `std/cli.rain` (zero-alloc CLI flag/arg parser), and `std/http.rain` (zero-copy `HttpReqView[r]`/`HttpResView[r]`, strict RFC 9112 §6.3 anti-smuggling, chunked transfer-encoding, keep-alive `Http.serve`/`Http.serve_conn` with `isolate` bad-request containment, and `Http.request` client), plus `examples/v06c_std_http_math.rain`.
- [x] **v0.6d — `rainc inspect`, `rain lsp`, `rain.lock`, `http_gateway` 5,000-Seed VOPR Capstone, Benchmarks & Blind v0.6 Trial:**
  - Added zero-codegen `rainc inspect --json FILE` (`src/inspect.c`) and zero-dependency stdio JSON-RPC 2.0 `rain lsp` (`tools/rain_lsp.py`) supporting unsaved-buffer diagnostics, hover, go-to-definition, document symbols, and formatting.
  - Added `rain lock` (`tools/rain_pkg.py`) supporting `{ path = "..." }` and pinned `{ git = "...", rev = "<40-hex>" }` dependencies cached under `$RAIN_CACHE_DIR/pkgs/` (0 repo bloat) with strict canonical SHA-256 tree-hash tamper verification.
  - Built `examples/workloads/http_gateway.rain` (production HTTP/1.1 API Gateway & CWE-22 static file server with DNS upstream proxy, RFC 9112 smuggling containment, `UnixSocket` admin IPC, `Entropy` request IDs, `std.Math` EWMA scoring, `Sort.sort_by` closure leaderboard, `Cown(GatewayStats)`, and synced audit-record readback after simulated recovery) verified across **32/32 fault-free** and **5,000/5,000 fault-injected parallel VOPR seeds** (see the [verification report](research/13-v06-pressure-test.md)) + TSan + ASan/UBSan, head-to-head benchmarks, and the Blind v0.6 Agent trial (`docs/research/13-v06-pressure-test.md`).

---

## Phase 11 — Rain v0.7 *(Complete)*

The [architecture plan](research/14-v07-architecture-plan.md) records the design decisions. The [pressure-test report](research/15-v07-pressure-test.md) records measured results. [PR #6](https://github.com/robertguss/rain/pull/6) merged at `ab0fd7c` with green Ubuntu x86-64 and macOS Apple Silicon verification for v0.7.

- [x] Dynamic scoped spawn with linear capture transfer and guarded M:N fibers under `IoUring`, plus deterministic simulation, Lean theorem #32, and the fiber scheduler TLC model.
- [x] Direct-call specialization for statically known callbacks, comparator-based search and sortedness checks, and Lean theorem #33.
- [x] Lexical Signal capability, audited FFI system-library declarations, the OpenSSL 3 TLS 1.3 kit, and Lean theorem #34.
- [x] URL, Base64, and structured logging modules, cross-file language-server navigation, and the edge proxy workload.
- [x] Comparator sorting reached the 4–6 ms benchmark target with a 6 ms median for 200,000 elements.

---

## Phase 12 — Rain v0.8 *(Complete)*

Backed by the locked macro roadmap in [`docs/research/16-v08-architecture-plan.md`](research/16-v08-architecture-plan.md):

- [x] **v0.8-0 (Phase 0 — Truth, Hygiene, Fast CI & FFI Determinism):**
  - Automatic `MXCSR`/`x87cw` (x86-64), `FPCR` (AArch64), and `<fenv.h>` (fallback) save/restore guard around every `extern fn ... with Ffi` call (zero overhead on non-FFI calls), verified by a SHA-256-pinned C FFI rounding/FTZ corruption regression test.
  - Hard removal of the vestigial leaking `cown_new` global 1,024-slot pool (`g_rain_cown_pool_*`), migrating all examples (including pure-Rain 8-thread scoped `boc_bank.rain`) and tests to scoped `with cown` and rejecting `cown_new(...)` with `R308` + targeted hint.
  - Fast vs. Full CI verification tier split (`tests/run_all.py --tier fast|full`, defaulting to `full`), scaling only the 5 heavy VOPR soaks to 100-seed smokes on PRs with zero skipped safety/formal/sanitizer/TSan checks, plus nightly scheduled full soaks in `.github/workflows/ci.yml`.
  - Documentation truth sync across `README.md`, `docs/REFERENCE.md`, `docs/ROADMAP.md`, and `docs/research/15-v07-pressure-test.md`.
- [x] **v0.8a (Phase 1 — Real M:N Fiber Scalability, Async DNS & Bulk `inout ByteBuf` FFI):**
  - Overhauled the M:N fiber scheduler (`src/emit_fiber.c`) with an `O(1)` FD-indexed watch table, binary min-heap timers, batched reactor polling, targeted idle/cown/join wakeups, N-core work-stealing (`1..64` workers), `SOMAXCONN` listen backlogs, and a leak-free chunked fiber slab supporting 10,000+ simultaneous live fibers (reducing fiber binary BSS by `11×–20×`, down from `2.83–2.96 MiB` to `143–276 KiB`, and reaching `7,781.9 conn/s` at `5,000` simultaneous live loopback connections).
  - Updated `formal/tla/RainFiberScheduler.tla` and `formal/tla/check_tla.py` for targeted wakeups, work-stealing, and Dekker idle rechecks (`82,062` distinct states, `0` errors, dual negative ablations).
  - Added non-blocking async DNS offloading (`src/emit_v06.c`) via a bounded 4-thread helper pool waking fibers through non-blocking completion pipes (`rain_fiber_wait_fd`).
  - Added audited `inout ByteBuf` FFI buffer output (`R502`, bounds-checked `*out_len <= cap` abort guard, `MXCSR`/`FPCR` preservation) and rewrote `examples/tls_kit` to bulk `rain_tls_native_read_plain` / `rain_tls_native_drain_wire` (`17.4×` faster 16 MiB loopback TLS 1.3 throughput: `70.8 -> 1,230.8 MiB/s`, `-16.2 MiB` peak RSS at 1,050 connections).
  - Upgraded `examples/workloads/edge_proxy.rain` to persistent HTTP/1.1 keep-alive over TLS 1.3 (`7,741.8 req/s` across 16 persistent connections; `5,000/5,000` VOPR seeds, `497,757` events, `74,444` faults) and recorded full measurements in [`docs/research/17-v08-phase1-results.md`](research/17-v08-phase1-results.md).
- [x] **v0.8b (Phase 2 — Arena-Grown Compiler Scaling, Typed `std/` + `Tls` Error Enums & Lean 4 Wuffs/LUF Proof Certificates):**
  - Replaced fixed 64–512-entry compiler table caps (`Env`, block statements, match arms, `MonoItem`, `DiagList`, `Program` tables, `IState`/LUF, `ClosureLoans`, `ModSet`, `TypeCollector`) with upfront-arena `arena_grow_array` tables (`256 MiB` arena, `64 MiB` scratch, `65,536` table hard cap, `1,048,576` token hard cap), verified in `tests/pr8_phase2_scale.py` (`260` locals, `104` match arms, `420` monos, `190` distinct `Result`s, `1,260` decls under ASan/UBSan; `1x -> 8x` scaling `44.5 ms -> 186.4 ms`, `4.19× <= 20.0×`).
  - Added linear-safe zero-alloc `map_err(res: Result(T, E1), f: fn(E1) -> E2) -> Result(T, E2)` (supporting `Free`, `Owned`, and `Linear` `T`, untyped closure inference, Effekt contextual capabilities, and `R105`/`R107`/`R201`/`R203`/`R501`/`R606`) and migrated 100% of fallible `std/` (`10/10` modules, `101/101` signatures, `0` remaining `Result(..., Int)` enforced by CI) plus `examples/tls_kit/tls.rain` to 11 zero-cost `Free` `derive(Eq)` error enums.
  - Added `rain check --emit-certs OUT.json` emitting structured JSON certificates across `arith_safe`, `width_fits`, `index_bounds`, and `subslice_bounds` (with concrete directed `luf_edges`), proved 3 new constructive Lean 4 theorems (`#35`–`#37`, **`37/37` locked theorems + `187/187` locked definitions + `17` tamper checks**), and bridged emitted certificates to `RainCore.WuffsCert.check` via `formal/check_certs.py` & `tests/pr8_phase2_certs.py` (`184/184` corpus certs verified + multi-hop LUF + 8 negative JSON tamper rejections; documented in [`docs/research/18-v08-phase2-results.md`](research/18-v08-phase2-results.md)).
- [x] **v0.8c (Phase 3 — Installable `rain` CLI & Packaging, `RepairSafety` Harness & Blind v0.8 Trial):**
  - Shipped a relocatable POSIX `rain` launcher (`bin/rain`), reproducible prefix installer (`tools/install_prefix.py` compiling `-O3` `libexec/rain/rainc` and installing `share/rain/{tools,std,src}` with `RAIN_HOME` override and instant prebuilt startup + transparent `--sanitize` cache fallback), new `rain version`, `rain init`/`new` (`tools/rain_init.py`), zero-codegen `rain doc` (`tools/rain_doc.py` verified across all 12 `std/` modules), and Homebrew formula (`packaging/homebrew/rain.rb`), verified out-of-repo in `tests/pr8_phase3_cli.py` with 0 prefix/repo bloat.
  - Shipped `tests/pr8_phase3_repair.py` verifying **`18/18` diagnostic `fix_hint` repairs across `14` codes** (`R002`, `R105`, `R201`, `R206`, `R305`, `R306`, `R307`, `R309`, `R501`, `R503`, `R504`, `R505`, `R604`, `R606`) after tightening `R305` (struct field list), `R306` (`map_err` + concrete error types), `R309` (callee name & counts), `R501` (`Signal`), `R503` (struct-field `let` binding hint), and `R504` (`read` mode on `list_len`/`buf_len`/`bytes_len`).
  - Completed the fresh Blind v0.8 Agent trial (`319`-line `mini_gateway` passing `16/16` Lean-verified Wuffs/LUF certs, `2/2` ASan/UBSan tests, and `25/25` fault-injected VOPR seeds), landed immediate `docs/REFERENCE.md` + diagnostic fixes, and published the consolidated v0.8 report + v0.9 Stage-1 recommendation in [`docs/research/19-v08-pressure-test.md`](research/19-v08-pressure-test.md).

---

## Phase 13 — Rain v0.9 *(Active)*

Backed by the locked macro roadmap in [`docs/research/20-v09-architecture-plan.md`](research/20-v09-architecture-plan.md):

- [x] **v0.9-0 (Phase 0 — Shared Audited C17 Runtime Extraction):**
  - Extracted ~6,200 LOC of static `fprintf`-escaped C17 runtime out of `src/emit_{rt,fiber,fiber_context,sim,cap,sys,v06,signal,map}.c` into 11 zero-comment, Rain TigerStyle-audited files under `runtime/` (`rain_rt.h`, `rain_rt_internal.h`, and 9 acyclic archive units `rain_rt_{core,cown,fiber_ctx,fiber,sim,cap,sys,v06,signal}.c`), deleting the 7 obsolete static-string emitter files from `src/` and shrinking `examples/fibonacci.rain` emitted C from `6,289` to `90` lines (`-98.6%`).
  - Wired content-addressed `librain_rt-<hash>.a` compilation/caching in `tools/rain.py`, prebuilt `libexec/rain/librain_rt_{dev,rel}.a` in `tools/install_prefix.py`, OS-header isolation in `rain_rt_internal.h`, non-sanitizer linker dead-stripping (`--gc-sections` / `-dead_strip`), and multi-module-scoped ThinLTO (`len(order) > 1`).
  - Verified full `RAIN_TEST_TIER=fast` suite (all examples, 37/37 Lean 4 proofs, TLA+ TLC, TSan/ASan/UBSan/VOPR, Stage-1 self-hosting, relocatable prefix CLI, `1,216` C functions passing TigerStyle, 0 comments, 0 repo bloat) and measured 5-workload cold release compile speedup (`503.1 ms -> 323.7 ms`, `-35.7%` average; `tcp_1000` `707.6 ms -> 236.3 ms`, `-66.6%` / `3.0×`; `fibonacci --release` `16.0 KiB`).
- [x] **Immediate patch (0.8.2-dev)** — [Behavioral checks and dependency order](research/v09-implementation.md). Track acknowledged replay facts, run missing and incorrect value controls, test both R505 repair policies and require arithmetic agreement separately from the generated-C fixed point.
- [ ] **v0.9a (Phase 1 — Rust-Parity Container Hot Paths):** Single-probe `Map`/`Set` with 8-bit `h2` control tags + zero-copy borrowed `Slice(r)` lookups (`map_has_slice`, `map_get_slice`, `map_get_view`, `set_has_slice`) + Lean 4 theorem `#38`, paired with branchless BlockQuicksort / pdqsort partitioning in `std/sort.rain`.
  - Implemented the scalar tagged table, four borrowed lookup operations, theorem 38, monotone sort paths, median-of-nine pivots and a bounded insertion pass after partitioning. [Measurements and remaining gates](research/v09-implementation.md#phase-1-evidence-on-2026-12-12) keep this milestone open.
- [x] **v0.9b (Phase 2 — Modular Stage-1 Frontend Parity for `std/`):** Replace monolithic `stage1/rainc1.rain` with modular multi-file `stage1/` supporting sequential Rain plus the callbacks, `map_err`, effects and `isolate` needed by current `std/` over shared `librain_rt.a`, passing inline tests for all `12/12` `std/*.rain` modules identically to Stage-0.
  - Stage-1 now has separate modules for [lexing](../stage1/lex.rain), [resolution](../stage1/resolve.rain), [borrow checking](../stage1/borrow.rain), [numeric operations](../stage1/numeric.rain), [index checks](../stage1/indexing.rain), [ownership](../stage1/ownership.rain), [callbacks](../stage1/callbacks.rain), [isolation](../stage1/isolation.rain) and [network operations](../stage1/network.rain). Stage-2 and Stage-3 produce identical C. Stage-1 and Stage-2 pass the unmodified tests for **12 of 12** standard library modules against the shared runtime under sanitizers and leak checks. The [Http tests](research/v09-implementation.md#http-and-tcp) also exercise loopback requests, handler captures and socket cleanup on panic. [Bootstrap instructions](research/v09-implementation.md#modular-bootstrap-and-codecs) list the explicit dependencies.
- [ ] **v0.9c (Phase 3 — Full `v0.8` Stage-1 Self-Hosting Fixed Point & Pressure Test):** Complete `v0.6`–`v0.8` frontend parity in `stage1/`, verify bit-for-bit `Stage-2 == Stage-3` SHA-256 self-hosting under ASan/UBSan + leak check, run Blind `v0.9` Agent Trial, and publish `docs/research/21-v09-pressure-test.md`.
  - [Phase 3 example coverage](research/v09-implementation.md#phase-3-example-coverage) includes the v0.7b closure benchmark with independent checksum tests and the five-handler OS capabilities test. Next up are by-value callback parameters, explicit callback effects and closure lifetimes in [v0.6a](../examples/v06a_closures.rain).
