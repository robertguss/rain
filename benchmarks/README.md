# Rain Benchmarks

Single-command, reproducible benchmark harness compiling all binaries into temporary directories and `$RAIN_CACHE_DIR` (`0` bytes of repository build artifacts). See [`docs/BENCHMARKS.md`](../docs/BENCHMARKS.md) for full isolated-VM 6-language results and methodology.

## Run

```bash
# Standard reproducible suite (compiler latency/RSS, Rain vs C17 -O3 Wuffs loop, Map churn, Sort.sort_by)
python3 -B benchmarks/run_benchmarks.py

# Machine-readable JSON output
python3 -B benchmarks/run_benchmarks.py --json

# Fast CI smoke mode (verified by tests/pr12_phase2_rigor.py)
python3 -B benchmarks/run_benchmarks.py --smoke --json

# Include full 1,050-connection native OpenSSL 3 TLS 1.3 edge_proxy stress benchmark
python3 -B benchmarks/run_benchmarks.py --include-edge

# Head-to-head Rain vs C17 vs C++20 vs Rust (+ serde/tokio) vs Zig vs Go (interleaved medians, verified checksums)
python3 -B benchmarks/compare_langs.py --runs 7
```

## What Each Benchmark Measures

- **`compiler_check_fibonacci` / `compiler_check_edge_proxy`**: `rainc check --json` median wall time, true standalone peak RSS (KiB), and minor page faults via a minimal C17 `fork`/`execv`/`wait4` helper (avoiding Linux Python-parent RSS inheritance).
- **`wuffs_bounds_checksum`**: `100,000,000`-iteration data-dependent Wuffs-proved slice-indexing loop (`(acc ^ i) & 4095` over a runtime-initialized 4 KiB buffer, `iters` passed via `argv[1]` to prevent constant folding, timed in-process via monotonic clock) compiled with `rain build --release` versus an equivalent C17 `-O3` baseline built with the same `clang` compiler, verifying identical checksums.
- **`hashmap_churn`**: Robin Hood `Map` benchmark (`tests/v09/hashmap.rain`, exact checksum `1777780`).
- **`sort_by_closure`**: Generic closure-specialized `Sort.sort_by` benchmark (`examples/v07b_closure_spec.rain`, exact checksum `93217112692345238` at `500,000` elements).
- **`edge_proxy_tls`** *(opt-in via `--include-edge`)*: 1,050 concurrent TLS 1.3 connections through `examples/workloads/edge_proxy.rain` (`tests/pr7_edge.py --mode bench`).
