import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import tokenize
from typing import List, Set, Tuple


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
RAIN_CLI = REPO_ROOT / "tools" / "rain.py"


def run_cmd(cmd: List[str], env: dict | None = None) -> subprocess.CompletedProcess[str]:
    merged = os.environ.copy()
    if env:
        merged.update(env)
    return subprocess.run(cmd, cwd=REPO_ROOT, text=True, capture_output=True, env=merged)


def snapshot_repo_files() -> Set[str]:
    found: Set[str] = set()
    for root, dirs, files in os.walk(REPO_ROOT):
        dirs[:] = [d for d in dirs if d != ".git"]
        for fn in files:
            rel = pathlib.Path(root, fn).relative_to(REPO_ROOT).as_posix()
            found.add(rel)
    return found


def strip_c_strings_and_check_comments(text: str) -> List[int]:
    bad_lines: List[int] = []
    i = 0
    n = len(text)
    line = 1
    in_str = False
    in_chr = False
    while i < n:
        c = text[i]
        if c == "\n":
            line += 1
            i += 1
            continue
        if in_str:
            if c == "\\" and i + 1 < n:
                i += 2
                continue
            if c == '"':
                in_str = False
            i += 1
            continue
        if in_chr:
            if c == "\\" and i + 1 < n:
                i += 2
                continue
            if c == "'":
                in_chr = False
            i += 1
            continue
        if c == '"':
            in_str = True
            i += 1
            continue
        if c == "'":
            in_chr = True
            i += 1
            continue
        if c == "/" and i + 1 < n and text[i + 1] in ("/", "*"):
            bad_lines.append(line)
            i += 2
            continue
        i += 1
    return bad_lines


def check_lean_comments(text: str) -> List[int]:
    bad_lines: List[int] = []
    i = 0
    n = len(text)
    line = 1
    in_str = False
    while i < n:
        c = text[i]
        if c == "\n":
            line += 1
            i += 1
            continue
        if in_str:
            if c == "\\" and i + 1 < n:
                i += 2
                continue
            if c == '"':
                in_str = False
            i += 1
            continue
        if c == '"':
            in_str = True
            i += 1
            continue
        if (c == "-" and i + 1 < n and text[i + 1] == "-") or (c == "/" and i + 1 < n and text[i + 1] == "-"):
            bad_lines.append(line)
            i += 2
            continue
        i += 1
    return bad_lines


def check_py_comments(path: pathlib.Path) -> List[int]:
    bad: List[int] = []
    with path.open("rb") as fp:
        for tok in tokenize.tokenize(fp.readline):
            if tok.type == tokenize.COMMENT:
                bad.append(tok.start[0])
    return bad


def audit_zero_comments() -> None:
    roots = [
        REPO_ROOT / "src",
        REPO_ROOT / "tools",
        REPO_ROOT / "grammar",
        REPO_ROOT / "formal",
        REPO_ROOT / "examples",
        REPO_ROOT / "tests",
    ]
    violations: List[str] = []
    for base in roots:
        for p in sorted(base.rglob("*")):
            if not p.is_file():
                continue
            rel = p.relative_to(REPO_ROOT).as_posix()
            if rel.startswith("grammar/fixtures/reject/"):
                continue
            if p.suffix == ".py":
                lines = check_py_comments(p)
            elif p.suffix in (".c", ".h", ".y"):
                lines = strip_c_strings_and_check_comments(p.read_text())
            elif p.suffix == ".lean":
                lines = check_lean_comments(p.read_text())
            elif p.suffix == ".rain":
                text = p.read_text()
                lines = strip_c_strings_and_check_comments(text) + check_lean_comments(text)
                for idx, ln in enumerate(text.splitlines(), 1):
                    if "#" in ln:
                        lines.append(idx)
            else:
                continue
            if lines:
                violations.append(f"{rel}: comment token at line(s) {sorted(set(lines))}")
    if violations:
        raise AssertionError("Zero-comment audit failed:\n" + "\n".join(violations))
    print("PASS [zero-comment audit] 0 comments across src/ tools/ grammar/ formal/ examples/ tests/")


