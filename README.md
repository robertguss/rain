# Rain

**An agent-first, formally verified native systems programming language — designed, spiked, and built in the open from day one.**

> **Status: Rain v0.4 (Phases 0–8 Complete) — Zero-Vtable Static Traits (`Eq`/`Hash`/`Ord`), PLDI 2025 Labeled Union-Find Wuffs, Linear Robin Hood `Map`/`Set`, Unlimited `ByteBuf` I/O + Real `kqueue`/`epoll` Reactor, `rain.toml` + `std/`, Parallel VOPR (`5,000/5,000` Persistent RESP/KV Seeds + `1,000/1,000` Raft-Lite Seeds), Self-Hosted Stage-2 == Stage-3 Parity & `25/25` Lean 4 Locked Soundness Proofs.**
> Every architectural pillar in [`docs/CHARTER.md`](docs/CHARTER.md), [`docs/REFERENCE.md`](docs/REFERENCE.md), and [`docs/ROADMAP.md`](docs/ROADMAP.md) is implemented in a zero-dependency C17 Stage-0 compiler (`src/`) **with Stage-1 self-hosting (`stage1/rainc1.rain`)**, backed by a conflict-free Bison IELR(1) grammar (`%expect 0`), 25 locked constructive Lean `v4.36.0` soundness theorems + 86 SHA-256-locked definitions + 250-program differential oracle fuzzing, an exhaustive TLA+ TLC model of the real 64-bit version wait-ticket concurrency protocol, a parallel VOPR single-token deterministic simulator (`rain sim --jobs N`) with simulated TCP partitions/timeouts and atomic-rename + torn-write WAL VFS, zero-GC `isolate { ... }` fault containment, zero-ambient OS capabilities (`kqueue`/`epoll` uncolored reactor), `rain.toml` + `std/{sort,fmt}`, SHA-256-pinned C-ABI FFI, and agent-first tooling (`rain format`, `rain diff`, `rain sim`, `rain mcp`).

---

## Why Rain

