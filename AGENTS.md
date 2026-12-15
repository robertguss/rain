# AGENTS.md

Working guidelines for AI agents collaborating on Rain.

## Current Phase: Phases 0–4 + Phase A Complete (`0.8.2-dev`; C17 Stage-0 Retained, Ready for Dogfooding)

Rain has completed the locked remediation roadmap in [`docs/ROADMAP.md`](docs/ROADMAP.md) — **Phases 0–4** (soundness, runtime/crypto hardening, `stage1/` pruning, `~2 min` `--tier fast` verification, mutation-tested VOPR, multi-module `--emit-certs`, Lean/TLA+ hardening, `Evented` runtime, generalized `std/`, and C17 Stage-0 retention) plus **Phase A** (Day-1 survival & bugfixes: `rain run -- ARGS...`, walk-up `rain.toml` + package-root imports, project-wide `rain test` with failure details, `RAIN_PANIC` backtraces + closure `#line`, `proc_run` child sigmask reset, `rain_tcp_read` monotonic deadline, `RAIN_SIM_MODE` env isolation, Linux `-fstack-clash-protection`, strict FFI `allow_san` audit, synced `rain mcp` sim schema, multi-line `rain format`, `rain lsp` `references` + `codeAction` + LRU cache eviction, `editors/vscode/` TextMate grammar, and `test_docs_site.py` wired into CI).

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
