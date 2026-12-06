# Rain Language Reference (v0.3)

This reference defines the Rain v0.3 syntax and static semantics locked by [`CHARTER.md`](CHARTER.md) and verified by the Bison IELR(1) grammar in [`grammar/rain.y`](../grammar/rain.y).

---

## 1. Lexical Rules

- Strict UTF-8 source. Whitespace (`space`, `\t`, `\r`, `\n`) separates tokens and has no other significance.
- **Line comments & `--forbid-comments`:** Single-form `// ...` line comments extend to end-of-line and are ignored by default (`/*`, `#`, and `--` are lexical errors). Passing `--forbid-comments` turns `//` into an `R001` error for zero-comment agent/CI workspaces (enforced across Rain's own repository).
- Identifiers match `[A-Za-z_][A-Za-z0-9_]*`. Case is significant.
- Reserved keywords: `module`, `import`, `pub`, `value`, `linear`, `arena`, `struct`, `enum`, `const`, `extern`, `fn`, `test`, `let`, `var`, `if`, `else`, `while`, `match`, `return`, `try`, `with`, `close`, `defer`, `when`, `cown`, `retry`, `yield`, `isolate`, `handle`, `scope`, `spawn`, `read`, `inout`, `take`, `ok`, `err`, `true`, `false`, `and`, `or`, `not`. Contextual modifiers: `wire(le)` / `wire(be)` before `struct`, and storage-only integer field widths `u8`, `u16`, `u32`, `i8`, `i16`, `i32`, `i64`.
- Integer literals are base-10 sequences (`0`, `42`); character literals are single-quoted ASCII/escape bytes (`' '`, `'\n'`, `'a'`, `'\''`) with type `Int` in `[0, 255]`; `()` is the `Unit` literal; string literals are double-quoted with `\n`, `\r`, `\t`, `\0`, `\"`, `\\` escapes, and `str_slice("...")` creates a zero-copy `.rodata` `Slice(static)` assignable to any `Slice(r)`.

---

## 2. Type Taxonomy (Explicit Copyability & Resource Rules)

Every Rain type belongs to exactly one ownership class:

| Class | Types | Semantics |
| --- | --- | --- |
| **`Free`** *(copyable)* | `Int`, `Bool`, `Unit`, `Slice(r)`, `WireView(T, r)`, `Handle(T, r)`, `PoolHandle(T, r)`, `Cown(T)`, `wire(le/be) struct`, `value struct` (with all-`Free` fields), region view `struct Name[r]` (with all-`Free` fields) | Freely duplicated; may be passed bare or with `read`; immutable `Free` values may be read inside `when(...)`. |
| **`Owned`** *(move-only)* | `Bytes`, plain `struct`s (containing any non-`Free`, non-`Linear` field) | Single owner; passing by `take` moves ownership and invalidates further use; auto-reclaimed at scope exit. |
| **`Linear`** *(must-consume)* | `Arena(T)`, `FrozenArena(T)`, `Pool(T)`, `List(T)`, `ByteBuf`, `TcpListener`, `TcpStream`, `linear struct`s, any struct or `Result` wrapping a `Linear` type | Must be consumed **exact once** on every path (normal exit, `if`/`else`, `try`, `match`). Never silently dropped. |

### Region-Branded Subclasses & Borrowing
1. **Interior Pointer Views (`Slice(r)` and structs containing `Slice(r)`):** Borrow memory directly from an owner. While live (until their **non-lexical last use** in the current block), the owner cannot be mutated (`inout`), reassigned, or moved/freed (`take`). Once a view has no remaining uses in the block or enclosing loops, the owner is released automatically without extra brace scopes.
2. **Monotonic Arena Handles (`Handle(T, r)` into `Arena(T)` / `FrozenArena(T)`):** Region-branded index tokens. Monotonic arenas (never calling `arena_remove`) support direct infallible indexing (`a[h]`, `a[h].field = v`, `a[h].field +%= 1`) with zero `Result` unwrapping and zero generation checks (`R109` rejects mixing `arena_remove` and `a[h]` on the same arena). Calling $O(1)$ `freeze(take a)` converts a monotonic `Arena(T)` into a `FrozenArena(T)` that preserves all existing `Handle(T, r)` validity and can be shared read-only across `scope { spawn [fa, h1, h2] { ... } }` threads with zero locks. **`freeze(take a)` works directly with `defer arena_free(take a)`**: `freeze` nulls `a`'s internal pointers so `defer arena_free(take a)` frees `a` on early `try` failure before `freeze` and becomes a safe no-op after `freeze` transfers ownership (custom `defer` closers are rejected with `R205`). `Arena(T)`, `Pool(T)`, and `List(T)` element types cannot be linear or region-borrowed (`R303`).
3. **Removable Pool Handles (`PoolHandle(T, r)` into `Pool(T)`):** Generational slab with immediate ABA-safe slot reuse; `pool_get`/`pool_set`/`pool_remove` return `Result` and reject stale/cross-pool handles (`R109`).
4. **Local Field-Path Disjointness:** Distinct struct field paths (`inout p.a, inout p.b` or `inout p.a, read p.b`) are permitted in the same call while overlapping prefixes (`inout p, read p.a` or `inout p.a, inout p.a`) are rejected (`R107`).

### Monomorphized Generics, Compact Storage Widths & Zero-Copy `wire(le/be)` Structs
- **Monomorphized Generics (`[T, U, r]`):** `struct`, `enum`, and `fn` declarations may mix uppercase type parameters (`T`, `U`) and lowercase region parameters (`r`) inside `[...]`. Type applications use `Name(TypeArgs)` in types, optional explicit `Option(Int).None` / `Pair(Int, Bool) { ... }` in expressions, and automatic type inference on generic function calls, struct literals, and `match` patterns. `let x: Type = ...` and `var x: Type = ...` accept optional explicit type annotations.
- **Storage-Only Compact Integer Widths (`u8`, `u16`, `u32`, `i8`, `i16`, `i32`, `i64`):** All expressions, locals, and function parameters stay pure cast-free signed 64-bit `Int`. Compact widths are permitted strictly on `struct` and `wire(le/be) struct` fields:
  - Reading a compact field widens losslessly to `Int` and seeds Wuffs with the field's exact interval (`u8`: `[0, 255]`, `u16`: `[0, 65535]`, `u32`: `[0, 4294967295]`, `i8`: `[-128, 127]`, `i16`: `[-32768, 32767]`, `i32`: `[-2147483648, 2147483647]`, `i64`: `[INT64_MIN, INT64_MAX]`).
  - Writing or initializing a compact field requires Wuffs to prove the `Int` fits within the field's exact interval (otherwise `R505`; guard with `if` or mask with `&`), emitting zero runtime checks and zero silent truncation.
- **Zero-Copy `wire(le)` / `wire(be)` Structs & `WireView(T, r)`:** Packed, alignment-1, explicit-endian, padding-free `Free` structs whose fields are restricted to compact integer widths or nested `wire` structs (`R303`) and must be non-empty, acyclic, and `<= 1 MiB` (`R311`). Exact signatures: `wire_size(T) -> Int` (compile-time constant byte size), `wire_view(T, Slice(r)) -> WireView(T, r)` (zero-check when Wuffs proves `slice_len(s) >= wire_size(T)`, e.g. via `if slice_len(s) >= wire_size(T)` or inline `let seg = buf[off .. off + wire_size(T)]`, else `R504`), `wire_view_checked(T, Slice(r)) -> Result(WireView(T, r), Int)`, `wire_append(inout ByteBuf, T) -> Result(Unit, Int)`, `wire_to_bytes(T) -> Result(Bytes, Int)`, and `wire_decode(T, Slice(r)) -> Result(T, Int)`. Reading `v.field` decodes unaligned bytes with endian swap (`memcpy` + `bswap`, zero alignment UB).

### Zero-GC Fault Containment (`isolate { ... }`)
- `let r = isolate { ... yield val }` evaluates a panic-capable block into `Result(T, Int)` while discharging `with Panic` lexically.
- Static isolation barriers (`R608`): an `isolate` block cannot mutate outer `var`s, cannot acquire or capture outer `Cown`s, cannot run `scope`/`spawn` (directly or transitively), cannot use `return`/`try`/`expect`, and cannot yield `Linear` or local-region-borrowed values. Unmanaged live linear locals across any panic-capable call or unproved trapping op are statically rejected (`R201`).
- On any trap (division by zero `err(90)`, signed overflow `err(91)`, byte-range trap `err(92)`, explicit diverging `panic(code)` returning `err(code)`), Rain unwinds all local `with`, `defer`, `with cown` resources, active `handle` frames, and held `when` locks in strict LIFO order via a thread-local cleanup stack with zero leaked bytes and zero poisoned outer state.

---

## 3. Declarations

```text
value struct Span { start: Int, len: Int }
linear struct Socket { fd: Int }
arena struct TaskNode { id: Int }
struct RequestView[r] { method: Slice(r), path: Slice(r) }

extern fn open_socket(port: Int) -> Result(Socket, Int) with Net
extern fn close_socket(s: take Socket) -> Unit
extern fn slice_bytes[r](buf: read[r] Bytes, start: Int, len: Int) -> Slice(r)

fn parse_request[r](buf: read[r] Bytes) -> Result(RequestView(r), Int) {
    let m = slice_bytes(read buf, 0, 3)
    let p = slice_bytes(read buf, 4, 8)
    return ok(RequestView { method: m, path: p })
}
```

- Parameter modes: `read` (immutable borrow), `inout` (exclusive in-place mutation), `take` (owned/linear move; default when omitted).
- Region parameters `[r]` appear only on declarations that return a region-branded value or tie a handle to an arena (`read[r]`, `inout[r]`). **Call sites never write `[r]`** — regions are inferred automatically.
- Effect clauses (`with Net, Alloc, Panic`) follow `-> ReturnType`. Omitting `Panic` statically guarantees the function cannot trap or overflow. `Panic` cannot be caught via `handle` (`R501`); use `isolate { ... }` instead.

---

## 4. Statements & Expressions

- Bindings & mutation: `let x = expr` (immutable), `let Name { field: x, other: _ } = expr` (exhaustive struct/linear destructuring; `_` is forbidden on linear fields), `var x = expr` (mutable), `x = expr`, in-place field/index mutation (`st.pos = expr`, `xs[i] = expr`, `buf[i] = 'H'`) and compound assignment (`+=`, `-=`, `+%=`, `-%=`, Wuffs overflow/bounds-checked via `R503`/`R504`), `_ = expr` (explicit discard of non-linear `must_use` values such as `Result`).
- Data-carrying `enum` & exhaustive `match`: `enum E { A, B(Int, Int) }` (auto-classified `Free`/`Owned`/`Linear` from payload types; cannot carry local `@`-region borrows or scoped cowns), constructed with `E.A` / `E.B(1, 2)` and matched via statement-level exhaustive `match scrutinee { E.A => { ... } E.B(x, y) => { ... } }` (supporting enums, `Result` `ok(v)`/`err(e)`, `Bool`, `Int`/char literals, and `_`; `R312` non-exhaustive/duplicate arms, `R203` linear-arm consistency).
- Entry point & printing: Executable modules define `fn main() -> Int` (returning process exit code `0` on success). `print_int(Int) -> Unit`, `bytes_print(read Bytes) -> Unit`, and `slice_print(Slice(r)) -> Unit` write to stdout with a trailing `\n` (debug/CLI output without `with Stdio`; structured capability-gated output uses `stdio_write(read Bytes) -> Int with Stdio`).
- Top-level `const` declarations: `[pub] const NAME: Type = const_expr` (`Int`, `Bool`, `Bytes`, `Slice(static)`), folded at compile time into Wuffs intervals.
- Flat linear `defer`: `defer close_fn(take x)` marks a block-local linear resource managed (`R205` on premature consume, `R204` on invalid/`with Panic`/outer-scope closer) and executes closers in strict LIFO order on normal exit, `return`, `try`, `expect`, and `isolate` trap unwinding.
- Control flow: `if cond { ... } else { ... }`, `while cond { ... }`, `return expr`. To keep the grammar LR(1) conflict-free, struct literals are written `Name { field: expr }` in expression position and must be parenthesized (`(Name { ... })`) or bound with `let` before `{` in `if`/`while`/`match` conditions and `with` / `with cown` initializers.
- Fallible propagation: `try expr` unwraps `Result(T, E)` inside a `Result`-returning function, checking that zero unmanaged linear resources exist on the early-return path.
- Structured linear scope (uniform mutability & `take`):
  ```text
  with var sock = try open_socket(port) {
      let n = try sock_read(read sock)
      return ok(n)
  } close close_socket(take sock)
  ```
  Use `with sock = ...` for read-only scoped linear resources and `with var sock = ...` when `inout sock` is needed.
- Concurrency & effects:
  - `with cown name = init { ... } [close fn(take name)]` allocates a stack-framed `Cown(T)` with guaranteed mutex destruction and optional linear closer (allowing Cowns to own `List`, `Arena`, `Pool`, `ByteBuf`), statically preventing scope escape via return, struct/enum literals, unregioned vars, or `Cown`-returning/`inout` helpers (`R101`).
  - `when (read a, inout b) { ... } or when (read c) { ... }` acquires each arm's `Cown`s in canonical ascending lock order. To prevent dynamic `inout` aliasing across `when` boundaries with zero runtime panics, any arm acquiring two same-type `Cown(T)`s where at least one is `inout` must prove them distinct — automatically satisfied for distinct `with cown` scopes (`@a != @b`) or via a flow-sensitive `cown_id(a) != cown_id(b)` guard (otherwise `R603`). Supports Guard-Before-Mutate `retry` (`R607` if called after mutating a cown in the same arm or outside `when`) backed by a zero-spin 64-bit monotonic `version` wait-ticket condvar protocol, and value-producing `when` via `yield expr` (legal inside nested `if`/`match` branches) on the RHS of `let`/`var`/`=`/`return`.
  - `scope { spawn [snap] { ... } spawn [var part] { ... } }` runs structured fork-join tasks, rejecting sibling mutable/shared capture races.
  - `handle Net with IoUring { ... }` discharges the `Net` effect lexically without `async`/`await` coloring.
- Expressions support standard precedence (tightest first): primary / postfix (`.field`, `[index]`, call), unary (`-`, `not`, `~`, `try`), multiplicative (`*`, `*%`, `/`, `%`), additive (`+`, `+%`, `-`, `-%`), bitwise shift (`<<`, `>>`), bitwise `&`, `^`, `|`, comparisons (`==`, `!=`, `<`, `<=`, `>`, `>=`), `and`, `or`. Bitwise shifts are defined with zero C UB for all shift widths, and `x & nonneg_const` tightens the Wuffs interval to `[0, nonneg_const]`.
  - **Wuffs-style $O(n)$ Interval & Bounds Verification:** Plain `+`, `-`, `*`, and unary `-` are statically proved overflow-free in 64-bit signed `Int` via forward 128-bit interval and relational flow-fact propagation (`R503` if unproved without `with Panic`; trapping helpers eliminate C signed-overflow UB under `with Panic`). Wrapping arithmetic is explicit (`+%`, `-%`, `*%` modulo $2^{64}$). Direct container indexing `xs[i]` on `Slice(r)`, `Bytes`, `ByteBuf`, and `List(T)` is statically proved in-bounds `[0, len)` (`R504` if unproved) and emits zero runtime bounds checks. Direct subslicing `xs[a .. b]` on `Slice(r)`, `Bytes`, and `ByteBuf` proves `0 <= a <= b <= len(xs)` (`R504`), inherits borrow regions, and propagates exact length `b - a` into Wuffs. Checked arithmetic (`add_checked`, `sub_checked`, `mul_checked`, `div_checked`, `div_floor`, `div_ceil`, `div_exact`) returns `Result` with zero `Panic` effect; trapping `/` and `%`, plus explicit `panic(code)`, require `with Panic`.
- Built-in memory, concurrency & effect primitives (all panic-free; fallible ops return `Result(T, Int)` where `err(1)` = bounds/not-found/invalid-arg, `err(2)` = capacity/OOM, `err(10)` = simulated file fault, `err(11)` = simulated net fault):
  - `Bytes` & `Slice(r)`: `bytes_len(read Bytes) -> Int`, `bytes_print(read Bytes) -> Unit`, `bytes_push_byte(inout Bytes, Int) -> Result(Unit, Int)`, `bytes_byte_at(read Bytes, Int) -> Result(Int, Int)`, `bytes_eq(read Bytes, read Bytes) -> Bool`, `bytes_append(inout Bytes, read Bytes) -> Result(Unit, Int)`, `bytes_append_int(inout Bytes, Int) -> Result(Unit, Int)`, `bytes_slice(read[r] Bytes, Int, Int) -> Result(Slice(r), Int)`, `bytes_from_slice(Slice(r)) -> Result(Bytes, Int)`, `str_slice("...") -> Slice(static)`, `slice_len(Slice(r)) -> Int`, `slice_print(Slice(r)) -> Unit`, `slice_byte_at(Slice(r), Int) -> Result(Int, Int)`, `slice_eq(Slice(r), Slice(r)) -> Bool`, `slice_eq_bytes(Slice(r), read Bytes) -> Bool`, `slice_find_byte(Slice(r), Int, Int) -> Result(Int, Int)`, `slice_parse_int(Slice(r)) -> Result(Int, Int)`.
  - Linear `List(T)` & `ByteBuf` (auto-growing 2x up to bounded cap with `oom` fault injection): `list_new(T, Int) -> Result(List(T), Int)`, `list_free(take List(T)) -> Unit`, `list_len(read List(T)) -> Int`, `list_cap(read List(T)) -> Int`, `list_clear(inout List(T)) -> Unit`, `list_push(inout List(T), T) -> Result(Int, Int)`, `list_get(read List(T), Int) -> Result(T, Int)`, `list_set(inout List(T), Int, T) -> Result(Unit, Int)`, `list_pop(inout List(T)) -> Result(T, Int)`; `buf_new(Int) -> Result(ByteBuf, Int)`, `buf_free(take ByteBuf) -> Unit`, `buf_len(read ByteBuf) -> Int`, `buf_cap(read ByteBuf) -> Int`, `buf_clear(inout ByteBuf) -> Unit`, `buf_byte_at(read ByteBuf, Int) -> Result(Int, Int)`, `buf_push_byte(inout ByteBuf, Int) -> Result(Unit, Int)`, `buf_append_bytes(inout ByteBuf, read Bytes) -> Result(Unit, Int)`, `buf_append_slice(inout ByteBuf, Slice(r)) -> Result(Unit, Int)`, `buf_append_int(inout ByteBuf, Int) -> Result(Unit, Int)`, `buf_slice(read[r] ByteBuf, Int, Int) -> Result(Slice(r), Int)` (region-checked against `b`, enforcing `R104` on concurrent mutation). Both work natively with `with var ... close` and `defer`.
  - `Arena(T)`, `FrozenArena(T)` & `Pool(T)`: `arena_new(T, Int) -> Result(Arena(T), Int)`, `arena_free(take Arena(T)) -> Unit`, `arena_len(read Arena(T)) -> Int`, `arena_push(inout[r] Arena(T), T) -> Result(Handle(T, r), Int)`, `a[h]`/`a[h].f` (infallible monotonic access), `freeze(take Arena(T)) -> FrozenArena(T)` (`fa[h]`, `frozen_len(read FrozenArena(T)) -> Int`, `frozen_free(take FrozenArena(T)) -> Unit`), `arena_get`/`arena_set`/`arena_remove`, `handle_id(Handle(T, r)) -> Int`; `pool_new(T, Int) -> Result(Pool(T), Int)`, `pool_free(take Pool(T)) -> Unit`, `pool_len(read Pool(T)) -> Int`, `pool_push(inout[r] Pool(T), T) -> Result(PoolHandle(T, r), Int)`, `pool_get`/`pool_set`/`pool_remove`, `pool_handle_id(PoolHandle(T, r)) -> Int`.
  - `Cown(T)`, `with cown`, & `when`: scoped `with cown name = init { ... } [close closer(take name)]` (linear-capable, stack-framed, non-escaping `R101`), legacy `cown_new(val)`, `cown_id(c)`, `cown_read(c)` (atomic `Free`-payload snapshot, rejecting non-`Free` with `R602`), mode-annotated `when (read a, inout b)` + multi-arm `or when (...)` + Guard-Before-Mutate `retry` (`R607`) + expression-valued `yield` (`R601` invalid capture, `R602` non-cown / region payload, `R603` duplicate cown, `R605` return/try/stray-yield inside when, `R606` nested `when`, `scope`, `cown_read`, blocking `Net`/`Files`/`Ffi`, or transitive call-graph sync inside `when`).
  - Structured `scope { spawn [snap, var out] { ... } }`: fork-join OS threads inheriting active lexical effect handlers, rejecting sibling mutable races and unlisted captures (`R604`).
  - Lexical OS Capabilities (`with Net, Files, Clock, Env, Stdio`): zero ambient authority; every OS builtin requires its effect or lexical `handle` block (otherwise `R501`):
    - `Net`: `net_handler_kind() -> Int`, `net_loopback_roundtrip(read Bytes) -> Result(Int, Int)`, `tcp_echo_roundtrip(read Bytes) -> Result(Int, Int)`, plus leak-proof linear TCP sockets `tcp_listen(Int) -> Result(TcpListener, Int)`, `tcp_local_port(read TcpListener) -> Int`, `tcp_accept(read TcpListener) -> Result(TcpStream, Int)`, `tcp_connect_local(Int) -> Result(TcpStream, Int)`, `tcp_send(read TcpStream, read Bytes) -> Result(Int, Int)`, `tcp_send_buf(read TcpStream, read ByteBuf) -> Result(Int, Int)`, `tcp_recv(read TcpStream) -> Result(Bytes, Int)`, `tcp_close_stream(take TcpStream) -> Unit`, `tcp_close_listener(take TcpListener) -> Unit` under `Blocking`, `IoUring` (`kqueue` on macOS), or `MockNet`.
    - `Files`: `file_write(read Bytes, read Bytes) -> Result(Int, Int)`, `file_read(read Bytes) -> Result(Bytes, Int)`, `file_read_buf(read Bytes, Int) -> Result(ByteBuf, Int)`, `file_write_buf(read Bytes, read ByteBuf) -> Result(Int, Int)`, `file_sync(read Bytes) -> Result(Unit, Int)` (flushes to durable storage / commits VFS durability barrier) under `OsFiles` or `MockFiles`.
    - `Sim` helpers (no-ops outside `-DRAIN_SIM_MODE`): `sim_yield() -> Unit`, `sim_net_partition(port_a: Int, port_b: Int) -> Unit` (directional block `port_a -> port_b` returning `err(11)` on connect/send/delivery; `0` acts as wildcard, `port_a == port_b != 0` isolates that port symmetrically in both directions), `sim_net_heal() -> Unit` (clears all active partitions), `sim_crash_recover() -> Unit` (guarantees previously `file_sync`'d prefixes survive while reverting unsynced overwrites or deterministically truncating/tearing the unsynced tail under `--faults ...,crash`).
    - `Clock`: `clock_now_ms()`, `clock_tick(delta_ms)` under `OsClock` (`CLOCK_MONOTONIC`) or `MockClock`.
    - `Env`: `env_get(read key)`, `env_mock_set(read key, read val)`, `args_count()`, `args_get(idx)` under `OsEnv` (`getenv` / `argc`/`argv`) or `MockEnv`.
    - `Stdio`: `stdio_write(read msg)`, `stdio_mock_len()` under `OsStdio` or `MockStdio`.
  - Audited C-ABI FFI (`with Ffi`): `extern fn c_sym(...) -> Ret with Ffi` links directly against unmangled C-ABI symbols verified against a SHA-256-pinned `rain.ffi.json` manifest (with explicit symbol allowlist and static `.a` caching in `$RAIN_CACHE_DIR`). Parameters are restricted to `Int`, `Bool`, `Unit`, and `read Bytes` (lowered to `(const uint8_t *, uint32_t)`), and returns to `Int`, `Bool`, `Unit`; linear and region-borrowed types are statically rejected at the boundary (`R502`).
- Agent-First CLI Tooling (`tools/rain.py`):
  - `rain format [--check] [--write] [--forbid-comments] FILE` — canonical formatter (`//` allowed by default, `--forbid-comments` rejects comments, idempotent).
  - `rain sim [--seeds N] [--seed HEX] [--mask HEX] [--rate PCT] [--mode auto|test|bin] [--faults net,files,clock,oom,sched,crash] [--shrink] [--sanitize] [--json] FILE` — built-in VOPR single-token deterministic simulator compiling with `-DRAIN_SIM_MODE` (virtual monotonic clock, shared in-memory durable-vs-pending WAL VFS for `OsFiles`, virtual TCP with asymmetric partitions, lockstep single-token `spawn`/`when` scheduling, `net`/`files`/`clock`/`oom`/`crash` fault injection where `oom` causes `list_new`/`buf_new`/`arena_new`/`pool_new` and growth ops to return `err(2)` and `crash` deterministically tears unsynced WAL tails on `sim_crash_recover()`, up to 4,096-event exact seed + hex fault-bitmask replay, and 1-minimal delta-debugging trace shrinking). Automatically executes inline `test` blocks (`mode: "test"`) when present, otherwise executes `main()` (`mode: "bin"`).
  - `rain diff [--json] OLD.rain NEW.rain` — semantic capability/effect escalation, FFI surface, and breaking public-API delta audit.
  - `rain mcp` — zero-dependency stdio JSON-RPC 2.0 MCP server exposing `rain_check`, `rain_test`, `rain_sim`, `rain_diff`, and `rain_format`.
- Multi-module visibility & inline tests:
  - `import ModuleName` resolves `module_name.rain` (or `modulename.rain`) in the project directory; exported `pub fn`s are called qualified (`ModuleName.fn(...)`, `close ModuleName.fn(take x)`).
  - Private functions cannot be called cross-module (`R402`), and `pub linear struct`s cannot be constructed or destructured outside their defining module (`R403`).
  - Inline `test "name" { ... }` blocks run via `rain test [--json]` with panic-free `try`, `expect(cond)`, and `expect_eq(a, b)` assertions that automatically execute `with ... close` cleanups on failure.

---

## 5. Diagnostic Contract (`--json`)

Every compiler error returns structured JSON containing:
- `code` (`R####`), `line`, `col`, `message`, and `fix_hint` (referencing concrete variable names and source lines, never example-only names).
