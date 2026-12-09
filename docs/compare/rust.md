# Rain vs. Rust

Rust proved that systems software does not have to choose between C-level performance and memory safety. Rain shares that core goal — zero garbage collection, exact memory layout, and compile-time safety — while questioning whether everyday systems code needs explicit lifetime annotations (`'a`), `async`/`await` function coloring, procedural macros, or multi-gigabyte per-repo `target/` directories.

> **30-second verdict:** Choose **Rust** for any production project today — its ecosystem (`crates.io`), mature LLVM backend, first-class closures, and cross-platform support are years ahead of Rain. Explore **Rain** if you want to see how far a much smaller compiler (~30K LOC of C17) can push compile-time memory safety, deadlock-free uncolored concurrency, and built-in deterministic fault simulation.

---

## Key Architectural Differences

| Area | Rain (`v0.8a`) | Rust |
| --- | --- | --- |
| **Borrowing & lifetimes** | Flat call-site modes (`read`, `inout`, `take`); regions `[r]` appear only on view/handle signatures, never at call sites | Full affine borrow checker with `'a` lifetimes, `RefCell`/`Rc`/`Arc`, and `&` / `&mut` references |
| **Graphs & cyclic structures** | Monotonic `Arena(T)` + region-branded `Handle(T, r)` (`a[h]` is infallible; `freeze(take a)` shares lock-free across threads) | Requires indices, `Rc`/`Arc`, `unsafe`, or arena crates (`slotmap`, `typed-arena`) |
| **Resource cleanup** | Strict `Linear` types (`File`, `TcpStream`, `List`, `Map`, `Arena`) must be closed/freed explicitly via `with ... close` or `defer`; `Owned` `Bytes`/structs drop automatically | RAII `Drop` runs implicitly on scope exit (flexible, but `Drop` cannot return errors or force explicit async/fallible flush) |
| **Shared-state concurrency** | Scoped `with cown` + canonical multi-resource `when (inout a, inout b)` (deadlock-free by construction; static ABBA checks) | `Arc<Mutex<T>>` / `RwLock<T>` (data-race-free, but lock-ordering deadlocks are runtime bugs) |
| **Concurrent I/O** | Uncolored structured `scope { spawn ... }` over M:N `kqueue`/`epoll` fibers under lexical `handle Net with IoUring` | Colored `async fn` / `.await` + `Future` + `Pin` + `Send` + external runtime (`tokio`, `smol`) |
| **Bounds & overflow** | Static Wuffs + LUF prover eliminates signed overflow UB and bounds checks at compile time; panic-free functions omit `with Panic` | Runtime panic on bounds checks and debug overflow (`wrapping_*`/`checked_*` opt-in; release overflow wraps) |
| **Closures** | Second-class non-escaping stack closures only (zero heap allocation, no `Fn`/`FnMut`/`FnOnce` traits) | First-class closures (`Fn`, `FnMut`, `FnOnce`, `Box<dyn Fn>`, `async` closures) |
| **Build model** | Zero-dependency C17 compiler + `clang`; single global LRU cache (`~/.cache/rain`, 0 bytes in repo); zero proc macros or `build.rs` | `rustc` + LLVM + Cargo; per-repo `target/` directories; proc macros and `build.rs` scripts |
| **Deterministic simulation** | Built-in `rain sim` (single-token scheduler, net/disk/OOM/crash faults, 1-minimal trace shrinker) | Third-party crates (`turmoil`, `madsim`, `loom`) requiring runtime-specific integration |

---

## Side-by-Side: Deadlock-Free Multi-Account Transfer

With standard Rust mutexes, two threads locking `(alice, bob)` and `(bob, alice)` in opposite orders can deadlock unless the programmer manually enforces a global lock hierarchy. In Rain, `when` enforces canonical lock order at runtime and rejects nested-lock ABBA cycles at compile time.

### Rain

```rain
module RustCompare

struct Account {
    balance: Int,
}

fn transfer(src: inout Account, dst: inout Account, amt: Int) -> Result(Int, Int) {
    if amt <= 0 or src.balance < amt {
        return err(1)
    }
    src.balance = src.balance -% amt
    dst.balance = dst.balance +% amt
    return ok(amt)
}

fn run_transfers() -> Int {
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
            let total = when (read alice, read bob) {
                yield alice.balance +% bob.balance
            }
            return total
        }
    }
}
```

### Rust

