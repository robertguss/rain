# Rain Strategic Roadmap — General-Purpose Systems Language

This document defines the multi-phase strategic roadmap for evolving Rain from its current `0.13.0-dev` (post-`v0.12.0`) baseline into a **general-purpose native systems programming language**—a daily-driver default replacement for Rust across CLIs, compilers, storage engines, web backends/frameworks, OS kernels/embedded firmware, WebAssembly apps, and native desktop applications.

**Scope principle:** Every milestone below adds general-purpose language, compiler, runtime, interop, or standard-library primitives. Never add single-app hacks to `rainc` or `runtime/`.

**Execution rule (matching [`docs/ROADMAP.md`](ROADMAP.md)):** Each sub-phase receives its own deep-dive `/plan` before implementation. No sub-phase closes until automated positive and negative tests pass under ASan/UBSan/TSan, TigerStyle (`<= 70`-line C functions, `<= 100` cols, `0` comments, `0` repo bloat), Bison IELR(1) `%expect 0` differential parse parity, Lean/TLA+ verification gates, and living docs (`README.md`, `AGENTS.md`, `docs/CHARTER.md`, `docs/REFERENCE.md`, `docs/ROADMAP.md`) are synced to code truth.

---

## 1. North Star & Guardrails

### North Star

Deliver **Rust-class memory safety and C-class native performance** with **Go-class compile loops (~150–300 ms incremental edits), zero repository build bloat, uncolored concurrency, explicit capabilities, and deterministic fault simulation (`rain sim`)** across every major systems domain.

### Non-Negotiable Guardrails (Do Not Recreate Rust's Pain Points)

As Rain grows in generality, protect the invariants that make it faster and clearer than Rust:

1. **Zero procedural macros and zero `build.rs`.** Keep compile-time code generation restricted to fast, deterministic compiler intrinsics (`derive(...)`) and declarative, SHA-256-pinned manifests (`rain.toml`, `rain.lock`, `rain.ffi.json`).
2. **Zero `async`/`await` function coloring.** Keep uncolored M:N cooperative fibers (`scope`/`spawn` + `Evented` `epoll`/`kqueue`/IOCP) and lexical capability handlers.
3. **Zero call-site lifetime graphs.** Keep flat call-site parameter modes (`read`, `inout`, `take`), signature-only lexical regions (`[r]`), and region-branded `Arena`/`Handle` indexing.
4. **Zero repository build bloat.** Keep all compiler objects, archives, `.raini` interfaces, and binaries inside `$RAIN_CACHE_DIR` (`~/.cache/rain`) with interface-hash cutoffs.
5. **Keep VOPR (`rain sim`), lexical effects, and audited FFI first-class.** Fast builds alone compete with Zig and Go; fast builds plus compile-time memory safety plus deterministic fault simulation is Rain's durable differentiator.
6. **Keep C17 Stage-0 `rainc` compact and zero-dependency** per [`docs/ROADMAP.md`](ROADMAP.md) Phase 4 until external dogfooding stabilizes the general-purpose language surface.

---

## 2. Charter Evolutions Requiring Explicit Sign-Off

Per [`AGENTS.md`](../AGENTS.md), locked [`docs/CHARTER.md`](CHARTER.md) and [`docs/ROADMAP.md`](ROADMAP.md) decisions require explicit human approval before code changes land. Three items in this roadmap intentionally evolve prior v0.12.0 constraints:

| Sub-Phase | Current v0.12.0 Contract | Proposed General-Purpose Evolution |
| :--- | :--- | :--- |
| **Phase 1A** | Pure heap containers (`List`, `Map`, `Set`, `ByteBuf`, `Arena`, `Pool`) are `Linear` (manual `with ... close` / `defer`, rejected inside containers via `R303`). | Reclassify pure memory containers as `Owned` (deterministic compiler-emitted LIFO drop, arbitrarily nestable), reserving `Linear` strictly for side-effectful/external obligations (`File`, `Dir`, sockets, locks, transactions, user `linear struct`s). |
| **Phase 3A** | All memory access is safe Rain or external `with Ffi` C shims; `librain_rt` assumes POSIX OS APIs. | Add an explicit freestanding target (`--target freestanding`) and a strictly audited lexical effect (`with Unsafe` / `with Hardware`) for volatile MMIO, raw pointers, and bare-metal/kernel allocators. |
| **Phase 3C** | Windows support is listed under Explicit Non-Goals in `docs/ROADMAP.md`. | Promote Windows (`x86_64-windows-msvc` / `clang-cl` + Win32 runtime) to a supported target once Phases 1–2 stabilize. |

