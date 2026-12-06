# Rain

**An agent-first, formally verified native systems programming language — designed, spiked, and built in the open from day one.**

> **Status: Rain v0.3 (Phases 0–7 Complete) — Monomorphized Generics, Storage-Only Compact Integer Widths & Zero-Copy `wire(le/be)` Structs, VOPR Single-Token Deterministic Simulation (1,000/1,000 Raft-Lite Seeds), Zero-GC `isolate` Fault Containment, Self-Hosted Stage-2 == Stage-3 Parity & 22/22 Lean 4 Locked Soundness Proofs.**
> Every architectural pillar in [`docs/CHARTER.md`](docs/CHARTER.md), [`docs/REFERENCE.md`](docs/REFERENCE.md), and [`docs/ROADMAP.md`](docs/ROADMAP.md) is implemented in a zero-dependency C17 Stage-0 compiler (`src/`) **with Stage-1 self-hosting (`stage1/rainc1.rain`)**, backed by a conflict-free Bison IELR(1) grammar (`%expect 0`), 22 locked constructive Lean `v4.36.0` soundness theorems + 71 SHA-256-locked definitions + 250-program differential oracle fuzzing, an exhaustive TLA+ TLC model of the real 64-bit version wait-ticket concurrency protocol, a VOPR-grade single-token deterministic simulator (`rain sim`) with simulated TCP partitions and torn-write WAL crashes, zero-GC `isolate { ... }` fault containment, zero-ambient OS capabilities, SHA-256-pinned C-ABI FFI, and agent-first tooling (`rain format`, `rain diff`, `rain sim`, `rain mcp`).

---

## Why Rain

- **Monomorphized generics, compact storage widths & zero-copy `wire(le/be)` structs:** Parametric `struct Name[T]`, `enum Name[T]`, and `fn name[T]` (mixing type and region params `[T, r]`), auto-growing linear `List(T)` and `ByteBuf`, Wuffs-proved zero-bounds-check subslices `xs[a .. b]` (`R504`), **Option 3 storage-only compact widths** (`u8..i64` strictly on struct fields while expressions stay cast-free `Int`, with Wuffs write range proofs `R505` and zero silent truncation), and alignment-1 endian-explicit `wire(le)`/`wire(be)` structs + `WireView(T, r)` (`wire_view`, `wire_size`, `wire_append`, `wire_to_bytes`, `wire_decode`).
- **Region-first memory safety without `'a` lifetime soup:** Flat call-site parameter modes (`read`, `inout`, `take`), local field-path disjointness (`inout p.a, inout p.b`), non-lexical last-use borrow release, infallible monotonic `Arena(T)` indexing (`a[h].val +%= 1` with zero `Result`/generation checks), $O(1)$ `freeze(take a)` -> `FrozenArena(T)` for lock-free parallel reads across `scope`/`spawn`, removable generational `Pool(T)` with ABA-safe slot reuse, and strict linear resources (`linear struct`, `with ... close`, flat LIFO `defer`, exhaustive destructuring & `match`).
- **Zero C UB, Wuffs $O(n)$ bounds proving & zero-GC `isolate` fault containment:** Plain `+`, `-`, `*`, and unary `-` are statically proved overflow-free via a forward 128-bit interval & relational flow-fact prover (`R503` without `with Panic`); explicit wrapping ops (`+%`, `-%`, `*%`); direct container indexing `xs[i]` and subslicing `xs[a .. b]` emit zero runtime bounds checks (`R504`); lexical `isolate { ... yield val } -> Result(T, Int)` discharges `with Panic`, statically blocks outer mutation, outer `Cown`s, and `scope` (`R608`), proves zero unmanaged linear leaks across trapping ops (`R201`), and unwinds local `with`/`defer`/`with cown` resources in strict LIFO order with zero GC and zero leaks under ASan/UBSan.
- **Composable, deadlock-free, uncolored concurrency:** Stack-framed scoped `with cown name = init { ... } [close closer(take name)]` (non-escaping `R101`, owning linear containers cleanly), mode-annotated `when (read a, inout b)` + multi-arm `or when (...)` + Guard-Before-Mutate `retry` (`R607`) + value-producing `yield` backed by a zero-spin 64-bit monotonic `version` wait-ticket protocol, static call-graph ABBA deadlock closure (`R606`), structured `scope { spawn [...] { ... } }` fork-join parallelism (`R604`), and lexical effect handlers (`Net`, `Files`, `Clock`, `Env`, `Stdio`, `Ffi`, `Panic`) with zero `async`/`await` coloring.
- **VOPR-grade built-in deterministic simulation (`rain sim`):** Compile any module with `-DRAIN_SIM_MODE` for a single-token cooperative lockstep scheduler over `scope`/`spawn` + `when`/`retry`/`or` (100% bit-for-bit reproducible schedules + instant deterministic deadlock detection `rc=99`), in-memory simulated TCP (`tcp_*`) with latency, drops, backlog RST, and symmetric/asymmetric partitions (`sim_net_partition`/`sim_net_heal`), durable-vs-pending WAL VFS (`file_sync`, `sim_crash_recover`, `--faults ...,crash` torn writes), 64-bit SplitMix64 virtual clock, exact seed + fault-mask replay, and 1-minimal delta-debugging trace shrinking.
- **Zero ambient authority & audited C-ABI FFI:** Every OS capability and native C call requires an explicit effect or lexical `handle` (`R501`). C-ABI `extern fn ... with Ffi` forbids linear/region-borrowed types from crossing the boundary (`R502`) and requires a SHA-256-pinned `rain.ffi.json` manifest with an explicit symbol allowlist verified before static archiving and linking.
- **Sub-second builds, agent-first UX & 0 bytes of repo bloat:** Clean C17 emission (`clang -O0` dev / `-O3 -flto=thin` release) behind a single global content-addressed LRU cache (`~/.cache/rain` or `$RAIN_CACHE_DIR`) with per-module interface-hash cutoff. Supports `//` line comments by default and ships `--forbid-comments` (enforced across this repo), canonical `rain format`, semantic capability-escalation `rain diff`, and a zero-dependency stdio JSON-RPC 2.0 `rain mcp` server.

