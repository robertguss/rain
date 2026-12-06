# Rain Empirical Spike Lab

Every core design decision in Rain is tested with small, throwaway, executable spikes **before** we lock the language specification. All spikes stay in git so our future selves and external readers can inspect the exact evidence behind every choice.

---

## The 3 Standard Versatile Workloads

To prevent over-fitting to any single domain (like compilers alone), every memory and concurrency spike is evaluated against the **exact same three systems workloads**:

1. **Workload 1 — Zero-Copy Streaming Protocol Parser + Ring Buffer**
   - Tests: zero-copy byte/string views, slice bounds safety, checked arithmetic / panic-freedom, zero hidden allocations, ergonomic iteration.
2. **Workload 2 — Concurrent Multi-Account / In-Memory KV Engine**
   - Tests: multi-threaded shared mutable state, atomic multi-resource updates (transfer between two accounts/keys), data-race freedom, deadlock-freedom, I/O concurrency without `async`/`await` coloring.
3. **Workload 3 — Dynamic Cyclic Task-DAG / Graph Scheduler**
   - Tests: cyclic/graph references, bulk vs. individual reclamation, "part-whole" ergonomics, thread handoff, and linear resource cleanup across early error returns (`try`).

---

## Evaluation Rubric

Every spike reports concrete, falsifiable numbers across four axes:

1. **Safety & Formal Proof Cost:** What bug classes are impossible at compile time vs. caught at runtime? How many lines and how much complexity does the **Lean 4** (type/memory soundness) or **TLA+** (concurrency/deadlock) proof require?
2. **Systems Expressiveness & Ergonomics:** What becomes effortless vs. genuinely awkward across all 3 workloads?
3. **AI-Agent Convergence:** How clear, local, and unambiguous are the rules and compiler diagnostics?
4. **Speed & Footprint:** Native runtime speed, compile latency (ms), and repo disk bloat (target: 0 bytes).

---

## Spike Directory

| Spike | Focus | Status |
| --- | --- | --- |
| [`01-memory-and-views/`](01-memory-and-views/REPORT.md) | Variant A (MVS + one-bit `local` views + isolated arenas + linear resources) vs. Variant B (Lightweight lexical region borrows, Austral/BoCa-style) + Lean 4 core soundness proofs | **Complete** (6/6 workloads, 22/22 negative tests, 8/8 zero-`sorry` Lean 4 theorems) |
| [`02-concurrency-and-effects/`](02-concurrency-and-effects/REPORT.md) | BoC (`cowns` + `when`) + zero-coloring lexical effects vs. structured scoped threads & mutexes + TLA+ TLC verification + Lean 4 proofs + native M3 Max benchmark | **Complete** (4/4 TLC models, 3/3 zero-`sorry` Lean 4 theorems, 3/3 workloads, 8/8 negative tests, 36/36 native bench runs) |
| [`03-codegen-and-cache/`](03-codegen-and-cache/REPORT.md) | Dual-tier C17+`clang` + global content-addressed LRU cache vs. Rust 1.98 (`cargo`) vs. Zig 0.17 on 20-module systems app (compile ms, 0-byte repo bloat, LRU cap, runtime parity) | **Complete** (7/7 binary checksum parity, 107 ms warm dev, 54.85 vs 54.77 ms release parity, 0 B repo bloat, hard LRU cap verified) |
| [`04-agent-convergence/`](04-agent-convergence/REPORT.md) | Unified prototype (`Variant A+` + BoC + Effects + `--json`) + blind fresh subagent trial across 4 tasks with append-only telemetry | **Complete** (18/18 self-tests; blind agent 1st-attempt pass on Tasks 1–3 & 1-turn 5-bug repair on Task 4; caught & fixed real `Handle` vs `Slice` rule!) |
