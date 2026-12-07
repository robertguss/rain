# Rain v0.5 Architecture Plan — "Everyday Systems Completeness"

**Date:** 2026-12-06
**Branch:** `feat/rain-v0.5` (branched from `main` / `v0.4.0` at `0d05d6e`)
**Status:** All 5 architectural decisions locked (`1A`, `2A`, `3A`, `4A`, `5A`).
**Non-Goals (explicitly deferred to v0.6+):** M:N stackful fiber runtime (`io_uring`/`kqueue` fibers), Stage-1 self-hosting catch-up (`stage1/rainc1.rain`), `rain lsp`, `rain.lock`/git registry deps, procedural macros, platform-`libm` transcendentals (`sin`/`exp`/`log`).

---

## Locked Architectural Decisions (Backed by Cross-Language Research)

| # | Decision | Choice | Key Cross-Language Citations & Rationale |
| --- | --- | --- | --- |
| **1** | **Strings / Unlimited `Bytes`** | **1A — 32B SSO Auto-Reclaimed `Owned` `Bytes` + Keep `Linear` `ByteBuf` + `std/utf8`** | [Swift UTF-8 String](https://www.swift.org/blog/utf8-string/), [Go Strings](https://golang.design/under-the-hood/en/part2lang/ch05data/string/), [Odin/Rust Invalid Values](https://blog.xoria.org/invalid-values/). Shrinks `sizeof(Rain_Bytes)` from 1,028B to 32B (`<= 23B` inline zero-alloc + NUL-terminated for C FFI; `> 23B` single-owner heap buffer with OOM injection & deterministic compiler-emitted LIFO drop on scope/return/try/container-free/isolate unwind). Cuts `Map(Bytes, Bytes)` memory ~32× and eliminates the 1,024-byte wall with zero GC/ARC. |
| **2** | **`for` Loops & `break`/`continue`** | **2A — Structural `for` (Ranges + Ordered Containers) + Linear-Safe `break`/`continue`** | [Austral Linear Checker](https://borretti.me/article/how-australs-linear-type-checker-works), Ada/SPARK & Zig structural loops. `for i in a .. b` (half-open `[a, b)`, immutable `i`, Wuffs auto-gets `a <= i < b`) and `for [i,] x in read xs` over ordered `Slice`/`Bytes`/`ByteBuf`/`List` (auto lexical `read` borrow + `0 <= i < len`, excluding unordered `Map`/`Set` to protect VOPR determinism). `break`/`continue` statically reject unmanaged loop-local linear values (`R201`) and unwind loop-local `with`/`defer` LIFO. |
| **3** | **Deterministic `Float64`** | **3A — IEEE-754 `Float64` + `f32`/`f64` Storage Widths + Canonical `totalOrder` Traits** | [Lattice Substrate FMA Bug (2026)](https://lattice-substrate.github.io/blog/2026/03/04/fma-go-floating-point-determinism/), [WebAssembly 3.0 Numerics](https://webassembly.github.io/spec/core/exec/numerics), [Una 2026 Determinism](https://una-lang.org/en/docs/spec/29-numerics/6-determinism/), [Rust RFC 3514](https://rust-lang.github.io/rfcs/3514-float-semantics.html), [Rust `total_cmp`](https://github.com/rust-lang/rust/pull/72568). `#pragma STDC FP_CONTRACT OFF` (`-ffp-contract=off`), explicit `float_fma`, canonical NaN (`0x7ff8000000000000`) at observation boundaries, UB-free `float_to_int -> Result(Int, Int)`, `f32`/`f64` struct & `wire(le/be)` widths. `==`/`<` follow IEEE-754; `Eq`/`Hash`/`Ord` use canonical `totalOrder` (`-0.0 == +0.0`, `NaN > +Inf`) avoiding `PartialOrd` trait explosion. |
| **4** | **Structural `derive(...)`** | **4A — Inline Opt-In `derive(Eq, Hash, Ord)` Prefix on `struct`/`enum`/`wire`** | [Swift SE-0185](https://github.com/swiftlang/swift-evolution/blob/main/proposals/0185-synthesize-equatable-hashable.md) & Haskell `deriving`. Zero proc macros, zero `#`/`@` sigils, Bison IELR(1) 0 conflicts, instant compiler synthesis inside `src/trait.c`/`src/mono.c`, full coherence (`R315`) & `.raini` export. |
| **5** | **Streaming I/O, `std/`, `#line` & CI** | **5A — Streaming `File` + `UdpSocket` + `std/{utf8,crypto,json,sort}` + `#line` + Linux/macOS CI** | [Zig 0.15 Writergate](https://ziglang.org/download/0.15.1/release-notes.html), [Rust `ipnsort`](https://github.com/Voultapher/sort-research-rs/blob/main/writeup/ipnsort_introduction/text.md). Caller-buffered linear `File` & `UdpSocket` (OS + VOPR sim), pure-Rain `std/utf8`, `std/crypto` (SHA-256/HMAC/`ct_eq`), `std/json` (Arena-backed RFC 8259), non-recursive introsort `std/sort`, C17 `#line` DWARF mapping, and GitHub Actions Ubuntu (`epoll`) + macOS (`kqueue`) CI. |

---

## Ordered Implementation Slices (`v0.5a` – `v0.5d`)

### Slice `v0.5a` — Grammar, 32B SSO Unlimited `Bytes`, Structural `for` Loops & Linear-Safe `break`/`continue`
- **Bison IELR(1) Grammar (`grammar/rain.y`, `grammar/lex.c`, `grammar/fixtures/accept/v05_syntax.rain`):** Add `in`, `break`, `continue`, `derive`, float literals (`FLOAT_LIT`), and `f32`/`f64` with `%expect 0` (0 shift/reduce, 0 reduce/reduce conflicts).
- **32B SSO `Bytes` (`src/emit_rt.c`, `src/emit_c.c`, `src/emit_map.c`, `src/check.c`):**
  - `Rain_Bytes`: 32-byte struct (inline `<= 23` bytes + NUL terminator; heap `{ ptr, len, cap, tag }` on `> 23` bytes with `rain_alloc_inc`/`dec` leak tracking and `RAIN_SIM_OOM`).
  - Synthesized `rain_drop_<T>` for `Bytes` and any struct/enum/container (`List`, `Map`, `Set`, `Arena`, `Pool`, `Cown`, `Result`) transitively owning `Bytes`; move-nulling on transfer (`take`, assignment, `return`, `yield`); registered on thread-local cleanup stack for `isolate` LIFO unwind (0 leaks under `RAIN_CHECK_LEAKS=1` + ASan/UBSan).
- **Structural `for` + `break`/`continue` (`src/check.c`, `src/interval.c`, `src/emit_c.c`, `tools/rain_format.py`):**
  - `for i in a .. b { ... }` and `for x in read xs` / `for i, x in read xs` over `Slice(r)`, `Bytes`, `ByteBuf`, `List(T)` (rejecting `Map`/`Set` with a hint pointing to `map_keys` + `Sort.sort_list`).
  - Wuffs + LUF injects `a <= i < b` / `0 <= i < len(xs)` automatically; region checker holds `read` borrow on `xs` across body.
  - `break`/`continue` reject jumping across `when`/`scope`/`isolate`, enforce `R201` on loop-local linear bindings, and emit loop-local LIFO `with`/`defer` + SSO drop unwinding.
- **Formal (Lean 4 Theorems #26 & #27):**
  - `#26`: `sso_move_drop_zero_leak` (single-owner inline/heap state machine preserves zero leaks & zero double-frees across moves, overwrites, and unwinds).
  - `#27`: `loop_break_preserves_lifo_cleanup` (breaking/continuing from nested scopes unwinds exact loop-local resource frames without touching outer frames).

### Slice `v0.5b` — Deterministic `Float64`, `f32`/`f64` Storage Widths & Compiler-Intrinsic `derive(Eq, Hash, Ord)`
- **Deterministic `Float64` (`src/lex.c`, `src/parse.c`, `src/check.c`, `src/builtins.c`, `src/emit_rt.c`, `src/emit_c.c`, `src/trait.c`):**
  - Float literals (`0.0`, `3.14`, `1.5e-3`), primitive type `Float64` (`Free`), compact struct & `wire(le/be)` field widths `f32` and `f64` (IEEE-754 endian-swapped unaligned decode/encode in `wire(le/be)`).
  - Emit `#pragma STDC FP_CONTRACT OFF` in generated C17 + pass `-ffp-contract=off` to Clang.
  - Builtins: `int_to_float`, `float_to_int -> Result(Int, Int)` (zero C UB), `float_is_nan`, `float_is_finite`, `float_abs`, `float_sqrt`, `float_floor`, `float_ceil`, `float_trunc`, `float_min`, `float_max`, `float_fma`, `float_to_bits` (canonical NaN `0x7ff8000000000000`), `float_from_bits`, `slice_parse_float -> Result(Float64, Int)`, `buf_append_float`, `print_float`.
  - Built-in `Eq`, `Hash`, `Ord` impls on `Float64` via canonical `totalOrder` (normalizing `-0.0 -> +0.0` and canonicalizing all NaNs `> +Inf`).
- **Compiler-Intrinsic `derive(Eq, Hash, Ord)` (`src/parse.c`, `src/trait.c`, `src/mono.c`, `src/emit_rt.c`, `tools/rain_format.py`, `tools/rain_diff.py`):**
  - `derive(Eq, Hash, Ord)` prefix on `struct`, `value struct`, `wire(le/be) struct`, `enum`, and generic `struct`/`enum`.
  - Synthesizes concrete lowered `__impl_*` methods validated through existing coherence/orphan checker (`R315`), propagating cleanly through `.raini` and audited by `rain diff`.
- **Formal (Lean 4 Theorem #28):**
  - `#28`: `float_total_order_sound` (canonicalized IEEE-754 bit-order key yields a strict reflexive, antisymmetric, transitive total order + `Eq`/`Hash` agreement).

### Slice `v0.5c` — Streaming `File` + `UdpSocket`, Pure-Rain `std/{utf8,crypto,json,sort}`, `#line` DWARF & Linux/macOS CI
- **Streaming Linear `File` (`with Files`) & `UdpSocket` (`with Net`):**
  - `File`: `file_open(path, mode)`, `file_read_chunk(read f, inout buf, max)`, `file_write_chunk(read f, read buf)`, `file_seek(read f, off)`, `file_size(read f)`, `file_sync_fd(read f)`, `file_close(take f)` — real OS POSIX fds + deterministic VOPR VFS (`files`, `oom`, `crash` torn-write simulation).
  - `UdpSocket`: `udp_bind(port)`, `udp_local_port(read u)`, `udp_send_to(read u, port, read buf)`, `udp_recv_from_buf(read u, inout buf, max) -> Result(UdpPacket, Int)` (returning sender port + bytes read), `udp_set_timeout(read u, ms)`, `udp_close(take u)` — real OS UDP (`kqueue`/`epoll` under `IoUring`) + VOPR simulated drops/reordering/partitions/timeouts.
- **Pure-Rain `std/` Modules:**
  - `std/utf8.rain`: `Utf8.is_valid`, `Utf8.count`, `Utf8.next_rune`.
  - `std/crypto.rain`: FIPS 180-4 `Crypto.sha256`, RFC 2104 `Crypto.hmac_sha256`, constant-time `Crypto.ct_eq`.
  - `std/json.rain`: Arena-backed RFC 8259 parser & serializer (`Json.parse`, `Json.encode`, supporting objects, arrays, `Float64`, unlimited SSO `Bytes` strings, escapes, `Bool`, `Null`).
  - `std/sort.rain`: Upgrade shellsort to zero-allocation non-recursive **Introsort** (median-of-3 quicksort + insertion sort `<= 20` + $2\lfloor\log_2 n\rfloor$ heapsort fallback).
- **Debugging & Cross-OS CI:**
  - Emit `#line <line> "<source_file>"` in `src/emit_c.c` (dev/sanitize builds) and verify real `.rain` lines appear in `lldb`/ASan diagnostics.
  - Add `.github/workflows/ci.yml` running `python3 -B tests/run_all.py` on both **`ubuntu-latest` (`epoll`)** and **`macos-latest` (`kqueue`)**.

### Slice `v0.5d` — Telemetry/Log Ingestion Node Capstone, 5,000-Seed VOPR, Benchmarks & Blind v0.5 Agent Trial
- `examples/workloads/telemetry_node.rain`: ingests HMAC-authenticated JSON + `wire(be)` (`f32`/`f64`) telemetry over `UdpSocket` & `TcpStream`, aggregates deterministic `Float64` metrics in `Map` with `derive(Eq, Hash, Ord)` keys, streams segmented logs via linear `File` (`open`/`write`/`seek`/`read`/`sync`/`close`), and sandboxes untrusted packets in `isolate`.
- **Verification Gate:** `5,000/5,000` parallel VOPR seeds (`net,files,clock,oom,sched,crash`) + TSan + ASan/UBSan + `RAIN_CHECK_LEAKS=1`, updated Rain v0.5 vs C17/Rust benchmarks (verifying `Map(Bytes, Bytes)` 32× memory drop & `std.Sort` introsort speedup), Blind v0.5 Agent trial (`docs/research/11-v05-pressure-test.md`), `28/28` locked Lean 4 theorems, full TigerStyle & 0-comment / 0-bloat verification.