---

## A Taste of Rain v0.3

```rain
module RaftFrame

wire(be) struct RaftRpc {
    magic: u16,
    kind: u8,
    src_id: u8,
    term: u16,
    commit_idx: u16,
    cmd: u32
}

fn decode_untrusted(raw: read Bytes) -> Result(RaftRpc, Int) {
    return isolate {
        let hsz = wire_size(RaftRpc)
        if bytes_len(read raw) < hsz {
            panic(51)
        }
        let seg = raw[0 .. hsz]
        let v = wire_view(RaftRpc, seg)
        if v.magic != 21062 {
            panic(52)
        }
        yield RaftRpc {
            magic: v.magic,
            kind: v.kind,
            src_id: v.src_id,
            term: v.term,
            commit_idx: v.commit_idx,
            cmd: v.cmd
        }
    }
}
```

---

## Quickstart & CLI Reference

Run the entire end-to-end verification suite (Bison IELR(1), Lean 4 22/22 + 71 SHA-256 definition locks + tamper + 250-program differential oracle incl. `isolate`, TLA+ TLC real wait-ticket protocol, ASan/UBSan + TSan + `RAIN_CHECK_LEAKS=1`, 23 native examples, `rain sim` 1,000-seed 3-node Raft-lite VOPR hammer + 400 workload seeds + bug shrink/replay, FFI tamper checks, `rain format`/`diff`/`mcp`, Stage-1 bootstrap parity, TigerStyle lint, zero-comment & zero-bloat audits):

```bash
python3 tests/run_all.py
```

### CLI Commands (`tools/rain.py`)

