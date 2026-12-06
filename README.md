# Rain

**An agent-first, formally verified native systems programming language — designed, spiked, and built in the open from day one.**

> **Status: Rain v0.2 (Phases 0–6 Complete) — Self-Hosted with Bit-for-Bit Stage-2 == Stage-3 Parity, Wuffs $O(n)$ Bounds/Overflow Prover, Built-In Deterministic Simulation (`rain sim`), and Lean 4 Differential Oracle Verification.**
> Every architectural pillar in [`docs/CHARTER.md`](docs/CHARTER.md) and [`docs/research/05-v02-architecture-review.md`](docs/research/05-v02-architecture-review.md) is implemented in a zero-dependency C17 Stage-0 compiler (`src/`) **and self-hosted in clean v0.2 Rain (`stage1/rainc1.rain`)**, backed by a conflict-free Bison IELR(1) grammar (`%expect 0`), 17 locked constructive Lean `v4.36.0` soundness theorems + 200-program differential oracle fuzzing, an exhaustive TLA+ TLC model of the real 64-bit version wait-ticket concurrency protocol, built-in deterministic simulation (`rain sim`), zero-ambient OS capabilities, SHA-256-pinned C-ABI FFI, and agent-first tooling (`rain format`, `rain diff`, `rain sim`, `rain mcp`).

---

## Why Rain

- **Region-first memory safety without `'a` lifetime soup:** Flat call-site parameter modes (`read`, `inout`, `take`), local field-path disjointness (`inout p.a, inout p.b`), non-lexical last-use borrow release, infallible monotonic `Arena(T)` indexing (`a[h].val +%= 1` with zero `Result`/generation checks), $O(1)$ `freeze(take a)` -> `FrozenArena(T)` for lock-free parallel reads across `scope`/`spawn`, removable generational `Pool(T)` with ABA-safe slot reuse, and strict linear resources (`linear struct`, `with ... close`, flat LIFO `defer`, exhaustive destructuring & `match`).
- **Zero C UB & Wuffs-style $O(n)$ interval/bounds proving:** Plain `+`, `-`, `*`, and unary `-` are statically proved overflow-free via a forward 128-bit interval & relational flow-fact prover (`R503` without `with Panic`; trapping helpers under `with Panic`); explicit wrapping ops (`+%`, `-%`, `*%`); direct container indexing `xs[i]` statically proved in-bounds (`R504`) with zero runtime bounds checks; zero-UB bitwise ops (`&`, `|`, `^`, `<<`, `>>`, `~`).
- **Composable, deadlock-free, uncolored concurrency:** Stack-framed scoped `with cown name = init { ... } [close closer(take name)]` (allowing Cowns to own linear `List`/`Arena`/`Pool`/`ByteBuf` with zero heap leaks and non-escape `R101`), mode-annotated `when (read a, inout b)` + multi-arm `or when (...)` + Guard-Before-Mutate `retry` (`R607`) + value-producing `yield` backed by a zero-spin 64-bit monotonic `version` wait-ticket protocol, static call-graph ABBA deadlock closure (`R606`), structured `scope { spawn [...] { ... } }` fork-join parallelism (`R604`), and lexical effect handlers (`Net`, `Files`, `Clock`, `Env`, `Stdio`, `Ffi`, `Panic`) with zero `async`/`await` coloring.
- **Built-in deterministic simulation (`rain sim`):** Compile any module with `-DRAIN_SIM_MODE` for a 64-bit SplitMix64 virtual clock, isolated VFS + `net`/`files`/`clock`/`oom` fault injection, adversarial Fisher-Yates `spawn` launch permutations & `when` lock jitter, exact 64-bit seed + fault-mask replay, and 1-minimal delta-debugging trace shrinking.
- **Zero ambient authority & audited C-ABI FFI:** Every OS capability and native C call requires an explicit effect or lexical `handle` (`R501`). C-ABI `extern fn ... with Ffi` forbids linear/region-borrowed types from crossing the boundary (`R502`) and requires a SHA-256-pinned `rain.ffi.json` manifest with an explicit symbol allowlist verified before static archiving and linking.
- **Sub-second builds, agent-first UX & 0 bytes of repo bloat:** Clean C17 emission (`clang -O0` dev / `-O3 -flto=thin` release) behind a single global content-addressed LRU cache (`~/.cache/rain` or `$RAIN_CACHE_DIR`) with per-module interface-hash cutoff. Supports `//` line comments by default and ships `--forbid-comments` (enforced across this repo), canonical `rain format`, semantic capability-escalation `rain diff`, and a zero-dependency stdio JSON-RPC 2.0 `rain mcp` server.

