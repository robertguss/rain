# Rain Strategic Roadmap — General-Purpose Systems Language

This document defines the multi-phase strategic roadmap for evolving Rain (`0.13.0`, post-`v0.12.0`) into a **daily-driver general-purpose systems programming language on macOS (Apple Silicon) and Linux (plus portable WebAssembly/WASI)**—the default choice over Rust for CLIs, parsers, compilers, storage engines, concurrent network services, web backends, embedded C-interop libraries, and deterministic sandboxed modules.

**Scope principle:** Every milestone below adds general-purpose language, compiler, runtime, interop, or standard-library primitives. Never add single-app hacks to `rainc` or `runtime/`.

**Execution rule (extending [`docs/ROADMAP.md`](ROADMAP.md)):** Each sub-phase receives its own deep-dive `/plan` before implementation. No sub-phase closes until:
1. Automated positive and negative tests pass under ASan/UBSan/TSan and `RAIN_CHECK_LEAKS=1`.
2. TigerStyle (`<= 70`-line C functions, `<= 100` cols, `0` comments, `0` repo bloat) and GNU Bison 3.8+ IELR(1) `%expect 0` differential parse parity pass.
3. Hardened Lean `v4.36.0` (`formal/kernel_check.py --test-tamper`, **additive-only new theorems** preserving all `38` SHA-256-locked theorems in `formal/baseline.json` unless explicit human sign-off updates the baseline), multi-module `--emit-certs` (`R902`), and TLA+ TLC gates pass.
4. **Warm-cache incremental compile latency stays `<= 300 ms`** as measured by [`benchmarks/run_benchmarks.py`](../benchmarks/run_benchmarks.py).
5. Living docs (`README.md`, `AGENTS.md`, `docs/CHARTER.md`, `docs/REFERENCE.md`, `docs/THREAT_MODEL.md`, `docs/ROADMAP.md`, `docs/STRATEGIC_ROADMAP.md`) are synced to code truth.

---

## 1. North Star & Guardrails

### North Star

Deliver **Rust-class memory safety and C-class native performance** with **Go-class compile loops (~150–300 ms warm incremental edits), zero repository build bloat, uncolored concurrency, explicit capabilities, and deterministic fault simulation (`rain sim`)** across macOS, Linux, and WASI systems workloads.

### Non-Negotiable Guardrails (Do Not Recreate Rust's Pain Points)

As Rain grows in generality, protect the invariants that make it faster and clearer than Rust:

1. **Zero procedural macros and zero `build.rs`.** Keep compile-time code generation restricted to fast, deterministic compiler intrinsics (`derive(...)`) and declarative, SHA-256-pinned manifests (`rain.toml`, `rain.lock`, `rain.ffi.json`).
2. **Zero `async`/`await` function coloring.** Keep uncolored M:N cooperative fibers (`scope`/`spawn` + `Evented` `epoll`/`kqueue`) and lexical capability handlers.
3. **Zero call-site lifetime graphs.** Keep flat call-site parameter modes (`read`, `inout`, `take`), signature-only lexical regions (`[r]`), and region-branded `Arena`/`Pool` handle indexing.
4. **Zero repository build bloat.** Keep all compiler objects, archives, `.raini` interfaces, and binaries inside `$RAIN_CACHE_DIR` (`~/.cache/rain`) with interface-hash cutoffs.
5. **Keep VOPR (`rain sim`), lexical effects, and audited FFI first-class.** Fast builds alone compete with Zig and Go; fast builds plus compile-time memory safety plus deterministic fault simulation is Rain's durable differentiator.
6. **Keep C17 Stage-0 `rainc` compact and zero-dependency** per [`docs/ROADMAP.md`](ROADMAP.md) Phase 4 until external dogfooding stabilizes the general-purpose language surface.

---

## 2. Charter Evolutions Requiring Explicit Sign-Off