| Command | Purpose |
| --- | --- |
| `python3 tools/rain.py check [--json] [--sanitize] [--forbid-comments] FILE` | Type-, generic-, borrow-, NLL-, Wuffs-bounds/width-, linear-, `isolate`-, ABBA/concurrency-, and effect-check a module |
| `python3 tools/rain.py build [--release] [--sanitize] [--ffi MANIFEST] FILE [-o OUT]` | Compile multi-module project + verified FFI archives in global LRU cache |
| `python3 tools/rain.py run [--release] [--sanitize] [--ffi MANIFEST] FILE` | Build and execute native binary (`-O0` dev or `-O3 -flto=thin` release) |
| `python3 tools/rain.py test [--json] [--sanitize] FILE` | Run inline `test "..." { ... }` blocks with structured JSON reporting |
| `python3 tools/rain.py sim [--seeds N] [--seed HEX] [--mask HEX] [--rate PCT] [--mode auto\|test\|bin] [--faults LIST] [--shrink] [--sanitize] [--json] FILE` | Run VOPR single-token deterministic simulation with TCP partitions, WAL torn-write crashes, `oom`, 4,096-event mask replay, and trace shrinking |
| `python3 tools/rain.py format [--check] [--write] [--forbid-comments] FILE` | Canonical idempotent formatter (`//` allowed by default; `--forbid-comments` rejects comments) |
| `python3 tools/rain.py diff [--json] OLD.rain NEW.rain` | Semantic breaking-API, effect-escalation, and FFI surface audit |
| `python3 tools/rain.py mcp` | Start zero-dependency stdio JSON-RPC 2.0 MCP server (`rain_check`, `rain_test`, `rain_sim`, `rain_diff`, `rain_format`) |

### Try the Examples & Workloads

```bash
python3 tools/rain.py run examples/workloads/raft_lite.rain
python3 tools/rain.py sim --seeds 1000 --faults net,files,clock,oom,sched,crash --rate 15 --sanitize examples/workloads/raft_lite.rain
python3 tools/rain.py run examples/v03a_generics_wire.rain
python3 tools/rain.py run examples/v03b_vopr_sim.rain
python3 tools/rain.py run examples/v03c_isolate.rain
python3 tools/rain.py run examples/workloads/kv_store.rain
python3 tools/rain.py run examples/workloads/http_server.rain
python3 tools/rain.py run examples/workloads/event_broker.rain
python3 tools/rain.py build stage1/rainc1.rain -o /tmp/rainc1 && /tmp/rainc1 emit stage1/rainc1.rain /tmp/stage2.c
```

All build caches, `.raini` interfaces, `.o` objects, static `.a` FFI archives, and executables live exclusively in `~/.cache/rain` (or `$RAIN_CACHE_DIR`) under a strict LRU byte cap — **0 bytes** are ever written into the repository.

---

## Verification Gate Summary (Current `feat/rain-v0.3`)

