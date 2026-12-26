from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
from typing import Callable, List

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "bin" / "rain"


@dataclass
class RepairCase:
    name: str
    code: str
    kind: str
    broken: str
    hint_tokens: List[str]
    msg_tokens: List[str]
    repair: Callable[[str, str], str]
    expected_stdout: str


def extract_regex(pattern: str, hint: str, label: str) -> str:
    m = re.search(pattern, hint)
    assert m is not None, f"expected {label} in fix_hint: {hint!r}"
    return m.group(1)


def apply_let_discard_hint(src: str, hint: str) -> str:
    tok = extract_regex(r"(_\s*=\s*)expr", hint, "'_ = expr'")
    return src.replace("let _ = ", tok)


def apply_field_hint(src: str, hint: str) -> str:
    fields_str = extract_regex(r"available fields on 'HttpReqView':\s*([^\n]+)", hint, "field list")
    fields = [f.strip().strip("'`,") for f in fields_str.split(",")]
    assert "target" in fields, f"expected 'target' in suggested fields {fields}"
    return src.replace("req.path", "req.target")


def apply_map_err_hint(src: str, hint: str) -> str:
    helper = extract_regex(r"\b(map_err)\b", hint, "map_err helper")
    err_ty = extract_regex(r"\b(UrlError)\b", hint, "target error type")
    return src.replace(
        "try buf_new(16)",
        f"try {helper}(buf_new(16), |e| {{ return {err_ty}.Oom }})",
    )


def apply_const_hint(src: str, hint: str) -> str:
    sym = extract_regex(r"write '([A-Za-z0-9_]+)'", hint, "unqualified const")
    return src.replace("Math.E", sym)


def apply_arg_count_hint(src: str, hint: str) -> str:
    n = int(extract_regex(r"pass (\d+) argument\(s\) to 'pair_sum'", hint, "arg count"))
    args = ", ".join(str(i + 1) for i in range(n))
    return src.replace("pair_sum(1)", f"pair_sum({args})")


def apply_effect_hint(src: str, hint: str) -> str:
    clause = extract_regex(r"(with [A-Z][A-Za-z0-9_]*)", hint, "with <Effect> clause")
    return src.replace("fn now() -> Int {", f"fn now() -> Int {clause} {{")


def apply_wrap_op_hint(src: str, hint: str) -> str:
    op = extract_regex(r"(\+%)", hint, "wrapping +% operator")
    return src.replace("return a + b", f"return a {op} b")


def apply_index_guard_hint(src: str, hint: str) -> str:
    guard = extract_regex(r"'(if [^']+)'", hint, "quoted if-guard")
    return src.replace(
        "    return xs[i]\n",
        f"    {guard} {{\n        return xs[i]\n    }}\n    return 0\n",
    )


def apply_subslice_guard_hint(src: str, hint: str) -> str:
    guard = extract_regex(r"'(if [^']+)'", hint, "quoted if-guard")
    return src.replace(
        "    let sub = buf[s .. e]\n    return slice_len(sub)\n",
        f"    {guard} {{\n        let sub = buf[s .. e]\n"
        f"        return slice_len(sub)\n    }}\n    return 0\n",
    )


def apply_mask_hint(src: str, hint: str) -> str:
    mask = extract_regex(r"'((?:truncate|u8)\([^']+\))'", hint, "quoted truncation cast")
    return src.replace("u8(v)", mask)


