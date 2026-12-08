# Rain

**An agent-first, formally verified native systems programming language — designed, spiked, and built in the open from day one.**

The v0.7 work adds scoped fibers, direct callback specialization, a lexical Signal capability, and an audited OpenSSL 3 kit. Browse the formatted docs at [robertguss.github.io/rain](https://robertguss.github.io/rain/), or see the [architecture plan](docs/research/14-v07-architecture-plan.md) and [pressure tests](docs/research/15-v07-pressure-test.md) for verification and release gates.

> **Status: Rain v0.7 (Phases 0–11 Complete) — Dynamic Scoped M:N Fibers (`kqueue`/`epoll` + ASan/TSan), Direct-Call Closure Specialization (`Sort.sort_by`/`is_sorted_by`/`binary_search_by`), Lexical `Signal` (`OsSignal`/`MockSignal`), Audited OpenSSL 3 TLS 1.3 Kit (`examples/tls_kit/`), `std/{url,base64,log,math,path,cli,http,utf8,crypto,json,sort,fmt}` (12 pure-Rain modules), Cross-File `rain inspect`/`lsp`/`lock`, Parallel VOPR (`5,000/5,000` Edge Proxy + `5,000/5,000` HTTP Gateway + `5,000/5,000` Telemetry Node + `5,000/5,000` RESP/KV + `1,000/1,000` Raft-Lite Seeds), Stage-2 == Stage-3 Parity, Dual TLA+ TLC Models & `34/34` Lean 4 Locked Soundness Proofs.**
> Every architectural pillar in [`docs/CHARTER.md`](docs/CHARTER.md), [`docs/REFERENCE.md`](docs/REFERENCE.md), and [`docs/ROADMAP.md`](docs/ROADMAP.md) is implemented in a zero-dependency C17 Stage-0 compiler (`src/`) **with Stage-1 self-hosting (`stage1/rainc1.rain`)**, backed by a conflict-free Bison IELR(1) grammar (`%expect 0`), 34 locked constructive Lean `v4.36.0` soundness theorems + 161 SHA-256-locked definitions + 14 tamper checks + 250-program differential oracle fuzzing, exhaustive TLA+ TLC models of both the 64-bit version wait-ticket cown protocol and the split-drain M:N fiber scheduler, a parallel VOPR single-token deterministic simulator (`rain sim --jobs N`) covering TCP/UDP/DNS/UnixSocket/`Dir`/`Entropy`/`Process`/`Signal`/`MockTls` and streaming/atomic-rename + torn-write WAL VFS, zero-GC `isolate { ... }` fault containment, zero-ambient OS capabilities (`kqueue`/`epoll` uncolored M:N fiber reactor), `rain.toml` + `rain.lock` + 12 pure-Rain `std/` modules, C17 `#line` DWARF source mapping, SHA-256-pinned & binary-audited C-ABI FFI (`pkg_config` + OpenSSL 3 TLS 1.3 kit), dual-OS GitHub Actions CI, and IDE/agent tooling (`rain inspect`, `rain lsp`, `rain lock`, `rain format`, `rain diff`, `rain sim`, `rain mcp`).

---

## Why Rain

- **Second-class non-escaping closures, Effekt contextual capabilities, static traits, `derive(Eq, Hash, Ord)`, 32B SSO `Bytes`, boundary-canon `Float64` & linear Robin Hood `Map`/`Set`:** Stack-allocated non-escaping closures (`|a, b| { ... }`, `fn(read T, read T) -> Int`; permitted as immutable local bindings or call arguments, with escapes rejected by `R105`) with zero heap allocation and Effekt contextual effect polymorphism (enabling `Sort.sort_by` and `Http.serve` without `Fn`/`FnMut`/`FnOnce` lifetime choreography), parametric `struct Name[T]`, `enum Name[T]`, and `fn name[T: Eq + Hash]` with zero-vtable static traits (`Eq`, `Hash`, `Ord` + user `trait`/`impl` + compiler-intrinsic `derive(Eq, Hash, Ord)` with decidable single-impl coherence & orphan rule `R315`), 32-byte SSO auto-reclaimed `Owned` `Bytes` (`<= 23B` inline zero-alloc, `> 23B` auto-growing heap with LIFO drop), deterministic boundary-canonicalized IEEE-754 `Float64` (`-ffp-contract=off`, matching C17 `-O3` hot-loop speed with canonical quiet NaN at every observation boundary and `totalOrder` `Eq`/`Hash`/`Ord`), linear zero-GC `Map(K, V)` and `Set(K)` (portable C17 Robin Hood open addressing, zero-tombstone backward-shift deletion, 87.5% load factor, OS CSPRNG / VOPR-seed keyed hashing), auto-growing linear `List(T)` and `ByteBuf`, **Option 3 storage-only compact widths** (`u8..i64`, `f32`, `f64` strictly on struct fields while expressions stay cast-free `Int`/`Float64`, with Wuffs write range proofs `R505`), and alignment-1 endian-explicit `wire(le)`/`wire(be)` structs + `WireView(T, r)`.
- **Region-first memory safety, structural `for` loops & linear-safe `break`/`continue`:** Flat call-site parameter modes (`read`, `inout`, `take`), local field-path disjointness (`inout p.a, inout p.b`), non-lexical last-use borrow release, structural `for i in a .. b` and `for [i,] x in [read] xs` (seeding Wuffs bounds facts automatically and excluding unordered `Map`/`Set` for VOPR determinism) with linear-safe LIFO `break`/`continue`, infallible monotonic `Arena(T)` indexing (`a[h].val +%= 1`), $O(1)$ `freeze(take a)` -> `FrozenArena(T)` for lock-free parallel reads across `scope`/`spawn`, removable generational `Pool(T)` with ABA-safe slot reuse, and strict linear resources (`linear struct`, `with ... close`, flat LIFO `defer`, exhaustive destructuring & `match`).
- **Zero C UB, Wuffs + PLDI 2025 LUF bounds proving & zero-GC `isolate` fault containment:** Plain `+`, `-`, `*`, and unary `-` are statically proved overflow-free via a forward 128-bit interval, relational flow-fact, and **PLDI 2025 Labeled Union-Find (`x = y + c`)** prover (`R503` without `with Panic`); explicit wrapping ops (`+%`, `-%`, `*%`); direct container indexing `xs[i]` and subslicing `xs[a .. b]` (including affine offset chains `let end = off + wire_size(Hdr); sl[off .. end]`) emit zero runtime bounds checks (`R504`); lexical `isolate { ... yield val } -> Result(T, Int)` discharges `with Panic`, statically blocks outer mutation, outer `Cown`s, and `scope` (`R608`), proves zero unmanaged linear leaks across trapping ops (`R201`), and unwinds local `with`/`defer`/`with cown`/SSO resources in strict LIFO order with zero GC and zero leaks under ASan/UBSan.
- **Composable, deadlock-free, uncolored concurrency + streaming `File` & TCP/UDP `kqueue`/`epoll` I/O:** Stack-framed scoped `with cown name = init { ... } [close closer(take name)]` (non-escaping `R101`, owning linear `Map`/`Set`/`List`/`Arena`/`Pool`/`ByteBuf` cleanly), mode-annotated `when (read a, inout b)` + multi-arm `or when (...)` + Guard-Before-Mutate `retry` (`R607`) + value-producing `yield` backed by a zero-spin 64-bit monotonic `version` wait-ticket protocol, static call-graph ABBA deadlock closure (`R606`), structured `scope { spawn [...] { ... } }` fork-join parallelism (`R604`), unlimited `ByteBuf` streaming TCP (`tcp_recv_buf`, `tcp_set_timeout`) and UDP (`udp_bind`, `udp_send_to`, `udp_recv_from_buf`, `udp_set_timeout`, `UdpPacket`) backed by a real non-blocking `kqueue` (macOS) / `epoll` (Linux) reactor behind `handle Net with IoUring` with zero `async`/`await` coloring, and both atomic whole-file (`file_rename`/`file_remove`/`file_sync`) and streaming linear `File` (`file_open`/`file_read_chunk`/`file_write_chunk`/`file_seek`/`file_size`/`file_sync_fd`/`file_close`) durability primitives.
- **Parallel VOPR deterministic simulation (`rain sim --jobs N`):** Compile any module with `-DRAIN_SIM_MODE` for a single-token cooperative lockstep scheduler over `scope`/`spawn` + `when`/`retry`/`or` (100% bit-for-bit reproducible schedules + instant deterministic deadlock detection `rc=99`), in-memory simulated TCP & UDP (`tcp_*`, `udp_*`) with virtual-clock timeouts (`err(12)`), latency, drops, backlog RST, and symmetric/asymmetric partitions (`sim_net_partition`/`sim_net_heal`), durable-vs-pending streaming + atomic-rename WAL VFS (`file_sync`, `file_sync_fd`, `file_rename`, `sim_crash_recover`, `--faults ...,crash` torn writes), 64-bit SplitMix64 virtual clock, exact seed + fault-mask replay, 1-minimal delta-debugging trace shrinking, and `--jobs N` deterministic parallel execution.
- **Zero ambient authority, CWE-22-safe OS capabilities & audited C-ABI FFI:** Every OS capability (`Net` incl. IPv4/IPv6 TCP/UDP, DNS & `UnixSocket`; `Files` incl. linear `Dir` capabilities using `openat(..., O_NOFOLLOW)` with CWE-22 traversal rejection `err(3)`; `Entropy` CSPRNG; `Process` via `posix_spawnp` with zero `/bin/sh`; `Signal` via refcounted self-pipe `OsSignal`/`MockSignal`; `Clock`; `Env`; `Stdio`) and native C call requires an explicit effect or lexical `handle` (`R501`). C-ABI `extern fn ... with Ffi` forbids linear/region-borrowed types from crossing the boundary (`R502`) and requires a SHA-256-pinned `rain.ffi.json` manifest with explicit symbol, header (`-MMD`), and binary static-constructor (`.init_array`/`__mod_init_func`) audits before static archiving and linking.
- **Sub-second builds, `#line` DWARF debugging, `rain lsp`, `rain.lock` & 0 bytes of repo bloat:** Clean C17 emission (`clang -O0 -g` with `#line` `.rain` source mapping in dev/sanitize; `-O3 -flto=thin` in release) behind a single global content-addressed LRU cache (`~/.cache/rain` or `$RAIN_CACHE_DIR`) with per-module interface-hash cutoff. Supports `//` line comments by default and ships `--forbid-comments` (enforced across this repo), zero-codegen `rain inspect`, stdio JSON-RPC 2.0 `rain lsp`, SHA-256-verified `rain.lock` (`{ path }` & pinned `{ git, rev }` deps), canonical `rain format`, semantic capability-escalation `rain diff`, and a zero-dependency stdio JSON-RPC 2.0 `rain mcp` server.

---

## A Taste of Rain

```rain
module TelemetrySegment
import std.Sort

derive(Eq, Hash, Ord)
pub struct MetricKey { host: Bytes, metric: Bytes }

wire(be) struct LogRecHdr { magic: u16, flags: u16, host_len: u16, metric_len: u16, reading: f64 }

fn flush_sorted_log(path: read Bytes, aggs: read Map(MetricKey, Float64)) -> Result(Int, Int) with Files {
    with var keys = try map_keys(read aggs) {
        Sort.sort_list(inout keys)
        with var f = try file_open(read path, 1) {
            var written = 0
            for k in read keys {
                match map_get(read aggs, read k) {
                    ok(val) => {
                        let hl = bytes_len(read k.host)
                        let ml = bytes_len(read k.metric)
                        if hl > 65535 or ml > 65535 {
                            return err(1)
                        }
                        let hdr = LogRecHdr {
                            magic: 19534, flags: 1, host_len: hl, metric_len: ml, reading: val
                        }
                        with var rec = try buf_new(64) {
                            try wire_append(inout rec, hdr)
                            try buf_append_bytes(inout rec, read k.host)
                            try buf_append_bytes(inout rec, read k.metric)
                            _ = try file_write_chunk(read f, read rec)
                            written = written +% 1
                        } close buf_free(take rec)
                    }
                    err(_) => {
                    }
                }
            }
            try file_sync_fd(read f)
            return ok(written)
        } close file_close(take f)
    } close list_free(take keys)
}
```

---

## Quickstart & CLI Reference

Run the entire end-to-end verification suite (Bison IELR(1), Lean 4 34/34 + 161 SHA-256 definition locks + 14 tamper checks + 250-program differential oracle, dual TLA+ TLC models + negative ablation, ASan/UBSan + TSan + `RAIN_CHECK_LEAKS=1`, native examples, `rain sim --jobs 8` 5,000-seed Edge Proxy + 5,000-seed HTTP Gateway + 5,000-seed Telemetry Node + 5,000-seed RESP/KV + 1,000-seed Raft-lite + feature seeds + bug shrink/replay, 12 `std/` modules + `rain.toml`/`rain.lock`, DWARF `.rain` line tables, FFI binary/constructor/header tamper checks, TLS 1.3 handshake/dribble/downgrade checks, `rain inspect`/`lsp`/`format`/`diff`/`mcp`, Stage-1 bootstrap parity, TigerStyle lint, zero-comment & zero-bloat audits):

```bash
python3 tests/run_all.py
```

### CLI Commands (`tools/rain.py`)

| Command | Purpose |
| --- | --- |
| `python3 tools/rain.py check [--json] [--sanitize] [--forbid-comments] FILE` | Type-, closure-, generic-, trait-, borrow-, NLL-, Wuffs/LUF-bounds/width-, linear-, `isolate`-, ABBA/concurrency-, and effect-check a module |
| `python3 tools/rain.py inspect [--json] FILE` | Zero-codegen semantic inspection emitting diagnostics, symbols, signatures, effects, and references |
| `python3 tools/rain.py lsp` | Start the stdio language server with cross-file hover and definition, dot completion, workspace and document symbols, unsaved-buffer diagnostics, and formatting |
| `python3 tools/rain.py lock [MANIFEST_OR_DIR]` | Resolve `{ path }` and `{ git, rev }` dependencies into deterministic SHA-256-verified `rain.lock` |
| `python3 tools/rain.py build [--release] [--sanitize] [--ffi MANIFEST] FILE [-o OUT]` | Compile multi-module (`rain.toml` + `rain.lock` + `std/`) project + verified FFI archives in global LRU cache |
| `python3 tools/rain.py run [--release] [--sanitize] [--ffi MANIFEST] FILE` | Build and execute native binary (`-O0` dev or `-O3 -flto=thin` release) |
| `python3 tools/rain.py test [--json] [--sanitize] FILE` | Run inline `test "..." { ... }` blocks with structured JSON reporting (`line`, `expected`, `actual`) |
| `python3 tools/rain.py sim [--jobs N] [--seeds N] [--seed HEX] [--mask HEX] [--rate PCT] [--mode auto\|test\|bin] [--faults LIST] [--shrink] [--sanitize] [--json] FILE` | Run parallel VOPR single-token deterministic simulation with TCP/UDP/DNS/UnixSocket/`Dir`/`Entropy`/`Process`/`Signal`/`MockTls`, partitions/timeouts, atomic rename + WAL torn-write crashes, `oom`, 4,096-event mask replay, and trace shrinking |
| `python3 tools/rain.py format [--check] [--write] [--forbid-comments] FILE` | Canonical idempotent formatter (`//` allowed by default; `--forbid-comments` rejects comments) |
| `python3 tools/rain.py diff [--json] OLD.rain NEW.rain` | Semantic breaking-API, trait/impl, effect-escalation, and FFI surface audit |
| `python3 tools/rain.py mcp` | Start zero-dependency stdio JSON-RPC 2.0 MCP server (`rain_check`, `rain_test`, `rain_sim`, `rain_diff`, `rain_format`) |

### Try the Examples & Workloads

```bash
python3 tools/rain.py run examples/workloads/http_gateway.rain
python3 tools/rain.py sim --jobs 8 --seeds 5000 --faults net,files,clock,oom,sched,crash --rate 15 --sanitize examples/workloads/http_gateway.rain
python3 tools/rain.py run examples/workloads/telemetry_node.rain
python3 tools/rain.py run examples/workloads/resp_db.rain
python3 tools/rain.py run examples/v06a_closures.rain
python3 tools/rain.py run examples/v06b_os_caps.rain
python3 tools/rain.py run examples/v06c_std_http_math.rain
python3 tools/rain.py test std/math.rain && python3 tools/rain.py test std/path.rain && python3 tools/rain.py test std/cli.rain && python3 tools/rain.py test std/http.rain
python3 tools/rain.py inspect --json examples/v06a_closures.rain
python3 tools/rain.py build stage1/rainc1.rain -o /tmp/rainc1 && /tmp/rainc1 emit stage1/rainc1.rain /tmp/stage2.c
```

All build caches, `.raini` interfaces, `.o` objects, static `.a` FFI archives, pinned git dependencies (`pkgs/`), and executables live exclusively in `~/.cache/rain` (or `$RAIN_CACHE_DIR`) under a strict LRU byte cap — **0 bytes** are ever written into the repository.

The v0.7 [edge proxy](examples/workloads/edge_proxy.rain) listens on `127.0.0.1:8443` with TLS 1.3 and forwards GET and POST to an HTTP upstream. Set `RAIN_EDGE_UPSTREAM_PORT`, `RAIN_EDGE_TOKEN` (16–128 bytes), `RAIN_TLS_CERT`, and `RAIN_TLS_KEY`. The upstream host defaults to `127.0.0.1`. Set `RAIN_EDGE_UPSTREAM`, `RAIN_EDGE_BIND`, or `RAIN_EDGE_PORT` to override the addresses. Requests send the standard Base64 encoding of the configured token as `Authorization: Bearer …`. The proxy stops accepting connections on `SIGTERM` or `SIGINT` and drains the connections it already accepted.

```bash
python3 -B tools/rain.py run --release examples/workloads/edge_proxy.rain
python3 -B tests/pr7_edge.py --mode vopr
```

---

## Rain v0.7 verification baseline

| Gate | Tool / Suite | Verified Result |
| --- | --- | --- |
| Unambiguous Grammar | GNU Bison 3.8+ IELR(1) (`grammar/check_grammar.py`) | `0` shift/reduce, `0` reduce/reduce conflicts; all `9` accept & `8` reject fixtures, `43` examples, `12` `std/` modules & `stage1/rainc1.rain` pass |
| Mechanized Soundness | Lean `v4.36.0` + `formal/kernel_check.py --test-tamper` | `34/34` locked theorems + `161/161` SHA-256-locked definitions (covering regions, views/handles, linearity, BoC lock order & version wakeups, `isolate` LIFO unwind, LUF path compression, Robin Hood backshift, atomic rename, 32B SSO move/drop, `break` LIFO cleanup, `Float64` `totalOrder` & boundary canon, non-escaping closures, `Dir` confinement, scoped fiber join, direct callback specialization, and refcounted self-pipe `Signal` drain), `0 sorry`, constructive/`propext` only, `14` tamper checks verified |
| Lean Differential Oracle | `RainCore.checkEffectBool` & `RainCore.Eval` vs. `rainc` | `250/250` static (`175` accept, `75` reject, incl. `isolate`) + `28` dynamic (`8` trap) runs match kernel-proved Lean 4 oracle |
| Runtime Concurrency Models | TLA+ TLC (`formal/tla/check_tla.py`) | Dual models verified: `RainCownRuntime.tla` (`247` distinct states, `0` deadlocks, `0` lost wakeups) and `RainFiberScheduler.tla` (`13,899` distinct states covering split-drain/recheck & multi-round scope join + automated negative ablation catching dropped post-drain recheck) |
| Native Execution & DWARF | Clang C17 (`dev+ASan/UBSan` & `-O3 -flto=thin`) | `35/35` core runnable examples (`tests/run_all.py`) + v0.7 fiber, closure specialization, TLS 1.3, `Signal`, and `edge_proxy` suites (`tests/pr7_*.py`) + all `12` `std/` modules (`53` inline `test` blocks across `examples/` and `std/`) pass with `RAIN_CHECK_LEAKS=1`; `#line` DWARF `.rain` mapping verified |
| Parallel VOPR Sim | `rain sim --jobs 8` (`tools/rain_sim.py` + `-DRAIN_SIM_MODE`) | `5,000/5,000` `edge_proxy` + `5,000/5,000` `http_gateway` (+ `32/32` fault-free parity) + `5,000/5,000` `telemetry_node` + `5,000/5,000` `resp_db` + `1,000/1,000` `raft_lite` seeds + fiber/TLS/signal/feature suites ([v0.7 report](docs/research/15-v07-pressure-test.md)) |
| Stage-1 Self-Hosting | `stage1/rainc1.rain` (`tests/run_all.py`) | Compiles the v0.2 sequential core subset (`defer`, field mutation, `()`, chars, `xs[i]`, `//` comments + `--forbid-comments`) to bit-for-bit **Stage-2 == Stage-3** fixed point under ASan/UBSan |
| Concurrency Sanitizers | ThreadSanitizer + ASan/UBSan | 8-thread BoC, 4-thread `scope`/`spawn`, guarded M:N fibers (`v07a_mn_fibers`), KV store, HTTP/1.1 TCP server, event broker, `FrozenArena`, retry/or, `v03b`/`c`, 3-node `raft_lite`, `resp_db`, `telemetry_node`, and `http_gateway`: `0` races, `0` deadlocks |
| Safety & Security Matrix | `tests/run_all.py` + `tests/pr{4,5,7}_*.py` | Positive/negative JSON diagnostics & adversarial regressions (`R001`–`R608`, closure escape/aliasing/ABBA/isolate, CWE-22 `Dir` symlink `O_NOFOLLOW`, `rain.lock` SHA-256 tamper, RFC 9112 smuggling, FFI SHA-256/allowlist/header/`.init_array`/`__mod_init_func` audits, TLS 1.3 cert/hostname/downgrade checks, interface-hash cutoff) |
| IDE, Agent Tooling & Benchmarks | `rain inspect`, `rain lsp`, `rain lock`, `rain format`, `rain diff`, `rain sim`, `rain mcp` | `56` `.rain` files (`43` examples + `12` `std/` + `stage1/rainc1.rain`) idempotent & comment-free, cross-file `rain inspect` & stdio `rain lsp`, `rain.lock`, `rain mcp`, comparator sort (`6 ms` median for 200K elements), and 1,050-connection loopback fiber benchmark (`2,947 conn/s`, `6.67 MiB` RSS, `5` OS threads) — [`15-v07-pressure-test.md`](docs/research/15-v07-pressure-test.md) |
| Engineering Hygiene & CI | Rain TigerStyle (`docs/STYLE.md`) + `.github/workflows/ci.yml` | C functions capped at 70 lines; column (`<= 100`), assertion, formatting, zero-comment, and zero-repo-bloat checks run on Ubuntu and macOS. |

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
- [x] **Phase 9 (Rain v0.5)** — 32B SSO Auto-Reclaimed `Owned` `Bytes` (`<= 23B` inline / `> 23B` auto-growing heap, `~32×` smaller struct & `>12×` smaller `Map(Bytes, Bytes)` RSS), Structural `for` Loops (`for i in a .. b`, `for [i,] x in [read] xs`) + Linear-Safe LIFO `break`/`continue`, Deterministic IEEE-754 `Float64` + `f32`/`f64` Storage/Wire Widths (`-ffp-contract=off`, canonical NaN, `totalOrder`), Compiler-Intrinsic `derive(Eq, Hash, Ord)`, Streaming Linear `File` & `UdpSocket`/`UdpPacket` (`kqueue`/`epoll` + VOPR), Pure-Rain `std/{utf8,crypto,json,sort}` (Zero-Alloc Non-Recursive Introsort beating C17 `qsort`), C17 `#line` DWARF Source Mapping, Dual-OS GitHub Actions CI, `28/28` Lean 4 Locked Theorems + `110/110` SHA-256 Definition Locks, and Authenticated Telemetry Ingestion Node Verified Across `5,000/5,000` Parallel VOPR Seeds + TSan + ASan/UBSan + Benchmarks + Blind v0.5 Agent Trial
- [x] **Phase 10 (Rain v0.6)** — Second-Class Non-Escaping Closures & Effekt Contextual Capabilities (`Sort.sort_by`), Remote IPv4/IPv6 TCP/UDP + DNS, `UnixListener`/`UnixStream`, CWE-22-Safe Linear `Dir` Capability (`openat` + `O_NOFOLLOW`), `Entropy` & `Process` (`posix_spawnp`), `Clock`/`Stdio` Extensions, Boundary-Canonicalized `Float64` Fast-Path (`~0.95×` C17 `-O3`), Pure-Rain `std/{math,path,cli,http}` (Zero-Copy RFC 9112 Anti-Smuggling Keep-Alive HTTP/1.1 Server/Client), Zero-Codegen `rain inspect`, Stdio JSON-RPC 2.0 `rain lsp`, SHA-256-Verified `rain.lock`, `31/31` Lean 4 Locked Theorems + `128/128` SHA-256 Definition Locks, and Production HTTP/1.1 API Gateway Capstone Verified Across `5,000/5,000` Parallel VOPR Seeds (plus `32/32` fault-free parity seeds; [verification report](docs/research/13-v06-pressure-test.md)) + TSan + ASan/UBSan + Benchmarks + Blind v0.6 Agent Trial
- [x] **Phase 11 (Rain v0.7)** — Dynamic Scoped M:N Guarded-Stack Fibers (`kqueue`/`epoll` + ASan/TSan + `take` linear capture transfer), Direct-Call Callback Specialization (`Sort.sort_by`/`is_sorted_by`/`binary_search_by`, `6 ms` median for 200K elements), Lexical `Signal` (`OsSignal`/`MockSignal`), Audited OpenSSL 3 TLS 1.3 Kit (`examples/tls_kit/` with binary constructor & `-MMD` header audits), Pure-Rain `std/{url,base64,log}`, Cross-File `rain inspect`/`lsp`, Dual TLA+ TLC Models (`247` + `13,899` distinct states + negative ablation), `34/34` Lean 4 Locked Theorems + `161/161` SHA-256 Definition Locks + `14` Tamper Checks, and TLS 1.3 Edge Proxy Capstone Verified Across `5,000/5,000` Parallel VOPR Seeds ([v0.7 report](docs/research/15-v07-pressure-test.md))

---

## Repository Map

- **[`docs/CHARTER.md`](docs/CHARTER.md)** — Governing constitution and locked architectural decisions.
- **[`docs/ROADMAP.md`](docs/ROADMAP.md)** — Ordered Phases 0–11 with concrete deliverables and exit gates.
- **[`docs/REFERENCE.md`](docs/REFERENCE.md)** — Rain v0.7 syntax, dynamic scoped fibers, closures & Effekt capabilities, `Signal`, `Dir`/`UnixSocket`/DNS/`Entropy`/`Process`, 32B SSO `Bytes`, structural `for`/`break`/`continue`, boundary-canon `Float64` + `f32`/`f64`, static traits & `derive(Eq, Hash, Ord)`, `Map`/`Set`, generics, `wire(le/be)`, Wuffs + LUF prover, `isolate`, audited FFI & TLS 1.3 kit, `12` `std/` modules, `rain inspect`/`lsp`/`lock`, and `--json` diagnostic contract.
- **[`docs/STYLE.md`](docs/STYLE.md)** — Rain TigerStyle engineering, assertion, arena, and function-cap rules.
- **[`docs/research/`](docs/research/)** — Cited 2024–2026 research archive including v0.7 architecture plan (`14-v07-architecture-plan.md`) and v0.7 pressure-test & benchmark report (`15-v07-pressure-test.md`).
- **[`spikes/README.md`](spikes/README.md)** — Complete public Phase 0 empirical spike lab (all 4 spikes verified and reproducible).
- **[`grammar/`](grammar/)** — GNU Bison 3.8+ IELR(1) conflict-free grammar (`%expect 0`) and acceptance/rejection fixtures.
- **[`formal/`](formal/)** — Hardened Lean 4 core (`34` locked theorems + `161` SHA-256-locked definitions) + `KernelCheck` anti-cheating audit (`14` tamper tests) + dual synced TLA+ TLC runtime specs ([`formal/tla/`](formal/tla/)).
- **[`src/`](src/)** + **[`tools/`](tools/)** — Zero-dependency C17 Stage-0 `rainc` compiler (`28` files) + global LRU cache, `rain.toml`/`rain.lock` resolver, FFI verifier, parallel `rain sim`, `rain inspect`, `rain lsp`, `rain format`, `rain diff`, `rain mcp`, and static docs site generator (`tools/rain_docs.py`).
- **[`std/`](std/)** — 12 pure-Rain standard library modules (`std/base64.rain`, `std/cli.rain`, `std/crypto.rain`, `std/fmt.rain`, `std/http.rain`, `std/json.rain`, `std/log.rain`, `std/math.rain`, `std/path.rain`, `std/sort.rain`, `std/url.rain`, `std/utf8.rain`).
- **[`stage1/`](stage1/)** — Self-hosted Stage-1 Rain compiler (`stage1/rainc1.rain`) written in pure Rain (v0.2 sequential core subset) with verified Stage-2 == Stage-3 fixed-point parity.
- **[`examples/`](examples/)** — 43 Rain programs & workloads (`workloads/edge_proxy.rain`, `workloads/http_gateway.rain`, `workloads/telemetry_node.rain`, `workloads/resp_db.rain`, `workloads/raft_lite.rain`, `v07a`–`v07c`, `tls_kit/`, `v06a`–`v06c`, `v05a`–`v05c`, `v04a`–`v04c`, `v03a`–`v03c`, `workloads/kv_store.rain`, `workloads/http_server.rain`, `workloads/event_broker.rain`, `ffi_demo/`, `multi_module/`, etc.).
- **[`.github/workflows/ci.yml`](.github/workflows/ci.yml)** + **[`pages.yml`](.github/workflows/pages.yml)** — Dual-OS (`ubuntu-latest` + `macos-latest`) continuous verification and automated GitHub Pages publishing.
- **[`tests/run_all.py`](tests/run_all.py)** — End-to-end verification suite enforcing every functional, formal, simulation, security, and hygiene gate.
- **[`AGENTS.md`](AGENTS.md)** — Working guidelines and verification bar for AI agents collaborating on Rain.