def check_examples(cache_dir: pathlib.Path) -> None:
    expected = [
        ("examples/fibonacci.rain", ["55", "55", "832040"]),
        ("examples/linear_ledger.rain", ["300", "3", "700", "800", "1", "700", "101", "70", "202", "1"]),
        ("examples/panic_free_math.rain", ["47", "1", "2", "-4", "4", "4", "3"]),
        ("examples/http_slice.rain", ["GET", "/health", "200", "71", "1", "200", "22"]),
        ("examples/arena_graph.rain", ["10", "1", "3", "2", "1", "1", "99", "3"]),
    ]
    env = {"RAIN_CACHE_DIR": str(cache_dir)}
    for rel, want in expected:
        for mode_name, extra in [("dev+sanitize", ["--sanitize"]), ("release", ["--release"])]:
            res = run_cmd([sys.executable, str(RAIN_CLI), "run"] + extra + [rel], env=env)
            if res.returncode != 0:
                raise AssertionError(f"{rel} ({mode_name}) failed rc={res.returncode}\nstdout={res.stdout}\nstderr={res.stderr}")
            got = [ln.strip() for ln in res.stdout.strip().splitlines() if ln.strip()]
            if got != want:
                raise AssertionError(f"{rel} ({mode_name}) stdout mismatch: got {got}, want {want}")
        print(f"PASS [native run dev+san & release] {rel} -> {want}")