- **Zero-vtable static traits, linear Robin Hood `Map`/`Set` & monomorphized generics:** Parametric `struct Name[T]`, `enum Name[T]`, and `fn name[T: Eq + Hash]` with zero-vtable static traits (`Eq`, `Hash`, `Ord` + user `trait`/`impl` with decidable single-impl coherence & orphan rule `R315`), linear zero-GC `Map(K, V)` and `Set(K)` (portable C17 Robin Hood open addressing, zero-tombstone backward-shift deletion, 87.5% load factor, OS CSPRNG / VOPR-seed keyed hashing), auto-growing linear `List(T)` and `ByteBuf`, **Option 3 storage-only compact widths** (`u8..i64` strictly on struct fields while expressions stay cast-free `Int`, with Wuffs write range proofs `R505`), and alignment-1 endian-explicit `wire(le)`/`wire(be)` structs + `WireView(T, r)` (>1B packets/s with zero runtime bounds checks).
- **Region-first memory safety without `'a` lifetime soup:** Flat call-site parameter modes (`read`, `inout`, `take`), local field-path disjointness (`inout p.a, inout p.b`), non-lexical last-use borrow release, infallible monotonic `Arena(T)` indexing (`a[h].val +%= 1` with zero `Result`/generation checks), $O(1)$ `freeze(take a)` -> `FrozenArena(T)` for lock-free parallel reads across `scope`/`spawn`, removable generational `Pool(T)` with ABA-safe slot reuse, and strict linear resources (`linear struct`, `with ... close`, flat LIFO `defer`, exhaustive destructuring & `match`).
- **Zero C UB, Wuffs + PLDI 2025 LUF bounds proving & zero-GC `isolate` fault containment:** Plain `+`, `-`, `*`, and unary `-` are statically proved overflow-free via a forward 128-bit interval, relational flow-fact, and **PLDI 2025 Labeled Union-Find (`x = y + c`)** prover (`R503` without `with Panic`); explicit wrapping ops (`+%`, `-%`, `*%`); direct container indexing `xs[i]` and subslicing `xs[a .. b]` (including affine offset chains `let end = off + wire_size(Hdr); sl[off .. end]`) emit zero runtime bounds checks (`R504`); lexical `isolate { ... yield val } -> Result(T, Int)` discharges `with Panic`, statically blocks outer mutation, outer `Cown`s, and `scope` (`R608`), proves zero unmanaged linear leaks across trapping ops (`R201`), and unwinds local `with`/`defer`/`with cown` resources in strict LIFO order with zero GC and zero leaks under ASan/UBSan.
- **Composable, deadlock-free, uncolored concurrency + real `kqueue`/`epoll` I/O:** Stack-framed scoped `with cown name = init { ... } [close closer(take name)]` (non-escaping `R101`, owning linear `Map`/`Set`/`List`/`Arena`/`Pool`/`ByteBuf` cleanly), mode-annotated `when (read a, inout b)` + multi-arm `or when (...)` + Guard-Before-Mutate `retry` (`R607`) + value-producing `yield` backed by a zero-spin 64-bit monotonic `version` wait-ticket protocol, static call-graph ABBA deadlock closure (`R606`), structured `scope { spawn [...] { ... } }` fork-join parallelism (`R604`), unlimited `ByteBuf` streaming TCP (`tcp_recv_buf`, `tcp_set_timeout`) backed by a real non-blocking `kqueue` (macOS) / `epoll` (Linux) reactor behind `handle Net with IoUring` with zero `async`/`await` coloring, and atomic `file_rename`/`file_remove`/`file_append_buf`/`file_exists`/`file_sync` durability primitives.
- **Parallel VOPR deterministic simulation (`rain sim --jobs N`):** Compile any module with `-DRAIN_SIM_MODE` for a single-token cooperative lockstep scheduler over `scope`/`spawn` + `when`/`retry`/`or` (100% bit-for-bit reproducible schedules + instant deterministic deadlock detection `rc=99`), 64 KB in-memory simulated TCP (`tcp_*`) with virtual-clock timeouts (`err(12)`), latency, drops, backlog RST, and symmetric/asymmetric partitions (`sim_net_partition`/`sim_net_heal`), durable-vs-pending WAL VFS (`file_sync`, `file_rename`, `sim_crash_recover`, `--faults ...,crash` torn writes), 64-bit SplitMix64 virtual clock, exact seed + fault-mask replay, 1-minimal delta-debugging trace shrinking, and `--jobs N` deterministic parallel execution.
- **Zero ambient authority & audited C-ABI FFI:** Every OS capability and native C call requires an explicit effect or lexical `handle` (`R501`). C-ABI `extern fn ... with Ffi` forbids linear/region-borrowed types from crossing the boundary (`R502`) and requires a SHA-256-pinned `rain.ffi.json` manifest with an explicit symbol allowlist verified before static archiving and linking.
- **Sub-second builds, agent-first UX & 0 bytes of repo bloat:** Clean C17 emission (`clang -O0` dev / `-O3 -flto=thin` release) behind a single global content-addressed LRU cache (`~/.cache/rain` or `$RAIN_CACHE_DIR`) with per-module interface-hash cutoff. Supports `//` line comments by default and ships `--forbid-comments` (enforced across this repo), canonical `rain format`, semantic capability-escalation `rain diff`, and a zero-dependency stdio JSON-RPC 2.0 `rain mcp` server.

---

## A Taste of Rain v0.4

```rain
module CompactWal
import std.Sort

wire(be) struct WalHdr { magic: u32, op: u8, flags: u8, klen: u16, vlen: u16, crc: u32 }

fn compact_snapshot(wal: read Bytes, tmp: read Bytes, kv: read Map(Bytes, Bytes)) -> Result(Int, Int) with Files {
    with var keys = try map_keys(read kv) {
        Sort.sort_list(inout keys)
        with var snap = try buf_new(256) {
            var i = 0
            let n = list_len(read keys)
            while i < n {
                let k = keys[i]
                let v = unwrap_or(map_get(read kv, read k), "")
                let hdr = WalHdr {
                    magic: 1380275024, op: 1, flags: 1,
                    klen: bytes_len(read k), vlen: bytes_len(read v),
                    crc: Hash.hash(read v) & 2147483647
                }
                try wire_append(inout snap, hdr)
                try buf_append_bytes(inout snap, read k)
                try buf_append_bytes(inout snap, read v)
                i = i + 1
            }
            _ = try file_write_buf(read tmp, read snap)
            try file_sync(read tmp)
            try file_rename(read tmp, read wal)
            return ok(n)
        } close buf_free(take snap)
    } close list_free(take keys)
}
```

