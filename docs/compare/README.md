# Comparing Rain

Rain is a pre-1.0 native systems programming language (`v0.8.0`) built around a specific set of bets: memory safety without lifetime annotations, deadlock-free concurrency without `async`/`await` coloring, explicit OS capabilities, built-in deterministic fault simulation, and a tiny zero-dependency C17 compiler backed by Lean 4 and TLA+ proofs.

Mainstream languages made different trade-offs and have years of production ecosystems behind them. These pages compare Rain's actual implemented design and measured benchmarks against four popular systems languages — and state plainly where each of them is stronger today.

---

## At a Glance

| Dimension | Rain (`v0.8` pre-1.0) | Rust | Go | Zig | C (C17/C23) |
| --- | --- | --- | --- | --- | --- |
| **Memory model** | MVS (`read`/`inout`/`take`), inferred regions, linear resources, zero GC | Ownership + affine borrow checker with explicit `'a` lifetimes, zero GC | Tracing concurrent GC, pointers & slices | Manual memory + explicit `Allocator` interfaces, `defer`/`errdefer` | Manual `malloc`/`free` and raw pointers |
| **Memory & UB safety** | Compile-time safe (no UAF, OOB, signed overflow UB, or silent resource leaks) | Compile-time safe in safe Rust (`unsafe` opt-in for low-level code) | Memory-safe via GC; runtime bounds checks; data races possible | Runtime safety checks in Debug/ReleaseSafe; manual lifetime discipline | Programmer responsibility; undefined behavior on overflow/OOB/UAF |
| **Concurrency model** | Deadlock-free `when` over scoped `cown`s + N-core work-stealing `scope` M:N fibers (uncolored) | OS threads (`Mutex`/`Arc`) + colored `async`/`await` (`Send`/`Sync`/`Pin`) | Uncolored goroutines + channels + `sync.Mutex` | Explicit `std.Io` interface (`Io.Threaded`, experimental `Io.Evented` in 0.16) | POSIX `pthreads` / OS primitives (manual locking) |
| **Capabilities & I/O** | Lexical effect rows (`with Net, Files, ...`) + mockable lexical `handle` | Ambient `std` I/O (capability isolation via crates like `cap-std`) | Ambient `std` I/O (interfaces passed manually) | Explicit `std.Io` interface (Zig 0.16+) and explicit `Allocator` | Ambient libc/syscalls |
| **Deterministic fault testing** | Built-in `rain sim` (single-token scheduler, net/disk/OOM/crash faults, trace shrinking) | External crates (`madsim`, `turmoil`, `loom`, `shuttle`) | `testing/synctest` (Go 1.25 fake clock/bubble); faults are hand-built | Hand-built VOPR simulators (pioneered by TigerBeetle) | Hand-built simulators |
| **Build cache & artifacts** | Single global LRU cache (`~/.cache/rain`), 0 bytes written to repo | Per-repo `target/` directories (often GBs across workspaces) | Shared Go build & module cache | Global/local cache (`--cache-dir`), built-in C/C++ cross-compiler | Build-system dependent (`make`, `cmake`, `ninja`) |
| **Formal verification** | 37 locked Lean 4 proofs (`--emit-certs`) + dual TLA+ TLC models + Bison IELR(1) `%expect 0` | External tools (`Kani`, `Verus`, `Prusti`, `Miri`) | External linters + dynamic `-race` detector | Runtime safety checks + fuzzing | External analyzers (`Frama-C`, `CBMC`, sanitizers) |
| **Production maturity** | Experimental pre-1.0 (macOS Apple Silicon & Linux only) | Production-ready, massive `crates.io` ecosystem | Production-ready, huge cloud/networking ecosystem | Rapidly maturing pre-1.0, strong C toolchain & cross-compilation | Universal industry standard across OS kernels, embedded, and ABIs |

---

## Deep Dives

### Mainstream Systems Languages

- **[Rain vs. Rust](rust.md)** — Comparing flat parameter modes (`read`/`inout`/`take`), inferred regions, uncolored M:N fibers, and a zero-`target/` cache against Rust's borrow checker, `async`/`Pin`, Cargo ecosystem, and real measured benchmarks.
- **[Rain vs. Go](go.md)** — Comparing zero-GC deterministic cleanup, deadlock-free `when` blocks, and built-in `rain sim` fault injection against Go's goroutines, garbage collector, `testing/synctest`, and unmatched service ecosystem.
- **[Rain vs. Zig](zig.md)** — Comparing compile-time region/linear/Wuffs safety and lexical effects against Zig's `comptime`, explicit `Allocator`/`std.Io` interfaces, C cross-compilation, and TigerStyle kinship.
- **[Rain vs. C (C17/C23)](c.md)** — Comparing Rain's zero-UB static proofs, zero-copy `wire(be)` framing, and audited FFI against C's `-O3` baseline and universal portability.

### Peer & Experimental Language Audits

- **[Rain v0.7 vs. Zed](../zed.html)** — A source-verified response to [`zedlanguage.github.io/rain.html`](https://zedlanguage.github.io/rain.html) auditing [`zedlanguage/zed`](https://github.com/zedlanguage/zed) (an experimental work-in-progress dataflow language) against Rain's actual repository.
