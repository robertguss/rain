# AGENTS.md

Operational rules for AI agents collaborating on Rain (`0.14.0`).

## Start Here (Low-Token Context)

- **Authoring Rain:** Read [`docs/AGENT_SPEC.md`](docs/AGENT_SPEC.md) (`< 4k` tokens, CI-compiled) first; query exact APIs via `rain doc --symbol NAME std.Mod --json` and `rain inspect --symbol NAME FILE`. Open [`docs/REFERENCE.md`](docs/REFERENCE.md) only for edge-case specs.
- **Authority order:** 1. [`docs/CHARTER.md`](docs/CHARTER.md) -> 2. [`docs/REFERENCE.md`](docs/REFERENCE.md) -> 3. [`docs/STYLE.md`](docs/STYLE.md) -> 4. [`docs/STRATEGIC_ROADMAP.md`](docs/STRATEGIC_ROADMAP.md) & [`docs/ROADMAP.md`](docs/ROADMAP.md).
- Never violate a locked Charter decision without human approval. Keep living docs synced with code; keep no archive folders or build artifacts in the repo.

## Code & Verification Rules

- **Zero code comments:** Never write comments in `.c`, `.h`, `.y`, `.lean`, `.py`, `.tla`, `.cfg`, or `.rain`.
- **Zero repo build bloat:** Put temporary outputs in `/tmp` or `$RAIN_CACHE_DIR` (`~/.cache/rain`).
- **Rain TigerStyle (`docs/STYLE.md`):** Zero external C deps in `src/`/`runtime/`, `-std=c17 -Wall -Wextra -Werror`, `<= 70` lines/C fn, `<= 100` cols (`src/`, `runtime/`, `grammar/`, `tools/`, `site/`, `formal/*.py`), bounded `RainArena`, depth caps, paired assertions, ASan+UBSan clean.
- **Grammar & Lean gates:** Keep `grammar/rain.y` Bison IELR(1) `%expect 0` (`grammar/check_grammar.py`). Keep `formal/RainCore.lean` at `0 sorry`, `-DwarningAsError=true -DautoImplicit=false`, passing `formal/kernel_check.py --test-tamper` and `bin/rain verify-certs --test-provenance-tamper`.
- **Pre-1.0 SemVer:** Unbounded `0.<minor>.<patch>` (`RAIN_VERSION` in `cli/cli_version.rain`); never bump to `1.0.0` without human approval.
- **Verification:** Ship positive + negative tests; run `tools/build_agent_spec.py --check`, `tests/test_docs_site.py`, and `tests/run_all.py`; report honestly.
