# Research 06 — Rain v0.2 Adversarial Pressure-Test & Blind-Agent Report

**Date:** 2026-12-06  
**Branch:** `feat/rain-v0.2` (PR into `main`)  
**Objective:** Actively red-team Rain v0.2's static soundness guarantees, concurrency runtime, and agent-first ergonomics *before* external adversarial PR review — finding real bugs, proving exploits with live ASan/UBSan reproducers, fixing every hole, locking permanent regression tests, and running a blind fresh-agent v0.2 trial.

---

## 1. Adversarial Soundness Red-Team Audit (13 Bugs Found & Fixed)

Before opening the PR, we audited `src/interval.c`, `src/check.c`, `src/check_v02.c`, `src/region.c`, `src/builtins.c`, `src/builtins_sys.c`, `src/emit_c.c`, `src/emit_rt.c`, `src/emit_cap.c`, and `src/emit_sys.c` line by line and executed 16 live exploit PoCs under ASan/UBSan. **13 real bugs** bypassed the initial v0.2 checker or misbehaved at runtime — including **3 live UBSan overflows / out-of-bounds reads**, **2 NLL loop UAFs**, **4 scoped `with cown` escape vectors**, and **dynamic `Cown` aliasing across `when` boundaries**.

| # | Bug / Exploit PoC | Severity | Before Fix (Observed) | Fix Applied & Verified Gate |
| --- | --- | --- | --- | --- |
| 1 | **Wuffs 4-variable `while` dependency chain** (`d = c; c = b; b = a; a = INT64_MAX; d + 1`) | **Critical (UB)** | Bypassed checker → **UBSan signed integer overflow crash** (`9223372036854775807 + 1`) | `src/interval.c`: run up to 8 widening iterations; if still widening on the final iteration, widen **all** modified variables in `ModSet` to `iv_top()`, guaranteeing a sound post-fixpoint for chains of arbitrary length (`R503`). |
| 2 | **`collect_block_mods` omitted `ST_SCOPE` inside `while`** (`scope { spawn [var x] { x = INT64_MAX } }`) | **Critical (UB)** | Bypassed checker → **UBSan signed integer overflow crash** | `src/interval.c`: scan `ST_SCOPE` mutable `spawn` captures into `ModSet` and traverse `EX_WHEN` + `iv_root_var` for `inout` calls (`R503`). |
| 3 | **Stale upper container length after `while`/`scope` growth** (`var b = "abc"` growing via `bytes_push_byte` left `len_range.hi == 3`) | **Critical (OOB)** | Bypassed checker → **UBSan OOB read** (`index -10 out of bounds for uint8_t[1024]`) | `src/interval.c`: store `max_len` on `IVar` and reset `len_range = [0, max_len]` on `while`/`scope` container mutation (`R504`). |
| 4 | **`xs[0] = try list_pop(inout xs)` evaluation-order mismatch** | **Critical (OOB)** | Bypassed checker (checked `lhs` bounds before `list_pop` shrank `len` to 0) | `src/interval.c` & `src/emit_c.c`: evaluate RHS `value` before LHS `lhs` in both `check_iv_assign` and `emit_stmt_assign_v02` (`R504`). |
| 5 | **NLL `while` back-edge truncated outer-block scan** (`bs->scope_depth <= v->scope_depth` broke before scanning statements after `while`) | **Critical (UAF)** | Bypassed checker (allowed mutating `ByteBuf` inside `while` while outer `Slice` was read after `while`) | `src/check.c`: push back-edge with `scope_depth + 1u` and break only on strict `<` (`R104`). |
| 6 | **NLL `while` condition ignored** (`while slice_len(sl) > 0 { buf_push_byte(inout b, 66) }`) | **Critical (UAF)** | Bypassed checker (mutated `b` while `sl` remained live in loop condition) | `src/check_int.h` & `src/check.c`: track `loop_cond` on `BlockSlice` and scan it in `var_used_later` (`R104`). |
| 7 | **Scoped `with cown` escape via struct/enum literal, unregioned `var`, or `Cown`-bearing `inout` helper** | **Critical (Stack UAR)** | Bypassed checker (`type_assignable` erased `@x` into `Holder { c: x }`, `BoxC.Some(x)`, `stash(x, inout h)`, `b = a`) | `src/region.c`, `src/check.c`, `src/check_v02.c`: added recursive `type_has_cown`; blocked storing/assigning scoped `Cown(T, @x)` into structs, enums, unregioned `Cown` vars, or helpers whose return/`inout`/other-`Cown` params contain `Cown` (`R101`). |
| 8 | **Dynamic `Cown` aliasing across `when (read a, inout b)` / `when (inout a, inout b)`** (`f(c, c)` aliasing `Slice` borrow, `inout` args, or Wuffs facts) | **Critical (UAF / OOB / UB)** | Bypassed checker (`rain_cown_acquire_all` deduplicated identical addresses, allowing aliased `read`/`inout` pointers) | `src/check_int.h`, `src/check.c`, `src/check_v02.c`, `src/interval.c`: enforce **Wuffs-style flow-sensitive distinct-cown proving (`R603`)** on multi-cown `when` arms with any `inout` on same-type cowns — proved automatically for distinct `with cown` scopes (`@a != @b`) or via `if cown_id(a) != cown_id(b)` guards (zero runtime panics!). |
| 9 | **`arena_new`/`pool_new` accepted linear & region types; `list_new` missed bare `View[r]`** | **High (Linear Leak / Double-Free)** | Bypassed checker (`arena_new(Token, 4)` dropped linear `Token`s silently) | `src/region.c`, `src/builtins.c`, `src/builtins_sys.c`: unified `type_forbidden_in_container` rejecting linear, view, handle, and region-parameterized element types (`R303`). |
| 10 | **`freeze(take a)` allowed with custom `defer` closer** | **High (Null Deref)** | Bypassed checker (`custom_close` received hollowed-out `Arena` with `items == NULL` and stale `alive_count > 0`) | `src/check_int.h`, `src/check_v02.c`, `src/builtins.c`, `src/emit_rt.c`: permit `freeze(take a)` only on unmanaged or `defer arena_free(take a)` arenas (`R205`), and zero `len`/`alive_count`/`cap` inside `rain_freeze_T`. |
| 11 | **`with cown ... close sync_closer` inside `when`** | **High (ABBA Deadlock)** | Bypassed `R606` (`check_cown_closer` didn't check `when_depth > 0 && uses_cown_sync`) | `src/check_v02.c`: enforce `R606` on `tcp_close_*` and `cfn->uses_cown_sync` inside `check_cown_closer`. |
| 12 | **`handle` capability restoration ran before `defer`/`with` closers on early `return`/`try`** | **Medium-High (Runtime Bug)** | `emit_managed_cleanups` restored `g_rain_caps` before invoking inner `defer` closers that needed the handler | `src/emit_c.c`: unified `MG_VAL`, `MG_COWN`, and `MG_CAP` onto one exact-LIFO unwinding stack (verified by live early-return `handle Stdio` + `defer flush_audit` test). |
| 13 | **Struct/enum fields holding valid `Cown(T)` failed C compile + `_Thread_local` sim VFS broke cross-thread WAL in `rain sim`** | **Medium (Codegen / Sim)** | `Rain_Cown_Int` emitted after struct defs; `RAIN_SIM_MODE` `OsFiles` invisible across `spawn` threads | `src/emit_rt.c`: emit forward `Rain_Cown_*` typedefs before structs/enums. `src/emit_cap.c` & `src/emit_sys.c`: mutex-protected process-shared `g_rain_sim_files[32]` VFS for `OsFiles` under `-DRAIN_SIM_MODE`. |

All 15 red-team exploits + 7 follow-up soundness/positive regression cases are permanently locked into [`tests/run_all.py`](../../tests/run_all.py) (`160/160` safety cases).

---

## 2. Cross-Feature Systems Torture Workload (`examples/workloads/event_broker.rain`)

To stress every v0.2 pillar simultaneously in one real systems program, we built [`examples/workloads/event_broker.rain`](../../examples/workloads/event_broker.rain) — a multi-partition concurrent Pub/Sub & replicated WAL event broker combining:

- Top-level `const` + `'static` `str_slice("BRK1")` header tag
- Wuffs-proved zero-bounds-check `buf[off .. off + 7]` binary wire codec + bitwise checksum (`&`, `|`, `^`, `<<`, `>>`, `~`) + corruption detection
- Data-carrying `enum BrokerFrame` + exhaustive `match`
- Non-lexical last-use borrow release (`buf_slice` checked then immediately appending to `ByteBuf` without extra braces) + local field-path disjointness (`inout totals.count, inout totals.amount`)
- Removable generational `Pool(Subscriber)` proving immediate ABA-safe slot reuse (`pool_handle_id` match, stale handle rejected)
- Monotonic `Arena(LogRecord)` with infallible `log[h].weight +%= ...` + $O(1)$ `freeze(take log)` shared lock-free across parallel `scope`/`spawn` workers
- Scoped linear `with cown p0 = ... close list_free(take p0)` and `p1`, 5 concurrent OS threads (`2` producers + `1` cross-partition rebalancer proved distinct via `cown_id(a) != cown_id(b)` + `2` consumers using multi-arm `when (inout p0) { if ... { retry } ... yield ... } or when (inout p1) { ... }`)
- Flat linear `defer` cleanup + fault-tolerant WAL persistence & network ack under `OsFiles` / `OsClock` / `MockNet`

### Verified Torture Results
- **Bison IELR(1) grammar:** `0` shift/reduce, `0` reduce/reduce conflicts
- **ASan + UBSan (`dev+sanitize`) & Release (`-O3 -flto=thin`):** deterministic output `6607`, `0` leaks, `0` UB
- **ThreadSanitizer (`-fsanitize=thread`):** `0` data races, `0` deadlocks
- **Deterministic Simulation (`rain sim --seeds 250 --faults net,files,clock,oom,sched --sanitize`):** **`250/250` seeds passed** with **`879` injected faults** and exact conservation (`total_cnt == 40`, `total_amt == 4200`, `score == 6607`)

---

## 3. Blind Fresh-Agent v0.2 Usability & Convergence Trial

We spawned a completely fresh subagent (`Blind v0.2 Agent`) restricted strictly to reading [`docs/REFERENCE.md`](../REFERENCE.md) (zero access to `src/`, `examples/`, `tests/`, or `tools/`) and invoking only `rain check --json`, `rain run`, `rain test --json`, `rain sim`, and `rain format`, tasked with building a **Concurrent Job Dispatcher** using `const`, `enum`/`match`, Wuffs `ByteBuf` `buf[i]` + bitwise ops + `defer`, monotonic `Arena` + `freeze` parallel `scope`/`spawn`, and two scoped `with cown` `List(Job)` queues with multi-arm `when ... or when` + `retry` + `yield` + `rain sim --seeds 25 --faults sched,oom`.

### Honest Telemetry
- **`attempts_to_first_check_pass`:** **`2`**
- **`attempts_to_full_pass`:** **`3`**
- **Attempt 1 (`rain check`):** **Zero errors** on Wuffs bounds/proving, bitwise ops, `enum`/`match`, `defer`, `Arena`/`freeze`, `scope`/`spawn`, `with cown`, `when...or`/`retry`/`yield`, and inline `test`. Only failure: `bytes_from_slice` returned `Result(Bytes, Int)` rather than `Bytes`, causing `R303`/`R207` in `main()`'s printing helper.
- **Attempt 2 (`check` + `run` + `test` + `sim(25)` + `format --check`):** `check`, `run`, `test`, and `sim(25/25, 18 OOM faults)` all passed immediately; `run` printed a double newline because `bytes_print` implicitly appends `\n`; `format --check` exited `1` silently on missing blank lines between consecutive `const`s.
- **Attempt 3:** All 5 gates (`check`, `run`, `test`, `sim(25)`, `format --check --forbid-comments`) exited `0`.

### Friction Points Uncovered by the Blind Agent & Fixed Immediately
1. **Silent `rain format --check` failures** → fixed in [`tools/rain_format.py`](../../tools/rain_format.py) to report `<file>:<line>: needs formatting (run 'rain format --write <file>')`, support multiple files, and group consecutive `const` declarations cleanly.
2. **Generic `R303` messages on `bytes_*` builtins** (`"check types"`) → fixed in [`src/builtins.c`](../../src/builtins.c) and [`src/builtins_sys.c`](../../src/builtins_sys.c) to report exact expected vs. actual types (e.g., `got Result`) and hint `"unwrap Result with 'try' or 'match'"`.
3. **Missing builtin signatures, `defer arena_free` + `freeze` idiom, `main()`/`bytes_print` newline behavior, `cown_id` distinctness, and `rain sim` auto-`test`/OOM error-code docs** → documented directly in [`docs/REFERENCE.md`](../REFERENCE.md).

---

## 4. Suggested Focus Areas for Adversarial PR Review

To save the reviewing agent time, here are the highest-value attack surfaces remaining in Rain v0.2:
1. **Wuffs prover soundness (`src/interval.c`):** Check relational fact invalidation (`RF_VAR_LT_LEN`, `RF_VAR_LE_LEN`, `len_of`) across complex `if`/`else`/`match`/`while` joins, `extract_var_plus_const` overflow edge cases, and `unwrap_or` interval joining.
2. **Region / NLL / `freeze` / `defer` interactions (`src/check.c`, `src/check_v02.c`, `src/emit_c.c`):** Probe shadowing of borrowed owners at the same `scope_depth`, `Slice(r)` inside `Result` or nested structs across `match`/`if`, and `defer` LIFO unwinding across `retry`/`yield`/`try`/`return`.
3. **Concurrency & C11 memory model (`src/emit_rt.c`, `src/emit_c.c`, `formal/tla/RainCownRuntime.tla`):** Verify Dekker `g_rain_waiters` + `version` wait-ticket protocol under weak memory models (ARM64 M3 Max), scoped `with cown` escape closure (`R101`), and `R603` distinct-cown flow facts across `if`/`while`/reassignment.
4. **Stage-1 compiler parity (`stage1/rainc1.rain`) & Lean 4 differential oracle (`tests/run_all.py`):** Verify whether Stage-1's subset checker diverges from Stage-0 on any corner cases and whether the Lean 4 `RainCore.lean` model faithfully reflects every runtime assumption.
