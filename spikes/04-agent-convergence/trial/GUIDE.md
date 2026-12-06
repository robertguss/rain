# Rain Prototype — 1-Page Language Guide

Rain is a native, zero-GC, capability-safe systems language. **Zero code comments are allowed** (`//`, `#`, `/*` are syntax errors).

Check any file with:
```sh
RAIN_TELEMETRY_LOG=/tmp/rain-blind-telemetry.jsonl python3 spikes/04-agent-convergence/rain_proto.py --json FILE.rain
```

## 1. Types & Structs
- Built-in copyable (`Free`) types: `Int`, `Bool`, `Unit`.
- Built-in owned (move-only) types: `Bytes`, `Str`.
- Generic built-ins: `Result(T, E)`, `Arena(T)` (linear!), `Handle(T, r)` (region-branded arena handle), `Slice(r)` (region-branded byte slice), `Cown(T)` (deadlock-free concurrent owner).
- Struct declarations:
  - `value struct Span { start: Int, len: Int }` — copyable if all fields are copyable.
  - `struct RingBuf { cap: Int }` — owned (move-only).
  - `linear struct Socket { fd: Int }` — **must be consumed exact once** on every exit path (normal exit, `if`/`else`, `try`).
  - `arena struct Node { v: Int }` — stored inside `Arena(Node)`.
  - Region-parameterized view struct: `struct RequestView[r] { method: Slice(r), path: Slice(r) }`. Construct without `[r]`: `RequestView { method: m, path: p }` (regions are inferred).

## 2. Functions, Parameter Modes, and Inferred Regions
Every function specifies explicit modes on parameters (`read`, `inout`, or `take`; omitted defaults to `take`), an explicit `-> ReturnType`, and optional trailing effects (`with Net, Alloc, Panic`):
```text
extern fn slice_bytes[r](buf: read[r] Bytes, start: Int, len: Int) -> Slice(r)
fn parse_request[r](buf: read[r] Bytes) -> Result(RequestView(r), Int) {
    let m = slice_bytes(read buf, 0, 3)
    let p = slice_bytes(read buf, 4, 8)
    return ok(RequestView { method: m, path: p })
}
```
- **Call sites are flat** (no `borrow` blocks, no `[r]` arguments): `let view = try parse_request(read raw)`.
- Pass arguments matching the callee's mode: `read x`, `inout x` (requires `var x` or `inout` param), or `take x` (or bare `x` for copyable/free values).
- Never pass overlapping `inout`/`inout` or `inout`/`read` on the same variable in one call.
- A value referencing a local variable's region (`Slice(r)`, `RequestView(r)`, `Handle(T, r)`) **cannot escape** via `return` unless tied to a `[r]` parameter of the enclosing function, and cannot be sent via `spawn_send`.
- Handles created from `a1` (`Handle(Node, r)`) cannot be passed to a different arena `a2` (`R109`).

## 3. Statements, Linear Cleanup, and `Result`
- `let x = expr` (immutable), `var x = expr` (mutable), `x = expr` (reassignment).
- `return expr`, `ok(expr)`, `err(expr)`, `try expr` (unwraps `Result(T, E)`; requires enclosing fn to return `Result`, and checks no linear resource is leaked on the error path!).
- `if cond { ... } else { ... }` — linear values must be consumed consistently in both branches.
- Structured linear scope (recommended whenever `try` is used):
```text
with sock = try open_socket(port) {
    ...
    return ok(status)
} close close_socket(sock)
```
Do not manually consume `sock` inside the `with` block; `close close_socket(sock)` guarantees cleanup on both normal and `try` exit paths.

## 4. Concurrency & Lexical Effects
- **Deadlock-free shared mutable state (`Cown` + `when`):**
```text
when (acct_a, acct_b) {
    transfer(inout acct_a, inout acct_b)
}
```
Rules: all cowns in `when(...)` must be distinct (`when(a, a)` is an error); inside `when`, listed cowns are mutably unlocked (`inout`), non-`Free` or mutable outer variables cannot be captured (copyable immutable `Int`/`Bool` values are allowed), and `lock(...)` is forbidden.
- **Structured fork-join parallelism (`scope` + `spawn`):**
```text
scope {
    spawn [graph] { walk(read graph) }
    spawn [graph] { walk(read graph) }
}
```
Prefix mutable captures with `var` (`spawn [var buf] { ... }`). Sibling spawns cannot race on the same variable (`var x` + `x` or `var x` + `var x`).
- **Zero-coloring lexical effects (`with Net, Panic` + `handle`):**
Calling a function declared `with Net` or `with Panic` requires the caller to either declare that effect in its own `with ...` clause OR wrap the call in `handle Net with IoUring { ... }` (or `Blocking`). Functions without `with Panic` are statically panic-free.
