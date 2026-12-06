# Research 07 — Rain v0.3 Adversarial Pressure-Test & Blind-Agent Report

**Date:** 2026-12-06  
**Branch:** `feat/rain-v0.3` (PR into `main`)  
**Objective:** Actively red-team Rain v0.3's monomorphized generics, Option 3 compact storage widths & `wire(le/be)` structs, VOPR single-token simulator, and zero-GC `isolate { ... }` fault containment *before* external adversarial PR review — finding real bugs with live ASan/UBSan reproducers, fixing every hole, locking permanent regression tests, and running a blind fresh-agent v0.3 trial.

---

## 1. Adversarial Soundness & Runtime Red-Team Audit (6 Bugs Found & Fixed)

Before opening the PR, we audited [`src/mono.c`](../../src/mono.c), [`src/interval.c`](../../src/interval.c), [`src/check.c`](../../src/check.c), [`src/check_v02.c`](../../src/check_v02.c), [`src/emit_c.c`](../../src/emit_c.c), [`src/emit_rt.c`](../../src/emit_rt.c), and [`src/emit_sim.c`](../../src/emit_sim.c) and fired **46 live exploit PoCs** plus a **1,000-seed VOPR Raft-lite hammer** under ASan/UBSan. **6 real bugs** were uncovered and closed permanently:

| # | Bug / Exploit PoC | Severity | Before Fix (Observed) | Fix Applied & Verified Gate |
| --- | --- | --- | --- | --- |
| 1 | **`with Panic` closer in `defer` / `with ... close` / `with cown ... close`** (`defer boom_close(take b)` where `boom_close` calls `panic(99)`) | **Critical (Double-Panic / Unwind Leak)** | Bypassed checker → aborted binary (`rc=250`) or skipped remaining LIFO cleanups during `rain_trap` unwind | [`src/check.c`](../../src/check.c) & [`src/check_v02.c`](../../src/check_v02.c): shared `check_user_closer` statically rejects any closer declaring `with Panic` (`R204`). |
| 2 | **Dead statements after diverging `panic(...)` / `return` / `retry`** (`panic(7); let dead = 1 +% 2; yield dead`) | **High (Compiler Crash)** | `check_block` stopped early leaving `resolved_type == NULL`; `emit_block` hit `assert(e->resolved_type != NULL)` at `emit_c.c:699` | [`src/rainc.h`](../../src/rainc.h), [`src/check.c`](../../src/check.c), [`src/emit_c.c`](../../src/emit_c.c): mark trailing unreachable statements `is_dead = true` in `check_block` and skip them in `emit_block`, `collect_tramps_block`, and `emit_spawn_helpers_in_block`. |
| 3 | **Always-panicking `isolate { ... panic(7) }` with zero `yield`s** | **Medium (Codegen Error)** | Generated unused label `_rain_iso_end_N:` → failed `clang -Wall -Wextra -Werror` (`-Wunused-label`) | [`src/emit_c.c`](../../src/emit_c.c): emit `if (0) goto _rain_iso_end_N;` before `_rain_iso_end_N: ;` (zero runtime cost, zero warnings). |
| 4 | **Simulated TCP `rain_sim_tcp_close_listener` omitted backlog RST** (caught live by VOPR on Raft-lite seed `#484`, `0x5241494e000001e4`) | **High (Simulator Deadlock)** | Dropped `RPC_SHUTDOWN` reply let controller reconnect right before listener close; unaccepted stream hung forever in `SIM_TS_WAIT_RECV` → `rc=99` deadlock | [`src/emit_sim.c`](../../src/emit_sim.c): drain `ls->backlog` on listener close, setting `peer_reset = true` and waking waiting peers (matching POSIX TCP RST). |
| 5 | **VOPR `--mask` replay event-index drift when `--faults` omits `oom`** | **High (Replay Divergence)** | `rain_sim_fault_locked` counted disabled `oom` events when `g_rain_sim_use_mask == true`, shifting replay indices relative to unmasked runs | [`src/emit_sim.c`](../../src/emit_sim.c): gate masked event counting on `(g_rain_sim_kinds & kind) != 0u` whenever `g_rain_sim_kinds != 0u`. |
| 6 | **Simulated TCP listener `ls->backlog[32]` circular buffer overflow** | **Medium (Silent Corruption)** | Connecting >31 unaccepted clients overwrote `ls->bh` instead of rejecting | [`src/emit_sim.c`](../../src/emit_sim.c): check `((g_sim_lst[lid].bt + 1u) % 32u) == g_sim_lst[lid].bh` in `rain_sim_tcp_connect` and return `err(2)`. |

