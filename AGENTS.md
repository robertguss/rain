# AGENTS.md

Working guidelines for AI agents collaborating on Rain.

## Current Phase: Phase 1 — Foundation

Authority order (highest first):
1. [`docs/CHARTER.md`](docs/CHARTER.md) — Locked architectural pillars and non-goals.
2. [`docs/REFERENCE.md`](docs/REFERENCE.md) — Rain v0.1 syntax and static semantics contract.
3. [`docs/ROADMAP.md`](docs/ROADMAP.md) — Ordered milestones and exit gates.

Do not violate any locked Charter decision without explicit human approval.

## Code & Verification Rules

- **Zero code comments** in any source file (`.c`, `.h`, `.y`, `.lean`, `.py`, `.tla`, `.cfg`, `.rain`). Capture rationale, design trade-offs, and evidence in Markdown files instead.
- **Zero repo build bloat:** Never commit build caches, `.o` files, `.lake/`, `target/`, or binaries. Place all temporary outputs in `/tmp` or `~/.cache/rain`.
- **Stage-0 C17 hygiene:** Zero external dependencies, `-std=c17 -Wall -Wextra -Werror`, tight focused files/functions, and verified under `-fsanitize=address,undefined` (ASan + UBSan).
- **Hardened Lean 4 hygiene:** `-DwarningAsError=true -DautoImplicit=false`, `0 sorry`, constructive/`propext` axioms, and pass `formal/kernel_check.py` (rejecting `unsafe`, `@[implemented_by]`, `@[csimp]`, `@[extern]`, `import all`, and baseline theorem weakening).
- **Unambiguous syntax gate:** `grammar/rain.y` must compile cleanly under GNU Bison 3.8+ with `%expect 0` and `%expect-rr 0`.
- **Irrefutable verification:** Every milestone must ship automated positive and negative tests that are executed and reported honestly.
