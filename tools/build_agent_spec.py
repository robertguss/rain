import argparse
import pathlib
import re
import sys
from typing import List, Tuple

sys.dont_write_bytecode = True

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent
if str(REPO_ROOT / "tests") not in sys.path:
    sys.path.insert(0, str(REPO_ROOT / "tests"))

import _rain_test_util as rain

AGENTS_MD_MAX_BYTES = 2048
AGENT_SPEC_MAX_BYTES = 16000
AGENT_SPEC_MAX_TOKENS = 4000

PUB_DECL_RE = re.compile(
    r"^pub\s+(?:(?:value|linear|extern|wire\([^)]*\))\s+)*"
    r"(?:fn|struct|enum|trait|const)\s+([A-Za-z_][A-Za-z0-9_]*)",
    re.MULTILINE,
)
MODULE_RE = re.compile(r"^module\s+([A-Z][A-Za-z0-9_]*)", re.MULTILINE)
KW_RE = re.compile(r'\{"([a-z]+)",\s*KW_')
BUILTIN_REG_RE = re.compile(r'^\s*\{"([a-z][a-z0-9_]*)",', re.MULTILINE)
SPEC_BUILTIN_RE = re.compile(r"`([a-z][a-z0-9_]*)\(")
KNOWN_SYNTAX_CALLS = {
    "ok", "err", "u8", "u16", "u32", "u64", "i8", "i16", "i32", "i64", "f32", "f64",
}


def extract_registered_builtins() -> set[str]:
    reg_src = (REPO_ROOT / "src" / "builtin_reg.c").read_text(encoding="utf-8")
    return set(BUILTIN_REG_RE.findall(reg_src)) | KNOWN_SYNTAX_CALLS


def est_tokens(text: str) -> int:
    return (len(text.encode("utf-8")) + 3) // 4


def extract_keywords() -> List[str]:
    lex_src = (REPO_ROOT / "grammar" / "lex.c").read_text(encoding="utf-8")
    return sorted(set(KW_RE.findall(lex_src)))


def extract_std_index() -> List[Tuple[str, List[str]]]:
    rows: List[Tuple[str, List[str]]] = []
    for path in sorted((REPO_ROOT / "std").glob("*.rain")):
        txt = path.read_text(encoding="utf-8")
        mm = MODULE_RE.search(txt)
        mod = mm.group(1) if mm else path.stem.capitalize()
        syms = PUB_DECL_RE.findall(txt)
        seen: List[str] = []
        for s in syms:
            if s not in seen:
                seen.append(s)
        rows.append((mod, seen))
    return rows


