# Research 02: 2024–2026 Safe Systems Concurrency and Effect Models

Concurrency is a first-class pillar of Rain — not an afterthought. A versatile native systems language must support multi-core CPU parallelism, high-concurrency network/disk I/O (`kqueue` / `io_uring`), and safe shared state **without** data races, deadlocks, or Rust's `async`/`await` + `Pin` function-coloring friction.

---

## 1. Behaviour-Oriented Concurrency (BoC / `cowns`)

Developed in Microsoft Research's **Project Verona** ([Publications](https://microsoft.github.io/verona/publications.html), [Luke Cheeseman PhD Thesis, Aug 2024](https://spiral.imperial.ac.uk/server/api/core/bitstreams/626cd32d-0110-4966-b9d8-0aa763af2c6e/content), OOPSLA 2024, [LNCS 2025](https://doi.org/10.1007/978-3-032-05291-9_7)):

- **Core primitives:**
  - `Cown(T)` ("concurrent owner"): wraps an isolated value or region so it has a single entry point.
  - `when(c1, c2, ...) { ... }`: spawns a *behaviour* that executes atomically once **all** requested `cowns` are available, in strict causal spawn order (for overlapping cown sets).
- **Guarantees by construction:**
  - **Data-race freedom:** Only one running behaviour holds exclusive access to a `cown` at any moment.
  - **Deadlock freedom:** Behaviours acquire all required `cowns` atomically and cannot block to acquire additional `cowns` mid-body, eliminating lock-ordering cycles mathematically.
  - **Multi-resource atomicity:** Solves the classic actor problem (e.g., transferring money atomically between `account_a` and `account_b` without distributed two-phase hacks).
  - **Deterministic parallel execution:** Extended in **DORADD** (PPoPP 2025, [Verona Publications](https://microsoft.github.io/verona/publications.html)) for microsecond-scale deterministic parallelism.
- **Orthogonality:** BoC only requires the underlying memory model to guarantee **heap isolation** (every `cown`'s contents have a single owning root). Both MVS + Isolated Arenas and lexical region ownership satisfy this requirement directly.
- **Formalization fit:** The `cown` acquisition protocol and causal spawn ordering are ideal targets for **TLA+** model checking (verifying deadlock-freedom, mutual exclusion, and liveness).

---

## 2. Lexical Effect Handlers for Zero-Coloring I/O & Panic-Freedom

Demonstrated in **[Weir (2026)](https://weir-lang.org/)**:

- **Every side effect lives in the function signature** (`with Net, Alloc, Throw<Err>`), and callers choose the execution policy lexically (`with Blocking { ... }` vs. `with Evented { ... }`).
- **One function color (no `async` / `.await`):** Suspension is an effect rather than a split function world. The exact same network function compiles to blocking OS threads or an `io_uring` state machine with statically known frame sizes.
- **Native speed:** Weir reported **1.34M HTTP req/s** on 8 cores over `io_uring` (matching hand-written C on `liburing` at 1.33M and ahead of Tokio at 1.16M).
- **`Panic` as an explicit effect:** A function without `Panic` in its effect row cannot trap or overflow — turning panic-freedom from a Clippy lint into a type-checked language guarantee.
- **Formal verification:** Weir pairs its checker with a partial **Lean 4** soundness proof plus runtime monitors and fuzzing.

---

## 3. Complementary Safe Concurrency Research (2024–2026)

- **DRFCaml / OxCaml Modal Concurrency ([POPL 2025](https://dl.acm.org/doi/10.1145/3704859)):** Adds `portable` (safe to cross threads) and `uncontended` (exclusive mutable access) modes plus GhostCell-inspired **Capsules** and reader-writer locks, proven sound in Iris/Rocq. Lets ordinary sequential data structures become thread-safe without rewriting their internals.
- **Capture Separation Calculus / System CSC ([OOPSLA 2024](https://doi.org/10.1145/3649853)) & System Capybara ([arXiv:2607.09383, July 2026](https://arxiv.org/abs/2607.09383)):** Proves data-race freedom and fork-join confluence via capability capture tracking, mechanized in **Lean 4**.
- **Refined Multiparty Session Types ([Zhou Thesis, 2024](https://spiral.imperial.ac.uk/server/api/core/bitstreams/38cee6fa-319a-488e-969d-fd8302f78f98/content)):** Static protocol checking with payload refinements for structured message-passing concurrency.

---

## 4. Open Questions for Spike 2

1. **BoC (`cowns`) vs. Scoped Threads + Channels:** How ergonomic is `when(a, b)` for synchronous request/reply patterns, backpressure, and cancellation compared to structured scoped threads + bounded channels?
2. **Effect Rows vs. Capability Parameters:** Does Weir-style `with Net, Panic` play better with AI agents than Mo/Austral-style explicit capability parameters, or do effect rows add annotation noise?
3. **Formal TLA+ Proof:** Can we prove our exact Rain scheduler (combining work-stealing, `cowns`, and bounded cancellation) is deadlock-free and race-free in TLA+ before writing runtime code?
