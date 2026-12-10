# Rain v0.9 Macro Roadmap — "Shared C17 Runtime, Rust-Parity Containers & Full Stage-1 Self-Hosting"

**Date:** 2026-12-10
**Baseline:** `origin/main` @ `4d1c4a2` (`v0.8.0` tagged & published on GitHub Releases and `robertguss/homebrew-tap`; `PR #16` struct/enum member introspection, `v0.8.0` benchmark refresh, and `.github/workflows/release.yml` merged)
**Status:** Macro roadmap locked following the `v0.8` consolidated pressure test ([19-v08-pressure-test.md](19-v08-pressure-test.md)) and fresh AMD EPYC 9554P head-to-head release benchmarks against Rust `1.100.0`, C17 `clang 18.1.3`, and Go `1.27.4`. **Each phase (`Phase 0` – `Phase 3`) receives its own dedicated deep-dive `/plan` before execution.**
**Versioning:** Strictly pre-1.0 (`0.9.x`, unbounded pre-1.0 SemVer per [CHARTER.md](../CHARTER.md#3-versioning-policy); never auto-rolling over to `1.0.0`).
**Non-Goals (explicitly deferred to `v0.10+`):** TPDE/Cranelift dev JIT, escaping heap closures, procedural macros, pure-Rain TLS 1.3 cryptography, HTTP/2 & QUIC, and Windows support.

---

## 1. Grounded Baseline Audit (`origin/main` @ `4d1c4a2`)

Verified directly against the repository and fresh 5-run median benchmarks on Linux x86-64 (AMD EPYC 9554P 8 vCPUs, Clang 18.1.3, Rust 1.100.0, Go 1.27.4):

- **What works cleanly today:**
  - `32,351` LOC across `28` C17 files in `src/` (`997` functions all `<= 70` lines, `792` assertions, `0` code comments, `0` external C dependencies), `5,529` LOC across `12` pure-Rain `std/` modules (`100%` typed `derive(Eq)` error enums), `37/37` locked Lean 4 theorems (`187` locked definitions, `17` tamper checks, `--emit-certs`), dual TLA+ TLC models (`247` Cown + `82,062` Fiber states), installable relocatable `rain` CLI + Homebrew tap, and green dual-OS CI (`ubuntu-latest` + `macos-latest`).
  - Numeric stencil (`100M` bounds-checked ops): `111.78 ms` (`1.00×` parity with Rust `111.53 ms` and C17 `110.54 ms`, `3.05 MiB` RSS, `16.3 KiB` binary).
  - Concurrent loopback TCP (`1,000` simultaneous connections held at barrier + echo): `269.64 ms`, `6.40 MiB` RSS, `44.5 KiB` binary (beating Rust `std::thread` `315.97 ms` / `11.38 MiB` RSS and beating Go `8.72 MiB` RSS).
- **Three concrete structural gaps targeted by `v0.9`:**
  1. **Inlined 9,207-LOC runtime bottleneck (`src/emit_*.c`):** `src/emit_rt.c` (`2,592`), `emit_v06.c` (`1,654`), `emit_sim.c` (`1,444`), `emit_sys.c` (`1,200`), `emit_fiber.c` (`862`), `emit_cap.c` (`449`), `emit_map.c` (`428`), `emit_signal.c` (`331`), and `emit_fiber_context.c` (`247`) currently inject ~7,000+ lines of static C17 runtime as `fprintf(...)` string literals into every emitted `.c` file — requiring `35` `__attribute__((weak))` runtime globals, inflating single-file cold release compiles to `423 ms` (vs. `98 ms` in C17 and `133 ms` in Go), and blocking Stage-1 self-hosting from catching up without duplicating thousands of lines of C templates inside `.rain`.
  2. **Container hot-path gaps vs. Rust (`1.60×`–`1.81×`):**
     - `src/emit_map.c` (`rain_map_put`) hashes and probes Robin Hood **twice** on every new insert (`rain_map_update_existing` then `rain_map_put_raw`), compares full keys without an 8-bit `h2` hash fingerprint, re-hashes all keys on grow, and lacks zero-copy borrowed `Slice(r)` lookups (`56.83 ms` vs. Rust `35.44 ms` on 100K put + 200K get).
     - `std/sort.rain` (`sort_by`) runs a scalar Lomuto partition with an unconditional `list_swap` on every element (`18.56 ms` vs. Rust `ipnsort` `10.28 ms` on 500K XOR-keyed `i64`s).
  3. **Stage-1 self-hosting drift (`stage1/rainc1.rain`):** Currently a single `2,880`-line file supporting only the `v0.2` sequential subset while Stage-0 (`src/`) advanced through `v0.8`.

---

## 2. Hard Constraints (Every Phase)

- **Zero external C dependencies:** `-std=c17 -Wall -Wextra -Werror`, upfront bounded `RainArena`, `<= 70` lines per C function, `<= 100` columns across `src/`, `runtime/`, `grammar/`, `tools/`, `formal/`, paired assertions + `_Static_assert`, verified under ASan + UBSan + `RAIN_CHECK_LEAKS=1` + TSan.
- **Zero code comments & zero repo build bloat:** `0` comments across all source files; all caches, `.o` files, and `.a` archives strictly under `~/.cache/rain` (`$RAIN_CACHE_DIR`) or installed `<prefix>/libexec/rain/`.
- **Formal bar preserved & extended:** GNU Bison IELR(1) `%expect 0`, Lean `v4.36.0` (`0 sorry`, constructive/`propext`, `formal/kernel_check.py --test-tamper`), dual TLA+ TLC models, and dual-OS CI (`ubuntu-latest` + `macos-latest`).

---

## 3. Ordered Phases (`Phase 0` – `Phase 3`)

### Phase 0 (`v0.9-0`) — Shared Audited C17 Runtime Extraction (`runtime/`)
- Extract all static, non-user-generic runtime C17 code out of `src/emit_{rt,fiber,fiber_context,sim,cap,sys,v06,signal}.c` (and `emit_map_seed_runtime` from `src/emit_map.c`) into clean, TigerStyle-audited C17 files under `runtime/` (`rain_rt.h` + modular `rain_rt_{core,fiber,fiber_ctx,sim,io,v06,signal}.c`).
- Compile `runtime/*.c` once per `{opt, san, sim, extra_cflags}` profile into a content-addressed static archive `$RAIN_CACHE_DIR/runtime/librain_rt-<hash>.a` (and prebuild `librain_rt_dev.a` / `librain_rt_rel.a` inside `<prefix>/libexec/rain/` via `tools/install_prefix.py`), linking with archive-member granularity and dead-stripping so sequential binaries stay `~16 KiB`.
- Replace `35` `__attribute__((weak))` runtime globals with single-definition `extern` symbols in `runtime/rain_rt.h`, and extend `audit_zero_comments()` + `audit_tiger_style()` to cover `runtime/`.
- **Exit Gate:** `src/` shrinks by `>= 5,000` LOC of escaped string templates; `fibonacci.rain --release` stays `<= 20 KiB`; single-file cold release compile drops from `423 ms` baseline toward `<= 220 ms`; full dual-OS CI + ASan/UBSan + TSan + VOPR + Homebrew/prefix smoke tests pass with `0` repo/prefix bloat.

### Phase 1 (`v0.9a`) — Rust-Parity Container Hot-Path Upgrades (`Map`/`Set` + `Sort`) *(own `/plan` before execution)*
- **1A — `Map` & `Set` (`src/emit_map.c`, `src/builtins*.c`, `src/check.c`, `formal/RainCore.lean`):**
  - Eliminate double-hashing / double-probing on `map_put` (single-probe upsert).
  - Add compact 8-bit `h2` hash-tag control metadata (avoiding full key equality on non-matching slots and avoiding key re-hashing on grow; evaluate SIMD SSE2/NEON 16-way group scan vs. flat tag-guarded Robin Hood).
  - Add zero-copy borrowed slice lookups: `map_has_slice`, `map_get_slice`, region-branded `map_get_view[r, s](read[r] Map(Bytes, Bytes), Slice(s)) -> Result(Slice(r), Int)`, and `set_has_slice`.
  - Add constructive Lean 4 theorem `#38` (hash-tag / borrowed map-view soundness) + tamper check.
- **1B — `std/sort.rain` Branchless Partitioning:**
  - Replace unconditional-swap Lomuto loop with branchless BlockQuicksort / pdqsort partitioning + Tukey median-of-9 pivot + O(n) sorted/reverse fast-path + unguarded small-slice insertion sort in pure Wuffs-verified Rain (`--emit-certs` passing Lean 4).
- **Exit Gate:** `hashmap` (100K put + 200K get, EPYC 9554P) `<= 36 ms`; `sort_by` (500K XOR closure) `<= 12 ms`; `38/38` Lean theorems + `18+` tamper checks + VOPR OOM/leak/TSan suites green.

### Phase 2 (`v0.9b`) — Modular Stage-1 Frontend Parity (`std/` Compilation Gate) *(own `/plan` before execution)*
- Replace monolithic `stage1/rainc1.rain` with a modular multi-file Rain project (`stage1/rain.toml` + `stage1/src/{lex,ast,parse,types,check,interval,mono,emit_c,main}.rain`) dogfooding `Arena`, `Map`, `enum`/`match`, `for`, `defer`, `std.Fmt`/`std.Path`, and typed error enums (`CompileError`).
- Implement `v0.3`–`v0.5` sequential language semantics (`module`/`import`/`pub`, `enum`/`match` exhaustiveness, monomorphized generics, `trait`/`impl`/`derive(Eq, Hash, Ord)`, `wire(le/be)` + compact widths, `Float64`, SSO `Bytes`, `Map`/`Set`/`List`/`ByteBuf`/`Arena`/`Pool`, `for`/`break`/`continue`, Wuffs + LUF + subslices) emitting `#include "rain_rt.h"` + linking shared `librain_rt.a`.
- **Exit Gate:** Stage-1 compiles and passes the inline test suites of **all 12/12 `std/*.rain` modules** identically to Stage-0 under ASan/UBSan + `RAIN_CHECK_LEAKS=1`.

### Phase 3 (`v0.9c`) — Full `v0.8` Stage-1 Self-Hosting Fixed Point & Pressure Test *(own `/plan` before execution)*
- Add `v0.6`–`v0.8` frontend features to `stage1/` (non-escaping stack closures + Effekt contextual effects + direct-call specialization, `map_err`, `isolate`, scoped `with cown`/`when`/`retry`/`or`, `scope`/`spawn`, lexical OS capabilities, `inspect --json`, `--emit-certs`).
- Run fresh Blind `v0.9` Agent Trial, re-run full head-to-head benchmarks against Rust/Go/C, and publish `docs/research/21-v09-pressure-test.md`.
- **Exit Gate:** **Bit-for-bit `Stage-2 == Stage-3` SHA-256 parity** compiling modular `stage1/` itself under ASan/UBSan + `RAIN_CHECK_LEAKS=1`; Stage-1 compiles core `v0.6`–`v0.8` examples & workloads linking shared `librain_rt.a`; dual-OS CI green.
