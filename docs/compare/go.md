# Rain vs. Go

Go won cloud and networking infrastructure by refusing to overcomplicate everyday engineering: fast compiles, readable syntax, built-in formatting, and lightweight uncolored concurrency (goroutines over an OS poller). Rain admires that exact ergonomics target — and asks whether you can keep fast builds and uncolored M:N fibers while eliminating garbage-collection pauses, data races, nil pointer panics, and ambient I/O.

> **30-second verdict:** Choose **Go** if you want a battle-tested server language with instant onboarding, a world-class standard library (`net/http`, `crypto/tls`), and rock-solid cross-compilation. Explore **Rain** if you want Go-like uncolored concurrency and quick edit-compile loops without GC latency spikes, runtime data races, or hidden global I/O.

---

## Key Architectural Differences

| Area | Rain (`v0.8.0`) | Go (`1.27+`) |
| --- | --- | --- |
| **Memory management** | Zero GC: 32B SSO `Bytes` + auto-dropped `Owned` structs + explicit linear cleanup (`with ... close`, `defer`) | Concurrent tracing garbage collector (low-latency, but still allocates, traces, and adds RSS overhead) |
| **Null & error safety** | No `null`/`nil` pointers; explicit `Result(T, E)` is `must_use`; functions omitting `with Panic` cannot panic or overflow | Zero-value `nil` pointers/interfaces/maps can panic at runtime; ignored `err` returns require linters |
| **Concurrency primitives** | Structured `scope { spawn ... }` over M:N `kqueue`/`epoll` fibers + deadlock-free `when` over scoped `cown`s | Unstructured `go fn()` goroutines + channels + `sync.Mutex` (leaked goroutines and deadlocks possible) |
| **Data race safety** | Rejected at compile time (`read`/`inout`/`take` aliasing + `spawn` capture checks) | Allowed by compiler; caught dynamically with `go test -race` |
| **Capability isolation** | Explicit effect clauses (`with Net, Files, Clock, Signal, Process, Ffi`) + lexical mocks (`handle Net with MockNet`) | Ambient `os`/`net`/`time` access anywhere; mocking requires manual interface plumbing |
| **Deterministic concurrency testing** | Built-in `rain sim` runs a single-token lockstep scheduler injecting TCP/UDP partitions, torn-write disk crashes, OOM, and shrinking failing seeds | Go 1.25 stabilized `testing/synctest` (isolated bubble with fake clock & durable blocking `Wait()`); network/disk/OOM fault injection and trace shrinking are up to the user |
| **Binary size & runtime** | Minimal static C17 runtime (`fibonacci.rain` `--release` is ~16 KB; fiber binaries carry a small bounded reactor) | Full Go runtime + GC + reflection metadata baked into every binary (~2–10+ MB typical) |
| **Compilation speed** | ~107 ms warm incremental builds via global LRU cache (`clang`) | Very fast native compiler (`go build`) with built-in incremental build cache |

---

## Side-by-Side: Scoped Concurrency & Capability-Gated I/O

In Go, spawning goroutines requires manual `sync.WaitGroup` bookkeeping, mutex discipline to avoid races, and interface wrappers if you want hermetic offline tests. In Rain, `scope` joins every fiber automatically, `when` eliminates lock races and deadlocks, and `handle Net with MockNet` swaps real sockets for deterministic simulation without changing application code.

### Rain

```rain
module GoCompare

struct Stats {
    hits: Int,
}

fn ping_once(port: Int, stats: Cown(Stats)) -> Result(Int, Int) with Net {
    with conn = try tcp_connect_local(port) {
        _ = try tcp_send(read conn, "ping")
        let reply = try tcp_recv(read conn)
        when (inout stats) {
            stats.hits = stats.hits +% 1
        }
        return ok(bytes_len(read reply))
    } close tcp_close_stream(take conn)
}

fn run_workers(port: Int) -> Int with Net {
    let s0 = Stats { hits: 0 }
    with cown stats = s0 {
        scope {
            for i in 0 .. 4 {
                spawn [port, stats] {
                    _ = ping_once(port, stats)
                }
            }
        }
        let total = when (read stats) {
            yield stats.hits
        }
        return total
    }
}
```

### Go

