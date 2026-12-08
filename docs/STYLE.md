# Rain TigerStyle

Rain's engineering style adapts [TigerBeetle's TigerStyle](https://github.com/tigerbeetle/tigerbeetle/blob/main/docs/TIGER_STYLE.md) to a formally verified, zero-comment native compiler and systems runtime. Design goals are ordered strictly: **Safety -> Performance -> Developer Experience**.

---

## 1. Safety & Control Flow

- **Hard function length cap: `<= 70` lines** per C function in `src/`. Split large passes by centralizing control flow (`switch`/`if`) in the parent and extracting pure leaf helpers ("push `if`s up and `for`s down").
- **Hard line length cap: `<= 100` columns** across `src/`, `grammar/`, `tools/`, and `formal/`, using 4-space indentation.
- **Explicit upper bounds on everything:**
  - Every parser/checker recursion tracks `depth` against `RAIN_AST_DEPTH_MAX` (128), returning diagnostic `R003` rather than overflowing the stack.
  - Every table, token buffer, environment, and loop has an explicit finite cap (`RAIN_TOKEN_COUNT_MAX`, `RAIN_ENV_COUNT_MAX`, `RAIN_ARG_COUNT_MAX`, `RAIN_FIELD_COUNT_MAX`, `RAIN_REGION_PARAM_MAX` in `src/rainc.h`).
- **Operating errors vs. programmer bugs:**
  - Invalid user `.rain` source (syntax errors, depth overflow, type/linearity/region/effect violations) is an **operating error**: emit a structured `--json` diagnostic `R####` and exit cleanly without crashing.
  - Violated internal invariants (null resolved type after `check_program`, out-of-bounds table index, unexpected AST tag in `emit_c`) are **programmer bugs**: crash immediately via `assert(...)`.
- **Assertion discipline:**
  - Maintain high assertion density across `src/` (target `>= 2` assertions per non-trivial function).
  - **Paired assertions:** assert invariants at both producer and consumer boundaries (e.g., `parse.c` node creation paired with `check.c` validation and `emit_c.c` lowering).
  - **Split compound assertions:** write `assert(a); assert(b);` instead of `assert(a && b);`.
  - **Assert positive and negative space** and encode struct/limit sanity checks with `_Static_assert`.
  - Use executable assertions instead of prose comments to lock surprising invariants.
- **Upfront arena memory management (`src/`):**
  - `rainc` allocates AST, token, and type-checker structures from one upfront bounded bump arena (`RainArena`) initialized at startup and released in a single teardown call on exit — zero scattered `malloc`/`realloc` leaks.
  - In the native `Cown`/`when` concurrency runtime, enforce strict TigerStyle: **zero recursion and zero dynamic allocation after initialization**.
- **Explicit integer widths & positive invariants:**
  - Prefer `uint32_t`, `int64_t`, `uint64_t`, and `size_t` (only for raw byte/memory sizes) over ambiguous `int` for indices and counts.
  - State comparisons positively (`if (index < count) { ... } else { ... }`) and brace multi-line `if` branches.

---

## 2. Naming & Clarity

- **`snake_case`** for C/Python/Rain functions, variables, and files; **`PascalCase`** for types, structs, effects, and modules.
- **Big-endian qualifiers & units last:** `depth_max`, `byte_count`, `arena_cap_bytes`, `field_index` (not `max_depth` or `num_fields`).
- **Distinguish `index`, `count`, and `size`:** `index` is 0-based, `count` is element count, `size` is byte size.
- **No sloppy abbreviations** (`source`/`target` symmetry over `src`/`dst` when writing new code; `count`/`index`/`capacity` over cryptic shorthands).
- **Zero code comments (locked Charter override):**
  - Unlike TigerBeetle's prose-comment rule, Rain strictly forbids comments in all source files (`.c`, `.h`, `.y`, `.lean`, `.py`, `.tla`, `.cfg`, `.rain`).
  - Honor TigerStyle's *"always say why"* through **executable `_Static_assert`/`assert` invariants**, **descriptive git commit messages**, and **Markdown documentation** under `docs/`.

---

## 3. Mechanical Enforcement

`tests/run_all.py` enforces the objective rules automatically on every run:
1. Every C function in `src/` is `<= 70` lines (verified with C literal stripping and multi-line signature tracking).
2. Every line across `src/`, `grammar/`, `tools/`, and `formal/*.py` is `<= 100` columns, with zero compound `assert(a && b)` statements.
3. Zero code comments across `src/`, `tools/`, `grammar/` (excluding `reject/` fixtures), `formal/`, `examples/`, `std/`, `stage1/`, and `tests/`, plus `rain format --check --forbid-comments` across all `.rain` files.
4. Zero compiler warnings under `-std=c17 -Wall -Wextra -Werror` and clean execution under ASan + UBSan.
5. Zero bytes of build artifacts left in the repository.
