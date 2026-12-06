# AGENTS.md

Working guidelines for AI agents collaborating on Rain.

## Current Phase: Phase 0 — Empirical Spike Lab

Rain is in open architectural exploration. Do not lock syntax, build a monolithic compiler, or skip empirical comparison. Every major design choice must be backed by:
1. Current primary research (2024–2026 papers, benchmarks, and real implementations — cite exact URLs).
2. Executable spikes under `spikes/` tested against the standard versatile workloads in `spikes/README.md`.
3. Formal evidence where applicable (Lean 4 proofs, TLA+ models, runnable checkers, and real timings).
4. Honest reporting of failures, trade-offs, and regressions.

## Code & Documentation Rules

- **Zero code comments** in any source file (`.lean`, `.py`, `.rs`, `.zig`, `.c`, `.tla`, `.rain`, etc.). Capture rationale, design trade-offs, and evidence in Markdown files instead.
- **KISS and YAGNI:** Keep files, functions, and spikes tight, self-contained, and focused on answering one clear architectural question at a time.
- **No vestigial code:** When deleting or replacing an experiment or implementation, leave no dead references behind.
- **Irrefutable verification:** Every spike must include automated checks (positive acceptance cases, negative rejection cases, Lean/TLA+ verification commands, or benchmarks) that are actually executed and reported honestly.
- **Zero repo build bloat:** Keep temporary build outputs in `tmp/` or `/tmp` and never commit build caches or binaries.
