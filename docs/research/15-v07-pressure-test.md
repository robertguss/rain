# Rain v0.7 pressure tests

This report records measurements for the [v0.7 architecture plan](14-v07-architecture-plan.md).

## Scoped fibers and TLS

- The Linux x86-64 [fiber example](../../examples/v07a_mn_fibers.rain) completed 220 native loopback connections under ASan, UBSan, leak checking, and TSan. Each handler closed its connection and waited on a Cown gate. The parent observed all 220 arrivals before releasing the gate and checked that every handler finished. Fifty VOPR seeds observed 38,985 events and injected 5,985 faults.
- The same guarded stack implementation passed standalone x86-64 switch, reuse, and ASan use-after-return tests. Native AArch64 execution (guarded stack switches, M:N fibers, OpenSSL 3 TLS 1.3, and the full verification suite) was verified on `macos-latest` (Apple Silicon) GitHub Actions CI in PR #6 (`ab0fd7c`).
- The native regressions cover Blocking socket operations inside an `IoUring` fiber scope, reads from streams accepted with a deadline, and a timed accept interrupted by repeated SIGHUP. In a Linux timing check, SIGHUP interrupts every 4 ms stretched a 40 ms accept to 287 ms before the timeout fix. The same check measured 41 ms after the fix. DNS lookups still use synchronous `getaddrinfo`.
- The [TLS regression](../../tests/pr7_tls.py) verified a real TLS 1.3 HTTPS exchange, TLS close notification, DNS and IP certificate identities, and SIGINT/SIGTERM drain under ASan, UBSan, and leak checking. It rejected an incorrect name, an untrusted CA, and a mismatched key. Fifty MockTls/Signal VOPR seeds injected 85 faults.
- KernelCheck locked 34 theorem signatures and 161 definitions (all 31 pre-v0.7 theorems and 128 pre-v0.7 definitions byte-identical to `main`). Fourteen tamper tests rejected weakened signatures, `sorry`, core definition mutation, leaking SSO overwrite/unwind, premature scope join, altered closure captures, dropped signal-pipe notification, dropped multi-signal re-ring, unguarded `pollEmpty`, `namespace Decoy` indented shadowing, notation/macro spoofing, `#eval`, and compound attributes. TLC checked 247 distinct states in the Cown model and 13,899 in the multi-round split-drain/recheck fiber model (with automated negative ablation catching a dropped post-drain recheck). The existing Stage-1 bootstrap yielded identical Stage-2 and Stage-3 outputs (`df6fefb45f819fc1…`).

## Benchmark 4. Comparator sorting

The [benchmark program](../../examples/v07b_closure_spec.rain) sorts 200,000 signed 64-bit values using a captured XOR mask and measures the sort after allocation and population. All five variants returned the order-sensitive checksum `8555713254214323752`. The v0.6 runtime was built from `212f41d`. The v0.7 fallback was built before the specialization was applied. The C and Rust harnesses use the same sequence, signed XOR ordering, and post-sort checksum.

Linux x86-64 on an AMD EPYC 9554P VM, pinned to one logical CPU. Runs were interleaved in a seeded order, with two warm-up rounds excluded and eleven samples per variant. Clang 18.1.3 used `-O3 -flto=thin` and Rust 1.100.0 used `-O`. Rain times have millisecond resolution.

| Variant | Median | Range |
| --- | ---: | ---: |
| Rain v0.6 | 24 ms | 14–43 ms |
| Rain v0.7 fallback | 26 ms | 13–118 ms |
| Rain v0.7 specialized | 17 ms | 13–47 ms |
| C17 `qsort` | 35.56 ms | 22.33–83.60 ms |
| Rust `sort_unstable_by` | 5.70 ms | 2.92–9.03 ms |

The specialized generated C calls the lifted comparator directly. The [compiler regression](../../tests/pr7_closure.py) verifies this on `Sort.sort_by` and exercises the fallback with dynamic arguments and when the 64-site module limit is reached. Clang already devirtualized the v0.6 comparator in the optimized single-site benchmark. The initial run left the 4–6 ms target open.

A second run pinned to logical CPU 5 used the same binaries and checksum with 20 interleaved samples and two warm-up rounds. Its tighter ranges showed no speedup from direct calls in this benchmark. Hoisting redundant bounds guards while retaining the same comparator calls also gave a 13 ms median (12–15 ms). The guard experiment stayed out of the implementation.

| Variant | Confirmation median | Range |
| --- | ---: | ---: |
| Rain v0.6 | 12 ms | 12–13 ms |
| Rain v0.7 fallback | 12 ms | 12–14 ms |
| Rain v0.7 specialized | 13 ms | 12–13 ms |
| C17 `qsort` | 22.05 ms | 21.78–22.97 ms |
| Rust `sort_unstable_by` | 2.89 ms | 2.86–3.41 ms |

