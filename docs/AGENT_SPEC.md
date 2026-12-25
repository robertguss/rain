# Rain Agent Spec (`0.14.0-dev`)

Compact, CI-compiled authoring contract for AI agents. Do NOT hand-edit; regenerate with `python3 -B tools/build_agent_spec.py --write`.

## 1. Low-Token Workflow & Toolchain

- **Version / Targets:** `rain 0.14.0-dev`; targets: `native`, `wasm32-wasip1`, `wasm32-unknown-unknown`.
- **Zero-comment source rule:** Never write `//` or `/*` comments in `.rain` files (`rain format --check --forbid-comments` enforces this).
- **Discover one API without dumping whole modules:**
  - `rain doc --symbol NAME std.Mod --json` (exact signature, fields, variants, effects)
  - `rain inspect --symbol NAME FILE` (local + imported symbol refs)
- **Speculative check (no disk edit):** `rain check --stdin --virtual-path path/to/file.rain --json`
- **Verify & audit:** `rain check --json FILE`, `rain test --sanitize --json FILE`, `rain audit --json FILE`, `rain diff OLD.rain NEW.rain --json`.
- **MCP (`rain mcp`):** Read-only tools `rain_check`, `rain_doc`, `rain_inspect`, `rain_test`, `rain_sim`, `rain_diff`, `rain_format`, `rain_audit`.
- **Safe edits only:** Apply `suggested_edits` only when `safety == "behavior_preserving"`. Never silence errors with `with Panic`, `+%`/`-%`/`*%` (unless modular wraparound is specified), or `_ = res`.

## 2. Reserved Keywords

`and`, `arena`, `break`, `close`, `const`, `continue`, `cown`, `defer`, `derive`, `else`, `enum`, `err`, `errdefer`, `export`, `extern`, `false`, `fn`, `for`, `handle`, `if`, `impl`, `import`, `in`, `inout`, `isolate`, `let`, `linear`, `match`, `module`, `not`, `ok`, `or`, `pub`, `read`, `retry`, `return`, `scope`, `spawn`, `struct`, `take`, `test`, `trait`, `true`, `try`, `value`, `var`, `when`, `while`, `with`, `yield`

Avoid naming functions/fields `handle`, `close`, `value`, `linear`, `arena`, `when`, `cown`, `retry`, `yield`, `scope`, `spawn`, `read`, `inout`, `take`, `try`, `ok`, `err`, `and`, `or`, `not`.

## 3. Core Syntax & Declarations

- Header: `module Name` (UpperCamelCase), `import std.Str`, `import LocalMod`.
- **Module qualification rule:** Imported **functions** MUST be module-qualified (`Str.trim`, `Json.parse`, `Time.add_ms`, `Regex.compile`); imported **types**, **constants**, and **builtins** MUST be unqualified (`JsonDoc`, `MS_PER_SEC`, `bytes_len`).
- Declarations: `pub fn`, `pub struct S { a: Int, b: Bytes }` (**no `pub` on fields!**), `pub value struct`, `pub linear struct`, `pub enum E { Empty, Val(Int) }`, `pub const K: Int = 1`, `derive(Eq, Hash, Ord, Clone, Json)`.
- Bindings: `let x = expr` (immutable), `var x = expr` (mutable; **never `let mut`**), `_ = expr` (discard; **never `let _ = expr`**).
- Struct literals: `S { a: x, b: y }` (**no `take`/`read` prefix inside `{ ... }`**).
- Enums: construct `E.Val(1)` / `ok(v)` / `err(e)`. Match arms **MUST use `=> { ... }` braces and NO trailing commas between arms**:
  ```rain
  match read r {
      E.Empty => { return 0 }
      E.Val(n) => { return n }
  }
  ```
- Value expressions: `let v = if c { yield 1 } else { yield 2 }` and `match ... { ... => { yield x } }`.
- Error propagation: `let x = try fallible() else 1` (maps `err(_)` lazily to `1`).
- Tests: `test "name" { ... }`. `expect(cond)` and `expect_eq(a, b)` are ONLY valid inside `test` blocks or `Result(_, Int)` functions.

## 4. Ownership Tiers & Call-Site Modes

