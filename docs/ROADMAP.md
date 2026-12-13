# Rain Roadmap

This document is the locked macro remediation roadmap for Rain (`0.8.2-dev`, unbounded pre-1.0 SemVer per [`docs/CHARTER.md`](CHARTER.md#3-versioning-policy)). Historical phase logs, pressure-test reports, and pre-Stage-0 spikes remain available in git history.

**Execution rule:** Each phase below receives its own deep-dive `/plan` before execution. No phase closes until its exit gates pass with automated positive and negative verification, and living docs (`README.md`, `AGENTS.md`, `docs/CHARTER.md`, `docs/REFERENCE.md`, `docs/STYLE.md`, `docs/ROADMAP.md`) are updated to match the resulting code.

---

## Current Baseline (`0.8.2-dev`)

- **Working core:** Zero-dependency C17 Stage-0 compiler (`src/`), extracted C17 runtime archive (`runtime/`), global content-addressed LRU cache (`~/.cache/rain`, `0` bytes repo bloat), relocatable CLI (`bin/rain`, `tools/install_prefix.py`, `packaging/homebrew/rain.rb`), audited FFI manifest/constructor/FP-state checks, `38` Lean 4 locked theorems + `18` tamper checks, dual TLA+ TLC models, `12` pure-Rain `std/` modules, and `43` examples passing under ASan/UBSan/TSan and VOPR simulation.
- **Open trust blockers (audited at `c952f79`):** Six reproduced Stage-0 soundness/correctness bugs in safe Rain, three immediate runtime/crypto bugs, `stage1/` architectural dead end (`8,542` LOC AST-less emitter rejecting `35/43` examples and pushing `--tier fast` to ~17 min), weakened VOPR/certificate/repair checks, and workload-shaped `std/` & CLI tooling gaps.

---

## Phase 0 — Soundness, Correctness & Truth Stop-Bleeding *(Next — requires `/plan`)*

Close every reproduced safe-Rain soundness bug, fix immediate runtime/crypto defects, and eliminate overstated claims.

- [ ] **Stage-0 soundness & compiler correctness (`src/`):**
  - Clear `env->cown_neq_a/b` on `let` shadowing in `src/check.c` (closes live safe-Rain heap-UAF via `when (a, b)` aliasing).
  - Reject wildcard `_` match arms on linear scrutinees with `R201` in `src/check_v02.c` (closes live linear resource leak).
  - Reject `arena_removed && arena_infallible` contradictions across `if/else`, `match`, and loop joins in `src/check.c` and `src/check_v02.c` (closes live monotonic `Arena` ABA/leak bypass).
  - Restrict all real OS capability handlers (`OsFiles`, `OsProcess`, `OsEnv`, `OsClock`, `OsStdio`, `OsEntropy`, `OsSignal`, `Blocking`, `IoUring`) to the entry module (matching `AuditedFfi` in `src/check.c`), and either enforce or remove dead `EFF_ALLOC`.
  - Check uninstantiated generic bodies (or fail closed) instead of silently stripping broken generics in `src/mono.c`.
  - Fix `.raini` string constant double-escaping in `src/emit_rt.c` (`emit_iface_str_lit`).
- [ ] **Immediate runtime & crypto fixes (`runtime/`, `std/crypto.rain`):**
  - Replace `dup(root_fd)` with `openat(root_fd, ".", O_RDONLY | O_DIRECTORY | O_CLOEXEC)` in `runtime/rain_rt_v06.c` (closes concurrent `dir_list_dir` cursor race) and require `S_ISREG` in `rain_dir_open_file`.
  - Decrement `unwind->isolate_top` before invoking cleanup callbacks in `runtime/rain_rt_core.c` (`rain_trap`).
  - Lower `Crypto.ct_eq` to a compiler-barrier-protected constant-time runtime helper that does not short-circuit on `min(na, nb)` length (or remove constant-time claims).
- [ ] **Exit gate:** All 6 reproduced Stage-0 exploits and 3 runtime/crypto bugs become permanent regression tests in `tests/` (proving rejection/fix under ASan/UBSan + `RAIN_CHECK_LEAKS=1`), and living docs match code reality.

---

## Phase 1 — Aggressive Pruning, Compiler Hygiene & Fast-Loop Recovery *(Pending `/plan`)*

Cut architectural drag and restore a fast edit-verify loop.

- [ ] **Freeze/remove the AST-less `stage1/` dead end:**
  - Remove `stage1/` and its `12` `stage1_*.py` bootstrap suites from the active compiler tree and default `--tier fast` gate (preserved in git history) until Stage-0 semantics stabilize and Phase 4 decides whether to start a clean AST/IR self-hosted compiler.
  - Restore `tests/run_all.py --tier fast` wall time from ~17 minutes to `< 2` minutes on Linux x86-64.
- [ ] **Stage-0 structural cleanup (`src/`):**
  - Eliminate the `64 MiB` per-pass `memset` page-fault storm in `src/base.c` (`arena_release_top` zeroes only actual high-water usage).
  - Consolidate the 6 parallel builtin string tables (`check.c`, `builtins.c`, `builtins_sys.c`, `builtins_v06.c`, `mono.c`, `interval.c`, `emit_c.c`) into a single declarative builtin registry.
  - Split `.raini` interface emission (`src/emit_rt.c:1718-2092`) into its own module and clean up version-stamped filenames (`check_v02.c`, `builtins_v06.c`).
  - Decide whether to make `grammar/rain.y` the actual `rainc` parser or formally document it as a non-normative syntax reference (eliminating silent drift).
- [ ] **Exit gate:** `tests/run_all.py --tier fast` completes in `< 2` minutes with zero skipped Stage-0 safety/formal/TSan/sanitizer checks, zero repo bloat, and all living docs updated.

---

## Phase 2 — Real Verification Rigor (Replace Theater with Signal) *(Pending `/plan`)*

Make every formal, simulation, repair, and performance claim independently verifiable and hard to game.

- [ ] **Harden VOPR & workload assertions:**
  - Fail loudly (never silently disable fault injection) when `RAIN_SIM_EV_MAX` (`4,096`) is exceeded in `runtime/rain_rt_sim.c`.
  - Upgrade `examples/workloads/http_gateway.rain` and `examples/workloads/edge_proxy.rain` to verify exact acknowledged-request invariants (matching `resp_db.rain`) paired with negative mutation controls.
  - Stop describing plaintext-transport `edge_proxy` simulation as TLS VOPR (either run OpenSSL memory-BIO TLS under simulation or label it explicitly as plaintext-transport proxy VOPR).
- [ ] **Honest `--emit-certs`, Lean, and TLA+ coverage:**
  - Emit and verify Wuffs/LUF certificates across **all imported modules** (not entry-only) and enforce site completeness (`emitted_certs == proved_sites`, failing on silent drops).
  - Audit `formal/RainCore.lean` and separate core proofs from trivial helper lemmas in reporting; remove or strengthen `RainCownRuntime.tla` so it actually models lock sorting and contention.
- [ ] **Reproducible benchmarks & genuine repair tests:**
  - Commit reproducible benchmark harnesses under `benchmarks/` (including any external-language baselines if published in docs); never cite unversioned `/tmp` runs in repo docs.
  - Replace hardcoded fixtures in `tests/pr8_phase3_repair.py` with real hint-driven repair + execution checks (or drop the `RepairSafety` label).
- [ ] **Exit gate:** Every metric published in `README.md` or `docs/` reproduces from a single committed repo command, VOPR workloads fail on deliberate invariant mutations, and `--emit-certs` verifies complete multi-module builds.

---

## Phase 3 — Runtime Resilience, Real Tooling & General-Purpose `std/` *(Pending `/plan`)*

Turn prototype runtime, editor tooling, and workload-shaped `std/` modules into dependable systems foundations.

- [ ] **Runtime hardening (`runtime/`):**
  - Rename `IoUring` handler to `Evented` (or implement real Linux `io_uring`), and document or offload blocking syscalls (`File`, `Dir`, `proc_run`, remaining `getaddrinfo` calls).
  - Guard `rain_alloc_inc`/`dec` behind `#ifdef RAIN_CHECK_LEAKS` (removing global `seq_cst` atomic contention in `--release`).
  - Fix Linux `proc_run` descriptor-closing fallback (`close_range` / `/proc/self/fd`) so musl and older glibc work.
  - Unify FD table ceilings across TCP/UDP/reactor, address Linux `vm.max_map_count` fiber stack VMA cliff, and convert host/capacity `abort()` sites reachable from `Panic`-free Rain into recoverable errors or explicit documented resource-exhaustion contracts.
- [ ] **Tooling cleanup (`tools/`):**
  - Fix `tools/rain_lsp.py` to reuse `.raini` caches and debounce edits instead of spawning uncached subprocess storms per keystroke; expand completion beyond `UpperIdent.`.
  - Rebuild `tools/rain_diff.py` on `rainc inspect --json` (including body capability analysis) or delete it; add timeouts and argument validation to `tools/rain_mcp.py` or drop it; move the static site builder (`tools/rain_docs*.py`) out of `tools/`.
- [ ] **General-purpose `std/` (`std/`):**
  - Move Redis RESP2 helpers out of `std/fmt.rain` into `examples/workloads/resp_db.rain`; fix unreachable `FmtError.Oom`.
  - Generalize `std/log.rain` beyond hardcoded `req_id`/`latency_ms` fields.
  - Add schema-aware option parsing to `std/cli.rain` (fixing `--opt val pos` positional corruption).
  - Add custom request/response headers to `std/http.rain` and fix `reason_phrase` fallback mapping.
  - Add JSON construction, object-key iteration, and 64-bit integer fidelity to `std/json.rain`.
  - Replace `std/sort.rain`'s 20-variable stack ladder and 21-bit index packing with safe bounds.
- [ ] **Exit gate:** Non-demo systems programs run cleanly under load without hitting artificial 16 MiB/abort cliffs, `rain lsp` stays responsive on multi-module projects, and `std/` APIs cover real general-purpose use cases cleanly.

---

## Phase 4 — Self-Hosting Decision Gate (`0.10+`) *(Deferred)*

Only after Phases 0–3 stabilize Stage-0 semantics, runtime contracts, and `std/`:

- Explicitly evaluate whether Rain needs a self-hosted compiler (versus maintaining a compact, fast C17 `rainc`).
- If proceeding with Stage-1, start fresh with an `Arena`-backed AST/IR, link exclusively against shared `librain_rt.a` (zero divergent standalone runtime), enforce TigerStyle identically on `stage1/`, and target full language parity rather than chasing individual `std/` files.

---

## Explicit Non-Goals (Deferred Indefinitely)

- **`1.0.0` graduation:** Requires explicit human sign-off after external-user stability is proven over time.
- **JIT dev runner (TPDE/Cranelift), escaping heap closures, procedural macros, pure-Rain TLS 1.3 crypto, HTTP/2 & QUIC, and Windows support.**
