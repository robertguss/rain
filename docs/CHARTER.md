# Rain Charter

This document defines the architectural pillars, non-goals, and versioning policy for Rain. For current language behavior see [`docs/REFERENCE.md`](REFERENCE.md); for active `0.13+` milestones see [`docs/STRATEGIC_ROADMAP.md`](STRATEGIC_ROADMAP.md) (and completed `0.9`–`0.12` remediation gates in [`docs/ROADMAP.md`](ROADMAP.md)).

---

## 1. Mission & Positioning

Rain is an experimental, pre-1.0 **native systems programming language** targeting networking, concurrent services, storage engines, and command-line systems tools — designed to remain readable and auditable for both humans and AI agents.

**Core Goals:**
1. **Predictable performance and compile-time safety without GC or lifetime soup** — flat call-site parameter modes (`read`, `inout`, `take`), opt-in signature-only regions (`[r]`), explicit linear resources, deadlock-free canonical lock ordering, explicit capabilities, and compile-time bounds/overflow checking.
2. **Fast compile loops and zero repository build bloat** — no per-project `target/` directories, no proc macros, no `build.rs`, and one global content-addressed LRU-capped cache (`~/.cache/rain`).
3. **Mechanized formal checks on core models** — constructive Lean `v4.36.0` proofs guarded by `formal/kernel_check.py` anti-tamper checks, paired with TLA+ TLC runtime scheduler models and explicit trust-boundary disclosure.
4. **Agent-friendly tooling & hygiene** — structured `--json` diagnostics with concrete fix hints and a `--forbid-comments` policy strictly enforced across Rain's own repository.

---

## 2. The Six Architectural Pillars

### Pillar 1 — Memory Model: MVS + Inferred Lexical Regions + Pointer-View / Arena-Handle Split
- **Everyday calls:** Flat call-site parameter modes (`read` immutable borrow, `inout` exclusive mutation, `take` move), zero nested `borrow` blocks, zero `[r]` annotations at call sites, and compile-time aliasing exclusion (`inout`+`inout` and `inout`+`read` conflicts rejected).
- **Opt-in inferred lexical regions:** Functions returning zero-copy views (`fn parse[r](buf: read[r] Bytes) -> Result(RequestView(r), E)`) or branding arena handles (`Handle(T, r)`) declare `[r]` on signatures while callers keep flat syntax (`parse(read raw)`).
- **Strict separation of Interior Pointer Views vs. Arena Handles:**
  - **Pointer Views (`Slice(r)` and structs containing `Slice(r)`):** Freeze owner against both `inout`/reassignment (`R103`/`R104`) and `take`/move (`R106`).
  - **Arena Handles (`Handle(T, r)`):** Permit `inout` mutation on the owning `Arena(T)` (enabling cyclic graphs and dynamic DAGs), while forbidding `take`/move/free (`R106`), reassignment (`R103`), scope escape (`R105`), thread transfer (`R108`), and cross-arena mix-ups (`R109`).

### Pillar 2 — Strict Linear Resources & Uniform `with` Scoping
- Types belong to explicit ownership classes: **`Free`** (`u8`, `u16`, `u32`, `u64`, `i8`, `i16`, `i32`, `Int`/`i64`, `f32`, `Float64`/`f64`, `Bool`, `Unit`, `Slice(r)`, `Handle(T, r)`, `PoolHandle(T, r)`, `Cown(T)`, `ExternPtr(Tag)`, non-capturing `fn(...)` and `extern "C" fn(...)` pointers, `[T; N]` of `Free` `T`, `wire` structs, `extern struct`s, all-`Free` `value struct`s, and all-`Free` region view structs), **`Owned`** (move-only, deterministically auto-dropped with zero implicit deep-cloning on containers: `Bytes`, `[T; N]` of `Owned` `T`, `List(T)`, `Map(K, V)`, `Set(K)`, `ByteBuf`, and structs/enums/`Result`s owning non-`Free` non-`Linear` fields), and **`Linear`** (`Arena(T)`, `FrozenArena(T)`, `Pool(T)`, `File`, `Dir`, sockets, and `linear struct`s — must be consumed exact once on every control-flow path and cannot be nested inside arrays or dynamic containers).
- Structured linear cleanup uses explicit uniform syntax: `with [var] x = expr { ... } close close_fn(take x)` or block-local `defer close_fn(take x)` / `errdefer close_fn(take x)` (also supported on `Owned` containers for deterministic early release).
- Fallible `Result(T, E)` values are `must_use`; callers must unwrap (`try`), match, bind, return, or explicitly discard with `_ = expr`.

### Pillar 3 — Safe Concurrency: Scoped `Cown`s + Structured `scope` + Lexical Effects
- **Shared mutable state:** Scoped `with cown name = init { ... }` + `when (read a, inout b) { ... }` replaces raw mutexes. Runtime acquisition sorts cown addresses canonically to prevent lock-ordering deadlocks, paired with static nested-`when` / ABBA checks (`R606`).
- **Structured fork-join & uncolored I/O:** `scope { spawn [reads, take moved, var writes] { ... } }` runs structured concurrent tasks backed by M:N cooperative fibers over `epoll` (Linux) / `kqueue` (macOS) when an evented `Net` handler is active — without `async`/`await` function coloring.
- **Lexical effects:** Effect clauses (`with Net, Files, Clock, Env, Stdio, Entropy, Process, Signal, Ffi, Panic`) and `handle` / `isolate` blocks separate pure computation from OS capabilities and trapping operations; real OS handlers are restricted to the entry module while libraries may install `Mock*` handlers or declare `with <Effect>`.

