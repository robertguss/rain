# Rain v0.7 Architecture Plan — "Uncolored M:N Fiber Scale, Zero-Cost Closure Specialization & Production HTTPS Daemons"

**Date:** 2026-12-07
**Branch:** `feat/rain-v0.7` (branched from `origin/main` at `212f41d`)
**Status:** All 4 architectural decisions locked (`1A`, `2A`, `3A`, `4A`).
**Non-Goals (explicitly deferred to v0.8+):** Stage-1 self-hosting catch-up (`stage1/rainc1.rain` v0.3–v0.7 parity), custom in-process JIT (TPDE/Cranelift), escaping heap closures, procedural macros, pure-Rain TLS 1.3 cryptography, HTTP/2 & QUIC, and Windows support.

---

## Locked Architectural Decisions (Backed by Cross-Language & Runtime Research)

| # | Decision | Choice | Key Citations & Engineering Rationale |
| --- | --- | --- | --- |
| **1** | **Uncolored Scale & Structured Concurrency** | **1A — Dynamic `spawn [..., take linear]` inside `scope` + M:N Stackful Fibers under `handle Net with IoUring`** | [QEMU `coroutine-ucontext.c` ASan/TSan Fiber Hooks](https://github.com/qemu/qemu/blob/master/util/coroutine-ucontext.c), [Google Sanitizers #1760 (`no_sanitize("address")` around `__sanitizer_start_switch_fiber`)](https://github.com/google/sanitizers/issues/1760), [Zig `std.Io` Uncolored Concurrency](https://cookbook.ziglang.cc/io/), [Go M:N Work-Stealing Runtime & Structured Concurrency](https://go.dev/doc/effective_go). Extends `scope { ... }` so `spawn [...] { ... }` works dynamically inside `while`/`for` loops with zero new keywords and `%expect 0` Bison IELR(1). Loop-nested `spawn` rejects `[var x]` captures (`R604` — sibling write race across iterations), permits `take x` linear resource transfer (moving a per-iteration `TcpStream` into its owning fiber), and guarantees structured join before `scope` exits. Under `handle Net with IoUring`, `scope` multiplexes stackful fibers across M:N OS workers over `kqueue` (macOS) / `epoll` (Linux) with ~30-line `aarch64`/`x86_64` callee-saved context switches, 64 KiB `mmap` stacks + `PROT_NONE` guard pages, ASan + TSan fiber annotations, fiber-aware `when`/`retry` & `clock_sleep_ms` parking, and 100% deterministic VOPR single-token parity. |
| **2** | **Higher-Order Closure Performance** | **2A — Automatic Zero-Syntax Direct-Call Closure Specialization (with Fat-Pointer Fallback) + `Sort.is_sorted_by` / `Sort.binary_search_by`** | Rain v0.6 Benchmark 4 ([13-v06-pressure-test.md](13-v06-pressure-test.md)) showed `Sort.sort_by` (`18 ms`) beating C17 `qsort` (`21 ms`) while trailing Rust `sort_unstable_by` (`4 ms`) due to indirect `(fn_ptr, env_ptr)` calls. Whenever a call site passes an inline closure or named function to a generic or same-module higher-order function, `rainc` automatically specializes the callee to emit a direct call to the `static inline` closure body (`rain_clos_K(env, ...)`), bounded per module with automatic fallback to the fat-pointer path. Requires zero new syntax, zero `Fn`/`FnMut`/`FnOnce` trait proliferation, and lets `clang -O3` inline comparators straight into hot loops. |
| **3** | **Graceful Shutdown & HTTPS/TLS** | **3A — Lexical `Signal` Capability (`OsSignal`/`MockSignal`) + Audited `rain.ffi.json` `pkg_config` Extension + First-Party OpenSSL 3 TLS 1.3 Kit (`MockTls` VOPR)** | [Charter Decision 4](../CHARTER.md), [OpenSSL 3 BIO Architecture (`zoxy` 2026-07 survey)](https://github.com/floatdrop/zoxy/commit/cdd698392e26ed5b6ec7af7150bed664f3df39ee), [Prossimo / `rustls-ffi` C-ABI Interop](https://www.memorysafety.org/blog/compatibility-with-c/). Adds zero-dependency lexical `with Signal` (`signal_listen`, `signal_poll`, `signal_wait`, `signal_mock_raise`) backed by an async-signal-safe self-pipe integrated into the `kqueue`/`epoll` fiber reactor. Keeps `rainc` 100% zero-dependency C17 while extending `rain.ffi.json` with explicitly allowlisted `"pkg_config"` / system libraries alongside SHA-256-pinned C shims — shipping a first-party OpenSSL 3 non-blocking BIO TLS 1.3 kit (`TlsCtx`/`TlsConn`, `MockTls` in VOPR, using 7-byte packed `Int` C-ABI marshaling rather than adding mutable raw-pointer FFI parameters) verified on both Linux (`libssl-dev`) and macOS (`openssl@3`), while also unlocking SQLite/Zstd/native C libraries for users. |
| **4** | **Stdlib, Cross-File LSP, Formal Proofs & Capstone** | **4A — `std/{url,base64,log}` + Cross-File `rain lsp` (Completion & Workspace Symbols) + Lean #32–#34 + TLA+ Fiber Model + `edge_proxy.rain` 5k VOPR & Benchmarks** | Ships 3 focused pure-Rain modules (`std/url.rain` zero-copy `UrlView[r]`, `std/base64.rain` RFC 4648, `std/log.rain` structured JSON-lines), upgrades `rain inspect`/`rain lsp` for cross-module hover, go-to-definition, `workspace/symbol`, and dot-triggered `textDocument/completion`, locks Lean 4 theorems #32–#34 (`34/34`) + `formal/tla/RainFiberScheduler.tla`, and proves everything end-to-end via `examples/workloads/edge_proxy.rain` (5,000-seed parallel VOPR + 1,000+ live concurrent connections + Benchmark 4 & 5 + Blind v0.7 Agent trial). |

---

## Constraints & Hygiene Guardrails

- **Zero external dependencies in `rainc` (`src/`):** Compiler remains pure `-std=c17 -Wall -Wextra -Werror` with `RainArena` upfront allocation, `<= 70` lines per C function, `<= 100` columns in `src/`/`grammar/`/`tools/`/`formal/`, paired assertions + `_Static_assert`, verified under ASan + UBSan + `RAIN_CHECK_LEAKS=1` + TSan.
- **Zero code comments** across all source files (`.c`, `.h`, `.y`, `.lean`, `.py`, `.tla`, `.cfg`, `.rain`).
- **Zero repo build bloat:** All build artifacts, FFI archives, and cached packages live exclusively in `~/.cache/rain` or `$RAIN_CACHE_DIR`.
- **Hardened formal bar:** Bison IELR(1) `%expect 0`, Lean `v4.36.0` (`-DwarningAsError=true -DautoImplicit=false`, `0 sorry`, constructive/`propext`, `formal/kernel_check.py --test-tamper`), TLA+ TLC exhaustive model checking, and dual-OS GitHub Actions CI (`ubuntu-latest` + `macos-latest`).

---

## Ordered Implementation Slices (`v0.7a` – `v0.7d`)

### Slice `v0.7a` — Dynamic `spawn [..., take linear]` + M:N Stackful Fibers (`kqueue`/`epoll` + ASan/TSan) + TLA+ & Lean Theorem #32
- **Grammar & Checker (`grammar/rain.y`, `src/parse.c`, `src/check.c`, `src/check_v02.c`, `src/region.c`):**
  - Extend `spawn [captures] { ... }` capture list to support `take x` (moving a `Linear` or `Owned` local cleanly into the spawned fiber, marking `x` consumed in the parent scope).
  - Allow `spawn` dynamically inside `while`/`for` loops nested within `scope { ... }` (enforcing `R604` to reject `[var x]` captures inside loops, forbidding `break`/`continue`/`return` across `spawn`, and guaranteeing parent borrows outlive the enclosing `scope`).
- **M:N Stackful Fiber Runtime (`src/emit_fiber.c` / `src/emit_rt.c`, `src/emit_sys.c`, `src/emit_c.c`, `src/emit_sim.c`):**
  - Portable ~30-line callee-saved context switch for `aarch64` (macOS Apple Silicon + Linux ARM64) and `x86_64` (Linux x86_64), with 64 KiB `mmap` stacks + `PROT_NONE` guard pages and stack pool recycling.
  - Explicit **ASan** (`__sanitizer_start_switch_fiber` / `__sanitizer_finish_switch_fiber` inside `__attribute__((no_sanitize("address")))`) and **TSan** (`__tsan_create_fiber` / `__tsan_switch_to_fiber` / `__tsan_destroy_fiber`) hooks verified under both sanitizers.
  - M:N worker-thread pool (`N` bounded workers) multiplexed over `kqueue` (macOS) / `epoll` (Linux) under `handle Net with IoUring`; non-blocking TCP/UDP/UnixSocket/timer (`clock_sleep_ms`) and `when`/`retry` version-wait park the current fiber without blocking its OS worker thread; dynamic `scope` join waits until all spawned fibers complete (`atomic` counter + wakeup).
  - Deterministic VOPR single-token scheduler (`-DRAIN_SIM_MODE`) extended seamlessly to dynamic `spawn`s and `take` linear transfer (supporting hundreds/thousands of dynamic tasks per seed with instant deadlock detection `rc=99`).
- **Formal Proofs:**
  - **Lean 4 Theorem #32:** `mn_fiber_scope_join_no_dangling_borrow` — proves structured dynamic `scope` join guarantees every spawned fiber terminates before any borrowed stack frame exits.
  - **TLA+ TLC Model (`formal/tla/RainFiberScheduler.tla`):** Models M:N fiber queue dispatch, `when`/`retry` fiber parking & wakeup, and dynamic `scope` join barrier (0 deadlocks, 0 lost wakeups, 0 orphan fibers).
- **Exit Gate:** `examples/v07a_mn_fibers.rain` (spawning 200+ concurrent fibers over loopback TCP + `Cown` + `when`/`retry` + `take conn`), 50-seed VOPR, native TSan (`0` races) + ASan/UBSan + `RAIN_CHECK_LEAKS=1`, and negative `R604`/`R201`/`R101` tests.

### Slice `v0.7b` — Zero-Cost Direct-Call Closure Specialization + `Sort.is_sorted_by` / `Sort.binary_search_by` & Lean Theorem #33
- **Compiler Specialization Pass (`src/mono.c`, `src/closure.c`, `src/emit_c.c`):**
  - Detect direct calls to generic or same-module functions with `fn(...) -> ...` parameters receiving an inline closure literal or named function.
  - Emit a specialized clone (`fn__clos_K`) taking the concrete capture-frame pointer `void *env` and invoking the `static inline` lifted closure body directly (zero indirect function-pointer calls), bounded by a per-module specialization cap with automatic fallback to the existing fat-pointer path.
- **Stdlib & Examples:** Add `Sort.is_sorted_by` and `Sort.binary_search_by` in `std/sort.rain`; ship `examples/v07b_closure_spec.rain`; verify generated C for `Sort.sort_by` contains zero indirect `->fn(` calls on specialized paths.
- **Approved performance follow-up:** Update `Sort.sort_by` with a single-pass partition. Callers may observe a different comparator call count and order. Keep the zero-allocation introsort bounds and verify the same sorting contract through specialized and forwarded callbacks.
- **Formal (Lean 4 Theorem #33):** `closure_specialization_preserves_semantics` — proves direct-call specialization over a static closure body is observationally equivalent to fat-pointer invocation.
- **Exit Gate:** Benchmark 4 (`Sort.sort_by` 200k closure sort) drops from `12–18 ms` to `~4–6 ms` (via closure specialization plus the approved single-pass partition in `std/sort.rain`), all existing `v0.6a` closure tests + ASan/UBSan/TSan green.

### Slice `v0.7c` — Lexical `Signal` Capability, Audited `rain.ffi.json` `pkg_config` + OpenSSL 3 TLS 1.3 Kit & Lean Theorem #34
- **OS `Signal` Capability (`src/builtins_v06.c` / `src/emit_v06.c`, `src/check.c`, `src/emit_sim.c`):**
  - Add `EFF_SIGNAL` (`with Signal`, `OsSignal` / `MockSignal`): `signal_listen(sig: Int) -> Result(Unit, Int)` (`SIGHUP=1`, `SIGINT=2`, `SIGTERM=15`), `signal_poll() -> Int`, `signal_wait(timeout_ms: Int) -> Result(Int, Int)` (fiber-aware self-pipe integrated into `kqueue`/`epoll`), and `signal_mock_raise(sig: Int) -> Unit`.
  - Reject `signal_wait` inside `when` (`R606`) and enforce `with Signal` (`R501`).
- **Audited `rain.ffi.json` System-Library Extension (`tools/rain.py`, `.github/workflows/ci.yml`):**
  - Extend `rain.ffi.json` schema with audited `"pkg_config"` (strictly validated package names) and `"system_libs"` allowlists alongside SHA-256-pinned C shim files; enforce tamper & unlisted-symbol checks.
  - Ensure `.github/workflows/ci.yml` installs `libssl-dev pkg-config` (Ubuntu) and `openssl@3 pkg-config` (macOS) for testing the TLS kit while `rainc` itself stays 100% zero-dependency.
- **First-Party TLS 1.3 Kit (`examples/tls_kit/`):**
  - SHA-256-pinned C17 OpenSSL 3 non-blocking BIO shim (`rain_tls_shim.c`) + `rain.ffi.json` + Rain wrapper (`tls.rain`) exposing `TlsCtx`/`TlsConn` (linear handles), `tls_server_ctx`, `tls_client_ctx`, `tls_accept`, `tls_connect`, `tls_read_buf`, `tls_write_buf`, `tls_close`, plus deterministic `MockTls` fallback when `sim_is_active()`.
- **Formal (Lean 4 Theorem #34):** `signal_self_pipe_wake_sound` — proves writing a byte per signal into the bounded self-pipe before checking the pending flag guarantees no wakeup is lost between `signal_poll` and `signal_wait`.
- **Exit Gate:** `examples/v07c_signal_tls.rain` (real loopback TLS 1.3 HTTPS handshake + echo + graceful `SIGINT`/`SIGTERM` self-signal drain), 50-seed VOPR, FFI tamper rejection tests, ASan/UBSan + `RAIN_CHECK_LEAKS=1`.

### Slice `v0.7d` — `std/{url,base64,log}`, Cross-File `rain lsp`, `edge_proxy.rain` 5k VOPR Capstone, Benchmarks & Blind v0.7 Trial
- **Pure-Rain Stdlib (`std/`):**
  - `std/url.rain`: Zero-copy `UrlView[r]` (`scheme`, `host`, `port`, `path`, `query`, `fragment`), `Url.parse[r]`, `Url.query_get[r, s]`, `Url.percent_decode`, `Url.percent_encode`.
  - `std/base64.rain`: Wuffs-proved RFC 4648 `Base64.encode`, `Base64.decode`, `Base64.encode_url`, `Base64.decode_url`.
  - `std/log.rain`: Structured JSON-lines `Log.write_event(level, msg, req_id, latency_ms, out)` + `Log.emit_stdio` (`with Clock, Stdio`).
- **Cross-File `rain lsp` (`src/inspect.c`, `tools/rain_lsp.py`):**
  - Emit imported symbol metadata (`origin_module`, `origin_file`, `origin_line`) from `rainc inspect --json`.
  - Upgrade `tools/rain_lsp.py` for cross-file `textDocument/definition` & `textDocument/hover` (`Mod.fn` jumping into `std/` or local/`rain.lock` `.rain` files), `workspace/symbol`, and dot-triggered `textDocument/completion` (`Http.`, `Url.`, `Base64.`, `Log.`, `Sort.`).
- **Capstone Workload (`examples/workloads/edge_proxy.rain`):**
  - Production Concurrent M:N Fiber HTTPS/HTTP Edge Proxy & Token-Auth Rate Limiter combining dynamic `spawn [..., take conn]` inside `scope` under `handle Net with IoUring`, TLS 1.3 termination (`examples/tls_kit/` natively, `MockTls` under VOPR), graceful `Signal` (`SIGTERM`) drain, `std.Url` + `std.Base64` bearer-token verification, `std.Log` structured JSON audit log, specialized `Sort.sort_by` p50/p99 latency leaderboard, `Cown(Stats)` atomic rate-limiting, and incremental header-time framing validation (`Http.parse_request_head` / `Http.request_capped`).
- **Final Verification Gate:**
  - **5,000/5,000 parallel VOPR seeds** (`--jobs 8 --faults net,files,clock,oom,sched,crash --rate 15 --sanitize` + `RAIN_CHECK_LEAKS=1`) + live **1,000+ concurrent connection** M:N fiber native stress test + TSan (`0` races) + ASan/UBSan.
  - Head-to-head Benchmarks (`docs/research/15-v07-pressure-test.md`): Benchmark 4 re-run (`Sort.sort_by` specialized vs v0.6 `18 ms`, C17 `qsort`, Rust `sort_unstable_by`) + Benchmark 5 (1,000+ concurrent loopback connections throughput & peak RSS).
  - Fresh **Blind v0.7 Agent trial** (`docs/research/15-v07-pressure-test.md`) + immediate doc/diagnostic fixes.
  - `34/34` locked Lean 4 proofs + tamper checks, both TLA+ TLC models (`RainCownRuntime.tla` + `RainFiberScheduler.tla`), Bison IELR(1) `%expect 0`, Stage-1 fixed point, TigerStyle lint, 0 comments, 0 repo bloat, and dual-OS GitHub Actions CI (`ubuntu-latest` + `macos-latest`) green!