AUTO_APPLY_CASES: List[RepairCase] = [
    RepairCase(
        name="R002_let_discard",
        code="R002",
        kind="auto",
        broken=(
            "module T\n"
            "fn work() -> Int {\n"
            "    return 7\n"
            "}\n"
            "fn main() -> Int {\n"
            "    let _ = work()\n"
            "    print_int(7)\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["_ = expr", "let _ = expr"],
        msg_tokens=["_"],
        repair=apply_let_discard_hint,
        expected_stdout="7",
    ),
    RepairCase(
        name="R305_unknown_struct_field",
        code="R305",
        kind="auto",
        broken=(
            "module T\n"
            "import std.Http\n"
            "fn target_len[r](req: read HttpReqView(r)) -> Int {\n"
            "    return slice_len(req.path)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    let raw = str_slice(\"GET /ok HTTP/1.1\\r\\nHost: h\\r\\n\\r\\n\")\n"
            "    match Http.parse_request_head(raw) {\n"
            "        ok(r) => { print_int(target_len(read r)) }\n"
            "        err(_) => { print_int(-1) }\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["available fields on 'HttpReqView'", "target", "headers_block"],
        msg_tokens=["HttpReqView", "path"],
        repair=apply_field_hint,
        expected_stdout="3",
    ),
    RepairCase(
        name="R306_try_err_mismatch",
        code="R306",
        kind="auto",
        broken=(
            "module T\n"
            "import std.Url\n"
            "fn alloc_url() -> Result(Int, UrlError) {\n"
            "    with var b = try buf_new(16) {\n"
            "        return ok(buf_cap(read b))\n"
            "    } close buf_free(take b)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    print_int(unwrap_or(alloc_url(), -1))\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["map_err", "Int", "UrlError"],
        msg_tokens=["Int", "UrlError"],
        repair=apply_map_err_hint,
        expected_stdout="16",
    ),
    RepairCase(
        name="R307_qualified_const",
        code="R307",
        kind="auto",
        broken=(
            "module T\n"
            "import std.Math\n"
            "fn euler_floor() -> Int {\n"
            "    return unwrap_or(float_to_int(float_floor(Math.E)), 0)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    print_int(euler_floor())\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["unqualified", "write 'E'"],
        msg_tokens=["Math.E"],
        repair=apply_const_hint,
        expected_stdout="2",
    ),
    RepairCase(
        name="R309_arg_count_mismatch",
        code="R309",
        kind="auto",
        broken=(
            "module T\n"
            "fn pair_sum(a: Int, b: Int) -> Int {\n"
            "    return a +% b\n"
            "}\n"
            "fn main() -> Int {\n"
            "    print_int(pair_sum(1))\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["pass 2 argument(s) to 'pair_sum'"],
        msg_tokens=["pair_sum", "expected 2, got 1"],
        repair=apply_arg_count_hint,
        expected_stdout="3",
    ),
    RepairCase(
        name="R501_missing_effect",
        code="R501",
        kind="auto",
        broken=(
            "module T\n"
            "fn now() -> Int {\n"
            "    return clock_now_ms()\n"
            "}\n"
            "fn main() -> Int {\n"
            "    handle Clock with MockClock {\n"
            "        print_int(now())\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["with Clock", "handle Clock"],
        msg_tokens=["Clock"],
        repair=apply_effect_hint,
        expected_stdout="1000",
    ),
    RepairCase(
        name="R503_unproved_overflow",
        code="R503",
        kind="auto",
        broken=(
            "module T\n"
            "fn sum(a: Int, b: Int) -> Int {\n"
            "    return a + b\n"
            "}\n"
            "fn main() -> Int {\n"
            "    print_int(sum(19, 23))\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["bound operands", "+%", "*_checked", "with Panic"],
        msg_tokens=["overflow-free"],
        repair=apply_wrap_op_hint,
        expected_stdout="42",
    ),
    RepairCase(
        name="R504_index_list",
        code="R504",
        kind="auto",
        broken=(
            "module T\n"
            "fn at(xs: read List(Int), i: Int) -> Int {\n"
            "    return xs[i]\n"
            "}\n"
            "fn main() -> Int {\n"
            "    match list_new(Int, 4) {\n"
            "        ok(l0) => {\n"
            "            with var xs = l0 {\n"
            "                _ = list_push(inout xs, 11)\n"
            "                _ = list_push(inout xs, 22)\n"
            "                print_int(at(read xs, 1) +% at(read xs, 9))\n"
            "            } close list_free(take xs)\n"
            "        }\n"
            "        err(_) => {}\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["if i >= 0 and i < list_len(read xs)", "xs[i]"],
        msg_tokens=["bounds"],
        repair=apply_index_guard_hint,
        expected_stdout="22",
    ),
    RepairCase(
        name="R504_subslice_buf",
        code="R504",
        kind="auto",
        broken=(
            "module T\n"
            "fn span(buf: read ByteBuf, s: Int, e: Int) -> Int {\n"
            "    let sub = buf[s .. e]\n"
            "    return slice_len(sub)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    match buf_new(16) {\n"
            "        ok(b0) => {\n"
            "            with var b = b0 {\n"
            "                _ = buf_append_bytes(inout b, \"abcdef\")\n"
            "                print_int(span(read b, 1, 5) +% span(read b, 5, 2))\n"
            "            } close buf_free(take b)\n"
            "        }\n"
            "        err(_) => {}\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["if s >= 0 and s <= e and e <= buf_len(read buf)", "buf[s .. e]"],
        msg_tokens=["subslice bounds"],
        repair=apply_subslice_guard_hint,
        expected_stdout="4",
    ),
    RepairCase(
        name="R505_compact_width",
        code="R505",
        kind="auto",
        broken=(
            "module T\n"
            "value struct Packet {\n"
            "    tag: u8,\n"
            "}\n"
            "fn mk(v: Int) -> Packet {\n"
            "    return Packet { tag: u8(v) }\n"
            "}\n"
            "fn main() -> Int {\n"
            "    let p = mk(260)\n"
            "    print_int(i64(p.tag))\n"
            "    return 0\n"
            "}\n"
        ),
        hint_tokens=["if v < 0 or v > 255", "truncate(u8, v)"],
        msg_tokens=["u8(v)", "[0, 255]"],
        repair=apply_mask_hint,
        expected_stdout="4",
    ),
]

GUIDANCE_CASES: List[RepairCase] = [
    RepairCase(
        name="R002_match_expr",
        code="R002",
        kind="guidance",
        broken=(
            "module T\n"
            "fn pick(flag: Bool) -> Int {\n"
            "    return 10 +% match flag {\n"
            "        true => { yield 1 }\n"
            "        false => { yield 2 }\n"
            "    }\n"
            "}\n"
        ),
        hint_tokens=["let x =", "match"],
        msg_tokens=["'if'/'match' expressions"],
        repair=lambda _src, _hint: (
            "module T\n"
            "fn pick(flag: Bool) -> Int {\n"
            "    let x = match flag {\n"
            "        true => { yield 1 }\n"
            "        false => { yield 2 }\n"
            "    }\n"
            "    return 10 +% x\n"
            "}\n"
            "fn main() -> Int {\n"
            "    print_int(pick(true) +% pick(false))\n"
            "    return 0\n"
            "}\n"
        ),
        expected_stdout="23",
    ),
    RepairCase(
        name="R105_closure_escape",
        code="R105",
        kind="guidance",
        broken=(
            "module T\n"
            "fn make_inc() -> fn(Int) -> Int {\n"
            "    let k = 1\n"
            "    let f = |x: Int| -> Int { return x +% k }\n"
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
            "fn main() -> Int {\n"
            "    print_int(apply_inc(9, |x: Int| -> Int { return x +% 1 }))\n"
            "    return 0\n"
            "}\n"
        ),
        expected_stdout="10",
    ),
    RepairCase(
        name="R201_unmanaged_linear",
        code="R201",
        kind="guidance",
        broken=(
            "module T\n"
            "fn leak_buf() -> Result(Int, Int) {\n"
            "    let b = try pool_new(Int, 16)\n"
            "    return ok(pool_len(read b))\n"
            "}\n"
        ),
        hint_tokens=["'b'", "with var b", "close"],
        msg_tokens=["'b'", "not consumed"],
        repair=lambda _src, _hint: (
            "module T\n"
            "fn leak_buf() -> Result(Int, Int) {\n"
            "    with var b = try pool_new(Int, 16) {\n"
            "        _ = try pool_push(inout b, 42)\n"
            "        return ok(pool_len(read b))\n"
            "    } close pool_free(take b)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    print_int(unwrap_or(leak_buf(), -1))\n"
            "    return 0\n"
            "}\n"
        ),
        expected_stdout="1",
    ),
    RepairCase(
        name="R206_spawn_use_after_take",
        code="R206",
        kind="guidance",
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
            "fn main() -> Int {\n"
            "    print_int(send_msg())\n"
            "    return 0\n"
            "}\n"
        ),
        expected_stdout="5",
    ),
    RepairCase(
        name="R503_struct_field_guard",
        code="R503",
        kind="guidance",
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
            "fn main() -> Int {\n"
            "    let st = Stats { ok_count: 6, err_count: 3 }\n"
            "    print_int(total(read st))\n"
            "    return 0\n"
            "}\n"
        ),
        expected_stdout="9",
    ),
    RepairCase(
        name="R604_sibling_spawn_race",
        code="R604",
        kind="guidance",
        broken=(
            "module T\n"
            "fn race() -> Int {\n"
            "    var total = 0\n"
            "    scope {\n"
            "        spawn [var total] { total +%= 1 }\n"
            "        spawn [var total] { total +%= 2 }\n"
            "    }\n"
            "    return total\n"
            "}\n"
        ),
        hint_tokens=["Cown"],
        msg_tokens=["spawn capture conflicts"],
        repair=lambda _src, _hint: (
            "module T\n"
            "value struct Counter { n: Int }\n"
            "fn race() -> Int {\n"
            "    with cown total = (Counter { n: 0 }) {\n"
            "        scope {\n"
            "            spawn [total] {\n"
            "                when (inout total) { total.n +%= 1 }\n"
            "            }\n"
            "            spawn [total] {\n"
            "                when (inout total) { total.n +%= 2 }\n"
            "            }\n"
            "        }\n"
            "        let out = when (read total) { yield total.n }\n"
            "        return out\n"
            "    }\n"
            "}\n"
            "fn main() -> Int {\n"
            "    print_int(race())\n"
            "    return 0\n"
            "}\n"
        ),
        expected_stdout="3",
    ),
    RepairCase(
        name="R606_blocking_io_in_when",
        code="R606",
        kind="guidance",
        broken=(
            "module T\n"
            "value struct Flag { found: Bool }\n"
            "fn probe(path: read Bytes) -> Bool with Files {\n"
            "    with cown c = (Flag { found: false }) {\n"
            "        when (inout c) {\n"
            "            c.found = file_exists(read path)\n"
            "        }\n"
            "        let out = when (read c) { yield c.found }\n"
            "        return out\n"
            "    }\n"
            "}\n"
        ),
        hint_tokens=["outside 'when'"],
        msg_tokens=["Files", "when"],
        repair=lambda _src, _hint: (
            "module T\n"
            "value struct Flag { found: Bool }\n"
            "fn probe(path: read Bytes) -> Bool with Files {\n"
            "    let exists = file_exists(read path)\n"
            "    with cown c = (Flag { found: false }) {\n"
            "        when (inout c) { c.found = exists }\n"
            "        let out = when (read c) { yield c.found }\n"
            "        return out\n"
            "    }\n"
            "}\n"
            "fn main() -> Int {\n"
            "    handle Files with MockFiles {\n"
            "        if probe(\"missing\") { print_int(1) } else { print_int(0) }\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
        expected_stdout="0",
    ),
    RepairCase(
        name="R606_cown_read_in_when",
        code="R606",
        kind="guidance",
        broken=(
            "module T\n"
            "value struct Box { v: Int }\n"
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
            "value struct Box { v: Int }\n"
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
            "fn main() -> Int {\n"
            "    print_int(sum_boxes())\n"
            "    return 0\n"
            "}\n"
        ),
        expected_stdout="42",
    ),
]


def check_json(src_path: pathlib.Path, env: dict[str, str]) -> dict:
    res = subprocess.run(
        [str(RAIN), "check", "--json", "--forbid-comments", str(src_path)],
        cwd=REPO,
        env=env,
        text=True,
        capture_output=True,
    )
    assert res.stdout.strip(), f"empty rain check --json output for {src_path}: {res.stderr}"
    payload = json.loads(res.stdout)
    assert (res.returncode == 0) == payload["ok"], f"rc/ok mismatch: {res.returncode} {payload}"
    return payload


def run_case(case: RepairCase, tmp: pathlib.Path, env: dict[str, str]) -> None:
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
        f"{case.name}: repaired snippet failed: {good['diagnostics']}\nrepaired:\n{fixed_src}"
    )
    run_res = subprocess.run(
        [str(RAIN), "run", "--sanitize", str(fixed_path)],
        cwd=REPO,
        env={**env, "RAIN_CHECK_LEAKS": "1"},
        text=True,
        capture_output=True,
    )
    assert run_res.returncode == 0, (
        f"{case.name}: sanitized execution failed rc={run_res.returncode}\n"
        f"stdout={run_res.stdout!r}\nstderr={run_res.stderr!r}"
    )
    assert run_res.stdout.strip() == case.expected_stdout, (
        f"{case.name}: expected stdout {case.expected_stdout!r}, got {run_res.stdout.strip()!r}"
    )


def check_negative_hint_dependence(tmp: pathlib.Path, env: dict[str, str]) -> None:
    idx_case = next(c for c in AUTO_APPLY_CASES if c.name == "R504_index_list")
    weak_idx = idx_case.repair(idx_case.broken, "guard with 'if i >= 0'")
    p1 = tmp / "neg_weak_idx.rain"
    p1.write_text(weak_idx, encoding="utf-8")
    r1 = check_json(p1, env)
    assert r1["ok"] is False and any(d["code"] == "R504" for d in r1["diagnostics"]), r1

    mask_case = next(c for c in AUTO_APPLY_CASES if c.name == "R505_compact_width")
    weak_mask = mask_case.repair(mask_case.broken, "use 'u8(v & 511)'")
    p2 = tmp / "neg_weak_mask.rain"
    p2.write_text(weak_mask, encoding="utf-8")
    r2 = check_json(p2, env)
    assert r2["ok"] is False and any(d["code"] == "R505" for d in r2["diagnostics"]), r2


def main() -> int:
    env = os.environ.copy()
    all_cases = AUTO_APPLY_CASES + GUIDANCE_CASES
    with tempfile.TemporaryDirectory(prefix="rain-fix-hint-") as td:
        tmp = pathlib.Path(td)
        if "RAIN_CACHE_DIR" not in env:
            env["RAIN_CACHE_DIR"] = str(tmp / "cache")
            sys.path.insert(0, str(REPO / "tests"))
            import _rain_test_util as rain

            rain.ensure_rainc(pathlib.Path(env["RAIN_CACHE_DIR"]), sanitize=False)
            rain.ensure_rainc(pathlib.Path(env["RAIN_CACHE_DIR"]), sanitize=True)
        workers = int(os.getenv("RAIN_TEST_INNER_JOBS", "4"))
        with ThreadPoolExecutor(max_workers=workers) as pool:
            futs = [pool.submit(run_case, c, tmp, env) for c in all_cases]
            for fut in futs:
                fut.result()
        check_negative_hint_dependence(tmp, env)

    codes = sorted({c.code for c in all_cases})
    print(
        f"PASS [DiagnosticFixHint] {len(AUTO_APPLY_CASES)} auto-applied hint repairs + "
        f"{len(GUIDANCE_CASES)} guidance refactors ({len(all_cases)}/{len(all_cases)} checked "
        f"+ executed under ASan/UBSan across {len(codes)} codes, 2 negative hint checks)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
