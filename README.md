# Rain

**An agent-first, formally verified native systems programming language — designed, spiked, and built in the open from day one.**

> **Status: Phases 0–5 Complete — Self-Hosted with Bit-for-Bit Stage-2 == Stage-3 Bootstrap Parity.**
> Every architectural pillar in [`docs/CHARTER.md`](docs/CHARTER.md) is implemented in a zero-dependency C17 Stage-0 compiler (`src/`) **and self-hosted in pure Rain (`stage1/rainc1.rain`)**, backed by a conflict-free Bison IELR(1) grammar, 14 locked Lean `v4.36.0` soundness theorems, an exhaustive TLA+ TLC concurrency model, zero-ambient OS capabilities, SHA-256-pinned C-ABI FFI, real concurrent KV & HTTP/1.1 TCP workloads, and agent-first tooling (`rain format`, `rain diff`, `rain mcp`).

---

## Why Rain

- **Memory safety without `'a` lifetime soup:** Flat call-site parameter modes (`read`, `inout`, `take`), call-site-inferred lexical regions separating interior pointer views (`Slice(r)`) from generation-safe arena handles (`Handle(T, r)`), and strict linear resources (`linear struct`, `with [var] x = ... close ...`, exhaustive `let Name { ... } = x` destructuring).
- **Safe, uncolored concurrency:** Deadlock-free Behaviour-Oriented Concurrency (`Cown(T)` + `when (a, b)`) with canonical address-ordered locking, structured `scope { spawn [reads, var writes] { ... } }` fork-join parallelism with compile-time sibling race rejection (`R604`), and lexical effect handlers (`Net`, `Files`, `Clock`, `Env`, `Stdio`, `Ffi`, `Panic`) with zero `async`/`await` coloring.
- **Zero ambient authority & audited C-ABI FFI:** Every OS capability and native C call requires an explicit effect or lexical `handle` (`R501`). C-ABI `extern fn ... with Ffi` forbids linear/region-borrowed types from crossing the boundary (`R502`) and requires a SHA-256-pinned `rain.ffi.json` manifest with an explicit symbol allowlist verified before static archiving and linking.
- **Sub-second builds & 0 bytes of repo build bloat:** Clean C17 emission (`clang -O0` dev / `-O3 -flto=thin` release) behind a single global content-addressed LRU cache (`~/.cache/rain` or `$RAIN_CACHE_DIR`) with per-module interface-hash cutoff — no `target/` directory, no `build.rs`, no proc macros.
- **Built for AI agents and human auditors:** Unambiguous Bison IELR(1) grammar (`%expect 0`), structured `--json` diagnostics with exact lines and concrete `fix_hint`s, canonical zero-comment `rain format`, semantic capability-escalation `rain diff`, and a zero-dependency stdio JSON-RPC 2.0 `rain mcp` server.

---

## A Taste of Rain

```rain
module Demo

fn run_audit(path: read Bytes, payload: read Bytes) -> Result(Int, Int) with Files, Net {
    let written = try file_write(read path, read payload)
    let echoed = try tcp_echo_roundtrip(read payload)
    return ok(written + bytes_len(read echoed))
}

test "hermetic offline test with zero OS side effects" {
    let p = "/virtual/audit.log"
    let msg = "audit-ok"
    handle Files with MockFiles {
        handle Net with MockNet {
            expect_eq(try run_audit(read p, read msg), 16)
        }
    }
}
```

---

## Quickstart & CLI Reference

Run the entire end-to-end verification suite (grammar, Lean 4 + tamper checks, TLA+ TLC, ASan/UBSan + TSan, all native examples, FFI tamper checks, `rain format`/`diff`/`mcp`, TigerStyle lint, zero-comment & zero-bloat audits):

```bash
python3 tests/run_all.py
```

### CLI Commands (`tools/rain.py`)

