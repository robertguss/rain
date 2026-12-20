# AGENTS.md

Working guidelines for AI agents collaborating on Rain.

## Current Phase: Phases 0–4 + Phases A, B1–B2, C, D, E, & F Complete (`0.12.0`; C17 Stage-0 Retained)

Rain has completed the locked remediation roadmap in [`docs/ROADMAP.md`](docs/ROADMAP.md) — **Phases 0–4**, **Phase A** (Day-1 survival & bugfixes), **Phase B1** (dogfood-driven compiler/runtime/CLI fixes, synchronous `when` `read`-captures, `try ... else ...`, arrow closures, `stderr`, hex literals, and `std.Str`), **Phase B2** (multi-package FFI composition + package-root `rain.ffi.json` discovery, `rain ffi pin`, `Float64`/`Slice(r)` C-ABI FFI, build-inputs-only `0644` `rain.lock`, `rain doc <ModuleName>`, non-cascading `try ... else` diagnostics, and `lean-toolchain` pin), **Phase C** (`v0.9.0`/`v0.9.1` pre-1.0 release pipeline with `aarch64-macos` + `x86_64-linux` tarballs, Homebrew formula, and [`docs/QUICKSTART.md`](docs/QUICKSTART.md) onboarding + Known Limits), **Phase D (`0.10.0`)** (`errdefer` scoped fallible linear cleanup, `match read` borrowed enum/Result inspection with static UAF loan checking, configurable `rain sim` `--max-events` / `--max-file-bytes` VOPR ceilings, `rain test --filter`, `R106` LSP quickfix, and Neovim/Helix/Zed/VS Code editor setup), **Phase E (`0.11.0`)** (`docs/THREAT_MODEL.md`, `rain audit` trust receipts + `rain_audit` MCP, structured `R503`/`R504`/`R505` proof-goal diagnostics, `2.77×` single-pass `std.Http` + 6-language benchmarks, sanitized stdlib twin-specs + `Eq`/`Hash`/`Ord` trait laws, independent core-subset `ref_eval` + 3-way differential fuzzer, and `--emit-certs` `source_sha256`/guard provenance hardening with `--test-provenance-tamper`), and **Phase F (`0.12.0`)** (Mist dogfooding batches A+B: `256 KiB` guard-paged fiber stacks, `R401` module-collision diagnostics, builtin `rain inspect --json` refs, library-only no-file `rain check` + `{ git, rev, subdir }` lock digests, `Http.header_get_from`, `Crypto.sha1`/`sha1_hex`, `Json.has_duplicate_keys`, dynamic leak-free `MockStdio` input queue, cross-package generic linear structs/origin-scoped calls/trait closers, callback-sync-polymorphic `R606` analysis, and `Pool`/`Arena` rooted struct-field paths with field-qualified `Arena` regions).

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