| Tier | Types | Move/Drop | Call-site mode |
| --- | --- | --- | --- |
| `Free` | `Int`/`i64`, `u8..u64`, `i8..i32`, `f32`, `f64`/`Float64`, `Bool`, `Unit`, `value struct`, `fn(...)`, `ExternPtr(Tag)` | Copy | None |
| `Owned` | `Bytes`, `ByteBuf`, `List(T)`, `Map(K, V)`, `Set(K)`, structs/enums holding them | Move-only, auto-dropped LIFO | Required: `read x`, `inout x`, `take x` |
| `Linear` | `Arena`, `Pool`, `File`, `Dir`, `TcpStream`, `JsonDoc`, `linear struct` | Must close on EVERY path | `with var h = ... { ... } close ...`, `defer`, `errdefer` |

- Inspect borrowed `Owned`/`Linear` enums/Results with `match read x { ... }`.
- `list_push(inout xs, list_len(read xs))` is valid (pure `Free` arg with `inout`).

## 5. Exact-Width Scalars, Casts & Wuffs Bounds

- `Int == i64`, `Float64 == f64`; exact widths `u8`, `u16`, `u32`, `u64`, `i8`, `i16`, `i32`, `i64`, `f32`, `f64`.
- Lossless widening / exact literal casts: `Int(x)` / `i64(x)`, `Float64(x)` / `f64(x)`, `u32(x)`, `u16(x)`, `u8(x)`. Checked narrowing: `cast_checked(u16, x)` -> `Result`. Wrapping truncation: `truncate(u8, x)`.
- Arithmetic (`+`, `-`, `*`, `/`, `%`): prove bounds with `if`/`while` guards, use `add_checked`/`sub_checked`/`mul_checked`/`div_checked`/`rem_checked` (for `Int`), or widen narrow scalars (`u32(a) + u32(b)`). Never add `with Panic`.
- Indexing `xs[i]` and field paths `s.items[i]`: guard `0 <= i and i < list_len(read s.items)` (or `slice_len`/`bytes_len`). Mutating `s` or `s.items` invalidates prior length facts.
- Subslice `sl[a..b]`: bind start/end and guard `0 <= a and a <= b and b <= slice_len(sl)`.

## 6. Essential Builtins (No Import Needed; Never Module-Qualify)

- **Bytes & Slice:** `str_slice("lit")` (string literals ONLY -> `Slice`), `bytes_slice(read b, 0, bytes_len(read b))` (non-literal `Bytes -> Result(Slice, Int)`), `bytes_from_slice(sl) -> Result(Bytes, Int)`, `bytes_len(read b)`, `bytes_byte_at(read b, i)` / `b[i]`, `bytes_eq(read a, read b)`, `slice_len(sl)`, `slice_byte_at(sl, i)` / `sl[i]`, `slice_parse_int(sl) -> Result(Int, Int)`.
- **Containers (`cap >= 1`! `cap == 0` returns `err(1)`):** `list_new(T, cap)`, `list_len(read xs)`, `list_push(inout xs, v) -> Result(Int, Int)` (discard length with `_ = try list_push(...) else 1`), `list_get(read xs, i)` / `xs[i]`, `list_set(inout xs, i, v)`, `list_pop(inout xs)`, `buf_new(cap)`, `buf_len(read b)`, `buf_push_byte(inout b, v)`, `buf_append_slice(inout b, sl)`, `buf_slice(read b, 0, buf_len(read b))`, `map_new(K, V, cap)`, `map_put(inout m, k, v)`, `map_get(read m, k)`.
- **Checked Math & Result:** `add_checked(a, b)`, `sub_checked(a, b)`, `mul_checked(a, b)`, `div_checked(a, b)`, `rem_checked(a, b)`, `ok(v)`, `err(e)`, `map_err(res, |e| => ...)`.

## 7. Effects & Capability Confinement

- Effects: `Net`, `Files`, `Clock`, `Env`, `Stdio`, `Entropy`, `Process`, `Signal`, `Panic`, `Ffi`. Declare with `fn f() -> R with Clock`.
- In tests/libraries, install mock handlers (`handle Clock with MockClock { ... }`, `MockFiles`, `MockNet`, `MockStdio`, `MockEnv`, `MockEntropy`); never install `Os*` handlers outside `main()`.