def render_agent_spec() -> str:
    kws = extract_keywords()
    std_rows = extract_std_index()
    targets = ", ".join(f"`{t}`" for t in rain.VALID_TARGETS)
    std_lines = []
    for mod, syms in std_rows:
        preview = ", ".join(syms[:12])
        if len(syms) > 12:
            preview += f", ... (+{len(syms) - 12})"
        std_lines.append(f"- `std.{mod}` ({len(syms)}): {preview}")
    std_block = "\n".join(std_lines)
    kw_line = ", ".join(f"`{k}`" for k in kws)

    return (
        f"# Rain Agent Spec (`{rain.RAIN_VERSION}`)\n\n"
        "Compact, CI-compiled authoring contract for AI agents. "
        "Do NOT hand-edit; regenerate with `python3 -B tools/build_agent_spec.py --write`.\n\n"
        "## 1. Low-Token Workflow & Toolchain\n\n"
        f"- **Version / Targets:** `rain {rain.RAIN_VERSION}`; targets: {targets}.\n"
        "- **Zero-comment source rule:** Never write `//` or `/*` comments in `.rain` files "
        "(`rain format --check --forbid-comments` enforces this).\n"
        "- **Discover one API without dumping whole modules:**\n"
        "  - `rain doc --symbol NAME std.Mod --json` (exact signature, fields, variants, effects)\n"
        "  - `rain inspect --symbol NAME FILE` (local + imported symbol refs)\n"
        "- **Speculative check (no disk edit):** "
        "`rain check --stdin --virtual-path path/to/file.rain --json`\n"
        "- **Verify & audit:** `rain check --json FILE`, `rain test --sanitize --json FILE`, "
        "`rain audit --json FILE`, `rain diff OLD.rain NEW.rain --json`.\n"
        "- **MCP (`rain mcp`):** Read-only tools `rain_check`, `rain_doc`, `rain_inspect`, "
        "`rain_test`, `rain_sim`, `rain_diff`, `rain_format`, `rain_audit`.\n"
        "- **Safe edits only:** Apply `suggested_edits` only when "
        "`safety == \"behavior_preserving\"`. Never silence errors with `with Panic`, "
        "`+%`/`-%`/`*%` (unless modular wraparound is specified), or `_ = res`.\n\n"
        "## 2. Reserved Keywords\n\n"
        f"{kw_line}\n\n"
        "Avoid naming functions/fields `handle`, `close`, `value`, `linear`, `arena`, "
        "`when`, `cown`, `retry`, `yield`, `scope`, `spawn`, `read`, `inout`, `take`, "
        "`try`, `ok`, `err`, `and`, `or`, `not`.\n\n"
        "## 3. Core Syntax & Declarations\n\n"
        "- Header: `module Name` (UpperCamelCase), `import std.Str`, `import LocalMod`.\n"
        "- **Module qualification rule:** Imported **functions** MUST be module-qualified "
        "(`Str.trim`, `Json.parse`, `Time.add_ms`, `Regex.compile`); imported **types**, "
        "**constants**, and **builtins** MUST be unqualified "
        "(`JsonDoc`, `MS_PER_SEC`, `bytes_len`).\n"
        "- Declarations: `pub fn`, `pub struct S { a: Int, b: Bytes }` (**no `pub` on fields!**), "
        "`pub value struct`, `pub linear struct`, `pub enum E { Empty, Val(Int) }`, "
        "`pub const K: Int = 1`, `derive(Eq, Hash, Ord, Clone, Json)`.\n"
        "- Bindings: `let x = expr` (immutable), `var x = expr` (mutable; **never `let mut`**), "
        "`_ = expr` (discard; **never `let _ = expr`**).\n"
        "- Struct literals: `S { a: x, b: y }` (**no `take`/`read` prefix inside `{ ... }`**).\n"
        "- Enums: construct `E.Val(1)` / `ok(v)` / `err(e)`. Match arms **MUST use `=> { ... }` "
        "braces and NO trailing commas between arms**:\n"
        "  ```rain\n"
        "  match read r {\n"
        "      E.Empty => { return 0 }\n"
        "      E.Val(n) => { return n }\n"
        "  }\n"
        "  ```\n"
        "- Value expressions: `let v = if c { yield 1 } else { yield 2 }` and "
        "`match ... { ... => { yield x } }`.\n"
        "- Error propagation: `let x = try fallible() else 1` (maps `err(_)` lazily to `1`).\n"
        "- Tests: `test \"name\" { ... }`. `expect(cond)` and `expect_eq(a, b)` are ONLY valid "
        "inside `test` blocks or `Result(_, Int)` functions.\n\n"
        "## 4. Ownership Tiers & Call-Site Modes\n\n"
        "| Tier | Types | Move/Drop | Call-site mode |\n"
        "| --- | --- | --- | --- |\n"
        "| `Free` | `Int`/`i64`, `u8..u64`, `i8..i32`, `f32`, `f64`/`Float64`, `Bool`, `Unit`, "
        "`value struct`, `fn(...)`, `ExternPtr(Tag)` | Copy | None |\n"
        "| `Owned` | `Bytes`, `ByteBuf`, `List(T)`, `Map(K, V)`, `Set(K)`, structs/enums "
        "holding them | Move-only, auto-dropped LIFO | Required: `read x`, `inout x`, `take x` |\n"
        "| `Linear` | `Arena`, `Pool`, `File`, `Dir`, `TcpStream`, `JsonDoc`, `linear struct` | "
        "Must close on EVERY path | `with var h = ... { ... } close ...`, `defer`, `errdefer` |\n\n"
        "- Inspect borrowed `Owned`/`Linear` enums/Results with `match read x { ... }`.\n"
        "- `list_push(inout xs, list_len(read xs))` is valid (pure `Free` arg with `inout`).\n\n"
        "## 5. Exact-Width Scalars, Casts & Wuffs Bounds\n\n"
        "- `Int == i64`, `Float64 == f64`; exact widths `u8`, `u16`, `u32`, `u64`, "
        "`i8`, `i16`, `i32`, `i64`, `f32`, `f64`.\n"
        "- Lossless widening / exact literal casts: `Int(x)` / `i64(x)`, `Float64(x)` / `f64(x)`, "
        "`u32(x)`, `u16(x)`, `u8(x)`. Checked narrowing: `cast_checked(u16, x)` -> `Result`. "
        "Wrapping truncation: `truncate(u8, x)`.\n"
        "- Arithmetic (`+`, `-`, `*`, `/`, `%`): prove bounds with `if`/`while` guards, "
        "use `add_checked`/`sub_checked`/`mul_checked`/`div_checked`/`rem_checked` (for `Int`), "
        "or widen narrow scalars (`u32(a) + u32(b)`). Never add `with Panic`.\n"
        "- Indexing `xs[i]` and field paths `s.items[i]`: guard `0 <= i and i < list_len(read "
        "s.items)` (or `slice_len`/`bytes_len`). Mutating `s` or `s.items` invalidates prior "
        "length facts.\n"
        "- Subslice `sl[a..b]`: bind start/end and guard "
        "`0 <= a and a <= b and b <= slice_len(sl)`.\n\n"
        "## 6. Essential Builtins (No Import Needed; Never Module-Qualify)\n\n"
        "- **Bytes & Slice:** `str_slice(\"lit\")` (string literals ONLY -> `Slice`), "
        "`bytes_slice(read b, 0, bytes_len(read b))` "
        "(non-literal `Bytes -> Result(Slice, Int)`), "
        "`bytes_from_slice(sl) -> Result(Bytes, Int)`, `bytes_len(read b)`, "
        "`bytes_byte_at(read b, i)` / `b[i]`, `bytes_eq(read a, read b)`, "
        "`slice_len(sl)`, `slice_byte_at(sl, i)` / `sl[i]`, "
        "`slice_parse_int(sl) -> Result(Int, Int)`.\n"
        "- **Containers (`cap >= 1`! `cap == 0` returns `err(1)`):** `list_new(T, cap)`, "
        "`list_len(read xs)`, `list_push(inout xs, v) -> Result(Int, Int)` "
        "(discard length with `_ = try list_push(...) else 1`), `list_get(read xs, i)` / `xs[i]`, "
        "`list_set(inout xs, i, v)`, `list_pop(inout xs)`, "
        "`buf_new(cap)`, `buf_len(read b)`, `buf_push_byte(inout b, v)`, "
        "`buf_append_slice(inout b, sl)`, `buf_slice(read b, 0, buf_len(read b))`, "
        "`map_new(K, V, cap)`, `map_put(inout m, k, v)`, `map_get(read m, k)`.\n"
        "- **Checked Math & Result:** `add_checked(a, b)`, `sub_checked(a, b)`, "
        "`mul_checked(a, b)`, `div_checked(a, b)`, `rem_checked(a, b)`, "
        "`ok(v)`, `err(e)`, `map_err(res, |e| => ...)`.\n\n"
        "## 7. Effects & Capability Confinement\n\n"
        "- Effects: `Net`, `Files`, `Clock`, `Env`, `Stdio`, `Entropy`, `Process`, `Signal`, "
        "`Panic`, `Ffi`. Declare with `fn f() -> R with Clock`.\n"
        "- In tests/libraries, install mock handlers (`handle Clock with MockClock { ... }`, "
        "`MockFiles`, `MockNet`, `MockStdio`, `MockEnv`, `MockEntropy`); never install `Os*` "
        "handlers outside `main()`.\n\n"
        "## 8. Top Agent Turn-Traps (Wrong -> Right)\n\n"
        "1. `let mut x = 0` -> `var x = 0`\n"
        "2. `let _ = f()` -> `_ = f()`\n"
        "3. `pub struct S { pub x: Int }` -> `pub struct S { x: Int }`\n"
        "4. `S { a: take x }` -> `S { a: x }`\n"
        "5. `match x { A => 1, B => 2 }` -> `match x { A => { yield 1 } B => { yield 2 } }`\n"
        "6. `as_slice(read b)` / `str_slice(b)` -> `bytes_slice(read b, 0, bytes_len(read b))`\n"
        "7. `list_new(Int, 0)` -> `list_new(Int, 1)` (`cap >= 1` required)\n"
        "8. `Str.bytes_len(read s)` -> `bytes_len(read s)` "
        "(builtins unqualified; std fns qualified: `Str.trim(sl)`)\n"
        "9. `fn f(d: Json.JsonDoc)` / `Time.MS_PER_SEC` -> `fn f(d: JsonDoc)` / `MS_PER_SEC`\n"
        "10. `match borrowed_enum` -> `match read borrowed_enum`\n"
        "11. `a + b` on `u8` with `add_checked` -> widen `u16(a) + u16(b)` or guard bounds\n"
        "12. `handle Net with IoUring` -> `handle Net with Evented`\n\n"
        "## 9. Standard Library Index (`std/*.rain`)\n\n"
        "Use `rain doc --symbol NAME std.Mod --json` for exact signatures:\n\n"
        f"{std_block}\n"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Compile or verify docs/AGENT_SPEC.md")
    parser.add_argument("--write", action="store_true", help="Write docs/AGENT_SPEC.md")
    parser.add_argument("--check", action="store_true", help="Verify size and drift gates")
    args = parser.parse_args()
    spec = render_agent_spec()
    spec_path = REPO_ROOT / "docs" / "AGENT_SPEC.md"
    agents_path = REPO_ROOT / "AGENTS.md"
    spec_bytes = len(spec.encode("utf-8"))
    spec_tokens = est_tokens(spec)
    agents_bytes = len(agents_path.read_text(encoding="utf-8").encode("utf-8"))

    if args.write:
        spec_path.write_text(spec, encoding="utf-8")
        print(
            f"WROTE {spec_path.name} ({spec_bytes} B, ~{spec_tokens} tok; "
            f"AGENTS.md={agents_bytes} B)"
        )
        if not args.check:
            return 0

    if args.check or not args.write:
        if agents_bytes >= AGENTS_MD_MAX_BYTES:
            print(
                f"FAIL: AGENTS.md is {agents_bytes} B (must be < {AGENTS_MD_MAX_BYTES} B)",
                file=sys.stderr,
            )
            return 1
        if spec_bytes >= AGENT_SPEC_MAX_BYTES or spec_tokens >= AGENT_SPEC_MAX_TOKENS:
            print(
                f"FAIL: docs/AGENT_SPEC.md is {spec_bytes} B / ~{spec_tokens} tok "
                f"(must be < {AGENT_SPEC_MAX_BYTES} B / < {AGENT_SPEC_MAX_TOKENS} tok)",
                file=sys.stderr,
            )
            return 1
        if not spec_path.is_file() or spec_path.read_text(encoding="utf-8") != spec:
            print(
                "FAIL: docs/AGENT_SPEC.md is out of sync; run "
                "python3 -B tools/build_agent_spec.py --write",
                file=sys.stderr,
            )
            return 1
        sec6 = spec.split("## 6. ", 1)[1].split("## 7. ", 1)[0]
        known_builtins = extract_registered_builtins()
        bad_builtins = sorted(set(SPEC_BUILTIN_RE.findall(sec6)) - known_builtins)
        if bad_builtins:
            print(
                f"FAIL: docs/AGENT_SPEC.md section 6 cites unknown builtins: {bad_builtins}",
                file=sys.stderr,
            )
            return 1
        print(
            f"PASS [agent_spec] AGENTS.md={agents_bytes} B (< {AGENTS_MD_MAX_BYTES} B), "
            f"docs/AGENT_SPEC.md={spec_bytes} B / ~{spec_tokens} tok (< {AGENT_SPEC_MAX_TOKENS})"
        )
        return 0
    return 0


if __name__ == "__main__":
    sys.exit(main())