Full LTO and profile-guided ThinLTO also measured 12 ms medians, matching their ThinLTO control over 20 interleaved samples. The profile was trained at four other input sizes. All three binaries produced the same 200,000-element checksum.

With the approved partition change, `Sort.sort_by` holds the median-of-three pivot at the end of the range and scans once for smaller elements. The loop selects a swap index from each comparison. When no element sorts before the pivot, a second scan groups equal keys so all-equal input finishes after that partition. Introsort keeps its depth limit and heapsort fallback. The new partition can change the number and order of observable comparator calls.

The final release build met the 4–6 ms target at a **6 ms median**. The same seeded input, checksum, portable Clang release flags, and CPU 5 pinning were used for 24 interleaved samples after three warm-up rounds. All five binaries matched the 200,000-element checksum.

| Variant | Final median | Range |
| --- | ---: | ---: |
| Rain v0.6 | 12 ms | 12–13 ms |
| Rain v0.7 specialized with the previous partition | 12 ms | 12–13 ms |
| Rain v0.7 specialized with the new partition | 6 ms | 6–7 ms |
| C17 `qsort` | 21.82 ms | 21.73–24.27 ms |
| Rust `sort_unstable_by` | 2.86 ms | 2.84–5.28 ms |

The sanitizer tests checked descending output for shuffled, sorted, reversed, duplicate-heavy, and all-equal inputs, and sorted heap-backed records through the closure fallback. The 1,048,576-element sanitizer run matched the previous partition's checksum. A separate ASan/UBSan comparison across 294 cases checked that specialized and forwarded calls to the new sorter agreed on callback count, an order-sensitive comparison trace, and output.

## Benchmark 5. 1,050 concurrent loopback connections

Each server accepted 1,050 IPv4 loopback clients and waited for one byte from each. The driver connected in batches of 32, waited for acceptance after every batch, and held every socket open until the server acknowledged the last accept. Each server echoed all 1,050 bytes. Throughput includes the connect and echo phases. GNU `time` measured server peak RSS, and `/proc` supplied the thread count at the accept barrier. Results are medians over five runs on the same Linux VM.

| Implementation | Connections/s | Peak RSS | OS threads at barrier |
| --- | ---: | ---: | ---: |
| Rain `IoUring` fibers | 2,947 | 6,672 KiB | 5 |
| C17, one pthread per connection | 2,551 | 10,096 KiB | 1,051 |
| Rust, one OS thread per connection | 1,966 | 12,140 KiB | 1,051 |

The first Rain run peaked at 15,328 KiB. The runtime was allocating an isolate cleanup table in every connection fiber even when the program never entered an `isolate`. Creating that table only on entering an isolate reduced median peak RSS to 6,672 KiB. The [spawn regression](../../tests/pr7_spawn.py) exercises heap cleanup when an actual fiber traps inside `isolate`.

The [edge proxy stress test](../../tests/pr7_edge.py) held 1,050 live TLS 1.3 connections before sending any requests. It delivered `SIGTERM`, sent the requests, and checked that all 1,050 were forwarded and drained. On the Linux release build, it measured 1,178.5 end-to-end connections/s, 1,497.8 handshakes/s, 5,528.8 responses/s, and 75,644 KiB peak RSS. The proxy's p50 and p99 connection latencies were 446 ms and 710 ms. The same live concurrency and drain test passed under TSan.

The proxy passed 5,000/5,000 VOPR seeds under ASan, UBSan, and leak checking. Eight simulation workers observed 343,193 events and injected 51,314 faults across `net,files,clock,oom,sched,crash` at rate 15. Its rate limit uses a process-wide fixed window. Each connection serves one request, and the latency percentiles use the first 2,048 samples.

## Blind v0.7 agent trial

A fresh agent used only `docs/REFERENCE.md` and the CLI to write a new local workload. It passed two native ASan/UBSan tests covering dynamic ownership transfer, guarded fibers, named and inline comparators, URL extraction, canonical Base64, structured JSON, and mock signals. It also built a separate single-byte MockTLS echo. Each workload passed 25 deterministic schedules with the fault mask set to zero. Across those runs the core workload observed 625 events and the TLS echo observed 125. Fault injection in these scratch workloads exposed unhandled allocation and connect failures.

The negative test rejected a parent read after `spawn [take work]` with `R206`. The old hint suggested changing the already-invalid read to another passing mode. The updated hint directs the user to a live binding or to borrow before the transfer. The trial also exposed generic missing-effect diagnostics and ambiguity around MockTLS activation. Call diagnostics now name the missing effects, and the reference gives the `AuditedFfi` handler, empty PEM placeholders, the simulator command, and the supported LSP completion and symbol-search operations.
