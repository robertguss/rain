# Rain Benchmarks

Single-command, reproducible benchmark harnesses compiling all binaries into temporary directories and `$RAIN_CACHE_DIR` (`0` bytes of repository build artifacts). See [`docs/BENCHMARKS.md`](../docs/BENCHMARKS.md) for full isolated-VM 7-language results, symmetric ISA flags, and methodology.

## Run

```bash
# Standard reproducible Rain-only suite (compiler latency/RSS, Wuffs loop, Map churn, Sort.sort_by)
python3 -B benchmarks/run_benchmarks.py

# Machine-readable JSON output
python3 -B benchmarks/run_benchmarks.py --json

# Fast CI smoke mode (verified by tests/pr12_phase2_rigor.py)
python3 -B benchmarks/run_benchmarks.py --smoke --json

# Include full 1,050-connection native OpenSSL 3 TLS 1.3 edge_proxy stress benchmark
python3 -B benchmarks/run_benchmarks.py --include-edge

# Head-to-head 7-language suite: Rain vs C17, C++20, Rust (+ serde/tokio), Zig, Go, Blood
# Tier 1: symmetric portable x86-64 (default)
python3 -B benchmarks/compare_langs.py --isa generic --runs 7

# Tier 2: symmetric matched x86-64-v3
python3 -B benchmarks/compare_langs.py --isa v3 --runs 7

# Developer Experience suite: fresh 1-line edit check, dev/release build, no-op rebuild, stripped binary size
python3 -B benchmarks/compare_langs.py --dx --runs 5

# Machine-readable JSON output (or skip Cargo/Blood when offline/uninstalled)
python3 -B benchmarks/compare_langs.py --isa generic --runs 7 --json --no-cargo --no-blood
```

## What Each Suite Measures

### `compare_langs.py` (7-Language Interleaved Suite)

- **`tcp_conc_echo_50k` / `tcp_fanout_500c`**: `100c × 500` and `500c × 100` concurrent loopback TCP echo round-trips (`50,000` RTTs, `checksum = 800000`, `p50`/`p99` client latency, `TCP_NODELAY=1`).
- **`wuffs_bounds_100m`**: `100,000,000`-iteration data-dependent slice-indexing loop (`checksum = -5298199156239214167`).
- **`http_parse_200k`**: `200,000` zero-copy HTTP/1.1 request parses over a 16-request `GET`/`POST` corpus (`checksum = -6231256208927589821`).
- **`json_roundtrip_100k`**: `100` rounds × `1,000`-object typed struct decode, fold, and compact re-encode (`checksum = 6509132600`).
- **`hashmap_churn_200k`**: `200,000` string key-value inserts + `400,000` lookup-and-verify passes (`checksum = 3777780`).
- **`sort_2m`**: `2,000,000` LCG `int64` values sorted by custom XOR comparator (`checksum = 8751318037196822926`).
- **`mutex_storm_64t`**: `64` concurrent tasks × `20,000` contended critical sections (`1,280,000` updates, `checksum = 8019868315163855111`).
- **`--dx` (`dx_http_zero_dep` & `dx_json_typed`)**: Fresh 1-line edit `check`, `dev` build, `release` build, no-op check/release rebuild, and stripped binary size across all 7 toolchains.

### `run_benchmarks.py` (Rain Compiler & Microbench Regression Suite)

- **`compiler_check_fibonacci` / `compiler_check_edge_proxy`**: `rainc check --json` median wall time, standalone peak RSS (KiB), and minor page faults via a C17 `fork`/`execv`/`wait4` helper.
- **`wuffs_bounds_checksum`**: `100M`-iteration Wuffs-proved slice-indexing loop vs C17 `-O3`.
- **`hashmap_churn`**: `Map` benchmark (`tests/v09/hashmap.rain`, `checksum = 1777780`).
- **`sort_by_closure`**: Generic closure-specialized `Sort.sort_by` (`examples/v07b_closure_spec.rain`, `checksum = 93217112692345238` at `500,000` elements).
- **`edge_proxy_tls`** *(opt-in via `--include-edge`)*: 1,050 concurrent TLS 1.3 connections through `examples/workloads/edge_proxy.rain`.