---

## 3. Baseline Reality (`0.13.0-dev` / Post-`v0.12.0`)

What Rain already has:
- Flat call-site borrow modes (`read`/`inout`/`take`), inferred lexical regions (`[r]`), NLL view release, monotonic `Arena(T)` + `FrozenArena(T)` + generational `Pool(T)`, `Cown`/`when` canonical lock ordering, structured `scope`/`spawn` over M:N fibers, lexical effect handlers, `isolate` fault containment, `errdefer`, `match read`, monomorphized generics, static traits + `derive(Eq, Hash, Ord)`, `wire(le/be)` packed structs, Wuffs/LUF proof certificates + Lean 4 / TLA+ models, audited C-ABI FFI, `rain.lock`, `rain lsp`, `rain audit`, and 13 pure-Rain `std/` modules.

What currently blocks Rain from being a daily-driver Rust replacement:
- Pure memory containers are `Linear` and non-nestable (`src/builtins_containers.c` `R303`), forcing manual teardown boilerplate on every app struct and prohibiting `List(List(T))` / `Map(Bytes, List(T))`.
- No fixed-size stack/const arrays (`[T; N]`) and no standalone scalar integer/float widths (`u8`..`u64`, `i8`..`i64`, `f32`) outside struct fields (`R303`)—evidenced by `std/crypto.rain` needing a 190-line `if` ladder for `sha256_k(i)` and a heap `List(Int)` for 32-bit word schedules.
- Global **16 MiB (`16,777,216`-byte)** ceiling hardcoded across `Bytes`, `ByteBuf`, file helpers, and Wuffs interval bounds (`runtime/rain_rt.h`, `src/interval.c`, `src/builtin_reg.c`).
- Statement-only `if`/`match`, no storable non-capturing `fn(...)` pointers, and no `derive(Clone, Json)`.
- FFI (`tools/rain.py`, `src/check.c` `R502`) restricts arguments/returns to scalars + `Slice`/`Bytes`/`ByteBuf`, forbids C-to-Rain callbacks, forbids `-framework` linker flags and Objective-C `.m` shims, rejects archives with init sections or unlisted symbols, and cannot export Rain as a C library (`--lib`).
- POSIX-only runtime (`runtime/rain_rt_internal.h`) with no freestanding/bare-metal, WebAssembly, or Windows targets.

---

## 4. Phased Strategic Roadmap

### Phase 1 — Everyday Ergonomics & Low-Level Data Model

*Unlocks: Reaching for Rain over Rust by default for CLIs, parsers, compilers, storage engines, network services, and backend APIs.*

#### Phase 1A — `Owned` Auto-Dropped & Nestable Heap Containers
- **Goal:** Separate pure heap-memory ownership (`Owned`, deterministic compiler-emitted LIFO `rain_drop_<T>`—identical to `Bytes` today) from side-effectful resource obligations (`Linear`).
- **Scope:**
  - Reclassify `List(T)`, `Map(K, V)`, `Set(K)`, `ByteBuf`, `Arena(T)`, `FrozenArena(T)`, and `Pool(T)` as `Owned` (keep explicit `*_free(take x)` as early-drop/compatibility no-op or deterministic release).
  - Permit `Owned` container types as elements/values inside `List(T)`, `Map(K, V)`, `Arena(T)`, and `Pool(T)` (lifting the `R303` ban on nested containers while keeping `R303` against region-borrowed and true `Linear` OS handles unless explicitly moved/consumed).
  - Generate recursive LIFO `rain_drop_<T>` destructors for nested containers and structs/enums owning them, including across `return`, `try`, `break`/`continue`, `isolate` trap unwinds, and `spawn` exits.
  - Keep `File`, `Dir`, `TcpListener`, `TcpStream`, `UdpSocket`, `UnixListener`, `UnixStream`, and user-declared `linear struct`s strictly `Linear`.
- **Touchpoints:** `src/check.c`, `src/check_stmt.c`, `src/builtins_containers.c`, `src/mono.c`, `src/emit_c.c`, `src/emit_rt.c`, `src/emit_iface.c`, `runtime/rain_rt.h`, `formal/RainCore.lean`.
- **Exit Gate:** Nested `List(List(Bytes))`, `Map(Bytes, List(Int))`, and structs holding multiple containers compile and pass ASan/UBSan + `RAIN_CHECK_LEAKS=1` + VOPR OOM/trap fault injection with `0` leaked bytes; true `Linear` resources still fail with `R201` if unconsumed.