Every single other attack vector in the 46-case matrix was **already blocked** by v0.3's first-pass checker & codegen — including outer `Cown` inside structs/enums/generic `Box` inside `isolate` (`R608`), outer list/field/arena mutation inside `isolate` (`R608`), unmanaged linear locals across `/`, `-x`, `+=`, byte-trap, and `with Panic` calls (`R201`), `list_clear`/`buf_clear` Wuffs bounds invalidation (`R504`) and borrow checks (`R104`), `u8..u32` overflow in generic structs/nested wire fields/`while` loops (`R505`), `i8..i64` min/max BE/LE round-trips under UBSan, generic `enum`/`struct` linear leak checks (`R201`), generic `id[T]` scoped `Cown`/local `Slice` escape closure (`R101`), and generic mutual recursion cycles (`R303`).

---

## 2. Cross-Feature Consensus Torture Workload (`examples/workloads/raft_lite.rain`)

To stress every Rain v0.3 pillar simultaneously under hostile network, storage, and scheduling conditions, we built [`examples/workloads/raft_lite.rain`](../../examples/workloads/raft_lite.rain) — a 3-node Raft-lite consensus cluster + chaos controller combining:

- Monomorphized generics (`enum Maybe[T]`, `value struct Pair[A, B]`, generic `unwrap_maybe`/`pair_first`/`pair_second`/`log_get_opt`) + auto-growing `List(LogEntry)` (initialized at cap `2` to exercise geometric 2x growth)
- Compact Option 3 `LogEntry` storage (`term: u16, idx: u16, cmd: u32`) + packed `wire(be) struct RaftRpc` (20B) and `wire(be) struct WalRec` (12B) decoded zero-copy via Wuffs subslices `raw[0 .. hsz]` + `wire_view`
- Zero-GC `isolate { ... }` sandboxing every untrusted incoming TCP frame (verified live by injecting a truncated 4B `"BAD!"` frame and a corrupted-checksum 20B frame without crashing or leaking)
- 4 concurrent tasks inside `scope`/`spawn` with scoped `with cown` port discovery (`when`/`retry`) and `SafetyLedger` invariant checking
- Term 1 election + quorum commit (`[101, 102]`), directional `sim_net_partition` isolating old Term 1 leader Node 0 from `{Node 1, Node 2}`, Term 2 majority election of Node 1, stale minority write rejection (`999`) + uncommitted log conflict overwrite after `sim_net_heal()`, and durable `file_sync` + `sim_crash_recover()` WAL torn-write recovery

### Verified Torture Results
- **Bison IELR(1) grammar:** `0` shift/reduce, `0` reduce/reduce conflicts
- **ASan + UBSan (`dev+sanitize`) & Release (`-O3 -flto=thin`):** deterministic output `1616`, `0` leaks, `0` UB
- **ThreadSanitizer (`-fsanitize=thread`):** `0` data races, `0` deadlocks
- **1,000-Seed VOPR Hammer (`rain sim --seeds 1000 --faults net,files,clock,oom,sched,crash --rate 15 --sanitize`):** **`1,000/1,000` seeds passed** (**`298,008` events**, **`44,512` injected faults**, `0` deadlocks, `0` election violations, `0` log divergence, `0` WAL corruption)

---

## 3. Blind Fresh-Agent v0.3 Usability & Convergence Trial

We spawned a completely fresh subagent (`Blind v0.3 Agent`) restricted strictly to reading [`docs/REFERENCE.md`](../REFERENCE.md) (zero access to `src/`, `examples/`, `tests/`, or `tools/`), tasked with building a **Replicated Telemetry Ingestor** in `/tmp/blind_v03_trial.rain` using monomorphized generics, compact storage widths + growable `List`, `wire(be)` + Wuffs subslices + `wire_view`, `isolate { ... }` catching both `panic(code)` and div-by-zero while holding a local `defer buf_free`, 2-task simulated TCP with `sim_net_partition`/`sim_net_heal`, and durable `file_sync` + `sim_crash_recover` WAL recovery under `rain sim --seeds 25 --faults net,files,clock,sched,crash --rate 15`.

### Honest Telemetry
- **`attempts_to_first_check_pass`:** **`6`**
- **`attempts_to_full_pass`:** **`8`** *(Attempt 6 passed `check`, `run --sanitize`, `test --json --sanitize`, and `sim --seeds 25` (1,303 events / 218 faults) on the very first run, failing only `format --check`; Attempt 7 was a deliberate unconditional-assertion probe confirming `sim_net_partition` and `sim_crash_recover` fired on 25/25 seeds; Attempt 8 restored dual-mode test checks, formatted, and passed all 5 gates.)*
- **Zero errors** on monomorphized generics, Option 3 compact storage widths, `wire(be)`, `isolate` + `defer buf_free` ASan unwinding, scoped `with cown` owning linear `List(Sample)` + `when`/`retry`, or VOPR fault handling.
- **Errors hit during Attempts 1–5:** `let _ = ...` (`R002`), unparenthesized struct literal in `with cown s = NetState { ... }` (`R002`), mutating outer `var` / capturing `var k` in `when` (`R601`), `let end = off + hdr_sz; buf[off .. end]` losing `end - off == 8` for `wire_view` (`R504`), and unbounded counters using `+` instead of `+%=` (`R503`).

