# Rain Charter

This document is the highest-authority architectural and governance charter for Rain. Every locked decision below is backed by cited 2024–2026 research in [`docs/research/`](research/) and executable empirical evidence in [`spikes/`](../spikes/README.md).

---

## 1. Mission & Positioning

Rain is a **versatile, agent-first, formally verified native systems programming language**. It targets networking, high-concurrency servers, storage engines, databases, real-time/media pipelines, embedded tools, compilers, and VMs — anywhere C, C++, or Rust is used today — while remaining calm and enjoyable for humans to read and audit.

**Core Non-Negotiables:**
1. **Faster, cleaner, and safer than Rust** — zero GC pauses, exact memory layout control, zero `'a` lifetime soup, leak-proof linear resources, deadlock-free concurrency, zero ambient authority, and statically proved `Panic`-freedom.
2. **Sub-second compile loops and 0 bytes of repo build bloat** — no per-project `target/` directories, no proc macros, no `build.rs`, and one global content-addressed LRU-capped cache (`~/.cache/rain`).
3. **Formally verified foundations** — mechanized Lean `v4.36.0` soundness proofs protected by `KernelCheck`-style anti-cheating baseline locks, paired with exhaustive TLA+ TLC runtime scheduler models.
4. **Built for AI agents as primary authors** — unambiguous Bison LR(1) grammar, uniform rules, structured `--json` diagnostics with exact source lines and concrete fix hints, and a first-class `--forbid-comments` compiler/formatter policy enforced across Rain's own repository.

---

## 2. The Six Locked Architectural Decisions

### Decision 1 — Memory Model: MVS + Inferred Lexical Regions + Pointer-View / Arena-Handle Split
Backed by [Spike 1](../spikes/01-memory-and-views/REPORT.md) and [Spike 4](../spikes/04-agent-convergence/REPORT.md):
- **Everyday calls (90% of code):** Flat call-site parameter modes (`read`, `inout`, `take`), zero nested `borrow` blocks, zero `[r]` annotations at call sites, and compile-time aliasing exclusion (`inout`+`inout` and `inout`+`read` conflicts rejected).
- **Opt-in inferred lexical regions (10% of code):** Functions returning zero-copy views (`fn parse[r](buf: read[r] Bytes) -> Result(RequestView(r), Int)`) or branding arena handles (`Handle(T, r)`) declare `[r]` on signatures while callers keep flat syntax (`parse(read raw)`).
- **Strict separation of Interior Pointer Views vs. Arena Handles** (proven necessary in Spike 4):
  - **Pointer Views (`Slice(r)` and structs containing `Slice(r)`):** Freeze owner against **both** `inout`/reassignment (`R103`/`R104`) and `take`/move (`R106`).
  - **Arena Handles (`Handle(T, r)`):** Permit `inout` mutation on the owning `Arena(T)` (enabling cyclic graphs and dynamic DAGs), while still statically forbidding `take`/move/free (`R106`), reassignment (`R103`), scope escape (`R105`), thread transfer (`R108`), and wrong-arena mix-ups (`R109`).

### Decision 2 — Strict Linear Resources & Uniform `with` Scoping
- Types fall into explicit, documented categories: **`Free`** (`Int`, `Bool`, `Unit`, `Slice(r)`, `Handle(T, r)`, `Cown(T)`, all-`Free` `value struct`s, and all-`Free` region view structs), **`Owned`** (move-only: `Bytes` and plain `struct`s), and **`Linear`** (`Arena(T)`, `linear struct`s — must be consumed exact once across normal exit, `if`/`else`, and `try` early returns).
- Structured linear cleanup uses explicit, uniform syntax: `with var x = expr { ... } close close_fn(take x)` (or immutable `with x = expr { ... } close close_fn(take x)`).
- Fallible `Result(T, E)` values are `must_use`; callers must unwrap (`try`), bind, return, or explicitly discard with `_ = expr`.

### Decision 3 — Safe Concurrency: BoC `Cown`s + Structured `scope` + Lexical Effects
Backed by [Spike 2](../spikes/02-concurrency-and-effects/REPORT.md):
- **Shared mutable state:** Behaviour-Oriented Concurrency `Cown(T)` + `when (a, b) { ... }` replaces raw mutexes. Deadlock-free and data-race-free by construction (proved in TLA+ across all spawn orderings and in Lean 4 for all $N$). Runtime uses an **inline canonical fast path + adaptive spin-then-park** rather than forcing every `when` through an async queue.
- **CPU fork-join parallelism:** Structured `scope { spawn [reads, var writes] { ... } }` allows zero-copy read-only borrowing of outer stack data while statically rejecting sibling write/read data races.
- **Zero-coloring I/O & `Panic`-freedom:** Lexical effect rows (`with Net, Alloc, Panic`) + lexical handlers (`handle Net with IoUring` / `Blocking`) eliminate `async`/`await` function coloring and prove functions omitting `Panic` cannot trap or overflow.