def check_negative_and_positive_cases(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir)}
    cases: List[Tuple[str, str, str | None]] = [
        (
            "reject_comment_slash",
            "module T\n// nope\nfn main() -> Int { return 0 }\n",
            "R001",
        ),
        (
            "reject_comment_hash",
            "module T\n# nope\nfn main() -> Int { return 0 }\n",
            "R001",
        ),
        (
            "reject_int_overflow",
            "module T\nfn main() -> Int { return 99999999999999999999999 }\n",
            "R001",
        ),
        (
            "reject_ast_depth_overflow",
            "module T\nfn main() -> Int { return " + ("(" * 140) + "1" + (")" * 140) + " }\n",
            "R003",
        ),
        (
            "reject_move_borrowed_param",
            "module T\nstruct Box { v: Int }\nfn consume(b: take Box) -> Int { return b.v }\nfn bad(b: read Box) -> Int { return consume(take b) }\n",
            "R106",
        ),
        (
            "reject_inout_inout_alias",
            "module T\nstruct Acc { bal: Int }\nfn swap(a: inout Acc, b: inout Acc) -> Unit { _ = a.bal }\nfn bad() -> Unit { var x = Acc { bal: 1 }\n swap(inout x, inout x) }\n",
            "R107",
        ),
        (
            "reject_inout_read_alias",
            "module T\nstruct Acc { bal: Int }\nfn add(dst: inout Acc, src: read Acc) -> Unit { dst = Acc { bal: dst.bal + src.bal } }\nfn bad() -> Unit { var x = Acc { bal: 1 }\n add(inout x, read x) }\n",
            "R107",
        ),
        (
            "reject_linear_leak_exit",
            "module T\nlinear struct Tx { amt: Int }\nfn bad() -> Int { let t = Tx { amt: 1 }\n return 0 }\n",
            "R201",
        ),
        (
            "reject_linear_leak_try",
            "module T\nlinear struct Tx { amt: Int }\nfn close_tx(t: take Tx) -> Unit { let Tx { amt: _ } = t }\nfn bad(d: Int) -> Result(Int, Int) { let t = Tx { amt: 5 }\n let q = try div_checked(10, d)\n close_tx(take t)\n return ok(q) }\n",
            "R201",
        ),
        (
            "reject_linear_leak_if_local",
            "module T\nlinear struct Tx { amt: Int }\nfn bad(flag: Bool) -> Int { if flag { let t = Tx { amt: 1 } }\n return 0 }\n",
            "R201",
        ),
        (
            "reject_linear_discard",
            "module T\nlinear struct Tx { amt: Int }\nfn bad() -> Int { _ = Tx { amt: 1 }\n return 0 }\n",
            "R201",
        ),
        (
            "reject_linear_unpack_discard_linear_field",
            "module T\nlinear struct Inner { v: Int }\nlinear struct Outer { inn: Inner }\nfn bad(o: take Outer) -> Unit { let Outer { inn: _ } = o }\n",
            "R201",
        ),
        (
            "reject_linear_branch_mismatch",
            "module T\nlinear struct Tx { amt: Int }\nfn close_tx(t: take Tx) -> Unit { let Tx { amt: _ } = t }\nfn bad(flag: Bool) -> Int { let t = Tx { amt: 1 }\n if flag { close_tx(take t) }\n return 0 }\n",
            "R203",
        ),
        (
            "reject_with_invalid_close",
            "module T\nlinear struct Tx { amt: Int }\nfn mk() -> Tx { return Tx { amt: 1 } }\nfn wrong(t: read Tx) -> Unit { _ = t.amt }\nfn bad() -> Int { with t = mk() { _ = t.amt } close wrong(take t)\n return 0 }\n",
            "R204",
        ),
        (
            "reject_with_double_consume",
            "module T\nlinear struct Tx { amt: Int }\nfn mk() -> Tx { return Tx { amt: 1 } }\nfn close_tx(t: take Tx) -> Unit { let Tx { amt: _ } = t }\nfn bad() -> Int { with t = mk() { close_tx(take t) } close close_tx(take t)\n return 0 }\n",
            "R205",
        ),
        (
            "reject_use_after_move",
            "module T\nstruct Acc { bal: Int }\nfn eat(a: take Acc) -> Int { return a.bal }\nfn bad() -> Int { let a = Acc { bal: 9 }\n let x = eat(take a)\n return x + a.bal }\n",
            "R206",
        ),
        (
            "reject_unused_result",
            "module T\nfn bad() -> Int { div_checked(10, 2)\n return 0 }\n",
            "R207",
        ),
        (
            "reject_move_in_while",
            "module T\nstruct Acc { bal: Int }\nfn eat(a: take Acc) -> Int { return a.bal }\nfn bad(flag: Bool) -> Int { let a = Acc { bal: 1 }\n while flag { _ = eat(take a) }\n return 0 }\n",
            "R208",
        ),
        (
            "reject_immutable_inout",
            "module T\nstruct Acc { bal: Int }\nfn bump(a: inout Acc) -> Unit { a = Acc { bal: a.bal + 1 } }\nfn bad() -> Int { let a = Acc { bal: 1 }\n bump(inout a)\n return a.bal }\n",
            "R302",
        ),
        (
            "reject_raw_div_without_panic",
            "module T\nfn bad(a: Int, b: Int) -> Int { return a / b }\n",
            "R501",
        ),
        (
            "reject_div_unchecked_without_panic",
            "module T\nfn bad(a: Int, b: Int) -> Int { return div_unchecked(a, b) }\n",
            "R501",
        ),
        (
            "reject_net_effect_unhandled",
            "module T\nextern fn ping(x: Int) -> Int with Net\nfn bad() -> Int { return ping(1) }\n",
            "R501",
        ),
        (
            "accept_raw_div_with_panic",
            "module T\nfn ok_div(a: Int, b: Int) -> Int with Panic { return a / b }\n",
            None,
        ),
        (
            "accept_explicit_result_discard",
            "module T\nfn ok_disc() -> Int { _ = div_checked(10, 2)\n return 0 }\n",
            None,
        ),
        (
            "accept_handled_net_effect",
            "module T\nextern fn ping(x: Int) -> Int with Net\nfn ok_net() -> Int { handle Net with MockNet { _ = ping(1) }\n return 0 }\n",
            None,
        ),
        (
            "reject_region_escape_local_slice",
            "module T\nfn bad[r]() -> Result(Slice(r), Int) { let b = \"hello\"\n let s = try bytes_slice(read b, 0, 2)\n return ok(s) }\n",
            "R101",
        ),
        (
            "reject_region_escape_view_from_local",
            "module T\nstruct View[r] { a: Slice(r) }\nfn bad[r](buf: read[r] Bytes) -> Result(View(r), Int) { let tmp = \"abc\"\n let s = try bytes_slice(read tmp, 0, 2)\n return ok(View { a: s }) }\n",
            "R101",
        ),
        (
            "reject_region_escape_arena_handle",
            "module T\narena struct N { v: Int }\nfn bad[r]() -> Result(Handle(N, r), Int) { with var g = try arena_new(N, 4) { let h = try arena_push(inout g, N { v: 1 })\n return ok(h) } close arena_free(take g)\n return err(1) }\n",
            "R101",
        ),
        (
            "reject_region_escape_inner_assign",
            "module T\nfn bad(flag: Bool) -> Result(Int, Int) { let outer = \"abcd\"\n var s = try bytes_slice(read outer, 0, 2)\n if flag { let inner = \"wxyz\"\n s = try bytes_slice(read inner, 0, 2) }\n return ok(slice_len(s)) }\n",
            "R101",
        ),
        (
            "reject_slice_temporary_bytes",
            "module T\nfn bad() -> Result(Int, Int) { let s = try bytes_slice(\"abc\", 0, 1)\n return ok(slice_len(s)) }\n",
            "R101",
        ),
        (
            "reject_mutate_bytes_while_sliced",
            "module T\nfn bad() -> Result(Int, Int) { var raw = \"abc\"\n let s = try bytes_slice(read raw, 0, 2)\n _ = try bytes_push_byte(inout raw, 65)\n return ok(slice_len(s)) }\n",
            "R104",
        ),
        (
            "reject_mutate_bytes_while_view_live",
            "module T\nstruct View[r] { m: Slice(r) }\nfn bad() -> Result(Int, Int) { var raw = \"abc\"\n let s = try bytes_slice(read raw, 0, 2)\n let v = View { m: s }\n _ = try bytes_push_byte(inout raw, 65)\n return ok(slice_len(v.m)) }\n",
            "R104",
        ),
        (
            "reject_reassign_bytes_while_sliced",
            "module T\nfn bad() -> Result(Int, Int) { var raw = \"abc\"\n let s = try bytes_slice(read raw, 0, 2)\n raw = \"xyz\"\n return ok(slice_len(s)) }\n",
            "R104",
        ),
        (
            "reject_move_bytes_while_sliced",
            "module T\nfn eat(b: take Bytes) -> Int { return bytes_len(read b) }\nfn bad() -> Result(Int, Int) { let raw = \"abc\"\n let s = try bytes_slice(read raw, 0, 2)\n let n = eat(take raw)\n return ok(n + slice_len(s)) }\n",
            "R105",
        ),
        (
            "reject_free_arena_while_handle_live",
            "module T\narena struct N { v: Int }\nfn bad() -> Result(Int, Int) { var g = try arena_new(N, 4)\n let h = try arena_push(inout g, N { v: 1 })\n arena_free(take g)\n return ok(handle_id(h)) }\n",
            "R105",
        ),
        (
            "reject_mixed_region_view_struct",
            "module T\nstruct Pair[r] { a: Slice(r), b: Slice(r) }\nfn bad() -> Result(Int, Int) { let b1 = \"aaa\"\n let b2 = \"bbb\"\n let s1 = try bytes_slice(read b1, 0, 2)\n let s2 = try bytes_slice(read b2, 0, 2)\n let p = Pair { a: s1, b: s2 }\n return ok(slice_len(p.a)) }\n",
            "R108",
        ),
        (
            "reject_cross_arena_handle_builtin",
            "module T\narena struct N { v: Int }\nfn bad() -> Result(Int, Int) { with var a1 = try arena_new(N, 4) { with var a2 = try arena_new(N, 4) { let h1 = try arena_push(inout a1, N { v: 1 })\n let n = try arena_get(read a2, h1)\n return ok(n.v) } close arena_free(take a2) } close arena_free(take a1)\n return err(1) }\n",
            "R109",
        ),
        (
            "reject_cross_arena_handle_user_fn",
            "module T\narena struct N { v: Int }\nfn read_node[r](g: read[r] Arena(N), h: Handle(N, r)) -> Result(Int, Int) { let n = try arena_get(read g, h)\n return ok(n.v) }\nfn bad() -> Result(Int, Int) { with var a1 = try arena_new(N, 4) { with var a2 = try arena_new(N, 4) { let h1 = try arena_push(inout a1, N { v: 1 })\n return read_node(read a2, h1) } close arena_free(take a2) } close arena_free(take a1)\n return err(1) }\n",
            "R109",
        ),
        (
            "reject_linear_arena_leak",
            "module T\narena struct N { v: Int }\nfn bad() -> Result(Int, Int) { var g = try arena_new(N, 4)\n _ = try arena_push(inout g, N { v: 1 })\n return ok(0) }\n",
            "R201",
        ),
        (
            "accept_arena_mutation_with_live_handle",
            "module T\narena struct N { v: Int }\nfn good() -> Result(Int, Int) { with var g = try arena_new(N, 4) { let h1 = try arena_push(inout g, N { v: 1 })\n let h2 = try arena_push(inout g, N { v: 2 })\n _ = try arena_set(inout g, h1, N { v: 9 })\n let n = try arena_get(read g, h1)\n return ok(n.v + handle_id(h2)) } close arena_free(take g)\n return err(1) }\n",
            None,
        ),
    ]

    with tempfile.TemporaryDirectory(prefix="rain-cases-") as tmpd:
        td = pathlib.Path(tmpd)
        for name, code, expect_code in cases:
            p = td / f"{name}.rain"
            p.write_text(code)
            res = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", "--sanitize", str(p)], env=env)
            try:
                payload = json.loads(res.stdout)
            except json.JSONDecodeError as exc:
                raise AssertionError(f"case {name}: invalid JSON stdout={res.stdout!r} stderr={res.stderr!r}") from exc
            if expect_code is None:
                if res.returncode != 0 or not payload.get("ok") or payload.get("diagnostics"):
                    raise AssertionError(f"case {name}: expected accept, got rc={res.returncode} payload={payload}")
            else:
                codes = [d["code"] for d in payload.get("diagnostics", [])]
                if res.returncode == 0 or payload.get("ok") or expect_code not in codes:
                    raise AssertionError(f"case {name}: expected {expect_code}, got rc={res.returncode} payload={payload}")
                for d in payload["diagnostics"]:
                    for field in ("code", "line", "col", "message", "fix_hint"):
                        if field not in d:
                            raise AssertionError(f"case {name}: missing JSON field {field} in {d}")
    print(f"PASS [checker + JSON diagnostics + ASan/UBSan] {len(cases)}/{len(cases)} safety cases")


