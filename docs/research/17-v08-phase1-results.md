# Rain v0.8a (Phase 1) Results & Measurements

This report records the verified engineering outcomes and head-to-head measurements for **Phase 1 (`v0.8a`)** of the [Rain v0.8 macro roadmap](16-v08-architecture-plan.md). All benchmarks were executed on the same Linux x86-64 host (8 vCPUs, Linux 6.12.115, Clang 18.1.3 `-O3 -flto=thin`, OpenSSL 3.0.13) before and after Phase 1 edits.

---

## 1. M:N Fiber Scheduler Overhaul (`src/emit_fiber.c`, `formal/tla/`)

### Structural Bottlenecks Removed
- **`O(1)` FD-indexed watch table (`Rain_FdSlot`):** Replaced linear `worker->watches[]` and linear `worker->waiting` FD scans with per-worker FD-indexed intrusive doubly-linked reader/writer lists (`rain_fiber_fd_add`, `rain_fiber_fd_del`, `rain_fiber_wake_fd`).
- **Binary min-heap timers (`rain_timer_*`):** Replaced `O(F)` timer scans with an `O(1)` earliest-deadline / `O(k log F)` expiration binary min-heap for both `clock_sleep_ms` and timed-FD waits.
- **Batched reactor polling:** `rain_worker_main` dispatches ready fibers without burning an `epoll_wait`/`kevent` syscall per switch, polling non-blockingly every `RAIN_FIBER_IO_BUDGET = 32` fiber steps with 128-event batches.
- **Targeted wakeups & N-core work-stealing:** Replaced all-worker pipe broadcasts with targeted single idle-worker wakeups (`atomic_exchange` Dekker protocol) on submission, per-worker `cown_wait_count`/`join_wait_count`-gated wakeups on cown version bumps and nested joins, and dynamic `1..64` CPU-scaled workers stealing unstarted fibers across per-worker `steal_ready` queues while keeping active C-stack fibers and FD registrations pinned to their owning reactor worker.
- **Chunked dynamic fiber slab & removal of sync-inline deadlock fallback:** Deleted the fixed `g_rain_fiber_pool[4096]` static BSS array and the dangerous inline execution fallback at capacity; fibers allocate in 256-slot chunks up to 65,536 simultaneous live fibers and tear down with 0 bytes leaked in `rain_workers_shutdown` (verified under ASan + `RAIN_CHECK_LEAKS=1`).
- **High-concurrency socket listen backlog (`src/emit_sys.c`, `src/emit_v06.c`):** Raised native TCP and Unix listener backlogs from `64` to `SOMAXCONN` (`>= 1024`), eliminating Linux loopback `ListenOverflows` under multi-thousand connection bursts.

### Static Binary BSS Comparison (`--release`, Linux x86-64)

| Binary | v0.7 BSS | v0.8a BSS | Reduction |
| --- | ---: | ---: | ---: |
| `examples/v07a_mn_fibers.rain` | 2,967,320 B (2.83 MiB) | 146,536 B (143.1 KiB) | **20.2× smaller** |
| `examples/workloads/edge_proxy.rain` | 3,103,168 B (2.96 MiB) | 282,544 B (275.9 KiB) | **11.0× smaller** |
| 10,000-fiber Cown/Timer binary (`pr8_phase1`) | N/A (capped at 4,096) | 15,448 B (15.1 KiB) | **>190× vs v0.7** |

### 5,000 Simultaneous Live Loopback Connections & 10,000 Live Fibers

Measured over 5 runs holding **5,000 simultaneous live IPv4 loopback sockets** open at a `Cown` accept barrier (`NOFILE=16384`), then echoing 1 byte on every connection (Linux x86-64, 8 vCPUs, `--release`):

| Metric | v0.7 (`1,050` conns, 4 workers) | v0.8a (`5,000` conns, 8 workers) |
| --- | ---: | ---: |
| Simultaneous live connections | 1,050 (hard ceiling 4,096) | **5,000** (10,000+ fibers verified) |
| Median throughput (connect + echo) | 2,947 conn/s | **7,781.9 conn/s** (range 7,110–7,928) |
| Median accept / echo phase | — | 0.407 s / 0.236 s (0.643 s total) |
| Median peak RSS (`VmHWM`) | 6,672 KiB (6.35 KiB/conn) | **47,756 KiB** (9.55 KiB/conn) |
| OS threads at accept barrier | 5 (1 main + 4 workers) | **9** (1 main + 8 workers) |
| Server binary `.bss` | 2,967,320 B | **146,544 B** |

In addition, `tests/pr8_phase1.py` verifies **10,000 simultaneous live fibers** parked together on a `Cown` gate with timers under ASan (`detect_stack_use_after_return=1`), UBSan (`halt_on_error=1`), and `RAIN_CHECK_LEAKS=1` (0 leaks), plus **2,000 simultaneous live fibers** under TSan (0 data races).

### TLA+ TLC Model Verification (`formal/tla/RainFiberScheduler.tla`)
- Updated `RainFiberScheduler.tla` to model per-worker `stealQ`, `PopLocal` + `Steal`, the `CheckEmpty -> EnterIdle -> CheckIdleOrSleep` Dekker preemption window, targeted `NotifyCowns`, split `DrainDoorbell -> RecheckWaiters`, and scope join barrier.
- **TLC result:** **245,355 states generated, 82,062 distinct states found, 0 errors, 0 warnings, 0 deadlocks, 0 lost wakeups, 0 orphan fibers**, liveness `<>Done` proved.
- **Dual negative ablations in `formal/tla/check_tla.py`:**
  1. Dropped post-drain waiter recheck -> caught by TLC.
  2. Dropped Dekker `TotalQueued > 0` idle recheck (missed steal / lost submit wakeup) -> caught by TLC.

