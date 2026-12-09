# Rain v0.8 Consolidated Pressure-Test Report (`Phase 0` – `Phase 3`)

This report consolidates all verified engineering results, measurements, formal proofs, diagnostic repair checks, and blind external-agent trial findings across **Rain v0.8 (`Phase 0` – `Phase 3`)**, completing the locked [Rain v0.8 macro roadmap](16-v08-architecture-plan.md). All local measurements were executed on Linux x86-64 (8 vCPUs, Linux 6.12.115, Clang 18.1.3, Lean 4.36.0, GNU Bison 3.8.2, OpenSSL 3.0.13), with dual-OS CI (`ubuntu-latest` + `macos-latest`) gating every phase.

---

## 1. Executive Summary of Rain v0.8 (`Phase 0` – `Phase 3`)

| Phase | Headline Deliverable | Verified Result |
| --- | --- | --- |
| **Phase 0 (`v0.8-0`)** | Fast/Full CI split, FFI `MXCSR`/`FPCR` guard, legacy `cown_new` removal, doc sync | `--tier fast` PR loop with 0 skipped safety/formal/TSan/sanitizer gates; automatic x86-64 `MXCSR`/`x87cw` & AArch64 `FPCR` save/restore around `extern fn ... with Ffi` (verified with rounding/FTZ corruption test); leaking 1,024-slot `g_rain_cown_pool_*` deleted (`cown_new` rejected with `R308`). |
| **Phase 1 (`v0.8a`)** | Work-stealing M:N fiber overhaul, async DNS, bulk `inout ByteBuf` FFI, TLS 1.3 keep-alive | **`17.4×`** TLS 1.3 loopback throughput speedup (`70.80 -> 1,230.77 MiB/s`); **`5,000`** simultaneous live loopback connections (`7,781.9 conn/s`) and **`10,000`** live fibers under ASan/UBSan + leak check; **`20.2×`** BSS reduction on `v07a_mn_fibers.rain` (`2.83 MiB -> 143.1 KiB`) and **`11.0×`** on `edge_proxy.rain`; **`-16.2 MiB` (`-21.5%`)** peak RSS at 1,050 live TLS 1.3 connections; **`7,741.8 req/s`** persistent HTTP/1.1 keep-alive over TLS 1.3; **`82,062`** distinct TLA+ fiber states + dual negative ablations ([Phase 1 report](17-v08-phase1-results.md)). |
| **Phase 2 (`v0.8b`)** | Arena-grown compiler tables, `map_err` + typed `std/`/`Tls` errors, Lean 4 Wuffs/LUF `--emit-certs` | **`4.19×`** `1x -> 8x` compile scaling (`44.5 ms -> 186.4 ms`, gate `<= 20.0×`) + stress up to `260` locals, `104` match arms, `420` monos, `190` `Result`s, `1,260` decls; **`11`** zero-cost `Free` `derive(Eq)` error enums (`101/101` fallible `std/` signatures, **`0`** public `Result(..., Int)` in `std/`); **`184/184`** corpus Wuffs/LUF certificates verified by kernel-proved Lean 4 `RainCore.WuffsCert.check` (**`37/37`** locked theorems, **`187/187`** locked defs, **`17/17`** tamper checks + `8` negative JSON tamper tests) ([Phase 2 report](18-v08-phase2-results.md)). |
| **Phase 3 (`v0.8c`)** | Relocatable `rain` CLI & Homebrew packaging, `RepairSafety` harness, Blind v0.8 Agent trial | Out-of-repo installed prefix (`bin/rain`, `libexec/rain/rainc`, `share/rain/{tools,std,src}`) passing `version`/`new`/`init`/`check`/`test --sanitize`/`run`/`format`/`doc` (all 12 `std/` modules)/`lock`/`--emit-certs` with **0** prefix/repo bloat; **`18/18`** `RepairSafety` fix-hint tests across **`14`** diagnostic codes; blind agent built a `319`-line gateway passing `16/16` Lean-verified certs, `2/2` ASan/UBSan tests, and **`25/25`** fault-injected VOPR seeds (`1,239` events, `131` faults). |

---

## 2. Phase 3 (`v0.8c`) Engineering Outcomes