def check_lru_cache_eviction() -> None:
    lru_dir = pathlib.Path(tempfile.mkdtemp(prefix="rain-lru-test-"))
    try:
        env = {"RAIN_CACHE_DIR": str(lru_dir), "RAIN_CACHE_MAX_BYTES": "65536"}
        for rel in ("examples/fibonacci.rain", "examples/linear_ledger.rain", "examples/panic_free_math.rain"):
            res = run_cmd([sys.executable, str(RAIN_CLI), "build", rel], env=env)
            if res.returncode != 0:
                raise AssertionError(f"LRU build {rel} failed: {res.stderr}")
        bins = list((lru_dir / "bins").glob("*"))
        if len(bins) != 1:
            raise AssertionError(f"Expected LRU eviction to keep only 1 pinned binary under 64KB cap, found {len(bins)}: {bins}")
        meta = json.loads((lru_dir / "lru.json").read_text())
        bin_entries = [k for k in meta if k.startswith("bins/")]
        if len(bin_entries) != 1:
            raise AssertionError(f"Expected 1 binary in lru.json, found {bin_entries}")
        print(f"PASS [LRU global cache eviction] evicted older binaries under 64KB cap ({len(bins)} active)")
    finally:
        shutil.rmtree(lru_dir, ignore_errors=True)