---

## 2. Non-Blocking Async DNS (`src/emit_v06.c`)

- Inside active fibers (`rain_fiber_active()`), `rain_dns_resolve` (and non-numeric `rain_tcp_connect`) offload blocking `getaddrinfo` to a 4-thread helper pool (`RAIN_DNS_WORKERS = 4`), waiting on a non-blocking `FD_CLOEXEC` completion pipe via `rain_fiber_wait_fd` with `atexit` join teardown and zero heap allocation per lookup.
- Exact synchronous behavior is preserved outside fibers and under VOPR (`sim_dns_register`).
- Verified in `tests/pr8_phase1.py` with 24 concurrent `dns_resolve("localhost")` + 8 concurrent `dns_resolve("nonexistent.rain.invalid")` + 32 concurrent loopback TCP echo fibers completing simultaneously under ASan/UBSan + `RAIN_CHECK_LEAKS=1`, TSan (0 races), and 20 fault-injected VOPR seeds.

---

## 3. Audited `inout ByteBuf` FFI & OpenSSL 3 TLS 1.3 Kit Overhaul

- Extended `check_ffi_extern_sig` (`R502`) and C17 FFI lowering (`src/emit_c.c`) to permit `inout ByteBuf` in `extern fn ... with Ffi`, passing `(uint8_t *dst, uint32_t cap, uint32_t *out_len)` pointing to `buf->data + buf->len` (`cap = buf->cap - buf->len`), preserving `MXCSR`/`FPCR` save/restore, and enforcing `if (*out_len > cap) abort()` in both dev and release builds before advancing `buf->len`.
- Rewrote `examples/tls_kit/rain_tls_shim.c`, `examples/tls_kit/tls.rain`, and `examples/tls_kit/rain.ffi.json` to use bulk `rain_tls_native_read_plain` and `rain_tls_native_drain_wire`, deleting `rain_tls_native_pop`, the 7-byte `Int` packing loop (~150k global mutex lock/unlocks per MiB), and the 16 KiB per-connection staging buffer `TlsNative.received`.

### 16 MiB Loopback TLS 1.3 Bulk Transfer (Before vs. After, `--release`)

Measured transferring 16,777,216 bytes over a single loopback OpenSSL 3 TLS 1.3 connection (`handle Net with IoUring`, 16 KiB chunks, 5–7 runs):

| TLS Kit Version | Samples (ms) | Median Time | Throughput | Speedup |
| --- | --- | ---: | ---: | ---: |
| v0.7 (7-byte `Int` packing `rain_tls_native_pop`) | 223, 268, 196, 226, 228 | 226 ms | 70.80 MiB/s | 1.0× |
| **v0.8a (bulk `inout ByteBuf` FFI)** | 15, 11, 13, 16, 12, 13, 25 | **13 ms** | **1,230.77 MiB/s** | **17.4×** |

All existing `tests/pr7_ffi.py` and `tests/pr7_tls.py` security gates pass unchanged (constructor auditing, SHA-256 tamper rejection, `MXCSR`/`FPCR` tamper rejection, TLS 1.2 rejection, 1-byte dribble test), and `tests/pr8_phase1.py` verifies `inout ByteBuf` positive execution, `R502`/`R107` static rejection, and `*out_len > cap` `abort()` enforcement in both `--sanitize` and `--release`.

---

## 4. HTTP/1.1 Keep-Alive over TLS 1.3 (`examples/workloads/edge_proxy.rain`)

- Upgraded `edge_proxy.rain` to support persistent HTTP/1.1 keep-alive (up to 64 requests/connection, pipelined buffer shifting, per-request metrics, connection cap raised to 10,000) while switching active connections cleanly to `Connection: close` on `SIGTERM`/`SIGINT` drain.
- **1,050 simultaneous live TLS 1.3 connections (`tests/pr7_edge.py --mode bench`, `--release`):**
  - **1,193.6 end-to-end connections/s** (v0.7: 1,178.5), **6,227.3 responses/s** (v0.7: 5,528.8), **59,412 KiB peak RSS** (v0.7: 75,644 KiB — **-16.2 MiB / -21.5% RSS**), **282,544 B BSS** (v0.7: 3,103,168 B).
  - Passed natively under ASan/UBSan + `RAIN_CHECK_LEAKS=1` and TSan (0 data races).
- **Persistent TLS 1.3 HTTP/1.1 keep-alive benchmark (16 TLS 1.3 connections × 64 requests = 1,024 requests, `--release`):**
  - Completed in **0.132 s -> 7,741.8 req/s** (**6.5×** per-request TLS handshake rate), `p50 = 2 ms`, `p99 = 4 ms`, `started == finished == 16`, `forwarded == 1,024`.
- **5,000-seed VOPR verification (`tests/pr7_edge.py --mode vopr --seeds 5000`):**
  - **5,000/5,000 seeds passed** (**497,757 events observed, 74,444 faults injected** across `net,files,clock,oom,sched,crash` at rate 15, exercising multi-request TLS keep-alive, auth, smuggling rejection, rate limiting, WAL crash recovery, and `SIGTERM` drain with 0 deadlocks and 0 leaks).