### Decision 4 — Zero-Ambient Capabilities & Audited C-ABI FFI
- No ambient filesystem, network, clock, randomness, environment, or process authority; capabilities enter explicitly via typed parameters or effect rows.
- External native libraries (TLS, SQLite, compression, OS syscalls) live strictly behind audited, isolated C-ABI FFI declarations (`extern fn`), never leaking unsafety into ordinary Rain modules.

### Decision 5 — Compilation Architecture: Dual-Tier C17 + Global Content-Addressed LRU Cache
Backed by [Spike 3](../spikes/03-codegen-and-cache/REPORT.md):
- **Zero per-repo `target/` directories:** All `.o` stencils and linked executables live inside one global cache (`$RAIN_CACHE_DIR`, default `~/.cache/rain`) with a hard byte ceiling and deterministic LRU eviction, shared automatically across all workspaces on the machine.
- **Interface-hash cutoff:** Module body edits whose public interface hash is unchanged never invalidate downstream modules.
- **Dual-tier codegen:** Clean C17 emission compiled via `clang -O0` (dev, ~100 ms incremental) and `clang -O3 -flto=thin` (release, matching `rustc --release` speed with smaller binaries). Later phases may add an in-process TPDE/Cranelift JIT for `< 20 ms` `rain test` runs while preserving exact C17/Lean parity.
- **Zero `build.rs` and zero procedural macros:** Eliminates compile-time serial bottlenecks and build-time supply-chain attacks.

### Decision 6 — Bootstrap & Anti-Cheating Formal Verification Gates
Backed by [Research 04](research/04-formal-verification-infrastructure.md):
- **Stage-0 bootstrap compiler (`rainc`):** Written in clean, zero-dependency **C17** (`-std=c17 -Wall -Wextra -Werror`, verified under ASan + UBSan, built outside the repo in cache/`/tmp`) — delivering sub-second compiler rebuilds, 0 bytes of repo bloat, and a direct path to Stage-1 self-hosting in Rain.
- **Unambiguous syntax gate:** Executable GNU Bison 3.8+ LR(1) grammar (`grammar/rain.y`) with `%expect 0` shift/reduce and `%expect-rr 0` reduce/reduce conflicts.
- **Hardened Lean `v4.36.0` verification gate:** Zero `sorry`, `-DwarningAsError=true -DautoImplicit=false`, automated axiom audit, and a **`KernelCheck`-style locked theorem baseline** preventing agents from weakening soundness theorems or sneaking `unsafe`/`@[implemented_by]` overrides. Phase 2+ expands onto `leanprover/cslib` and audited `PaperLib` (`SeparationAlgebra`, `Linearizability`).
- **TLA+ TLC runtime models:** Runtime concurrency scheduler changes must pass exhaustive TLC model checking before merge.
- **Comments policy (v0.2 Charter Amendment — Option A):** Single-form `//` line comments are valid Rain syntax for external users (while `/*`, `#`, and `--` remain illegal). Rain provides a built-in `--forbid-comments` flag on `rain check`/`build`/`run`/`test`/`format` that is **strictly enforced across 100% of this repository** (`src/`, `tools/`, `grammar/`, `formal/`, `examples/`, `stage1/`, `tests/`), keeping all repo rationale in Markdown specs, formal theorems, assertions, and commit messages.

---

## 3. Versioning Policy

Rain uses **unbounded pre-1.0 Semantic Versioning (`0.<minor>.<patch>`)** modeled on Zig:

- **No rollover at `0.9`:** Minor versions are unbounded integers — `0.9.x` is followed by `0.10.x`, `0.11.x`, `0.12.x`, and so on. Reaching `0.9` does **not** imply proximity to `1.0`.
- **Release cadence:**
  - `0.<minor>.0` is reserved for major architectural milestones.
  - `0.<minor>.<patch>` (`0.8.1`, `0.8.2`, …) covers incremental fixes, tooling/CLI improvements, diagnostic tightening, and non-milestone slices.
  - `main` carries a `-dev` prerelease suffix (`0.8.0-dev`, `0.8.1-dev`, …) between tagged releases.
- **Single source of truth:** `RAIN_VERSION` in [`tools/rain.py`](../tools/rain.py) is the sole canonical version string shared across `rain version`, `rain lsp`, and `rain mcp`.
- **`1.0.0` graduation gate:** `1.0.0` is never an automatic sequential bump. It requires explicit human sign-off once core language semantics, standard library APIs, full Stage-1 self-hosting, IDE/doc introspection, and external-user stability are proven over time.