| Gate | Tool / Suite | Verified Result |
| --- | --- | --- |
| Unambiguous Grammar | GNU Bison 3.8+ IELR(1) (`grammar/check_grammar.py`) | `0` shift/reduce, `0` reduce/reduce conflicts; all fixtures, `25` examples & `stage1/rainc1.rain` pass |
| Mechanized Soundness | Lean `v4.36.0` + `formal/kernel_check.py --test-tamper` | `22/22` locked theorems + `71/71` SHA-256-locked definitions (incl. `isolate` Panic discharge, ordered LIFO trace, `R201` zero-live-leak completeness & 7-width Option 3 round-trip), `0 sorry`, constructive/`propext` axioms, 4 tamper checks verified |
| Lean Differential Oracle | `RainCore.checkEffectBool` & `RainCore.Eval` vs. `rainc` | `250/250` static (`175` accept, `75` reject, incl. `isolate`) + `28` dynamic (`8` trap) runs match kernel-proved Lean 4 oracle |
| Runtime Concurrency Model | TLA+ TLC (`formal/tla/RainCownRuntime.tla`) | `480` states generated, `247` distinct, `0` deadlocks, `0` lost wakeups, `LockHierarchyDisjoint`, `BalanceConservation`, `EventuallyAllDone` |
| Native Execution | Apple Clang C17 (`dev+ASan/UBSan` & `-O3 -flto=thin`) | `23/23` runnable programs (incl. 3-node `raft_lite`, `v03a_generics_wire`, `v03b_vopr_sim`, `v03c_isolate`, `event_broker`, `kv_store`, `http_server`) + `22/22` inline tests across `20` modules pass with `RAIN_CHECK_LEAKS=1` |
| VOPR Deterministic Sim | `rain sim` (`tools/rain_sim.py` + `-DRAIN_SIM_MODE`) | `1,000/1,000` 3-node `raft_lite` seeds (`44,512` faults / `298,008` events across `net,files,clock,oom,sched,crash`) + `100/100` cluster + `250/250` `event_broker` + `50/50` `v03b_vopr`, bit-for-bit single-token schedules (`16` schedules), instant deadlock (`rc=99`), asymmetric TCP partition/heal, WAL torn-write recovery + mask replay, 1-minimal shrink + 4,096-event replay |
| Stage-1 Self-Hosting | `stage1/rainc1.rain` (`tests/run_all.py`) | Compiles clean Rain (`defer`, field mutation, `()`, chars, `xs[i]`, `//` comments + `--forbid-comments`) to bit-for-bit **Stage-2 == Stage-3** fixed point under ASan/UBSan |
| Concurrency Sanitizers | ThreadSanitizer + ASan/UBSan | 8-thread BoC, 4-thread `scope`/`spawn`, KV store, HTTP/1.1 TCP server, event broker, FrozenArena, retry/or, `v03b_vopr_sim`, `v03c_isolate`, and 3-node `raft_lite`: `0` races, `0` deadlocks |
| Safety & Security Matrix | `tests/run_all.py` | `243+` positive/negative JSON diagnostics & adversarial regressions (`R001`–`R608`, `C1`–`C11`, `R1`–`R10`), `_Static_assert(sizeof(Rain_Pixel)==4)`, `isolate` LIFO `3->2->1` + 500-trap ASan stress, FFI SHA-256 tamper/allowlist/manifest gates, interface-hash cutoff |
| Agent Tooling & Blind Trials | `rain format`, `rain diff`, `rain sim`, `rain mcp` + Blind Trials | `26` `.rain` files (`25` examples + `stage1/rainc1.rain`) idempotent & comment-free, semantic escalation diff (`wire(le/be)`, generic `pub enum`/`pub fn`), 5 live JSON-RPC MCP tools, blind v0.2 & v0.3 agent trials — [`06-v02-pressure-test.md`](docs/research/06-v02-pressure-test.md), [`07-v03-pressure-test.md`](docs/research/07-v03-pressure-test.md) |
| Engineering Hygiene | Rain TigerStyle (`docs/STYLE.md`) | `499` C functions all `<= 70` lines, all `src/`/`grammar/`/`tools/`/`formal/` lines `<= 100` cols, `450` paired/static assertions, `0` comments in repo, `0` bytes repo bloat |

---

## Roadmap Progress

- [x] **Phase 0** — Empirical Spike Lab ([`spikes/README.md`](spikes/README.md))
- [x] **Phase 1** — Unambiguous Bison LR(1) Grammar, Hardened Lean 4 Core & Stage-0 C17 Vertical Slice
- [x] **Phase 2** — Rain TigerStyle, Inferred Regions, `Slice(r)`, Generation-Safe `Arena(T)`/`Handle(T, r)`, Multi-Module Interface-Hash Cache & Inline Tests
- [x] **Phase 3** — Native `Cown(T)`/`when` & Structured `scope`/`spawn` Runtime, Lexical `Net` Handlers, Synced TLA+ TLC & Lean Linearizability
- [x] **Phase 4** — Zero-Ambient OS Capabilities + Mocks, Audited SHA-256-Pinned C-ABI FFI, `rain format`, `rain diff`, and `rain mcp`
- [x] **Phase 5** — Linear Systems Primitives (`List(T)`, `ByteBuf`, `TcpListener`/`TcpStream`), Real-World Workloads & Stage-1 Self-Hosted Compiler with Fixed-Point Parity
- [x] **Phase 6 (Rain v0.2)** — Option A `//` Comments + `--forbid-comments`, Static ABBA Deadlock Closure (`R606`), Wuffs $O(n)$ 128-Bit Interval/Bounds Prover (`R503`/`R504`), Stage-1 Ergonomics (`enum`/`match`, field/index mutation, `defer`, `()`, chars, bitwise, `const`, `'static` slices), Infallible Monotonic `Arena(T)` + $O(1)$ `freeze` + `Pool(T)` + Field Disjointness + NLL, Scoped Linear `with cown` + `when (read/inout)` + Guard-Before-Mutate `retry`/`or`/`yield` + Real TLA+/Lean Proofs, Built-In `rain sim` Deterministic Simulator, v0.2 Stage-1 Fixed-Point Parity & Lean 4 Differential Oracle Fuzzing
- [x] **Phase 7 (Rain v0.3)** — Monomorphized Generics (`[T, U, r]`), Auto-Growing `List(T)`/`ByteBuf`, Wuffs Zero-Bounds-Check Subslices `xs[a .. b]`, Option 3 Storage-Only Compact Widths (`u8..i64`, `R505`), Packed Endian-Explicit `wire(le/be)` Structs + Zero-Copy `WireView(T, r)`, VOPR Single-Token Lockstep Simulator + Simulated TCP Partitions & Torn-Write WAL VFS (`file_sync`, `sim_crash_recover`), Zero-GC `isolate { ... }` Fault Containment (`R608`, LIFO Cleanup Stack, `22/22` Lean 4 Locked Theorems + `71/71` SHA-256 Definition Locks & `250/250` Differential Oracle), and 3-Node Raft-Lite Consensus Cluster Verified Across `1,000/1,000` VOPR Seeds (`net,files,clock,oom,sched,crash`)