---

## Quickstart & CLI Reference

Run the entire end-to-end verification suite (Bison IELR(1), Lean 4 25/25 + 86 SHA-256 definition locks + tamper + 250-program differential oracle, TLA+ TLC real wait-ticket protocol, ASan/UBSan + TSan + `RAIN_CHECK_LEAKS=1`, 27 native examples, `rain sim --jobs 8` 5,000-seed persistent RESP/KV VOPR hammer + 1,000-seed 3-node Raft-lite + 450 workload seeds + bug shrink/replay, `std/{sort,fmt}` + `rain.toml`, FFI tamper checks, `rain format`/`diff`/`mcp`, Stage-1 bootstrap parity, TigerStyle lint, zero-comment & zero-bloat audits):

```bash
python3 tests/run_all.py
```

### CLI Commands (`tools/rain.py`)

| Command | Purpose |
| --- | --- |
| `python3 tools/rain.py check [--json] [--sanitize] [--forbid-comments] FILE` | Type-, generic-, trait-, borrow-, NLL-, Wuffs/LUF-bounds/width-, linear-, `isolate`-, ABBA/concurrency-, and effect-check a module |
| `python3 tools/rain.py build [--release] [--sanitize] [--ffi MANIFEST] FILE [-o OUT]` | Compile multi-module (`rain.toml` + `std/`) project + verified FFI archives in global LRU cache |
| `python3 tools/rain.py run [--release] [--sanitize] [--ffi MANIFEST] FILE` | Build and execute native binary (`-O0` dev or `-O3 -flto=thin` release) |
| `python3 tools/rain.py test [--json] [--sanitize] FILE` | Run inline `test "..." { ... }` blocks with structured JSON reporting (`line`, `expected`, `actual`) |
| `python3 tools/rain.py sim [--jobs N] [--seeds N] [--seed HEX] [--mask HEX] [--rate PCT] [--mode auto\|test\|bin] [--faults LIST] [--shrink] [--sanitize] [--json] FILE` | Run parallel VOPR single-token deterministic simulation with TCP partitions/timeouts, atomic rename + WAL torn-write crashes, `oom`, 4,096-event mask replay, and trace shrinking |
| `python3 tools/rain.py format [--check] [--write] [--forbid-comments] FILE` | Canonical idempotent formatter (`//` allowed by default; `--forbid-comments` rejects comments) |
| `python3 tools/rain.py diff [--json] OLD.rain NEW.rain` | Semantic breaking-API, trait/impl, effect-escalation, and FFI surface audit |
| `python3 tools/rain.py mcp` | Start zero-dependency stdio JSON-RPC 2.0 MCP server (`rain_check`, `rain_test`, `rain_sim`, `rain_diff`, `rain_format`) |

### Try the Examples & Workloads

```bash
python3 tools/rain.py run examples/workloads/resp_db.rain
python3 tools/rain.py sim --jobs 8 --seeds 5000 --faults net,files,clock,oom,sched,crash --rate 15 --sanitize examples/workloads/resp_db.rain
python3 tools/rain.py run examples/workloads/raft_lite.rain
python3 tools/rain.py sim --jobs 8 --seeds 1000 --faults net,files,clock,oom,sched,crash --rate 15 --sanitize examples/workloads/raft_lite.rain
python3 tools/rain.py run examples/v04a_traits_luf.rain
python3 tools/rain.py run examples/v04b_map_set.rain
python3 tools/rain.py run examples/v04c_io_std.rain
python3 tools/rain.py test std/sort.rain && python3 tools/rain.py test std/fmt.rain
python3 tools/rain.py build stage1/rainc1.rain -o /tmp/rainc1 && /tmp/rainc1 emit stage1/rainc1.rain /tmp/stage2.c
```

All build caches, `.raini` interfaces, `.o` objects, static `.a` FFI archives, and executables live exclusively in `~/.cache/rain` (or `$RAIN_CACHE_DIR`) under a strict LRU byte cap — **0 bytes** are ever written into the repository.

---

## Verification Gate Summary (Current `feat/rain-v0.4`)

