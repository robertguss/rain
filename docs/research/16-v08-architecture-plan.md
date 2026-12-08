# Rain v0.8 Macro Roadmap — "Runtime Scalability, Typed Errors, Wuffs Certificates & External Distribution"

**Date:** 2026-12-08
**Branch:** `feat/rain-v0.8` (branched from `origin/main` at `ab0fd7c`)
**Status:** Macro roadmap locked from the post-v0.7 Brutal Project Audit (`ab0fd7c`) and the Rain vs. Zed comparative triage. **Each phase below (`Phase 0` – `Phase 3`) will receive its own dedicated deep-dive `/plan` before implementation begins.**
**Non-Goals (explicitly deferred to v0.9+):** Full Stage-1 self-hosting catch-up (`stage1/rainc1.rain` v0.3–v0.8 parity — intentionally deferred until typed `std/` error enums and FFI buffer outputs stabilize so we avoid rewriting ~15k LOC twice), TPDE/Cranelift JIT, escaping heap closures, procedural macros, pure-Rain TLS 1.3 cryptography, HTTP/2 & QUIC, and Windows support.

---

## 1. Grounded Baseline Audit (`origin/main` @ `ab0fd7c`)

Verified read-only on `ab0fd7c` prior to scoping v0.8:
- **What genuinely works:** 55,733 LOC across `src/` (28 files, 933 C functions all `<= 70` lines, 693 assertions), `std/` (12 pure-Rain modules), `tools/` (7 scripts), `formal/`, `stage1/`, and `tests/`; Bison IELR(1) `0` conflicts; `34/34` locked Lean 4 theorems + `161/161` locked definitions + `14` tamper checks; dual TLA+ TLC models (`RainCownRuntime` 247 distinct states, `RainFiberScheduler` 13,899 distinct states + negative ablation); dual-OS CI (`ubuntu-latest` + `macos-latest`) green; `fibonacci.rain --release` builds to `16,216` bytes (`16 B` BSS).
- **Real structural bottlenecks identified for v0.8:**
  1. **M:N Fiber Scheduler (`src/emit_fiber.c`):** `O(F^2)` linear scans (`rain_fiber_fd_add:181`, `rain_fiber_wake_fd:236`, double `rain_fiber_wake_ready:303,397,399`), unconditional `epoll_wait`/`kevent` even when `worker->ready` is non-empty (`398`), all-worker thundering-herd pipe writes (`221-229`), fixed `RAIN_FIBER_WORKERS = 4` & `RAIN_FIBER_MAX = 4096` (`61`), zero work-stealing, `3.06 MiB` static BSS on fiber binaries (`v07a_mn_fibers`), synchronous fallback deadlock hazard at capacity (`473-477`), and blocking `getaddrinfo` DNS on worker threads.
  2. **FFI Buffer Output Wall (`examples/tls_kit/tls.rain:131-147`, `rain_tls_shim.c:393-408`):** `extern fn ... with Ffi` lacks safe mutable buffer output (`inout ByteBuf`), forcing a 7-byte-per-call `Int` bit-packing loop (~2,340 global `g_tls_mu` mutex lock/unlocks per 16 KiB TLS record, ~150k per MiB).
  3. **Untyped Magic-Integer Errors (`std/*.rain`):** `101/101` `Result` return types across all 12 `std/` modules use raw `Int` (`err(0)`, `err(1)`, `err(3)`, `err(11)`, `err(90)`, `err(400)`) instead of Rain's zero-cost `Free` error enums.
  4. **Fixed Compiler Table Caps (`src/rainc.h:10-49`):** Hard caps (`RAIN_ENV_COUNT_MAX = 128`, `RAIN_MONO_COUNT_MAX = 256`, `RAIN_DECL_COUNT_MAX = 1024`, `RAIN_IMPL_COUNT_MAX = 256`, `RAIN_MATCH_ARM_MAX = 64`) and fatal runtime `abort()` traps (`emit_rt.c:696,892,1441`, `emit_fiber.c:31,51,372`).
  5. **Model-vs-Compiler Formal Gap:** Lean proves standalone abstract models rather than `rainc`'s actual Wuffs/LUF decisions (only the 250-program effect/isolate differential oracle bridges `rainc` to Lean).
  6. **FFI Floating-Point Determinism Hole:** `extern fn` calls in `src/emit_c.c` do not save/restore `MXCSR`/`FPCR`, allowing foreign C libraries to mutate rounding mode or FTZ/DAZ bits.
  7. **CI Feedback Loop, Legacy Pool & Doc Drift:** `tests/run_all.py` (5,981 LOC) + 22 `pr*.py` suites run sequentially for ~30 minutes in CI; vestigial leaking `g_rain_cown_pool[1024]` (`emit_rt.c:1437`) remains; `README.md` (`122-170`) and `15-v07-pressure-test.md:10` carry stale v0.6 / pre-macOS-CI statements; and there is no installable `rain` CLI binary for external developers.

---

## 2. Rain vs. Zed Comparative Triage