#### Phase 1B — Fixed-Size Arrays (`[T; N]`) & Full Scalar Widths
- **Goal:** Enable zero-allocation stack/const tables and exact-width systems arithmetic required by crypto, codecs, kernels, and high-throughput engines.
- **Scope:**
  - Add fixed-size value/owned arrays (`[T; N]` or `Array(T, N)`) supporting top-level `const` lookup tables, stack allocation, Wuffs-proved zero-check indexing `arr[i]`, slicing to `Slice(r)` (for `[u8; N]`), and `for` iteration.
  - Promote `u8`, `u16`, `u32`, `u64`, `i8`, `i16`, `i32`, `i64`, `f32`, `f64` from storage-only struct fields to first-class local/parameter/return types with explicit widening/narrowing conversions (zero silent truncation; Wuffs interval seeding from exact type bounds).
  - Dogfood immediately by replacing the 190-line `sha256_k(i)` ladder and heap `List(Int)` schedule in `std/crypto.rain` with `const SHA256_K: [u32; 64]` and stack `[u32; 64]`.
- **Touchpoints:** `src/lex.c`, `src/parse.c`, `grammar/rain.y`, `src/check.c`, `src/interval.c`, `src/emit_c.c`, `src/emit_iface.c`, `std/crypto.rain`, `tools/rain_format.py`.
- **Exit Gate:** GNU Bison `%expect 0` + differential parse parity; Wuffs/Lean certificates verify array bounds and width conversions; `std/crypto.rain` NIST/RFC vectors pass with zero heap allocation in compression loops.

#### Phase 1C — Lift the Global 16 MiB Buffer Ceiling
- **Goal:** Remove the `16,777,216`-byte hard wall that blocks real-world document, media, database, and GPU-buffer workloads.
- **Scope:**
  - Upgrade `Bytes` and `ByteBuf` length/capacity internals (`runtime/rain_rt.h`, `runtime/rain_rt_core.c`) to support large buffers safely (retaining 23B SSO inline fast path and checked overflow arithmetic on growth).
  - Keep explicit caller-supplied `max_bytes` limits on network/file I/O APIs (`file_read_buf`, `tcp_recv_buf`, `std.Http`, `rain sim --max-file-bytes`) instead of hardcoding `16777216` inside the memory container itself.
  - Update Wuffs interval seeds in `src/builtin_reg.c` and `src/interval.c` so bounds proofs remain sound for larger lengths without breaking `R503`/`R504` ergonomics.
- **Exit Gate:** Cleanly allocate, slice, hash, and round-trip >32 MiB buffers under ASan/UBSan + `RAIN_CHECK_LEAKS=1`; `rain sim` OOM and `--max-file-bytes` ceilings still fail deterministically with zero leaks.

#### Phase 1D — Expression Control Flow, Storable `fn` Pointers & `derive(Clone, Json)`
- **Goal:** Eliminate daily verbosity without adding proc macros or escaping heap closures.
- **Scope:**
  - Allow `if`/`else` and `match`/`match read` in expression position when all branches agree on type (preserving linear-arm consistency `R203`).
  - Allow **non-capturing function pointers** (`fn(...) -> Ret` bound to top-level functions or capture-free lambdas) as `Free` values storable in structs, enums, and containers (while keeping capturing stack closures strictly non-escaping via `R105`).
  - Add compiler-intrinsic `derive(Clone)` (deep clone returning `Result(Self, Int)` or infallible clone for `Free` types) and `derive(Json)` (generating `to_json` / `from_json` against `std.Json` with zero runtime reflection and zero proc-macro build cost).
- **Touchpoints:** `src/parse.c`, `grammar/rain.y`, `src/check.c`, `src/closure.c`, `src/trait.c`, `src/emit_c.c`, `src/emit_iface.c`.
- **Exit Gate:** Zero Bison conflicts; `R105` still rejects storing capturing closures; `derive(Json)` round-trips nested structs/enums/lists/maps cleanly and passes twin-spec tests.

---

### Phase 2 — Universal C/OS Interop & Core `std` / Ecosystem Kits

*Unlocks: Web frameworks, full-stack services, embedded database/search tools, crypto utilities, and incremental Rain embedding inside existing C/Rust/Swift/Python codebases.*