| Command | Purpose |
| --- | --- |
| `python3 tools/rain.py check [--json] [--sanitize] FILE` | Type-, borrow-, region-, linear-, concurrency-, and effect-check a module |
| `python3 tools/rain.py build [--release] [--sanitize] [--ffi MANIFEST] FILE [-o OUT]` | Compile multi-module project + verified FFI archives in global LRU cache |
| `python3 tools/rain.py run [--release] [--sanitize] [--ffi MANIFEST] FILE` | Build and execute native binary (`-O0` dev or `-O3 -flto=thin` release) |
| `python3 tools/rain.py test [--json] [--sanitize] FILE` | Run inline `test "..." { ... }` blocks with structured JSON reporting |
| `python3 tools/rain.py format [--check] [--write] FILE` | Canonical zero-comment formatter (idempotent, rejects comments) |
| `python3 tools/rain.py diff [--json] OLD.rain NEW.rain` | Semantic breaking-API, effect-escalation, and FFI surface audit |
| `python3 tools/rain.py mcp` | Start zero-dependency stdio JSON-RPC 2.0 MCP server (`rain_check`, `rain_test`, `rain_diff`, `rain_format`) |

### Try the Examples & Workloads

```bash
python3 tools/rain.py run examples/workloads/kv_store.rain
python3 tools/rain.py run examples/workloads/http_server.rain
python3 tools/rain.py run examples/os_capabilities.rain
python3 tools/rain.py run examples/ffi_demo/app.rain
python3 tools/rain.py run examples/boc_parallel.rain
python3 tools/rain.py run --release examples/arena_graph.rain
python3 tools/rain.py test --json examples/workloads/kv_store.rain
python3 tools/rain.py build stage1/rainc1.rain -o /tmp/rainc1 && /tmp/rainc1 emit examples/fibonacci.rain /tmp/fib.c
```

All build caches, `.raini` interfaces, `.o` objects, static `.a` FFI archives, and executables live exclusively in `~/.cache/rain` (or `$RAIN_CACHE_DIR`) under a strict LRU byte cap — **0 bytes** are ever written into the repository.

---

## Verification Gate Summary (Current `main`)

| Gate | Tool / Suite | Verified Result |
| --- | --- | --- |
| Unambiguous Grammar | GNU Bison 3.8+ IELR(1) (`grammar/check_grammar.py`) | `0` shift/reduce, `0` reduce/reduce conflicts; all fixtures, 15 examples & `stage1/rainc1.rain` pass |
| Mechanized Soundness | Lean `v4.36.0` + `formal/kernel_check.py --test-tamper` | `14/14` locked theorems, `0 sorry`, constructive/`propext` axioms, tamper rejection verified |
| Runtime Concurrency Model | TLA+ TLC (`formal/tla/RainCownRuntime.tla`) | `64` states generated, `42` distinct, `0` deadlocks, canonical order + conservation + liveness |
| Native Execution | Apple Clang C17 (`dev+ASan/UBSan` & `-O3 -flto=thin`) | `13/13` runnable programs (incl. KV store & HTTP/1.1 TCP server) + `12/12` inline tests pass |
| Stage-1 Self-Hosting | `stage1/rainc1.rain` (`tests/run_all.py`) | Stage-1 & Stage-2 compile examples identically under ASan/UBSan + bit-for-bit **Stage-2 == Stage-3** fixed point |
| Concurrency Sanitizers | ThreadSanitizer + ASan/UBSan | 8-thread BoC, 4-thread `scope`/`spawn`, 4-shard KV store, 5-thread HTTP/1.1 TCP server: `0` races, `0` deadlocks |
| Safety & Security Matrix | `tests/run_all.py` | `72/72` positive/negative JSON diagnostics, FFI SHA-256 tamper/allowlist/manifest gates, interface-hash cache cutoff |
| Agent Tooling | `rain format`, `rain diff`, `rain mcp` | 15 examples + `stage1/rainc1.rain` idempotent, semantic escalation diff verified, 4 live JSON-RPC MCP tools verified |
| Engineering Hygiene | Rain TigerStyle (`docs/STYLE.md`) | `167` C functions all `<= 70` lines, all lines `<= 100` cols, `214` assertions, `0` comments, `0` bytes repo bloat |

