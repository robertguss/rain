# Rain Language Reference (v0.5)

This reference defines the Rain v0.5 syntax and static semantics locked by [`CHARTER.md`](CHARTER.md) and verified by the Bison IELR(1) grammar in [`grammar/rain.y`](../grammar/rain.y).

---

## 1. Lexical Rules

- Strict UTF-8 source. Whitespace (`space`, `\t`, `\r`, `\n`) separates tokens and has no other significance.
- **Line comments & `--forbid-comments`:** Single-form `// ...` line comments extend to end-of-line and are ignored by default (`/*`, `#`, and `--` are lexical errors). Passing `--forbid-comments` turns `//` into an `R001` error for zero-comment agent/CI workspaces (enforced across Rain's own repository).
- Identifiers match `[A-Za-z_][A-Za-z0-9_]*`. Case is significant.
- Reserved keywords: `module`, `import`, `pub`, `derive`, `value`, `linear`, `arena`, `struct`, `enum`, `const`, `trait`, `impl`, `for`, `in`, `extern`, `fn`, `test`, `let`, `var`, `if`, `else`, `while`, `break`, `continue`, `match`, `return`, `try`, `with`, `close`, `defer`, `when`, `cown`, `retry`, `yield`, `isolate`, `handle`, `scope`, `spawn`, `read`, `inout`, `take`, `ok`, `err`, `true`, `false`, `and`, `or`, `not`. Contextual modifiers: `wire(le)` / `wire(be)` before `struct`, and storage-only field widths `u8`, `u16`, `u32`, `i8`, `i16`, `i32`, `i64`, `f32`, `f64`.
- Literals:
  - Integer literals are base-10 sequences (`0`, `42`) with type `Int`.
  - Float literals (`0.0`, `3.14`, `1.5e-3`, `2e10`) have deterministic IEEE-754 binary64 type `Float64`; non-finite overflow literals are rejected (`R001`). Note `0 .. 10` (or `0..10`) lexes as integer `0`, `..`, integer `10`.
  - Character literals are single-quoted ASCII/escape bytes (`' '`, `'\n'`, `'a'`, `'\''`) with type `Int` in `[0, 255]`.
  - `()` is the `Unit` literal.
  - Bare double-quoted string literals (`"hello"`) have owned type `Bytes` (32-byte SSO: `<= 23` bytes stored inline with zero heap allocation + NUL terminator; `> 23` bytes stored on a single-owner heap buffer up to 16 MiB, auto-reclaimed deterministically with zero GC/ARC). `str_slice("...")` creates a zero-copy `.rodata` `Slice(static)` assignable to any `Slice(r)`.

---

## 2. Type Taxonomy (Explicit Copyability & Resource Rules)

Every Rain type belongs to exactly one ownership class:

| Class | Types | Semantics |
| --- | --- | --- |
| **`Free`** *(copyable)* | `Int`, `Float64`, `Bool`, `Unit`, `UdpPacket`, `Slice(r)`, `WireView(T, r)`, `Handle(T, r)`, `PoolHandle(T, r)`, `Cown(T)`, `wire(le/be) struct`, `value struct` (with all-`Free` fields), `enum` (with all-`Free` payloads), region view `struct Name[r]` (with all-`Free` fields) | Freely duplicated; may be passed bare or with `read`; immutable `Free` values may be read inside `when(...)`. |
| **`Owned`** *(move-only, auto-reclaimed)* | `Bytes` (32B SSO), plain `struct`s or `enum`s containing any non-`Free`, non-`Linear` field | Single owner; passing by `take` moves ownership and nulls source; compiler emits deterministic LIFO `rain_drop_<T>` on scope exit, `return`, `try`, `break`/`continue`, container free, and `isolate` trap unwind (0 leaks, 0 GC/ARC). |
| **`Linear`** *(must-consume)* | `Arena(T)`, `FrozenArena(T)`, `Pool(T)`, `List(T)`, `Map(K, V)`, `Set(K)`, `ByteBuf`, `TcpListener`, `TcpStream`, `File`, `UdpSocket`, `linear struct`s, any struct or `Result` wrapping a `Linear` type | Must be consumed **exact once** on every path (normal exit, `if`/`else`, `try`, `match`, `break`/`continue`). Never silently dropped. |

### Region-Branded Subclasses & Borrowing
1. **Interior Pointer Views (`Slice(r)` and structs containing `Slice(r)`):** Borrow memory directly from an owner. While live (until their **non-lexical last use** in the current block), the owner cannot be mutated (`inout`), reassigned, or moved/freed (`take`). Once a view has no remaining uses in the block or enclosing loops, the owner is released automatically without extra brace scopes.
2. **Monotonic Arena Handles (`Handle(T, r)` into `Arena(T)` / `FrozenArena(T)`):** Region-branded index tokens. Monotonic arenas (never calling `arena_remove`) support direct infallible indexing (`a[h]`, `a[h].field = v`, `a[h].field +%= 1`) with zero `Result` unwrapping and zero generation checks (`R109` rejects mixing `arena_remove` and `a[h]` on the same arena). Calling $O(1)$ `freeze(take a)` converts a monotonic `Arena(T)` into a `FrozenArena(T)` that preserves all existing `Handle(T, r)` validity and can be shared read-only across `scope { spawn [fa, h1, h2] { ... } }` threads with zero locks. **`freeze(take a)` works directly with `defer arena_free(take a)`**. `Arena(T)`, `Pool(T)`, and `List(T)` element types cannot be linear or region-borrowed (`R303`).
3. **Removable Pool Handles (`PoolHandle(T, r)` into `Pool(T)`):** Generational slab with immediate ABA-safe slot reuse; `pool_get`/`pool_set`/`pool_remove` return `Result` and reject stale/cross-pool handles (`R109`).
4. **Local Field-Path Disjointness:** Distinct struct field paths (`inout p.a, inout p.b` or `inout p.a, read p.b`) are permitted in the same call while overlapping prefixes (`inout p, read p.a` or `inout p.a, inout p.a`) are rejected (`R107`).

### Deterministic `Float64`, Monomorphized Generics, Static Traits, `derive(...)` & Zero-Copy `wire(le/be)`
- **Deterministic IEEE-754 `Float64`:**
  - Compiled with `#pragma STDC FP_CONTRACT OFF` and `-ffp-contract=off` (no hidden target-dependent FMA contraction; use explicit `float_fma(a, b, c)` when fused multiply-add is desired).
  - Arithmetic (`+`, `-`, `*`, `/`, unary `-`, compound `+=`/`-=`) and comparisons (`==`, `!=`, `<`, `<=`, `>`, `>=`) follow IEEE-754 binary64 and are 100% panic-free (no `with Panic` required; `0.0 / 0.0` yields canonical NaN, `1.0 / 0.0` yields `+Inf`). No implicit `Int`↔`Float64` coercion (`R303`).
  - Canonical NaN (`0x7ff8000000000000`) enforced at observation boundaries (`float_to_bits`, `float_from_bits`, `float_sqrt`, `float_min`, `float_max`, `float_fma`, etc.).
  - Built-in `Eq`, `Hash`, `Ord` impls on `Float64` use canonical `totalOrder` (`-0.0 == +0.0`, all NaNs equal and strictly `> +Inf`), enabling `Map(Float64, V)`, `Set(Float64)`, and `Sort.sort_list[Float64]` with zero `PartialOrd` trait explosion.
  - Builtins: `int_to_float(Int) -> Float64`, `float_to_int(Float64) -> Result(Int, Int)` (zero C UB; returns `err(1)` on NaN, Inf, `< -2^63`, or `>= 2^63`), `float_is_nan(Float64) -> Bool`, `float_is_finite(Float64) -> Bool`, `float_abs(Float64) -> Float64`, `float_sqrt(Float64) -> Float64`, `float_floor(Float64) -> Float64`, `float_ceil(Float64) -> Float64`, `float_trunc(Float64) -> Float64`, `float_min(Float64, Float64) -> Float64`, `float_max(Float64, Float64) -> Float64`, `float_fma(Float64, Float64, Float64) -> Float64`, `float_to_bits(Float64) -> Int`, `float_from_bits(Int) -> Float64`, `buf_append_float(inout ByteBuf, Float64) -> Result(Unit, Int)`, `slice_parse_float(Slice(r)) -> Result(Float64, Int)`, `print_float(Float64) -> Unit`.
- **Monomorphized Generics (`[T: Eq + Hash, U, r]`):** `struct`, `enum`, and `fn` declarations may mix uppercase type parameters (`T`, `U`) with optional trait bounds (`T: Eq + Hash`, `T: Ord`) and lowercase region parameters (`r`) inside `[...]`. Type applications use `Name(TypeArgs)` in types, optional explicit `Option(Int).None` / `Pair(Int, Bool) { ... }` in expressions, and automatic type inference on generic function calls, struct literals, and `match` patterns.
- **Zero-Vtable Static Traits (`trait` / `impl`) & Compiler-Intrinsic `derive(Eq, Hash, Ord)`:**
  - Built-in traits: `Eq` (`fn eq(a: read Self, b: read Self) -> Bool`), `Hash` (`fn hash(a: read Self) -> Int`), and `Ord` (`fn cmp(a: read Self, b: read Self) -> Int`, returning `< 0`, `0`, or `> 0`), with built-in impls for `Int`, `Float64`, `Bool`, `Bytes`, and `Slice(r)` (`Free` types may be passed bare or with `read`; `Bytes` is passed with `read`).
  - Opt-in structural `derive(Eq, Hash, Ord)` prefix on `struct`, `value struct`, `wire(le/be) struct`, `enum`, and generic `struct`/`enum` (e.g. `derive(Eq, Hash, Ord)\npub struct MetricKey { host: Bytes, port: u16, weight: f64 }`; rejected on `linear`/`arena` structs or non-struct/enum items with `R315`). Synthesizes zero-copy structural `Eq`/`Hash`/`Ord` impls validated through the exact same coherence/orphan checker (`R315`), propagating cleanly through `.raini` and audited by `rain diff`. On generic types, derived traits apply conditionally whenever all concrete field/variant types satisfy the trait.
  - User traits & impls: `[pub] trait Name { fn method(x: read Self, ...) -> Ret }` and `impl TraitName for ConcreteType { fn method(x: read ConcreteType, ...) -> Ret { ... } }`.
  - Dispatch is explicit and qualified (`Eq.eq(read a, read b)`, `Hash.hash(read k)`, `Ord.cmp(read a, read b)`, `MyTrait.method(read x)`), statically monomorphized with zero vtables.
  - Decidable coherence & orphan rule (`R315`): duplicate impls (including `derive` + manual `impl`), orphan impls, missing/mismatched methods, and unsatisfied generic trait bounds are statically rejected.
- **Storage-Only Compact Widths (`u8`, `u16`, `u32`, `i8`, `i16`, `i32`, `i64`, `f32`, `f64`):** Permitted strictly on `struct` and `wire(le/be) struct` fields (`R303` on standalone locals/params):
  - Reading an integer width widens to `Int` and seeds Wuffs with its exact interval; writing requires Wuffs to prove the `Int` fits (`R505`).
  - Reading `f32`/`f64` widens to `Float64`; writing narrows `Float64` cleanly to IEEE-754 `float`/`double`.
- **Zero-Copy `wire(le)` / `wire(be)` Structs & `WireView(T, r)`:** Packed, alignment-1, explicit-endian, padding-free `Free` structs whose fields are restricted to compact integer/float widths (`u8..i64`, `f32`, `f64`) or nested `wire` structs (`R303`), non-empty, acyclic, `<= 1 MiB` (`R311`). Exact signatures: `wire_size(T) -> Int`, `wire_view(T, Slice(r)) -> WireView(T, r)` (zero-check when Wuffs + PLDI 2025 LUF proves `slice_len(s) >= wire_size(T)` — canonical loop idiom: `var off = 0; while off >= 0 and off <= 1048576 { let end = off + wire_size(T); if end > total { return ... } let seg = sl[off .. end]; let hdr = wire_view(T, seg); off = end }`, else `R504`), `wire_view_checked(T, Slice(r)) -> Result(WireView(T, r), Int)`, `wire_append(inout ByteBuf, T) -> Result(Unit, Int)`, `wire_to_bytes(T) -> Result(Bytes, Int)`, and `wire_decode(T, Slice(r)) -> Result(T, Int)`.

### Zero-GC Fault Containment (`isolate { ... }`)
- `let r = isolate { ... yield val }` evaluates a panic-capable block into `Result(T, Int)` while discharging `with Panic` lexically.
- Static isolation barriers (`R608`): cannot mutate outer `var`s, cannot acquire/capture outer `Cown`s, cannot run `scope`/`spawn` (directly or transitively), cannot `return`/`try`/`break`/`continue`/`expect`, and cannot yield `Linear` or local-region-borrowed values. Unmanaged live linear locals across trapping ops are rejected (`R201`).
- On any trap (div-by-zero `err(90)`, signed overflow `err(91)`, byte-range trap `err(92)`, explicit `panic(code)` returning `err(code)`), Rain unwinds all local `with`, `defer`, `with cown`, SSO `Bytes` drops, active `handle` frames, and held `when` locks in strict LIFO order with 0 leaked bytes.

---

## 3. Declarations

```text
derive(Eq, Hash, Ord)
pub struct MetricKey { host: Bytes, port: u16, weight: f64 }
value struct Span { start: Int, len: Int }
linear struct Socket { fd: Int }
arena struct TaskNode { id: Int }
struct RequestView[r] { method: Slice(r), path: Slice(r) }

extern fn open_socket(port: Int) -> Result(Socket, Int) with Net
extern fn close_socket(s: take Socket) -> Unit
extern fn slice_bytes[r](buf: read[r] Bytes, start: Int, len: Int) -> Slice(r)
```

- Parameter modes: `read` (immutable borrow), `inout` (exclusive in-place mutation), `take` (owned/linear move; default when omitted).
- Region parameters `[r]` appear only on declarations that return a region-branded value or tie a handle to an arena (`read[r]`, `inout[r]`). **Call sites never write `[r]`**.
- Effect clauses (`with Net, Files, Clock, Env, Stdio, Alloc, Panic, Ffi`) follow `-> ReturnType`. Omitting `Panic` statically guarantees the function cannot trap or overflow.

---

## 4. Statements & Expressions

- Bindings & mutation: `let x = expr` (immutable), `let Name { field: x, other: _ } = expr` (exhaustive struct/linear destructuring; `_` forbidden on linear fields), `var x = expr` (mutable), `x = expr`, in-place field/index mutation (`st.pos = expr`, `xs[i] = expr`, `buf[i] = 'H'`) and compound assignment (`+=`, `-=`, `+%=`, `-%=`), `_ = expr` (explicit discard of non-linear `must_use` values such as `Result`).
- Integer arithmetic & overflow safety (`R503`): Plain `+`, `-`, `*`, `+=`, `-=` require Wuffs to prove overflow-freedom inside panic-free functions (omitting `with Panic`). Use wrapping operators (`+%`, `-%`, `*%`, `+%=`, `-%=`) for wraparound arithmetic, checked helpers (`add_checked`, `sub_checked`, `mul_checked`, `div_checked -> Result(Int, Int)`), or narrow operands with guards / `for i in a .. b` before `+`/`-`/`*`.
- Statement vs expression forms:
  - `match`, `handle ... { ... }`, `if`/`else`, `while`, `for`, `with`, `scope`, and `defer` are **statements** (not expressions). Assign to a `var` declared before `match` to produce a value from arms.
  - `when` can be a standalone statement. Both `when` and `isolate` can appear directly on the right of a binding, assignment, explicit discard, or `return`, but not inside another expression such as `ok(when ...)`. Write `_ = isolate { ... yield expr }` to discard the result.
- Modules & imported names: `module ModName` is optional for single-file scripts; imported functions are called qualified (`Json.parse`, `Sort.sort_list`), whereas imported structs and enums are referenced unqualified (`JsonVal.JNum`, `Utf8Step`).
- Data-carrying `enum` & exhaustive `match`: `enum E { A, B(Int, Float64) }`, constructed with `E.A()` or `E.A` / `E.B(1, 2.5)` and matched via exhaustive statement `match scrutinee { E.A => { ... } E.B(x, y) => { ... } }` (supporting enums, `Result` `ok(v)`/`err(e)`, `Bool`, `Int`/char literals, and `_`; `R312` exhaustiveness, `R203` linear-arm consistency; unpack `ok(v)` then `match v` rather than nesting enum patterns inside `ok(...)`).
- Entry point & printing: Executable modules define `fn main() -> Int` (returning exit code `0`). `print_int(Int) -> Unit`, `print_float(Float64) -> Unit`, `bytes_print(read Bytes) -> Unit`, and `slice_print(Slice(r)) -> Unit` write to stdout with a trailing `\n` (no `with Stdio` required; capability-gated output uses `stdio_write(read Bytes) -> Int with Stdio`).
- Top-level `const` declarations: `[pub] const NAME: Type = const_expr` (`Int`, `Float64`, `Bool`, `Bytes`, `Slice(static)`), folded at compile time into Wuffs intervals.
- Flat linear `defer`: `defer close_fn(take x)` marks a block-local linear resource managed (`R205`/`R204`) and executes closers LIFO on exit, `return`, `try`, `break`/`continue`, `expect`, and `isolate` trap unwinding.
- Control flow:
  - `if cond { ... } else { ... }`, `while cond { ... }`, `return expr`.
  - **Structural `for` loops & linear-safe `break`/`continue`:**
    - Range loop: `for i in a .. b { ... }` (half-open `[a, b)`, immutable `Int` `i`; Wuffs automatically seeds `a <= i < b` and `i < len(xs)` when `b == len(xs)`!).
    - Ordered container loop: `for x in [read] xs { ... }` or `for i, x in [read] xs { ... }` over `Slice(r)`, `Bytes`, `ByteBuf`, and `List(T)` (pass `read xs` for non-`Free` containers; `Slice(r)` may omit `read`). Automatically holds a lexical `read` borrow on `xs` across the body (`R104` on mutation), yields `Int` bytes for `Slice`/`Bytes`/`ByteBuf` and `T` (borrowed `read` for non-`Free` `T`) for `List(T)`, and seeds Wuffs with `0 <= i < len(xs)`. Intentionally excludes unordered `Map`/`Set` (`R303`, hinting `map_keys` + `Sort.sort_list` to preserve VOPR determinism).
    - `break` and `continue` work in `while` and `for`, reject jumping across `when`/`scope`/`isolate` (`R605`/`R608`), reject unmanaged loop-local linear bindings (`R201`), reject moving outer non-`Free` bindings (`R208`), and unwind loop-local `with`/`defer`/SSO drops in strict LIFO order.
  - Struct literals must be parenthesized (`(Name { ... })`) or bound with `let` before `{` in `if`/`while`/`match` conditions and `with` / `with cown` initializers.
- Fallible propagation: `try expr` unwraps `Result(T, E)` inside a `Result`-returning function, checking zero unmanaged linear resources exist on early return.
- Structured linear scope:
  ```text
  with var f = try file_open(read path, 1) {
      _ = try file_write_chunk(read f, read buf)
      try file_sync_fd(read f)
  } close file_close(take f)
  ```
- Concurrency & effects:
  - `with cown name = init { ... } [close fn(take name)]` allocates a stack-framed `Cown(T)` with guaranteed mutex destruction and optional linear closer, statically preventing scope escape (`R101`).
  - `when (read a, inout b) { ... } or when (read c) { ... }` acquires cowns in canonical ascending lock order (`R603` on aliasing same-type cowns, `R607` Guard-Before-Mutate `retry`, `yield expr` in value-producing `when`).
  - `scope { spawn [snap] { ... } spawn [var part] { ... } }` runs structured fork-join tasks (`R604`).
  - `handle Net with IoUring { ... }` discharges effects lexically without `async`/`await` coloring.
- Built-in memory, concurrency & capability primitives (all panic-free; fallible ops return `Result(T, Int)` where `err(1)` = bounds/not-found/invalid-arg, `err(2)` = capacity/OOM, `err(10)` = simulated file fault, `err(11)` = simulated net fault, `err(12)` = socket timeout):
  - `Bytes` & `Slice(r)`: `bytes_len(read b) -> Int`, `bytes_print(read b) -> Unit`, `bytes_push_byte(inout b, Int) -> Result(Unit, Int)`, `bytes_byte_at(read b, Int) -> Result(Int, Int)`, `bytes_eq(read a, read b) -> Bool`, `bytes_append(inout dst, read src) -> Result(Unit, Int)`, `bytes_append_int(inout dst, Int) -> Result(Unit, Int)`, `bytes_slice(read[r] b, start: Int, len: Int) -> Result(Slice(r), Int)`, `bytes_from_slice(Slice(r)) -> Result(Bytes, Int)`, `str_slice("...") -> Slice(static)`, `slice_len(Slice(r)) -> Int`, `slice_print(Slice(r)) -> Unit`, `slice_byte_at(Slice(r), Int) -> Result(Int, Int)`, `slice_eq(Slice(r1), Slice(r2)) -> Bool`, `slice_eq_bytes(Slice(r), read Bytes) -> Bool`, `slice_find_byte(Slice(r), start: Int, ch: Int) -> Result(Int, Int)`, `slice_parse_int(Slice(r)) -> Result(Int, Int)`, `slice_parse_float(Slice(r)) -> Result(Float64, Int)`. Zero-check subslicing `xs[start .. end]` works directly on `Slice(r)`, `Bytes`, and `ByteBuf` once Wuffs proves `0 <= start <= end <= len`.
  - Linear `List(T)` & `ByteBuf`: `list_new(T, Int) -> Result(List(T), Int)`, `list_free(take xs) -> Unit`, `list_len(read xs) -> Int`, `list_cap(read xs) -> Int`, `list_clear(inout xs) -> Unit`, `list_push(inout xs, take v) -> Result(Int, Int)`, `list_get(read xs, Int) -> Result(T, Int)`, `list_set(inout xs, Int, take v) -> Result(Unit, Int)`, `list_swap(inout xs, i: Int, j: Int) -> Result(Unit, Int)` (swaps elements without cloning), `list_pop(inout xs) -> Result(T, Int)`; `buf_new(Int) -> Result(ByteBuf, Int)`, `buf_free(take b) -> Unit`, `buf_len(read b) -> Int`, `buf_cap(read b) -> Int`, `buf_clear(inout b) -> Unit`, `buf_byte_at(read b, Int) -> Result(Int, Int)`, `buf_push_byte(inout b, Int) -> Result(Unit, Int)`, `buf_append_bytes(inout b, read Bytes) -> Result(Unit, Int)`, `buf_append_slice(inout b, Slice(r)) -> Result(Unit, Int)`, `buf_append_int(inout b, Int) -> Result(Unit, Int)`, `buf_append_float(inout b, Float64) -> Result(Unit, Int)`, `buf_slice(read[r] b, start: Int, len: Int) -> Result(Slice(r), Int)`.
  - Linear `Map(K, V)` & `Set(K)` (`K: Eq + Hash`): `map_new(K, V, Int) -> Result(Map(K, V), Int)`, `map_free(take m) -> Unit`, `map_len(read m) -> Int`, `map_cap(read m) -> Int`, `map_clear(inout m) -> Unit`, `map_put(inout m, read k, read v) -> Result(Bool, Int)`, `map_get(read m, read k) -> Result(V, Int)`, `map_has(read m, read k) -> Bool`, `map_remove(inout m, read k) -> Result(V, Int)`, `map_keys(read m) -> Result(List(K), Int)`; `set_new(K, Int) -> Result(Set(K), Int)`, `set_free(take s) -> Unit`, `set_len(read s) -> Int`, `set_cap(read s) -> Int`, `set_clear(inout s) -> Unit`, `set_add(inout s, read k) -> Result(Bool, Int)`, `set_has(read s, read k) -> Bool`, `set_remove(inout s, read k) -> Bool`.
  - `Arena(T)`, `FrozenArena(T)` & `Pool(T)`: `arena_new`/`free`/`len`/`push`/`get`/`set`/`remove`, `a[h]`, `freeze(take a)` -> `FrozenArena(T)`, `frozen_len`/`free`, `handle_id`; `pool_new`/`free`/`len`/`push`/`get`/`set`/`remove`, `pool_handle_id`.
  - Lexical OS Capabilities (`with Net, Files, Clock, Env, Stdio`):
    - `Net` (`Blocking`, `IoUring` [`kqueue`/`epoll`], `MockNet`):
      - TCP: `tcp_listen(Int) -> Result(TcpListener, Int)`, `tcp_local_port(read TcpListener) -> Int`, `tcp_accept(read TcpListener) -> Result(TcpStream, Int)`, `tcp_connect_local(Int) -> Result(TcpStream, Int)`, `tcp_send(read TcpStream, read Bytes) -> Result(Int, Int)`, `tcp_send_buf(read TcpStream, read ByteBuf) -> Result(Int, Int)`, `tcp_recv(read TcpStream) -> Result(Bytes, Int)`, `tcp_recv_buf(read TcpStream, inout ByteBuf, Int) -> Result(Int, Int)`, `tcp_set_timeout(read TcpStream, Int) -> Result(Unit, Int)`, `tcp_close_stream(take TcpStream) -> Unit`, `tcp_close_listener(take TcpListener) -> Unit`.
      - UDP: `udp_bind(port: Int) -> Result(UdpSocket, Int)` (`0` picks ephemeral loopback port), `udp_local_port(read UdpSocket) -> Int`, `udp_send_to(read UdpSocket, port: Int, read ByteBuf) -> Result(Int, Int)`, `udp_recv_from_buf(read UdpSocket, inout ByteBuf, max: Int) -> Result(UdpPacket, Int)` (`UdpPacket` is `Free` with `.port: Int` and `.len: Int`), `udp_set_timeout(read UdpSocket, ms: Int) -> Result(Unit, Int)`, `udp_close(take UdpSocket) -> Unit` (OS UDP + `kqueue`/`epoll` under `IoUring` + VOPR simulated drops/reordering/partitions/timeouts).
    - `Files` (`OsFiles`, `MockFiles`):
      - Whole-file: `file_write(read path, read Bytes) -> Result(Int, Int)`, `file_read(read path) -> Result(Bytes, Int)`, `file_read_buf(read path, max: Int) -> Result(ByteBuf, Int)`, `file_write_buf(read path, read ByteBuf) -> Result(Int, Int)`, `file_append_buf(read path, read ByteBuf) -> Result(Int, Int)`, `file_rename(read src, read dst) -> Result(Unit, Int)`, `file_remove(read path) -> Result(Unit, Int)`, `file_exists(read path) -> Bool`, `file_sync(read path) -> Result(Unit, Int)`.
      - Streaming linear `File`: `file_open(path: read Bytes, mode: Int) -> Result(File, Int)` (`0=read`, `1=write/create/trunc`, `2=append/create`, `3=rw/create`), `file_read_chunk(read File, inout ByteBuf, max: Int) -> Result(Int, Int)` (`ok(0)` on EOF), `file_write_chunk(read File, read ByteBuf) -> Result(Int, Int)`, `file_seek(read File, off: Int) -> Result(Int, Int)`, `file_size(read File) -> Result(Int, Int)`, `file_sync_fd(read File) -> Result(Unit, Int)`, `file_close(take File) -> Unit` (POSIX fds + VOPR VFS with `files`/`oom`/`crash` torn-write simulation).
    - `Sim`: `sim_is_active() -> Bool`, `sim_yield() -> Unit`, `sim_net_partition(port_a, port_b) -> Unit`, `sim_net_heal() -> Unit`, `sim_crash_recover() -> Unit`. `sim_fault_fired(code: Int) -> Bool` reports whether an OOM (`2`), file (`10`), or network (`11`) fault has fired in this simulation run. It returns false outside simulation; it does not attribute individual errors.
    - `Clock`: `clock_now_ms()`, `clock_tick(delta_ms)` under `OsClock` / `MockClock`.
    - `Env`: `env_get(read key)`, `env_mock_set(read key, read val)`, `args_count()`, `args_get(idx)` under `OsEnv` / `MockEnv`. `process_id() -> Int` returns the native process ID under `OsEnv` and a deterministic `1` under `MockEnv` or simulation.
    - `Stdio`: `stdio_write(read msg)`, `stdio_mock_len()` under `OsStdio` / `MockStdio`.
  - Audited C-ABI FFI (`with Ffi`): `extern fn c_sym(...) -> Ret with Ffi` verified against SHA-256-pinned `rain.ffi.json` (`R502`).
- Standard Library (`std/`) & `rain.toml`:
  - `import std.Sort` (`std/sort.rain`): `Sort.sort_list[T: Ord](xs: inout List(T)) -> Unit` (zero-allocation non-recursive Introsort: median-of-3 Hoare quicksort + insertion sort `<= 20` + $2\lfloor\log_2 n\rfloor$ heapsort fallback), `Sort.is_sorted[T: Ord](xs: read List(T)) -> Bool`, `Sort.binary_search[T: Ord](xs: read List(T), needle: read T) -> Int`.
  - `import std.Fmt` (`std/fmt.rain`): `Fmt.append_str`, `Fmt.append_crlf`, `Fmt.append_kv_line`, `Fmt.resp_simple`, `Fmt.resp_err`, `Fmt.resp_int`, `Fmt.resp_nil`, `Fmt.resp_bulk`, `Fmt.resp_bulk_slice`.
  - `import std.Utf8` (`std/utf8.rain`): `pub value struct Utf8Step { rune: Int, next_offset: Int }`, `Utf8.is_valid[r](s: Slice(r)) -> Bool`, `Utf8.count[r](s: Slice(r)) -> Result(Int, Int)`, `Utf8.next_rune[r](s: Slice(r), offset: Int) -> Result(Utf8Step, Int)` (strict RFC 3629).
  - `import std.Crypto` (`std/crypto.rain`): `Crypto.sha256[r](s: Slice(r)) -> Result(Bytes, Int)`, `Crypto.sha256_hex[r](s: Slice(r)) -> Result(Bytes, Int)`, `Crypto.hmac_sha256[rk, rm](key: Slice(rk), msg: Slice(rm)) -> Result(Bytes, Int)`, `Crypto.hmac_sha256_hex[rk, rm](key: Slice(rk), msg: Slice(rm)) -> Result(Bytes, Int)`, `Crypto.hex_encode[r](s: Slice(r)) -> Result(Bytes, Int)`, `Crypto.ct_eq[r1, r2](a: Slice(r1), b: Slice(r2)) -> Bool`.
  - `import std.Json` (`std/json.rain`): `pub enum JsonVal { JNull, JBool(Bool), JNum(Float64), JStr(Bytes), JArr(Int, Int), JObj(Int, Int) }`, `pub struct JsonEntry { key: Bytes, val_idx: Int }`, `pub linear struct JsonDoc`, `Json.parse[r](s: Slice(r)) -> Result(JsonDoc, Int)`, `Json.free_doc(doc: take JsonDoc) -> Unit`, `Json.encode(doc: read JsonDoc, out: inout ByteBuf) -> Result(Unit, Int)`, `Json.root_idx(doc: read JsonDoc) -> Int`, `Json.get_node(doc: read JsonDoc, idx: Int) -> Result(JsonVal, Int)`, `Json.obj_get(doc: read JsonDoc, obj_idx: Int, key: read Bytes) -> Result(Int, Int)`, `Json.arr_len(doc: read JsonDoc, arr_idx: Int) -> Result(Int, Int)`, `Json.arr_get(doc: read JsonDoc, arr_idx: Int, pos: Int) -> Result(Int, Int)`.
  - Debugging: dev and `--sanitize` builds automatically emit C17 `#line <line> "<src>.rain"` directives and `-g` DWARF line tables pointing back to `.rain` source lines.
- Inline tests & VOPR (`rain sim`): `test "name" { ... }` blocks have no ambient effects (wrap OS I/O in `handle Files with OsFiles` / `handle Net with IoUring`) and support `try`, `expect(cond)`, and `expect_eq(a, b)`. When inline `test "..."` blocks exist, `rain sim` runs them in `"mode": "test"` (otherwise it runs `main()`); write VOPR-tolerant tests by checking `sim_is_active()` when handling injected `err(2)`/`err(10)`/`err(11)`/`err(12)` faults while asserting exact values when `not sim_is_active()`. `--faults oom` exercises fallible heap growth and fallible copies, including `bytes_from_slice`. Bare literals longer than 23 bytes and infallible value clones allocate directly and abort on actual allocation failure; they do not produce a simulated `bytes_grow` event. Use `str_slice` for static, allocation-free text.

---

## 5. Diagnostic Contract (`--json`)

Every compiler error returns structured JSON containing:
- `code` (`R####`), `line`, `col`, `message`, and `fix_hint` (referencing concrete variable names and source lines).