### 2.1 Installable Relocatable `rain` CLI & Packaging
- **Prefix layout & `RAIN_HOME` (`tools/rain.py`, `bin/rain`, `tools/install_prefix.py`):**
  - Clean POSIX `/bin/sh` launcher (`bin/rain`) resolves symlinks (including Homebrew Cellar symlinks) portably on macOS and Linux, passes `-B` to Python (0 `__pycache__` writes), and supports `RAIN_HOME` override.
  - `tools/install_prefix.py --prefix DIR` rejects in-repo prefixes, builds `-std=c17 -O3 -Wall -Wextra -Werror` `rainc` atomically into `<prefix>/libexec/rain/rainc`, and installs `bin/rain` and `share/rain/{tools,std,src}`.
  - When a prebuilt `<prefix>/libexec/rain/rainc` is present and `--sanitize` is not requested, `tools/rain.py` invokes it directly (instant startup, 0 compiler builds, content-hashed cache tags to prevent stale cache hits across upgrades); when `--sanitize` is requested or running from a source checkout, it compiles sanitized `rainc` transparently into `$RAIN_CACHE_DIR/toolchain/`.
  - `std.*` imports resolve from `<prefix>/share/rain/std/` from any working directory outside the repository.
- **New subcommands (`tools/rain_init.py`, `tools/rain_doc.py`):**
  - `rain version` (and `--version` / `-V`): prints `rain 0.8.0-dev (<os>-<arch>)` (strictly pre-1.0).
  - `rain init [DIR]` and `rain new <NAME>`: scaffolds zero-comment, canonically formatted `rain.toml`, `src/main.rain` (with an inline `test` block and bounded `pub fn`), and `.gitignore`, refusing to clobber existing projects. Project commands (`check`, `run`, `test`, `build`, `sim`, `format`, `doc`) default cleanly to the project's `src/main.rain` / `src/` when invoked inside a `rain.toml` directory without an explicit file argument.
  - `rain doc [--json] [--out DIR] FILE_OR_DIR`: uses zero-codegen `rainc inspect --json` to extract `pub` structs, enums, traits, consts, and functions (with signatures and effects) into Markdown (`INDEX.md` + per-module `.md`) or JSON — verified across all **12/12 `std/*.rain` modules**.
- **Homebrew distribution (`packaging/homebrew/rain.rb`):**
  - Ready-to-publish formula targeting macOS Apple Silicon and Linux (`ruby -c` verified), building via `tools/install_prefix.py` and shipping a full `test do` smoke check (`version`, `new`, `check`, `test`, `run`, `format --check`, `doc`).
- **Out-of-repo smoke test (`tests/pr8_phase3_cli.py`):**
  - Installs Rain into a fresh temporary prefix, verifies symlinked launcher and `RAIN_HOME` resolution, runs all subcommands via bare `rain` on `$PATH` from an unrelated `/tmp` directory, confirms prebuilt `rainc` skips `$RAIN_CACHE_DIR/toolchain` while `--sanitize` populates it cleanly, verifies out-of-repo `std.{Url,Base64,Math}` compilation and 12-module `rain doc --json`, and asserts **0 bytes** mutated in either the installed prefix or the git checkout.

### 2.2 Lightweight `RepairSafety` Diagnostic Fix-Hint Verification (`tests/pr8_phase3_repair.py`)
- Built an automated harness verifying **`18/18` real failure modes across `14` diagnostic codes** (`R002`×2, `R105`, `R201`, `R206`, `R305`, `R306`, `R307`, `R309`, `R501`, `R503`×2, `R504`×2, `R505`, `R604`, `R606`×2): every case asserts the exact diagnostic code, message tokens, and actionable `fix_hint`, applies the repair directed by `fix_hint` (dynamically extracting and executing the exact emitted `if ...` guard string on `R504`!), and proves `rain check --json` transitions cleanly to `ok: true`.
- **Real compiler `fix_hint` bugs uncovered and fixed in `src/`:**
  1. `src/check.c` (`R306`): `'try' error type mismatch` previously emitted a vague `"match function Result error type"`. Now formats concrete expected vs. actual error types and explicitly directs `convert <Got> to <Want> with map_err(expr, |e| { ... }) or match Result error type`.
  2. `src/interval.c` (`R504`): Index and subslice hints previously emitted `list_len(xs)` / `buf_len(buf)` / `bytes_len(b)` without the required `read` mode (non-executable Rain syntax!). Fixed via `len_arg_prefix` to emit `list_len(read xs)`, `buf_len(read buf)`, `bytes_len(read b)` vs. `slice_len(s)`.
  3. `src/interval.c` (`R503`): Fixed stray slash punctuation (`+%/ -%/ *%` -> `+%, -%, *%`) and added a struct-field-specific hint (`bind struct field to a local 'let' before guarding, ...`) surfaced by the blind trial.
  4. `src/check.c` (`R305` & `R309`): Surfaced by the blind trial — `R305` on missing struct fields now lists the struct's available fields in `fix_hint`, and `R309` now reports the callee name plus expected vs. actual argument counts.
  5. `src/parse.c` (`R501`): Added missing `Signal` to the unknown-effect hint list.

---

## 3. Blind v0.8 Agent Trial Telemetry & Fixes Landed

