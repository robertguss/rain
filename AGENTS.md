# AGENTS.md

Working guidelines for AI agents collaborating on Rain.

## Current Phase: Rain v0.8 Complete (`v0.8-0` – `v0.8c`: Installable Relocatable `rain` CLI & Homebrew Packaging, `18/18` `RepairSafety` Diagnostic Verification, Blind v0.8 Agent Trial, Arena-Grown Dynamic Compiler Tables, Linear-Safe `map_err` & Typed `std/` + `Tls` Error Enums, Work-Stealing M:N Fibers & Bulk TLS 1.3 FFI, and `37/37` Lean 4 Proofs with `--emit-certs`)

Authority order (highest first):
1. [`docs/CHARTER.md`](docs/CHARTER.md) — Locked architectural pillars and non-goals.
2. [`docs/REFERENCE.md`](docs/REFERENCE.md) — Rain v0.8 syntax and static semantics contract.
3. [`docs/STYLE.md`](docs/STYLE.md) — Rain TigerStyle engineering, assertion, arena, and function-cap rules.
4. [`docs/ROADMAP.md`](docs/ROADMAP.md) — Ordered milestones and exit gates.

Do not violate any locked Charter decision without explicit human approval.

## Code & Verification Rules

- **Zero code comments** in any source file (`.c`, `.h`, `.y`, `.lean`, `.py`, `.tla`, `.cfg`, `.rain`). Capture rationale, design trade-offs, and evidence in Markdown files instead.
- **Zero repo build bloat:** Never commit build caches, `.o` files, `.lake/`, `target/`, or binaries. Place all temporary outputs in `/tmp` or `~/.cache/rain`.
- **Rain TigerStyle (`docs/STYLE.md`):** Zero external dependencies, `-std=c17 -Wall -Wextra -Werror`, `<= 70` lines per C function, `<= 100` columns per line in `src/`, upfront bounded bump arena (`RainArena`), explicit loop/recursion bounds (`RAIN_AST_DEPTH_MAX`), paired assertions + `_Static_assert`, and verified under `-fsanitize=address,undefined` (ASan + UBSan).
- **Hardened Lean 4 hygiene:** `-DwarningAsError=true -DautoImplicit=false`, `0 sorry`, constructive/`propext` axioms, and pass `formal/kernel_check.py` (rejecting `unsafe`, `@[implemented_by]`, `@[csimp]`, `@[extern]`, `import all`, and baseline theorem weakening).
- **Unambiguous syntax gate:** `grammar/rain.y` must compile cleanly under GNU Bison 3.8+ with `%define lr.type ielr` and `%expect 0` (0 shift/reduce, 0 reduce/reduce conflicts).
- **Unbounded pre-1.0 SemVer (`docs/CHARTER.md` §3):** `0.<minor>.<patch>` (`0.9` -> `0.10` -> `0.11` ..., patch bumps for incremental slices, `-dev` on `main` between tags, `RAIN_VERSION` in `tools/rain.py` as single source of truth; never roll over to `1.0.0` without explicit human approval).
- **Irrefutable verification:** Every milestone must ship automated positive and negative tests that are executed and reported honestly.
