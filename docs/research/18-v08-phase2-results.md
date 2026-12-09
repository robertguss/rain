# Rain v0.8b (Phase 2) Results & Measurements

This report records the verified engineering outcomes, scaling measurements, typed error catalog, and Lean 4 certificate verification results for **Phase 2 (`v0.8b`)** of the [Rain v0.8 macro roadmap](16-v08-architecture-plan.md). All measurements were executed on Linux x86-64 (8 vCPUs, Linux 6.12.115, Clang 18.1.3, Lean 4.36.0, GNU Bison 3.8.2).

---

## 1. Arena-Grown Dynamic Compiler Tables & `1x -> 8x` Scaling Gate

### Fixed Caps Eliminated (`src/rainc.h`, `src/base.c`, `src/lex.c`, `src/parse.c`, `src/mono.c`, `src/trait.c`, `src/check*.c`, `src/closure.c`, `src/interval.c`, `src/emit_rt.c`)
- Raised upfront virtual compiler arena ceilings to `RAIN_ARENA_CAP_BYTES = 256 MiB` and `RAIN_ENV_SCRATCH_BYTES = 64 MiB` with explicit TigerStyle hard upper bounds (`RAIN_TABLE_HARD_MAX = 65,536`, `RAIN_TOKEN_HARD_MAX = 1,048,576`).
- Added `arena_grow_array` in `src/base.c` (geometric 2× growth in `RainArena`, `memcpy` of active elements, clean `NULL` return on overflow/cap so callers emit `R003` instead of crashing or truncating).
- Replaced fixed compiler table arrays across the entire front- and middle-end:
  - Lexer token buffers (`src/lex.c`), `Program` declaration tables (`structs`, `enums`, `consts`, `traits`, `impls`, `fns`, `tests`, `imports`/`import_sources`), block statements (removing `RAIN_BLOCK_STMT_MAX = 512`), match arms (removing `RAIN_MATCH_ARM_MAX = 64`), `DiagList`, and `MonoItem` specialization tables (removing `RAIN_MONO_COUNT_MAX = 256`).
  - Type/borrow/interval/codegen state: `Env`, `LoopFrame.outer_moved`, `ParallelScope.access`, `ClosureLoans` (`uint64_t` bitset words), `IState` (`vars`, `luf_parent`, `luf_delta`, `facts`), `ModSet`, `MapSetTable`, and `TypeCollector` (`results`, `arenas`, `pools`, `cowns`, `lists`, `fn_types`, `maps`, `sets`).

### High-Scale Stress & `1x -> 8x` Scaling Measurements (`tests/pr8_phase2_scale.py`)
- **Scale Stress (ASan + UBSan `rainc`):** Successfully compiled and verified synthetic workloads exercising **260 locals** in one function, **104 match arms**, **420 monomorphizations**, **190 distinct `Result(T, E)` types**, and **1,260 top-level declarations** with 0 sanitizer findings.
- **`1x -> 2x -> 4x -> 8x` Compile-Time Scaling (`64 -> 512` functions exercising Wuffs intervals, LUF subslices, traits, and closures):**

| Scale Factor | Functions | Median `rainc check` Time | Ratio vs `1x` | Gate |
| --- | ---: | ---: | ---: | --- |
| `1x` | 64 | 44.5 ms | 1.00× | — |
| `2x` | 128 | 53.6 ms | 1.20× | — |
| `4x` | 256 | 81.6 ms | 1.83× | — |
| `8x` | 512 | **186.4 ms** | **4.19×** | `<= 20.0×` (**PASS**) |

---

## 2. Linear-Safe `map_err` & Typed `Free` Error Enums Across `std/` + `Tls`

### Linear-Safe `map_err` Builtin (`src/builtins.c`, `src/check.c`, `src/mono.c`, `src/emit_c.c`)
- Added `map_err(res: Result(T, E1), f: fn(E1) -> E2) -> Result(T, E2)`:
  - Permits `Free`, `Owned` (`Bytes`, structs), **and** `Linear` `T` payloads (`ByteBuf`, `JsonDoc`, `TlsConn`, `File`, `List`, `Map`, `Set`) without moving or copying `T` through a callback.
  - Infers untyped closure parameters (`|e| { ... }` -> `e: E1`) and infers return type `E2` from the closure body.
  - Enforces Effekt contextual capabilities (`R501`) and all closure/ownership/concurrency safety barriers (`R105` non-escape, `R107` active loan conflict, `R201` linear consumption, `R203` arm consistency, `R606` opaque/blocking callback in `when`).
  - Lowers directly inline in C17 with zero heap allocation, lazy error-branch evaluation, direct call for inline closures (`rain_clos_<id>`) and named function references, and full `TypeCollector` registration of both `Result(T, E1)` and `Result(T, E2)`.