## 8. Top Agent Turn-Traps (Wrong -> Right)

1. `let mut x = 0` -> `var x = 0`
2. `let _ = f()` -> `_ = f()`
3. `pub struct S { pub x: Int }` -> `pub struct S { x: Int }`
4. `S { a: take x }` -> `S { a: x }`
5. `match x { A => 1, B => 2 }` -> `match x { A => { yield 1 } B => { yield 2 } }`
6. `as_slice(read b)` / `str_slice(b)` -> `bytes_slice(read b, 0, bytes_len(read b))`
7. `list_new(Int, 0)` -> `list_new(Int, 1)` (`cap >= 1` required)
8. `Str.bytes_len(read s)` -> `bytes_len(read s)` (builtins unqualified; std fns qualified: `Str.trim(sl)`)
9. `fn f(d: Json.JsonDoc)` / `Time.MS_PER_SEC` -> `fn f(d: JsonDoc)` / `MS_PER_SEC`
10. `match borrowed_enum` -> `match read borrowed_enum`
11. `a + b` on `u8` with `add_checked` -> widen `u16(a) + u16(b)` or guard bounds
12. `handle Net with IoUring` -> `handle Net with Evented`

## 9. Standard Library Index (`std/*.rain`)

Use `rain doc --symbol NAME std.Mod --json` for exact signatures:

- `std.Base64` (5): Base64Error, encode, decode, encode_url, decode_url
- `std.Cli` (10): CliError, collect_args, has_flag_with, has_flag, get_option_with, get_option, positional_count_with, positional_at_with, positional_count, positional_at
- `std.Crypto` (10): CryptoError, sha256, hex_encode, hex_decode, sha256_hex, sha1, sha1_hex, hmac_sha256, hmac_sha256_hex, ct_eq
- `std.Fmt` (10): FmtError, append_slice, append_str, append_bytes, append_int, append_float, append_bool, append_crlf, append_line, append_kv_line
- `std.Http` (49): HttpError, DEFAULT_MAX_HTTP_WIRE, HttpReqView, HttpResView, HttpHeader, decode_chunked, HttpHeaderMatch, header_get_from, header_get, parse_request_head, parse_request, parse_response_for, ... (+37)
- `std.Json` (31): JsonError, JsonVal, JsonEntry, JsonDoc, free_doc, root_idx, get_node, as_int, as_float, new_doc, set_root, add_null, ... (+19)
- `std.Log` (9): LogError, LogVal, LogField, write_fields, emit_fields_stdio, write_msg, emit_msg_stdio, write_event, emit_stdio
- `std.Math` (22): PI, TAU, E, LN2, LN10, LOG2E, HALF_PI, SQRT2, clamp, lerp, exp, exp2, ... (+10)
- `std.Path` (8): PathError, is_abs, clean, join, basename, dirname, extension, safe_rel
- `std.Rand` (14): RandError, Rng, from_key, from_seed, from_entropy, next_u32, next_u64, next_bool, next_f64, below_u64, range_int, choose_index, ... (+2)
- `std.Regex` (20): MAX_REGEX_INSTS, MAX_REGEX_DEPTH, MAX_REGEX_CAPTURES, RegexError, Span, Match, Captures, Regex, compile, group_count, is_match, find_from, ... (+8)
- `std.Sort` (8): is_sorted, is_sorted_by, sort_range, sort_list, sort_range_by, sort_by, binary_search, binary_search_by
- `std.Str` (19): StrError, ascii_lower, ascii_upper, is_ascii_space, eq_ci, starts_with, ends_with, find_byte, rfind_byte, find, contains, contains_ci, ... (+7)
- `std.Time` (31): TimeError, MS_PER_SEC, MS_PER_MIN, MS_PER_HOUR, MS_PER_DAY, MIN_CIVIL_UNIX_MS, MAX_CIVIL_UNIX_MS, CivilDateTime, OffsetDateTime, is_leap_year, days_in_month, validate_civil, ... (+19)
- `std.Url` (6): UrlError, UrlView, parse, query_get, percent_encode, percent_decode
- `std.Utf8` (5): Utf8Error, Utf8Step, next_rune, count, is_valid