A fresh blind subagent (`blind-rain-dev`) was restricted strictly to a copy of `docs/REFERENCE.md` and the installed prefix `/tmp/rain-v08-blind-prefix/bin/rain` (zero access to `src/`, `std/`, `examples/`, `tests/`, `tools/`, `formal/`, or `docs/research/`).

### 3.1 Built Workload & Measured Results
- **Artifact:** `319`-line zero-comment authenticated JSON-over-HTTP ingestion mini-gateway (`mini_gateway/src/main.rain`) scaffolded via `rain new mini_gateway`.
- **Features exercised end-to-end:** Scoped `with cown` metrics (`u16`/`u8` compact fields), dynamic `spawn [metrics, req_id, take conn]` M:N fibers in an accept loop under `handle Net with IoUring` + `handle Clock with OsClock`, `derive(Eq)` domain error enum unifying `HttpError`, `UrlError`, `Base64Error`, `JsonError`, and `LogError` via linear-safe `map_err` (closures + named fn ref over `JsonDoc`, `ByteBuf`, `TcpStream`, `TcpListener`), Wuffs/LUF token slicing, `Log.write_event` + `Log.emit_stdio`, and two VOPR-tolerant inline tests.
- **Verification telemetry:**
  - **Iterations to first green `rain check`:** `7` compile iterations (`0` compiler crashes, `0` runtime/sanitizer bugs, `1` runtime test adjustment for undocumented `LogError.InvalidField` trigger, `25/25` VOPR seeds passed on the very first run).
  - **`rain check --emit-certs`:** **`16` certificates emitted** (`arith_safe=4`, `index_bounds=1`, `subslice_bounds=7` incl. concrete LUF edge `end#4 = off#2 + 4`, `width_fits=4`) — independently verified **`16/16 PASS`** by `formal/check_certs.py` (`RainCore.WuffsCert.check` in Lean 4).
  - **`rain doc --json`:** `12` exported symbols extracted (`1` struct, `1` enum, `10` functions).
  - **`rain test --sanitize --json`:** `2/2` tests passed under ASan + UBSan + `RAIN_CHECK_LEAKS=1` (`0` leaks).
  - **`rain run --sanitize`:** Printed valid structured JSON log line + `2`, exited `0`.
  - **`rain sim --seeds 25 --faults net,clock,oom,sched --rate 10 --sanitize --json`:** **`25/25` seeds passed** (`1,239` events observed, `131` faults injected, `0` deadlocks, `0` leaks).

### 3.2 Honest Friction Points Surfaced & Immediate Fixes Landed
1. **Undocumented `std.Http` view fields and helper signatures in `docs/REFERENCE.md`:** `HttpReqView[r]` and `HttpResView[r]` omitted field names, and `Http.write_response*`/`serve*`/`request*` omitted parameter lists, causing 3 of the 7 compile iterations. **Fixed immediately:** documented every `HttpReqView[r]`/`HttpResView[r]` field and full `std.Http` signatures in `docs/REFERENCE.md`, and upgraded `R305` (lists available struct fields) and `R309` (reports callee name and expected/got counts) in `src/check.c`.
2. **Undocumented `LogError.InvalidField` trigger & `read Bytes` types:** `Log.write_event` triggers `LogError.InvalidField` on invalid UTF-8 (not empty strings). **Fixed immediately** in `docs/REFERENCE.md`.
3. **Wuffs interval refinement nuances:** `if` refines local variables (not struct field paths like `m.ok_count`), `expect(...)` does not refine Wuffs intervals, and LUF tracks constant additive deltas `x = y + c`. **Fixed immediately:** documented in `docs/REFERENCE.md` and added a struct-field-aware `R503` `fix_hint` in `src/interval.c`.
4. **Minor reference & version polish:** Clarified `defer` block-local scope (not function `take` params), `/` and `%` (`with Panic`), `expect`/`expect_eq` scalar rules in `docs/REFERENCE.md`, and bumped `serverInfo.version` in `tools/rain_lsp.py` and `tools/rain_mcp.py` to `0.8.0-dev`.
5. **Remaining backlog item (honestly noted for v0.9):** `rainc inspect --json` (and therefore `rain doc` and `rain lsp` dot-completion) currently exposes struct/enum declaration headers (`pub value struct HttpReqView[r]`) without field/variant lists. Adding field/variant metadata to `src/inspect.c` is small and high-leverage for v0.9.

---

## 4. Codebase & Formal Verification Baseline at v0.8 Complete

