# Rain

**An experimental, pre-1.0 native systems programming language focused on compile-time memory safety, uncolored concurrency, explicit capabilities, and deterministic fault simulation.**

Rain compiles to C17 via a zero-dependency C17 compiler (`rainc`) and C17 runtime archive (`runtime/`), orchestrated by a native compiled Rain CLI (`cli/`, bootstrapped via POSIX `sh` + `clang` with zero Python dependency) into a single global cache (`~/.cache/rain`) with zero per-repository build artifacts.

**[Documentation Site](https://robertguss.github.io/rain/)** · **[Quickstart & Known Limits](docs/QUICKSTART.md)** · **[Agent Spec](docs/AGENT_SPEC.md)** · **[Language Reference](docs/REFERENCE.md)** · **[Charter](docs/CHARTER.md)** · **[Strategic Roadmap](docs/STRATEGIC_ROADMAP.md)** · **[TigerStyle](docs/STYLE.md)**

> **Status: Experimental Pre-1.0 Alpha (`0.14.0`, unbounded pre-1.0 SemVer — see [Charter §3](docs/CHARTER.md#3-versioning-policy)).** Ready for early external developer evaluation on macOS (Apple Silicon & Intel) and Linux (plus `wasm32-wasip1` / `wasm32-unknown-unknown` cross-compilation); syntax and `std/` APIs are not yet frozen for production (`1.0.0`). See **[Known Limits](docs/QUICKSTART.md#7-known-limits)** before evaluating.

---

## Install & Try in 60 Seconds

**Requirements:** `clang` and `ar` on macOS or Linux (zero Python required).

```bash
# Install via Homebrew (macOS & Linux)
brew install robertguss/tap/rain

# Verify and create your first project
rain version
rain new hello_rain && cd hello_rain
rain check && rain test --sanitize && rain run
rain doc std.Json
```

Prefer prebuilt tarballs (no Homebrew) or installing from source? See **[`docs/QUICKSTART.md`](docs/QUICKSTART.md#1-install-rain)**.

---

## What Rain Looks Like

```rain
module Demo

struct Account {
    balance: Int,
}

fn transfer(from: inout Account, to: inout Account, amount: Int) -> Result(Int, Int) {
    if amount <= 0 or from.balance < amount {
        return err(1)
    }
    from.balance = from.balance -% amount
    to.balance = to.balance +% amount
    return ok(amount)
}

fn main() -> Int {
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
            when (read alice, read bob) {
                print_int(alice.balance)
                print_int(bob.balance)
            }
        }
    }
    return 0
}
```

Two concurrent tasks acquire `(alice, bob)` and `(bob, alice)` in opposite orders. `when` sorts cown addresses into canonical lock order at runtime (paired with static nested-`when` checks), `scope` joins every spawned task before exit, and `with cown` tears down both stack-framed cowns deterministically before printing `85` and `65`.

---

## Benchmarks: Rain vs. C17, C++20, Rust, Zig, Go & Blood

Rain commit `6217741` was measured on a fresh, dedicated **8-vCPU AMD EPYC 9554P** Linux VM (`Ubuntu 24.04.5`, 15 GiB RAM, **7 interleaved runs**, **sub-ms monotonic clocks**, **identical verified 64-bit checksums** across every language). To avoid ISA bias, every compiler is tested symmetrically on **portable `x86-64`** (Tier 1, default below) and **matched `x86-64-v3`** (Tier 2). Full methodology, Sprint 1 → Sprint 2 deltas, IQRs, peak RSS, and raw reproduction steps live in **[`docs/BENCHMARKS.md`](docs/BENCHMARKS.md)**.

| Workload | **Rain `0.14.0`** *(generic / v3)* | Fastest Rival *(generic / v3)* | Key Comparisons *(generic)* | Rain Bin |
| --- | ---: | ---: | --- | ---: |
| **Typed JSON Round-Trip** *(100K structs)* | **7.58 ms** / **7.57 ms** | Blood `9.95 / 10.9 ms` | Rust `serde_json` `18.2`, Zig `37.4`, Go `65.1 ms` *(0 deps)* | `38.3 KB` |
| **Concurrent TCP Echo** *(100c × 500 RTTs)* | **91.4 ms** / **109.2 ms** | Rust thr `118.5` / Go `124.2 ms` | Go `119.6`, Rust `tokio` `140.3`, Blood `Pool` `183.6 ms` | `50.3 KB` |
| **TCP 500-Conn Fan-Out** *(500c × 100 RTTs)* | **107.4 ms** / **101.0 ms** | Rust `tokio` `121.3 / 126.2 ms` | Go `132.6 ms` (`11.4 MB` RSS), Blood `Pool` `timeout >15s` | `50.3 KB` |
| **HashMap Churn** *(200K put + 400K get)* | 42.0 ms *(min 35.3)* / **38.0 ms** | **Blood `36.6`** / Blood `45.6 ms` | Zig `47.0`, Go `47.1`, C17 `64.1`, C++20 `78.0`, Rust `107.3 ms` | `25.4 KB` |
| **HTTP/1.1 Request Parse** *(200K parses)* | 24.4 ms / 24.5 ms *(RFC 9112)* | **C++20 `14.9 / 15.6 ms`** | Go `33.2`, C17 `33.8`, Zig `34.7`, Rust `39.9`, Blood `43.9 ms` | `28.4 KB` |
| **Bounds-Checked Loop** *(100M safe iters)* | 221.0 ms / 249.4 ms | Zig Safe `218.6` / C++20 `232.5 ms` | C++20 `219.5`, Blood `220.9`, C17 `221.3`, Rust `222.7`, Go `249.7 ms` | `17.2 KB` |
| **Custom-Comparator Sort** *(2M int64s)* | 47.7 ms / 54.1 ms | **Rust `34.0 / 37.5 ms`** | Blood `58.2` (`46.1 v3`), Zig `116.2`, C++20 `131.5`, Go `238.7`, C17 `254.9 ms` | `22.3 KB` |
| **64-Task Contended Sync** *(1.28M locks)* | 68.8 ms *(pth)* / 77.1 ms *(Ev)* | **Zig `11.0 / 27.5 ms`** | Go `44.7`, C17 `57.8`, C++20 `59.9`, Blood `63.2`, Rust `69.3 ms` | `34.6 KB` |
| **Warm Edit-Check (`--dx`)** *(1-line edit)* | **4.80–5.41 ms** *(`rain check`)* | Rust/C17 `28.1 ms` | Cargo `48.7`, Go `51.8–52.5`, Blood `70.1–70.3`, Zig `270–278 ms` | `2.1 ms` no-op |

- **Where Rain wins:** #1 in both ISA tiers on typed JSON (`7.58 / 7.57 ms`, `24%` faster than Blood `0.0.23` and `2.4×` faster than Rust `serde_json` with zero external crates) and concurrent M:N TCP networking (`91.4 / 107.4 ms` generic, `109.2 / 101.0 ms` v3), #1 on `v3` HashMap churn (`38.0 ms`), #2 overall (and #1 among Go/C17/Zig/Rust/Blood) on RFC 9112 smuggling-hardened HTTP/1.1 parsing (`24.4 ms`), zero-overhead bounds safety tied with C17/C++20 `-O3`, fastest fresh-edit type/safety check (`4.8–5.4 ms`) and no-op release (`2.1 ms`), warm HTTP release builds matching Blood (`336.5` vs `338.2 ms`), and **`17–51 KB`** stripped binaries (`6–11×` smaller than Blood, `10–21×` smaller than Rust, `44–87×` smaller than Go).
- **Where Rain honestly trails:** Extreme 64-way single-lock contention (`Cown`/`when` cut latency to `64.7–68.8 ms` pthread / `70.1–77.1 ms` `Evented` with `24.6 ms` min, edging out Rust in `generic`, but still trailing raw mutexes in Zig, Go, C17, C++20, and Blood with bimodal KVM variance), 2M sort vs Rust's branchless `driftsort` (`34.0 ms`) and Blood under `v3` (`46.1 ms`), generic HashMap median vs Blood `0.0.23` (`42.0` vs `36.6 ms`, tied on `35.3 ms` min), raw HTTP scanning vs C++20 glibc SIMD `std::string_view::find` (`14.9 ms`, no smuggling checks), 500-connection RSS vs stackless `tokio` (`6.5–7.0 MB` vs `3.6–3.9 MB`), and warm 1-line edit-to-binary release compiles (`337–554 ms` via Clang PCH + `lld` vs Go `96–106 ms` / C17 `115 ms` / incremental Cargo `316 ms`).
- **Reproduce in one command:** `python3 -B benchmarks/compare_langs.py --isa generic --runs 7` (see [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md) for `--isa v3` and `--dx`).

---

## Architecture & Current Reality

- **Memory model & ergonomics:** Flat call-site modes (`read`, `inout`, `take`), signature-only lexical regions (`[r]`), value-producing `if`/`else` and `match`/`match read` (`yield`) expressions, first-class exact-width `Free` scalars (`u8..u64`, `i8..i64`/`Int`, `f32`, `f64`/`Float64`) with zero silent truncation, effect/sync-safe non-capturing `Free` `fn(...) -> Ret [with E1 + E2]` pointers (while capturing stack closures stay strictly non-escaping via `R105`), `.rodata` `const` and stack fixed-size arrays (`[T; N]` with zero-copy `[u8; N]` slicing and LIFO drop when `T` is `Owned`), move-only auto-dropped `Owned` `Bytes` (32B 23-byte SSO, up to `2 GiB - 1`) and nestable heap containers (`List` and `ByteBuf` up to `2,147,483,647`, keyed 8-way SWAR SwissTable `Map` and `Set` up to `2^30` slots / `939,524,096` dense entries, with $O(1)$ move `map_put`, single-probe `map_with`/`map_modify`, and in-place `read`/`inout` indexing), compiler-intrinsic `derive(Eq, Hash, Ord, Clone, Json)` (zero-DOM streaming JSON decoding, zero-copy `ByteBuf -> Bytes` handoff, `Json.to_json_buf`, shortest-roundtrip `f64`/`f32` floats, lossless `u64`, and VOPR OOM rollback), monotonic `Arena(T)` + generational `Pool(T)`, `alloc_count()` test assertions (compiled away in `--release`), and must-consume `Linear` resources (`with ... close`, `defer`, `errdefer`).
- **Concurrency & capabilities:** Scoped `with cown` + `when` (supporting outer `read` borrows and `Free` captures), structured `scope { spawn ... }` over cooperative M:N fibers (`handle Net with Evented` over `epoll` on Linux / `kqueue` on macOS, unified `1,048,576` FD ceiling, 2-VMA bottom-guard fiber stacks, zero `--release` alloc atomics, async DNS offload across all addr-based net calls), and lexical effect clauses (`with Net, Files, Clock, Env, Stdio, Entropy, Process, Signal, Ffi, Panic`) with real OS handlers restricted to the entry module (and library inline `test` blocks).
- **Audited C-ABI FFI (`with Ffi`) & Embeddable C Libraries (`rain build --lib`):** Per-package SHA-256-pinned `rain.ffi.json` discovery at package roots with multi-package composition, `rain ffi pin`, strict constructor/symbol audits (including Mach-O `+load` bans, macOS `"frameworks"`/`-framework` + SHA-256-pinned ARC `.m` shims, and root-only `"profile": "native_init"` flagged in `rain audit`), C17-layout `extern struct`s + nominal `ExternPtr(Tag)` opaque handles, non-capturing `extern "C" fn(...) -> Ret` C-to-Rain callback trampolines, full exact-width scalar (`u8..u64`, `i8..i64`/`Int`, `f32`, `f64`/`Float64`), `Bool`, `void` `-> Unit`, `Slice(r)`, `read Bytes`, and `inout ByteBuf` C-ABI signatures, plus **`export fn` + `rain build --lib [--shared] [FILE] [-o OUT]`** emitting collision-free `-fPIC` static (`.a`) and shared (`.so`/`.dylib`) libraries (with internal `librain_rt` symbols localized) alongside an auto-generated `-std=c17`/`-std=c++20` `<out>.h` header and foreign-entry trap-barrier, foreign-`pthread` TSD unwind, capability/fiber detachment, and inverse hardware FP-state + NaN canonicalization guards.
- **Built-in deterministic simulator (`rain sim`):** Single-token cooperative scheduler injecting simulated network, file, clock, crash, and OOM faults with 1-minimal trace shrinking and fail-loud `RAIN_SIM_EV_MAX` (`4,096`) overflow detection (`rc=98`). Note that `edge_proxy` / `tls_kit` simulation runs **plaintext-transport proxy VOPR** for bit-for-bit determinism, while real OpenSSL 3 TLS 1.3 is verified natively under ASan/UBSan and TSan.
- **Compiler, WebAssembly targets & toolchain:** Zero-dependency C17 Stage-0 compiler ([`src/`](src/)) + modular C17 runtime ([`runtime/`](runtime/): freestanding `-std=c17 -ffreestanding -nostdinc` `librain_rt_core.a` with pure-C17 IEEE-754 math/locale-independent float codecs, streaming `RainJsonCur` parser/encoder, pluggable `Rain_CoreHooks`, and a 16B-aligned bump arena, paired with POSIX/hosted `librain_rt_os.a` / `librain_rt.a` and zero-sysroot WebAssembly shims `librain_rt_wasi.a` / `librain_rt_wasm.a` for `--target wasm32-wasip1` CLI/tests/reactors and 0-import `--target wasm32-unknown-unknown` browser/edge `--lib` modules), fronted by a native compiled pure-Rain CLI ([`cli/`](cli/), bootstrapped via [`scripts/bootstrap.sh`](scripts/bootstrap.sh) with zero Python dependency) supporting opt-in `--cpu <generic|native|v3>` and requiring only `clang` and `ar` on macOS or Linux (plus `wasm-ld` and `wasmtime` when targeting WebAssembly). All build artifacts live in `$RAIN_CACHE_DIR` (`~/.cache/rain`), leaving `0` bytes in your repo.
- **Formal models & verification (`formal/`, `grammar/`):**
  - Non-normative GNU Bison 3.8+ IELR(1) conflict-freedom oracle ([`grammar/rain.y`](grammar/rain.y), `0` shift/reduce & `0` reduce/reduce conflicts) cross-checked by differential parse parity against `rainc`'s normative zero-dependency C17 parser (`src/parse.c`).
  - `44` locked Lean `v4.36.0` theorems (pinned via [`lean-toolchain`](lean-toolchain): `39` core proofs + `5` structural lemmas, `207` SHA-256-locked definitions, `20` tamper checks in [`formal/kernel_check.py`](formal/kernel_check.py)), 128-bit multi-module `--emit-certs` Wuffs/LUF certificate checking with `R902` site completeness and `5/5` provenance tamper controls, and two TLA+ TLC models (`RainCownRuntime` ABBA canonical lock sort + `RainFiberScheduler`, `4` negative ablations). Formal proofs verify abstract models and per-site arithmetic deductions; the C17 compiler and runtime remain in the TCB.
- **Reproducible benchmarks (`benchmarks/`, [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md)):** Single-command harnesses measuring Rain compiler latency/RSS ([`benchmarks/run_benchmarks.py`](benchmarks/run_benchmarks.py)) and a **7-language head-to-head suite** ([`benchmarks/compare_langs.py`](benchmarks/compare_langs.py): **Rain `0.14.0` vs C17, C++20, Rust + `serde_json`/`tokio`, Zig `0.17.1`, Go `1.27.5`, and Blood `0.0.23`**) across symmetric portable `x86-64` and `x86-64-v3` tiers plus fresh-edit CLI DX (`--dx`), with identical verified 64-bit checksums and `0` bytes repo bloat.
- **Standard library (`std/`) & examples (`examples/`):** `16` pure-Rain modules (`http` with concurrent `Evented` `serve_concurrent`, Slowloris/idle deadlines, & bounded streaming `HttpConn`, `json`, `str`, `time`, `rand`, `regex`, `crypto`, `sort`, `math`, `url`, `base64`, `utf8`, `path`, `cli`, `fmt`, `log`) and `43` examples including `5` multi-feature workloads (`edge_proxy`, `http_gateway`, `telemetry_node`, `resp_db`, `raft_lite`).

---

## Built with Rain

- **[`drain`](https://github.com/robertguss/drain)** — A Redis Core-compatible, pipelined RESP2 server written from scratch in pure Rain (`8,203` LOC, `14` modules, zero external C dependencies): Strings, Hashes, Lists + blocking `BLPOP`/`BRPOP` (`when ... retry`), Sets, Sorted Sets, `SCAN` (`TYPE`)/`HSCAN`/`SSCAN`/`ZSCAN`, `WATCH`/`UNWATCH` + `MULTI`/`EXEC`/`DISCARD`, Pub/Sub, group-commit AOF + `BGREWRITEAOF`, and `200/200`-seed sanitized VOPR simulation. Compiles to a **`716 KB`** `--release` binary (`3.6 MB` idle RSS) and runs `1.36M SET/s` / `1.41M LPOP/s` / `1.15M ZADD/s` (`P=16`, `16c`) head-to-head with stock `redis-server 7.0.15` (`1.27M` / `936k` / `871k`).
- **[`raindb`](https://github.com/robertguss/raindb)** — A crash-safe SQL database server speaking the PostgreSQL v3 Simple & Extended Query wire protocols (`psql 16.16`, `psycopg 3.3.10`, `pgbench 16.16`) written from scratch in pure Rain (`9,483` LOC, `13` modules, zero external C dependencies): 4 KiB `wire(le)` B+tree + CRC-32 chained WAL, page-level MVCC snapshot isolation (non-blocking concurrent readers + `40001` conflict detection), transactional secondary B+tree indexes (`CREATE [UNIQUE] INDEX` + `IndexScan`), `INNER`/`LEFT JOIN`, `GROUP BY`/`HAVING`, `VACUUM` physical compaction, and `400/400`-seed sanitized VOPR simulation (`0` corruption, `0` leaks). Compiles to a **`913 KB`** `--release` binary (`3.4 MB` idle RSS, `8.2 ms` cold start) and hits `12.0k–12.2k q/s` single-client prepared lookups (`19.5k TPS` read-only / `677` durable `fsync` OLTP TPS at `pgbench -c 4 -M prepared`).
- **[`rainkv`](https://github.com/robertguss/rainkv)** — A distributed Raft consensus KV and coordination engine written from scratch in pure Rain (`8,302` LOC, `11` modules, zero external C dependencies; `v0.1.1`, `brew install robertguss/tap/rainkv`): Pre-Vote + Figure 8 commit safety + leader no-op, batched quorum-confirmed linearizable `ReadIndex`, streaming CRC-32 WAL + Ongaro §10.2.1 pipelined leader replication + atomic snapshot compaction (`InstallSnapshot`), `PUT`/`GET`/`DELETE`/sorted prefix `LIST`/atomic `CAS`/Raft-replicated TTL leases/live SSE `/v1/watch` with `307` follower redirects, persistent `Evented` `wire(le)` peer TCP mesh, built-in Wing-Gong/Porcupine linearizability oracle, `1,000/1,000`-seed sanitized 3/5-node VOPR simulation (`3/3` negative mutation controls), and live 3-node `kill -9` failover verification (`0` lost writes, `0` leaks). Compiles to a **`739 KB`** stripped `--release` binary (`3.69 MB` idle / `6.49 MB` post-load RSS per node, `288 ms` 3-node cold start) and runs `5.2k–8.9k ops/s` linearizable `ReadIndex` `GET` (`0.17 ms` `c=1` p50) and `1,088 ops/s` `c=1` durable `PUT` (`1.70 ms` p99 vs `etcd`'s `2.47 ms`, `3,089 ops/s` at `c=32`) over HTTP/1.1 JSON head-to-head with `etcd v3.5.21` (`22.96 MB`, `48.9 MB` post-load RSS/node, `2.23 s` cold start, `2.4k–6.4k` `GET`, `1.1k–4.5k` `PUT`) on an isolated 4-vCPU VM.
- **[`rain-sqlite`](https://github.com/robertguss/rain-sqlite)** — A zero-system-dependency, SHA-256-pinned SQLite `3.55.0` + FTS5/BM25 + JSON1/JSONB + R\*Tree package (`v0.1.0`, consumed via `rain.toml` + `rain.lock`): single-TU static amalgamation behind `"profile": "strict"` (`0` `pkg_config`, `0` `system_libs`, `0` leaked `sqlite3_*` global symbols), UAF-proof ref-counted linear `Db` / `Stmt` / unified `Tx` (`begin_immediate`, nested `savepoint`, `errdefer Sqlite.rollback(take tx)`), hardened defaults (`SQLITE_DQS=0`, `SQLITE_TRUSTED_SCHEMA=0`, `SQLITE_DEFAULT_FOREIGN_KEYS=1`, `SQLITE_OMIT_LOAD_EXTENSION=1`), `export_bytes` / `open_from_bytes` snapshots, 200-seed sanitized VOPR simulation + 1-minimal `--shrink`, and 4-thread WAL ASan/TSan concurrency.
- **[`rain-crypto`](https://github.com/robertguss/rain-crypto)** — A zero-system-dependency, SHA-256-pinned constant-time cryptography + opt-in TLS 1.3 package (`v0.1.0`, consumed via `rain.toml` + `rain.lock`): unmodified Monocypher `4.0.3` + BearSSL `0.6` 64-bit bitsliced `aes_ct64`/`ghash_ctmul64` behind `"profile": "strict"` (`import rain_crypto.Vault`, `0` `pkg_config`, `0` `system_libs`, `0` leaked symbols) providing `XChaCha20-Poly1305`, RFC 8439 `ChaCha20-Poly1305`, NIST SP 800-38D `AES-256-GCM`, RFC 8032 `Ed25519`, RFC 7748 `X25519` (with low-order torsion rejection & HKDF-SHA-256 session keys), RFC 9106 `Argon2id` + PHC `$argon2id$v=19$...`, `BLAKE2b`, `SHA-512`/`HMAC-SHA-512`, `HKDF-SHA-256`/`512`, `R201` linear `crypto_wipe`-zeroized key handles, and 200-seed sanitized VOPR simulation + 1-minimal `--shrink`, paired with an isolated `subdir = "tls"` OpenSSL 3 TLS 1.3 subpackage (`import rain_tls.Tls`) featuring ref-counted `ExternPtr` handles, ALPN negotiation, and `tls_peer_cert_sha256` certificate pinning.
- **[`rain-csv`](https://github.com/robertguss/rain-csv)** — A 100% pure-Rain (`0` C FFI, `0` external dependencies) streaming RFC 4180 CSV & TSV reader and writer package (`v0.1.0`, `import rain_csv.Csv`, consumed via `rain.toml` + `rain.lock`): unified 8-state chunk-boundary-invariant streaming automaton (`Reader` + $O(\text{row})$ linear `FileReader`/`FileWriter` with `buf_consume_front` sliding window and `fsync`-backed `finish_file_writer`), `CsvHeader` single-probe `map_get_slice` lookup (`0` per-row map or key allocations), RFC 4180 CSV + both `tsv_config` (`excel-tab`) & `tsv_strict_config` (`quote: 0` IANA `text/tab-separated-values`) modes, UTF-8 BOM stripping with partial-BOM preservation, bounded `16 MiB` record / `4,096` column DoS caps, opt-in OWASP CWE-1236 `sanitize_formulas` guard, `1,000`-table Python `csv` differential equivalence + `1`-byte chunk-split proof, 200-seed sanitized VOPR simulation + 1-minimal `--shrink`, and cross-target `wasm32-wasip1` (`wasmtime`) + `0`-import `wasm32-unknown-unknown` (Node V8) verification.
- **[`rain-zip`](https://github.com/robertguss/rain-zip)** — A zero-system-dependency, SHA-256-pinned DEFLATE / zlib / GZIP / ZIP & ZIP64 archive reader, writer, and sandboxed extractor package (`v0.1.0`, `import rain_zip.Zip`, consumed via `rain.toml` + `rain.lock`): unmodified `miniz 3.1.2` codec core behind `"profile": "strict"` (`0` `pkg_config`, `0` `system_libs`, `10` exported `rain_zip_*` symbols, `0` leaked `mz_*`/`tdefl_*`/`tinfl_*` globals, `< 512 B` C stack safe inside `256 KiB` `Evented` fibers) paired with a 100% pure-Rain `wire(le)` PKWARE ZIP/ZIP64 and RFC 1952 GZIP (including concatenated multi-member `.gz` + `FHCRC`) engine, hardened against Fifield overlapping-entry zip bombs (`OverlappingEntries`), lying-header DEFLATE bombs (`SizeMismatch` / `EntryTooLarge`), USENIX *ZIPDIFF* CDH-vs-LFH filename/method smuggling (`HeaderMismatch`), Zip-Slip (`CWE-22`, `UnsafePath`), and UNIX/host symlink escapes (`CWE-59`, `SymlinkRejected` via `openat` + `O_NOFOLLOW` `Dir`), verified across a `300`-archive bidirectional Python `zipfile`/`gzip`/`zlib` corpus and `200`-seed sanitized VOPR simulation + `1`-minimal `--shrink`.
- **[`rain-web`](https://github.com/robertguss/rain-web)** — A Laravel-idiomatic, compile-time capability-confined full-stack web framework package (`v0.1.0`, `import rain_web.{Web, Middleware, Session, Validation, Db, Server}`, consumed via `rain.toml` + `rain.lock` over `std.Http`, `rain-sqlite`, and `rain-crypto`): segment-trie + O(1) static-map router, CORS preflight/response headers, security headers, constant-time Web CSRF (`419 Page Expired`), BearSSL AES-256-GCM encrypted `laravel_session` cookies, 14-rule declarative validation (`422` JSON + `x-www-form-urlencoded`), Inertia v3 (`409` asset-version reload), SQLite WAL fluent `QueryBuilder` + forward-only migrations + compile-time linear FIFO `WriteGuard` (`Cown(WriteTicket)`), `R501`-confined route handlers (statically blocking `Files`/`Process`/`Env`/outbound `Net`), bundled `.agents/skills/`, and `100/100`-seed sanitized VOPR OOM/clock simulation (`0` leaks). On an 8-vCPU EPYC Linux host (`0` errors across 3 interleaved rounds with full CORS/CSRF/security headers), a 100+-route app compiles to a **`2.36 MB`** stripped binary (`16.0 MB` peak RSS, `3.66 ms` wake-from-zero, `1.79 s` warm release edit / `541 ms` `rain check`) and reaches `266.8k req/s` `/api/ping`, `132.8k req/s` authenticated Inertia `/dashboard`, `56.0k req/s` 3-query eager-loaded `/api/articles`, and `12,550 req/s` (`6.13 ms` p99) concurrent `POST 201` SQLite WAL writes (`1.37×–4.40×` Laravel Rust `0.5.0`, `1.99×–9.69×` Laravel Go `0.5.0`).

---

## Run Directly from a Checkout

```bash
# Check toolchain version
./bin/rain version

# Run a native example (compiles into ~/.cache/rain, 0 bytes written to repo)
./bin/rain run examples/fibonacci.rain

# Run inline unit tests on a standard library module
./bin/rain test --sanitize std/http.rain

# Run deterministic fault-injection simulation
./bin/rain sim --jobs 4 --seeds 100 --faults net,files,clock,oom,sched,crash --rate 15 examples/workloads/resp_db.rain
```

### Run the Verification Suite

*(Optional for the full suite: GNU `bison` 3.8+, Lean `v4.36.0` via `elan` + root `lean-toolchain`, OpenSSL 3 + `pkg-config`, and Java for TLA+.)*

```bash
# Fast CI tier (scales the 5 heavy VOPR soaks to 100 seeds each)
RAIN_CC=clang UBSAN_OPTIONS=halt_on_error=1 python3 -B tests/run_all.py --tier fast

# Full CI tier (5,000-seed VOPR soaks on resp_db, telemetry_node, http_gateway, edge_proxy; 1,000 on raft_lite)
RAIN_CC=clang UBSAN_OPTIONS=halt_on_error=1 python3 -B tests/run_all.py
```
On a shared VM, set `RAIN_JOBS=3` for each of two agents sharing eight CPUs. The local suite defaults to six workers on eight CPUs and respects Linux CPU affinity. GitHub Actions uses up to eight workers. The runner's `--jobs` overrides `RAIN_JOBS`. The runner limits the large simulation batches, formal checks, sanitizer builds and differential fuzzing to at most two workers each. Each kernel check uses one Lean thread. Explicit parallelism tests still exercise their requested widths, so the total process count can exceed the worker count.

A standalone cold checkout bootstrap runs up to four C compilers by default. Set `RAIN_JOBS` to a positive integer to adjust it. The suite caps its own bootstrap at four or the suite worker count, whichever is smaller.

---

## CLI at a Glance

| Command | What it does |
| --- | --- |
| `rain version` | Print toolchain version and host target (`rain 0.14.0 (<os>-<arch>)`) |
| `rain new <NAME>` / `rain init [DIR]` | Scaffold a zero-comment Rain project (`rain.toml`, `src/main.rain`, `.gitignore`) |
| `rain check [--stdin --virtual-path PATH] [--json] [--emit-certs OUT] [FILE]` | Type-, borrow-, bounds-, concurrency-, and effect-check (with speculative stdin checking, exact spans, safe `suggested_edits`, and multi-module Wuffs/LUF JSON certificates) |
| `rain run [--release] [--sanitize] [--target TRIPLE] [FILE] [-- ARGS...]` | Compile and run a Rain program natively or via `wasmtime` (`--target wasm32-wasip1`) |
| `rain build [--release] [--lib [--shared]] [--target TRIPLE] [FILE] [-o OUT]` | Build a standalone native/WASI binary, static/shared C library (`.a`/`.so`/`.dylib` + `.h`), or `.wasm` module |
| `rain test [--json] [--sanitize] [--filter SUB] [--target TRIPLE] [FILE...]` | Execute inline `test "..." { ... }` blocks natively or inside `wasmtime` |
| `rain sim [--jobs N] [--seeds N] [--shrink] [FILE]` | Run deterministic fault-injection simulation and trace shrinking |
| `rain format [--check\|--write] [--forbid-comments] [FILE...]` | Format Rain source into canonical style |
| `rain doc [--json] [--symbol NAME] [--out DIR] FILE_OR_DIR_OR_MODULE` | Generate Markdown or symbol-scoped JSON API docs for a path, `std.<Mod>`, or dependency module |
| `rain ffi pin [--check] [MANIFEST_OR_DIR]` | Recompute or verify SHA-256 digests in `rain.ffi.json` |
| `rain inspect [--symbol NAME] [--stdin] [--json] FILE` / `lsp` | Shared semantic inspection and stdio Language Server (hover, definition, references, safe code actions, completions, formatting; VS Code grammar in [`editors/vscode/`](editors/vscode/)) |
| `rain audit [--json] [--certs] [--verify-lean] [--binary PATH] [FILE]` | Emit a deterministic Binary Trust Receipt (OS/FFI/mock/test handlers, `with Panic`, pinned `with Ffi` SHA-256s, Wuffs cert counts, and TCB boundary) |
| `rain lock` / `diff` / `mcp` | Build-inputs-only dependency lockfile (`0644`), fail-closed semantic/capability diff, and 8-tool validated stdio MCP server |

---

## Living Documentation

Only essential living documents are kept in this repository (historical logs and archived spikes live in git history):

- [`docs/QUICKSTART.md`](docs/QUICKSTART.md) — 5-minute install, 15-minute walkthrough, FFI/sim guide, and honest Known Limits.
- [`docs/AGENT_SPEC.md`](docs/AGENT_SPEC.md) — Compact `< 4k`-token CI-compiled Rain authoring specification for AI coding agents.
- [`docs/THREAT_MODEL.md`](docs/THREAT_MODEL.md) — Explicit Guarantee-vs-Evidence matrix, Stage-0 TCB boundary, and non-guarantees.
- [`docs/BENCHMARKS.md`](docs/BENCHMARKS.md) — 7-language head-to-head benchmarks (Rain vs C17, C++20, Rust, Zig, Go, Blood) on portable `x86-64`, `x86-64-v3`, and CLI DX with full methodology and caveats.
- [`docs/REFERENCE.md`](docs/REFERENCE.md) — Current Rain syntax, static semantics, runtime capabilities, and `std/` contract.
- [`docs/STRATEGIC_ROADMAP.md`](docs/STRATEGIC_ROADMAP.md) — Active `0.13+` general-purpose strategic roadmap, guardrails, and exit gates.
- [`docs/ROADMAP.md`](docs/ROADMAP.md) — Completed `0.9`–`0.12` remediation roadmap (Phases 0–4) and dogfooding milestones (Phases A–F).
- [`docs/CHARTER.md`](docs/CHARTER.md) — Architectural pillars, non-goals, and pre-1.0 versioning policy.
- [`docs/STYLE.md`](docs/STYLE.md) — Rain TigerStyle engineering and mechanical lint rules.
- [`AGENTS.md`](AGENTS.md) — Working rules for AI agents collaborating on this repository.