### Pillar 4 — Explicit Capabilities & Audited C-ABI FFI
- Capabilities enter explicitly through effect rows and lexical handlers (swappable with deterministic mocks in `test` and `rain sim`).
- External native C and macOS system libraries live strictly behind audited `extern fn ... with Ffi` declarations (paired with C17-layout `extern struct`s, nominal `ExternPtr(Tag)` handles, and non-capturing `extern "C" fn(...)` callback trampolines enforcing trap-barrier, thread/capability detachment, and inverse FP-state guards) verified against SHA-256-pinned `rain.ffi.json` manifests (`.c`, `.m`, `.a`, `"frameworks"`, and `-MMD` pinned headers), strict default constructor bans (`.init_array`/`__mod_init_func`/ObjC `+load`), root-only `"profile": "native_init"` opt-in flagged in `rain audit`, and bidirectional hardware FP-state (`MXCSR`/`x87cw`/`FPCR`) guards. Conversely, `export fn` + `rain build --lib [--shared]` compiles root Rain modules into collision-free static (`.a`) or shared (`.so`/`.dylib`) C libraries with an auto-generated C17/C++20 `.h` header, enforcing the same foreign-entry trap barrier, capability confinement, foreign-`pthread` unwind cleanup, and inverse FP-state/NaN guards.

### Pillar 5 — Compilation Architecture: C17 Backend + Global Content-Addressed LRU Cache
- **Zero per-repo `target/` directories:** Compiled objects, `-fPIC` `librain_rt` archives, `.raini` interfaces, linked executables, and cached `--lib` libraries/headers live inside `$RAIN_CACHE_DIR` (default `~/.cache/rain`) with LRU eviction.
- **Interface-hash cutoff:** Module edits that preserve the exported `.raini` interface hash avoid invalidating downstream objects.
- **Toolchain reality:** `rainc` (`src/`) and `librain_rt` (`runtime/`) are zero-dependency C17 (`-std=c17 -Wall -Wextra -Werror`); the `rain` CLI driver (`cli/`, bootstrapped via POSIX `sh` in `scripts/bootstrap.sh`) is a native compiled Rain binary invoking `rainc` and `clang` (`-O0` dev, `-O3` / ThinLTO release) with zero Python required in shipped runtime or install paths.
- **Zero `build.rs` and zero procedural macros.**

### Pillar 6 — Verification Gates & Repository Hygiene
- **Stage-0 reference compiler (`src/`):** Clean, zero-dependency C17 following [`docs/STYLE.md`](STYLE.md) and tested under ASan + UBSan + TSan.
- **Syntax oracle (`grammar/rain.y`):** Non-normative GNU Bison 3.8+ IELR(1) conflict-freedom oracle (`%expect 0` shift/reduce and reduce/reduce conflicts) verified via differential parse parity against `rainc`'s normative zero-dependency hand-written C17 parser (`src/parse.c`) in `grammar/check_grammar.py`.
- **Hardened Lean `v4.36.0` & TLA+ gates (`formal/`):** Zero `sorry`, `-DwarningAsError=true -DautoImplicit=false`, `propext`-only axioms, SHA-256 definition locks and tamper tests in `formal/kernel_check.py` (`44` locked theorems: `39` core proofs + `5` structural lemmas, `207` locked defs, `20` tamper checks), 128-bit multi-module `--emit-certs` (`arith_safe`, `bounded_arith_safe`, `width_fits`, `index_bounds`, `subslice_bounds`) with `R902` site completeness and `5/5` provenance tamper checks, plus two TLC models with `4` negative ablations in `formal/tla/`. Formal proofs verify abstract models and per-site `--emit-certs` deductions; the C17 compiler and runtime remain in the TCB.
- **Comments policy:** Single-form `//` line comments are valid Rain syntax for external users (`/*`, `#`, `--` are illegal). Passing `--forbid-comments` rejects `//` and is strictly enforced across 100% of this repository (`src/`, `runtime/`, `cli/`, `tools/`, `grammar/`, `formal/`, `examples/`, `std/`, `benchmarks/`, `site/`, `tests/`), keeping rationale in Markdown docs, executable assertions, and git commits.

---

## 3. Versioning Policy

Rain uses **unbounded pre-1.0 Semantic Versioning (`0.<minor>.<patch>`)** modeled on Zig:

- **No rollover at `0.9`:** Minor versions are unbounded integers (`0.9.x` -> `0.10.x` -> `0.11.x` ...). Reaching `0.9` does not imply proximity to `1.0`.
- **Release cadence:**
  - `0.<minor>.0` marks major architectural milestones.
  - `0.<minor>.<patch>` covers incremental fixes, soundness patches, tooling updates, and non-milestone slices.
  - Unreleased development commits carry a `-dev` suffix between tagged releases (current release: `0.14.0`).
- **Single source of truth:** `RAIN_VERSION` in [`cli/cli_version.rain`](../cli/cli_version.rain) is the sole canonical version string shared across `rain version`, `rain lsp`, and `rain mcp`.
- **`1.0.0` graduation gate:** `1.0.0` is never an automatic bump. It requires explicit human sign-off once soundness, runtime resilience, standard library APIs, and external-user stability are proven over time.
