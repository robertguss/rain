# Rain vs. Rust

Rust proved that systems software does not have to choose between C-level performance and memory safety. Rain shares that core goal — zero garbage collection, exact memory layout, and compile-time safety — while questioning whether everyday systems code needs explicit lifetime annotations (`'a`), `async`/`await` function coloring, procedural macros, or multi-gigabyte per-repo `target/` directories.

> **30-second verdict:** Choose **Rust** for any production project today — its ecosystem (`crates.io`), mature LLVM backend, first-class closures, and cross-platform support are years ahead of Rain. Explore **Rain** if you want to see how far a much smaller compiler (~30K LOC of C17) can push compile-time memory safety, deadlock-free uncolored concurrency, and built-in deterministic fault simulation.

---

## Key Architectural Differences

| Area | Rain (`v0.8.0`) | Rust |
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

All numbers below come directly from verified, bit-for-bit identical executions — never estimates.

### Single-Machine Release Benchmarks (`v0.8.0`, Linux x86-64, AMD EPYC 9554P)

5-run median comparing **Rain `v0.8.0` `--release`** (prebuilt `-O3` `rainc` + `clang 18.1.3 -O3 -flto=thin`) against **Rust `1.100.0`** (`rustc -C opt-level=3 -C lto=thin`), with bit-identical checksums across all implementations:

| Benchmark | Rain (`--release`) | Rust (`-O3 -C lto=thin`) | Relative Speed & Footprint |
| --- | --- | --- | --- |
| **Numeric stencil (100M bounds-checked ops)** | **111.78 ms**, **3.05 MiB RSS**, **16.3 KiB** | 111.53 ms, 3.61 MiB RSS, 2,082 KiB | **1.00×** parity; **128×** smaller binary |
| **Big-endian `wire(be)` + `Float64` decode (50M frames / 1.2 GB)** | 37.83 ms (`31.7 GB/s`), **7.19 MiB RSS** | **32.59 ms** (`36.8 GB/s`), 7.56 MiB RSS | Rust **1.16×** faster |
| **Comparator sort (500K `i64`s, captured XOR closure)** | 18.56 ms (Introsort), **5.19 MiB RSS** | **10.28 ms** (`sort_unstable_by` / `ipnsort`), 5.89 MiB RSS | Rust **1.81×** faster |
| **String HashMap (100K insert + 200K lookup)** | 56.83 ms (Robin Hood + 32B SSO), 15.30 MiB RSS | **35.44 ms** (SIMD SwissTable + borrowed `&str`), **14.66 MiB RSS** | Rust **1.60×** faster |
| **1,000 simultaneous loopback TCP connections (barrier hold + echo)** | **269.64 ms**, **6.40 MiB RSS**, **44.5 KiB** (`IoUring` M:N fibers) | 315.97 ms, 11.38 MiB RSS, 2,368 KiB (`std::thread`, no `tokio`) | Rain **1.17×** faster, **1.78×** less RAM, **53×** smaller binary |
| **Cold single-file release compile (3 common workloads avg)** | **423 ms** (0 B repo bloat) | 1,725 ms | Rain **4.08×** faster compile |

### Multi-Module Build & Prior Milestone Measurements

| Benchmark | Rain (`--release`) | Rust (`rustc -O`) | Source Report |
| --- | --- | --- | --- |
| **20-module warm edit build (Apple M3 Max)** | **107.1 ms** (0 B repo bloat) | 145.0 ms (10.1 MB `target/`) | [Spike 3](../../spikes/03-codegen-and-cache/REPORT.md) |
| **20-module cold release build (Apple M3 Max)** | **242.9 ms** (`-O3`) / **662.7 ms** (`ThinLTO`) | 1,053.7 ms | [Spike 3](../../spikes/03-codegen-and-cache/REPORT.md) |
| **20-module release runtime (5-trial median)** | **54.85 ms** (`ThinLTO`) | **54.77 ms** | [Spike 3](../../spikes/03-codegen-and-cache/REPORT.md) |
| **5,000 simultaneous loopback TCP connections (v0.8a)** | **7,782 conn/s** on 9 OS threads (`10,000+` live fibers) | — | [v0.8 Phase 1](../research/17-v08-phase1-results.md) |

*Honest note on the benchmarks:* Rust's branchless `ipnsort` is `1.81×` faster than Rain's scalar Introsort, and Rust's SIMD SwissTable `HashMap` with borrowed `&str` lookups beats Rain's scalar Robin Hood `Map(Bytes, Bytes)` (which currently copies keys into owned 32B SSO `Bytes` on lookup) by `1.60×`. The 1,000-connection TCP test compared Rain's built-in M:N fibers against Rust's stdlib `std::thread` rather than external `tokio`.

---

## Where Rust Wins Decisively Today

- **Production maturity & ecosystem:** `crates.io`, `rust-analyzer`, `clippy`, `cargo audit`, and battle-tested `tokio`/`hyper`/`rustls`/`serde` have no equivalent in pre-1.0 Rain.
- **First-class closures & combinators:** Rust lets you return closures, store `Box<dyn Fn>`, and compose zero-cost iterator pipelines freely. Rain intentionally restricts closures to non-escaping stack callbacks.
- **Error conversion ergonomics & container tuning:** Rain `v0.8.0` ships typed `derive(Eq)` error enums across 100% of `std/` + `Tls` with linear-safe `map_err`, closing the old `Result(T, Int)` gap, but Rust's `?` + `From` trait conversions + `thiserror` remain smoother across heterogeneous error hierarchies, and Rust's stdlib `HashMap` (`hashbrown`) and `ipnsort` are substantially more tuned than Rain's first-generation containers.
- **Platform reach & low-level control:** Rust supports Windows, embedded bare-metal (`no_std`), WebAssembly, SIMD intrinsics, and inline assembly. Rain currently targets macOS Apple Silicon and Linux (`x86_64` and `aarch64` verified in dual-OS CI) and depends on external `clang`.
