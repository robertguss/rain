# Rain

**A native systems programming language designed to be fast, memory-safe, and easy to reason about — for both humans and AI agents.**

Rain aims to give you C and Rust-level performance without garbage collection, lifetime annotations, or `async`/`await` function coloring. Its compiler is written in zero-dependency C17 and ships with a built-in deterministic fault simulator, explicit OS capabilities, and machine-checked formal proofs.

**[Documentation Site](https://robertguss.github.io/rain/)** · **[Language Reference](docs/REFERENCE.md)** · **[Standard Library](https://robertguss.github.io/rain/stdlib.html)** · **[Charter](docs/CHARTER.md)** · **[Roadmap](docs/ROADMAP.md)** · **[Benchmarks](docs/research/15-v07-pressure-test.md)**

> **Current status: Rain v0.8 Phase 0** (pre-1.0, macOS Apple Silicon & Linux). All core compiler features (`935` C17 functions `<= 70` lines, `696` assertions, `56` formatted `.rain` files), scoped-only `with cown`, automatic FFI `MXCSR`/`FPCR` preservation, `12` standard library modules, `43` examples (`5` end-to-end systems workloads), `34` Lean 4 soundness proofs (`161` locked definitions + `14` tamper checks), and dual TLA+ concurrency models (`247` Cown + `13,899` Fiber states) run and pass in dual-OS CI.

---

## What Rain Looks Like

```rain
module Demo

struct Account {
    balance: Int,
}

fn transfer(from: inout Account, to: inout Account, amount: Int) -> Result(Int, Int) {
    if amount <= 0 or from.balance < amount {
        return err(1)
    }
    from.balance = from.balance -% amount
    to.balance = to.balance +% amount
    return ok(amount)
}

fn main() -> Int {
    let a0 = Account { balance: 100 }
    let b0 = Account { balance: 50 }
    with cown alice = a0 {
        with cown bob = b0 {
            scope {
                spawn [alice, bob] {
                    when (inout alice, inout bob) {
                        _ = transfer(inout alice, inout bob, 25)
                    }
                }
                spawn [alice, bob] {
                    when (inout bob, inout alice) {
                        _ = transfer(inout bob, inout alice, 10)
                    }
                }
            }
            when (read alice, read bob) {
                print_int(alice.balance)
                print_int(bob.balance)
            }
        }
    }
    return 0
}
```

Two concurrent tasks lock `(alice, bob)` and `(bob, alice)` in opposite orders. With raw mutexes that causes a classic deadlock; in Rain, `when` automatically acquires shared containers (`cown`s) in a canonical deadlock-free order, `scope` waits for every spawned task to finish, and `with cown` cleans everything up deterministically before printing `85` and `65`.

---

## Why Rain?

- **Memory safety without lifetime soup:** Call sites use three simple parameter modes — `read` (immutable borrow), `inout` (exclusive mutation), and `take` (move). Strings (`Bytes`) and structs are reclaimed automatically on scope exit with zero garbage collection, while resources like files, sockets, and collections must be explicitly closed or freed on every code path.
- **Deadlock-free concurrency without `async`/`await`:** Share mutable state safely with `when` blocks instead of raw mutexes, and run concurrent I/O inside structured `scope` blocks backed by lightweight M:N fibers over `kqueue` (macOS) and `epoll` (Linux) — no function coloring required.
- **Built-in fault-injection simulator (`rain sim`):** Compile any Rain program into a deterministic simulator that injects network partitions, dropped packets, timeouts, disk crash/torn writes, and out-of-memory failures across thousands of seeds — then automatically shrinks any failing run to a minimal reproducer.
- **Explicit capabilities, no hidden I/O:** Functions declare the capabilities they need (`with Net, Files, Clock, Signal, Ffi, ...`). Unannotated functions are pure and overflow-safe by default, and real OS I/O can be swapped for deterministic mocks in inline `test` blocks.
- **Fast builds and zero repo clutter:** Rain compiles through a ~30K-line zero-dependency C17 compiler into one shared global cache (`~/.cache/rain`) with incremental interface caching — never leaving `target/` folders or build artifacts inside your repository.
- **Formally verified & battle-tested:** Backed by a conflict-free Bison grammar, 34 tamper-locked Lean 4 soundness proofs, two TLA+ concurrency models, and five full-size systems workloads (a TLS 1.3 edge proxy, HTTP/1.1 gateway, telemetry ingestion node, Redis-protocol database, and 3-node Raft-lite cluster) tested across 21,000+ simulated fault seeds.

---

## Try It in 2 Minutes

**Requirements:** `clang` and `python3` on macOS or Linux. *(Optional for running the full formal verification suite: GNU `bison` 3.8+, Lean 4, OpenSSL 3, and Java for TLA+.)*

```bash
# Run a native example (compiles into ~/.cache/rain, 0 bytes written to repo)
python3 tools/rain.py run examples/fibonacci.rain

# Run an end-to-end HTTP/1.1 API gateway workload
python3 tools/rain.py run examples/workloads/http_gateway.rain

# Run inline unit tests on a pure-Rain standard library module
python3 tools/rain.py test std/http.rain

# Hammer a workload with 100 deterministic fault-injected simulation seeds
python3 tools/rain.py sim --jobs 4 --seeds 100 --faults net,files,clock,oom,sched,crash --rate 15 examples/workloads/resp_db.rain
```

To run the compiler, sanitizer, formal proof, and VOPR simulation test suite (`--tier fast` keeps every safety, formal, sanitizer, TSan, FFI/TLS, LSP, Stage-1, and native check intact while scaling only the 5 heavy VOPR soaks to 100-seed smokes; `--tier full` is the default and runs all 5,000-seed VOPR soaks):

```bash
python3 -B tests/run_all.py --tier fast
python3 -B tests/run_all.py
```

---

## CLI at a Glance

| Command | What it does |
| --- | --- |
| `python3 tools/rain.py run [--release] [--sanitize] FILE` | Compile and run a Rain program natively |
| `python3 tools/rain.py build [--release] FILE [-o OUT]` | Build a standalone native binary |
| `python3 tools/rain.py check [--json] FILE` | Type-, borrow-, bounds-, concurrency-, and effect-check a file |
| `python3 tools/rain.py test [--json] FILE` | Execute inline `test "..." { ... }` blocks |
| `python3 tools/rain.py sim [--jobs N] [--seeds N] [--shrink] FILE` | Run deterministic fault-injection simulation and trace shrinking |
| `python3 tools/rain.py format [--check\|--write] FILE` | Format Rain code into canonical style |
| `python3 tools/rain.py inspect [--json] FILE` / `lsp` | Semantic inspection and stdio Language Server (hover, go-to-def, diagnostics) |
| `python3 tools/rain.py lock` / `diff` / `mcp` | Dependency lockfile, semantic API/capability diff, and MCP agent server |

---

## Explore the Project

- **Start reading:** Browse the formatted docs at **[robertguss.github.io/rain](https://robertguss.github.io/rain/)**, or read [`docs/REFERENCE.md`](docs/REFERENCE.md) for the complete v0.8-Phase-0 language specification (including scoped-only `with cown` and automatic FFI `MXCSR`/`FPCR` preservation).
- **Design & engineering rules:** [`docs/CHARTER.md`](docs/CHARTER.md) explains Rain's six locked architectural pillars, [`docs/STYLE.md`](docs/STYLE.md) covers Rain TigerStyle, [`docs/ROADMAP.md`](docs/ROADMAP.md) tracks Phases 0–12 (Phases 0–11 & v0.8 Phase 0 complete), and [`docs/research/16-v08-architecture-plan.md`](docs/research/16-v08-architecture-plan.md) holds the locked v0.8 macro roadmap.
- **Standard library (`std/`):** 12 pure-Rain modules — `http`, `json`, `crypto`, `sort`, `math`, `url`, `base64`, `utf8`, `path`, `cli`, `fmt`, and `log`.
- **Real workloads (`examples/workloads/`):** 43 examples including [`edge_proxy.rain`](examples/workloads/edge_proxy.rain) (TLS 1.3), [`http_gateway.rain`](examples/workloads/http_gateway.rain), [`telemetry_node.rain`](examples/workloads/telemetry_node.rain), [`resp_db.rain`](examples/workloads/resp_db.rain), and [`raft_lite.rain`](examples/workloads/raft_lite.rain).
- **Benchmarks & formal proofs:** [`docs/research/15-v07-pressure-test.md`](docs/research/15-v07-pressure-test.md) has the v0.7 benchmarks (including the 1,050-connection fiber benchmark, comparator sort results, and verified macOS Apple Silicon AArch64 CI execution), [`formal/`](formal/) holds the Lean 4 (`34/34` theorems, `161/161` locked definitions, `14` tamper checks) and dual TLA+ proofs, and [`spikes/`](spikes/README.md) archives the pre-Stage-0 experiments.
- **Compiler & self-hosting:** [`src/`](src/) contains the C17 Stage-0 compiler (`28` files, `935` functions `<= 70` lines, `696` assertions), [`tools/`](tools/) contains the CLI and docs builder, and [`stage1/rainc1.rain`](stage1/rainc1.rain) is the pure-Rain Stage-1 compiler covering the sequential v0.2 bootstrap subset with verified Stage-2 == Stage-3 fixed-point parity (full v0.3–v0.8 catch-up intentionally deferred to v0.9).
- **Comparisons:** See [Rain v0.7 vs. Zed](https://robertguss.github.io/rain/zed.html) for a source-verified comparative analysis.