| Gate | Tool / Suite | Verified Result |
| --- | --- | --- |
| Unambiguous Grammar | GNU Bison 3.8+ IELR(1) (`grammar/check_grammar.py`) | `0` shift/reduce, `0` reduce/reduce conflicts; all fixtures, `29` examples, `std/{sort,fmt}` & `stage1/rainc1.rain` pass |
| Mechanized Soundness | Lean `v4.36.0` + `formal/kernel_check.py --test-tamper` | `25/25` locked theorems + `86/86` SHA-256-locked definitions (incl. PLDI 2025 LUF affine path compression, Robin Hood backward-shift lookup preservation, atomic rename durable snapshot, `isolate` LIFO unwind & 7-width Option 3 round-trip), `0 sorry`, constructive/`propext` only, 4 tamper checks verified |
| Lean Differential Oracle | `RainCore.checkEffectBool` & `RainCore.Eval` vs. `rainc` | `250/250` static (`175` accept, `75` reject, incl. `isolate`) + `28` dynamic (`8` trap) runs match kernel-proved Lean 4 oracle |
| Runtime Concurrency Model | TLA+ TLC (`formal/tla/RainCownRuntime.tla`) | `480` states generated, `247` distinct, `0` deadlocks, `0` lost wakeups, `LockHierarchyDisjoint`, `BalanceConservation`, `EventuallyAllDone` |
| Native Execution | Apple Clang C17 (`dev+ASan/UBSan` & `-O3 -flto=thin`) | `27/27` runnable programs (incl. persistent `resp_db`, 3-node `raft_lite`, `v04a_traits_luf`, `v04b_map_set`, `v04c_io_std`, `v03a`–`v03c`, `event_broker`, `kv_store`, `http_server`) + `25/25` inline tests across `23` modules + `std/{sort,fmt}` pass with `RAIN_CHECK_LEAKS=1` |
| Parallel VOPR Sim | `rain sim --jobs 8` (`tools/rain_sim.py` + `-DRAIN_SIM_MODE`) | `5,000/5,000` persistent `resp_db` seeds (`115,884` events, `17,475` faults, `0` leaks, `0` deadlocks) + `1,000/1,000` 3-node `raft_lite` seeds (`44,512` faults / `298,008` events) + `50/50` OOM `Map`/`Set` + `100` cluster + `250` `event_broker` + `50` `v03b_vopr`, `--jobs 4 == --jobs 1` exact parity, virtual-clock TCP timeout (`err(12)`) & atomic rename crash recovery |
| Stage-1 Self-Hosting | `stage1/rainc1.rain` (`tests/run_all.py`) | Compiles clean Rain (`defer`, field mutation, `()`, chars, `xs[i]`, `//` comments + `--forbid-comments`) to bit-for-bit **Stage-2 == Stage-3** fixed point under ASan/UBSan |
| Concurrency Sanitizers | ThreadSanitizer + ASan/UBSan | 8-thread BoC, 4-thread `scope`/`spawn`, KV store, HTTP/1.1 TCP server, event broker, FrozenArena, retry/or, `v03b`/`c`, 3-node `raft_lite`, and `resp_db`: `0` races, `0` deadlocks |
| Safety & Security Matrix | `tests/run_all.py` | `270+` positive/negative JSON diagnostics & adversarial regressions (`R001`–`R608`, trait coherence/orphan `R315`, LUF/subslice `R504`, Map/Set/OOM/50k churn, FFI SHA-256 tamper/allowlist/manifest gates, interface-hash cutoff) |
| Agent Tooling & Blind Trials | `rain format`, `rain diff`, `rain sim`, `rain mcp` + Blind Trials | `32` `.rain` files (`29` examples + `std/{sort,fmt}` + `stage1/rainc1.rain`) idempotent & comment-free, 5 live JSON-RPC MCP tools, blind v0.2/v0.3/v0.4 agent trials + Rain vs C17/Rust benchmarks — [`09-v04-pressure-test.md`](docs/research/09-v04-pressure-test.md) |
| Engineering Hygiene | Rain TigerStyle (`docs/STYLE.md`) | `583` C functions all `<= 70` lines, all `src/`/`grammar/`/`tools/`/`formal/` lines `<= 100` cols, `512` paired/static assertions, `0` comments in repo, `0` bytes repo bloat |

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
- [x] **Phase 8 (Rain v0.4)** — Zero-Vtable Static Traits (`Eq`/`Hash`/`Ord` + user `trait`/`impl`, decidable coherence & orphan rule `R315`), PLDI 2025 Labeled Union-Find Wuffs (`x = y + c`), Linear Zero-GC Robin Hood `Map(K, V)` & `Set(K)` (zero-tombstone backward-shift deletion, CSPRNG/VOPR-seeded keyed hashing), Unlimited `ByteBuf` TCP I/O (`tcp_recv_buf`, `tcp_set_timeout`), Atomic File Durability (`file_rename`/`file_remove`/`file_append_buf`/`file_exists`), Real `kqueue`/`epoll` Reactor behind `handle Net with IoUring`, `rain.toml` + `std/{sort,fmt}`, Parallel `rain sim --jobs N`, `25/25` Lean 4 Locked Theorems + `86/86` SHA-256 Definition Locks, and Persistent RESP/KV Server Verified Across `5,000/5,000` Parallel VOPR Seeds + TSan + ASan/UBSan + Benchmarks + Blind v0.4 Agent Trial