| Takeaway from Rain vs. Zed Comparison | Decision | Target Phase |
| --- | --- | --- |
| Replace `Result(T, Int)` magic numbers in `std/` & core I/O with zero-cost `Free` error enums | **Adopt Now** | Phase 2 (`v0.8b`) |
| Save/restore `MXCSR`/`FPCR` around `extern fn` calls | **Adopt Now** | Phase 0 (`v0.8-0`) |
| Replace fixed compiler table caps (`src/rainc.h`) + add `1x -> 8x` compile-time scaling gate | **Adopt Now** | Phase 2 (`v0.8b`) |
| Checkable Wuffs/LUF proof certificates (`--emit-certs`) verified by a Lean-proved checker | **Adopt Selectively** (Wuffs/LUF only) | Phase 2 (`v0.8b`) |
| Verified diagnostic `fix_hint` regression tests (`RepairSafety` lightweight harness) | **Adopt Lightweight** (test suite only) | Phase 3 (`v0.8c`) |
| Full `stage1/rainc1.rain` catch-up (v0.2 -> v0.8) | **Defer to v0.9+** (after error enums & FFI buffers lock) | Deferred (`v0.9`) |

---

## 3. Hard Constraints (Every Phase)

- **Zero external dependencies in `rainc` (`src/`):** Pure `-std=c17 -Wall -Wextra -Werror`, upfront bounded `RainArena`, `<= 70` lines/C function, `<= 100` cols in `src/`/`grammar/`/`tools/`/`formal/`, paired assertions + `_Static_assert`, verified under ASan + UBSan + `RAIN_CHECK_LEAKS=1` + TSan.
- **Zero code comments** in all source files; **zero repo build bloat** (all caches/objects/archives exclusively under `~/.cache/rain` or `$RAIN_CACHE_DIR`).
- **Hardened formal bar:** GNU Bison IELR(1) `%expect 0`, Lean `v4.36.0` (`0 sorry`, constructive/`propext`, `formal/kernel_check.py --test-tamper`), dual TLA+ TLC models, and dual-OS GitHub Actions CI (`ubuntu-latest` + `macos-latest`).
- **Pre-1.0 versioning (`0.8.x`):** Do not propose or tag `1.0.0`.

---

## 4. Ordered Phases (`Phase 0` – `Phase 3`)

### Phase 0 — Truth, Hygiene, Fast CI & FFI Determinism *(Foundational; own `/plan` before execution)*
- **Doc Accuracy Sync:** Update `README.md` (verification baseline, Phase 11 roadmap entry, 12 `std/` modules, 43 examples, `34/34` Lean, honest v0.2 Stage-1 scope note) and `docs/research/15-v07-pressure-test.md` (reflect verified macOS ARM64 CI execution).
- **CI Tier Split (`tests/run_all.py` + `.github/workflows/ci.yml`):** Separate fast PR verification (`--tier fast`, targeting `< 5 min` with full grammar, Lean, TLA+, unit/adversarial/sanitizer/TSan checks, and 50–100 seed VOPR smokes) from full soak verification (`--tier full` / scheduled & release 5,000-seed VOPR hammers), keeping every single check runnable locally and in CI with zero skipped safety gates.
- **FFI `MXCSR`/`FPCR` Guard (`src/emit_c.c`):** Save and restore floating-point control state around `extern fn` calls on x86-64 (`stmxcsr`/`ldmxcsr`) and AArch64 (`mrs`/`msr fpcr`) with a negative C FFI test that intentionally flips rounding/FTZ mode and proves Rain `Float64` remains bit-exact.
- **Retire Vestigial `cown_new` Global Pool (`src/emit_rt.c` + remaining legacy examples):** Migrate legacy `cown_new` call sites to scoped `with cown` and delete the leaking 1,024-slot `g_rain_cown_pool_<T>` array (or gate deprecation cleanly if required by `stage1/rainc1.rain`).
- **Exit Gate:** Fast PR CI tier green on Ubuntu + macOS in `< 5 min`, zero doc-vs-code drift, MXCSR/FPCR tamper test passing, zero regressions across full suite.

### Phase 1 — Real M:N Fiber Scalability, Async DNS & Zero-Copy FFI Buffer Output (`v0.8a`) *(own `/plan` before execution)*
- **Fiber Scheduler Overhaul (`src/emit_fiber.c`):**
  - Replace `O(F^2)` linear scans with an FD-indexed watch table + binary min-heap timer wheel + batched `epoll_wait`/`kevent` (skipping reactor syscalls while `worker->ready` is non-empty).
  - Replace all-worker pipe broadcast (`rain_fiber_notify`) with targeted wakeups; scale worker count dynamically to online CPUs (`1..N`, configurable cap) with simple work-stealing across worker ready deques.
  - Eliminate the `RAIN_FIBER_MAX = 4096` synchronous-fallback deadlock hazard (growable/chunked fiber pool with clean backpressure and dynamic allocation instead of 3.06 MiB static BSS).
  - Update `formal/tla/RainFiberScheduler.tla` and TLC verification for work-stealing & targeted wakeup invariants.
