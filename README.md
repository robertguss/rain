# Rain

**An experimental, agent-first, formally verified native systems programming language — designed and tested in the open from day one.**

> **Status: Phase 0 — Research & Empirical Spike Lab.**
> Rain has no locked syntax or compiler yet. Every major architectural choice (memory model, concurrency, native codegen, caching, and formal verification) is being researched from current 2024–2026 PL literature and pressure-tested via small, executable spikes in [`spikes/`](spikes/README.md) before locking a specification.

---

## Why Rain Exists

Modern systems programming forces painful trade-offs:
- **C and C++** offer raw speed and fast-ish iteration, at the cost of pervasive memory unsafety and undefined behavior.
- **Rust** proves static memory safety without GC is viable, but pays heavily in `'a` lifetime friction, slow LLVM/monomorphization/proc-macro compile loops, multi-gigabyte per-repo `target/` directories, ambient OS authority in dependencies, `async`/`await` function coloring, and affine (leak-permitting) resource types.
- **Emerging AI-agent languages** mostly target high-level VMs or WebAssembly and rely on syntax gimmicks that hurt human readability.

**Rain's thesis:** Design a **versatile, insanely fast, maximum-safety native systems language** where:
1. **AI agents are the primary authors**, yet humans can read, audit, and enjoy every line.
2. **Safety goes beyond Rust** — static memory safety without `'a` lifetime soup, leak-free linear resources, deadlock-free and data-race-free concurrency, zero ambient authority, and formal verification in **Lean 4** and **TLA+**.
3. **Compile loops are sub-second and leave zero repo disk bloat** — fast dev codegen, optimizing release builds, and a single global content-addressed cache instead of per-project `target/` folders.
4. **No premature dogma** — every core design choice is validated with working spikes, formal models, benchmarks, and blind AI-agent trials.

---

## Repository Map

- **[`docs/decisions/000-mission-and-spike-plan.md`](docs/decisions/000-mission-and-spike-plan.md)** — Full origin record: how Rain differs from sibling languages Mo and Dana, alternatives considered, red-team critiques, and the 4-spike lab plan.
- **[`docs/research/01-memory-safety-landscape.md`](docs/research/01-memory-safety-landscape.md)** — 2024–2026 academic & industry survey of 9 memory-safety models, empirical 2026 AI-agent verification studies, red-team failure modes, and the 4 composable design dials.
- **[`docs/research/02-concurrency-and-effects.md`](docs/research/02-concurrency-and-effects.md)** — 2024–2026 safe systems concurrency research: Behaviour-Oriented Concurrency (`cowns`), DORADD, lexical effect handlers (`Weir`), `DRFCaml`, and formal verification.
- **[`docs/research/03-fast-compilation-and-caching.md`](docs/research/03-fast-compilation-and-caching.md)** — Why Rust compiles slowly and bloats disks, and proven compiler architectures (TPDE, Cranelift, Zig incremental linking, global stencil caching) to fix both.
- **[`docs/research/04-formal-verification-infrastructure.md`](docs/research/04-formal-verification-infrastructure.md)** — Audit of Google DeepMind's `formal-papers` (`PaperLib`, `KernelCheck.lean`, `Axioms.lean`) and `leanprover/cslib` (`v4.36.0`) for Rain's Lean 4 verification stack.
- **[`spikes/README.md`](spikes/README.md)** — Public spike lab: the 3 versatile benchmark workloads, evaluation rubric, and all executable experiments.
- **[`AGENTS.md`](AGENTS.md)** — Working rules and evidence standards for agents contributing to Rain.
