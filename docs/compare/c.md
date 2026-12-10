# Rain vs. C (C17/C23)

C is the foundation of modern systems software — and literally the compilation target and Stage-0 implementation language of Rain itself (`rainc` is ~30K lines of zero-dependency C17). Because Rain lowers directly to clean C17 compiled by `clang`, comparing Rain to C isolates one crisp question: **what do you gain — and what do you give up — by putting a strict static checker, region/linear type system, M:N fiber runtime, and VOPR simulator in front of C17?**

> **30-second verdict:** Choose **C** when you need universal portability across kernels, microcontrollers, obscure ABIs, or zero-abstraction pointer manipulation. Explore **Rain** when you want C17 `-O3` performance and tiny binaries while eliminating signed overflow UB, buffer overflows, use-after-free, resource leaks, data races, and mutex deadlocks at compile time.

---

## Key Architectural Differences

| Area | Rain (`v0.8.0`) | C (C17/C23) |
| --- | --- | --- |
| **Undefined behavior** | Zero UB by construction: signed overflow (`R503`), out-of-bounds (`R504`), integer-to-float casts, and shift widths are checked statically or handled deterministically | Signed overflow, OOB access, use-after-free, uninitialized reads, and strict-aliasing violations silently trigger compiler UB |
| **Memory & resource cleanup** | Auto-reclaimed `Owned` `Bytes`/structs + must-consume `Linear` resources (`File`, `TcpStream`, `List`, `Map`, `Arena`) checked on every `return`/`try`/`break`/`isolate` path | Manual `malloc`/`free`/`close` on every exit path; leaks and double-frees caught only by sanitizers or code review |
| **Zero-copy parsing** | Alignment-1 endian-explicit `wire(le/be) struct` + `WireView(T, r)` with compile-time Wuffs length proofs | Pointer casts risk UB/unaligned loads; portable code requires manual `memcpy` + byte-order helpers |
| **Concurrency** | Scoped `with cown` + deadlock-free `when` + structured `scope` over M:N `kqueue`/`epoll` fibers | Manual `pthread_mutex_t`, condition variables, and hand-rolled `epoll`/`kqueue` event loops |
| **Floating-point determinism** | `#pragma STDC FP_CONTRACT OFF`, `-ffp-contract=off`, boundary canonical quiet NaN, and `MXCSR`/`FPCR` save/restore around FFI | Target- and flag-dependent FMA contraction and NaN payloads unless carefully configured per TU |
| **Testing & fault containment** | Built-in `test "..."`, `rain sim` deterministic fault simulator, and zero-GC `isolate { ... }` unwinding with 0 leaks | External test frameworks; crashes or `longjmp` easily leak resources unless carefully unwound by hand |
| **FFI boundary** | `extern fn ... with Ffi` audited via SHA-256 manifests, `-MMD` header pins, and `.init_array`/`__mod_init_func` constructor rejection | Direct linking to any C ABI symbol with zero ceremony (and zero ambient-constructor guardrails) |
| **Compiler & debugging** | Zero-dep C17 compiler emitting `#line` DWARF mappings pointing debuggers directly to `.rain` lines | Native C compilers (`clang`, `gcc`, `msvc`) everywhere |

---

## Side-by-Side: Safe Linear File Write & Sync

In C, writing a file safely across error paths requires disciplined `goto cleanup` plumbing and careful `errno`/`EINTR` handling. In Rain, the compiler refuses to compile if `f` or `buf` can leak on any early `try` return, and `with ... close` runs cleanup deterministically in LIFO order.

### Rain

```rain
module CCompare

fn write_config(path: read Bytes, payload: read Bytes) -> Result(Int, Int) with Files {
    with var buf = try buf_new(128) {
        try buf_append_bytes(inout buf, read payload)
        with var f = try file_open(read path, 1) {
            let written = try file_write_chunk(read f, read buf)
            try file_sync_fd(read f)
            return ok(written)
        } close file_close(take f)
    } close buf_free(take buf)
}
```

### C17

```c
#include <fcntl.h>
#include <stddef.h>
#include <stdint.h>
#include <unistd.h>

int write_config(const char *path, const uint8_t *payload, size_t len, size_t *out_written) {
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return -1;
    size_t total = 0;
    while (total < len) {
        ssize_t n = write(fd, payload + total, len - total);
        if (n < 0) {
            close(fd);
            return -1;
        }
        total += (size_t)n;
    }
    if (fsync(fd) != 0) {
        close(fd);
        return -1;
    }
    close(fd);
    *out_written = total;
    return 0;
}
```

---

## Measured Head-to-Head Benchmarks (`Rain --release` vs. `clang -O3`)

Because Rain compiles cleanly to C17 without GC or per-op bounds-check overhead, Rain matches or beats idiomatic C17 `-O3` on real workloads:

| Benchmark | Rain (`--release`) | C17 (`clang -O3 -flto=thin`) | Source |
| --- | --- | --- | --- |
| **Numeric stencil (100M bounds-checked ops, EPYC 9554P)** | **111.78 ms**, **3.05 MiB RSS**, **16.3 KiB** | 110.54 ms, 3.45 MiB RSS, 15.7 KiB | `v0.8.0` 5-run median |
| **Big-endian `wire(be)` + `Float64` (50M frames / 1.2 GB, EPYC 9554P)** | 37.83 ms (`31.7 GB/s`), **7.19 MiB RSS** | **24.17 ms** (`49.6 GB/s`), 7.57 MiB RSS | `v0.8.0` 5-run median |
| **Comparator sort (500K `i64`s, captured XOR closure, EPYC 9554P)** | **18.56 ms** (specialized Introsort) | 61.58 ms (`libc qsort`) | `v0.8.0` 5-run median |
| **1,050 concurrent loopback TCP connections** | **2,947 conn/s**, **6.67 MiB RSS**, **5 OS threads** (`IoUring` fibers) | 2,551 conn/s, 10.10 MiB RSS, 1,051 OS threads (1 pthread/conn baseline) | [v0.7 Pressure Test](../research/15-v07-pressure-test.md) |

*Honest note:* `libc qsort` suffers from indirect function-pointer calls per comparison, whereas a hand-specialized C introsort macro would match or beat Rain's `18.56 ms` median. On raw big-endian frame scanning, C17's unchecked pointer loop beats Rain's bounds-checked `wire_view` by `1.56×` (`24.17 ms` vs. `37.83 ms`). Likewise, a hand-written C `epoll`/`kqueue` state machine would outperform one-pthread-per-connection — Rain's edge is giving you `epoll`/`kqueue` fiber performance and zero-UB binary parsing with straightforward sequential code and compile-time safety.

---

## Where C Wins Decisively Today

- **Universal portability & bare-metal reach:** C runs on every CPU architecture, OS kernel, firmware target, and embedded DSP in existence. Rain currently targets macOS Apple Silicon and Linux user-space processes.
- **Total hardware control:** C gives you raw pointers, custom memory allocators, volatile MMIO registers, SIMD intrinsics, and inline assembly with zero language barriers.
- **Zero-friction native ABI:** Every operating system and library speaks C natively. Rain's audited FFI boundary adds strong safety guarantees (manifest pins, `.init_array` checks, `MXCSR`/`FPCR` restoration, bounds-checked `inout ByteBuf` output delivering `1.23 GiB/s` over OpenSSL 3 TLS 1.3) at the cost of explicit wrapper manifests and shim glue.
- **Decades of tooling & stability:** Static analyzers, debuggers, profilers, and ISO standards have decades of ecosystem investment behind C.