- **Compiler (`src/`):** `28` C17 files (`32,273` LOC), **`994` C functions all `<= 70` lines**, **`789` paired/static assertions**, zero external dependencies, `-std=c17 -Wall -Wextra -Werror`, all lines `<= 100` cols, `0` code comments, `0` bytes repo build bloat.
- **Grammar (`grammar/rain.y`):** GNU Bison 3.8+ IELR(1) with `%expect 0` (`0` shift/reduce, `0` reduce/reduce conflicts).
- **Lean 4 (`formal/RainCore.lean`, `formal/kernel_check.py`, `formal/check_certs.py`):** **`37/37` locked theorems**, **`187/187` SHA-256-locked definitions**, **`17/17` negative tamper checks**, `0 sorry`, constructive/`propext` axioms only, **`184/184`** corpus Wuffs/LUF certificates (+ `16/16` blind-trial certs) verified by `RainCore.WuffsCert.check`.
- **TLA+ TLC (`formal/tla/`):** `RainCownRuntime` (`247` distinct states) + `RainFiberScheduler` (`82,062` distinct states + dual negative ablations), `0` deadlocks, `0` lost wakeups.
- **Stdlib, Workloads & Examples:** `12` pure-Rain `std/` modules (`0` public `Result(..., Int)`), `43` examples (`56` formatted `.rain` files total incl. `stage1/rainc1.rain`), `5` end-to-end systems workloads (`edge_proxy`, `http_gateway`, `telemetry_node`, `resp_db`, `raft_lite`) verified under ASan/UBSan + leak checking + TSan + VOPR simulation.

---

## 5. Honest Go / No-Go Recommendation: Stage-1 Self-Hosting Catch-Up in `v0.9`

### Current Reality
- `stage1/rainc1.rain` remains a clean, panic-free, zero-comment pure-Rain compiler covering the **v0.2 sequential subset** with verified bit-for-bit **Stage-2 == Stage-3** fixed-point parity.
- Meanwhile, Stage-0 (`src/`) grew to `32,273` LOC across v0.3–v0.8 (monomorphized generics, traits/`derive`, `wire`, `Map`/`Set`, `Float64`, SSO `Bytes`, closures, `isolate`, M:N work-stealing fibers, async DNS, `Signal`, bulk `inout ByteBuf` FFI, `map_err`, typed `std/` error enums, arena-grown tables, `--emit-certs`, and `inspect`).
- During v0.8 we intentionally deferred Stage-1 catch-up so we would not rewrite ~15k+ LOC twice while `std/` error enums and FFI buffers were still changing.

### Verdict: **CONDITIONAL GO — Phased Vertical-Slice Catch-Up in `v0.9` (NO-GO on a Single Big-Bang Rewrite)**

**Why NO-GO on a big-bang rewrite:**
- Porting all `32,273` LOC of `src/` (including ~15k LOC of C17 runtime template emitters in `emit_fiber.c`, `emit_sim.c`, `emit_sys.c`, `emit_v06.c`, `emit_rt.c`) into a monolithic `stage1/` PR would stall language/tooling improvements for weeks, duplicate fragile C string templates, and bloat CI compile times before Rain has incremental multi-module compilation inside Stage-1 itself.

**Why GO on phased `v0.9` Stage-1 slices (recommended execution order):**
1. **Prerequisite (`v0.9-0`, 1–2 days):** Emit struct fields and enum variants in `src/inspect.c` (closing the sole remaining blind-trial tooling gap in `rain doc` and `rain lsp` dot-completion) and publish the first tagged `v0.8.0` Homebrew tap release.
2. **Slice 1 (`v0.9a` — Frontend Parity for `std/`):** Upgrade `stage1/` (modularized into multiple `.rain` files using `rain.toml` + `std/` typed error enums + `Arena` tables!) to parse, check, and emit v0.3–v0.5 sequential features (`enum`/`match`, generics, `for`, `Float64`, `derive`, `Map`/`Set`, `wire`, SSO `Bytes`, `std/` imports) — exit gate: Stage-1 compiles all 12 `std/*.rain` test suites identically to Stage-0.
3. **Slice 2 (`v0.9b` — Closures, `map_err`, `isolate` & Concurrency Front-End):** Add v0.6–v0.8 frontend checking (`closure`, `map_err`, `isolate`, `with cown`, `spawn`, `--emit-certs`) while linking a shared audited C17 runtime archive (`.c`/`.a`) instead of duplicating ~15k lines of inline C runtime templates inside `.rain` string literals.
4. **Slice 3 (`v0.9c` — Self-Hosting Fixed-Point Gate):** Stage-1 compiles itself (`Stage-2 == Stage-3` bit-for-bit identical under ASan/UBSan + `RAIN_CHECK_LEAKS=1`) while dogfooding `std/`, typed error enums, `map_err`, and arena-grown tables.

**Explicitly keep deferred past `v0.9`:** `1.0.0` stability commitment, TPDE/Cranelift dev JIT, escaping heap closures, procedural macros, pure-Rain TLS 1.3 crypto, HTTP/2 & QUIC, and Windows support.