def audit_tiger_style() -> None:
    src_dir = REPO_ROOT / "src"
    col_violations: List[str] = []
    fn_violations: List[str] = []
    fn_count = 0
    assert_count = 0
    for p in sorted(src_dir.glob("*.[ch]")):
        rel = p.relative_to(REPO_ROOT).as_posix()
        lines = p.read_text().splitlines()
        for idx, line in enumerate(lines, 1):
            if len(line) > 100:
                col_violations.append(f"{rel}:{idx}: length {len(line)} > 100")
            if "assert(" in line or "_Static_assert(" in line:
                assert_count += 1
        if p.suffix != ".c":
            continue
        depth = 0
        fn_start = 0
        fn_header = ""
        in_fn = False
        for idx, line in enumerate(lines, 1):
            stripped = line.strip()
            if depth == 0 and "{" in line and ")" in line and not stripped.startswith(("typedef", "struct", "enum", "static const")):
                in_fn = True
                fn_start = idx
                fn_header = stripped
                fn_count += 1
            depth += line.count("{") - line.count("}")
            if in_fn and depth == 0:
                length = idx - fn_start + 1
                if length > 70:
                    fn_violations.append(f"{rel}:{fn_start}: {length} lines > 70 ({fn_header})")
                in_fn = False
    if col_violations or fn_violations:
        raise AssertionError("Rain TigerStyle lint failed:\n" + "\n".join(col_violations + fn_violations))
    if assert_count < 25:
        raise AssertionError(f"Expected >= 25 assertions in src/, found {assert_count}")
    print(f"PASS [Rain TigerStyle lint] {fn_count} C functions all <= 70 lines, all lines <= 100 cols, {assert_count} assertions")


