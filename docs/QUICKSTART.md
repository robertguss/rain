# Rain Quickstart & Known Limits (`0.14.0-dev`)

Get from zero to a statically checked native binary with mechanized core models, deterministic fault simulation, and audited C-ABI FFI in ~15 minutes. For AI coding agents, start with the `< 4k`-token CI-compiled [`docs/AGENT_SPEC.md`](AGENT_SPEC.md); see [`docs/THREAT_MODEL.md`](THREAT_MODEL.md) for the exact verification boundary and run `rain audit --json` to inspect any binary's trust surface.

---

## 1. Install Rain

**Requirements:** `clang`, `ar`, and `python3` (3.11+) on macOS (Apple Silicon or Intel) or Linux.

### Homebrew (Recommended)

```bash
brew install robertguss/tap/rain
rain version
```

### Prebuilt Relocatable Tarball (No Homebrew)

Download the archive for your host from [GitHub Releases](https://github.com/robertguss/rain/releases) (`rain-v0.13.0-aarch64-macos.tar.gz` or `rain-v0.13.0-x86_64-linux.tar.gz`):

```bash
VER=v0.13.0
TARGET=x86_64-linux
curl -fsSLO "https://github.com/robertguss/rain/releases/download/${VER}/rain-${VER}-${TARGET}.tar.gz"
curl -fsSLO "https://github.com/robertguss/rain/releases/download/${VER}/SHA256SUMS.txt"
sha256sum --ignore-missing -c SHA256SUMS.txt
tar -xzf "rain-${VER}-${TARGET}.tar.gz" -C "$HOME/.local" --strip-components=1
export PATH="$HOME/.local/bin:$PATH"
rain version
```

*(On macOS Apple Silicon, set `TARGET=aarch64-macos` and verify with `shasum -a 256 -c`.)*

### Build & Install from Source

```bash
git clone https://github.com/robertguss/rain.git
cd rain
python3 -B tools/install_prefix.py --prefix "$HOME/.local"
export PATH="$HOME/.local/bin:$PATH"
rain version
```

All compilation artifacts, runtime archives, and `.raini` interfaces live under `$RAIN_CACHE_DIR` (default `~/.cache/rain`). Rain writes `0` bytes of build artifacts into your project directory.

---

## 2. Your First Project

```bash
rain new hello_rain
cd hello_rain
rain check
rain test --sanitize
rain test --filter parse_port --sanitize
rain run
rain build --release -o /tmp/hello_rain
/tmp/hello_rain
```

`rain new` scaffolds:

- `rain.toml` — package metadata, `[package].src_dir = "src"`, and `[dependencies]`
- `src/main.rain` — entry module with an inline `test "..."` block
- `.gitignore`

Forward CLI arguments to your binary with `--`:

```bash
rain run -- --flag value
```

---

## 3. Everyday Idioms: Modes, Linear Cleanup, `try ... else`, & `std/`

Rain has no GC and no lifetime annotations at call sites. Every borrow or move is explicit (`read`, `inout`, `take`), heap value containers (`Bytes`, `List`, `Map`, `Set`, `ByteBuf`) are move-only `Owned` (auto-dropped deterministically and nestable, with optional early `*_free(take x)` / `with ... close`), side-effectful or handle-anchoring `Linear` resources (`Arena`, `Pool`, `File`, `Dir`, `TcpStream`, or user `linear struct`) are closed deterministically via `with ... close`, `defer`, or `errdefer` (for fallible constructors returning `Result`), `match read expr` inspects borrowed enums/Results without moving or cloning, and `try expr else err_val` maps errors lazily:

```rain
module Main

import std.Cli
import std.Str

derive(Eq)
enum AppError {
    BadArgs,
    Oom
}

fn parse_port(raw: read Bytes) -> Result(Int, AppError) {
    let sl = try bytes_slice(read raw, 0, bytes_len(read raw)) else AppError.Oom
    let trimmed = Str.trim(sl)
    return map_err(slice_parse_int(trimmed), |_| => AppError.BadArgs)
}

fn run_app() -> Result(Int, AppError) with Env, Stdio {
    with var argv = try Cli.collect_args() else AppError.Oom {
        if Cli.positional_count(read argv) == 0 {
            _ = stdio_write("usage: hello_rain <port>")
            return ok(8080)
        }
        let arg = try Cli.positional_at(read argv, 0) else AppError.BadArgs
        let port = try parse_port(read arg)
        return ok(port)
    } close list_free(take argv)
}

fn main() -> Int {
    handle Env with OsEnv {
        handle Stdio with OsStdio {
            match run_app() {
                ok(port) => {
                    print_int(port)
                    return 0
                }
                err(_) => {
                    _ = stdio_write_err("error: expected integer port")
                    return 2
                }
            }
        }
    }
}

test "parse_port trims whitespace and rejects non-numeric input" {
    let p = try parse_port("  9000 \n") else 1
    expect_eq(p, 9000)
    match parse_port("abc") {
        ok(_) => {
            expect(false)
        }
        err(e) => {
            expect(Eq.eq(read e, read AppError.BadArgs))
        }
    }
}
```

Inspect any standard library or dependency module directly from your terminal:

```bash
rain doc std.Str
rain doc std.Json
rain doc std.Http
rain doc std.Time
rain doc std.Rand
rain doc std.Regex
```

---

## 4. Deterministic Fault-Injection Simulation (`rain sim`)

Because every OS capability (`Net`, `Files`, `Clock`, `Env`, `Stdio`, `Entropy`, `Process`, `Signal`) enters through lexical effects and handlers, `rain sim` compiles the exact same code into a single-token deterministic cooperative scheduler and injects network partitions, file I/O errors, WAL torn writes, clock jumps, OOM failures, and scheduling interleavings:

```bash
rain sim --jobs 4 --seeds 100 --faults net,files,clock,oom,sched,crash --rate 15 --sanitize
```

For larger storage or distributed workloads, raise the deterministic VOPR event and virtual-file ceilings (defaults: `4096` events, `65536` bytes):

```bash
rain sim --jobs 4 --seeds 100 --max-events 32768 --max-file-bytes 1048576 --faults files,clock,oom,crash --rate 10 --sanitize
```

When a seed fails an invariant, re-run with `--shrink` to delta-shrink the failing fault schedule to a 1-minimal reproducer:

```bash
rain sim --seed 0x2a --faults net,files,clock,oom,sched,crash --rate 15 --shrink --sanitize
```

---

## 5. Multi-Package Dependencies & Audited C-ABI FFI

### Dependencies (`rain.toml` + `rain.lock`)

Declare local `path` or pinned 40-hex `git` dependencies in `rain.toml`:

```toml
[package]
name = "my_app"
version = "0.1.0"
src_dir = "src"

[dependencies]
rain_sqlite = { path = "../rain-sqlite" }
```

Lock build inputs (`.rain`, `rain.toml`, `rain.lock`, `rain.ffi.json`, `.c`, `.m`, `.h`, `.a`, and pinned FFI files — ignoring `README.md` and `.DS_Store`):

```bash
rain lock
rain doc --symbol open rain_sqlite.Sqlite --json
```

### Audited C-ABI FFI (`with Ffi` + `rain.ffi.json`)

Place `rain.ffi.json` at your package root next to `rain.toml` (or beside your binding module):

```json
{
  "pkg_config": ["sqlite3"],
  "system_libs": ["sqlite3"],
  "libraries": [
    {
      "name": "sqlite_shim",
      "source": "sqlite_shim.c",
      "sha256": "0000000000000000000000000000000000000000000000000000000000000000",
      "symbols": ["rain_sqlite_open", "rain_sqlite_close"]
    }
  ]
}
```

Pin or verify SHA-256 digests whenever you update a C shim or pinned header:

```bash
rain ffi pin
rain ffi pin --check
```

`extern fn ... with Ffi` supports exact-width and 64-bit scalars (`u8..u64`, `i8..i64`/`Int`, `f32`, `f64`/`Float64`), `Bool`, `-> Unit` (`void`), C17-layout `extern struct`s, nominal `ExternPtr(Tag)` handles, non-capturing `extern "C" fn(...)` callback trampolines, `Slice(r)`, `read Bytes`, and `inout ByteBuf`. Manifests also support macOS `"frameworks"` + SHA-256-pinned ARC `.m` shims and root-only `"profile": "native_init"` (flagged in `rain audit` and rejected in dependencies). Multiple FFI packages compose automatically with strict per-package symbol ownership, constructor audits, and bidirectional hardware FP-state guards across foreign calls and callbacks.

### Exporting Rain as a C/C++/Rust or WebAssembly Library (`export fn` + `rain build --lib` / `--target`)

Mark root-module entrypoints with `export fn` and build a standalone static archive (`.a`), shared library (`.so` on Linux, `.dylib` on macOS), or zero-sysroot WebAssembly module (`.wasm`) plus an auto-generated `<out>.h` C17/C++20 header:

```bash
rain build --lib --release src/lib.rain -o /tmp/libmy_codec.a
rain build --lib --shared --release src/lib.rain -o /tmp/libmy_codec.so
rain build --lib --release --target wasm32-unknown-unknown src/lib.rain -o /tmp/my_codec.wasm
rain test --target wasm32-wasip1 std/json.rain
```

`rain build --lib` bundles `librain_rt` with `-fPIC` and localizes all internal runtime/module symbols so only your `export fn` symbols are globally visible (multiple Rain `.a` archives link into the same C, C++, or Rust binary with zero symbol collisions). WebAssembly builds (`--target wasm32-wasip1` for WASI Preview 1 commands/tests/reactors inside `wasmtime`, and `--lib --target wasm32-unknown-unknown` for `0`-import browser/edge `.wasm` modules exporting `memory`, `rain_wasm_alloc`, `rain_wasm_free`, and your `export fn`s) require only LLVM `clang` + `wasm-ld` (`wasmtime` for `run`/`test`) with zero `wasi-sdk` download. Every `export fn` automatically enforces Rain's `foreign_floor` trap barrier, unwind cleanup, and NaN/FP-state canonicalization guards.

---

## 6. Editor Support & Agent Tooling

- **Low-token agent spec:** Read [`docs/AGENT_SPEC.md`](AGENT_SPEC.md) (`< 4k` tokens, CI-compiled from compiler and `std/*.rain` sources), then query exact signatures with `rain doc --symbol NAME std.Mod --json` or `rain inspect --symbol NAME FILE`, and run zero-disk speculative checks via `rain check --stdin --virtual-path FILE --json`.
- **LSP & Editor configs:** Point your editor's Rain client at `rain lsp` (hover, go-to-definition, references, diagnostics, behavior-preserving quick-fix code actions powered by `rainc --json` `suggested_edits`, completions, formatting). Copy-pasteable Neovim (`vim.lsp.config`), Helix, Zed, and VS Code setups live in [`editors/vscode/README.md`](../editors/vscode/README.md).
- **VS Code syntax highlighting:** Install or copy [`editors/vscode/`](../editors/vscode/) into `~/.vscode/extensions/rain-lang`.
- **Canonical formatting:** `rain format --write` (and `rain format --check --forbid-comments --json` in CI).
- **Semantic & capability diff:** `rain diff OLD.rain NEW.rain --json` highlights exported signature changes and live OS capability handler escalations.
- **MCP server:** `rain mcp` exposes 8 read-only/formatting tools (`rain_check`, `rain_doc`, `rain_inspect`, `rain_test`, `rain_sim`, `rain_diff`, `rain_format`, `rain_audit`) over stdio JSON-RPC with `RAIN_MCP_TIMEOUT` enforcement.

---

## 7. Known Limits

Rain `0.14.0-dev` is an **experimental pre-1.0 release** (unbounded `0.<minor>.<patch>` SemVer per [`docs/CHARTER.md`](CHARTER.md#3-versioning-policy)). Be aware of these current boundaries before adopting it:

1. **Syntax and `std/` APIs are not frozen.** Breaking improvements may land between `0.x` releases until an explicit human `1.0.0` decision.
2. **Platforms:** Native builds support **macOS (Apple Silicon & Intel) and Linux** (Windows is not supported). Cross-compilation supports **`wasm32-wasip1`** (WASI Preview 1 `Stdio`/`Clock`/`Entropy`/`Env` + single-threaded cooperative `scope`/`spawn`; `isolate` (`R502`) and blocking `when { retry }` (`R607`) are rejected at compile time on `wasm32-*`, live POSIX sockets/files/processes return `err(9)`, and runtime traps terminate the Wasm instance after LIFO cleanups) and **`wasm32-unknown-unknown`** (`--lib` zero-import `export fn` modules).
3. **Reserved keywords:** `handle` and `close` are globally reserved keywords (`handle Net with ...`, `with ... close ...`), so identifiers like `fn close(...)` or field `handle` must use names such as `close_db` or `hid`.
4. **No escaping heap closures, proc macros, or `build.rs`.** Non-capturing `fn(...)` and `extern "C" fn(...)` pointers are `Free` storable values, while capturing closures (`|x| => expr` and `|x| { ... }`) are stack/scope-bound and cannot be returned or stored in structs/containers (`R105`).
5. **Linear container elements:** Move-only `Owned` types (`Bytes`, `List(T)`, `Map(K, V)`, `Set(K)`, `ByteBuf`, and structs/enums owning them) nest and auto-drop cleanly inside `List(T)` / `Map(K, V)` / `Arena(T)` / `Pool(T)`, while `Linear` handles (`Arena`, `FrozenArena`, `Pool`, `File`, `Dir`, `TcpStream`, custom `linear struct`s) remain explicitly scoped via `with ... close` / `defer` / `errdefer` rather than stored inside dynamic containers (`R303`).
6. **Networking & TLS:** `std.Http` implements HTTP/1.1 (including concurrent `Evented` fiber `serve_concurrent`, keep-alive pipelining, Slowloris/idle deadlines, custom headers, and linear `HttpConn` bounded streaming request/chunked response bodies; no HTTP/2 or QUIC). TLS 1.3 ships as the standalone SHA-256-pinned [`rain-crypto`](https://github.com/robertguss/rain-crypto) package (`subdir = "tls"`, alongside the in-repo OpenSSL 3 FFI reference under [`examples/tls_kit/`](../examples/tls_kit/)); `rain sim` runs TLS workloads over a deterministic plaintext transport while native runs exercise real TLS 1.3.
7. **Formal verification trust boundary:** Rain's `44` locked Lean 4 theorems (`207` locked defs, `20` tamper checks), `2` TLA+ TLC models, and multi-module `--emit-certs` Wuffs/LUF proofs (`5/5` provenance tamper checks) verify abstract models and per-site arithmetic/bounds deductions; the zero-dependency C17 compiler (`src/`) and runtime (`runtime/`) remain in the trusted computing base (verified under ASan, UBSan, TSan, differential fuzzing, and mutation-tested VOPR).
