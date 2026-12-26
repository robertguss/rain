# Rain Threat Model & Verification Boundary

This document states exactly what **Rain** verifies mechanically, what remains in the Trusted Computing Base (TCB), and what Rain does **not** guarantee.

Run `rain audit [--json] [--certs] [--verify-lean] [--binary PATH] [--target TARGET] [FILE]` to generate a machine-readable **Trust Receipt** (`rain.trust_receipt.v1`, tagged `"artifact_scope": "source_audit"` or `"binary_audit"` when `--binary` binds a built artifact digest) for any Rain entry point.

---

## 1. Guarantee-vs-Evidence Matrix

| Property | Enforcing Mechanism | Formal / Automated Evidence | Remaining Trusted Assumptions |
| --- | --- | --- | --- |
| **Syntax & grammar determinism** | Hand-written C17 parser (`src/parse.c`) | Cross-checked via differential parse parity against GNU Bison 3.8+ IELR(1) `%expect 0` oracle (`grammar/rain.y`, `grammar/check_grammar.py`) | Parser-to-AST semantic fidelity in `src/parse.c` |
| **Memory safety (no UAF, no dangling slice views, exact-once linear cleanup)** | MVS call modes (`read`/`inout`/`take`), signature-only regions (`[r]`), `Linear` state machine (`src/check.c`, `src/region.c`, `src/check_stmt.c`) | Abstract Lean 4 models (`44` locked theorems / `207` locked defs in `formal/RainCore.lean`, `20` anti-tamper checks in `formal/kernel_check.py`) + ASan/UBSan test & VOPR suites | `src/check.c`, `src/region.c`, `src/emit_c.c`, `runtime/`, `clang -O3` |
| **Bounds & overflow safety (`xs[i]`, `xs[a..b]`, checked `+`/`-`/`*`, widths)** | Intraprocedural 128-bit (`__int128`) Wuffs intervals + PLDI'25 LUF (`src/interval.c`) | Per-site JSON certificates (`rain check --emit-certs`: `arith_safe`, `bounded_arith_safe`, `width_fits`, `index_bounds`, `subslice_bounds`) evaluated via `lean --run` over kernel-verified `RainCore.olean` + source provenance & indexing/arithmetic site-completeness checks (`rain verify-certs --source`, `5/5` `--test-provenance-tamper` controls) + `R902` emission-count completeness | Full CFG fixpoint/widening, `lean --run` bytecode evaluation fidelity, and non-guard interval propagation in `src/interval.c` |
| **Compiler & stdlib semantic fidelity** | Independent core-subset operational semantics evaluator (`tests/ref_eval.py`) + stdlib twin specifications (`tests/test_twin_specs.py`) | 3-way differential fuzzing (`ref_eval == --sanitize -O0 == --release -O3`, `tests/test_diff_fuzz.py`) + 8,500+ stdlib twin-spec (`std.Http`, `std.Json`, `std.Sort`, `Map`, `derive(Clone, Json)`, `std.Time` proleptic Gregorian/RFC 3339, `std.Rand` ChaCha8/SplitMix64/$\chi^2$/shuffle, and linear-time ReDoS-free `std.Regex` PikeVM) & `Eq`/`Hash`/`Ord` trait-law checks under ASan+UBSan | Differential testing covers the deterministic core subset & exercised stdlib/container paths, not an exhaustive compiler correctness proof |
| **Deadlock-free `Cown` acquisition & M:N fiber scheduling** | Static `R606` nested-`when` / I/O-in-`when` bans + canonical `(cid, addr)` lock sort (`runtime/rain_rt_cown.c`, `runtime/rain_rt_fiber.c`) | Lean 4 canonical lock-order proof + two bounded TLA+ TLC models (`RainCownRuntime`, `RainFiberScheduler`, `4` negative ablations) + TSan/ASan tests | C17 runtime implementation fidelity (`runtime/rain_rt_cown.c`, `runtime/rain_rt_fiber.c`) and OS thread/epoll/kqueue semantics |
| **Effect & capability confinement** | Lexical `with Net, Files, Clock, Env, Stdio, Entropy, Process, Signal, Ffi, Panic` clauses + entry-module OS handler rule (`R501`/`R502`) | Static call-graph effect checking (`src/check.c`), fail-closed `rain diff` handler-escalation audits (`Os*` + `AuditedFfi`), and `rain audit` trust receipts (`os_handlers`, `ffi_handlers`, `mock_handlers`, `test_handlers`, and `ambient_stdout` for effect-free `print_*` calls) | Soundness of `src/check.c`; non-entry libraries cannot install OS handlers unless invoked via an audited `with Ffi` symbol; `print_int`/`print_u64`/`print_float`/`print_f32` remain ambient stdout builtins reported explicitly by `rain audit` |
| **Fault-contained `isolate` unwinding** | Lexical `isolate { ... }` with LIFO cleanup (`with`, `defer`, armed `errdefer`, `Owned` containers/`[T; N]`/`Bytes` drops, `Cown` release) on native macOS/Linux; rejected at compile time on `--target wasm32-*` (`R502`) alongside blocking `when { retry }` (`R607`) | Lean 4 LIFO unwind & `OwnedTree` models + ASan/UBSan + `RAIN_CHECK_LEAKS=1` leak-check tests + Wasm target negative compile gates | C17 `setjmp`/`longjmp` & runtime unwind frame bookkeeping (`runtime/rain_rt_cap.c`); on `wasm32-*`, host Wasm trap isolation replaces in-process `isolate` |
| **Deterministic IEEE-754 `Float64` (`f64`) & `f32`** | `-ffp-contract=off`, canonical quiet NaNs (`0x7ff8000000000000` / `0x7fc00000`), total-order `Eq`/`Hash`/`Ord`, pure-C17 freestanding `trunc`/`floor`/`ceil`/`fma`/`fmaf` + zero-`malloc` locale-independent decimal float parse/format (`runtime/rain_rt_float.c`), and bidirectional hardware `MXCSR`/`x87cw`/`FPCR` save/canonicalize/restore across Rain-to-C FFI, C-to-Rain `extern "C" fn` callbacks, and `export fn` library entrypoints | Lean 4 `Ieee64` & `Ieee32` canonicalization and total-order lemmas + differential `<math.h>`/`strtod` & comma-locale tests | Host CPU IEEE-754 compliance and `clang` `-ffp-contract=off` lowering |
| **C-ABI FFI supply-chain, foreign-callback & `export fn` library boundary integrity (`with Ffi`, `rain build --lib`)** | Per-package `rain.ffi.json` SHA-256 pinning (`.c`/`.m` sources, `.a` archives, `-MMD` headers), default `"strict"` `nm`/`objdump`/Mach-O constructor (`.init_array`/`__mod_init_func`/ObjC `+load`) & unlisted-global bans, root-only `"profile": "native_init"` enforcement, entry-only `export fn` C-ABI/capability validation + symbol-hiding `.a`/`.so`/`.dylib` packaging, and `rain_foreign_enter` `foreign_floor` trap barrier + `NULL`/`INT32_MAX` `Slice(r)` checks + capability/fiber detachment on `extern "C" fn` trampolines and `export fn` wrappers (`cli/cli_ffi.rain`, `cli/cli_build.rain`, `src/emit_c.c`, `runtime/rain_rt_cap.c`) | Automated SHA-256 & dependency-profile verification (`rain ffi pin --check`, `rain audit` `c_exports`), Mach-O/ELF symbol-visibility inspection, and ASan/UBSan/TSan C17, C++20, and Rust foreign-`pthread` suites | **Functional & memory safety inside foreign C/ObjC/C++/Rust host or library code (including validity of non-NULL `Slice(r)`/`read`/`inout` pointers passed into `export fn`, custom `Rain_CoreHooks` callbacks, and root `native_init` pre-`main` constructors) is NOT verified by Rain** (external trust assumption) |
| **Application functional correctness & crash recovery** | Inline `test` blocks + built-in deterministic fault simulator (`rain sim` VOPR: `net,files,clock,oom,sched,crash` + `--shrink`) | Multi-hundred/thousand-seed sanitized VOPR soaks + application linearizability oracles (e.g., `rainkv`, `raindb`, `drain`) | Simulation tests bounded finite fault schedules; it is not a universal deductive proof of arbitrary functional specifications |

