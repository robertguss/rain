# Rain Roadmap (Completed `0.9`–`0.12` Remediation & Dogfooding Record)

This document records the completed macro remediation and dogfooding roadmap through Rain `0.12.0` (current release `0.14.0`, unbounded pre-1.0 SemVer per [`docs/CHARTER.md`](CHARTER.md#3-versioning-policy)). For active `0.13+` general-purpose language, FFI, `std/`, and WASI milestones, see **[`docs/STRATEGIC_ROADMAP.md`](STRATEGIC_ROADMAP.md)**. Historical phase logs, pressure-test reports, and pre-Stage-0 spikes remain available in git history.

**Execution rule:** Each phase below receives its own deep-dive `/plan` before execution. No phase closes until its exit gates pass with automated positive and negative verification, and living docs (`README.md`, `AGENTS.md`, `docs/CHARTER.md`, `docs/REFERENCE.md`, `docs/STYLE.md`, `docs/ROADMAP.md`) are updated to match the resulting code.

---

## Current Baseline (`0.12.0`)

- **Working core:** Zero-dependency C17 Stage-0 compiler (`22` `src/*.c` modules with declarative `211`-entry builtin registry, high-water `RainArena` scratch tracking, AST/handler-aware `rainc inspect --json`, and multi-module `--emit-certs` with `R902` site completeness), extracted C17 runtime archive (`11` `runtime/*.c` modules with `Evented` `epoll`/`kqueue` reactor, zero `--release` alloc atomics, Linux `close_range`/`/proc/self/fd` `proc_run` fallback, offloaded DNS across all addr-based net calls, unified `1,048,576` FD ceiling, 2-VMA bottom-guard fiber stacks, and fail-loud `RAIN_SIM_EV_MAX` overflow), global content-addressed LRU cache (`~/.cache/rain`, `0` bytes repo bloat), relocatable CLI (`bin/rain`, `tools/install_prefix.py`, `packaging/homebrew/rain.rb`), cached/debounced `rain lsp` with unqualified completions, compiler-backed `rain diff` with body handler escalation auditing, schema-validated/timed `rain mcp`, separate `site/build.py` docs builder, audited FFI manifest/constructor/FP-state checks, entry-module OS capability enforcement, uninstantiated generic template checking, GNU Bison IELR(1) conflict-freedom oracle with differential `src/parse.c` parity, `38` locked Lean 4 theorems (`33` core proofs + `5` structural lemmas, `18` tamper checks), strengthened dual TLA+ TLC models (`4` negative ablations), reproducible `benchmarks/` harness, `13` general-purpose pure-Rain `std/` modules, `43` examples passing under ASan/UBSan/TSan and mutation-tested VOPR simulation, and a `~2` minute `--tier fast` verification loop (`140.5s` with all Phase 0–3 suites).
- **Remediation status:** Phases 0–4 complete. Phase 4 locked the decision to keep the zero-dependency C17 Stage-0 `rainc` as Rain's sole compiler and defer self-hosting until real-world external dogfooding stabilizes the language.

---

## Phase 0 — Soundness, Correctness & Truth Stop-Bleeding *(Complete)*

Closed every reproduced safe-Rain soundness bug, fixed immediate runtime/crypto defects, and synced living documentation.

- [x] **Stage-0 soundness & compiler correctness (`src/`):**
  - Clear `env->cown_neq_a/b` on shadowing bindings in `env_push` (`src/check.c`) — closes live safe-Rain heap-UAF via `when (a, b)` aliasing.
  - Reject wildcard `_` match arms covering any uncovered linear variant with `R201` (`src/check_stmt.c`, formerly `src/check_v02.c`) — closes live linear resource leak.
  - Reject `arena_removed && arena_infallible` contradictions across `if/else`, `match`, loop, `continue`/`break`, and closure joins via `merge_arena_monotonic` (`src/check.c`, `src/check_stmt.c`, `src/closure.c`) — closes live monotonic `Arena` ABA/leak bypass.
  - Restrict all real OS capability handlers (`OsFiles`, `OsProcess`, `OsEnv`, `OsClock`, `OsStdio`, `OsEntropy`, `OsSignal`, `Blocking`, `Evented` [formerly `IoUring`], `Loopback`, `AuditedFfi`) to the entry module (`src/check.c`) and delete dead unenforced `EFF_ALLOC`.
  - Check uninstantiated local generic functions, structs, and enums via opaque placeholder specializations truncated before C emission and excluded from `--emit-certs` (`src/mono.c`, `src/trait.c`, `src/check.c`, `src/interval.c`).
  - Fix `.raini` string constant double-escaping in `src/emit_iface.c` (`emit_iface_str_lit`, extracted from `src/emit_rt.c` in Phase 1).
- [x] **Immediate runtime & crypto fixes (`runtime/`, `std/crypto.rain`):**
  - Replace `dup(root_fd)` with `openat(root_fd, ".", O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)` in `runtime/rain_rt_os.c` (formerly `runtime/rain_rt_v06.c`) and enforce `O_NONBLOCK` + `S_ISREG` in `rain_dir_open_file` (rejecting dirs with `err(1)` and FIFOs/special files with `err(3)`).
  - Guard `Rain_IsolateFrame` with an `unwinding` flag in `runtime/rain_rt_core.c` (`rain_trap`) so trapping cleanups unwind cleanly to enclosing isolates without clobbering `jmp_buf` on nested isolates.
  - Lower `Crypto.ct_eq` to non-inline `rain_slice_ct_eq` (`slice_ct_eq`) in `runtime/rain_rt_core.c` using `volatile` reads and accumulator over `max(a.len, b.len)` bytes.
- [x] **Exit gate:** Permanent positive + negative regression suite [`tests/pr10_phase0_soundness.py`](../tests/pr10_phase0_soundness.py) wired into `tests/run_all.py`; full `tests/run_all.py --tier fast` passed (`16m34s`, ASan/UBSan/TSan + `RAIN_CHECK_LEAKS=1` + `0` comments + TigerStyle + `0` repo bloat).

---

## Phase 1 — Aggressive Pruning, Compiler Hygiene & Fast-Loop Recovery *(Complete)*

Cut architectural drag and restored a fast edit-verify loop.

- [x] **Removed the AST-less `stage1/` dead end:**
  - Deleted `stage1/` (`10` files), all `14` `tests/stage1_*.py` bootstrap suites, and `8` Stage-1-only fixtures under `tests/v09/` (preserved in git history) until Stage-0 semantics stabilize and Phase 4 decides whether to start a clean AST/IR self-hosted compiler.
  - Parallelized `tools/rain.py` (`src/*.c` and `runtime/*.c`), `tools/install_prefix.py`, `formal/kernel_check.py --test-tamper`, and `tests/run_all.py` with hardlinked pre-warmed worker caches, restoring `tests/run_all.py --tier fast` wall time from `16m34s` to **`112.4s` (`1m53s`)** on Linux x86-64 with zero skipped checks.
- [x] **Stage-0 structural cleanup (`src/`, `runtime/`, `grammar/`):**
  - Eliminated the `64 MiB` per-pass `memset` page-fault storm via `RainArena.high_water_bytes` (`src/base.c`, `src/rainc.h`), dropping `rainc check examples/fibonacci.rain` from `111,260 KiB` RSS / `30,802` minor faults to `2,816 KiB` RSS / `153` minor faults.
  - Consolidated the 6 parallel builtin string tables into a single declarative registry (`src/builtin_reg.h`, `src/builtin_reg.c`: `211` unique specs, `143/143` C runtime ABI matches) and deleted `src/builtins_v06.{c,h}`.
  - Split `.raini` interface emission into `src/emit_iface.c` and eliminated all version-stamped C filenames (`src/check_stmt.c`, `src/builtins_containers.c`, `runtime/rain_rt_os.c`).
  - Formally scoped `grammar/rain.y` as a non-normative GNU Bison 3.8+ IELR(1) conflict-freedom oracle alongside normative `src/parse.c`, backed by differential parse parity (`64` accept / `14` reject cases) in `grammar/check_grammar.py`.
- [x] **Exit gate:** Permanent regression suite [`tests/pr11_phase1_hygiene.py`](../tests/pr11_phase1_hygiene.py) wired into `tests/run_all.py`; full `tests/run_all.py --tier fast` passed in `112.4s` (`< 120s`, `jobs=8`) with zero skipped checks, `0` comments, TigerStyle (`1,209` C functions `<= 70` lines, `758` assertions), and `0` bytes repo bloat.

---

## Phase 2 — Real Verification Rigor (Replace Theater with Signal) *(Complete)*

Replaced weakened checks with mutation-tested invariants, multi-module certificate completeness, strengthened formal models, and reproducible benchmarks.

- [x] **Hardened VOPR & workload assertions:**
  - `runtime/rain_rt_sim.c` and `tools/rain_sim.py` fail loudly (`RAIN_SIM_OVERFLOW`, `rc=98`, `"overflow": true`, no silent disablement or misleading shrink) whenever `RAIN_SIM_EV_MAX` (`4,096`) is exceeded.
  - Upgraded `examples/workloads/http_gateway.rain` and `examples/workloads/edge_proxy.rain` to enforce unconditional acknowledged-request invariants (`GatewayAcks` / `ClientAcks`, security & rate-limit ceilings, server accounting cross-checks even under faults), verified by `6/6` negative VOPR mutation controls in [`tests/pr12_phase2_rigor.py`](../tests/pr12_phase2_rigor.py).
  - Explicitly separated native OpenSSL 3 TLS 1.3 verification (`tests/pr7_tls.py`, `tests/pr7_edge.py`) from **plaintext-transport proxy VOPR** simulation across tests and docs.
- [x] **Honest `--emit-certs`, Lean, and TLA+ coverage:**
  - Upgraded `tools/rain.py` (`run_check`) and `src/interval.c` to emit and Lean-verify Wuffs/LUF certificates across **all imported modules** (`503/503` corpus certs across `9` modules on `edge_proxy.rain`, up from `204` entry-only) and enforce site completeness (`cert_count == proved_count && dropped_count == 0`, failing with `R902` on any drop).
  - Classified `formal/kernel_check.py`'s `38` locked theorems honestly into `33` core proofs + `5` structural lemmas without modifying `formal/baseline.json`; strengthened `formal/tla/RainCownRuntime.tla` to model true opposite-order ABBA contention (`1,329` distinct states, up from `247`) with two live negative TLC ablations (unsorted ABBA deadlock + dropped version bump lost wakeup).
- [x] **Reproducible benchmarks & genuine hint-driven repair checks:**
  - Committed single-command reproducible benchmark harness in [`benchmarks/run_benchmarks.py`](../benchmarks/run_benchmarks.py) and [`benchmarks/README.md`](../benchmarks/README.md) (compiler latency/RSS/minflt, Rain `--release` vs C17 `-O3` Wuffs checksum, `Map` churn, `Sort.sort_by`, optional TLS 1.3 `edge_proxy`, `0` bytes repo bloat).
  - Replaced `RepairSafety` in [`tests/pr8_phase3_repair.py`](../tests/pr8_phase3_repair.py) with `DiagnosticFixHint`: `10` genuinely hint-driven programmatic auto-repairs + `8` guidance refactors (`18/18` statically checked AND executed under ASan/UBSan + `2` negative hint-dependence checks).
- [x] **Exit gate:** Permanent suite [`tests/pr12_phase2_rigor.py`](../tests/pr12_phase2_rigor.py) wired into `tests/run_all.py`; full `tests/run_all.py --tier fast` passed in `131.3s` (`2m11s`, `jobs=8`) with `0` comments (including `benchmarks/`), TigerStyle (`1,210` C fns `<= 70` lines, `760` assertions), and `0` bytes repo bloat.

---

## Phase 3 — Runtime Resilience, Real Tooling & General-Purpose `std/` *(Complete)*

Turned prototype runtime, editor tooling, and workload-shaped `std/` modules into dependable systems foundations.

- [x] **Runtime hardening (`runtime/`, `src/`):**
  - Renamed the `IoUring` Net handler to `Evented` (`src/check.c`, `src/emit_c.c`, `examples/`, `tests/`), offloaded `tcp_listen_addr`, `udp_bind_addr`, and `udp_send_to_addr` onto `rain_dns_getaddrinfo_fiber` (`rain_getaddrinfo_dispatch` in `runtime/rain_rt_os.c`), and documented synchronous blocking syscalls (`File`, `Dir`, `proc_run`, `stdio`) and irreducible host-OOM `abort()` contracts in `docs/REFERENCE.md`.
  - Guarded `rain_alloc_inc`/`rain_alloc_dec` and `g_rain_live_allocs`/`rain_leak_dtor` behind `#ifndef RAIN_RELEASE` (`runtime/rain_rt.h`, `runtime/rain_rt_core.c`) and passed `-DRAIN_RELEASE` in `tools/rain.py`, eliminating global `seq_cst` atomic contention in `--release` binaries.
  - Added Linux `rain_proc_close_fds_from` (`SYS_close_range` -> `/proc/self/fd` -> `_SC_OPEN_MAX`) + `rain_proc_spawn_fork` fallback in `runtime/rain_rt_os.c` so musl and older glibc execute `proc_run` without leaking FDs.
  - Unified TCP/UDP/Unix/reactor FD ceilings at `RAIN_FD_CAP_MAX = 1,048,576` with a lock-free 2-level timeout page table (`runtime/rain_rt_sys.c`), switched fiber stacks to 2-VMA bottom-only guard pages (`RAIN_FIBER_STACK_BYTES + guard`) with `RAIN_FIBER_REUSE = 64` and actionable `stderr` diagnostics on `mmap` failure (`runtime/rain_rt_fiber_ctx.c`).
- [x] **Tooling cleanup (`tools/`, `site/`, `src/inspect.c`):**
  - Moved the static docs site builder out of `tools/` into `site/` (`site/build.py`, `site/assets.py`, `site/md.py`) and enforced `site/` under zero-comment and `<= 100`-col TigerStyle lint.
  - Upgraded `tools/rain_lsp.py` with persistent content-addressed `.raini` + export caching under `$RAIN_CACHE_DIR/lsp_ifaces/` (1 `rainc` invocation per warm edit), `LspStreamReader` `select`-based burst `didChange` coalescing, and unqualified completion for local symbols, imported modules/types/consts, and Rain keywords.
  - Extended `src/inspect.c` with `"impls"`, `"handlers"`, trait `"methods"`, function `"extern"`, and const `"value"`, rebuilt `tools/rain_diff.py` on `rainc inspect --json` (adding `handler_deltas` live OS capability escalation detection), and hardened `tools/rain_mcp.py` with strict schema/range validation and configurable subprocess timeouts (`RAIN_MCP_TIMEOUT`).
- [x] **General-purpose `std/` (`std/`):**
  - Moved RESP2 helpers out of `std/fmt.rain` into `examples/workloads/resp_db.rain`, fixed inverted `FmtError.Oom` (`code == 2`) mapping, and added general-purpose `append_slice`/`append_bytes`/`append_int`/`append_float`/`append_bool`/`append_line`.
  - Generalized `std/log.rain` with `LogVal` (`LStr`/`LInt`/`LBool`), `LogField`, `write_fields`/`emit_fields_stdio`, and `write_msg`/`emit_msg_stdio`.
  - Added schema-aware `positional_count_with`, `positional_at_with`, `get_option_with`, and `has_flag_with` to `std/cli.rain` (fixing `--opt val pos` positional corruption).
  - Fixed `std/http.rain`'s `reason_phrase` fallback (standard RFC 9110 codes + empty phrase `""` for unknown codes) and added `HttpHeader`, `write_response_headers`, and `request_with_headers` with strict CRLF/framing-injection rejection (`HttpError.Malformed`).
  - Added `JsonVal.JInt(Int)` (exact 64-bit integer fidelity), `as_int`/`as_float`, `obj_len`/`obj_entry_at`, document builder (`new_doc`, `add_*`, `set_root`), and `stringify` to `std/json.rain` (enabled by mutating struct `List` fields in `src/builtins_containers.c`).
  - Replaced `std/sort.rain`'s 20-variable stack ladder and 21-bit packed indices with zero-allocation bounded-depth recursive introsort (`sort_range`, `sort_range_by`, `<= 63` stack frames, strict `O(n log n)` bad-split heapsort fallback).
- [x] **Exit gate:** Permanent suites [`tests/pr13_phase3_runtime_tooling.py`](../tests/pr13_phase3_runtime_tooling.py) and [`tests/pr14_phase3_stdlib.py`](../tests/pr14_phase3_stdlib.py) wired into `tests/run_all.py`; full `tests/run_all.py --tier fast` passed in `140.5s` (`jobs=8`, ASan/UBSan/TSan, `0` comments, TigerStyle `1,227` C functions `<= 70` lines / `763` assertions, and `0` bytes repo bloat).

---

## Phase 4 — Self-Hosting Decision Gate *(Decided: Keep C17 Stage-0 `rainc`)*

- [x] **Decision locked:** Keep the compact, zero-dependency C17 Stage-0 compiler (`src/`, `22` files, `2.8 MiB` RSS on small files, `< 2.5 min` full fast-tier CI) as Rain's sole compiler rather than re-introducing a second compiler implementation before real-world external projects pressure-test Rain's language and `std/` surface.
- **Re-entry criteria (deferred):** Revisit self-hosting only after real-world dogfooding stabilizes Rain's syntax, static semantics, and `std/` APIs. If a future `stage1/` is ever started, it must use an `Arena`-backed AST/IR, link exclusively against shared `librain_rt.a` (zero divergent standalone runtime), enforce TigerStyle identically, and target full language parity.

---

## Post-Remediation Track (`0.9+` — Real-World Dogfooding & External Adoption)

### Phase A — Day-1 Survival, Debuggability & Verified Bugfixes *(Complete)*

Closed the immediate external-developer CLI/project/editor papercuts and verified runtime/FFI/MCP bugs before building standalone dogfood apps:

- [x] **CLI, multi-file imports & test DX (`tools/rain.py`, `tools/rain_format.py`, `tools/rain_lsp.py`):**
  - Forward program arguments via `rain run [FILE] -- ARGS...`; walk up parent directories to locate `rain.toml`; resolve local imports against both importing directory and `[package].src_dir` across `rain` and `rain lsp`.
  - Project-wide `rain test` discovery across all `[package].src_dir` modules containing inline `test "..."` blocks, printing failing test name, `file:line`, and expected/actual or error code in default output.
  - Preserve explicit multi-line parenthesized signatures/calls in `rain format` and honor `[package].src_dir` via walk-up `rain.toml` discovery.
  - Add `textDocument/references`, `textDocument/codeAction` (surfacing mechanical `fix_hint` quick-fixes), and LRU eviction for `$RAIN_CACHE_DIR/lsp_ifaces/` in `rain lsp`.
- [x] **Runtime, security, MCP & debuggability (`runtime/`, `src/emit_c.c`, `tools/`):**
  - Emit `RAIN_PANIC: code=<code> (<reason>)` + symbolicated stack backtrace (`<execinfo.h>` + Linux dev `-rdynamic`) on uncaught traps outside `isolate`; emit `#line` directives for closure helper definitions (`src/emit_c.c`).
  - Reset child signal masks in `rain_proc_spawn` / `rain_proc_spawn_fork` (`runtime/rain_rt_os.c`), enforce monotonic total deadline in `rain_tcp_read` (`runtime/rain_rt_sys.c`), isolate `rain_env_get`/`rain_env_mock_set` from host `getenv()` under `RAIN_SIM_MODE` (`runtime/rain_rt_cap.c`), and enable `-fstack-clash-protection` on Linux clang builds.
  - Enforce `allow_san=sanitize` strictly during FFI symbol/constructor auditing (`tools/rain.py`), sync `rain_mcp.py` `VALID_FAULTS`/`VALID_MODES` with `rain_sim.py`, add minimal VS Code TextMate syntax grammar (`editors/vscode/`), sync `docs/REFERENCE.md` + `site/assets.py`, and wire `tests/test_docs_site.py` + `tests/pr15_phase_a_dx.py` into `tests/run_all.py`.

### Phase B — Dogfood-Driven Core & `std/` Upgrades *(Complete: Phases B1 & B2 Shipped; B3 Graduated)*

Driven directly by building standalone apps outside `examples/` (`logq` streaming JSONL analyzer, `caskd` Bitcask KV daemon + 300-seed `rain sim` VOPR suite, and `sqlite_kit` + `stash` audited FFI / `rain.lock` note vault):

- [x] **Phase B1 — Dogfood bugs, `when` concurrency & daily ergonomics:**
  - Fixed `rain_sim_vfs_exists` and `MockFiles` `file_exists(dir)` directory parity (`runtime/rain_rt_os.c`, `runtime/rain_rt_sim.c`, `runtime/rain_rt_sys.c`), `for sid in read List(Int)` false `R101` loan propagation (`src/closure.c`, `src/check_stmt.c`), library inline `test` OS handlers under `--mode obj` (`src/check.c`), and silent missing-import skips in `tools/rain.py` (`collect_module_order`).
  - Relaxed synchronous `when (...)` `R601` to permit `read` borrows of outer values and copying outer `Free` values while strictly preserving `R601` against outer mutation/assignment, non-`Free` moves, outer callbacks, and unlisted outer `Cown`s (`src/check.c`).
  - Added `bytes_clone`, rooted `EX_FIELD` slicing in `bytes_slice`/`buf_slice`, `stdio_write_raw`/`stdio_write_err`/`stdio_write_err_raw`, `0x` hexadecimal integer literals (`src/lex.c`, `grammar/lex.c`, `tools/rain_format.py`, VS Code grammar), statement-position `try <var>`, lazy `try expr else err_expr`, expression-bodied closures `|x| => expr` / `|_| => expr` (0-conflict Bison IELR(1)), Wuffs interval forwarding through `map_err`, and `std.Str` (`std/str.rain`).
- [x] **Phase B2 — Multi-FFI composition, FFI ABI, lockfile hygiene & CLI DX:**
  - Added per-package `rain.ffi.json` discovery at `rain.toml` package roots and multi-package FFI manifest composition with strict per-module symbol ownership, cross-manifest duplicate-symbol rejection, isolated per-manifest `cflags`, and transitive `rain.lock` trust checks (`tools/rain.py`).
  - Added `rain ffi pin [--check]` (`tools/rain_ffi.py`, wired into `tools/install_prefix.py`), `Float64` and `Slice(r)` C-ABI FFI support (`src/check.c`, `src/emit_c.c`), build-inputs-only `rain.lock` hashing with `0644` permissions (`tools/rain_pkg.py`), `rain doc <ModuleName>` resolution (`tools/rain_doc.py`), non-cascading `try expr else E` diagnostics (`src/parse.c`, `src/builtins.c`), and root `lean-toolchain` (`leanprover/lean4:v4.36.0`).
- [x] **Phase B3 Graduation -> Phases D–F & [`docs/STRATEGIC_ROADMAP.md`](STRATEGIC_ROADMAP.md):**
  - `errdefer` and borrowed `match read` shipped in **Phase D (`0.10.0`)**; single-pass `std.Http` (`2.77×` speedup) + `Http.header_get_from` and `Crypto.sha1` shipped in **Phases E–F (`0.11.0`–`0.12.0`)**.
  - Remaining general-purpose items (move-only `Owned` nested `Map`/`List`, NLL-in-loop precision, Wuffs `__int128`/relational propagation, shortest-roundtrip `derive(Json)`, `Crypto.hex_decode`, concurrent `std.Http.serve`/keep-alive, `std.Time` / `std.Rand`, and `rain-crypto` TLS graduation) are tracked in **[`docs/STRATEGIC_ROADMAP.md`](STRATEGIC_ROADMAP.md)** Phases 1–2.

### Phase C — External Pre-1.0 Alpha Release (`v0.9.0` / `v0.9.1`) *(Complete)*

- [x] **Distribution & Onboarding:**
  - Upgraded [`.github/workflows/release.yml`](../.github/workflows/release.yml) to build, smoke-test, and publish relocatable `x86_64-linux` and `aarch64-macos` tarballs + `SHA256SUMS.txt` on `v0.*` tags alongside automated `robertguss/homebrew-tap` formula updates (`packaging/homebrew/rain.rb`).
  - Published [`docs/QUICKSTART.md`](QUICKSTART.md) (5-minute install, 15-minute walkthrough verified end-to-end by `tests/test_docs_site.py`, FFI/simulation workflows, and explicit Known Limits), synced [`README.md`](../README.md) and [`site/build.py`](../site/build.py), and bumped `RAIN_VERSION` through `0.9.1`.

### Phase D — Systems Ergonomics, High-Scale VOPR & Editor DX (`v0.10.0`) *(Complete)*

Driven directly by 17,686 LOC of standalone systems dogfooding (`drain` 8,203 LOC + `raindb` 9,483 LOC):

- [x] **Linear & Enum Ergonomics (`src/`, `runtime/`, `grammar/`):**
  - Added `errdefer [Mod.]close_fn(take x)` for flat, deterministic LIFO cleanup on `try`, `return err(...)`, failing `expect`/`expect_eq`, and `isolate` trap unwinding while disarming automatically upon `take`/struct move on `ok(...)` happy paths (`src/lex.c`, `src/parse.c`, `src/check.c`, `src/check_stmt.c`, `src/builtins.c`, `src/emit_c.c`, `runtime/rain_rt_core.c`).
  - Added explicit `match read expr { ... }` for zero-copy, zero-clone borrowed enum and `Result` inspection backed by Rain's existing static loan/UAF checker (`R104`/`R105`/`R106`/`R201`).
  - Preserved GNU Bison 3.8+ IELR(1) `%expect 0` (0 shift/reduce, 0 reduce/reduce conflicts) and differential parse parity (`grammar/rain.y`, `grammar/lex.c`, `grammar/check_grammar.py`).
- [x] **Configurable VOPR Ceilings & Developer DX (`runtime/`, `tools/`, `editors/`):**
  - Replaced fixed `4,096`-event and `64 KiB`-file `rain sim` ceilings with configurable `--max-events` (`64..262144`) and `--max-file-bytes` (`1024..16777216`) backed by dynamically allocated, leak-free sim trace arrays, arbitrary-width hex fault masks (`--mask` / `--shrink`), and lazily grown heap VFS buffers (`runtime/rain_rt_sim.c`, `tools/rain_sim.py`, `tools/rain_mcp.py`).
  - Added `rain test --filter <substr>` (`src/emit_c.c`, `tools/rain.py`, `tools/rain_mcp.py`), `errdefer` + `R106` `match read` quick-fix code action in `tools/rain_lsp.py`, formatter/TextMate grammar updates, and Neovim/Helix/Zed/VS Code setup guides (`editors/vscode/README.md`).
  - Wired permanent regression suite [`tests/pr19_v010_ergonomics.py`](../tests/pr19_v010_ergonomics.py) into `tests/run_all.py` and bumped `RAIN_VERSION` to `0.10.0`.

### Phase E — Trust & Rigor, Differential Verification & HTTP Fast Path (`v0.11.0`) *(Complete)*

- [x] **Explicit Threat Model & Binary Trust Receipts (`docs/THREAT_MODEL.md`, `tools/rain_audit.py`):**
  - Published [`docs/THREAT_MODEL.md`](THREAT_MODEL.md) with a Guarantee-vs-Evidence matrix, Stage-0 TCB boundary, and explicit non-guarantees.
  - Shipped `rain audit [--json] [--certs] [--verify-lean] [FILE]` (`rain.trust_receipt.v1`) plus the `rain_audit` MCP tool (`tools/rain_audit.py`, `tools/rain_mcp.py`, `tests/test_audit.py`).
- [x] **Structured Proof-Goal Diagnostics (`src/rainc.h`, `src/base.c`, `src/interval.c`, `tools/rain_lsp.py`):**
  - Attached arena-allocated `ProofGoal` payloads (`obligation`, `established`, `missing`) to all `R503`/`R504`/`R505` proof-failure sites across JSON, text, LSP, and MCP outputs (`tests/test_proof_diag.py`).
- [x] **Twin-Spec Stdlib Verification, Trait Laws & `std.Http` `2.77×` Speedup (`std/http.rain`, `tests/test_twin_specs.py`):**
  - Fused `std.Http.parse_request` into a single-pass RFC 9112 parser with 64-bit bitmask `is_tchar` and `memchr`-backed `header_get` (`83.0 ms` -> `30.0 ms`, `2.77×` faster), plus 6-language benchmark suite (`docs/BENCHMARKS.md`).
  - Added compiled sanitized twin-spec suites for `std.Http` (2,024 cases), `std.Json` (507 docs), `std.Sort` (100 cases), `Map` (5,000 ops), and `Eq`/`Hash`/`Ord` trait laws + 2 negative controls.
- [x] **Independent Core Evaluator, 3-Way Differential Fuzzer & Certificate Provenance Hardening (`tests/ref_eval.py`, `tests/test_diff_fuzz.py`, `src/base.c`, `src/interval.c`, `formal/check_certs.py`):**
  - Built zero-dependency operational semantics evaluator (`tests/ref_eval.py`) and 3-way differential fuzzer asserting `ref_eval(src) == native(--sanitize -O0) == native(--release -O3)` plus operator-mutation negative control.
  - Added C17 FIPS 180-4 `source_sha256` + per-certificate `prov` guard/version metadata in `src/interval.c` and independent provenance + site-completeness verification + 4-control `--test-provenance-tamper` self-test in `formal/check_certs.py`.

### Phase F — Mist Dogfooding Compiler, Stdlib & Package Fixes (`v0.12.0`) *(Complete)*

- [x] **Runtime, Diagnostics, Tooling & Stdlib Hardening (Batch A; [`tests/pr20_v011_mist_dogfood.py`](../tests/pr20_v011_mist_dogfood.py)):**
  - Raised fiber stack size (`RAIN_FIBER_STACK_BYTES`) from `64 KiB` to `256 KiB` (`runtime/rain_rt_internal.h`) and replaced the fixed `1024`-byte `MockStdio` line limit with a dynamic, leak-free input queue up to `16 MiB` (`runtime/rain_rt_os.c`).
  - Added structured `R401` module-name collision diagnostics (`src/parse.c`, `src/main.c`), authoritative `"kind": "builtin"` references in `rain inspect --json` (`src/inspect.c`), and `f32`/`f64` coverage in the `R303` `wire` field hint (`src/check.c`).
  - Supported optional `[package].entry`, no-file `rain check` discovery for library-only packages (`tools/rain.py`), and validated symlink-free `{ git, rev, subdir }` dependencies with subdir-scoped SHA-256 lock digests (`tools/rain_pkg.py`).
  - Added `Http.header_get_from` (`HttpHeaderMatch`), `Crypto.sha1` / `Crypto.sha1_hex`, and O(N) `Json.has_duplicate_keys` (`std/http.rain`, `std/crypto.rain`, `std/json.rain`).
- [x] **Cross-Package Generics, Callback-Sync Polymorphism & Struct-Field Slabs (Batch B; [`tests/pr21_v012_batch_b_compiler.py`](../tests/pr21_v012_batch_b_compiler.py)):**
  - Added origin-module-scoped call qualification, foreign generic `linear struct` access (preserving external `R403`), and trait-qualified closers (`close Trait.method(take x)`) in `src/mono.c` / `src/check.c`.
  - Made `compute_sync_callgraph` (`R606`) callback-sync-polymorphic via `param_sync_mask`, allowing pure HOF callbacks such as `Sort.sort_by` inside `when (...)` while preserving conservative rejection of blocking/opaque callbacks and non-generic `extern fn` HOFs (`src/check.c`, `src/emit_iface.c`).
  - Enabled `Pool(T)` and `Arena(T)` operations directly on rooted struct-field paths (`w.entities`, `w.nodes`, `w.nodes[h]`) with root-owner `Pool` regions and field-qualified `Arena` regions preventing cross-field `R109` indexing (`src/builtins.c`, `src/check.c`).

---

## Explicit Non-Goals (Deferred Indefinitely)

- **`1.0.0` graduation:** Requires explicit human sign-off after external-user stability is proven over time.
- **JIT dev runner (TPDE/Cranelift), escaping heap closures, procedural macros, pure-Rain TLS 1.3 crypto, HTTP/2 & QUIC, and Windows support.**