---

## A Taste of Rain v0.2

```rain
module Demo

fn wait_ready_port(port_box: Cown(PortBox)) -> Int {
    return when (read port_box) {
        if port_box.port == 0 {
            retry
        }
        yield port_box.port
    }
}

fn sum_safe(xs: read List(Int)) -> Int {
    var i = 0
    var acc = 0
    let n = list_len(read xs)
    while i < n {
        acc +%= xs[i]
        i = i + 1
    }
    return acc
}
```

---

## Quickstart & CLI Reference

Run the entire end-to-end verification suite (Bison IELR(1), Lean 4 17/17 + tamper + 200-program differential oracle, TLA+ TLC real wait-ticket protocol, ASan/UBSan + TSan, 19 native examples, `rain sim` 400 seeds + bug shrink/replay, FFI tamper checks, `rain format`/`diff`/`mcp`, v0.2 Stage-1 bootstrap parity, TigerStyle lint, zero-comment & zero-bloat audits):

```bash
python3 tests/run_all.py
```

### CLI Commands (`tools/rain.py`)

| Command | Purpose |
| --- | --- |
| `python3 tools/rain.py check [--json] [--sanitize] [--forbid-comments] FILE` | Type-, borrow-, NLL-, Wuffs-bounds-, linear-, ABBA/concurrency-, and effect-check a module |
| `python3 tools/rain.py build [--release] [--sanitize] [--ffi MANIFEST] FILE [-o OUT]` | Compile multi-module project + verified FFI archives in global LRU cache |
| `python3 tools/rain.py run [--release] [--sanitize] [--ffi MANIFEST] FILE` | Build and execute native binary (`-O0` dev or `-O3 -flto=thin` release) |
| `python3 tools/rain.py test [--json] [--sanitize] FILE` | Run inline `test "..." { ... }` blocks with structured JSON reporting |
| `python3 tools/rain.py sim [--seeds N] [--seed HEX] [--mask HEX] [--faults LIST] [--shrink] [--sanitize] [--json] FILE` | Run built-in deterministic simulation with fault injection, seed replay, and trace shrinking |
| `python3 tools/rain.py format [--check] [--write] [--forbid-comments] FILE` | Canonical idempotent formatter (`//` allowed by default; `--forbid-comments` rejects comments) |
| `python3 tools/rain.py diff [--json] OLD.rain NEW.rain` | Semantic breaking-API, effect-escalation, and FFI surface audit |
| `python3 tools/rain.py mcp` | Start zero-dependency stdio JSON-RPC 2.0 MCP server (`rain_check`, `rain_test`, `rain_sim`, `rain_diff`, `rain_format`) |

### Try the Examples & Workloads

```bash
python3 tools/rain.py run examples/workloads/kv_store.rain
python3 tools/rain.py run examples/workloads/http_server.rain
python3 tools/rain.py run examples/workloads/event_broker.rain
python3 tools/rain.py run examples/wuffs_bounds.rain
python3 tools/rain.py run examples/ergonomics_v02.rain
python3 tools/rain.py run examples/region_memory_v02.rain
python3 tools/rain.py run examples/boc_retry_or.rain
python3 tools/rain.py sim --seeds 250 --faults net,files,clock,oom,sched --sanitize examples/workloads/event_broker.rain
python3 tools/rain.py build stage1/rainc1.rain -o /tmp/rainc1 && /tmp/rainc1 emit stage1/rainc1.rain /tmp/stage2.c
```

All build caches, `.raini` interfaces, `.o` objects, static `.a` FFI archives, and executables live exclusively in `~/.cache/rain` (or `$RAIN_CACHE_DIR`) under a strict LRU byte cap — **0 bytes** are ever written into the repository.