Per [`AGENTS.md`](../AGENTS.md), locked [`docs/CHARTER.md`](CHARTER.md) and [`docs/ROADMAP.md`](ROADMAP.md) decisions require explicit human approval before code changes land. Only **one** committed milestone in this roadmap alters a locked `v0.12.0` Charter pillar (while risky TCB/platform expansions are explicitly deferred in [§6](#6-deferred-post-adoption-horizons-non-committed)):

| Sub-Phase | Original `v0.12.0` Contract ([`docs/CHARTER.md`](CHARTER.md) Pillar 2) | Approved Evolution (Signed Off & Landed in Phase 1A) |
| :--- | :--- | :--- |
| **Phase 1A (Landed)** | Pure heap containers (`List`, `Map`, `Set`, `ByteBuf`, `Arena`, `FrozenArena`, `Pool`) were `Linear` (manual `with ... close` / `defer`, rejected inside containers via `R303`). | Reclassified value-oriented heap containers (`List`, `Map`, `Set`, `ByteBuf`) as **move-only `Owned`** (deterministic compiler-emitted LIFO `rain_drop_<T>`, nestable without implicit deep-cloning). Kept handle-anchoring `Arena`, `FrozenArena`, and `Pool` **forbidden inside dynamic containers** (`R303`, preserving static `R109`/`R106` region safety), and reserved `Linear` strictly for handle-anchoring/side-effectful obligations (`Arena`, `FrozenArena`, `Pool`, `File`, `Dir`, sockets, user `linear struct`s). |

---

## 3. Baseline Reality (`0.13.0` / Post-`v0.12.0`)

What Rain already has:
- Flat call-site borrow modes (`read`/`inout`/`take`), inferred lexical regions (`[r]`), intra-iteration NLL view release, value-producing `if`/`else` and `match`/`match read` (`yield`) expressions with Wuffs interval joins, `.rodata` `const` and stack fixed-size arrays (`[T; N]` with zero-copy `[u8; N]` slicing and LIFO `Owned` drop), unified `i64 == Int` & `f64 == Float64`, first-class exact-width `Free` scalars (`u8..u64`, `i8..i32`, `f32` with `0x7fc00000` quiet-NaN canonicalization, bidirectional contextual literals, and `T(x)`/`cast_checked`/`truncate` conversions), effect/sync-safe non-capturing `Free` `fn(...) -> Ret [with E1 + E2]` pointers (with cross-module `.raini` `FnEscape_<hex>` `R105` non-escaping stack closure enforcement), 128-bit saturating `__int128` Wuffs/LUF proof certificates, move-only auto-dropped nestable `Owned` containers (`Bytes`/`ByteBuf`/`List` up to `INT32_MAX` `2,147,483,647`, `Map`/`Set` up to `2^30` slots / `939,524,096` items) with $O(1)$ `map_put(..., take v)`, single-probe `map_with`/`map_modify`, in-place `read`/`inout` `List`/`Arena`/`[T; N]` indexing, and dynamically grown `Rain_Unwind`, rooted struct-field `Arena(T)` + `FrozenArena(T)` + generational `Pool(T)`, `Cown`/`when` canonical lock ordering with callback-polymorphic `R606`, structured `scope`/`spawn` over 256 KiB guard-paged M:N fibers, lexical effect handlers, `isolate` fault containment, `errdefer`, `match read`, monomorphized cross-package generics, static traits + `derive(Eq, Hash, Ord, Clone, Json)` (with shortest-roundtrip `f64`/`f32` JSON floats, lossless `u64`, and sorted-key `Map(Bytes, V)` encoding), `wire(le/be)` packed structs, Lean 4 / TLA+ models, generalized audited multi-package C/OS FFI (`extern struct`, `ExternPtr(Tag)`, `extern "C" fn(...)` callbacks, macOS `"frameworks"` & `.m` shims, root-only `"native_init"`), embeddable C library export (`export fn` + `rain build --lib [--shared]` emitting collision-free `-fPIC` `.a`/`.so`/`.dylib` + `<out>.h`), freestanding pure-C17 `librain_rt_core.a` (`-ffreestanding -nostdinc`, zero external undefined symbols, `Rain_CoreHooks`, 16B-aligned bump arena) + zero-sysroot WebAssembly targets (`--target wasm32-wasip1` and `0`-import `--target wasm32-unknown-unknown`), `rain.lock`, `rain lsp`, `rain audit`, and `16` pure-Rain `std/` modules (including `std.Time`, `std.Rand`, linear-time `std.Regex`, concurrent/streaming `std.Http`, and zero-heap `Crypto.sha1`/`sha256_compress` + `Crypto.hex_decode`).

What remains before Phase 4 domain ecosystems (`rain-web` held off until `0.14.0` lands):
- **`v0.14.0` Audit Remediation — Trustworthy Compilation & Measured Agent Experience (AX):** Close compiler/Wuffs/Wasm/FFI soundness and trust-tool gaps (**Phase 0**) and cut agent token/latency friction backed by a held-out AX benchmark (**Phase 1**), framed around Rain's primary authoring loop: **AI agents author, check, repair, and ship Rain programs; humans review trust receipts (`rain audit`), semantic diffs (`rain diff`), and deployment behavior.**
- External Phase 4 domain ecosystems (`rain-web` and native media/graphics kits) after `v0.14.0` Phase 0 & Phase 1 close.

---

## 4. Phased Strategic Roadmap

### Phase 1 — Everyday Ergonomics & Low-Level Data Model

*Unlocks: Reaching for Rain over Rust by default for CLIs, parsers, compilers, storage engines, network services, and backend APIs.*

#### Phase 1A — Move-Only `Owned` & Nestable Heap Containers + NLL-in-Loop Precision (Complete)
- **Goal:** Separate move-only heap-memory ownership (`Owned`, deterministic compiler-emitted LIFO `rain_drop_<T>` with **zero implicit deep-cloning**) from handle-anchoring regions (`Arena`/`Pool`) and side-effectful resource obligations (`Linear`).
- **Scope:**
  - Reclassify `List(T)`, `Map(K, V)`, `Set(K)`, and `ByteBuf` as **move-only `Owned`** (retaining explicit `*_free(take x)` for deterministic early release and compatibility) and permit them as nested elements/values inside `List`, `Map`, `Arena`, and `Pool`.
  - Keep `Arena(T)`, `FrozenArena(T)`, and `Pool(T)` **forbidden inside dynamic containers** (`R303`), preserving static `@var` / `@var.field` region branding (`R109` cross-arena safety and `R106` live-handle UAF protection); keep `File`, `Dir`, `TcpListener`, `TcpStream`, `UdpSocket`, `UnixListener`, `UnixStream`, and user `linear struct`s strictly `Linear`.
  - Eliminate silent $O(N)$ deep-clone traps on nested containers: change `map_put(inout m, k, take v)` to move `v` in $O(1)$ (matching `list_push`/`list_set`), add static-loan-checked **in-place borrowed element access** (`read`/`inout` indexing and scoped `map` borrowing without cloning, reserving deep copies for explicit clone calls), and tighten **NLL-in-loop borrow release** so loop-local container borrows release cleanly at iteration boundaries.
  - Generate recursive LIFO `rain_drop_<T>` destructors across `return`, `try`, `break`/`continue`, `isolate` trap unwinds, and `spawn` exits; replace the fixed `RAIN_CLEANUP_MAX = 512` array in `runtime/rain_rt.h` with a dynamically grown, leak-free unwind stack that pops loop-scoped temporaries per iteration.
  - Add **additive** Lean 4 theorems in `formal/RainCore.lean` modeling nested move-only `Owned` drop and `isolate` unwind without altering the `38` locked theorem signatures in `formal/baseline.json`.
- **Touchpoints:** `src/check.c`, `src/check_stmt.c`, `src/region.c`, `src/builtins_containers.c`, `src/mono.c`, `src/emit_c.c`, `src/emit_rt.c`, `src/emit_map.c`, `src/emit_iface.c`, `runtime/rain_rt.h`, `runtime/rain_rt_core.c`, `formal/RainCore.lean`.
- **Exit Gate:** Nested `List(List(Bytes))`, `Map(Bytes, List(Int))`, and structs owning multiple containers compile with zero implicit deep-clones on `map_put`/borrow, pass ASan/UBSan + `RAIN_CHECK_LEAKS=1` + >512-slot `isolate` unwind + VOPR OOM/trap injection with `0` leaked bytes; `List(Arena(Int))` fails with `R303`; unconsumed `Linear` handles still fail with `R201`; warm incremental compile stays `<= 300 ms`.

#### Phase 1B — Fixed-Size Arrays (`[T; N]`), First-Class Scalar Widths & Wuffs `__int128` Bounds (Complete)
- **Goal:** Enable zero-allocation stack/const tables and exact-width systems arithmetic required by crypto, codecs, storage engines, and binary protocols without bifurcating Rain's numeric types.
- **Scope:**
  - Add fixed-size value/owned arrays (`[T; N]`) supporting top-level `const` lookup tables, stack allocation, Wuffs-proved zero-check indexing `arr[i]`, zero-copy slicing to `Slice(r)` for `[u8; N]`, and `for` iteration.
  - Make **`i64` a canonical alias for `Int`** and **`f64` a canonical alias for `Float64`** (one unified 64-bit integer and float type across `std/` and user code).
  - Introduce `u64` and promote `u8`, `u16`, `u32`, `u64`, `i8`, `i16`, `i32`, `f32` to first-class local, parameter, return, array, and container element types with bidirectional contextual literal typing (`let k: u32 = 0x428a2f98`), explicit widening/narrowing conversions (zero silent truncation), and non-breaking `wire`/compact-struct field migration.
  - Widen Wuffs/LUF `Interval` bounds (`src/interval.c`, `src/rainc.h`) from `int64_t` to `__int128` (plus additive Lean 4 unsigned/width certificate theorems and relational length propagation) so `u64` `[0, 2^64 - 1]` and exact width bounds verify cleanly.
  - Enforce deterministic IEEE-754 **`f32` canonical quiet-NaN (`0x7fc00000`)** normalization and total-order `Eq`/`Hash`/`Ord` matching `Float64`.
  - Dogfood immediately in `std/crypto.rain` by replacing the 192-line `sha256_k(i)` ladder and heap `List(Int)` schedule with `const SHA256_K: [u32; 64]` and stack `[u32; 64]`, and adding `Crypto.hex_decode`.
- **Touchpoints:** `src/rainc.h`, `src/lex.c`, `src/parse.c`, `grammar/rain.y`, `src/check.c`, `src/interval.c`, `src/emit_c.c`, `src/emit_rt.c`, `src/emit_iface.c`, `formal/RainCore.lean`, `formal/check_certs.py`, `std/crypto.rain`, `tools/rain_format.py`.
- **Exit Gate:** GNU Bison `%expect 0` + differential parse parity; Wuffs/Lean certificates verify `[T; N]` bounds, `u64` `__int128` intervals, and width conversions; `f32` NaN canonicalization passes twin-spec/trait-law checks; `std/crypto.rain` NIST/RFC vectors pass with zero heap allocation in compression loops.

#### Phase 1C — Lift Hardcoded Container Ceilings (`Bytes`/`ByteBuf`, `List`, `Map`/`Set`) (Complete)
- **Goal:** Remove the `16 MiB` byte wall, `1M`-item `List` wall, and `2M`-slot `Map`/`Set` wall blocking compilers, databases, document processors, and media/buffer workloads without triggering `R503` overflow cascades.
- **Scope:**
  - Upgrade `Bytes`, `ByteBuf`, and `Slice` capacity/length limits (`runtime/rain_rt.h`, `runtime/rain_rt_core.c`, retaining 32-byte `Rain_Bytes` 23B SSO fast path and checked growth arithmetic) alongside `List` (`src/emit_rt.c`, currently `1,048,576`) and `Map`/`Set` (`src/emit_map.c`, currently `2,097,152`), and remove hardcoded `16777216` internal buffer caps in `std/{base64,url,http}.rain`.
  - Set an explicit, bounded static Wuffs maximum length (e.g., `INT32_MAX` `2,147,483,647` for 32-bit container lengths or `2^48` for 64-bit lengths—**never `INT64_MAX`**) in `src/interval.c` and `src/builtin_reg.c` so `n * 8`, `n * 4`, and `off + len` remain statically overflow-free in signed arithmetic without degrading `R503`/`R504` ergonomics.
  - Retain explicit caller-supplied `max_bytes` limits on untrusted network/file/sim I/O boundaries (`file_read_buf`, `tcp_recv_buf`, `std.Http`, `rain sim --max-file-bytes`).
- **Touchpoints:** `runtime/rain_rt.h`, `runtime/rain_rt_core.c`, `src/emit_rt.c`, `src/emit_map.c`, `src/builtin_reg.c`, `src/interval.c`, `std/base64.rain`, `std/url.rain`, `std/http.rain`.
- **Exit Gate:** Cleanly allocate, slice, hash, and round-trip >64 MiB buffers and >2M-element `List`/`Map` workloads under ASan/UBSan + `RAIN_CHECK_LEAKS=1`; `503+` corpus Wuffs/Lean certificates pass `R902` with zero new `R503` regressions; `rain sim` OOM and `--max-file-bytes` ceilings still fail deterministically with zero leaks.

#### Phase 1D — Expression Control Flow, Effect/Sync-Safe `fn` Pointers & `derive(Clone, Json)` (Complete)
- **Goal:** Eliminate daily verbosity while preserving `%expect 0` grammar determinism, lexical capability confinement, and `Cown` deadlock freedom.
- **Scope:**
  - Unify value-producing `if`/`else` and `match`/`match read` expressions with Rain's existing `when`/`isolate` block-value rules—verified in `grammar/rain.y` (`%expect 0`) *before* `src/parse.c` so semicolon-less newline boundaries and `must_use` `Result` checks remain conflict-free and `R203`-consistent.
  - Allow **non-capturing function pointers** (`fn(...) -> Ret`, bound to top-level functions or capture-free lambdas) as `Free` values storable in structs, enums, and containers:
    - Stored `fn(...) -> Ret` types are **pure (zero effects) and `sync` (`when`-safe) by default**; effectful function pointers require an explicit `fn(...) -> Ret with <Effects>` type signature checked at bind and indirect-call sites (`R501`/`R502`), and `R606` rejects calling non-`sync` indirect `fn` pointers inside `when (...)` (keeping capturing stack closures non-escaping via `R105`).
  - Add compiler-intrinsic `derive(Clone)` (explicit `clone(read self) -> Result(Self, Int)` for `Owned` types, infallible for `Free` types) and `derive(Json)` (generating `to_json` / `from_json` against `std.Json` with shortest-roundtrip float formatting, VOPR OOM propagation, `Json.has_duplicate_keys` enforcement, and zero runtime reflection).
- **Touchpoints:** `grammar/rain.y`, `src/parse.c`, `src/check.c`, `src/closure.c`, `src/trait.c`, `src/emit_c.c`, `src/emit_iface.c`, `std/json.rain`.
- **Exit Gate:** Zero Bison conflicts + differential parse parity; negative tests confirm stored `fn` pointers cannot smuggle unlisted effects (`R501`/`R502`), re-enter `when` (`R606`), or capture locals (`R105`); `derive(Clone, Json)` round-trips nested structs/enums/lists/maps under VOPR OOM and twin-spec suites.

---

### Phase 2 — Universal C/OS Interop & Core `std/` / Ecosystem Kits

*Unlocks: Web backends, embedded database/crypto/compression packages, macOS system framework bindings, and incremental Rain adoption inside existing C/Rust/Swift/Python codebases.*

#### Phase 2A — Generalized Audited C/OS FFI (Complete)
- **Goal:** Make wrapping C and macOS system libraries ergonomic while preserving explicit `with Ffi`, entry-module capability confinement, and SHA-256 supply-chain trust receipts.
- **Scope:**
  - Support `extern struct` (C-ABI layout + 0-field opaque tag `extern struct Tag {}`), opaque typed handles (`ExternPtr(Tag)` with `extern_ptr_null`/`extern_ptr_is_null` and `Eq`/`Hash`/`Clone`), unified exact-width scalar (`u8..u64`, `i8..i64`/`Int`, `f32`, `f64`/`Float64`) + `void` `-> Unit` C-ABI signatures, and **non-capturing C-to-Rain callback trampolines** (`extern "C" fn(...)`) with strict **foreign-entry boundary invariants**:
    - **Trap barrier:** Never `longjmp` across a foreign C stack frame (C17 UB); install `foreign_floor = isolate_top` so inner `isolate` blocks inside callbacks recover normally while uncaught traps or `NULL` `read`/`inout` pointer arguments (`code=93`) abort cleanly at the `extern "C"` boundary.
    - **Thread & capability hygiene:** Safely handle foreign OS threads (`g_rain_fiber_locals == NULL`, `pthread_key_create` TSD destructor freeing grown `heap_cleanups` on foreign `pthread` exit) and zero `g_rain_thread_caps` on callback entry so outer OS capabilities never leak across foreign callbacks.
    - **Inverse FP-state guard:** Save host `MXCSR`/`x87cw`/`FPCR`, enforce Rain canonical IEEE-754 state + `f32`/`f64` NaN canonicalization on callback entry/exit, and restore host FP state on exit (mirroring Rain-to-C FFI).
  - Extend `rain.ffi.json` in `tools/rain.py`, `tools/rain_ffi.py`, `tools/rain_pkg.py`, and `tools/rain_audit.py`:
    - Allow macOS `"frameworks": ["Metal", "AppKit", "CoreText", ...]` linking (`-framework`) and SHA-256-pinned Objective-C (`.m`, `-ObjC -fobjc-arc -std=c17`) shims on macOS (tracked in `rain.lock`).
    - Keep strict constructor-ban (`.init_array`/`__mod_init_func`/Mach-O ObjC `+load` `__objc_nlclslist`/`__objc_nlcatlist`) and exact-symbol-list auditing as the universal default (`"profile": "strict"`); permit explicit opt-in `"profile": "native_init"` **only in the root application's `rain.ffi.json`** (hard-rejected in transitive and vendored `rain.lock` dependencies) and flag `native_init_libraries` + `WARNING` prominently in `rain audit` trust receipts.
- **Touchpoints:** `grammar/rain.y`, `src/parse.c`, `src/check.c`, `src/closure.c`, `src/trait.c`, `src/builtins.c`, `src/emit_rt.c`, `src/emit_c.c`, `runtime/rain_rt.h`, `runtime/rain_rt_core.c`, `tools/rain.py`, `tools/rain_ffi.py`, `tools/rain_pkg.py`, `tools/rain_audit.py`, `tests/pr26_phase2a_generalized_ffi.py`.
- **Exit Gate (Verified):** `tests/pr26_phase2a_generalized_ffi.py`, `tests/pr7_ffi.py`, `tests/pr7_tls.py`, `tests/pr17_phase_b2_ffi_dx.py`, and `tests/test_audit.py` pass across ASan/UBSan/LSan and TSan (`4` foreign `pthread`s + `>512`-cleanup `rain_unwind_grow` TSD teardown with `0` races and `0` leaks), `%expect 0` Bison parity (`71` accept / `30` reject), `38/38` locked Lean 4 theorems (`0` `formal/baseline.json` edits), and `1.35 ms` / `15.96 ms` warm incremental compile (`<= 300 ms`).

#### Phase 2B — Embeddable C Library Export (`rain build --lib`) (Complete)
- **Goal:** Compile Rain modules into standalone static (`.a`) or shared (`.dylib`/`.so`) libraries with an auto-generated C17 header (`.h`) for explicit `export fn` entrypoints.
- **Scope:**
  - Add entry-module-only `export fn` (`R502` in imported modules, reserved C/C++/runtime names, generics, unbound regions, or non-C-ABI types; `R501`/`R502` on unhandled OS/`Ffi` effects) wrapped in `rain_foreign_enter()` / `rain_foreign_exit()` enforcing `foreign_floor` cross-frame `longjmp` trap barriers, `NULL` `read`/`inout` (`code=93`) and `Slice(r)` `len > INT32_MAX` (`code=92`) checks, foreign-`pthread` TSD unwind cleanup, capability/fiber detachment, and inverse `MXCSR`/`x87cw`/`FPCR` + `f32`/`f64` NaN canonicalization guards.
  - Add `src/emit_hdr.c` (`--emit-header`) emitting zero-comment `-std=c17`/`-std=c++20`-clean `<out>.h` headers (`typedef struct Tag Tag;`, `struct Name { ... };` with `T field[Nu];` arrays, `Rain_CFn_<hash>` typedefs, and prototypes) and `rain build --lib [--shared] [FILE] [-o OUT]` bundling `-fPIC` `librain_rt` + audited `ffi_archives` with localized non-`export fn` symbols (`ld -r` + `objcopy --keep-global-symbols` / `-exported_symbols_list` for `.a`; `--version-script` / `-exported_symbols_list` for `.so`/`.dylib`), plus `c_export`/`c_exports` support across `inspect`, `doc`, `format`, `diff`, and `audit`.
- **Touchpoints:** `grammar/lex.c`, `grammar/rain.y`, `grammar/check_grammar.py`, `src/rainc.h`, `src/lex.c`, `src/parse.c`, `src/check.c`, `src/emit_rt.c`, `src/emit_iface.c`, `src/emit_c.c`, `src/emit_hdr.c`, `src/inspect.c`, `src/main.c`, `runtime/rain_rt_core.c`, `tools/rain.py`, `tools/rain_format.py`, `tools/rain_doc.py`, `tools/rain_diff.py`, `tools/rain_audit.py`, `tests/pr27_phase2b_embeddable_c_lib.py`.
- **Exit Gate (Verified):** `tests/pr27_phase2b_embeddable_c_lib.py` passes C17 (`-std=c17`), C++20 (`-std=c++20`), and Rust 2024 (`rustc`) static `.a` + shared `.so`/`.dylib` multi-threaded host harnesses, dual-`.a` single-host collision-free linking (under both `--release` and `--sanitize`), ASan/UBSan/LSan + TSan foreign-`pthread` concurrency + `>512`-slot `isolate` unwind (`RAIN_CHECK_LEAKS=1`, `0` leaks, `0` races), inverse FP-state/NaN restoration, `%expect 0` Bison parity (`72` accept / `33` reject), and `38/38` locked Lean 4 theorems (`0` `formal/baseline.json` edits).

#### Phase 2C — High-Leverage Pure-Rain `std/` Additions & `std.Http` Server Upgrade (Complete)
- **Goal:** Cover the core systems modules applications need on day one while keeping domain formats in external packages.
- **Scope:**
  - **`std.Http` upgrade (`std/http.rain`):** Concurrent `serve_concurrent` over uncolored `Evented` fibers with `Cown`-gated `max_active_conns` backpressure, zero-alloc `buf_consume_front` HTTP/1.1 keep-alive connection reuse, configurable `HttpServerConfig` (`idle_timeout_ms` vs Slowloris-proof cumulative monotonic `read_timeout_ms`, `write_timeout_ms`, `accept_timeout_ms`, `max_body_bytes`), validated custom response headers (`HttpResp`), and linear `HttpConn` bounded streaming request (`conn_next_head`, `conn_read_body_chunk`) & chunked response (`conn_begin_chunked_response`, `conn_write_chunk`, `conn_end_chunked_response`) bodies.
  - **`std.Time` (`std/time.rain`):** Proleptic Gregorian civil calendar dates (`0000-01-01`..`9999-12-31` with Euclidean floor division for pre-1970 timestamps), strict ISO-8601 / RFC 3339 parsing and formatting, and `Clock`-integrated UTC/monotonic duration arithmetic.
  - **`std.Rand` (`std/rand.rain`):** Deterministic seedable `Free` stack `[u32; 16]` RFC 7539 ChaCha8 PRNG (`from_seed` SplitMix64, `from_key`, and `Entropy`/VOPR-integrated `from_entropy`), unbiased division-free bitmask bounded range generation, and zero-clone in-place `list_swap` Fisher-Yates `shuffle` for `Free` and `Owned` `List(T)`s.
  - **`std.Regex` (`std/regex.rain`):** Linear-time Thompson NFA / PikeVM engine (`MAX_REGEX_INSTS = 4096`, `MAX_REGEX_DEPTH = 64`, `MAX_REGEX_CAPTURES = 32`; guaranteed $O(n \cdot m)$ worst-case time and $O(m)$ space, zero backtracking ReDoS, UTF-8 scalar classes, greedy/lazy quantifiers, captures, `replace_all`, `split`, and 100% VOPR OOM safety).
- **Touchpoints:** `std/http.rain`, `std/time.rain`, `std/rand.rain`, `std/regex.rain`, `tests/test_twin_specs.py`, `tests/pr28_phase2c_stdlib_and_http.py`, `tests/test_docs_site.py`, `tests/run_all.py`.
- **Exit Gate (Verified):** `tests/test_twin_specs.py` (`557` `std.Time` cases, `12` ChaCha8/SplitMix64 streams + $\chi^2$ uniformity + `Owned` shuffle, `339` `std.Regex` differential cases + `< 200 ms` 20 KB ReDoS check) and `tests/pr28_phase2c_stdlib_and_http.py` (concurrent `Evented` `Http.serve_concurrent`, Slowloris/idle/`413` guards, `HttpConn` chunked streaming keep-alive reuse, and `60/60`-seed sanitized VOPR soak) pass under ASan/UBSan + `RAIN_CHECK_LEAKS=1` within a `155 ms` warm incremental `rain check` (`<= 300 ms` budget, `0` C compiler/runtime or `formal/baseline.json` edits).

#### Phase 2D — Reusable Audited-FFI & Pure-Rain Ecosystem Packages (Separate Git Repos via `rain.lock`) (Complete: `rain-sqlite` `v0.1.0`, `rain-crypto` `v0.1.0`, `rain-csv` `v0.1.0` & `rain-zip` `v0.1.0` Shipped)
- Build clean, standalone, SHA-256-pinned packages consumed via `rain.toml` + `rain.lock` (never bloating core `std/`):
  - **`rain-sqlite` (`v0.1.0` — Complete, [`github.com/robertguss/rain-sqlite`](https://github.com/robertguss/rain-sqlite)):** Zero-system-dependency bundled SQLite `3.55.0` static amalgamation (`"profile": "strict"`, `0` `pkg_config`, `0` `system_libs`, `0` leaked `sqlite3_*` globals) + FTS5/BM25 (`highlight()`/`snippet()`), JSON1/JSONB, R\*Tree, math functions, `export_bytes` / `open_from_bytes` snapshots, hardened defaults (`SQLITE_DQS=0`, `SQLITE_TRUSTED_SCHEMA=0`, `SQLITE_DEFAULT_FOREIGN_KEYS=1`, `SQLITE_OMIT_LOAD_EXTENSION=1`), UAF-proof ref-counted linear `Db` / `Stmt` / unified `Tx` (`begin`, `begin_immediate`, nested `savepoint` + `errdefer Sqlite.rollback(take tx)`), 200-seed sanitized VOPR simulation + 1-minimal `--shrink`, and 4-thread WAL ASan/TSan concurrency.
  - **`rain-crypto` (`v0.1.0` — Complete, [`github.com/robertguss/rain-crypto`](https://github.com/robertguss/rain-crypto)):** Zero-system-dependency constant-time cryptography (`import rain_crypto.Vault`, `"profile": "strict"`, `0` `pkg_config`, `0` `system_libs`, `0` leaked symbols) bundling unmodified Monocypher `4.0.3` + BearSSL `0.6` 64-bit bitsliced `aes_ct64`/`ghash_ctmul64` (`XChaCha20-Poly1305`, RFC 8439 `ChaCha20-Poly1305`, NIST SP 800-38D `AES-256-GCM`, RFC 8032 `Ed25519`, RFC 7748 `X25519` with low-order torsion rejection & HKDF-SHA-256 session keys, RFC 9106 `Argon2id` + PHC `$argon2id$v=19$...`, `BLAKE2b`, `SHA-512`/`HMAC-SHA-512`, `HKDF-SHA-256`/`512`, `R201` linear `crypto_wipe`-zeroized key handles, Wycheproof vectors, and 200-seed sanitized VOPR simulation + 1-minimal `--shrink`), plus an opt-in `subdir = "tls"` OpenSSL 3 TLS 1.3 subpackage (`import rain_tls.Tls`) graduating `examples/tls_kit/` with ref-counted `ExternPtr` handles, ALPN negotiation, and `tls_peer_cert_sha256` certificate pinning.
  - **`rain-zip` (`v0.1.0` — Complete, [`github.com/robertguss/rain-zip`](https://github.com/robertguss/rain-zip)):** Zero-system-dependency audited `miniz 3.1.2` DEFLATE/zlib/CRC-32/Adler-32 C17 codec shim (`"profile": "strict"`, `0` `pkg_config`, `0` `system_libs`, `10` exported `rain_zip_*` symbols, `0` leaked `mz_*`/`tdefl_*`/`tinfl_*` globals, `< 512 B` C stack safe inside `256 KiB` `Evented` fibers) paired with a 100% pure-Rain `wire(le)` PKWARE ZIP/ZIP64 and RFC 1952 GZIP (including concatenated multi-member `.gz` + `FHCRC`) reader, writer, and `openat` + `O_NOFOLLOW` linear `Dir` extractor (`import rain_zip.Zip`), hardened against Fifield overlapping-entry zip bombs (`OverlappingEntries`), lying-header DEFLATE bombs (`SizeMismatch` / `EntryTooLarge`), USENIX *ZIPDIFF* CDH-vs-LFH filename/method smuggling (`HeaderMismatch`), Zip-Slip (`CWE-22`, `UnsafePath`), and UNIX/host symlink escapes (`CWE-59`, `SymlinkRejected`), verified across a `300`-archive bidirectional Python `zipfile`/`gzip`/`zlib` corpus, `200`-seed sanitized VOPR simulation + `1`-minimal `--shrink`, and a 3-package `rain-csv` + `rain-zip` + `rain-crypto` AEAD sealed backup pipeline.
  - **`rain-csv` (`v0.1.0` — Complete, [`github.com/robertguss/rain-csv`](https://github.com/robertguss/rain-csv)):** 100% pure-Rain (`0` C FFI, `0` external dependencies) streaming RFC 4180 CSV & TSV reader and writer (`import rain_csv.Csv`): unified 8-state chunk-boundary-invariant automaton (`Reader` + $O(\text{row})$ linear `FileReader`/`FileWriter` with `buf_consume_front` sliding window, `errdefer close_file_writer`, and `fsync`-backed `finish_file_writer`), `CsvHeader` single-probe `map_get_slice` lookup (`0` per-row map or key allocations), RFC 4180 CSV + both `tsv_config` (`excel-tab`) & `tsv_strict_config` (`quote: 0` IANA `text/tab-separated-values`) dialects, UTF-8 BOM stripping with partial-BOM preservation, bounded `16 MiB` record / `4,096` column DoS caps, opt-in OWASP CWE-1236 `sanitize_formulas` guard, `1,000`-table Python `csv` differential corpus + `1`-byte chunk-split proof, `200`-seed sanitized VOPR simulation + `1`-minimal `--shrink`, and cross-target `wasm32-wasip1` (`wasmtime`) + `0`-import `wasm32-unknown-unknown` (Node V8) verification.

---

### Phase 3 — Freestanding Pure-C17 Core Split & WebAssembly/WASI Target

*Unlocks: Portable browser/edge/plugin WebAssembly modules and a strict OS-free core runtime archive without expanding Rain's safe-memory TCB.*

#### Phase 3A — Pure-C17 Runtime Split (`rain_rt_core` vs `rain_rt_os`) (Complete)
- **Goal:** Separate pure data/arithmetic C17 runtime helpers from POSIX OS capabilities and fiber scheduling—preserving Rain's zero-unchecked-pointer safety model.
- **Scope:**
  - Factor `runtime/` into `rain_rt_core` (`librain_rt_core.a` — `runtime/rain_rt_core.{h,c}` + `runtime/rain_rt_float.c`: pure freestanding-clean C17 integer/float/NaN/slice/bytes/container/`wire` helpers, pure-C17 IEEE-754 `trunc`/`floor`/`ceil`/`fma`/`fmaf`, zero-`malloc` locale-independent float parse/format, pluggable `Rain_CoreHooks`, 16B-aligned freestanding bump arena, zero POSIX/hosted headers) and `rain_rt_os` (`librain_rt_os.a` — `runtime/rain_rt.h` + `runtime/rain_rt_cap.c` + macOS/Linux POSIX capabilities, `isolate` unwinding, `Cown` threads, and `epoll`/`kqueue` M:N fibers), routing `rainc` C17 emitters through freestanding-clean `rain_rt_core.h` wrappers.
- **Exit Gate:** `rain_rt_core` compiles with `-std=c17 -ffreestanding -DRAIN_FREESTANDING -fno-math-errno -nostdinc -isystem <clang-resource>/include -Wall -Wextra -Werror` and zero POSIX/OS/libc/libm undefined symbols (`nm` verified across `-O0`, `-O3`, and `wasm32-unknown-unknown`), pure Rain `export fn` + `std/` modules compile and run linked solely against `librain_rt_core.a`, and full native fast-tier CI remains green (`tests/pr29_phase3a_core_runtime_split.py`).

#### Phase 3B — WebAssembly Target (`wasm32-wasip1` & `wasm32-unknown-unknown`) (Complete)
- **Goal:** Run deterministic Rain modules in browsers, edge workers, and sandboxed WASI plugin hosts.
- **Scope:**
  - Wired zero-sysroot `clang --target=wasm32-wasip1` and `wasm32-unknown-unknown` + direct `wasm-ld --stack-first --gc-sections` in `tools/rain.py` (`rain build`/`run`/`test --target <triple>`) over `librain_rt_core` + `runtime/rain_rt_wasm.{h,c}` & `runtime/rain_rt_wasm_cap.c` (32-bit `__int128`/`__multi3`-free C17 emission, 16B-aligned coalescing linear-memory allocator with `rain_wasm_alloc`/`rain_wasm_free` and `RAIN_CHECK_LEAKS=1`, single-threaded FIFO cooperative scheduler for `scope`/`spawn` & `Cown`/`when`, direct `wasi_snapshot_preview1` + `Mock*` capability shim requiring zero `wasi-sdk`/`wasi-libc`, and canonical quiet-NaN `Float64` `0x7ff8000000000000` / `f32` `0x7fc00000` determinism preserved).
- **Exit Gate (Verified):** All `16` `std/*.rain` test suites (including `std.Json`, `std.Http`, `std.Crypto`, `std.Rand`, and `std.Regex`) compile and pass inside `wasmtime` under `RAIN_CHECK_LEAKS=1`, cross-target workloads produce bit-identical SHA-256 transcripts across native and `wasmtime`, and `wasm32-unknown-unknown` `--lib` modules verify `0` Wasm imports and bounded linear-memory reuse across `1,500` iterations in V8/Node `WebAssembly.instantiate` (`tests/pr30_phase3b_wasm_wasi.py`).

---

### `v0.14.0` Audit Remediation — Trustworthy Compilation & Measured Agent Experience (AX)

*Primary user framing: **AI agents author, inspect, repair, and ship Rain code; humans review trust receipts (`rain audit`), semantic diffs (`rain diff`), and runtime/deployment behavior.** Synthesized from the read-only brutal audit and independent cross-review. Each sub-phase receives its own deep-dive `/plan` before implementation.*

#### `v0.14.0` Phase 0 — Trustworthy Compilation, Review Tools & Differential Fuzzing (Next — Deep-Dive `/plan`)
- **Goal:** Eliminate silent soundness escapes, fail-open review/audit tools, generic/C-ABI edge-case bugs, Wasm scheduler liveness traps, and Lean/certificate provenance drift before optimizing agent ergonomics.
- **Scope:**
  1. **`u64` / Interval Propagation Soundness + Expanded Differential Fuzzing:** Fix `src/interval.c` (`iv_top` signed fallback leaking through `Result`/`try`/`unwrap_or`/`match`/casts into `u64` payloads) and expand `tests/ref_eval.py` + `tests/test_diff_fuzz.py` across all integer widths (`u8..u64`, `i8..i64`), `f32`/`f64`, `Owned` containers, `[T; N]`, and `yield` expressions.
  2. **Fail-Closed `rain diff`, `rain audit` & Complete `rain doc`:** Make `tools/rain_diff.py` exit non-zero on missing/uncompilable files and diff canonical structured compiler interfaces (`CownSync`, `TaskScope`, `FnEscape`, module identity, transitive exported C layouts) without flagging harmless positional parameter renames; fix `tools/rain_audit.py` + `src/inspect.c` to distinguish `AuditedFfi` from `mock_handlers`, walk `ST_YIELD`/`ST_UNPACK`/`EX_IF`/`EX_MATCH`/`EX_ISOLATE`, separate test-only from program OS handlers, record binary/target/profile/runtime digests and pure `print_*` stdout calls, preserve non-`Panic` effects on `fn(...)` types, and print real const binary operators; teach `tools/rain_doc.py` to render trait methods, const values, and `impl`/`derive`s.
  3. **Generic AST Cloning, `fn`-Pointer Mangling & `-Werror=switch` Exhaustiveness:** Handle `EX_ARRAY_LIT`/`EX_ARRAY_REPEAT` across `src/mono.c`, `src/trait.c`, and `src/inspect.c` (plus `TK_ERRDEFER` closer refs), convert AST walkers in `src/` to exhaustive `switch` under `-Werror=switch`, encode full `FnTypeSig` (`is_extern_c`, `uses_cown_sync`, all effect bits) in `mono_encode_type`, and add deterministic hash fallbacks removing the 63-byte mono-name and 128-byte C typedef truncation ceilings (`src/mono.c`, `src/emit_rt.c`).
  4. **Wasm Cooperative Scheduler Liveness & `isolate` Honesty:** Eliminate false `code=98` cooperative-scheduler deadlocks on live multi-step cyclic `when`/`retry` handshakes (`runtime/rain_rt_wasm.c`) and surface Wasm `isolate` trap/non-recovery semantics explicitly rather than silently crashing.
  5. **Certificate Provenance, Lean Lock Expansion & Installed-Prefix Verification:** With **explicit human sign-off** per the execution rule above, lock the 6 additive Phase 1A/1B theorems and 19 unlocked defs (including live-executed `RainCore.checkBoundedArith`) into `formal/baseline.json` + axiom checks in `formal/kernel_check.py`; fix `rain audit --verify-lean` across all `16/16` stdlib modules (`std/http.rain`, `std/sort.rain`, `std/json.rain`), `arena_vars` cross-function bleed, and empty imported `source_sha256`; enforce non-indexing cert verification (`0/0` empty arithmetic files fail); replace the grep-only `R902` check in `tests/pr12_phase2_rigor.py` with a live runtime test; report `lean --run` accurately vs the Lean kernel in `docs/THREAT_MODEL.md` & `tools/rain_audit.py`; bundle `formal/` in `tools/install_prefix.py` and verify `rain audit --verify-lean` from an installed prefix in CI.
  6. **C-ABI `export fn` Parity:** Unify `ExternPtr(Tag)` prototypes between generated `<out>.h` (`src/emit_hdr.c`) and `<out>.c` (`src/emit_c.c`), and canonicalize `Float64`/`f32` quiet NaNs inside `extern struct` parameters and returns across `export fn` boundaries.
  7. **Machine Protocol & Simulator Minimization:** Isolate `rain test --json` protocol output from user `print_*` stdout and reject malformed JSON; match raw test names in `--filter`; test empty `mask = 0x0` and preserve failure identity (`rc`/panic signature) in `tools/rain_sim.py` `--shrink`; format `u64 > INT64_MAX` unsigned in `expect_eq`; handle non-UTF-8/`/dev/stdin` cleanly in `tools/rain.py`; align `tests/test_twin_specs.py` ReDoS threshold (`< 200 ms`).
- **Exit Gate:** All 7 workstreams ship positive and negative regression tests under ASan/UBSan + `RAIN_CHECK_LEAKS=1`; `16/16` `std/*.rain` pass `rain audit --verify-lean --json`; installed-prefix `--verify-lean` passes in CI; Bison `%expect 0`, TigerStyle, and `<= 300 ms` warm incremental compile gates remain green.

#### `v0.14.0` Phase 1 — Measured Agent Experience (AX) & Low-Token Tooling (Planned — Deep-Dive `/plan` After Phase 0)
- **Goal:** Measurably raise first-attempt AI agent authoring accuracy while cutting inspection/repair token budgets and CLI round-trip latency.
- **Scope:**
  1. **Held-Out AX Benchmark Corpus:** Establish an automated agent-authoring eval suite measuring first-attempt `rain check`/build pass rate, functional correctness, repair turns, total tokens, and unintended capability escalation before and after Phase 1 changes.
  2. **Low-Token Agent Context:** Trim `AGENTS.md` to operational rules only (`< 2 KB`) and publish a compact, CI-compiled `docs/AGENT_SPEC.md` (`< 4k` tokens).
  3. **Fast Shared Analysis, Symbol-Scoped Tooling & Clean MCP:** Extract shared project analysis (`tools/rain_inspect.py`) from `tools/rain_lsp.py` preserving its unsaved-buffer overlay and dependency cache; remove `tools/rain.py`'s `80×` `.raini` re-check overhead (`81 ms`/`204 ms` CLI vs `1.0 ms`/`16.4 ms` `rainc`); add symbol-scoped `rain doc` & `rain inspect`, `rain check --stdin --virtual-path ... --json`, and read-only MCP `rain_doc`/`rain_inspect` while fixing existing `tools/rain_mcp.py` bugs (dead `filter` on `rain_check`, `write: true` full-file dump on `rain_format`, missing `RAIN_MCP_TIMEOUT` on `rain_audit`).
  4. **Structured Diagnostics & Safe `suggested_edits`:** Guarantee `--json` on all success and error paths, exact `(line, col, end_line, end_col)` spans, and semantics-classified `suggested_edits` in `rainc --json` (strictly prohibiting unsafe auto-suggestions like wrapping `+%`, `with Panic`, or discarding `Result`s).
  5. **High-Confidence AX Language/Diagnostic Fixes & Doc Refresh:** Add field-path Wuffs bounds (`s.items[i]` + remove `"container"` hint), width-aware `R503`/`R501` hints, `Int(x)`/`Float64(x)` scalar casts, `R107` nested `Free`-result builtin fix (`list_push(inout xs, list_len(read xs))`), bounded top-level declaration parser recovery (`expected X, found Y`, `%expect 0`), and `docs/QUICKSTART.md` + `site/` auto-generated nav & `0.14.0` benchmark refresh.
- **Exit Gate:** Held-out AX benchmark demonstrates net improvement on first-attempt pass rate, repair turns, and token usage with zero capability-escalation regressions; CLI check latency approaches `rainc` speed; all existing and new tests pass.

---

### Phase 4 — Domain Ecosystems Built *In* Rain (Held Off Until `v0.14.0` Phase 0 & Phase 1 Complete)

Once Phases 1–3 are complete, higher-level frameworks live cleanly as external Rain packages (`rain.toml` + `rain.lock`) with zero compiler specialization:

1. **Web Framework Kit (`rain-web`):** Typed router, middleware, cookies/sessions, HTML templating, WebSockets, TLS 1.3 (`rain-crypto`), and SQLite/Postgres pools over Rain's uncolored `Evented` fibers—with end-to-end `rain sim` VOPR fault simulation of entire HTTP services.
2. **Graphics, Audio & Native Media Kits:** Thin audited `rain.ffi.json` packages wrapping `sokol`, `SDL3`, `WebGPU`, or macOS `Metal`/`CoreAudio`, unlocked directly by Phase 1B (`[T; N]` + `f32`/`u32`) and Phase 2A (`extern struct`, `-framework`, callbacks).

---

## 5. Recommended Execution Order for Next Sessions

Work strictly one sub-phase at a time, starting each with `/plan`:

1. **Phase 1A (Complete):** Move-only `Owned` heap containers + nested `List`/`Map` + borrowed access (`map_with`/`map_modify`, `read`/`inout` indexing) + dynamic `Rain_Unwind` + NLL-in-loop (`tests/pr22_phase1a_owned_containers.py`).
2. **Phase 1B (Complete):** `[T; N]` fixed arrays + `u8..u64`/`f32` scalars + `__int128` Wuffs bounds + zero-heap `std.Crypto` schedules & `hex_decode` (`tests/pr23_phase1b_arrays_widths.py`).
3. **Phase 1C (Complete):** Lifted `Bytes`/`ByteBuf`/`Slice`/`List` ceilings to `INT32_MAX` (`2,147,483,647`) and `Map`/`Set` to `2^30` slots (`939,524,096` items) with 64-bit growth/load arithmetic, lifted `std/{base64,url,crypto,http}.rain` buffer caps, and retained `16 MiB` default `std.Http` / explicit I/O `max_bytes` guards (`tests/pr24_phase1c_container_ceilings.py`).
4. **Phase 1D (Complete):** Expression `if`/`else` and `match`/`match read` (`yield`), effect/sync-safe non-capturing `fn` pointers, and `derive(Clone, Json)` (`tests/pr25_phase1d_expr_fnptr_derive.py`).
5. **Phase 2A–2C (Complete):** Generalized audited C/OS FFI (`extern struct`, `ExternPtr(Tag)`, `extern "C" fn`, macOS `"frameworks"`/`.m` shims, root-only `"native_init"`, `tests/pr26_phase2a_generalized_ffi.py`), embeddable C library export (`export fn` + `rain build --lib [--shared]` emitting collision-free `.a`/`.so`/`.dylib` and `<out>.h`, `tests/pr27_phase2b_embeddable_c_lib.py`), and pure-Rain `std.Time` / `std.Rand` / linear-time `std.Regex` + concurrent/streaming `std.Http` server upgrade (`tests/pr28_phase2c_stdlib_and_http.py`).
6. **Phase 3A (Complete):** Freestanding pure-C17 `librain_rt_core.a` (`rain_rt_core.{h,c}` + `rain_rt_float.c`, `-ffreestanding -nostdinc`, zero external undefined symbols, pure-C17 IEEE-754 math & locale-independent float codecs, `Rain_CoreHooks`, 16B-aligned bump arena) vs hosted `librain_rt_os.a` (`tests/pr29_phase3a_core_runtime_split.py`).
7. **Phase 3B (Complete):** Zero-sysroot `wasm32-wasip1` & 0-import `wasm32-unknown-unknown` WebAssembly targets over `librain_rt_core` (`tests/pr30_phase3b_wasm_wasi.py`).
8. **Phase 2D (Complete):** Standalone SHA-256-pinned ecosystem packages (`rain-sqlite` `v0.1.0`, `rain-crypto` `v0.1.0`, `rain-csv` `v0.1.0`, and `rain-zip` `v0.1.0`) shipped as external repositories consumed via `rain.toml` + `rain.lock`.
9. **Start here -> `v0.14.0` Phase 0 (Trustworthy Compilation, Review Tools & Differential Fuzzing):** Deep-dive `/plan` + explicit human sign-off on `formal/baseline.json` expansion before implementation.
10. **`v0.14.0` Phase 1 (Measured Agent Experience & Low-Token Tooling):** Deep-dive `/plan` after Phase 0 closes, gated on a held-out AX benchmark corpus.
11. **Phase 4 (`rain-web` & domain ecosystems built *in* Rain — Held Off):** Resume after `v0.14.0` Phase 0 & Phase 1 land.

---

## 6. Deferred / Post-Adoption Horizons (Non-Committed)

To keep Stage-0 `rainc` (`~31.5k` LOC C17) fast, auditable, and focused on macOS + Linux + WASI systems software, the following directions are **explicitly out of committed scope** until Phases 1–3 ship and external adoption proves clear pull (each requires separate Charter sign-off before scheduling):

- **Bare-Metal Kernel / MMIO `with Unsafe` (`x86_64-none-elf` / `aarch64-none-elf`):** Adding raw pointer arithmetic, volatile MMIO, and inline assembly inside pure Rain alters [`docs/THREAT_MODEL.md`](THREAT_MODEL.md)'s core guarantee that unchecked memory operations live strictly across audited `rain.ffi.json` C boundaries. Deferred unless real kernel/firmware workloads justify expanding the language TCB beyond thin pinned C/ASM shims + Phase 3A's `rain_rt_core`.
- **Windows Native Target (`x86_64-windows-msvc` / Win32 IOCP + PE/COFF FFI Audit):** Remains a non-goal per [`docs/ROADMAP.md`](ROADMAP.md) while Rain optimizes for macOS (Apple Silicon) and Linux; revisiting requires dedicated Win32 `Dir` symlink-confinement (`openat` parity), guard-page fiber assembly, and PE `.CRT$XCU` constructor auditing.
- **Pure-Rain Retained GUI Engine (`rain-ui` Flexbox/Grid + Skia/AppKit):** Building and maintaining a 15k+ LOC GUI layout/widget toolkit is outside the core toolchain's mission; Phase 2A provides all FFI primitives needed for external GUI experiments.
- **`v0.14.0` Explicitly Deferred Items (Non-Goals):** Wholesale compiler file restructuring (`check.c`/`emit_c.c`/`interval.c`); deleting `tools/rain_lsp.py`, `editors/vscode/`, `site/`, `grammar/lex.c`, or `examples/tls_kit/`; changing Charter Pillar 2 call-site ownership modes (`read`/`inout`/`take`); broad nested `match` pattern expansion; reversing `Str.find_byte` same-typed `Int` arguments without a versioned migration; exposing every state-changing CLI command through MCP; and starting `rain-web` before `v0.14.0` Phase 0 & Phase 1 complete.