#### Phase 2A — Generalized Audited C/OS FFI
- **Goal:** Make wrapping any C, Objective-C, or OS framework library ergonomic while preserving Rain's explicit `with Ffi` and SHA-256 supply-chain verification.
- **Scope:**
  - Support `extern struct` (C-ABI layout), opaque typed handles (`ExternPtr(Tag)`), and **non-capturing C-to-Rain callback trampolines** (`extern "C" fn(...)`) so C event loops, SQLite hooks, and OS APIs can invoke Rain safely.
  - Extend `rain.ffi.json` in `tools/rain.py`:
    - Allow macOS `"frameworks": ["Metal", "AppKit", "CoreText", ...]` linking (`-framework`).
    - Support SHA-256-pinned Objective-C (`.m`) shims alongside `.c` shims on macOS.
    - Support explicit opt-in audit profiles for trusted system/C++ libraries (e.g., Skia, SDL3, SQLite) while keeping strict constructor-ban and exact-symbol-list auditing as the default.
  - Maintain automatic hardware FP-state (`MXCSR`/`FPCR`) save/restore across every FFI call.
- **Exit Gate:** Positive + negative FFI audit suites verify pinned `.m` shims, `-framework` links, C-to-Rain callbacks under ASan/UBSan/TSan, and rejection of tampered/unpinned headers, frameworks, or symbols.

#### Phase 2B — Embeddable C Library Export (`rain build --lib`)
- **Goal:** Let Rain compile into a standalone static (`.a`) or shared (`.dylib`/`.so`) library with an auto-generated C17 header (`.h`) for explicit `export fn` entrypoints.
- **Scope:**
  - Add `export fn` (or `pub extern "C" fn`) validated against C-ABI boundary types.
  - Add `rain build --lib [--shared] [FILE] -o OUT` emitting the archive/shared library (bundling `librain_rt` cleanly without symbol collisions) plus a generated `.h` file.
- **Exit Gate:** Automated C and Rust host harness tests compile against a Rain-built `.a` and `.dylib`, call exported Rain functions concurrently under ASan/TSan, and verify zero leaks.

#### Phase 2C — General-Purpose Pure-Rain `std/` Additions
- **Goal:** Cover the small set of standard-library modules almost every real application hits on day one.
- **Scope:**
  - `std.Time`: Civil calendar dates, ISO-8601 / RFC 3339 parsing and formatting, UTC/duration arithmetic.
  - `std.Regex`: Linear-time NFA / PikeVM engine (guaranteed $O(n \cdot m)$ worst case, zero backtracking ReDoS, 100% VOPR-compatible).
  - `std.Csv`: Streaming RFC 4180 CSV/TSV parser and writer with proper quoting/escaping.
- **Exit Gate:** Twin-spec differential suites + fuzz/edge-case tests + ASan/UBSan + VOPR OOM pass for all three modules.

#### Phase 2D — Reusable Audited-FFI Ecosystem Packages (Separate Git Repos via `rain.lock`)
- Build clean, standalone, SHA-256-pinned packages consumed via `rain.toml` + `rain.lock` (never bloating core `std/`):
  - **`rain-sqlite`**: SQLite3 amalgamation + FTS5/BM25 wrapper with linear `Db`/`Stmt` handles and deterministic mock/in-memory testing.
  - **`rain-crypto`**: Audited wrapper over OpenSSL 3 EVP or libsodium providing AES-256-GCM, ChaCha20-Poly1305, Ed25519, X25519, and Argon2id (graduating TLS 1.3 out of `examples/tls_kit`).
  - **`rain-zip`**: Audited `miniz`/`zlib` wrapper + pure-Rain ZIP archive reader/writer (unlocks gzip, PNG, OOXML, EPUB, packaging).

---

### Phase 3 — Portability Targets (Kernels, Web, Windows)

*Unlocks: Bare-metal kernels/firmware, browser/edge WebAssembly apps, and commercial cross-platform desktop software.*

#### Phase 3A — Freestanding / Bare-Metal Target (`--target freestanding`) & `with Unsafe`
- **Goal:** Make Rain viable for OS kernels, bootloaders, drivers, and microcontrollers—leveraging Rain's clean C17 backend.
- **Scope:**
  - Split `runtime/` into `rain_rt_core` (freestanding C17: integer/float/slice/Wuffs helpers, pluggable allocator & trap hooks, zero POSIX headers) and `rain_rt_os` (POSIX/Win32 OS capabilities and fiber scheduler).
  - Add `--target freestanding` / `--cc-target <triple>` in `tools/rain.py` to emit standalone C17 / cross-compiled `.o` objects without linking `libc` or POSIX.
  - Introduce an explicit lexical capability (`with Unsafe` / `with Hardware`, restricted like `with Ffi` and audited by `rain audit`) exposing volatile MMIO reads/writes, raw typed pointers, alignment-checked casts, and bounded inline-asm/trap hooks.