---

## 2. Trusted Computing Base (TCB)

When you compile and run a native Rain binary, the following components are trusted:

1. **Stage-0 C17 compiler (`src/`):** Lexer, parser, type/mode/region/linear/effect checker, Wuffs/LUF interval prover, monomorphizer, and C17 emitter.
2. **Stage-0 C17 runtime (`runtime/`):** Split into freestanding pure-C17 `librain_rt_core.a` (`rain_rt_core.{h,c}` + `runtime/rain_rt_float.c`: integer/IEEE-754/bytes/slice/wire primitives, locale-independent float parse/format, `Rain_CoreHooks`, 16B-aligned bump arena; zero POSIX headers or undefined external symbols), POSIX/hosted `librain_rt_os.a` (`rain_rt.h`, `rain_rt_cap.c`, `Cown` lock sorting, M:N cooperative fiber scheduler over `epoll`/`kqueue`, OS capability wrappers, and deterministic simulator runtime), and zero-sysroot WebAssembly shims `librain_rt_wasi.a` / `librain_rt_wasm.a` (`rain_rt_wasm.{h,c}`, `rain_rt_wasm_cap.c`: 16B-aligned coalescing linear-memory allocator, single-threaded cooperative `scope`/`spawn` & non-blocking `Cown` scheduler, and `wasi_snapshot_preview1` capability bindings; `isolate` (`R502`) and blocking `when { retry }` (`R607`) are rejected at compile time on `wasm32-*` targets so the host Wasm VM acts as the fault-isolation boundary).
3. **Host C toolchain & platform:** `clang`, `ar`, system linker, libc, kernel, and CPU hardware.
4. **Native Rain CLI driver (`cli/`):** Dependency resolution (`cli_pkg.rain`), FFI manifest enforcement (`cli_ffi.rain`), cache management (`$RAIN_CACHE_DIR`), certificate provenance checks (`cli_certs.rain`), and `rain audit` (`cli_audit.rain`).
5. **External Lean evaluator & kernel (when `--verify-lean` is used):** Lean `v4.36.0` (`lean-toolchain`), where `formal/RainCore.lean` is kernel-checked and SHA-256-locked (`44` theorems, `207` defs, constructive/`propext` axioms, `20/20` tamper checks via `formal/kernel_check.py --test-tamper`), and per-site certificates are evaluated via `lean --run` (`rain verify-certs` / `cli/cli_certs.rain`) over the kernel-verified `RainCore.olean` (not per-certificate kernel proof-term replay).
6. **Linked foreign code & host callers (`with Ffi`, `export fn` / `rain build --lib`, macOS `"frameworks"`, and root `"profile": "native_init"`):** Every `extern` C/ObjC symbol, foreign host caller invoking an `export fn` library entrypoint, linked macOS system framework, and root-only `native_init` archive listed in `rain.ffi.json` is an **unchecked trust edge** for memory safety and side effects (`rain audit` enumerates `c_exports`, `ffi.frameworks`, `ffi.native_init_libraries`, and `tcb` warnings explicitly while hard-rejecting `"native_init"` and `export fn` in any transitive dependency). Rain pins source/archive/header digests, enforces default `"strict"` constructor bans, localizes non-exported symbols in `--lib` builds, and guards `extern "C" fn` and `export fn` boundaries against cross-frame `longjmp`, `NULL` `read`/`inout` or `> INT32_MAX` `Slice(r)` inputs, ambient capability inheritance, and FP-state corruption, but cannot prove foreign C/ObjC/C++/Rust memory pointers or bodies safe.