```go
package main

import (
	"net"
	"strconv"
	"sync"
)

type Stats struct {
	mu   sync.Mutex
	hits int
}

func pingOnce(port int, stats *Stats) (int, error) {
	conn, err := net.Dial("tcp", "127.0.0.1:"+strconv.Itoa(port))
	if err != nil {
		return 0, err
	}
	defer conn.Close()
	if _, err := conn.Write([]byte("ping")); err != nil {
		return 0, err
	}
	buf := make([]byte, 64)
	n, err := conn.Read(buf)
	if err != nil {
		return 0, err
	}
	stats.mu.Lock()
	stats.hits++
	stats.mu.Unlock()
	return n, nil
}

func runWorkers(port int) int {
	stats := &Stats{}
	var wg sync.WaitGroup
	for i := 0; i < 4; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			_, _ = pingOnce(port, stats)
		}()
	}
	wg.Wait()
	return stats.hits
}
```

---

## Testing Under Faults: `rain sim` vs. Go's `testing/synctest`

Go 1.25's `testing/synctest` was a major step forward for testing concurrent code: running a test inside `synctest.Test` virtualizes the `time` package and lets `synctest.Wait()` pause until every goroutine in the bubble is durably blocked.

Rain's `rain sim` starts from a broader premise inspired by FoundationDB and TigerBeetle's VOPR:

- **Single-token deterministic scheduling:** Every `scope`/`spawn` fiber and `when`/`retry` wake runs on one deterministic seed (`RAIN_SIM_SEED`) with instant deadlock detection (`rc=99`).
- **Built-in chaos across I/O layers:** One CLI flag (`--faults net,files,clock,oom,sched,crash`) injects TCP/UDP partitions, drops, timeouts, durable-vs-pending WAL torn writes on simulated power loss, and out-of-memory errors.
- **Automatic trace shrinking:** When a seed fails among 5,000 parallel runs, `--shrink` delta-debugs the 4,096-event fault bitmask down to a 1-minimal fault sequence and prints a single-command reproducer.

---

## Measured Head-to-Head Benchmarks (`v0.8.0`, Linux x86-64, AMD EPYC 9554P)

5-run median comparing **Rain `v0.8.0` `--release`** against **Go `1.27.4`** (`go build` with warmed stdlib cache), verified with bit-identical checksums:

| Benchmark | Rain (`--release`) | Go (`1.27.4`) | Notes |
| --- | --- | --- | --- |
| **Numeric stencil (100M ops)** | **111.78 ms**, **3.05 MiB RSS**, **16.3 KiB** | 111.58 ms, 3.44 MiB RSS, 2,296 KiB | Parity on speed; **141×** smaller binary |
| **Big-endian `wire(be)` + `Float64` (50M frames / 1.2 GB)** | **37.83 ms** (`31.7 GB/s`), **7.19 MiB RSS** | 45.11 ms (`26.6 GB/s`), 7.82 MiB RSS | Rain **1.19×** faster |
| **Comparator sort (500K `i64`s, XOR closure)** | **18.56 ms**, **5.19 MiB RSS** | 55.06 ms (`slices.SortFunc`), 6.08 MiB RSS | Rain **2.97×** faster (specialized closure) |
| **String HashMap (100K put + 200K get)** | 56.83 ms, 15.30 MiB RSS | **45.83 ms** (SwissTable), **14.07 MiB RSS** | Go **1.24×** faster |
| **1,000 simultaneous loopback TCP connections** | 269.64 ms, **6.40 MiB RSS**, **44.5 KiB** | **182.76 ms**, 8.72 MiB RSS, 3,339 KiB | Go **1.48×** faster; Rain **1.36×** less RAM & **75×** smaller binary |
| **Cold single-file release compile (3 common workloads avg)** | 423 ms | **133 ms** (warmed stdlib cache) | Go **3.18×** faster cold release compile |

---

## Where Go Wins Decisively Today

- **Ecosystem & standard library:** Go ships production-grade `net/http` (HTTP/1.1 + HTTP/2), pure-Go `crypto/tls`, `database/sql`, profiling (`pprof`), execution tracing, and a massive module ecosystem. Rain's `std/` currently has 12 focused modules and relies on an audited OpenSSL 3 FFI kit for TLS 1.3.
- **Runtime maturity:** Go's M:N scheduler has over a decade of production tuning across millions of concurrent goroutines, preemptive scheduling, and rich runtime profiling. Rain's v0.8 work-stealing scheduler (`O(1)` FD table, timer min-heap, non-blocking async DNS, `10,000+` verified live fibers, `5,000` live loopback connections at `7,782 conn/s`) is cooperative rather than preemptive and still pre-1.0.
- **Simplicity of mental model:** Go has almost no ownership rules to learn. Rain's `Free`/`Owned`/`Linear` taxonomy and Wuffs bounds proving catch far more bugs at compile time, but they demand more upfront precision from the author.
- **Cross-compilation & Windows support:** `GOOS=windows GOARCH=amd64 go build` works out of the box from any laptop. Rain currently targets macOS Apple Silicon and Linux.