---

## Repository Map

- **[`docs/CHARTER.md`](docs/CHARTER.md)** — Governing constitution and locked architectural decisions.
- **[`docs/ROADMAP.md`](docs/ROADMAP.md)** — Ordered Phases 0–8 with concrete deliverables and exit gates.
- **[`docs/REFERENCE.md`](docs/REFERENCE.md)** — Rain v0.4 syntax, type taxonomy, static traits, `Map`/`Set`, generics, Option 3 storage widths & `wire(le/be)` structs, Wuffs + LUF prover, `isolate`, region/linearity/concurrency/capability/FFI/VOPR sim/`std/` rules, and `--json` diagnostic contract.
- **[`docs/STYLE.md`](docs/STYLE.md)** — Rain TigerStyle engineering, assertion, arena, and function-cap rules.
- **[`docs/research/`](docs/research/)** — Cited 2024–2026 research archive including v0.4 architecture plan (`08-v04-architecture-plan.md`) and v0.4 pressure-test, benchmarks & blind-agent report (`09-v04-pressure-test.md`).
- **[`spikes/README.md`](spikes/README.md)** — Complete public Phase 0 empirical spike lab (all 4 spikes verified and reproducible).
- **[`grammar/`](grammar/)** — GNU Bison 3.8+ IELR(1) conflict-free grammar (`%expect 0`) and acceptance/rejection fixtures.
- **[`formal/`](formal/)** — Hardened Lean 4 core (`25` locked theorems + `86` SHA-256-locked definitions) + `KernelCheck` anti-cheating audit + synced TLA+ TLC runtime spec ([`formal/tla/`](formal/tla/)).
- **[`src/`](src/)** + **[`tools/`](tools/)** — Zero-dependency C17 Stage-0 `rainc` compiler (`src/trait.c`, `src/emit_map.c`, `src/mono.c`, `src/emit_sim.c`, etc.) + global LRU cache, `rain.toml` resolver, FFI verifier, parallel `rain sim`, `rain format`, `rain diff`, and `rain mcp`.
- **[`std/`](std/)** — Standard library modules (`std/sort.rain`, `std/fmt.rain`).
- **[`stage1/`](stage1/)** — Self-hosted Stage-1 Rain compiler (`stage1/rainc1.rain`) written in pure Rain with verified Stage-2 == Stage-3 fixed-point parity.
- **[`examples/`](examples/)** — 29 Rain programs & workloads (`workloads/resp_db.rain`, `workloads/raft_lite.rain`, `v04a_traits_luf.rain`, `v04b_map_set.rain`, `v04c_io_std.rain`, `v03a`–`v03c`, `workloads/kv_store.rain`, `workloads/http_server.rain`, `workloads/event_broker.rain`, `ffi_demo/`, `multi_module/`, etc.).
- **[`tests/run_all.py`](tests/run_all.py)** — End-to-end verification suite enforcing every functional, formal, simulation, security, and hygiene gate.
- **[`AGENTS.md`](AGENTS.md)** — Working guidelines and verification bar for AI agents collaborating on Rain.
