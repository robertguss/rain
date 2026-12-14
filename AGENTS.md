# AGENTS.md

Working guidelines for AI agents collaborating on Rain.

## Current Phase: Remediation Roadmap Complete (`0.8.2-dev`, Phases 0–4 Done; C17 Stage-0 Retained)

Rain has completed the locked remediation roadmap in [`docs/ROADMAP.md`](docs/ROADMAP.md) — **Phases 0–3** (Stage-0 soundness & runtime/crypto fixes, `stage1/` pruning, Stage-0 hygiene, `~2 min` `--tier fast` verification, fail-loud `RAIN_SIM_EV_MAX`, mutation-tested `http_gateway`/`edge_proxy` VOPR invariants, multi-module `--emit-certs` with `R902` completeness, honest `33` core + `5` structural Lean reporting, strengthened ABBA `RainCownRuntime.tla`, reproducible `benchmarks/`, executed `DiagnosticFixHint` checks, `Evented` runtime hardening with zero `--release` alloc atomics, Linux `close_range`/`/proc/self/fd` `proc_run` fallback, offloaded addr DNS, unified `1M` FD / 2-VMA fiber stacks, separate `site/` builder, cached/debounced `rain lsp` with unqualified completions, compiler-backed `rain diff` with `handler_deltas`, schema-validated/timed `rain mcp`, and generalized `std/` modules) and **Phase 4** (decision locked to keep zero-dependency C17 Stage-0 `rainc` as Rain's sole compiler and defer self-hosting until external dogfooding stabilizes the language).

Authority order (highest first):
1. [`docs/CHARTER.md`](docs/CHARTER.md) — Architectural pillars, non-goals, and pre-1.0 SemVer policy.
2. [`docs/REFERENCE.md`](docs/REFERENCE.md) — Current Rain syntax and static semantics contract.
3. [`docs/STYLE.md`](docs/STYLE.md) — Rain TigerStyle engineering, assertion, arena, and function-cap rules.
4. [`docs/ROADMAP.md`](docs/ROADMAP.md) — Locked Phases 0–4 remediation roadmap and exit gates.

Do not violate any locked Charter decision without explicit human approval. Keep only essential living docs in the repo — no archive folders or point-in-time reports (git history is the archive) — and update the living docs as each phase lands so documentation always matches code truth.

## Code & Verification Rules

- **Zero code comments** in any source file (`.c`, `.h`, `.y`, `.lean`, `.py`, `.tla`, `.cfg`, `.rain`). Capture rationale and evidence in Markdown living docs, executable assertions, and commit messages instead.
- **Zero repo build bloat:** Never commit build caches, `.o` files, `.lake/`, `target/`, or binaries. Place all temporary outputs in `/tmp` or `~/.cache/rain`.
- **Rain TigerStyle (`docs/STYLE.md`):** Zero external C dependencies in `src/` and `runtime/`, `-std=c17 -Wall -Wextra -Werror`, `<= 70` lines per C function in `src/` and `runtime/`, `<= 100` columns per line across `src/`, `runtime/`, `grammar/`, `tools/`, `site/`, and `formal/*.py`, upfront bounded bump arena (`RainArena`), explicit loop/recursion bounds (`RAIN_AST_DEPTH_MAX`), paired assertions + `_Static_assert`, and verified under `-fsanitize=address,undefined` (ASan + UBSan).
- **Hardened Lean 4 hygiene:** `-DwarningAsError=true -DautoImplicit=false`, `0 sorry`, constructive/`propext` axioms, and pass `formal/kernel_check.py --test-tamper` (rejecting `unsafe`, `@[implemented_by]`, `@[csimp]`, `@[extern]`, `import all`, and baseline theorem weakening).
- **Syntax gate:** `grammar/rain.y` is the non-normative GNU Bison 3.8+ IELR(1) conflict-freedom oracle (`%define lr.type ielr`, `%expect 0`) cross-checked via differential parse parity against normative `src/parse.c` (`grammar/check_grammar.py`).
- **Unbounded pre-1.0 SemVer (`docs/CHARTER.md` §3):** `0.<minor>.<patch>` (`0.9` -> `0.10` -> `0.11` ..., `-dev` between tags, `RAIN_VERSION` in `tools/rain.py` as single source of truth; never roll over to `1.0.0` without explicit human approval).
- **Irrefutable verification:** Every phase ships automated positive and negative tests that are executed and reported honestly, without weakening assertions or masking gaps.