---

## Repository Map

- **[`docs/CHARTER.md`](docs/CHARTER.md)** — Governing constitution and locked architectural decisions.
- **[`docs/ROADMAP.md`](docs/ROADMAP.md)** — Ordered Phases 0–7 with concrete deliverables and exit gates.
- **[`docs/REFERENCE.md`](docs/REFERENCE.md)** — Rain v0.3 syntax, type taxonomy, generics, Option 3 storage widths & `wire(le/be)` structs, Wuffs prover, `isolate`, region/linearity/concurrency/capability/FFI/VOPR sim rules, and `--json` diagnostic contract.
- **[`docs/STYLE.md`](docs/STYLE.md)** — Rain TigerStyle engineering, assertion, arena, and function-cap rules.
- **[`docs/research/`](docs/research/)** — Cited 2024–2026 research archive including the v0.2 architecture review (`05-v02-architecture-review.md`), v0.2 pressure-test (`06-v02-pressure-test.md`), and v0.3 pressure-test & blind-agent report (`07-v03-pressure-test.md`).
- **[`spikes/README.md`](spikes/README.md)** — Complete public Phase 0 empirical spike lab (all 4 spikes verified and reproducible).
- **[`grammar/`](grammar/)** — GNU Bison 3.8+ IELR(1) conflict-free grammar (`%expect 0`) and acceptance/rejection fixtures.
- **[`formal/`](formal/)** — Hardened Lean 4 core (`22` locked theorems + `71` SHA-256-locked definitions) + `KernelCheck` anti-cheating audit + synced TLA+ TLC runtime spec ([`formal/tla/`](formal/tla/)).
- **[`src/`](src/)** + **[`tools/`](tools/)** — Zero-dependency C17 Stage-0 `rainc` compiler (`src/mono.c`, `src/emit_sim.c`, etc.) + global LRU cache, FFI verifier, `rain sim`, `rain format`, `rain diff`, and `rain mcp`.
- **[`stage1/`](stage1/)** — Self-hosted Stage-1 Rain compiler (`stage1/rainc1.rain`) written in pure Rain with verified Stage-2 == Stage-3 fixed-point parity.
- **[`examples/`](examples/)** — 25 Rain programs & workloads (`workloads/raft_lite.rain`, `v03a_generics_wire.rain`, `v03b_vopr_sim.rain`, `v03c_isolate.rain`, `wuffs_bounds.rain`, `ergonomics_v02.rain`, `region_memory_v02.rain`, `boc_retry_or.rain`, `sim_kv_cluster.rain`, `workloads/kv_store.rain`, `workloads/http_server.rain`, `workloads/event_broker.rain`, `ffi_demo/`, `multi_module/`, etc.).
- **[`tests/run_all.py`](tests/run_all.py)** — End-to-end verification suite enforcing every functional, formal, simulation, security, and hygiene gate.
- **[`AGENTS.md`](AGENTS.md)** — Working guidelines and verification bar for AI agents collaborating on Rain.