---

## Verification Gate Summary (Current `main`)

| Gate | Tool / Suite | Verified Result |
| --- | --- | --- |
| Unambiguous Grammar | GNU Bison 3.8+ IELR(1) (`grammar/check_grammar.py`) | `0` shift/reduce, `0` reduce/reduce conflicts; all fixtures, 21 examples & `stage1/rainc1.rain` pass |
| Mechanized Soundness | Lean `v4.36.0` + `formal/kernel_check.py --test-tamper` | `17/17` locked theorems, `0 sorry`, constructive/`propext` axioms, tamper rejection verified |
| Lean Differential Oracle | `RainCore.checkEffectBool` & `RainCore.Eval` vs. `rainc` | `200/200` static (`154` accept, `46` reject) + `31` dynamic (`8` trap) runs match kernel-proved Lean 4 oracle |
| Runtime Concurrency Model | TLA+ TLC (`formal/tla/RainCownRuntime.tla`) | `480` states generated, `247` distinct, `0` deadlocks, `0` lost wakeups, `LockHierarchyDisjoint`, `BalanceConservation`, `EventuallyAllDone` |
| Native Execution | Apple Clang C17 (`dev+ASan/UBSan` & `-O3 -flto=thin`) | `19/19` runnable programs (incl. dynamic-List KV store, zero-spin HTTP/1.1 TCP server, 5-thread `event_broker`, `boc_retry_or`, `region_memory_v02`, `sim_kv_cluster`) + `18/18` inline tests pass |
| Built-In Deterministic Sim | `rain sim` (`tools/rain_sim.py` + `-DRAIN_SIM_MODE`) | `100/100` cluster seeds (`211` faults) + `250/250` `event_broker` seeds (`802` faults) + `50/50` workload sched seeds, split fault/sched PRNG + 1024-event mask, bug shrink -> `1` minimal fault + exact replay |
| Stage-1 v0.2 Self-Hosting | `stage1/rainc1.rain` (`tests/run_all.py`) | Compiles clean v0.2 Rain (`defer`, field mutation, `()`, chars, `xs[i]`, `//` comments + `--forbid-comments`) to bit-for-bit **Stage-2 == Stage-3** fixed point under ASan/UBSan (`sha256=df6fefb45f819fc1...`) |
| Concurrency Sanitizers | ThreadSanitizer + ASan/UBSan | 8-thread BoC, 4-thread `scope`/`spawn`, dynamic-List KV store, zero-spin HTTP/1.1 TCP server, 5-thread `event_broker`, parallel `FrozenArena`, multi-arm `when...or`/`retry`, sim cluster: `0` races, `0` deadlocks |
| Safety & Security Matrix | `tests/run_all.py` | `177/177` positive/negative JSON diagnostics (`R001`–`R607`, incl. all 13 red-team + 16 PR #1 adversarial review regressions), FFI SHA-256 tamper/allowlist/manifest gates, interface-hash cutoff |
| Agent Tooling & Blind Trial | `rain format`, `rain diff`, `rain sim`, `rain mcp` + Blind v0.2 Trial | 21 examples + `stage1/rainc1.rain` idempotent (with `//` comment preservation), semantic escalation diff (`pub enum`/`pub const`), 5 live JSON-RPC MCP tools, blind fresh agent converged in `2` check attempts (`3` total) — [`06-v02-pressure-test.md`](docs/research/06-v02-pressure-test.md) |
| Engineering Hygiene | Rain TigerStyle (`docs/STYLE.md`) | `324` C functions all `<= 70` lines, all lines `<= 100` cols, `308` assertions, `0` comments in repo, `0` bytes repo bloat |

---

## Roadmap Progress

- [x] **Phase 0** — Empirical Spike Lab ([`spikes/README.md`](spikes/README.md))
- [x] **Phase 1** — Unambiguous Bison LR(1) Grammar, Hardened Lean 4 Core & Stage-0 C17 Vertical Slice
- [x] **Phase 2** — Rain TigerStyle, Inferred Regions, `Slice(r)`, Generation-Safe `Arena(T)`/`Handle(T, r)`, Multi-Module Interface-Hash Cache & Inline Tests
- [x] **Phase 3** — Native `Cown(T)`/`when` & Structured `scope`/`spawn` Runtime, Lexical `Net` Handlers, Synced TLA+ TLC & Lean Linearizability
- [x] **Phase 4** — Zero-Ambient OS Capabilities + Mocks, Audited SHA-256-Pinned C-ABI FFI, `rain format`, `rain diff`, and `rain mcp`
- [x] **Phase 5** — Linear Systems Primitives (`List(T)`, `ByteBuf`, `TcpListener`/`TcpStream`), Real-World Workloads & Stage-1 Self-Hosted Compiler with Fixed-Point Parity
- [x] **Phase 6 (Rain v0.2)** — Option A `//` Comments + `--forbid-comments`, Static ABBA Deadlock Closure (`R606`), Wuffs $O(n)$ 128-Bit Interval/Bounds Prover (`R503`/`R504`), Stage-1 Ergonomics (`enum`/`match`, field/index mutation, `defer`, `()`, chars, bitwise, `const`, `'static` slices), Infallible Monotonic `Arena(T)` + $O(1)$ `freeze` + `Pool(T)` + Field Disjointness + NLL, Scoped Linear `with cown` + `when (read/inout)` + Guard-Before-Mutate `retry`/`or`/`yield` + Real TLA+/Lean Proofs, Built-In `rain sim` Deterministic Simulator, v0.2 Stage-1 Fixed-Point Parity & Lean 4 Differential Oracle Fuzzing

---

## Repository Map

- **[`docs/CHARTER.md`](docs/CHARTER.md)** — Governing constitution and locked architectural decisions.
- **[`docs/ROADMAP.md`](docs/ROADMAP.md)** — Ordered Phases 0–6 with concrete deliverables and exit gates.
- **[`docs/REFERENCE.md`](docs/REFERENCE.md)** — Rain v0.2 syntax, type taxonomy, Wuffs prover, region/linearity/concurrency/capability/FFI/sim rules, and `--json` diagnostic contract.
- **[`docs/STYLE.md`](docs/STYLE.md)** — Rain TigerStyle engineering, assertion, arena, and function-cap rules.
- **[`docs/research/`](docs/research/)** — Cited 2024–2026 research archive including the v0.2 architecture review (`05-v02-architecture-review.md`) and v0.2 pressure-test & blind-agent report (`06-v02-pressure-test.md`).
- **[`spikes/README.md`](spikes/README.md)** — Complete public Phase 0 empirical spike lab (all 4 spikes verified and reproducible).
- **[`grammar/`](grammar/)** — GNU Bison 3.8+ IELR(1) conflict-free grammar (`%expect 0`) and acceptance/rejection fixtures.
- **[`formal/`](formal/)** — Hardened Lean 4 core (`17` locked theorems) + `KernelCheck` anti-cheating audit + synced TLA+ TLC runtime spec ([`formal/tla/`](formal/tla/)).
- **[`src/`](src/)** + **[`tools/`](tools/)** — Zero-dependency C17 Stage-0 `rainc` compiler + global LRU cache, FFI verifier, `rain sim`, `rain format`, `rain diff`, and `rain mcp`.
- **[`stage1/`](stage1/)** — Self-hosted v0.2 Stage-1 Rain compiler (`stage1/rainc1.rain`) written in pure Rain with verified Stage-2 == Stage-3 fixed-point parity.
- **[`examples/`](examples/)** — 21 runnable Rain programs & workloads (`wuffs_bounds.rain`, `ergonomics_v02.rain`, `region_memory_v02.rain`, `boc_retry_or.rain`, `sim_kv_cluster.rain`, `workloads/kv_store.rain`, `workloads/http_server.rain`, `workloads/event_broker.rain`, `ffi_demo/`, `multi_module/`, etc.).
- **[`tests/run_all.py`](tests/run_all.py)** — End-to-end verification suite enforcing every functional, formal, simulation, security, and hygiene gate.
- **[`AGENTS.md`](AGENTS.md)** — Working guidelines and verification bar for AI agents collaborating on Rain.
