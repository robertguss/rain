# Decision 000: Vision, Positioning, and the 4-Spike Lab

**Date:** 2026-12-05
**Status:** Active (Phase 0 Exploration)

---

## 1. Context & Sibling Languages

Rain is the third language in an agent-first family alongside **Mo** and **Dana**, each solving a fundamentally different problem:

| Language | Primary Domain | Runtime / Memory Model | Explicit Non-Goals |
| --- | --- | --- | --- |
| **Mo** | Living software: web apps, APIs, CLIs, BEAM-style actors & durable services | Value semantics + Perceus RC/reuse, bytecode VM (Cranelift JIT later) | OS kernels, drivers, bare metal, desktop GUIs, 2D/3D engines |
| **Dana** | Regulated declarative ETL pipelines where sensitive records stay hidden from the agent | Acyclic DAG, single typed IR, IFC confidentiality & integrity labels | General-purpose programming, ambient I/O, apps |
| **Rain** | **Versatile native systems programming** — networking, concurrent servers, databases, storage engines, media/real-time pipelines, embedded tools, compilers & VMs | Zero-GC native machine code (exact ownership + concurrency model under empirical spike testing) | High-level scripting, ambient authority, hidden GC pauses |

### Key Course Correction: No Myopic Over-Fitting

During initial brainstorming, we noted that Rain could *eventually* be capable of replacing the Rust implementations under Dana and Mo. While that remains an attractive future stress test, we explicitly decided **not** to design Rain narrowly around compilers or AST arenas. Rain must be a **genuinely versatile general-purpose systems language** where networking, high-concurrency servers, real-time/streaming parsers, databases, and low-level libraries are all first-class citizens.

---

## 2. Alternative Directions Considered

Before choosing native systems programming, we evaluated four distinct directions:

1. **Direction A — Agent-First Native Systems ("Better Rust, Fraction of the Complexity")** *(Chosen)*
   - Insanely fast native binaries, maximum static + formal safety, first-class safe concurrency, sub-second compile times, zero per-repo `target/` bloat.
2. **Direction B — Deterministic Distributed Systems Language** *(Deferred / borrow ideas)*
   - Native TigerStyle bounded memory + session types + built-in fault-injecting simulation (VOPR). Bounded memory and deterministic testing ideas can inform Rain rather than narrowing Rain to only distributed systems.
3. **Direction C — Safe Unified CPU + GPU / SIMD Compute Language** *(Not chosen)*
   - Shape-checked host + Metal/Vulkan kernels. High hardware-backend surface area; distinct domain.
4. **Direction D — Native Local-First UI & Graphics Language** *(Saved for a potential future language)*
   - Fills the desktop GUI gap Mo explicitly evicted, with millisecond hot-reload and headless visual verification for agents. Exciting, but better kept as its own focused follow-up project.

---

## 3. Core Requirements for Rain

1. **Designed for AI agents as primary authors, pleasant for humans to read:**
   - Unambiguous grammar, uniform mental model, structured machine-repairable diagnostics, minimal pointer/wrapper dialect soup.
2. **Insanely fast native performance:**
   - Zero stop-the-world GC, exact memory layout control, zero hidden allocations, C/Rust-class release binaries.
3. **Maximum safety — exceeding Rust where Rust falls short:**
   - Memory safety and data-race freedom without `'a` lifetime friction.
   - Deadlock-freedom and/or verified concurrency protocols.
   - Leak-free linear resources (Higher RAII) where cleanup/commit matters.
   - Zero ambient authority (capability security) and zero build-time code execution (no `build.rs`, no proc macros).
   - Panic-freedom / checked math and bounds.
4. **Formally verified foundations:**
   - Mechanized core type & memory safety proofs in **Lean 4**.
   - Concurrency scheduler and protocol models verified in **TLA+**.
5. **Sub-second compile loops and zero hard-drive bloat:**
   - Fast single-pass / fast-ISel dev backend + optimizing release backend.
   - One global, content-addressed, LRU-bounded build cache (no per-repo multi-gigabyte `target/` directories).

---

## 4. Critical Red-Team Adjustments Already Made

Before writing a single line of language code, literature review exposed real pitfalls in our initial instincts:

- **Walked back putting Z3/Flux SMT solving into the default edit/compile loop:** PLDI 2025 empirical studies ([Gamboa et al.](https://dl.acm.org/doi/full/10.1145/3729327)) showed liquid/Horn SMT solvers cause severe compile-time blowups and opaque timeouts on larger programs, directly colliding with Rain's sub-second compile goal. Default `rain check`/`rain build` must stay 100% deterministic and instant; deeper SMT/Lean proof obligations belong in an explicit `rain verify` pass.
- **Acknowledged the zero-copy view & part-whole trade-offs of pure second-class borrows:** Pure second-class borrows block Rust-style external iterators and zero-copy borrowed structs (`HttpRequest<'a>`), and pure arena handles require passing arenas down call chains and catch stale/wrong-arena handles at runtime. This is precisely why we are spiking **MVS + one-bit `local` view structs + arenas** *against* **lightweight lexical region borrows (Austral / OOPSLA 2025 BoCa)** rather than guessing.

---

## 5. The 4-Spike Empirical Lab Plan

All spikes live publicly in [`spikes/`](../../spikes/README.md) and are evaluated on the **same 3 versatile workloads** (zero-copy streaming parser + ring buffer, concurrent multi-account/KV engine, and cyclic task-DAG scheduler):

1. **Spike 1 — Memory & Views + Lean 4 Core** *(Starting first)*
   - Compare **Variant A** (Mutable Value Semantics + one-bit `local` view structs + isolated arenas/handles + linear resources) against **Variant B** (Lightweight lexical region borrows, Austral/BoCa-style) with runnable checkers, all 3 workloads, and mechanized Lean 4 core soundness sketches.
2. **Spike 2 — Safe Concurrency + TLA+ Verification**
   - Compare **Behaviour-Oriented Concurrency (`cowns` + `when`) + zero-coloring lexical effects** against **structured scoped threads + channels**, backed by a TLA+ deadlock/race-freedom model and a native multi-threaded throughput benchmark.
3. **Spike 3 — Native Codegen & Zero-Bloat Global Cache**
   - Benchmark dev compile latency, global content-addressed cache disk usage (zero bytes in repo), and native runtime performance vs `rustc -O3` and `clang -O3`.
4. **Spike 4 — Blind AI-Agent Convergence Trial**
   - Give a fresh agent with zero prior context a 1-page language guide and the winning prototype's compiler diagnostics, and measure first-pass and repair-loop success across all 3 workloads.