- **Non-Blocking DNS (`src/emit_sys.c` / `src/emit_v06.c`):** Offload `dns_resolve` (`getaddrinfo`) inside fiber contexts to a bounded helper thread pool waking the calling fiber via pipe/reactor so slow DNS never stalls a worker OS thread.
- **Audited FFI Mutable Buffer Output (`src/check.c`, `src/emit_c.c`, `examples/tls_kit/`):**
  - Extend `extern fn ... with Ffi` to safely pass `(out: inout ByteBuf)` as `(uint8_t *buf, uint32_t cap, uint32_t *out_len)` (bounds-checked and capability-audited under `R502`), deleting the 7-byte `Int` packing loop (`tls.rain:131-147`) and eliminating ~150k mutex lock/unlocks per MiB in `examples/tls_kit/rain_tls_shim.c`.
  - Upgrade `examples/workloads/edge_proxy.rain` to support HTTP/1.1 keep-alive over TLS 1.3 and re-benchmark Benchmark 5 at **5,000–10,000 live concurrent connections**.
- **Exit Gate:** 5,000+ concurrent fiber loopback test + TLS throughput jump verified natively under ASan/UBSan + TSan + VOPR + updated TLA+ TLC model.

### Phase 2 — Typed `std/` Errors, Dynamic Compiler Tables & Lean-Checked Wuffs Certificates (`v0.8b`) *(own `/plan` before execution)*
- **Typed Error Enums Across `std/` & Core I/O:**
  - Introduce small, zero-cost `Free` error enums (`IoError`, `HttpError`, `JsonError`, `UrlError`, `Base64Error`, `PathError`, `CryptoError`, `TlsError`, `ParseError`) and migrate all `101/101` `std/` `Result` signatures off raw magic `Int` codes, updating `docs/REFERENCE.md`, examples, and tests.
- **Arena-Grown Dynamic Compiler Tables & `1x -> 8x` Scaling Gate (`src/rainc.h`, `src/check.c`, `src/mono.c`, `src/parse.c`):**
  - Replace hard fixed array caps (`RAIN_ENV_COUNT_MAX=128`, `RAIN_MONO_COUNT_MAX=256`, `RAIN_DECL_COUNT_MAX=1024`, `RAIN_IMPL_COUNT_MAX=256`, `RAIN_MATCH_ARM_MAX=64`) with arena-backed growable tables (retaining an explicit upper memory ceiling in `RainArena` for TigerStyle boundedness).
  - Add a fast `1x -> 8x` compile-time scaling regression test (inspired by `zed-benchkit`) ensuring frontend checking/Wuffs/LUF stays near-linear (`O(N log N)` or better).
- **Wuffs/LUF Proof Certificates Bridged to Lean 4 (`src/interval.c`, `formal/RainCore.lean`, `formal/WuffsCert.lean`):**
  - Add `--emit-certs FILE` to `rainc` emitting compact, machine-checkable interval & LUF affine-chain proof certificates for every statically proved overflow-free arithmetic op and zero-bounds-check index/subslice site.
  - Ship a small Lean-proved certificate verifier (`checkWuffsCert` proved sound in Lean 4, locked by `KernelCheck`) and verify real `std/` + workload certificates end-to-end in CI — directly closing the model-vs-compiler gap for Rain's bounds/overflow prover.
- **Exit Gate:** Zero raw-`Int` error codes in `std/`, `1x -> 8x` compile scaling test passing, `rainc --emit-certs` verified by the Lean-proved checker on `std/sort.rain`, `std/http.rain`, and `examples/wuffs_bounds.rain`, plus new locked Lean theorem(s) & tamper tests.

### Phase 3 — External Developer Distribution, `rain init`/`doc` & Verified Repair Hints (`v0.8c`) *(own `/plan` before execution)*
- **Installable `rain` CLI & Packaging:**
  - Package a clean installable `rain` launcher / standalone CLI layout (`rain init`, `rain new`, `rain doc`, `rain version`) plus reproducible Homebrew tap formula (`macOS Apple Silicon` + `Linux`) and quickstart install smoke test so external developers never have to invoke `python3 -B tools/rain.py` from a git clone.
- **Lightweight `RepairSafety` Diagnostic Test Harness (`tests/`):**
  - Automated test applying `rainc`'s top diagnostic `fix_hint`s (`R002`, `R105`, `R206`, `R307`, `R501`, `R503`, `R504`, `R604`, `R606`) to broken Rain snippets and verifying the suggested fix resolves the diagnostic cleanly.
- **Blind v0.8 Agent Trial & Pressure-Test Report (`docs/research/17-v08-pressure-test.md`):**
  - Fresh blind agent trial validating typed `std/` error enums, dynamic `spawn` fibers, and updated `docs/REFERENCE.md`, plus final v0.8 benchmarks and an explicit go/no-go decision on scheduling Stage-1 self-hosting catch-up for `v0.9`.
