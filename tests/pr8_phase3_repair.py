import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
from dataclasses import dataclass
from typing import Callable, List

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"


@dataclass
class RepairCase:
    name: str
    code: str
    broken: str
    hint_tokens: List[str]
    msg_tokens: List[str]
    repair: Callable[[str, str], str]


def extract_quoted_guard(hint: str) -> str:
    m = re.search(r"'(if [^']+)'", hint)
    assert m is not None, f"expected quoted if-guard in fix_hint: {hint!r}"
    return m.group(1)


CASES: List[RepairCase] = [
    RepairCase(
        name="R002_let_discard",
        code="R002",
        broken=(
            "module T\n"
            "fn work() -> Int {\n"
            "    return 7\n"
            "}\n"
            "fn main() -> Int {\n"
            "    let _ = work()\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["_ = expr", "let _ = expr"],
        msg_tokens=["_"],
        repair=lambda src, _hint: src.replace("let _ = work()", "_ = work()"),
    ),
    RepairCase(
        name="R002_match_expr",
        code="R002",
        broken=(
            "module T\n"
            "fn pick(flag: Bool) -> Int {\n"
            "    let x = match flag {\n"
            "        true => {\n"
            "            return 1\n"
            "        }\n"
            "        false => {\n"
            "            return 2\n"
            "        }\n"
            "    }\n"
            "    return x\n"
            "}\n"
        ),
        hint_tokens=["var", "match", "arm"],
        msg_tokens=["statement"],
        repair=lambda _src, _hint: (
            "module T\n"
            "fn pick(flag: Bool) -> Int {\n"
            "    var x = 0\n"
            "    match flag {\n"
            "        true => {\n"
            "            x = 1\n"
            "        }\n"
            "        false => {\n"
            "            x = 2\n"
            "        }\n"
            "    }\n"
            "    return x\n"
            "}\n"
        ),
    ),
    RepairCase(
        name="R105_closure_escape",
        code="R105",
        broken=(
            "module T\n"
            "fn make_inc() -> fn(Int) -> Int {\n"
            "    let f = |x: Int| -> Int {\n"
            "        return x +% 1\n"
            "    }\n"
            "    return f\n"
            "}\n"
        ),
        hint_tokens=["local bindings", "direct call arguments"],
        msg_tokens=["escape"],
        repair=lambda _src, _hint: (
            "module T\n"
            "fn apply_inc(v: Int, f: fn(Int) -> Int) -> Int {\n"
            "    return f(v)\n"
            "}\n"
            "fn run_inc(v: Int) -> Int {\n"
            "    return apply_inc(v, |x: Int| -> Int {\n"
            "        return x +% 1\n"
            "    })\n"
            "}\n"
        ),
    ),
    RepairCase(
        name="R201_unmanaged_linear",
        code="R201",
        broken=(
            "module T\n"
            "fn leak_buf() -> Result(Int, Int) {\n"
            "    let b = try buf_new(16)\n"
            "    return ok(buf_len(read b))\n"
            "}\n"
        ),
        hint_tokens=["'b'", "with var b", "close"],
        msg_tokens=["'b'", "not consumed"],
        repair=lambda _src, _hint: (
            "module T\n"
            "fn leak_buf() -> Result(Int, Int) {\n"
            "    with var b = try buf_new(16) {\n"
            "        return ok(buf_len(read b))\n"
            "    } close buf_free(take b)\n"
            "}\n"
        ),
    ),
    RepairCase(
        name="R206_spawn_use_after_take",
        code="R206",
        broken=(
            "module T\n"
            "fn send_msg() -> Int {\n"
            "    let msg = \"hello\"\n"
            "    scope {\n"
            "        spawn [take msg] {\n"
            "            _ = bytes_len(read msg)\n"
            "        }\n"
            "    }\n"
            "    return bytes_len(read msg)\n"
            "}\n"
        ),
        hint_tokens=["live binding", "borrow", "before transferring"],
        msg_tokens=["msg"],
        repair=lambda _src, _hint: (
            "module T\n"
            "fn send_msg() -> Int {\n"
            "    let msg = \"hello\"\n"
            "    let n = bytes_len(read msg)\n"
            "    scope {\n"
            "        spawn [take msg] {\n"
            "            _ = bytes_len(read msg)\n"
            "        }\n"
            "    }\n"
            "    return n\n"
            "}\n"
        ),
    ),
    RepairCase(
        name="R305_unknown_struct_field",
        code="R305",
        broken=(
            "module T\n"
            "import std.Http\n"
            "fn target_len[r](req: read HttpReqView(r)) -> Int {\n"
            "    return slice_len(req.path)\n"
            "}\n"
        ),
        hint_tokens=["available fields on 'HttpReqView'", "target", "headers_block"],
        msg_tokens=["HttpReqView", "path"],
        repair=lambda src, _hint: src.replace("req.path", "req.target"),
    ),
    RepairCase(
        name="R306_try_err_mismatch",
        code="R306",
        broken=(
            "module T\n"
            "import std.Url\n"
            "fn alloc_url() -> Result(Int, UrlError) {\n"
            "    with var b = try buf_new(16) {\n"
            "        return ok(buf_len(read b))\n"
            "    } close buf_free(take b)\n"
            "}\n"
        ),
        hint_tokens=["map_err", "Int", "UrlError"],
        msg_tokens=["Int", "UrlError"],
        repair=lambda src, _hint: src.replace(
            "try buf_new(16)",
            "try map_err(buf_new(16), |e| { return UrlError.Oom })",
        ),
    ),
    RepairCase(
        name="R307_qualified_const",
        code="R307",
        broken=(
            "module T\n"
            "import std.Math\n"
            "fn euler() -> Float64 {\n"
            "    return Math.E\n"
            "}\n"
        ),
        hint_tokens=["unqualified", "write 'E'"],
        msg_tokens=["Math.E"],
        repair=lambda src, _hint: src.replace("Math.E", "E"),
    ),
    RepairCase(
        name="R309_arg_count_mismatch",
        code="R309",
        broken=(
            "module T\n"
            "fn pair_sum(a: Int, b: Int) -> Int {\n"
            "    return a +% b\n"
            "}\n"
            "fn main() -> Int {\n"
            "    return pair_sum(1)\n"
            "}\n"
        ),
        hint_tokens=["pass 2 argument(s) to 'pair_sum'"],
        msg_tokens=["pair_sum", "expected 2, got 1"],
        repair=lambda src, _hint: src.replace("pair_sum(1)", "pair_sum(1, 2)"),
    ),
    RepairCase(
        name="R501_missing_effect",
        code="R501",
        broken=(
            "module T\n"
            "fn now() -> Int {\n"
            "    return clock_now_ms()\n"
            "}\n"
        ),
        hint_tokens=["with Clock", "handle Clock"],
        msg_tokens=["Clock"],
        repair=lambda src, _hint: src.replace("fn now() -> Int {", "fn now() -> Int with Clock {"),
    ),
    RepairCase(
        name="R503_unproved_overflow",
        code="R503",
        broken=(
            "module T\n"
            "fn sum(a: Int, b: Int) -> Int {\n"
            "    return a + b\n"
            "}\n"
        ),
        hint_tokens=["bound operands", "+%", "*_checked", "with Panic"],
        msg_tokens=["overflow-free"],
        repair=lambda _src, _hint: (
            "module T\n"
            "fn sum(a: Int, b: Int) -> Int {\n"
            "    if a >= 0 and a <= 1000 and b >= 0 and b <= 1000 {\n"
            "        return a + b\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
    ),
    RepairCase(
        name="R503_struct_field_guard",
        code="R503",
        broken=(
            "module T\n"
            "value struct Stats {\n"
            "    ok_count: Int,\n"
            "    err_count: Int,\n"
            "}\n"
            "fn total(s: read Stats) -> Int {\n"
            "    if s.ok_count >= 0 and s.ok_count <= 10 and s.err_count >= 0 and s.err_count <= 10 {\n"
            "        return s.ok_count + s.err_count\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["bind struct field to a local 'let'"],
        msg_tokens=["overflow-free"],
        repair=lambda _src, _hint: (
            "module T\n"
            "value struct Stats {\n"
            "    ok_count: Int,\n"
            "    err_count: Int,\n"
            "}\n"
            "fn total(s: read Stats) -> Int {\n"
            "    let a = s.ok_count\n"
            "    let b = s.err_count\n"
            "    if a >= 0 and a <= 10 and b >= 0 and b <= 10 {\n"
            "        return a + b\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
    ),
    RepairCase(
        name="R504_index_list",
        code="R504",
        broken=(
            "module T\n"
            "fn at(xs: read List(Int), i: Int) -> Int {\n"
            "    return xs[i]\n"
            "}\n"
        ),
        hint_tokens=["if i >= 0 and i < list_len(read xs)", "xs[i]"],
        msg_tokens=["bounds"],
        repair=lambda _src, hint: (
            "module T\n"
            "fn at(xs: read List(Int), i: Int) -> Int {\n"
            f"    {extract_quoted_guard(hint)} {{\n"
            "        return xs[i]\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
    ),
    RepairCase(
        name="R504_subslice_buf",
        code="R504",
        broken=(
            "module T\n"
            "fn span(buf: read ByteBuf, s: Int, e: Int) -> Int {\n"
            "    let sub = buf[s .. e]\n"
            "    return slice_len(sub)\n"
            "}\n"
        ),
        hint_tokens=["if s >= 0 and s <= e and e <= buf_len(read buf)", "buf[s .. e]"],
        msg_tokens=["subslice bounds"],
        repair=lambda _src, hint: (
            "module T\n"
            "fn span(buf: read ByteBuf, s: Int, e: Int) -> Int {\n"
            f"    {extract_quoted_guard(hint)} {{\n"
            "        let sub = buf[s .. e]\n"
            "        return slice_len(sub)\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
    ),
    RepairCase(
        name="R505_compact_width",
        code="R505",
        broken=(
            "module T\n"
            "value struct Packet {\n"
            "    tag: u8,\n"
            "}\n"
            "fn mk(v: Int) -> Packet {\n"
            "    return Packet { tag: v }\n"
            "}\n"
        ),
        hint_tokens=["if", "&"],
        msg_tokens=["tag", "[0, 255]"],
        repair=lambda src, _hint: src.replace("tag: v", "tag: v & 255"),
    ),
    RepairCase(
        name="R604_sibling_spawn_race",
        code="R604",
        broken=(
            "module T\n"
            "fn race() -> Int {\n"
            "    var total = 0\n"
            "    scope {\n"
            "        spawn [var total] {\n"
            "            total +%= 1\n"
            "        }\n"
            "        spawn [var total] {\n"
            "            total +%= 2\n"
            "        }\n"
            "    }\n"
            "    return total\n"
            "}\n"
        ),
        hint_tokens=["Cown"],
        msg_tokens=["spawn capture conflicts"],
        repair=lambda _src, _hint: (
            "module T\n"
            "value struct Counter {\n"
            "    n: Int,\n"
            "}\n"
            "fn race() -> Int {\n"
            "    with cown total = (Counter { n: 0 }) {\n"
            "        scope {\n"
            "            spawn [total] {\n"
            "                when (inout total) {\n"
            "                    total.n +%= 1\n"
            "                }\n"
            "            }\n"
            "            spawn [total] {\n"
            "                when (inout total) {\n"
            "                    total.n +%= 2\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "        let out = when (read total) {\n"
            "            yield total.n\n"
            "        }\n"
            "        return out\n"
            "    }\n"
            "}\n"
        ),
    ),
    RepairCase(
        name="R606_blocking_io_in_when",
        code="R606",
        broken=(
            "module T\n"
            "value struct Flag {\n"
            "    found: Bool,\n"
            "}\n"
            "fn probe(path: read Bytes) -> Bool with Files {\n"
            "    with cown c = (Flag { found: false }) {\n"
            "        when (inout c) {\n"
            "            c.found = file_exists(read path)\n"
            "        }\n"
            "        let out = when (read c) {\n"
            "            yield c.found\n"
            "        }\n"
            "        return out\n"
            "    }\n"
            "}\n"
        ),
        hint_tokens=["outside 'when'"],
        msg_tokens=["Files", "when"],
        repair=lambda _src, _hint: (
            "module T\n"
            "value struct Flag {\n"
            "    found: Bool,\n"
            "}\n"
            "fn probe(path: read Bytes) -> Bool with Files {\n"
            "    let exists = file_exists(read path)\n"
            "    with cown c = (Flag { found: false }) {\n"
            "        when (inout c) {\n"
            "            c.found = exists\n"
            "        }\n"
            "        let out = when (read c) {\n"
            "            yield c.found\n"
            "        }\n"
            "        return out\n"
            "    }\n"
            "}\n"
        ),
    ),
    RepairCase(
        name="R606_cown_read_in_when",
        code="R606",
        broken=(
            "module T\n"
            "value struct Box {\n"
            "    v: Int,\n"
            "}\n"
            "fn sum_boxes() -> Int {\n"
            "    with cown a = (Box { v: 10 }) {\n"
            "        with cown b = (Box { v: 32 }) {\n"
            "            let out = when (read a) {\n"
            "                let bv = cown_read(b)\n"
            "                yield a.v +% bv.v\n"
            "            }\n"
            "            return out\n"
            "        }\n"
            "    }\n"
            "}\n"
        ),
        hint_tokens=["enclosing when(...)"],
        msg_tokens=["cown_read", "when"],
        repair=lambda _src, _hint: (
            "module T\n"
            "value struct Box {\n"
            "    v: Int,\n"
            "}\n"
            "fn sum_boxes() -> Int {\n"
            "    with cown a = (Box { v: 10 }) {\n"
            "        with cown b = (Box { v: 32 }) {\n"
            "            let out = when (read a, read b) {\n"
            "                yield a.v +% b.v\n"
            "            }\n"
            "            return out\n"
            "        }\n"
            "    }\n"
            "}\n"
        ),
    ),
]


def check_json(src_path: pathlib.Path, env: dict[str, str]) -> dict:
    res = subprocess.run(
        [sys.executable, "-B", str(RAIN), "check", "--json", "--forbid-comments", str(src_path)],
        cwd=REPO,
        env=env,
        text=True,
        capture_output=True,
    )
    assert res.stdout.strip(), f"empty rain check --json output for {src_path}: {res.stderr}"
    payload = json.loads(res.stdout)
    assert (res.returncode == 0) == payload["ok"], f"rc/ok mismatch: {res.returncode} {payload}"
    return payload


def main() -> int:
    env = os.environ.copy()
    with tempfile.TemporaryDirectory(prefix="rain-repair-safety-") as td:
        tmp = pathlib.Path(td)
        if "RAIN_CACHE_DIR" not in env:
            env["RAIN_CACHE_DIR"] = str(tmp / "cache")
        for case in CASES:
            broken_path = tmp / f"{case.name}_broken.rain"
            broken_path.write_text(case.broken, encoding="utf-8")
            bad = check_json(broken_path, env)
            assert bad["ok"] is False, f"{case.name}: expected broken snippet to fail"
            matches = [d for d in bad["diagnostics"] if d["code"] == case.code]
            assert matches, (
                f"{case.name}: expected code {case.code}, got "
                f"{[d['code'] for d in bad['diagnostics']]} ({bad['diagnostics']})"
            )
            diag = matches[0]
            hint = diag["fix_hint"]
            msg = diag["message"]
            assert hint.strip(), f"{case.name}: empty fix_hint on {diag}"
            for tok in case.hint_tokens:
                assert tok in hint, f"{case.name}: expected {tok!r} in fix_hint {hint!r}"
            for tok in case.msg_tokens:
                assert tok in msg, f"{case.name}: expected {tok!r} in message {msg!r}"

            fixed_src = case.repair(case.broken, hint)
            fixed_path = tmp / f"{case.name}_fixed.rain"
            fixed_path.write_text(fixed_src, encoding="utf-8")
            good = check_json(fixed_path, env)
            assert good["ok"] is True and not good["diagnostics"], (
                f"{case.name}: repaired snippet failed: {good['diagnostics']}\n"
                f"repaired:\n{fixed_src}"
            )

    codes = sorted({c.code for c in CASES})
    print(
        f"PASS [v0.8c RepairSafety] {len(CASES)}/{len(CASES)} diagnostic fix_hints verified "
        f"across {len(codes)} codes ({', '.join(codes)})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