```rust
use std::sync::{Arc, Mutex};
use std::thread;

struct Account {
    balance: i64,
}

fn transfer(src: &mut Account, dst: &mut Account, amt: i64) -> Result<i64, i64> {
    if amt <= 0 || src.balance < amt {
        return Err(1);
    }
    src.balance = src.balance.wrapping_sub(amt);
    dst.balance = dst.balance.wrapping_add(amt);
    Ok(amt)
}

fn run_transfers() -> i64 {
    let alice = Arc::new(Mutex::new(Account { balance: 100 }));
    let bob = Arc::new(Mutex::new(Account { balance: 50 }));
    thread::scope(|s| {
        s.spawn(|| {
            let mut a = alice.lock().unwrap();
            let mut b = bob.lock().unwrap();
            let _ = transfer(&mut a, &mut b, 25);
        });
        s.spawn(|| {
            // Reversing lock order here risks an ABBA deadlock in Rust unless
            // callers manually sort locks by address or ID.
            let mut a = alice.lock().unwrap();
            let mut b = bob.lock().unwrap();
            let _ = transfer(&mut b, &mut a, 10);
        });
    });
    let total = alice.lock().unwrap().balance.wrapping_add(bob.lock().unwrap().balance);
    total
}
```

---

## Measured Head-to-Head Benchmarks

All numbers below come directly from Rain's committed pressure-test and spike reports — never estimates:

| Benchmark | Rain (`--release`) | Rust (`rustc -O`) | Source Report |
| --- | --- | --- | --- |
| **20-module warm edit build (Apple M3 Max)** | **107.1 ms** (0 B repo bloat) | 145.0 ms (10.1 MB `target/`) | [Spike 3](../../spikes/03-codegen-and-cache/REPORT.md) |
| **20-module cold release build (Apple M3 Max)** | **242.9 ms** (`-O3`) / **662.7 ms** (`ThinLTO`) | 1,053.7 ms | [Spike 3](../../spikes/03-codegen-and-cache/REPORT.md) |
| **20-module release runtime (5-trial median)** | **54.85 ms** (`ThinLTO`) | **54.77 ms** | [Spike 3](../../spikes/03-codegen-and-cache/REPORT.md) |
| **`Map(Bytes, Bytes)` 50K insert + 50K lookup** | **19.92 ms**, **10.81 MiB RSS** | **16.22 ms**, **9.64 MiB RSS** | [v0.5 Pressure Test](../research/11-v05-pressure-test.md) |
| **Boundary-canon `Float64` + `wire(be)` scan (20.48M frames)** | **56–57 ms** (`8.78 GB/s`) | 72 ms (`mul_add`) | [v0.6 Pressure Test](../research/13-v06-pressure-test.md) |
| **Comparator sort (200K `Int`s, captured XOR mask)** | **6 ms** median (specialized Introsort) | **2.86 ms** (`sort_unstable_by`) | [v0.7 Pressure Test](../research/15-v07-pressure-test.md) |
| **1,050 concurrent loopback TCP connections** | **2,947 conn/s**, **6.67 MiB RSS**, **5 OS threads** (`IoUring` fibers; v0.8a scales to **5,000 conns at 7,782 conn/s** on 9 OS threads) | 1,966 conn/s, 12.14 MiB RSS, 1,051 OS threads (1-thread/conn baseline) | [v0.7](../research/15-v07-pressure-test.md) / [v0.8a](../research/17-v08-phase1-results.md) |

*Honest note on the benchmarks:* Rust's `sort_unstable_by` (drift/ipnsort) is still ~2.1× faster than Rain's specialized Introsort, and Rust's `HashMap` beat Rain's Robin Hood `Map` by ~1.23× on throughput. The 1,050-connection test compared Rain's M:N fibers against a one-OS-thread-per-connection Rust baseline rather than `tokio`.

---

## Where Rust Wins Decisively Today

- **Production maturity & ecosystem:** `crates.io`, `rust-analyzer`, `clippy`, `cargo audit`, and battle-tested `tokio`/`hyper`/`rustls`/`serde` have no equivalent in pre-1.0 Rain.
- **First-class closures & combinators:** Rust lets you return closures, store `Box<dyn Fn>`, and compose zero-cost iterator pipelines freely. Rain intentionally restricts closures to non-escaping stack callbacks.
- **Typed error ergonomics today:** Rain's compiler supports generic `Result(T, E)` and data-carrying enums, but Rain's `std/` modules still currently return integer error codes (`Result(T, Int)` — scheduled for replacement in v0.8 Phase 2). Rust's `Result<T, E>` + `?` + `thiserror` is dramatically nicer today.
- **Platform reach & low-level control:** Rust supports Windows, embedded bare-metal (`no_std`), WebAssembly, SIMD intrinsics, and inline assembly. Rain currently targets macOS Apple Silicon and Linux (`x86_64` and `aarch64` verified in dual-OS CI) and depends on external `clang`.