- **Exit Gate:** Cross-compile a freestanding Rain kernel/firmware smoke test (`x86_64-none-elf` or `aarch64-none-elf`) with zero `libc` symbols (`nm -u` verified) and boot/verify in QEMU or freestanding host harness.

#### Phase 3B — WebAssembly Target (`wasm32-wasi` & `wasm32-unknown-unknown`)
- **Goal:** Run Rain modules in browsers, edge workers, and sandboxed plugin hosts.
- **Scope:**
  - Wire `clang --target=wasm32-wasi` / `wasm32` in `tools/rain.py` against `rain_rt_core` + a thin WASI/browser runtime shim (single-threaded cooperative scheduler for `scope`/`spawn` on WASM, deterministic `Float64` canonical NaNs preserved).
- **Exit Gate:** Compile and execute Rain `std.Json`, `std.Http`, `std.Crypto`, and `std.Regex` test suites inside `wasmtime` with identical checksums to native builds.

#### Phase 3C — Windows Support (`x86_64-windows-msvc` / `clang-cl`)
- **Goal:** Make Rain a first-class cross-platform desktop and CLI language across macOS, Linux, and Windows.
- **Scope:**
  - Implement `runtime/rain_rt_win32.c`: Win32 file/directory handles (`CreateFileW` + path-escape defense), `WSAPoll`/IOCP evented networking, `SRWLOCK`/`CONDITION_VARIABLE` cowns, `VirtualAlloc` bottom-guard fiber stacks, `BCryptGenRandom` entropy, and `CreateProcessW` subprocesses.
  - Update `tools/rain.py` driver, `ar`/`llvm-lib`, PE/COFF FFI symbol/constructor auditing, and `.github/workflows/{ci,release}.yml` for `windows-latest`.
- **Exit Gate:** Fast-tier verification suite and FFI audit tests pass natively on `windows-latest` CI runner; release workflow publishes `x86_64-windows` archives alongside macOS and Linux.

---

### Phase 4 — Domain Ecosystems Built *In* Rain

Once Phases 1–3 are in place, higher-level frameworks live cleanly as external Rain packages with zero compiler specialization:

1. **Web Framework Kit (`rain-web`):** Router, typed middleware, cookies/sessions, HTML templating, WebSockets, TLS 1.3, and SQLite/Postgres pools over Rain's uncolored `Evented` fibers—with full VOPR simulation of entire HTTP applications under crashes and network faults.
2. **Lean Native GUI Kit (`rain-ui`):**
   - Pure-Rain arena-backed Flexbox/Grid layout engine (`Arena(Node)` + `Handle(Node, r)`), Elm-style retained tree and message dispatch, hit-testing, and deterministic headless PNG/tree testing (~10k–15k LOC).
   - Thin audited C/ObjC platform backend wrapping **SDL3 + Skia** (cross-platform) or **AppKit + CoreText + Metal** (macOS-native) rather than reimplementing millions of lines of font shaping, GPU backends, and OS accessibility from scratch.
3. **Graphics / Audio / Systems Kits:** Thin audited wrappers over `sokol` / `SDL3` / `WebGPU` / `Metal` unlocked directly by Phase 2A and Phase 1B.

---

## 5. Recommended Execution Order for Next Sessions

Work strictly one sub-phase at a time, starting each with `/plan`:

1. **Start here -> Phase 1A (`Owned` heap containers + nested `List`/`Map`):** Highest immediate daily-ergonomics payoff across every future Rain program.
2. **Phase 1B (`[T; N]` fixed arrays + `u8..u64`/`f32` scalars):** Unlocks clean low-level systems/crypto/codec code and eliminates workarounds like `std/crypto.rain`'s `sha256_k` ladder.
3. **Phase 1C (lift 16 MiB cap) + Phase 1D (expression `if`/`match`, storable `fn` pointers, `derive(Clone, Json)`):** Completes the "feels better than Rust" daily-driver core.
4. **Phase 2A + 2B (generalized audited FFI + `rain build --lib`):** Unlocks the entire C/OS ecosystem and incremental adoption in existing codebases.
5. **Phase 2C + 2D (`std.Time`/`Regex`/`Csv` + `rain-sqlite`/`crypto`/`zip`),** then **Phase 3 (Freestanding -> WASM -> Windows)** and **Phase 4** driven by real projects.