### 11 Zero-Cost `Free` `derive(Eq)` Error Enums (`10/10` Fallible `std/` Modules + `Tls`)
All `101/101` public `Result` signatures across `std/*.rain` plus `examples/tls_kit/tls.rain` now return domain-specific `Free` `derive(Eq)` error enums, while the ~60 low-level C-runtime OS builtins (`buf_new`, `tcp_recv_buf`, `file_open`, etc.) intentionally keep `Result(T, Int)` wrapped at the module boundary via `Io(Int)` / `Oom`. An automated audit in `tests/run_all.py` enforces **0** remaining public `Result(..., Int)` signatures anywhere in `std/*.rain`.

| Module | Typed `derive(Eq)` Error Enum |
| --- | --- |
| `std/base64.rain` | `Base64Error { InvalidLength, InvalidChar, InvalidPadding, Oom }` |
| `std/cli.rain` | `CliError { NotFound, MissingValue, OutOfRange, Oom }` |
| `std/crypto.rain` | `CryptoError { InputTooLarge, Oom }` |
| `std/fmt.rain` | `FmtError { BufferFull, Oom }` |
| `std/http.rain` | `HttpError { Incomplete, Malformed, Smuggling, PayloadTooLarge, HeaderNotFound, InvalidChunk, InvalidUtf8, Io(Int), Oom }` |
| `std/json.rain` | `JsonError { UnexpectedEof, InvalidSyntax, InvalidUnicode, InvalidNumber, DepthLimit, NotFound, OutOfBounds, InvalidType, Oom }` |
| `std/log.rain` | `LogError { InvalidField, Io(Int), Oom }` |
| `std/path.rain` | `PathError { PathEscape, InvalidPath, Oom }` |
| `std/url.rain` | `UrlError { InvalidUrl, InvalidPort, InvalidPercent, NotFound, Oom }` |
| `std/utf8.rain` | `Utf8Error { InvalidUtf8, OutOfBounds, Truncated }` |
| `examples/tls_kit/tls.rain` | `TlsError { InvalidConfig, HandshakeFailed, ProtocolError, Io(Int), Oom }` |

All 10 `std/` inline test suites, all 8 updated examples (`v04c`, `v05c`, `v06c`, `v07c`, `resp_db`, `telemetry_node`, `http_gateway`, `edge_proxy`), `examples/workloads/rain.lock`, and `pr4_library`/`pr5_http`/`pr7_std`/`pr7_tls`/`pr8_phase1` pass under ASan/UBSan + `RAIN_CHECK_LEAKS=1`.

---

## 3. Wuffs/LUF Proof Certificates Bridged to Lean 4 (`--emit-certs`)

### Certificate Emission (`rainc check --emit-certs OUT.json` & `tools/rain.py check --emit-certs OUT.json`)
When `--emit-certs OUT.json` is passed and `dry_depth == 0`, `src/interval.c` emits one structured JSON certificate per statically discharged safety site across all four classes:
1. **`arith_safe`** (`+`, `-`, `*`, unary `-`, `+=`, `-=`, plus relational `sub_rel` and LUF `sub_luf`): `op`, `[a_lo, a_hi]`, `[b_lo, b_hi]`, and `luf_edges`.
2. **`width_fits`** (`R505` compact storage fields and `[0, 255]` byte element writes): `[v_lo, v_hi]`, `[w_lo, w_hi]`.
3. **`index_bounds`** (`R504` `xs[i]`): `[i_lo, i_hi]`, `len_lo`, `witness_mode` (`interval`, `rel_direct`, `luf_rel`, `trans_rel`), `expr_offset`, `rel_offset`, `trans_gap`, and concrete `luf_edges` (`[{lhs, rhs, delta}]`).
4. **`subslice_bounds`** (`R504` `xs[start..end]` and `wire_view`): `[s_lo, s_hi]`, `[e_lo, e_hi]`, `len_lo`, `need_len`, `ord_mode`, `hi_mode`, and concrete `luf_edges` / `hi_luf_edges`.

