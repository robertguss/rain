# Rain

**An experimental, pre-1.0 native systems programming language focused on compile-time memory safety, uncolored concurrency, explicit capabilities, and deterministic fault simulation.**

Rain compiles to C17 via a zero-dependency C17 compiler (`rainc`) and C17 runtime archive (`runtime/`), orchestrated by a Python 3 + Clang CLI driver into a single global cache (`~/.cache/rain`) with zero per-repository build artifacts.

**[Documentation Site](https://robertguss.github.io/rain/)** · **[Language Reference](docs/REFERENCE.md)** · **[Charter](docs/CHARTER.md)** · **[Roadmap](docs/ROADMAP.md)** · **[TigerStyle](docs/STYLE.md)**

> **Status: Experimental Pre-1.0 (`0.8.2-dev`, unbounded pre-1.0 SemVer — see [Charter §3](docs/CHARTER.md#3-versioning-policy)).** Not ready for production or external developer adoption. Rain is currently executing an audit-driven remediation roadmap ([`docs/ROADMAP.md`](docs/ROADMAP.md), Phases 0–4) to close reproduced Stage-0 soundness bugs, remove legacy `stage1/` drag, replace verification theater with hard invariants, and mature the runtime, tooling, and `std/`.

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

Two concurrent tasks acquire `(alice, bob)` and `(bob, alice)` in opposite orders. `when` sorts cown addresses into canonical lock order at runtime (paired with static nested-`when` checks), `scope` joins every spawned task before exit, and `with cown` tears down both stack-framed cowns deterministically before printing `85` and `65`.

---

## Architecture & Current Reality

- **Memory model:** Flat call-site modes (`read`, `inout`, `take`), signature-only lexical regions (`[r]`), 32-byte SSO auto-dropped `Bytes`, monotonic `Arena(T)` + generational `Pool(T)`, and must-consume `Linear` resources (`with ... close`, `defer`). *(Known Stage-0 soundness bugs in `cown_neq` shadowing, `_` linear matches, and loop-branch monotonic `Arena` joins are scheduled first in Phase 0.)*
- **Concurrency & capabilities:** Scoped `with cown` + `when`, structured `scope { spawn ... }` over cooperative M:N fibers (`epoll` on Linux, `kqueue` on macOS), and lexical effect clauses (`with Net, Files, Clock, Env, Stdio, Entropy, Process, Signal, Ffi, Panic`). *(Entry-module enforcement on non-`Ffi` OS handlers and `Alloc` tracking are slated for Phase 0; runtime blocking-syscall and `abort()` cleanup is slated for Phase 3.)*
- **Built-in deterministic simulator (`rain sim`):** Single-token cooperative scheduler injecting simulated network, file, clock, crash, and OOM faults with 1-minimal trace shrinking. *(Known limits: 4,096-event cap and plaintext TLS bypass in sim mode, tracked in Phase 2.)*
- **Compiler & toolchain:** Zero-dependency C17 Stage-0 compiler ([`src/`](src/)) + C17 runtime archive ([`runtime/`](runtime/)), invoked by a Python 3 CLI ([`tools/rain.py`](tools/rain.py)) requiring `clang` and `ar` on macOS (Apple Silicon) or Linux. All build artifacts live in `$RAIN_CACHE_DIR` (`~/.cache/rain`), leaving `0` bytes in your repo.
- **Formal models & verification (`formal/`, `grammar/`):**
  - Standalone GNU Bison 3.8+ IELR(1) reference grammar ([`grammar/rain.y`](grammar/rain.y), `0` shift/reduce & `0` reduce/reduce conflicts; note `rainc` currently uses a separate hand-written parser in `src/parse.c`).
  - `38` locked Lean `v4.36.0` theorems (`188` SHA-256-locked definitions, `18` tamper checks in [`formal/kernel_check.py`](formal/kernel_check.py)) plus `--emit-certs` leaf arithmetic/LUF certificate checking and two TLA+ TLC models (`RainCownRuntime`, `RainFiberScheduler`). Formal proofs verify abstract models and per-site arithmetic deductions; the C17 compiler and runtime remain in the TCB.
- **Standard library (`std/`) & examples (`examples/`):** `12` pure-Rain modules (`http`, `json`, `crypto`, `sort`, `math`, `url`, `base64`, `utf8`, `path`, `cli`, `fmt`, `log`) and `43` examples including `5` multi-feature workloads (`edge_proxy`, `http_gateway`, `telemetry_node`, `resp_db`, `raft_lite`).

---

## Try It Locally

**Requirements:** `clang`, `ar`, and `python3` on macOS (Apple Silicon) or Linux. *(Optional for the full verification suite: GNU `bison` 3.8+, Lean `v4.36.0`, OpenSSL 3 + `pkg-config`, and Java for TLA+.)*

### Run Directly from a Checkout (`./bin/rain`)

```bash
# Check toolchain version
./bin/rain version

# Run a native example (compiles into ~/.cache/rain, 0 bytes written to repo)
./bin/rain run examples/fibonacci.rain

# Run inline unit tests on a standard library module
./bin/rain test --sanitize std/http.rain

# Run deterministic fault-injection simulation
./bin/rain sim --jobs 4 --seeds 100 --faults net,files,clock,oom,sched,crash --rate 15 examples/workloads/resp_db.rain
```

### Install from Source into a Local Prefix

```bash
python3 -B tools/install_prefix.py --prefix "$HOME/.local"
export PATH="$HOME/.local/bin:$PATH"
rain version
rain new hello_rain && cd hello_rain
rain check && rain test --sanitize && rain run && rain format --check --forbid-comments
```

### Run the Verification Suite

```bash
# Fast CI tier (scales the 5 heavy VOPR soaks to 100 seeds each)
RAIN_CC=clang UBSAN_OPTIONS=halt_on_error=1 python3 -B tests/run_all.py --tier fast

# Full CI tier (5,000-seed VOPR soaks on resp_db, telemetry_node, http_gateway, edge_proxy; 1,000 on raft_lite)
RAIN_CC=clang UBSAN_OPTIONS=halt_on_error=1 python3 -B tests/run_all.py
```

---

## CLI at a Glance

| Command | What it does |
| --- | --- |
| `rain version` | Print toolchain version and host target (`rain 0.8.2-dev (<os>-<arch>)`) |
| `rain new <NAME>` / `rain init [DIR]` | Scaffold a zero-comment Rain project (`rain.toml`, `src/main.rain`, `.gitignore`) |
| `rain check [--json] [--emit-certs OUT] [FILE]` | Type-, borrow-, bounds-, concurrency-, and effect-check (optionally emitting entry-module Wuffs/LUF JSON certificates) |
| `rain run [--release] [--sanitize] [FILE]` | Compile and run a Rain program natively |
| `rain build [--release] [FILE] [-o OUT]` | Build a standalone native binary |
| `rain test [--json] [--sanitize] [FILE]` | Execute inline `test "..." { ... }` blocks |
| `rain sim [--jobs N] [--seeds N] [--shrink] [FILE]` | Run deterministic fault-injection simulation and trace shrinking |
| `rain format [--check\|--write] [--forbid-comments] [FILE...]` | Format Rain source into canonical style |
| `rain doc [--json] [--out DIR] FILE_OR_DIR` | Generate Markdown or JSON API docs from `rainc inspect --json` |
| `rain inspect [--json] FILE` / `lsp` | Semantic inspection and stdio Language Server |
| `rain lock` / `diff` / `mcp` | Dependency lockfile (path/pinned-git-SHA), token diff, and stdio MCP server |

---

## Living Documentation

Only essential living documents are kept in this repository (historical logs and archived spikes live in git history):

- [`docs/ROADMAP.md`](docs/ROADMAP.md) — Locked remediation roadmap (Phases 0–4) and exit gates.
- [`docs/REFERENCE.md`](docs/REFERENCE.md) — Current Rain syntax, static semantics, runtime capabilities, and `std/` contract.
- [`docs/CHARTER.md`](docs/CHARTER.md) — Architectural pillars, non-goals, and pre-1.0 versioning policy.
- [`docs/STYLE.md`](docs/STYLE.md) — Rain TigerStyle engineering and mechanical lint rules.
- [`AGENTS.md`](AGENTS.md) — Working rules for AI agents collaborating on this repository.