---

## Roadmap Progress

- [x] **Phase 0** — Empirical Spike Lab ([`spikes/README.md`](spikes/README.md))
- [x] **Phase 1** — Unambiguous Bison LR(1) Grammar, Hardened Lean 4 Core & Stage-0 C17 Vertical Slice
- [x] **Phase 2** — Rain TigerStyle, Inferred Regions, `Slice(r)`, Generation-Safe `Arena(T)`/`Handle(T, r)`, Multi-Module Interface-Hash Cache & Inline Tests
- [x] **Phase 3** — Native `Cown(T)`/`when` & Structured `scope`/`spawn` Runtime, Lexical `Net` Handlers, Synced TLA+ TLC & Lean Linearizability
- [x] **Phase 4** — Zero-Ambient OS Capabilities + Mocks, Audited SHA-256-Pinned C-ABI FFI, `rain format`, `rain diff`, and `rain mcp`
- [x] **Phase 5** — Linear Systems Primitives (`List(T)`, `ByteBuf`, `TcpListener`/`TcpStream`), Real-World Workloads (Sharded BoC KV Engine & Concurrent HTTP/1.1 TCP Server) & Stage-1 Self-Hosted Compiler with Bit-for-Bit Stage-2 == Stage-3 Bootstrap Parity

---

## Repository Map

- **[`docs/CHARTER.md`](docs/CHARTER.md)** — Governing constitution and the six locked architectural decisions.
- **[`docs/ROADMAP.md`](docs/ROADMAP.md)** — Ordered Phases 0–5 with concrete deliverables and exit gates.
- **[`docs/REFERENCE.md`](docs/REFERENCE.md)** — Rain v0.1 syntax, type taxonomy, region/linearity/concurrency/capability/FFI rules, and `--json` diagnostic contract.
- **[`docs/STYLE.md`](docs/STYLE.md)** — Rain TigerStyle engineering, assertion, arena, and function-cap rules.
- **[`docs/research/`](docs/research/)** — Cited 2024–2026 research archive (memory safety, concurrency/effects, fast compilation/caching, and `formal-papers`/`CSLib`).
- **[`spikes/README.md`](spikes/README.md)** — Complete public Phase 0 empirical spike lab (all 4 spikes verified and reproducible).
- **[`grammar/`](grammar/)** — GNU Bison 3.8+ IELR(1) conflict-free grammar and acceptance/rejection fixtures.
- **[`formal/`](formal/)** — Hardened Lean 4 core (14 locked theorems) + `KernelCheck` anti-cheating audit + synced TLA+ TLC runtime spec ([`formal/tla/`](formal/tla/)).
- **[`src/`](src/)** + **[`tools/`](tools/)** — Zero-dependency C17 Stage-0 `rainc` compiler + global LRU cache, FFI manifest verifier, `rain format`, `rain diff`, and `rain mcp`.
- **[`stage1/`](stage1/)** — Self-hosted Stage-1 Rain compiler (`stage1/rainc1.rain`) written in pure Rain with verified Stage-2 == Stage-3 fixed-point bootstrap parity.
- **[`examples/`](examples/)** — Native runnable Rain programs (`fibonacci.rain`, `linear_ledger.rain`, `panic_free_math.rain`, `http_slice.rain`, `arena_graph.rain`, `boc_bank.rain`, `boc_parallel.rain`, `net_effects.rain`, `os_capabilities.rain`, 3-module `multi_module/`, SHA-256-pinned C-ABI `ffi_demo/`, and `workloads/kv_store.rain` + `workloads/http_server.rain`).
- **[`tests/run_all.py`](tests/run_all.py)** — End-to-end verification suite enforcing every functional, formal, security, and hygiene gate.
- **[`AGENTS.md`](AGENTS.md)** — Working guidelines and verification bar for AI agents collaborating on Rain.