def main() -> int:
    before = snapshot_repo_files()

    g = run_cmd([sys.executable, "grammar/check_grammar.py"])
    if g.returncode != 0:
        sys.stderr.write(g.stdout + g.stderr)
        return 1
    print("PASS [M1.1 grammar] Bison IELR(1) 0 conflicts + fixtures")

    f = run_cmd([sys.executable, "formal/kernel_check.py", "--test-tamper"])
    if f.returncode != 0:
        sys.stderr.write(f.stdout + f.stderr)
        return 1
    print("PASS [M1.2 formal] 7/7 locked Lean 4 theorems + tamper checks")

    cache_dir = pathlib.Path(tempfile.mkdtemp(prefix="rain-suite-cache-"))
    try:
        check_examples(cache_dir)
        check_negative_and_positive_cases(cache_dir)
    finally:
        shutil.rmtree(cache_dir, ignore_errors=True)

    check_lru_cache_eviction()
    audit_zero_comments()
    audit_tiger_style()

    after = snapshot_repo_files()
    diff = sorted(after - before)
    if diff:
        raise AssertionError(f"Zero-repo-bloat violated! New files left in repo: {diff}")
    print("PASS [zero-repo-bloat] 0 bytes of build artifacts created in repo")
    print("\nALL PHASE 1 & M2.0-M2.1 CHECKS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
