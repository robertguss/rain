# Rain vs. Zig

Rain and Zig share a surprising amount of DNA. Rain's engineering discipline ([Rain TigerStyle](../STYLE.md)) and built-in deterministic fault simulator (`rain sim`) were directly inspired by TigerBeetle, which is written in Zig. Both languages reject hidden control flow, garbage collection, and procedural macros — and in Zig 0.16, Zig even introduced an explicit `std.Io` interface alongside explicit `Allocator` passing.

Where they split is fundamental: **Zig trusts the programmer with manual memory safety and gives you `comptime` metaprogramming; Rain trades `comptime` and raw pointers for compile-time memory, bounds, concurrency, and formal proofs.**

> **30-second verdict:** Choose **Zig** when you want low-level C-level control, `comptime` generics/reflection, drop-in C/C++ cross-compilation (`zig cc`), and bare-metal/embedded reach. Explore **Rain** if you want the compiler itself to statically prove away use-after-free, buffer overflows, signed overflow UB, resource leaks, and lock deadlocks — with a VOPR simulator built directly into the toolchain.

---

## Key Architectural Differences

| Area | Rain (`v0.8.0`) | Zig (`0.15` / `0.16`) |
| --- | --- | --- |
| **Memory safety** | Compile-time safe: `read`/`inout`/`take` aliasing, inferred regions, linear must-consume resources, zero dangling pointers | Manual lifetime management; runtime safety checks in `Debug`/`ReleaseSafe` (bounds, overflow, null, alignment); use-after-free is not prevented at compile time |
| **Explicit capabilities** | Lexical effect rows (`with Net, Files, Clock, Signal, Ffi`) + lexical `handle` blocks (zero parameter threading across every call) | Explicit parameter passing: `allocator: std.mem.Allocator` and (in Zig 0.16+) `io: std.Io` (`Io.Threaded`, experimental `Io.Evented`, `Io.Uring`, `Io.failing`) |
| **Metaprogramming & generics** | Monomorphized generics (`[T: Eq + Hash]`), zero-vtable static traits, and compiler-intrinsic `derive(Eq, Hash, Ord)` | First-class `comptime` arbitrary compile-time execution and type reflection (vastly more expressive) |
| **Bounds & integer overflow** | Wuffs + LUF forward interval prover eliminates bounds checks and signed overflow UB at compile time (`R503`/`R504`) | Runtime panic in `Debug`/`ReleaseSafe`, unchecked UB in `ReleaseFast`; explicit `+%` wrapping ops |
| **Concurrency** | Scoped `with cown` + deadlock-free `when` + structured `scope` M:N fibers | Zig 0.16 `io.async` / `io.concurrent` futures + `Group` / `Queue(T)` + manual mutexes/atomics |
| **Deterministic simulation** | Built into `rain sim` for every program (single-token scheduler, net/disk/OOM/crash faults, 1-minimal trace shrinking) | Built in user space on top of custom `Io`/time abstractions (as in TigerBeetle's VOPR) |
| **C interop & cross-compilation** | Audited C-ABI `extern fn ... with Ffi` with SHA-256 manifests, `-MMD` header pinning, `.init_array` ban, and `MXCSR`/`FPCR` guards | Best-in-class direct `@cImport` / C ABI compatibility and bundled `zig cc` cross-compiler for dozens of targets |
| **Formal verification** | 37 tamper-locked Lean 4 soundness proofs (`--emit-certs`) + dual TLA+ TLC models + Bison IELR(1) `%expect 0` | Testing, fuzzing, and runtime safety modes (no mechanized proof suite) |

---

## Side-by-Side: Bounds-Checked Binary Header Parsing

Both languages make explicit binary framing pleasant without UB. Zig uses packed/extern structs or `std.mem.readInt` with runtime slice bounds checks; Rain pairs alignment-1 endian-explicit `wire(be)` structs with its Wuffs + LUF prover so `pkt[off .. end]` and `wire_view` compile with zero runtime bounds checks once the length guard passes.

### Rain

```rain
module ZigCompare

wire(be) struct PacketHdr {
    magic: u16,
    kind: u8,
    flags: u8,
    payload_len: u32,
}

fn read_header_len[r](pkt: Slice(r), off: Int) -> Result(Int, Int) {
    let hdr_sz = wire_size(PacketHdr)
    let total = slice_len(pkt)
    if off < 0 or off > 1048576 {
        return err(1)
    }
    let end = off + hdr_sz
    if end > total {
        return err(1)
    }
    let seg = pkt[off .. end]
    let hdr = wire_view(PacketHdr, seg)
    if hdr.magic != 43981 {
        return err(1)
    }
    return ok(hdr.payload_len)
}
```

### Zig

```zig
const std = @import("std");

const PacketHdr = struct {
    magic: u16,
    kind: u8,
    flags: u8,
    payload_len: u32,
};

fn readHeaderLen(pkt: []const u8, off: usize) !u32 {
    if (off > pkt.len or pkt.len - off < 8) return error.Truncated;
    const seg = pkt[off .. off + 8];
    const magic = std.mem.readInt(u16, seg[0..2], .big);
    if (magic != 43981) return error.BadMagic;
    return std.mem.readInt(u32, seg[4..8], .big);
}
```

---

## Measured Build & Runtime Comparison (Spike 3)

In [Spike 3](../../spikes/03-codegen-and-cache/REPORT.md), we compiled an identical 20-module, 220-function systems workload (streaming HTTP parser + arena graph + KV hashing, verified bit-identical checksum `bacac2227981a1d3`) on an **Apple M3 Max** comparing Rain's C17 + global cache pipeline (`clang 18.1.8`) against `zig build-exe` (`Zig 0.17.1`, `aarch64-macos`):

| Metric (Apple M3 Max) | Rain C17 + Global Cache | Zig (`aarch64-macos`) |
| --- | ---: | ---: |
| **Cold dev build** | **185.8 ms** | 3,105.3 ms |
| **Warm 1-module edit** | **107.1 ms** (19/20 cache hits) | 1,331.3 ms |
| **Cold release build** | **242.9 ms** (`-O3`) / **662.7 ms** (`ThinLTO`) | 6,647.4 ms |
| **Release binary size** | **73 KB** (`-O3`) / **308 KB** (`ThinLTO`) | 434 KB |
| **Release runtime (5-trial median)** | **54.85 ms** (`ThinLTO`) | **54.59 ms** |

*Honest context:* Release runtime was dead-even (~54.6 ms vs. 54.9 ms). Zig's fast self-hosted x86-64 ELF backend is much faster on Linux than its LLVM-backed `aarch64-macos` path measured above, and Zig's build speeds continue to improve rapidly.

---

## Where Zig Wins Decisively Today

- **Direct hardware, embedded, and kernel control:** Zig gives you raw pointers, custom allocators per data structure, inline assembly, SIMD vectors, packed bit-level structs, and `freestanding` targets. Rain does not expose raw pointers or custom per-call allocators.
- **`comptime` power:** Generating specialized data structures, serialization, and compile-time reflection without a macro preprocessor is a superpower Rain intentionally omits to keep compilation simple and bounded.
- **C/C++ drop-in cross-compilation:** `zig cc` and direct C header imports make Zig uniquely practical for mixed C/C++ codebases and cross-compiling Linux/macOS/Windows/Wasm from one machine. Rain requires an external `clang` and currently targets macOS Apple Silicon and Linux.
- **Ecosystem & adoption:** Major real-world systems (TigerBeetle, Ghostty, Bun's core) already run on Zig in production.
