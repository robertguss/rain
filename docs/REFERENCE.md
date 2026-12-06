# Rain Language Reference (v0.1 Draft)

This reference defines the Rain v0.1 syntax and static semantics locked by [`CHARTER.md`](CHARTER.md) and verified by the Bison LR(1) grammar in [`grammar/rain.y`](../grammar/rain.y).

---

## 1. Lexical Rules

- Strict UTF-8 source. Whitespace (`space`, `\t`, `\r`, `\n`) separates tokens and has no other significance.
- **Line comments & `--forbid-comments`:** Single-form `// ...` line comments extend to end-of-line and are ignored by default (`/*`, `#`, and `--` are lexical errors). Passing `--forbid-comments` turns `//` into an `R001` error for zero-comment agent/CI workspaces (enforced across Rain's own repository).
- Identifiers match `[A-Za-z_][A-Za-z0-9_]*`. Case is significant.
- Reserved keywords: `module`, `import`, `pub`, `value`, `linear`, `arena`, `struct`, `enum`, `const`, `extern`, `fn`, `test`, `let`, `var`, `if`, `else`, `while`, `match`, `return`, `try`, `with`, `close`, `defer`, `when`, `cown`, `retry`, `yield`, `handle`, `scope`, `spawn`, `read`, `inout`, `take`, `ok`, `err`, `true`, `false`, `and`, `or`, `not`.
- Integer literals are base-10 sequences (`0`, `42`); character literals are single-quoted ASCII/escape bytes (`' '`, `'\n'`, `'a'`, `'\''`) with type `Int` in `[0, 255]`; `()` is the `Unit` literal; string literals are double-quoted with `\n`, `\r`, `\t`, `\"`, `\\` escapes, and `str_slice("...")` creates a zero-copy `.rodata` `Slice(static)` assignable to any `Slice(r)`.

---

## 2. Type Taxonomy (Explicit Copyability & Resource Rules)

Every Rain type belongs to exactly one ownership class:

| Class | Types | Semantics |
| --- | --- | --- |
| **`Free`** *(copyable)* | `Int`, `Bool`, `Unit`, `Slice(r)`, `Handle(T, r)`, `PoolHandle(T, r)`, `Cown(T)`, `value struct` (with all-`Free` fields), region view `struct Name[r]` (with all-`Free` fields) | Freely duplicated; may be passed bare or with `read`; immutable `Free` values may be read inside `when(...)`. |
| **`Owned`** *(move-only)* | `Bytes`, `Str`, plain `struct`s (containing any non-`Free`, non-`Linear` field) | Single owner; passing by `take` moves ownership and invalidates further use; auto-reclaimed at scope exit. |
| **`Linear`** *(must-consume)* | `Arena(T)`, `FrozenArena(T)`, `Pool(T)`, `List(T)`, `ByteBuf`, `TcpListener`, `TcpStream`, `linear struct`s, any struct or `Result` wrapping a `Linear` type | Must be consumed **exact once** on every path (normal exit, `if`/`else`, `try`, `match`). Never silently dropped. |

### Region-Branded Subclasses & Borrowing
1. **Interior Pointer Views (`Slice(r)` and structs containing `Slice(r)`):** Borrow memory directly from an owner. While live (until their **non-lexical last use** in the current block), the owner cannot be mutated (`inout`), reassigned, or moved/freed (`take`). Once a view has no remaining uses in the block or enclosing loops, the owner is released automatically without extra brace scopes.
2. **Monotonic Arena Handles (`Handle(T, r)` into `Arena(T)` / `FrozenArena(T)`):** Region-branded index tokens. Monotonic arenas (never calling `arena_remove`) support direct infallible indexing (`a[h]`, `a[h].field = v`, `a[h].field +%= 1`) with zero `Result` unwrapping and zero generation checks (`R109` rejects mixing `arena_remove` and `a[h]` on the same arena). Calling $O(1)$ `freeze(take a)` converts a monotonic `Arena(T)` into a `FrozenArena(T)` that preserves all existing `Handle(T, r)` validity and can be shared read-only across `scope { spawn [fa, h1, h2] { ... } }` threads with zero locks.
3. **Removable Pool Handles (`PoolHandle(T, r)` into `Pool(T)`):** Generational slab with immediate ABA-safe slot reuse; `pool_get`/`pool_set`/`pool_remove` return `Result` and reject stale/cross-pool handles (`R109`).
4. **Local Field-Path Disjointness:** Distinct struct field paths (`inout p.a, inout p.b` or `inout p.a, read p.b`) are permitted in the same call while overlapping prefixes (`inout p, read p.a` or `inout p.a, inout p.a`) are rejected (`R107`).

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
- Effect clauses (`with Net, Alloc, Panic`) follow `-> ReturnType`. Omitting `Panic` statically guarantees the function cannot trap or overflow.

---

## 4. Statements & Expressions

- Bindings & mutation: `let x = expr` (immutable), `let Name { field: x, other: _ } = expr` (exhaustive struct/linear destructuring; `_` is forbidden on linear fields), `var x = expr` (mutable), `x = expr`, in-place field/index mutation (`st.pos = expr`, `xs[i] = expr`, `buf[i] = 'H'`) and compound assignment (`+=`, `-=`, `+%=`, `-%=`, Wuffs overflow/bounds-checked via `R503`/`R504`), `_ = expr` (explicit discard of non-linear `must_use` values such as `Result`).
- Data-carrying `enum` & exhaustive `match`: `enum E { A, B(Int, Int) }` (auto-classified `Free`/`Owned`/`Linear` from payload types), constructed with `E.A` / `E.B(1, 2)` and matched via exhaustive `match scrutinee { E.A => { ... } E.B(x, y) => { ... } }` (supporting enums, `Result` `ok(v)`/`err(e)`, `Bool`, `Int`/char literals, and `_`; `R312` non-exhaustive/duplicate arms, `R203` linear-arm consistency).
- Top-level `const` declarations: `[pub] const NAME: Type = const_expr` (`Int`, `Bool`, `Bytes`, `Slice(static)`), folded at compile time into Wuffs intervals.
- Flat linear `defer`: `defer close_fn(take x)` marks a block-local linear resource managed (`R205` on premature consume, `R204` on invalid closer/outer scope) and executes closers in strict LIFO order on normal exit, `return`, `try`, and `expect` failures.
- Control flow: `if cond { ... } else { ... }`, `while cond { ... }`, `return expr`. To keep the grammar LR(1) conflict-free, struct literals are written `Name { field: expr }` in expression position and are disallowed directly inside `if`/`while`/`match` conditions without parentheses.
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
  - `with cown name = init { ... } [close fn(take name)]` allocates a stack-framed `Cown(T)` with guaranteed mutex destruction and optional linear closer (allowing Cowns to own `List`, `Arena`, `Pool`, `ByteBuf`), statically preventing scope escape (`R101`).
  - `when (read a, inout b) { ... } or when (read c) { ... }` acquires each arm's `Cown`s in canonical ascending lock order; supports Guard-Before-Mutate `retry` (`R607` if called after mutating a cown in the same arm or outside `when`) backed by a zero-spin 64-bit monotonic `version` wait-ticket condvar protocol, and value-producing `when` via `yield expr` on the RHS of `let`/`var`/`=`/`return`.
  - `scope { spawn [snap] { ... } spawn [var part] { ... } }` runs structured fork-join tasks, rejecting sibling mutable/shared capture races.
  - `handle Net with IoUring { ... }` discharges the `Net` effect lexically without `async`/`await` coloring.
- Expressions support standard precedence (tightest first): primary / postfix (`.field`, `[index]`, call), unary (`-`, `not`, `~`, `try`), multiplicative (`*`, `*%`, `/`, `%`), additive (`+`, `+%`, `-`, `-%`), bitwise shift (`<<`, `>>`), bitwise `&`, `^`, `|`, comparisons (`==`, `!=`, `<`, `<=`, `>`, `>=`), `and`, `or`. Bitwise shifts are defined with zero C UB for all shift widths, and `x & nonneg_const` tightens the Wuffs interval to `[0, nonneg_const]`.
  - **Wuffs-style $O(n)$ Interval & Bounds Verification:** Plain `+`, `-`, `*`, and unary `-` are statically proved overflow-free in 64-bit signed `Int` via forward 128-bit interval and relational flow-fact propagation (`R503` if unproved without `with Panic`; trapping helpers eliminate C signed-overflow UB under `with Panic`). Wrapping arithmetic is explicit (`+%`, `-%`, `*%` modulo $2^{64}$). Direct container indexing `xs[i]` on `Slice(r)`, `Bytes`, `ByteBuf`, and `List(T)` is statically proved in-bounds `[0, len)` (`R504` if unproved) and emits zero runtime bounds checks. Checked arithmetic (`add_checked`, `sub_checked`, `mul_checked`, `div_checked`, `div_floor`, `div_ceil`, `div_exact`) returns `Result` with zero `Panic` effect; trapping `/` and `%` require `with Panic`.
- Built-in memory, concurrency & effect primitives (all panic-free):
  - `Bytes` & `Slice(r)`: `bytes_len`, `bytes_print`, `bytes_push_byte`, `bytes_byte_at`, `bytes_eq`, `bytes_append`, `bytes_append_int`, `bytes_slice`, `bytes_from_slice`, `slice_len`, `slice_print`, `slice_byte_at`, `slice_eq`, `slice_eq_bytes`, `slice_find_byte`, `slice_parse_int`.
  - Linear `List(T)` & `ByteBuf`: `list_new(T, cap)`, `list_free(take xs)`, `list_len`, `list_push`, `list_get`, `list_set`, `list_pop`; `buf_new(cap)`, `buf_free(take b)`, `buf_len`, `buf_byte_at`, `buf_push_byte`, `buf_append_bytes`, `buf_append_slice`, `buf_append_int`, `buf_slice(read b, start, len)` (region-checked against `b`, enforcing `R104` on concurrent mutation). Both work natively with `with var ... close`.
  - `Arena(T)`, `FrozenArena(T)` & `Pool(T)`: `arena_new(T, cap)`, `arena_free(take a)`, `arena_len`, `arena_push`, `a[h]`/`a[h].f` (infallible monotonic access), `freeze(take a)` -> `FrozenArena(T)` (`fa[h]`, `frozen_len`, `frozen_free`), `arena_get`/`arena_set`/`arena_remove`, `handle_id`; `pool_new(T, cap)`, `pool_free(take p)`, `pool_len`, `pool_push`, `pool_get`, `pool_set`, `pool_remove`, `pool_handle_id`.
  - `Cown(T)`, `with cown`, & `when`: scoped `with cown name = init { ... } [close closer(take name)]` (linear-capable, stack-framed, non-escaping `R101`), legacy `cown_new(val)`, `cown_id(c)`, `cown_read(c)` (atomic `Free`-payload snapshot, rejecting non-`Free` with `R602`), mode-annotated `when (read a, inout b)` + multi-arm `or when (...)` + Guard-Before-Mutate `retry` (`R607`) + expression-valued `yield` (`R601` invalid capture, `R602` non-cown / region payload, `R603` duplicate cown, `R605` return/try/stray-yield inside when, `R606` nested `when`, `scope`, `cown_read`, blocking `Net`/`Files`/`Ffi`, or transitive call-graph sync inside `when`).
  - Structured `scope { spawn [snap, var out] { ... } }`: fork-join OS threads inheriting active lexical effect handlers, rejecting sibling mutable races and unlisted captures (`R604`).
  - Lexical OS Capabilities (`with Net, Files, Clock, Env, Stdio`): zero ambient authority; every OS builtin requires its effect or lexical `handle` block (otherwise `R501`):
    - `Net`: `net_handler_kind()`, `net_loopback_roundtrip(read payload)`, `tcp_echo_roundtrip(read payload)`, plus leak-proof linear TCP sockets `tcp_listen(port)` (`TcpListener`), `tcp_local_port(read l)`, `tcp_accept(read l)` (`TcpStream`), `tcp_connect_local(port)` (`TcpStream`), `tcp_send(read s, read data)`, `tcp_send_buf(read s, read buf)`, `tcp_recv(read s)`, `tcp_close_stream(take s)`, `tcp_close_listener(take l)` under `Blocking`, `IoUring` (`kqueue` on macOS), or `MockNet`.
    - `Files`: `file_write(read path, read data)`, `file_read(read path)`, `file_read_buf(read path, cap)`, `file_write_buf(read path, read buf)` under `OsFiles` or `MockFiles`.
    - `Clock`: `clock_now_ms()`, `clock_tick(delta_ms)` under `OsClock` (`CLOCK_MONOTONIC`) or `MockClock`.
    - `Env`: `env_get(read key)`, `env_mock_set(read key, read val)`, `args_count()`, `args_get(idx)` under `OsEnv` (`getenv` / `argc`/`argv`) or `MockEnv`.
    - `Stdio`: `stdio_write(read msg)`, `stdio_mock_len()` under `OsStdio` or `MockStdio`.
  - Audited C-ABI FFI (`with Ffi`): `extern fn c_sym(...) -> Ret with Ffi` links directly against unmangled C-ABI symbols verified against a SHA-256-pinned `rain.ffi.json` manifest (with explicit symbol allowlist and static `.a` caching in `$RAIN_CACHE_DIR`). Parameters are restricted to `Int`, `Bool`, `Unit`, and `read Bytes` (lowered to `(const uint8_t *, uint32_t)`), and returns to `Int`, `Bool`, `Unit`; linear and region-borrowed types are statically rejected at the boundary (`R502`).
- Agent-First CLI Tooling (`tools/rain.py`):
  - `rain format [--check] [--write] [--forbid-comments] FILE` — canonical formatter (`//` allowed by default, `--forbid-comments` rejects comments, idempotent).
  - `rain sim [--seeds N] [--seed HEX] [--mask HEX] [--faults net,files,clock,oom,sched] [--shrink] [--sanitize] [--json] FILE` — built-in deterministic simulator compiling with `-DRAIN_SIM_MODE` (virtual monotonic clock, adversarial `spawn`/`when` scheduling, `net`/`files`/`clock`/`oom` fault injection, exact 64-bit seed + fault-bitmask replay, and 1-minimal delta-debugging trace shrinking).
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