### Friction Points Surfaced by the Blind Agent & Fixed Immediately
1. **Generic `R002` on `let _ = expr`** → added targeted parser diagnostic in [`src/parse.c`](../../src/parse.c) hinting `"to discard a value, write '_ = expr' instead of 'let _ = expr'"`.
2. **Missing full return signatures for `wire_*`, `tcp_*`, `file_*`, underspecified `sim_net_partition`/`sim_crash_recover` semantics, missing `with`/`with cown` struct-literal parenthesization note, and inline `xs[off .. off + k]` Wuffs idiom** → documented explicitly in [`docs/REFERENCE.md`](../REFERENCE.md) and added the inline subslice hint to `wire_view` `R504` in [`src/interval.c`](../../src/interval.c).
3. *(Deferred to v0.4)* A `sim_is_active() -> Bool` builtin for dual-mode `rain test` / `rain sim` assertions, Wuffs affine equality propagation across `let end = off + k`, and richer expected/actual fields in `rain test --json` failures.

---

## 4. Suggested Focus Areas for Adversarial PR Review

To save the reviewing agent time, here are the highest-value attack surfaces in Rain v0.3:
1. **Monomorphizer (`src/mono.c`):** Check type substitution & specialization deduplication when mixing region params `[r]` and type params `[T]`, generic structs/enums wrapping linear or region-borrowed types, and recursive generic instantiation cycle detection.
2. **Compact storage widths & `wire(le/be)` (`src/interval.c`, `src/emit_c.c`, `src/emit_rt.c`):** Verify signed/unsigned endian round-trips (`i8..i64`, `u8..u32`), unaligned `memcpy` reads, Wuffs `R505` write checks across compound assignments / loops / nested wire fields, and Wuffs `xs[a .. b]` subslice bounds & borrow tracking.
3. **Zero-GC `isolate` & unwinding (`src/check.c`, `src/check_v02.c`, `src/emit_c.c`, `src/emit_rt.c`):** Probe `R608` isolation barriers (outer mutation, outer `Cown` inside arbitrary containers, transitive `scope`), `R201` unmanaged linear locals across trapping ops, `R204` panic-free closer enforcement, and `setjmp`/`longjmp` LIFO cleanup stack depth restoration across nested `isolate` + `when` + `handle` + `defer`.
4. **VOPR simulator (`src/emit_sim.c`, `tools/rain_sim.py`):** Probe single-token lockstep determinism, deadlock detection (`rc=99`), asymmetric TCP partitions + listener-close backlog RST + full-backlog rejection, torn-write WAL crash recovery, and masked fault replay fidelity.
5. **Lean 4 formal core (`formal/RainCore.lean`, `formal/baseline.json`, `formal/kernel_check.py`):** Verify that all 22 locked theorems and 71 SHA-256-locked definitions remain constructive (`[]` / `[propext]`, zero `Quot.sound` / `Classical.choice` / `sorry`, macro/notation spoofing forbidden) and faithfully model `isolate` panic discharge, ordered LIFO linear cleanup unwinding, `R201` zero-live-leak completeness, and 7-width Option 3 two's-complement round-trip soundness.

---

## 5. Full PR 2 Adversarial Audit Follow-Up (26 Findings Closed & Locked)

Following the initial v0.3 build, a full-repository adversarial review uncovered 26 soundness, codegen, VOPR replay, tooling, formal, and hygiene edge cases (`C1`–`C11`, `R1`–`R10`, `N1`–`N5`) — including `retry`/`freeze`/outer-field `inout` inside `isolate`, `expect` & pending linear temporaries across `Panic`, multi-object `__attribute__((weak))` runtime state coalescing, cyclic/oversized/empty `wire` structs, wrapping `+%` in Wuffs bounds guards, subslice `xs[a..b]` borrow/call-alias locking, `inout Slice(r)` region invariance, `var` reassignment `len_range` invalidation, linear field move projection, bijective `Z`-escaped monomorphization, 4,096-event arbitrary-width VOPR `--mask` replay + deterministic `cown_id` + per-stream FIFO TCP delivery + durable VFS prefix preservation, non-blocking contested multi-candidate Raft elections + strict WAL recovery under `oom`, `22/22` Lean 4 theorems + `71/71` SHA-256 definition locks, and string-stripped `499`-function TigerStyle verification. Every finding is fixed and permanently guarded by `check_v03_adversarial_regressions` in [`tests/run_all.py`](../../tests/run_all.py).