### Lean 4 Formalization (`formal/RainCore.lean`, `formal/baseline.json`, `formal/kernel_check.py`)
- Added `WuffsOp`, `LufEdge`, `lufChainValid`, `lufChainSum`, `lufEdgesHold`, `IndexWitnessMode`, `SubsliceOrdMode`, `SubsliceHiMode`, `WuffsCert`, and computable `WuffsCert.check : WuffsCert -> Bool` over mathematical `Int` (`INT64_MIN`..`INT64_MAX`).
- Proved and locked **3 new constructive theorems** (**37/37 locked theorems** and **187/187 SHA-256-locked definitions** in `formal/baseline.json`, `0 sorry`, constructive/`propext` axioms only — zero `Classical.choice`, zero `Quot.sound`):
  - `#35 RainCore.wuffs_cert_arith_sound` (including constructive bilinear corner convexity for `*`, relational subtraction, and LUF affine subtraction)
  - `#36 RainCore.wuffs_cert_width_and_index_sound` (storage width soundness and all 4 index-bounds witness modes including arbitrary-length LUF chains)
  - `#37 RainCore.wuffs_cert_subslice_luf_sound` (subslice/wire-view safety `0 <= s <= e <= len ∧ needLen <= e - s` with arbitrary-length LUF affine chain telescoping)
- Added **3 new negative tamper tests** in `formal/kernel_check.py` (**17/17 tamper tests passing**):
  - `#15`: Weakened `checkArith` upper-bound check -> caught by both SHA-256 definition lock and Lean kernel failure.
  - `#16`: Dropped `0 <= sLo` guard in `checkSubslice` -> caught by both definition lock and Lean kernel failure.
  - `#17`: Flipped `e.delta` sign in `lufChainSum` -> caught by both definition lock and Lean kernel failure.

### End-to-End Corpus Verification (`formal/check_certs.py` & `tests/pr8_phase2_certs.py`)
`formal/check_certs.py` translates emitted JSON certificates into `RainCore.WuffsCert` terms and executes the kernel-proved `RainCore.WuffsCert.check` under `lean -DwarningAsError=true -DautoImplicit=false --run`.

| Rain Source File | Total Certs | `arith_safe` | `width_fits` | `index_bounds` | `subslice_bounds` | LUF Certs | Lean 4 Result |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `examples/wuffs_bounds.rain` | 21 | 12 | 0 | 9 | 0 | 0 | **21/21 PASS** |
| `std/sort.rain` | 85 | 19 | 0 | 66 | 0 | 0 | **85/85 PASS** |
| `std/http.rain` | 8 | 5 | 0 | 1 | 2 | 0 | **8/8 PASS** |
| `std/base64.rain` | 3 | 1 | 0 | 2 | 0 | 0 | **3/3 PASS** |
| `examples/workloads/telemetry_node.rain` | 44 | 7 | 10 | 21 | 6 | 3 | **44/44 PASS** |
| `examples/workloads/edge_proxy.rain` | 23 | 1 | 0 | 20 | 2 | 0 | **23/23 PASS** |
| **Total (6-file corpus)** | **184** | **45** | **10** | **119** | **10** | **3** | **184/184 PASS** |

In addition, `tests/pr8_phase2_certs.py` verifies a synthetic multi-hop LUF chain (`mid -> base (+4) -> top (-8)` across 2 directed edges) plus `wire_view` LUF subslicing, and runs **8 negative JSON tamper tests** (mutating arithmetic bounds, compact widths, negative index/subslice starts, relational offsets, flipped LUF edge deltas, broken LUF chain links, and oversized `wire_view` `need_len`) confirming `RainCore.WuffsCert.check` rejects 8/8 tampered JSON certificates.

### Honest Trust-Boundary Statement
- **Machine-checked by Lean 4 (`RainCore.WuffsCert.check` + theorems `#35`–`#37`):** Given the premise intervals, relational facts, and LUF edge equalities recorded at a check site, every arithmetic overflow check, compact storage-width check, array/slice index check, subslice/wire-view check, and arbitrary-length LUF affine chain telescoping step is proved sound over mathematical integers `Int` with `0 sorry` and only `propext`.
- **Remaining compiler TCB (`src/interval.c`):** The certificate checker does *not* re-execute or formally prove the whole-function control-flow abstract interpreter itself (branch condition refinement, loop fixpoint widening, container length invalidation on mutation, and variable-to-slot assignment in `src/interval.c`). Those CFG abstract-interpretation transfer functions remain verified by `src/interval.c`'s TigerStyle assertions, ASan/UBSan, negative test suites (`tests/pr5_intervals.py`, `tests/pr8_phase2_certs.py`), and differential fuzzing rather than end-to-end CFG proof in Lean 4.