---

## 3. Explicit Non-Guarantees

Rain explicitly does **not** claim to prevent:

- **Arbitrary functional bugs:** Rain's static proofs cover memory, linearity, regions, effects, and bounds/overflow safety—not domain-specific postconditions (e.g., that a sorting algorithm preserves a permutation or a distributed protocol preserves linearizability). Use `rain test`, `rain sim` VOPR, and differential testing for functional correctness.
- **Stack exhaustion or OS OOM kills:** Recursive call depth and heap limits depend on host OS configuration; `isolate` catches Rain runtime traps, not arbitrary OS `SIGKILL` or kernel OOM-killer terminations.
- **Foreign C undefined behavior:** Any `with Ffi` C function can corrupt process memory, bypass Rain's effect system, or trigger UB. Always audit the `ffi` section of `rain audit --json`.
- **Constant-time / side-channel security:** `slice_ct_eq` provides constant-time byte comparison, but Rain does not verify general timing or microarchitectural side-channel freedom across compiled programs.
- **Hostile build environments:** Compromised `$RAIN_CACHE_DIR`, host compilers (`clang`), or unpinned local build scripts are outside the threat model.

---

## 4. Auditing Any Binary with `rain audit`

Before shipping or deploying a Rain service, inspect its trust surface in one command:

```bash
# Human-readable trust receipt
rain audit examples/workloads/http_gateway.rain

# Machine-readable JSON trust receipt including Wuffs/LUF certificate counts
rain audit --json --certs examples/workloads/http_gateway.rain

# Full audit including Lean 4 verification of emitted Wuffs/LUF certificates
rain audit --json --certs --verify-lean examples/workloads/http_gateway.rain
```

`rain audit` exits non-zero if `rainc check` fails, any `rain.ffi.json` SHA-256 digest is stale/tampered, `--certs` emission fails `R902` completeness, or `--verify-lean` fails Lean 4 certificate/provenance evaluation.
