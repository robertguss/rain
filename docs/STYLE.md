# Rain TigerStyle

Rain adapts [TigerBeetle's TigerStyle](https://github.com/tigerbeetle/tigerbeetle/blob/main/docs/TIGER_STYLE.md) to a zero-comment C17 compiler and systems runtime. Design goals are ordered strictly: **Safety -> Performance -> Developer Experience**.

---

## 1. Safety & Control Flow

- **Hard function length cap: `<= 70` lines** per C function in `src/` and `runtime/`. Split large passes by keeping control flow in parent functions and extracting cohesive helpers.
- **Hard line length cap: `<= 100` columns** across `src/`, `runtime/`, `grammar/`, `tools/`, `site/`, and `formal/*.py`, using 4-space indentation.
- **Explicit upper bounds on everything:**
  - Every parser and checker recursion tracks `depth` against `RAIN_AST_DEPTH_MAX` (`128`), emitting diagnostic `R003` rather than overflowing the stack.
  - Tables, token streams, arenas, and runtime pools carry explicit hard bounds (`src/rainc.h`, `runtime/rain_rt_internal.h`).
- **Operating errors vs. programmer bugs:**
  - Invalid user `.rain` source (syntax errors, depth/cap overflow, type/linearity/region/effect violations) is an **operating error**: emit a structured `--json` diagnostic `R####` and exit cleanly without crashing.
  - Violated internal compiler invariants (null resolved type after `check_program`, out-of-bounds table index, unexpected AST tag in `emit_c`) are **programmer bugs**: crash immediately via `assert(...)`.
- **Assertion discipline:**
  - Maintain paired assertions at producer/consumer boundaries and encode layout/limit invariants with `_Static_assert`.
  - **Split compound assertions:** write `assert(a); assert(b);` instead of `assert(a && b);`.
  - Use executable assertions rather than prose comments to lock non-obvious invariants.
- **Upfront arena memory management (`src/`):**
  - `rainc` allocates AST, token, and checker state from one upfront bounded bump arena (`RainArena`) torn down in a single call on exit.
- **Explicit integer widths & positive invariants:**
  - Prefer `uint32_t`, `int64_t`, `uint64_t`, and `size_t` over ambiguous `int` for indices, counts, and byte sizes.
  - State comparisons positively and brace multi-line `if` branches.

---

## 2. Naming & Zero-Comment Policy

- **`snake_case`** for C/Python/Rain functions, variables, and files; **`PascalCase`** for types, structs, enums, traits, effects, and modules.
- **Big-endian qualifiers & units last:** `depth_max`, `byte_count`, `arena_cap_bytes`, `field_index`.
- **Distinguish `index`, `count`, and `size`:** `index` is 0-based, `count` is element count, `size` is byte size.
- **Zero code comments (Charter rule):**
  - Source files across this repository (`.c`, `.h`, `.y`, `.lean`, `.py`, `.tla`, `.cfg`, `.rain`) must contain zero comments.
  - Record rationale in Markdown docs (`docs/`), executable assertions, and git commit messages.

---

## 3. Mechanical Enforcement

`tests/run_all.py` (`audit_tiger_style` and `audit_zero_comments`) enforces objective rules automatically:
1. Every C function in `src/` and `runtime/` is `<= 70` lines.
2. Every line across `src/`, `runtime/`, `grammar/`, `tools/`, `site/`, and `formal/*.py` is `<= 100` columns, with zero compound `assert(a && b)` statements in `src/` and `runtime/`.
3. Zero code comments across `src/`, `runtime/`, `cli/`, `tools/`, `grammar/` (excluding `reject/` fixtures), `formal/`, `examples/`, `std/`, `benchmarks/`, `site/`, and `tests/`, plus `rain format --check --forbid-comments` across all tracked `.rain` files.
4. Zero compiler warnings under `-std=c17 -Wall -Wextra -Werror` and clean execution under ASan + UBSan.
5. Zero bytes of build artifacts left in the repository.

### Test caches

During verification, use the worker's `RAIN_CACHE_DIR` for normal builds. The runner seeds compiler binaries, runtime archives, interfaces, objects, precompiled headers, compiler probes and the versioned Lean module once per run. Each suite gets a private directory. Treat seeded files as immutable because they can be hard links. Replace entries atomically and let the runner remove its own directories. Keep a fresh temporary cache for tests that depend on a cold build or deliberately modify artifacts.
