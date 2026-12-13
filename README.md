# Rain

**A native systems programming language designed to be fast, memory-safe, and easy to reason about — for both humans and AI agents.**

Rain aims to give you C and Rust-level performance without garbage collection, lifetime annotations, or `async`/`await` function coloring. Its compiler is written in zero-dependency C17 and ships with a built-in deterministic fault simulator, explicit OS capabilities, and machine-checked formal proofs.

**[Documentation Site](https://robertguss.github.io/rain/)** · **[Language Reference](docs/REFERENCE.md)** · **[Standard Library](https://robertguss.github.io/rain/stdlib.html)** · **[Charter](docs/CHARTER.md)** · **[Roadmap](docs/ROADMAP.md)** · **[v0.8 Report](docs/research/19-v08-pressure-test.md)**

> **Current status: Rain `v0.8.0` (unbounded pre-1.0 SemVer — `0.9` → `0.10` → `0.11` …, see [Versioning Policy](docs/CHARTER.md#3-versioning-policy))** (macOS Apple Silicon & Linux). All core compiler features (`994` C17 functions `<= 70` lines, `789` assertions, `56` formatted `.rain` files, arena-grown dynamic compiler tables with `4.19×` `1x->8x` scaling), installable relocatable `rain` CLI (`version`/`new`/`init`/`doc` + Homebrew tap), `18/18` verified `RepairSafety` diagnostic fix-hints across `14` codes, linear-safe `map_err` & typed `Free` `derive(Eq)` error enums across 100% of `std/` + `Tls` (`0` public `Result(..., Int)` in `std/`), N-core work-stealing M:N fibers (`10,000+` live fibers, `5,000` simultaneous loopback connections at `7,782 conn/s`), non-blocking async DNS, audited bulk `inout ByteBuf` FFI (`1.23 GiB/s` loopback TLS 1.3), persistent HTTP/1.1 keep-alive over TLS 1.3, `12` standard library modules, `43` examples (`5` end-to-end systems workloads), `37` Lean 4 soundness proofs (`187` locked definitions + `17` tamper checks + `--emit-certs` Lean certificate verification), and dual TLA+ concurrency models (`247` Cown + `82,062` Fiber states + dual ablations) run and pass in dual-OS CI.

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
- **Fast builds and zero repo clutter:** Rain compiles through a ~32K-line zero-dependency C17 compiler into one shared global cache (`~/.cache/rain`) with incremental interface caching — never leaving `target/` folders or build artifacts inside your repository.
- **Formally verified & battle-tested:** Backed by a conflict-free Bison grammar, 37 tamper-locked Lean 4 soundness proofs (including `--emit-certs` Wuffs/LUF proof-certificate checking), two TLA+ concurrency models, and five full-size systems workloads (a TLS 1.3 edge proxy, HTTP/1.1 gateway, telemetry ingestion node, Redis-protocol database, and 3-node Raft-lite cluster) tested across 21,000+ simulated fault seeds.

---

## Try It in 2 Minutes

**Requirements:** `clang` and `python3` on macOS (Apple Silicon) or Linux. *(Optional for running the full formal verification suite: GNU `bison` 3.8+, Lean 4, OpenSSL 3, and Java for TLA+.)*

### Option A — Install via Homebrew (macOS Apple Silicon & Linux)

```bash
brew tap robertguss/tap
brew install robertguss/tap/rain

# Verify installation and scaffold your first project
rain version
rain new hello_rain && cd hello_rain
rain check && rain test --sanitize && rain run && rain format --check --forbid-comments
rain doc src/main.rain
```

### Option B — Install from Source into a Local Prefix

```bash
# Install relocatable toolchain (prebuilt -O3 rainc + std/ + CLI) into ~/.local
python3 -B tools/install_prefix.py --prefix "$HOME/.local"
export PATH="$HOME/.local/bin:$PATH"
```

### Option C — Run Directly from a Checkout (`./bin/rain`)

```bash
# Run a native example (compiles into ~/.cache/rain, 0 bytes written to repo)
./bin/rain run examples/fibonacci.rain

# Run an end-to-end HTTP/1.1 API gateway workload
./bin/rain run examples/workloads/http_gateway.rain

# Run inline unit tests on a pure-Rain standard library module
./bin/rain test std/http.rain

# Hammer a workload with 100 deterministic fault-injected simulation seeds
./bin/rain sim --jobs 4 --seeds 100 --faults net,files,clock,oom,sched,crash --rate 15 examples/workloads/resp_db.rain
```

To run the compiler, sanitizer, formal proof, and VOPR simulation test suite (`--tier fast` keeps every safety, formal, sanitizer, TSan, FFI/TLS, LSP, CLI, RepairSafety, Stage-1, and native check intact while scaling only the 5 heavy VOPR soaks to 100-seed smokes; `--tier full` is the default and runs all 5,000-seed VOPR soaks):

```bash
python3 -B tests/run_all.py --tier fast
python3 -B tests/run_all.py
```

---

## CLI at a Glance

| Command | What it does |
| --- | --- |
| `rain version` | Print toolchain version and host target (`rain 0.8.0 (<os>-<arch>)`) |
| `rain new <NAME>` / `rain init [DIR]` | Scaffold a zero-comment Rain project (`rain.toml`, `src/main.rain` with `test`, `.gitignore`) |
| `rain doc [--json] [--out DIR] FILE_OR_DIR` | Generate Markdown or JSON API docs via zero-codegen `rainc inspect --json` |
| `rain run [--release] [--sanitize] [FILE]` | Compile and run a Rain program natively |
| `rain build [--release] [FILE] [-o OUT]` | Build a standalone native binary |
| `rain check [--json] [--emit-certs OUT] [FILE]` | Type-, borrow-, bounds-, concurrency-, and effect-check (optionally emitting Lean-verifiable Wuffs/LUF proof certificates) |
| `rain test [--json] [--sanitize] [FILE]` | Execute inline `test "..." { ... }` blocks |
| `rain sim [--jobs N] [--seeds N] [--shrink] [FILE]` | Run deterministic fault-injection simulation and trace shrinking |
| `rain format [--check\|--write] [FILE...]` | Format Rain code into canonical style |
| `rain inspect [--json] FILE` / `lsp` | Semantic inspection and stdio Language Server (hover, go-to-def, diagnostics) |
| `rain lock` / `diff` / `mcp` | Dependency lockfile, semantic API/capability diff, and MCP agent server |

---

## Explore the Project

- **Start reading:** Browse the formatted docs at **[robertguss.github.io/rain](https://robertguss.github.io/rain/)**, or read [`docs/REFERENCE.md`](docs/REFERENCE.md) for the complete v0.8 language specification (including the installable CLI, arena-grown compiler tables, linear-safe `map_err`, typed `std/` + `Tls` error enums, `--emit-certs` Wuffs/LUF certificates, work-stealing M:N fibers, async DNS, scoped-only `with cown`, audited `inout ByteBuf` FFI, and automatic FFI `MXCSR`/`FPCR` preservation).
- **Design & engineering rules:** [`docs/CHARTER.md`](docs/CHARTER.md) explains Rain's six locked architectural pillars, [`docs/STYLE.md`](docs/STYLE.md) covers Rain TigerStyle, [`docs/ROADMAP.md`](docs/ROADMAP.md) tracks Phases 0–12 (all complete through v0.8), and [`docs/research/16-v08-architecture-plan.md`](docs/research/16-v08-architecture-plan.md) holds the locked v0.8 macro roadmap.
- **Standard library (`std/`):** 12 pure-Rain modules — `http`, `json`, `crypto`, `sort`, `math`, `url`, `base64`, `utf8`, `path`, `cli`, `fmt`, and `log` (all 10 fallible modules return typed `Free` `derive(Eq)` error enums).
- **Real workloads (`examples/workloads/`):** 43 examples including [`edge_proxy.rain`](examples/workloads/edge_proxy.rain) (TLS 1.3 + HTTP/1.1 keep-alive), [`http_gateway.rain`](examples/workloads/http_gateway.rain), [`telemetry_node.rain`](examples/workloads/telemetry_node.rain), [`resp_db.rain`](examples/workloads/resp_db.rain), and [`raft_lite.rain`](examples/workloads/raft_lite.rain).
- **Benchmarks & formal proofs:** [`docs/research/19-v08-pressure-test.md`](docs/research/19-v08-pressure-test.md) consolidates all v0.8 (`Phase 0` – `Phase 3`) benchmarks, `RepairSafety`, Blind v0.8 Agent trial telemetry, and the v0.9 Stage-1 recommendation (see also [`18-v08-phase2-results.md`](docs/research/18-v08-phase2-results.md), [`17-v08-phase1-results.md`](docs/research/17-v08-phase1-results.md), and [`15-v07-pressure-test.md`](docs/research/15-v07-pressure-test.md)); [`formal/`](formal/) holds the Lean 4 (`37/37` theorems, `187/187` locked definitions, `17` tamper checks, `formal/check_certs.py`) and dual TLA+ proofs (`247` Cown + `82,062` Fiber states); [`spikes/`](spikes/README.md) archives the pre-Stage-0 experiments.
- **Compiler and self-hosting** — [Stage-0](src/) is the reference C17 compiler. [Stage-1](stage1/rainc1.rain), its [lexer](stage1/lex.rain), [module resolver](stage1/resolve.rain), [borrow checker](stage1/borrow.rain), [numeric operations](stage1/numeric.rain), [index checks](stage1/indexing.rain), [ownership](stage1/ownership.rain), [callbacks](stage1/callbacks.rain), [isolation](stage1/isolation.rain) and [network operations](stage1/network.rain) are written in Rain. Stage-2 and Stage-3 produce identical C. The bootstrap runs the original tests for all 12 standard library modules and compares their results with Stage-0. See [current coverage and build commands](docs/research/v09-implementation.md#modular-bootstrap-and-codecs).
- **Comparisons:** See **[Comparing Rain](docs/compare/README.md)** for honest deep dives against [Rust](docs/compare/rust.md), [Go](docs/compare/go.md), [Zig](docs/compare/zig.md), and [C](docs/compare/c.md), plus a peer audit of [Zed](https://robertguss.github.io/rain/zed.html).
