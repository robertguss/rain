import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
import os
import pathlib
import random
import re
import shutil
import subprocess
import sys
import tempfile
import time
import tokenize
from typing import Callable, List, Set, Tuple

sys.dont_write_bytecode = True


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
RAIN_CLI = REPO_ROOT / "tools" / "rain.py"


def run_cmd(cmd: List[str], env: dict | None = None) -> subprocess.CompletedProcess[str]:
    merged = os.environ.copy()
    merged["PYTHONDONTWRITEBYTECODE"] = "1"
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


def strip_c_strings_and_check_comments(text: str, check_rain: bool = False) -> List[int]:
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
        if check_rain and ((c == "#") or (c == "-" and i + 1 < n and text[i + 1] == "-")):
            bad_lines.append(line)
            i += 2 if c == "-" else 1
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
        REPO_ROOT / "runtime",
        REPO_ROOT / "tools",
        REPO_ROOT / "grammar",
        REPO_ROOT / "formal",
        REPO_ROOT / "examples",
        REPO_ROOT / "std",
        REPO_ROOT / "benchmarks",
        REPO_ROOT / "site",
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
            elif p.suffix in (".tla", ".cfg"):
                text = p.read_text()
                lines = []
                for idx, ln in enumerate(text.splitlines(), 1):
                    if "\\*" in ln or "(*" in ln:
                        lines.append(idx)
            elif p.suffix == ".rain":
                lines = strip_c_strings_and_check_comments(p.read_text(), check_rain=True)
            else:
                continue
            if lines:
                violations.append(f"{rel}: comment token at line(s) {sorted(set(lines))}")
    if violations:
        raise AssertionError("Zero-comment audit failed:\n" + "\n".join(violations))
    print("PASS [zero-comment audit] 0 comments across src/ runtime/ tools/ grammar/ formal/ examples/ std/ benchmarks/ site/ tests/")


WAL_EXAMPLES = {
    "examples/os_capabilities.rain",
    "examples/v04c_io_std.rain",
    "examples/v03b_vopr_sim.rain",
    "examples/workloads/raft_lite.rain",
    "examples/workloads/kv_store.rain",
    "examples/workloads/event_broker.rain",
    "examples/workloads/resp_db.rain",
    "examples/workloads/telemetry_node.rain",
}


def check_examples(cache_dir: pathlib.Path, only: Set[str] | None = None) -> None:
    expected = [
        ("examples/fibonacci.rain", ["55", "55", "832040"]),
        ("examples/linear_ledger.rain", ["300", "3", "700", "800", "1", "700", "101", "70", "202", "1"]),
        ("examples/panic_free_math.rain", ["47", "1", "2", "-4", "4", "4", "3"]),
        ("examples/http_slice.rain", ["GET", "/health", "200", "71", "1", "200", "22"]),
        ("examples/arena_graph.rain", ["10", "1", "3", "2", "1", "1", "99", "3"]),
        ("examples/multi_module/app.rain", ["225"]),
        ("examples/boc_bank.rain", ["1000", "1000", "1000", "3000"]),
        ("examples/boc_parallel.rain", ["6000", "3000"]),
        ("examples/net_effects.rain", ["109", "209", "309", "418"]),
        ("examples/os_capabilities.rain", ["1000", "1250", "34", "8", "audit-ok", "34"]),
        ("examples/ffi_demo/app.rain", ["3421780262", "2309207507", "10"]),
        ("examples/workloads/kv_store.rain", ["4000", "4000", "4"]),
        ("examples/workloads/http_server.rain", ["4", "200", "200", "200", "404", "4", "3", "1", "350"]),
        ("examples/wuffs_bounds.rain", ["60", "30", "264", "198", "160", "65", "67", "1"]),
        ("examples/ergonomics_v02.rain", ["74", "72", "2", "42", "42", "9", "255", "6", "147", "25"]),
        ("examples/region_memory_v02.rain", ["155", "648", "48"]),
        ("examples/boc_retry_or.rain", ["2422"]),
        ("examples/sim_kv_cluster.rain", ["1020"]),
        ("examples/workloads/event_broker.rain", ["6607"]),
        ("examples/v03a_generics_wire.rain", ["999999901525"]),
        ("examples/v03b_vopr_sim.rain", ["611"]),
        ("examples/v03c_isolate.rain", ["505"]),
        ("examples/workloads/raft_lite.rain", ["1616"]),
        ("examples/v04a_traits_luf.rain", ["522"]),
        ("examples/v04b_map_set.rain", ["57184", "210", "300"]),
        ("examples/v04c_io_std.rain", ["8192", "19", "1", "0"]),
        ("examples/workloads/resp_db.rain", ["1111"]),
        ("examples/v05a_sso_for.rain", ["9693", "99", "879"]),
        ("examples/v05b_float_derive.rain", ["3.1415926535897931"]),
        ("examples/v05c_io_std.rain", ["29", "13", "47"]),
        ("examples/v06a_closures.rain", ["319"]),
        ("examples/v06b_os_caps.rain", ["183"]),
        ("examples/v06c_std_http_math.rain", ["220"]),
        ("examples/workloads/telemetry_node.rain", ["2225"]),
        ("examples/workloads/http_gateway.rain", ["1300"]),
    ]
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    for rel, want in expected:
        if only is not None and rel not in only:
            continue
        for mode_name, extra in [("dev+sanitize", ["--sanitize"]), ("release", ["--release"])]:
            res = run_cmd([sys.executable, str(RAIN_CLI), "run"] + extra + [rel], env=env)
            if res.returncode != 0:
                raise AssertionError(f"{rel} ({mode_name}) failed rc={res.returncode}\nstdout={res.stdout}\nstderr={res.stderr}")
            got = [ln.strip() for ln in res.stdout.strip().splitlines() if ln.strip()]
            if got != want:
                raise AssertionError(f"{rel} ({mode_name}) stdout mismatch: got {got}, want {want}")
        if rel in WAL_EXAMPLES:
            pathlib.Path("/tmp/rain_m41_probe.txt").unlink(missing_ok=True)
            pathlib.Path("/tmp/rain_m51_kv.wal").unlink(missing_ok=True)
            pathlib.Path("/tmp/rain_v02_broker.wal").unlink(missing_ok=True)
            pathlib.Path("/tmp/rain_v03b_vopr.wal").unlink(missing_ok=True)
            for nid in (0, 1, 2):
                pathlib.Path(f"/tmp/rain_raft_n{nid}.wal").unlink(missing_ok=True)
        print(f"PASS [native run dev+san & release] {rel} -> {want}")


def check_negative_and_positive_cases(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir)}
    cases: List[Tuple[str, str, str | None]] = [
        (
            "accept_line_comment_default",
            "module T\n// allowed line comment in Rain v0.2\nfn main() -> Int { return 0 }\n",
            None,
        ),
        (
            "reject_block_comment",
            "module T\n/* unsupported */\nfn main() -> Int { return 0 }\n",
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
            "reject_expect_outside_test",
            "module T\nfn main() -> Int { expect(true)\n return 0 }\n",
            "R306",
        ),
        (
            "reject_unimported_module_call",
            "module T\nfn main() -> Int { return Math.add(1, 2) }\n",
            "R401",
        ),
        (
            "reject_when_inout_outer_var",
            "module T\nfn bump(x: inout Int) -> Unit { x = x +% 1 }\nstruct A { v: Int }\nfn bad() -> Int { with cown c = (A { v: 1 }) { var m = 5\n when (c) { bump(inout m) }\n return m } }\n",
            "R601",
        ),
        (
            "reject_when_assign_outer_var",
            "module T\nstruct A { v: Int }\nfn bad() -> Int { with cown c = (A { v: 1 }) { var m = 5\n when (c) { m = c.v }\n return m } }\n",
            "R601",
        ),
        (
            "reject_when_take_outer_owned_bytes",
            "module T\nfn eat(b: take Bytes) -> Int { return bytes_len(read b) }\nstruct A { v: Int }\nfn bad() -> Int { with cown c = (A { v: 1 }) { let b = \"hi\"\n when (c) { c = A { v: eat(take b) } }\n return 0 } }\n",
            "R601",
        ),
        (
            "reject_when_outer_cown_ref",
            "module T\nstruct A { v: Int }\nfn bad() -> Int { with cown c = (A { v: 1 }) { with cown d = 2 { when (c) { c = A { v: cown_id(d) } } }\n return 0 } }\n",
            "R601",
        ),
        (
            "reject_when_non_cown",
            "module T\nfn bad() -> Int { let x = 1\n when (x) { print_int(x) }\n return 0 }\n",
            "R602",
        ),
        (
            "reject_cown_wrapping_region_slice",
            "module T\nfn bad() -> Result(Int, Int) { let b = \"hi\"\n let s = try bytes_slice(read b, 0, 1)\n with cown c = s { _ = cown_id(c) }\n return ok(0) }\n",
            "R602",
        ),
        (
            "reject_when_duplicate_cown",
            "module T\nstruct A { v: Int }\nfn bad() -> Int { with cown c = (A { v: 1 }) { when (c, c) { c = A { v: 2 } }\n return 0 } }\n",
            "R603",
        ),
        (
            "reject_return_inside_when",
            "module T\nstruct A { v: Int }\nfn bad() -> Int { with cown c = (A { v: 1 }) { when (c) { return c.v }\n return 0 } }\n",
            "R605",
        ),
        (
            "reject_scope_sibling_mut_mut_race",
            "module T\nfn bad() -> Int { var x = 0\n scope { spawn [var x] { x = 1 }\n spawn [var x] { x = 2 } }\n return x }\n",
            "R604",
        ),
        (
            "reject_scope_sibling_mut_read_race",
            "module T\nfn bad() -> Int { var x = 0\n scope { spawn [var x] { x = 1 }\n spawn [x] { print_int(x) } }\n return x }\n",
            "R604",
        ),
        (
            "reject_scope_unlisted_outer_var",
            "module T\nfn bad() -> Int { let secret = 7\n var out = 0\n scope { spawn [var out] { out = secret } }\n return out }\n",
            "R604",
        ),
        (
            "reject_scope_linear_capture",
            "module T\nlinear struct L { v: Int }\nfn close_l(l: take L) -> Unit { let L { v: _ } = l }\nfn bad() -> Int { let l = L { v: 1 }\n scope { spawn [l] { print_int(l.v) } }\n close_l(take l)\n return 0 }\n",
            "R604",
        ),
        (
            "reject_return_inside_spawn",
            "module T\nfn bad() -> Int { var x = 0\n scope { spawn [var x] { return 1 } }\n return x }\n",
            "R605",
        ),
        (
            "reject_net_builtin_without_effect",
            "module T\nfn bad() -> Result(Int, Int) { let b = \"hi\"\n let r = try net_loopback_roundtrip(read b)\n return ok(bytes_len(read r)) }\n",
            "R501",
        ),
        (
            "reject_tcp_echo_without_net_effect",
            "module T\nfn bad() -> Result(Int, Int) { let b = \"hi\"\n let r = try tcp_echo_roundtrip(read b)\n return ok(bytes_len(read r)) }\n",
            "R501",
        ),
        (
            "reject_file_read_without_files_effect",
            "module T\nfn bad() -> Result(Int, Int) { let p = \"/tmp/x\"\n let r = try file_read(read p)\n return ok(bytes_len(read r)) }\n",
            "R501",
        ),
        (
            "reject_clock_now_without_clock_effect",
            "module T\nfn bad() -> Int { return clock_now_ms() }\n",
            "R501",
        ),
        (
            "reject_env_get_without_env_effect",
            "module T\nfn bad() -> Result(Int, Int) { let k = \"HOME\"\n let r = try env_get(read k)\n return ok(bytes_len(read r)) }\n",
            "R501",
        ),
        (
            "reject_stdio_write_without_stdio_effect",
            "module T\nfn bad() -> Int { let m = \"hi\"\n return stdio_write(read m) }\n",
            "R501",
        ),
        (
            "reject_ffi_call_without_effect",
            "module T\nextern fn ext_add(a: Int, b: Int) -> Int with Ffi\nfn bad() -> Int { return ext_add(1, 2) }\n",
            "R501",
        ),
        (
            "reject_ffi_linear_param",
            "module T\nlinear struct Secret { k: Int }\nextern fn leak_it(s: take Secret) -> Int with Ffi\nfn main() -> Int { return 0 }\n",
            "R502",
        ),
        (
            "reject_ffi_slice_return",
            "module T\nextern fn bad_slice() -> Slice(static) with Ffi\nfn main() -> Int { return 0 }\n",
            "R502",
        ),
        (
            "reject_ffi_linear_return",
            "module T\nlinear struct Secret { k: Int }\nextern fn forge_it() -> Secret with Ffi\nfn main() -> Int { return 0 }\n",
            "R502",
        ),
        (
            "reject_pool_linear_leak",
            "module T\nfn bad() -> Result(Int, Int) { var xs = try pool_new(Int, 4)\n _ = try pool_push(inout xs, 1)\n return ok(pool_len(read xs)) }\n",
            "R201",
        ),
        (
            "reject_frozen_arena_linear_leak",
            "module T\nfn bad() -> Result(Int, Int) { var a = try arena_new(Int, 4)\n let fa = freeze(take a)\n return ok(frozen_len(read fa)) }\n",
            "R201",
        ),
        (
            "reject_bytebuf_mutate_while_sliced",
            "module T\nfn bad() -> Result(Int, Int) { with var b = try buf_new(64) { _ = try buf_push_byte(inout b, 65)\n let s = try buf_slice(read b, 0, 1)\n _ = try buf_push_byte(inout b, 66)\n return ok(slice_len(s)) } close buf_free(take b)\n return err(1) }\n",
            "R104",
        ),
        (
            "reject_tcp_listener_linear_leak",
            "module T\nfn bad() -> Result(Int, Int) with Net { let l = try tcp_listen(0)\n return ok(tcp_local_port(read l)) }\n",
            "R201",
        ),
        (
            "reject_tcp_listen_without_net_effect",
            "module T\nfn bad() -> Result(Int, Int) { with l = try tcp_listen(0) { return ok(tcp_local_port(read l)) } close tcp_close_listener(take l)\n return err(1) }\n",
            "R501",
        ),
        (
            "reject_args_count_without_env_effect",
            "module T\nfn bad() -> Int { return args_count() }\n",
            "R501",
        ),
        (
            "reject_cown_read_non_free",
            "module T\nstruct Box { b: Bytes }\nfn bad() -> Int { with cown c = (Box { b: \"hi\" }) { let x = cown_read(c)\n return bytes_len(read x.b) } }\n",
            "R602",
        ),
        (
            "accept_arena_mutation_with_live_handle",
            "module T\narena struct N { v: Int }\nfn good() -> Result(Int, Int) { with var g = try arena_new(N, 4) { let h1 = try arena_push(inout g, N { v: 1 })\n let h2 = try arena_push(inout g, N { v: 2 })\n _ = try arena_set(inout g, h1, N { v: 9 })\n let n = try arena_get(read g, h1)\n return ok(n.v +% handle_id(h2)) } close arena_free(take g)\n return err(1) }\n",
            None,
        ),
        (
            "reject_when_nested_direct",
            "module T\nfn bad() -> Unit { with cown a = 1 { with cown b = 2 { when (a) { when (b) { _ = a +% b } } } } }\n",
            "R606",
        ),
        (
            "reject_when_calls_when_helper",
            "module T\nfn inner(b: Cown(Int)) -> Unit { when (b) { b = b +% 1 } }\nfn bad() -> Unit { with cown a = 1 { with cown b = 2 { when (a) { inner(b) } } } }\n",
            "R606",
        ),
        (
            "reject_when_calls_transitive_when_helper",
            "module T\nfn leaf(b: Cown(Int)) -> Unit { when (b) { b = b +% 1 } }\nfn mid(b: Cown(Int)) -> Unit { leaf(b) }\nfn bad() -> Unit { with cown a = 1 { with cown b = 2 { when (a) { mid(b) } } } }\n",
            "R606",
        ),
        (
            "reject_when_cown_read",
            "module T\nfn bad() -> Unit { with cown a = 1 { with cown b = 2 { when (a) { let v = cown_read(b)\n a = a +% v } } } }\n",
            "R606",
        ),
        (
            "reject_when_scope_nested",
            "module T\nfn bad() -> Unit { with cown a = 1 { with cown b = 2 { when (a) { scope { spawn [b] { _ = cown_id(b) } } } } } }\n",
            "R606",
        ),
        (
            "reject_when_blocking_io",
            "module T\nfn bad() -> Result(Int, Int) with Files { with cown a = 1 { let p = \"/tmp/x\"\n when (a) { _ = file_read(read p) } }\n return ok(0) }\n",
            "R606",
        ),
        (
            "reject_unproved_add_no_panic",
            "module T\nfn bad(a: Int, b: Int) -> Int { return a + b }\n",
            "R503",
        ),
        (
            "reject_unproved_sub_no_panic",
            "module T\nfn bad(a: Int, b: Int) -> Int { return a - b }\n",
            "R503",
        ),
        (
            "reject_unproved_mul_no_panic",
            "module T\nfn bad(a: Int, b: Int) -> Int { return a * b }\n",
            "R503",
        ),
        (
            "reject_unproved_neg_no_panic",
            "module T\nfn bad(a: Int) -> Int { return -a }\n",
            "R503",
        ),
        (
            "reject_while_le_overflow",
            "module T\nfn bad(n: Int) -> Int { var i = 0\n while i <= n { i = i + 1 }\n return i }\n",
            "R503",
        ),
        (
            "accept_proved_guarded_arith",
            "module T\nfn ok_g(a: Int, b: Int) -> Int { if a >= 0 and a <= 1000 and b >= 0 and b <= 1000 { return a * b + a - b }\n return 0 }\n",
            None,
        ),
        (
            "accept_wrapping_ops",
            "module T\nfn ok_w(a: Int, b: Int) -> Int { return (a +% b) *% (a -% b) }\n",
            None,
        ),
        (
            "accept_unproved_arith_with_panic",
            "module T\nfn ok_p(a: Int, b: Int) -> Int with Panic { return a + b - a * b }\n",
            None,
        ),
        (
            "reject_unproved_list_index",
            "module T\nfn bad(xs: read List(Int), i: Int) -> Int { return xs[i] }\n",
            "R504",
        ),
        (
            "reject_unproved_neg_index",
            "module T\nfn bad(xs: read List(Int), i: Int) -> Int { if i < list_len(read xs) { return xs[i] }\n return 0 }\n",
            "R504",
        ),
        (
            "reject_unproved_index_after_pop",
            "module T\nfn bad(xs: inout List(Int), i: Int) -> Int { if i >= 0 and i < list_len(read xs) { _ = list_pop(inout xs)\n return xs[i] }\n return 0 }\n",
            "R504",
        ),
        (
            "reject_unproved_index_plus_one",
            "module T\nfn bad(b: read Bytes, i: Int) -> Int { if i >= 0 and i < bytes_len(read b) { return b[i + 1] }\n return 0 }\n",
            "R504",
        ),
        (
            "accept_proved_demorgan_index",
            "module T\nfn ok_dm(b: read Bytes, i: Int) -> Int { if i < 0 or i >= bytes_len(read b) { return -1 }\n return b[i] }\n",
            None,
        ),
        (
            "accept_proved_pair_index",
            "module T\nfn ok_pr(b: read ByteBuf) -> Int { var i = 0\n var s = 0\n while i + 1 < buf_len(read b) { s = s +% b[i] +% b[i + 1]\n i = i + 1 }\n return s }\n",
            None,
        ),
        (
            "reject_match_non_exhaustive_enum",
            "module T\nenum Tok { A, B }\nfn bad(t: Tok) -> Int { match t { Tok.A => { return 1 } }\n return 0 }\n",
            "R312",
        ),
        (
            "reject_match_non_exhaustive_result",
            "module T\nfn bad(r: Result(Int, Int)) -> Int { match r { ok(v) => { return v } }\n return 0 }\n",
            "R312",
        ),
        (
            "reject_match_non_exhaustive_int",
            "module T\nfn bad(x: Int) -> Int { match x { 0 => { return 1 } }\n return 0 }\n",
            "R312",
        ),
        (
            "reject_match_duplicate_arm",
            "module T\nenum Tok { A, B }\nfn bad(t: Tok) -> Int { match t { Tok.A => { return 1 }\n Tok.A => { return 2 }\n Tok.B => { return 3 } } }\n",
            "R312",
        ),
        (
            "reject_match_linear_arm_mismatch",
            "module T\nlinear struct Tx { v: Int }\nfn close_tx(t: take Tx) -> Unit { let Tx { v: _ } = t }\nenum E { A, B }\nfn bad(e: E) -> Int { let tx = Tx { v: 1 }\n match e { E.A => { close_tx(take tx) }\n E.B => { _ = 0 } }\n return 0 }\n",
            "R203",
        ),
        (
            "reject_match_discard_linear_payload",
            "module T\nlinear struct Tx { v: Int }\nfn bad(r: Result(Tx, Int)) -> Int { match r { ok(_) => { return 1 }\n err(e) => { return e } } }\n",
            "R201",
        ),
        (
            "reject_field_mut_immutable",
            "module T\nstruct P { x: Int }\nfn bad() -> Int { let p = P { x: 1 }\n p.x = 2\n return p.x }\n",
            "R302",
        ),
        (
            "reject_field_mut_while_sliced",
            "module T\nstruct P { buf: Bytes, x: Int }\nfn bad() -> Result(Int, Int) { var p = P { buf: \"abc\", x: 1 }\n let s = try bytes_slice(read p.buf, 0, 2)\n p.x = 2\n return ok(slice_len(s)) }\n",
            "R104",
        ),
        (
            "reject_index_mut_slice",
            "module T\nfn bad[r](s: Slice(r)) -> Unit { if slice_len(s) >= 1 { s[0] = 65 } }\n",
            "R302",
        ),
        (
            "reject_index_mut_unproved_bounds",
            "module T\nfn bad(xs: inout List(Int), i: Int) -> Unit { xs[i] = 1 }\n",
            "R504",
        ),
        (
            "reject_compound_assign_overflow",
            "module T\nfn bad(x: Int) -> Int { var y = x\n y += 1\n return y }\n",
            "R503",
        ),
        (
            "reject_defer_double_consume",
            "module T\nfn bad() -> Result(Int, Int) { var xs = try list_new(Int, 4)\n defer list_free(take xs)\n list_free(take xs)\n return ok(0) }\n",
            "R205",
        ),
        (
            "reject_defer_outer_var",
            "module T\nfn bad(flag: Bool) -> Result(Int, Int) { var xs = try list_new(Int, 4)\n if flag { defer list_free(take xs) }\n list_free(take xs)\n return ok(0) }\n",
            "R204",
        ),
        (
            "reject_defer_invalid_closer",
            "module T\nlinear struct Tx { v: Int }\nfn wrong(t: read Tx) -> Unit { _ = t.v }\nfn bad() -> Int { let tx = Tx { v: 1 }\n defer wrong(take tx)\n return 0 }\n",
            "R204",
        ),
        (
            "reject_invalid_char_literal",
            "module T\nfn bad() -> Int { return 'ab' }\n",
            "R001",
        ),
        (
            "accept_static_slice_return_and_arg",
            "module T\nfn pick[r]() -> Slice(r) { return str_slice(\"ok\") }\nfn main() -> Int { return slice_len(pick()) }\n",
            None,
        ),
        (
            "accept_defer_linear_on_try",
            "module T\nfn good(d: Int) -> Result(Int, Int) { var xs = try list_new(Int, 4)\n defer list_free(take xs)\n let q = try div_checked(10, d)\n return ok(q) }\n",
            None,
        ),
        (
            "reject_arena_index_after_remove",
            "module T\nvalue struct N { v: Int }\nfn bad() -> Result(Int, Int) { var a = try arena_new(N, 4)\n defer arena_free(take a)\n let h = try arena_push(inout a, N { v: 1 })\n _ = try arena_remove(inout a, h)\n return ok(a[h].v) }\n",
            "R109",
        ),
        (
            "reject_arena_remove_after_index",
            "module T\nvalue struct N { v: Int }\nfn bad() -> Result(Int, Int) { var a = try arena_new(N, 4)\n defer arena_free(take a)\n let h = try arena_push(inout a, N { v: 1 })\n let x = a[h].v\n _ = try arena_remove(inout a, h)\n return ok(x) }\n",
            "R109",
        ),
        (
            "reject_freeze_after_remove",
            "module T\nvalue struct N { v: Int }\nfn bad() -> Result(Int, Int) { var a = try arena_new(N, 4)\n defer arena_free(take a)\n let h = try arena_push(inout a, N { v: 1 })\n _ = try arena_remove(inout a, h)\n let fa = freeze(take a)\n defer frozen_free(take fa)\n return ok(frozen_len(read fa)) }\n",
            "R109",
        ),
        (
            "reject_freeze_twice",
            "module T\nvalue struct N { v: Int }\nfn bad() -> Result(Int, Int) { var a = try arena_new(N, 4)\n defer arena_free(take a)\n let fa = freeze(take a)\n defer frozen_free(take fa)\n let fb = freeze(take a)\n defer frozen_free(take fb)\n return ok(0) }\n",
            "R206",
        ),
        (
            "reject_frozen_arena_mutate_index",
            "module T\nvalue struct N { v: Int }\nfn bad() -> Result(Int, Int) { var a = try arena_new(N, 4)\n defer arena_free(take a)\n let h = try arena_push(inout a, N { v: 1 })\n var fa = freeze(take a)\n defer frozen_free(take fa)\n fa[h].v = 2\n return ok(0) }\n",
            "R302",
        ),
        (
            "reject_frozen_arena_spawn_mut",
            "module T\nvalue struct N { v: Int }\nfn bad() -> Result(Int, Int) { var a = try arena_new(N, 4)\n defer arena_free(take a)\n var fa = freeze(take a)\n defer frozen_free(take fa)\n scope { spawn [var fa] { _ = frozen_len(read fa) } }\n return ok(0) }\n",
            "R604",
        ),
        (
            "reject_frozen_free_while_handle_used_later",
            "module T\nvalue struct N { v: Int }\nfn bad() -> Result(Int, Int) { var a = try arena_new(N, 4)\n let h = try arena_push(inout a, N { v: 1 })\n let fa = freeze(take a)\n frozen_free(take fa)\n return ok(handle_id(h)) }\n",
            "R105",
        ),
        (
            "reject_pool_cross_pool_handle",
            "module T\nvalue struct N { v: Int }\nfn bad() -> Result(Int, Int) { var p1 = try pool_new(N, 4)\n defer pool_free(take p1)\n var p2 = try pool_new(N, 4)\n defer pool_free(take p2)\n let h1 = try pool_push(inout p1, N { v: 1 })\n let got = try pool_get(read p2, h1)\n return ok(got.v) }\n",
            "R109",
        ),
        (
            "reject_field_path_overlap_alias",
            "module T\nvalue struct P { a: Int, b: Int }\nfn f(x: inout P, y: read Int) -> Unit { x.a +%= y }\nfn bad() -> Unit { var p = P { a: 1, b: 2 }\n f(inout p, read p.a) }\n",
            "R107",
        ),
        (
            "reject_field_path_same_field_inout",
            "module T\nvalue struct P { a: Int, b: Int }\nfn sw(x: inout Int, y: inout Int) -> Unit { let t = x\n x = y\n y = t }\nfn bad() -> Unit { var p = P { a: 1, b: 2 }\n sw(inout p.a, inout p.a) }\n",
            "R107",
        ),
        (
            "accept_field_path_disjoint_alias",
            "module T\nvalue struct P { a: Int, b: Int }\nfn sw(x: inout Int, y: inout Int) -> Unit { let t = x\n x = y\n y = t }\nfn add(x: inout Int, y: read Int) -> Unit { x +%= y }\nfn good() -> Int { var p = P { a: 1, b: 2 }\n sw(inout p.a, inout p.b)\n add(inout p.a, read p.b)\n return p.a }\n",
            None,
        ),
        (
            "accept_nll_last_use_release",
            "module T\nfn good() -> Result(Int, Int) { var buf = \"hi\"\n let s = try bytes_slice(read buf, 0, 2)\n let n = slice_len(s)\n _ = try bytes_push_byte(inout buf, '!')\n return ok(n +% bytes_len(read buf)) }\n",
            None,
        ),
        (
            "reject_nll_still_used_after_mutate",
            "module T\nfn bad() -> Result(Int, Int) { var buf = \"hi\"\n let s = try bytes_slice(read buf, 0, 2)\n _ = try bytes_push_byte(inout buf, '!')\n return ok(slice_len(s)) }\n",
            "R104",
        ),
        (
            "reject_retry_after_mutation",
            "module T\nvalue struct Box { v: Int }\nfn bad() -> Int { with cown b = (Box { v: 0 }) { when (inout b) { b.v +%= 1\n if b.v < 2 { retry } } }\n return 0 }\n",
            "R607",
        ),
        (
            "reject_retry_after_inout_call",
            "module T\nfn bad() -> Result(Int, Int) { with cown q = try list_new(Int, 4) { when (inout q) { _ = list_push(inout q, 1)\n retry } } close list_free(take q)\n return ok(0) }\n",
            "R607",
        ),
        (
            "reject_retry_outside_when",
            "module T\nfn bad() -> Int { retry }\n",
            "R607",
        ),
        (
            "reject_retry_and_mutate_in_while",
            "module T\nvalue struct Box { v: Int }\nfn bad() -> Int { with cown b = (Box { v: 0 }) { when (inout b) { var i = 0\n while i < 2 { if b.v == 0 { retry }\n b.v +%= 1\n i = i + 1 } } }\n return 0 }\n",
            "R607",
        ),
        (
            "reject_yield_outside_when_expr",
            "module T\nvalue struct Box { v: Int }\nfn bad() -> Int { with cown b = (Box { v: 1 }) { when (read b) { yield b.v } }\n return 0 }\n",
            "R605",
        ),
        (
            "reject_when_expr_missing_yield",
            "module T\nvalue struct Box { v: Int }\nfn bad() -> Int { with cown b = (Box { v: 1 }) { let x = when (read b) { if b.v == 0 { yield 1 } }\n return x } }\n",
            "R303",
        ),
        (
            "reject_when_expr_mismatched_yield",
            "module T\nvalue struct Box { v: Int }\nfn bad() -> Int { with cown a = (Box { v: 1 }) { with cown b = (Box { v: 2 }) { let x = when (read a) { yield a.v } or when (read b) { yield true }\n _ = x } }\n return 0 }\n",
            "R303",
        ),
        (
            "reject_when_read_cown_mutate",
            "module T\nvalue struct Box { v: Int }\nfn bad() -> Int { with cown b = (Box { v: 1 }) { when (read b) { b.v = 2 } }\n return 0 }\n",
            "R302",
        ),
        (
            "reject_scoped_cown_return_escape",
            "module T\nvalue struct Box { v: Int }\nfn bad() -> Cown(Box) { with cown b = (Box { v: 1 }) { return b } }\n",
            "R101",
        ),
        (
            "reject_scoped_cown_call_escape",
            "module T\nvalue struct Box { v: Int }\nfn id(c: Cown(Box)) -> Cown(Box) { return c }\nfn bad() -> Int { with cown b = (Box { v: 1 }) { let e = id(b)\n _ = cown_id(e) }\n return 0 }\n",
            "R101",
        ),
        (
            "reject_scoped_linear_cown_missing_close",
            "module T\nfn bad() -> Result(Int, Int) { with cown q = try pool_new(Int, 4) { when (read q) { _ = pool_len(read q) } }\n return ok(0) }\n",
            "R201",
        ),
        (
            "reject_scoped_cown_free_inside_when",
            "module T\nfn bad() -> Result(Int, Int) { with cown q = try list_new(Int, 4) { when (inout q) { list_free(take q) } } close list_free(take q)\n return ok(0) }\n",
            "R106",
        ),
        (
            "accept_guard_before_mutate_retry",
            "module T\nvalue struct Box { v: Int }\nfn good() -> Int { with cown b = (Box { v: 1 }) { let r = when (inout b) { if b.v == 0 { retry }\n b.v +%= 1\n yield b.v }\n return r } }\n",
            None,
        ),
        (
            "accept_when_or_multi_arm_expr",
            "module T\nvalue struct Box { v: Int }\nfn good() -> Int { with cown a = (Box { v: 0 }) { with cown b = (Box { v: 7 }) { let r = when (read a) { if a.v == 0 { retry }\n yield a.v } or when (read b) { if b.v == 0 { retry }\n yield b.v }\n return r } } }\n",
            None,
        ),
        (
            "reject_scoped_cown_struct_escape",
            "module T\nstruct Holder { c: Cown(Int) }\nfn leak() -> Holder { with cown x = 42 { return Holder { c: x } } }\n",
            "R101",
        ),
        (
            "reject_scoped_cown_enum_escape",
            "module T\nenum BoxC { Some(Cown(Int)), None }\nfn leak() -> BoxC { with cown x = 42 { return BoxC.Some(x) } }\n",
            "R101",
        ),
        (
            "reject_scoped_cown_inout_helper_escape",
            "module T\nstruct Holder { c: Cown(Int) }\nfn stash(c: Cown(Int), out: inout Holder) -> Unit { out.c = c }\nfn bad(o: Cown(Int)) -> Int { var h = Holder { c: o }\n with cown x = 99 { stash(x, inout h) }\n return cown_read(h.c) }\n",
            "R101",
        ),
        (
            "reject_wuffs_4chain_while_overflow",
            "module T\nfn bad() -> Int { var a = 0\n var b = 0\n var c = 0\n var d = 0\n var k = 0\n while k < 10 { let boom = d + 1\n _ = boom\n d = c\n c = b\n b = a\n a = 9223372036854775807\n k = k + 1 }\n return 0 }\n",
            "R503",
        ),
        (
            "reject_wuffs_scope_in_while_overflow",
            "module T\nfn bad() -> Int { var x = 0\n var i = 0\n while i < 3 { let boom = x + 1\n _ = boom\n scope { spawn [var x] { x = 9223372036854775807 } }\n i = i + 1 }\n return 0 }\n",
            "R503",
        ),
        (
            "reject_wuffs_while_grow_len_stale_hi",
            "module T\nfn bad() -> Int { var b = \"abc\"\n var i = 0\n while i < 10 { _ = bytes_push_byte(inout b, 65)\n i = i + 1 }\n let n = bytes_len(read b)\n let idx = 3 - n\n if idx < bytes_len(read b) { return b[idx] }\n return 0 }\n",
            "R504",
        ),
        (
            "reject_wuffs_assign_lhs_rhs_list_pop",
            "module T\nfn bad() -> Result(Int, Int) { var xs = try list_new(Int, 4)\n defer list_free(take xs)\n _ = try list_push(inout xs, 10)\n if 0 < list_len(read xs) { xs[0] = try list_pop(inout xs) }\n return ok(0) }\n",
            "R504",
        ),
        (
            "reject_nll_while_backedge_outer_uaf",
            "module T\nfn bad() -> Result(Int, Int) { var b = try buf_new(4)\n defer buf_free(take b)\n try buf_push_byte(inout b, 65)\n let sl = try buf_slice(read b, 0, 1)\n var i = 0\n while i < 2 { try buf_push_byte(inout b, 66)\n i = i + 1 }\n let v = try slice_byte_at(sl, 0)\n return ok(v) }\n",
            "R104",
        ),
        (
            "reject_nll_while_cond_uaf",
            "module T\nfn bad() -> Result(Int, Int) { var b = try buf_new(4)\n defer buf_free(take b)\n try buf_push_byte(inout b, 65)\n let sl = try buf_slice(read b, 0, 1)\n var i = 0\n while slice_len(sl) > 0 and i < 2 { try buf_push_byte(inout b, 66)\n i = i + 1 }\n return ok(0) }\n",
            "R104",
        ),
        (
            "reject_arena_linear_element",
            "module T\nlinear struct Token { id: Int }\nfn bad() -> Result(Int, Int) { var a = try arena_new(Token, 4)\n defer arena_free(take a)\n let h = try arena_push(inout a, Token { id: 7 })\n _ = h\n return ok(0) }\n",
            "R303",
        ),
        (
            "reject_list_region_struct_element",
            "module T\nstruct View[r] { s: Slice(r) }\nfn bad() -> Result(Int, Int) { var xs = try list_new(View, 4)\n defer list_free(take xs)\n return ok(list_len(read xs)) }\n",
            "R303",
        ),
        (
            "reject_cown_dynamic_alias_slice_mut",
            "module T\nfn bad(a: Cown(ByteBuf), b: Cown(ByteBuf)) -> Unit { when (read a, inout b) { let sr = buf_slice(read a, 0, 1)\n match sr { ok(sl) => { _ = buf_push_byte(inout b, 66)\n _ = slice_byte_at(sl, 0) } err(_) => {} } } }\n",
            "R603",
        ),
        (
            "reject_cown_dynamic_alias_inout_call",
            "module T\nfn mp(x: inout Int, y: inout Int) -> Unit { x +%= 1\n y +%= 2 }\nfn bad(a: Cown(Int), b: Cown(Int)) -> Unit { when (inout a, inout b) { mp(inout a, inout b) } }\n",
            "R603",
        ),
        (
            "reject_freeze_custom_defer_closer",
            "module T\nfn custom(a: take Arena(Int)) -> Unit { arena_free(take a) }\nfn bad() -> Result(Int, Int) { var a = try arena_new(Int, 4)\n defer custom(take a)\n let h = try arena_push(inout a, 1)\n let fa = freeze(take a)\n defer frozen_free(take fa)\n return ok(fa[h]) }\n",
            "R205",
        ),
        (
            "reject_with_cown_sync_closer_in_when",
            "module T\nfn sc(x: take Int) -> Unit { with cown i = x { when (read i) { _ = i } } }\nfn bad() -> Int { with cown a = 1 { when (read a) { with cown b = 2 { _ = a } close sc(take b) } }\n return 0 }\n",
            "R606",
        ),
        (
            "reject_wuffs_when_cown_int_alias",
            "module T\nfn bad(a: Cown(Int), b: Cown(Int)) -> Int { return when (read a, inout b) { if a < 10 { b = 9223372036854775807\n yield a + 1 }\n yield 0 } }\n",
            "R603",
        ),
        (
            "reject_wuffs_when_cown_list_alias",
            "module T\nfn bad(a: Cown(List(Int)), b: Cown(List(Int))) -> Int { return when (read a, inout b) { if 0 < list_len(read a) { _ = list_pop(inout b)\n yield a[0] }\n yield 0 } }\n",
            "R603",
        ),
        (
            "reject_scoped_cown_assign_unregioned_var",
            "module T\nfn bad(o: Cown(Int)) -> Int { with cown a = 1 { var b = o\n b = a\n return cown_read(b) } }\n",
            "R101",
        ),
        (
            "accept_distinct_cown_id_guard",
            "module T\nfn good(a: Cown(Int), b: Cown(Int)) -> Int { if cown_id(a) != cown_id(b) { return when (read a, inout b) { b +%= a\n yield b } }\n return 0 }\n",
            None,
        ),
        (
            "accept_with_cown_distinct_scopes_no_guard",
            "module T\nfn good() -> Int { with cown a = 10 { with cown b = 20 { return when (inout a, inout b) { a +%= b\n yield a } } } }\n",
            None,
        ),
        (
            "reject_unparam_enum_slice_escape",
            "module T\nenum Sneaky { None, Some(Slice(r)) }\nfn main() -> Int { return 0 }\n",
            "R101",
        ),
        (
            "reject_unparam_struct_slice_escape",
            "module T\nvalue struct Sneaky { s: Slice(r) }\nfn main() -> Int { return 0 }\n",
            "R101",
        ),
        (
            "reject_multi_region_struct_second_owner_uaf",
            "module T\nvalue struct TwoViews[r1, r2] { a: Slice(r1), b: Slice(r2) }\nfn drop_bytes(x: take Bytes) -> Unit { _ = bytes_len(read x) }\nfn bad() -> Result(Int, Int) { let b1 = \"A\"\n let b2 = \"B\"\n let tv = TwoViews { a: try bytes_slice(read b1, 0, 1), b: try bytes_slice(read b2, 0, 1) }\n drop_bytes(take b2)\n return ok(slice_len(tv.b)) }\n",
            "R105",
        ),
        (
            "reject_multi_region_struct_local_escape",
            "module T\nvalue struct TwoViews[r1, r2] { a: Slice(r1), b: Slice(r2) }\nfn bad[r](b1: read[r] Bytes) -> Result(TwoViews(r, r), Int) { let b2 = \"xyz\"\n let s1 = try bytes_slice(read b1, 0, 1)\n let s2 = try bytes_slice(read b2, 0, 1)\n return ok(TwoViews { a: s1, b: s2 }) }\n",
            "R101",
        ),
        (
            "accept_multi_region_struct_distinct_owners",
            "module T\nvalue struct TwoViews[r1, r2] { a: Slice(r1), b: Slice(r2) }\nfn drop_bytes(x: take Bytes) -> Unit { _ = bytes_len(read x) }\nfn good() -> Result(Int, Int) { let b1 = \"A\"\n let b2 = \"B\"\n let tv = TwoViews { a: try bytes_slice(read b1, 0, 1), b: try bytes_slice(read b2, 0, 1) }\n let sum = slice_len(tv.a) + slice_len(tv.b)\n drop_bytes(take b2)\n drop_bytes(take b1)\n return ok(sum) }\n",
            None,
        ),
        (
            "reject_wuffs_shadowed_container_oob",
            "module T\nfn bad() -> Result(Int, Int) { with var xs = try list_new(Int, 16) { var k = 0\n while k < 10 { _ = try list_push(inout xs, k)\n k = k +% 1 }\n let idx = 8\n if idx < list_len(read xs) { if true { with var xs = try list_new(Int, 1) { _ = try list_push(inout xs, 99)\n xs[idx] = 42 } close list_free(take xs) } } } close list_free(take xs)\n return ok(0) }\n",
            "R504",
        ),
        (
            "reject_wuffs_66_loop_vars_modset_overflow",
            "module T\nfn bad() -> Int {\n"
            + "".join(f" var v{i} = 0\n" for i in range(66))
            + " var step = 0\n while step < 1 {\n"
            + "".join(f" v{i} = v{i} +% 1\n" for i in range(65))
            + " v65 = 9223372036854775807\n step = step + 1 }\n return v65 + 1 }\n",
            "R503",
        ),
        (
            "reject_cown_coerced_alias_without_guard",
            "module T\nfn bad[r](a: Cown(Int, r), b: Cown(Int)) -> Unit { when (inout a, inout b) { if a < 10 { b = 9223372036854775807\n let x = a + 1\n _ = x } } }\n",
            "R603",
        ),
        (
            "reject_cown_abstract_regions_alias",
            "module T\nfn bad[r1, r2](a: Cown(Int, r1), b: Cown(Int, r2)) -> Unit { when (inout a, inout b) { a +%= b } }\n",
            "R603",
        ),
        (
            "reject_wuffs_cond_inout_pop_stale_fact",
            "module T\nfn bad() -> Result(Int, Int) { var xs = try list_new(Int, 4)\n defer list_free(take xs)\n _ = try list_push(inout xs, 42)\n if 0 < list_len(read xs) and is_ok(list_pop(inout xs)) { xs[0] = 99 }\n return ok(0) }\n",
            "R504",
        ),
        (
            "reject_nested_try_linear_temp_leak",
            "module T\nfn both(a: take Pool(Int), b: take Pool(Int)) -> Unit { pool_free(take a)\n pool_free(take b) }\nfn bad() -> Result(Unit, Int) { both(try pool_new(Int, 4), try pool_new(Int, 4))\n return ok(()) }\n",
            "R201",
        ),
        (
            "reject_expect_inside_spawn",
            "module T\ntest \"bad spawn expect\" { var x = 0\n scope { spawn [var x] { expect_eq(x, 0) } } }\n",
            "R605",
        ),
        (
            "reject_invalid_string_escape",
            "module T\nfn main() -> Int { let s = \"bad\\q\"\n _ = bytes_len(read s)\n return 0 }\n",
            "R001",
        ),
        (
            "reject_byte_assign_out_of_range",
            "module T\nfn bad() -> Int { var b = \"abc\"\n b[0] = 300\n return bytes_len(read b) }\n",
            "R503",
        ),
        (
            "reject_recursive_value_struct_cycle",
            "module T\nstruct Loop { next: Loop }\nfn main() -> Int { return 0 }\n",
            "R303",
        ),
        (
            "reject_empty_module_syntax",
            "module Empty\n",
            "R002",
        ),
        (
            "reject_try_non_call_stmt_syntax",
            "module T\nfn bad() -> Result(Int, Int) { try -1\n return ok(0) }\n",
            "R002",
        ),
        (
            "v03a_accept_generic_struct_enum_fn_and_let_annot",
            "module T\nvalue struct Box[T] { val: T }\nenum Opt[T] { None, Some(T) }\nfn id[T](x: T) -> T { return x }\nfn ok_fn() -> Int { let o: Opt(Int) = Opt(Int).None\n let b = Box { val: id(7) }\n match o { Opt.None => { return b.val } Opt.Some(v) => { return v } } }\n",
            None,
        ),
        (
            "v03a_accept_storage_width_in_fn_param",
            "module T\nfn ok_fn(x: u8) -> u8 { return x }\n",
            None,
        ),
        (
            "v03a_accept_storage_width_in_let_annot",
            "module T\nfn ok_fn() -> u16 { let x: u16 = 5\n return x }\n",
            None,
        ),
        (
            "v03a_accept_storage_width_as_generic_arg",
            "module T\nvalue struct Box[T] { val: T }\nfn ok_fn() -> u8 { let b = Box(u8) { val: 1 }\n return b.val }\n",
            None,
        ),
        (
            "v03a_reject_storage_field_implicit_narrow",
            "module T\nvalue struct Px { r: u8 }\nfn bad(x: Int) -> Px { return Px { r: x } }\n",
            "R303",
        ),
        (
            "v03a_reject_storage_field_init_overflow",
            "module T\nvalue struct Px { r: u8 }\nfn bad(x: Int) -> Px { return Px { r: u8(x) } }\n",
            "R505",
        ),
        (
            "v03a_reject_storage_field_assign_overflow",
            "module T\nvalue struct Px { r: u8 }\nfn bad(p: Px) -> Px { var q = p\n q.r += 1\n return q }\n",
            "R503",
        ),
        (
            "v03a_accept_storage_field_wrap_assign",
            "module T\nvalue struct Px { r: u8 }\nfn ok_fn(p: Px) -> Px { var q = p\n q.r +%= 1\n return q }\n",
            None,
        ),
        (
            "v03a_reject_storage_field_inout_mismatch",
            "module T\nvalue struct Px { r: u8 }\nfn inc(x: inout Int) -> Unit { x +%= 1 }\nfn bad(p: Px) -> Px { var q = p\n inc(inout q.r)\n return q }\n",
            "R303",
        ),
        (
            "v03a_reject_non_wire_field_in_wire_struct",
            "module T\nwire(be) struct Bad { flag: Bool }\nfn main() -> Int { return 0 }\n",
            "R303",
        ),
        (
            "v03a_reject_generic_wire_struct",
            "module T\nwire(le) struct Bad[T] { x: T }\nfn main() -> Int { return 0 }\n",
            "R303",
        ),
        (
            "v03a_reject_unproved_subslice_bounds",
            "module T\nfn bad[r](s: Slice(r), a: Int, b: Int) -> Slice(r) { return s[a .. b] }\n",
            "R504",
        ),
        (
            "v03a_reject_subslice_mutates_borrowed_buf",
            "module T\nfn bad() -> Result(Int, Int) { var b = try buf_new(8)\n defer buf_free(take b)\n try buf_push_byte(inout b, 65)\n let sl = b[0 .. buf_len(read b)]\n try buf_push_byte(inout b, 66)\n return ok(slice_len(sl)) }\n",
            "R104",
        ),
        (
            "v03a_reject_unproved_wire_view_len",
            "module T\nwire(be) struct Hdr { a: u32, b: u32 }\nfn bad[r](s: Slice(r)) -> Int { let v = wire_view(Hdr, s)\n return i64(v.a) }\n",
            "R504",
        ),
        (
            "v03a_reject_wire_view_borrow_mutation",
            "module T\nwire(be) struct Hdr { a: u32 }\nfn bad() -> Result(Int, Int) { var b = try buf_new(8)\n defer buf_free(take b)\n try wire_append(inout b, Hdr { a: 7 })\n let sl = b[0 .. buf_len(read b)]\n let v = try wire_view_checked(Hdr, sl)\n try buf_push_byte(inout b, 1)\n return ok(i64(v.a)) }\n",
            "R104",
        ),
        (
            "v03a_reject_wire_view_escape",
            "module T\nwire(be) struct Hdr { a: u32 }\nfn bad() -> Result(WireView(Hdr, static), Int) { var b = try buf_new(8)\n defer buf_free(take b)\n try wire_append(inout b, Hdr { a: 7 })\n let sl = b[0 .. buf_len(read b)]\n let v = try wire_view_checked(Hdr, sl)\n return ok(v) }\n",
            "R101",
        ),
        (
            "v03a_reject_mutate_through_wire_view",
            "module T\nwire(be) struct Hdr { a: u32 }\nfn bad[r](s: Slice(r)) -> Result(Int, Int) { var v = try wire_view_checked(Hdr, s)\n v.a = 1\n return ok(v.a) }\n",
            "R104",
        ),
        (
            "v03a_reject_polymorphic_recursion",
            "module T\nvalue struct Wrap[T] { x: T }\nfn inf[T](v: T) -> Int { return inf(Wrap { x: v }) }\nfn main() -> Int { return inf(1) }\n",
            "R303",
        ),
        (
            "v03b_reject_file_sync_without_files_effect",
            "module T\nfn bad() -> Result(Unit, Int) { let p = \"/tmp/x\"\n return file_sync(read p) }\n",
            "R501",
        ),
        (
            "v03b_reject_file_sync_in_when",
            "module T\nfn bad() -> Result(Int, Int) with Files { with cown x = 1 { when (inout x) { let p = \"/tmp/x\"\n _ = file_sync(read p) } }\n return ok(0) }\n",
            "R606",
        ),
        (
            "v03b_reject_sim_yield_in_when",
            "module T\nfn bad() -> Int { with cown x = 1 { when (inout x) { sim_yield()\n x +%= 1 } }\n return 0 }\n",
            "R606",
        ),
        (
            "v03c_reject_panic_without_effect",
            "module T\nfn bad() -> Int { panic(1)\n return 0 }\n",
            "R501",
        ),
        (
            "v03c_reject_isolate_mutate_outer_var",
            "module T\nfn bad() -> Int { var x = 1\n let r = isolate { x = 2\n yield 0 }\n return unwrap_or(r, 0) }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_inout_outer_var",
            "module T\nfn bump(x: inout Int) -> Unit { x +%= 1 }\nfn bad() -> Int { var x = 1\n let r = isolate { bump(inout x)\n yield 0 }\n return unwrap_or(r, 0) }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_inout_outer_field",
            "module T\nvalue struct P { a: Int }\nfn bump(x: inout Int) -> Unit { x +%= 1 }\nfn bad() -> Int { var p = P { a: 1 }\n let r = isolate { bump(inout p.a)\n yield 0 }\n return unwrap_or(r, 0) }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_take_outer_owned",
            "module T\nfn eat(b: take Bytes) -> Int { return bytes_len(read b) }\nfn bad() -> Int { let b = \"hi\"\n let r = isolate { yield eat(take b) }\n return unwrap_or(r, 0) }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_when_outer_cown",
            "module T\nfn bad() -> Int { with cown c = 1 { let r = isolate { when (inout c) { c +%= 1 }\n yield 0 }\n _ = r }\n return 0 }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_pass_outer_cown_to_helper",
            "module T\nfn poison(c: Cown(Int)) -> Int with Panic { when (inout c) { c = 99 }\n panic(1) }\nfn bad() -> Int { with cown c = 1 { let r = isolate { yield poison(c) }\n _ = r }\n return 0 }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_scope",
            "module T\nfn bad() -> Int { let r = isolate { let x = 1\n scope { spawn [x] { _ = x } }\n yield 0 }\n return unwrap_or(r, 0) }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_transitive_scope_call",
            "module T\nfn launch() -> Int { let x = 1\n scope { spawn [x] { _ = x } }\n return 1 }\nfn bad() -> Int { let r = isolate { yield launch() }\n return unwrap_or(r, 0) }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_yield_linear",
            "module T\nfn bad() -> Int { let r = isolate { match pool_new(Int, 8) { ok(b) => { yield b } err(_) => { panic(1) } } }\n _ = r\n return 0 }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_yield_local_region",
            "module T\nfn bad() -> Int { let r = isolate { let b = \"hi\"\n let s = b[0 .. 2]\n yield s }\n _ = r\n return 0 }\n",
            "R101",
        ),
        (
            "v03c_reject_isolate_return",
            "module T\nfn bad() -> Int { let r = isolate { return 1 }\n return unwrap_or(r, 0) }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_try",
            "module T\nfn bad() -> Result(Int, Int) { let r = isolate { let x = try div_checked(10, 2)\n yield x }\n return r }\n",
            "R608",
        ),
        (
            "v03c_reject_isolate_missing_yield",
            "module T\nfn bad(flag: Bool) -> Int { let r = isolate { if flag { yield 1 } }\n return unwrap_or(r, 0) }\n",
            "R303",
        ),
        (
            "v03c_reject_unmanaged_linear_on_panic",
            "module T\nfn bad() -> Result(Int, Int) with Panic { let b = try pool_new(Int, 16)\n panic(7)\n pool_free(take b)\n return ok(0) }\n",
            "R201",
        ),
        (
            "v03c_reject_unmanaged_linear_on_overflow_trap",
            "module T\nfn bad(x: Int) -> Result(Int, Int) with Panic { let b = try pool_new(Int, 16)\n let y = x + 1\n pool_free(take b)\n return ok(y) }\n",
            "R201",
        ),
        (
            "v03_rt_reject_defer_panic_closer",
            "module T\nfn boom_close(b: take ByteBuf) -> Unit with Panic { buf_free(take b)\n panic(99) }\nfn bad() -> Int { let r = isolate { match buf_new(16) { ok(b0) => { var b = b0\n defer boom_close(take b)\n panic(42) } err(_) => { yield 0 } } }\n return unwrap_err_or(r, 0) }\n",
            "R204",
        ),
        (
            "v03_rt_reject_with_panic_closer",
            "module T\nfn boom_close(b: take ByteBuf) -> Unit with Panic { buf_free(take b)\n panic(99) }\nfn bad() -> Int { let r = isolate { match buf_new(16) { ok(b0) => { with b = b0 { panic(42) } close boom_close(take b)\n yield 0 } err(_) => { yield 0 } } }\n return unwrap_err_or(r, 0) }\n",
            "R204",
        ),
        (
            "v03_rt_reject_with_cown_panic_closer",
            "module T\nfn boom_close(b: take ByteBuf) -> Unit with Panic { buf_free(take b)\n panic(99) }\nfn bad() -> Int { let r = isolate { match buf_new(16) { ok(b0) => { with cown c = b0 { panic(42) } close boom_close(take c)\n yield 0 } err(_) => { yield 0 } } }\n return unwrap_err_or(r, 0) }\n",
            "R204",
        ),
        (
            "v03_rt_reject_list_clear_stale_wuffs_oob",
            "module T\nfn bad() -> Result(Int, Int) { var xs = try list_new(Int, 4)\n defer list_free(take xs)\n _ = try list_push(inout xs, 42)\n if 0 < list_len(read xs) { list_clear(inout xs)\n return ok(xs[0]) }\n return ok(0) }\n",
            "R504",
        ),
        (
            "v03_rt_reject_buf_clear_while_slice_borrowed",
            "module T\nfn bad() -> Result(Int, Int) { var b = try buf_new(8)\n defer buf_free(take b)\n try buf_push_byte(inout b, 65)\n let sl = b[0 .. buf_len(read b)]\n buf_clear(inout b)\n return ok(slice_len(sl)) }\n",
            "R104",
        ),
        (
            "v03_rt_reject_generic_enum_linear_leak",
            "module T\nlinear struct Tok { id: Int }\nenum Opt[T] { None, Some(T) }\nfn bad() -> Int { let o = Opt.Some(Tok { id: 1 })\n return 0 }\n",
            "R201",
        ),
        (
            "v03_rt_reject_generic_id_scoped_cown_escape",
            "module T\nfn id[T](x: T) -> T { return x }\nfn bad() -> Cown(Int) { with cown c = 1 { return id(c) } }\n",
            "R101",
        ),
        (
            "v03_rt_reject_let_underscore",
            "module T\nfn bad() -> Int { let _ = 1\n return 0 }\n",
            "R002",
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
        fc = td / "forbid_cmt.rain"
        fc.write_text("module T\n// blocked under --forbid-comments\nfn main() -> Int { return 0 }\n")
        fcr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", "--sanitize", "--forbid-comments", str(fc)], env=env)
        fcp = json.loads(fcr.stdout)
        if fcr.returncode == 0 or "R001" not in [d["code"] for d in fcp.get("diagnostics", [])]:
            raise AssertionError(f"--forbid-comments failed to reject '//': {fcp}")
        for subcmd in ("build", "run", "test"):
            fcs = run_cmd([sys.executable, str(RAIN_CLI), subcmd, "--forbid-comments", str(fc)], env=env)
            if fcs.returncode == 0:
                raise AssertionError(f"expected rain {subcmd} --forbid-comments to reject '//' comment")

        sc_src = td / "short_circuit_and_types.rain"
        sc_src.write_text(
            "module ShortCircuitAndTypes\n"
            "struct BoxList { xs: List(Int) }\n"
            "struct Outer { mid: Mid, res: Result(Inner, Int) }\n"
            "enum Mid { Leaf(Inner), Empty }\n"
            "value struct Inner { very_long_field_name_alpha_beta_gamma_delta_epsilon: Int }\n"
            "struct Deep { very_long_outer_field_one: DeepMid }\n"
            "struct DeepMid { very_long_middle_field_two: Inner }\n"
            "fn bump(x: inout Int) -> Bool { x +%= 100\n return true }\n"
            "fn touch_deep(x: inout Int) -> Unit { x +%= 7 }\n"
            "fn safe_div_guard(d: Int) -> Bool with Panic {\n"
            "    if d != 0 and 100 / d > 1 { return true }\n"
            "    return false\n"
            "}\n"
            "fn check_slice_guard[r](s: Slice(r), i: Int) -> Int {\n"
            "    if i >= 0 and i < slice_len(s) and s[i] == 'R' { return 1 }\n"
            "    return 0\n"
            "}\n"
            "fn mk_inner_res(x: Int) -> Result(Inner, Int) {\n"
            "    return ok(Inner { very_long_field_name_alpha_beta_gamma_delta_epsilon: x })\n"
            "}\n"
            "fn run_box_list() -> Result(Int, Int) {\n"
            "    var xs = try list_new(Int, 4)\n"
            "    _ = list_push(inout xs, 77)\n"
            "    let bl = BoxList { xs: xs }\n"
            "    let o = Outer { mid: Mid.Leaf(Inner { very_long_field_name_alpha_beta_gamma_delta_epsilon: 5 }), res: mk_inner_res(6) }\n"
            "    let BoxList { xs: back } = bl\n"
            "    let n = list_len(read back)\n"
            "    list_free(take back)\n"
            "    match o.mid { Mid.Leaf(inn) => { return ok(n +% inn.very_long_field_name_alpha_beta_gamma_delta_epsilon) } Mid.Empty => { return ok(0) } }\n"
            "}\n"
            "fn spawn_when_caps() -> Int {\n"
            + "".join(f"    let k{i} = {i}\n" for i in range(13))
            + "    var out = 0\n"
            "    with cown c0 = 1 {\n"
            "        with cown c1 = 2 {\n"
            "            with cown c2 = 3 {\n"
            "                with cown c3 = 4 {\n"
            "                    scope {\n"
            "                        spawn ["
            + ", ".join(f"k{i}" for i in range(13))
            + ", c0, c1, var out] {\n"
            "                            out = when (inout c0, inout c1) {\n"
            "                                c0 +%= k0 +% k12\n"
            "                                yield c0 +% c1\n"
            "                            }\n"
            "                        }\n"
            "                    }\n"
            "                    let tail = when (read c2, read c3) { yield c2 +% c3 }\n"
            "                    out +%= tail\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "    return out\n"
            "}\n"
            "fn main() -> Int with Panic {\n"
            "    var unused_set = 0\n"
            "    unused_set = 9\n"
            "    var side = 0\n"
            "    if false and bump(inout side) { print_int(999) }\n"
            "    if true or bump(inout side) { print_int(side) }\n"
            "    if safe_div_guard(0) { print_int(999) } else { print_int(11) }\n"
            "    print_int(check_slice_guard(str_slice(\"RAIN\"), 0))\n"
            "    print_int(check_slice_guard(str_slice(\"RAIN\"), 99))\n"
            "    var d = Deep { very_long_outer_field_one: DeepMid { very_long_middle_field_two: Inner { very_long_field_name_alpha_beta_gamma_delta_epsilon: 35 } } }\n"
            "    touch_deep(inout d.very_long_outer_field_one.very_long_middle_field_two.very_long_field_name_alpha_beta_gamma_delta_epsilon)\n"
            "    print_int(d.very_long_outer_field_one.very_long_middle_field_two.very_long_field_name_alpha_beta_gamma_delta_epsilon)\n"
            "    print_int(unwrap_or(run_box_list(), -1))\n"
            "    print_int(spawn_when_caps())\n"
            "    return 0\n"
            "}\n"
        )
        scr = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(sc_src)], env=env)
        want_sc = ["0", "11", "1", "0", "42", "6", "22"]
        if scr.returncode != 0 or [ln.strip() for ln in scr.stdout.strip().splitlines()] != want_sc:
            raise AssertionError(f"short_circuit_and_types failed rc={scr.returncode} out={scr.stdout!r} err={scr.stderr!r}")
        p15 = td / "defer_handle_lifo.rain"
        p15.write_text(
            "module LifoTest\nlinear struct Audit { tag: Int }\n"
            "fn flush_audit(a: take Audit) -> Unit with Stdio { let Audit { tag: _ } = a\n _ = stdio_write(read \"flushed\") }\n"
            "fn inner() -> Int { handle Stdio with MockStdio { let log = Audit { tag: 1 }\n defer flush_audit(take log)\n return 7 } }\n"
            "fn main() -> Int { handle Stdio with MockStdio { print_int(inner())\n print_int(stdio_mock_len()) }\n return 0 }\n"
        )
        r15 = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(p15)], env=env)
        if r15.returncode != 0 or [ln.strip() for ln in r15.stdout.strip().splitlines()] != ["7", "7"]:
            raise AssertionError(f"defer-in-handle LIFO failed: rc={r15.returncode} out={r15.stdout!r} err={r15.stderr!r}")
        pcs = td / "cown_struct_ok.rain"
        pcs.write_text(
            "module CownStructOk\nstruct Holder { c: Cown(Int) }\n"
            "fn use_holder(c: Cown(Int)) -> Int { let h = Holder { c: c }\n return cown_read(h.c) }\n"
            "fn main() -> Int { with cown x = 42 { print_int(use_holder(x)) }\n return 0 }\n"
        )
        rcs = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(pcs)], env=env)
        if rcs.returncode != 0 or rcs.stdout.strip() != "42":
            raise AssertionError(f"valid Cown struct field failed: rc={rcs.returncode} out={rcs.stdout!r} err={rcs.stderr!r}")

        rcn = td / "reject_cown_new_removed.rain"
        rcn.write_text("module RemovedCown\nfn bad() -> Int { let c = cown_new(1)\n return cown_read(c) }\n")
        rcnr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(rcn)], env=env)
        if rcnr.returncode == 0:
            raise AssertionError("removed cown_new unexpectedly accepted")
        rcn_diags = json.loads(rcnr.stdout).get("diagnostics", [])
        if not any(d.get("code") == "R308" and "with cown" in d.get("fix_hint", "") for d in rcn_diags):
            raise AssertionError(f"expected R308 with 'with cown' hint for cown_new, got {rcn_diags}")

        rainc = next((cache_dir / "toolchain").glob("rainc-*"))
        cc = "/usr/bin/clang" if (sys.platform == "darwin" and pathlib.Path("/usr/bin/clang").is_file()) else "clang"
        v03a_c = td / "v03a_size.c"
        ec = run_cmd([str(rainc), "emit-c", "--mode", "obj", "examples/v03a_generics_wire.rain", "-o", str(v03a_c)], env=env)
        if ec.returncode != 0:
            raise AssertionError(f"emit-c failed on v03a_generics_wire: {ec.stderr}")
        v03a_c.write_text(v03a_c.read_text() + "\n_Static_assert(sizeof(Rain_Pixel) == 4, \"Pixel compact size\");\n")
        sz_chk = subprocess.run([cc, "-std=c17", "-fsyntax-only", "-Wall", "-Wextra", "-Wno-unused-function", "-Werror", "-I", str(REPO_ROOT / "runtime"), str(v03a_c)], text=True, capture_output=True)
        if sz_chk.returncode != 0:
            raise AssertionError(f"compact struct sizeof(Rain_Pixel)==4 check failed: {sz_chk.stderr}")

        lifo_f = td / "iso_lifo_stress.rain"
        lifo_f.write_text(
            "module IsoLifoStress\n"
            "linear struct Tag { id: Int }\n"
            "fn close_tag(t: take Tag) -> Unit { let Tag { id: k } = t\n print_int(k) }\n"
            "fn deep_trap() -> Int with Panic {\n"
            "    with a = (Tag { id: 1 }) {\n"
            "        let b = Tag { id: 2 }\n"
            "        defer close_tag(take b)\n"
            "        with c = (Tag { id: 3 }) {\n"
            "            panic(55)\n"
            "        } close close_tag(take c)\n"
            "    } close close_tag(take a)\n"
            "}\n"
            "fn alloc_trap_once() -> Int {\n"
            "    let r = isolate {\n"
            "        match buf_new(256) {\n"
            "            ok(b0) => {\n"
            "                var b = b0\n"
            "                defer buf_free(take b)\n"
            "                match list_new(Int, 32) {\n"
            "                    ok(l0) => {\n"
            "                        var xs = l0\n"
            "                        defer list_free(take xs)\n"
            "                        _ = list_push(inout xs, 1)\n"
            "                        panic(33)\n"
            "                    }\n"
            "                    err(_) => { yield 0 }\n"
            "                }\n"
            "            }\n"
            "            err(_) => { yield 0 }\n"
            "        }\n"
            "    }\n"
            "    return unwrap_err_or(r, 0)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    let r = isolate { yield deep_trap() }\n"
            "    print_int(unwrap_err_or(r, 0))\n"
            "    var i = 0\n"
            "    var acc = 0\n"
            "    while i < 500 {\n"
            "        acc +%= alloc_trap_once()\n"
            "        i = i + 1\n"
            "    }\n"
            "    print_int(acc)\n"
            "    return 0\n"
            "}\n"
        )
        rlifo = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(lifo_f)], env=env)
        if rlifo.returncode != 0 or [ln.strip() for ln in rlifo.stdout.strip().splitlines()] != ["3", "2", "1", "55", "16500"]:
            raise AssertionError(f"isolate LIFO unwind / 500-trap stress failed: rc={rlifo.returncode} out={rlifo.stdout!r} err={rlifo.stderr!r}")

        iso_edge = td / "iso_rt_edges.rain"
        iso_edge.write_text(
            "module IsoRtEdges\n"
            "fn main() -> Int {\n"
            "    handle Stdio with MockStdio {\n"
            "        let r1 = isolate {\n"
            "            handle Stdio with OsStdio {\n"
            "                panic(7)\n"
            "                let dead = 1 +% 2\n"
            "                yield dead\n"
            "            }\n"
            "        }\n"
            "        let r2 = isolate {\n"
            "            if true {\n"
            "                match buf_new(64) {\n"
            "                    ok(b0) => {\n"
            "                        var b = b0\n"
            "                        defer buf_free(take b)\n"
            "                        _ = buf_push_byte(inout b, 1)\n"
            "                    }\n"
            "                    err(_) => {}\n"
            "                }\n"
            "            }\n"
            "            panic(17)\n"
            "        }\n"
            "        let m = \"hi\"\n"
            "        _ = stdio_write(read m)\n"
            "        print_int(unwrap_err_or(r1, 0) +% unwrap_err_or(r2, 0) +% stdio_mock_len())\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        )
        rie = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(iso_edge)], env=env)
        if rie.returncode != 0 or rie.stdout.strip() != "26":
            raise AssertionError(f"isolate always-panic/dead-stmt/handle-restore check failed: rc={rie.returncode} out={rie.stdout!r} err={rie.stderr!r}")
    print(f"PASS [checker + JSON diagnostics + ASan/UBSan] {len(cases) + 6}/{len(cases) + 6} safety cases")


WAL_INLINE_TESTS = {
    "examples/os_capabilities.rain",
    "examples/workloads/kv_store.rain",
    "examples/workloads/event_broker.rain",
    "examples/v03b_vopr_sim.rain",
    "examples/workloads/raft_lite.rain",
    "examples/workloads/resp_db.rain",
}


def check_inline_tests(cache_dir: pathlib.Path, only_wal: bool) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    all_tests = [
        ("examples/multi_module/vault.rain", 1),
        ("examples/multi_module/math_ops.rain", 2),
        ("examples/multi_module/app.rain", 2),
        ("examples/boc_bank.rain", 1),
        ("examples/boc_parallel.rain", 1),
        ("examples/net_effects.rain", 1),
        ("examples/os_capabilities.rain", 1),
        ("examples/ffi_demo/app.rain", 1),
        ("examples/workloads/kv_store.rain", 1),
        ("examples/workloads/http_server.rain", 1),
        ("examples/wuffs_bounds.rain", 1),
        ("examples/ergonomics_v02.rain", 1),
        ("examples/region_memory_v02.rain", 1),
        ("examples/boc_retry_or.rain", 1),
        ("examples/sim_kv_cluster.rain", 1),
        ("examples/workloads/event_broker.rain", 1),
        ("examples/v03a_generics_wire.rain", 1),
        ("examples/v03b_vopr_sim.rain", 1),
        ("examples/v03c_isolate.rain", 1),
        ("examples/workloads/raft_lite.rain", 1),
        ("examples/v04a_traits_luf.rain", 1),
        ("examples/v04b_map_set.rain", 1),
        ("examples/workloads/resp_db.rain", 1),
    ]
    selected = [
        item for item in all_tests
        if (item[0] in WAL_INLINE_TESTS) == only_wal
    ]
    passed_total = 0
    for rel, want_passed in selected:
        res = run_cmd([sys.executable, str(RAIN_CLI), "test", "--json", "--sanitize", rel], env=env)
        if only_wal:
            pathlib.Path("/tmp/rain_m41_probe.txt").unlink(missing_ok=True)
            pathlib.Path("/tmp/rain_m51_kv.wal").unlink(missing_ok=True)
            pathlib.Path("/tmp/rain_v02_broker.wal").unlink(missing_ok=True)
            pathlib.Path("/tmp/rain_v03b_vopr.wal").unlink(missing_ok=True)
            pathlib.Path("/tmp/rain_resp_db.wal").unlink(missing_ok=True)
            pathlib.Path("/tmp/rain_resp_db.tmp").unlink(missing_ok=True)
            for nid in (0, 1, 2):
                pathlib.Path(f"/tmp/rain_raft_n{nid}.wal").unlink(missing_ok=True)
        if res.returncode != 0:
            raise AssertionError(f"rain test {rel} failed: {res.stdout} {res.stderr}")
        payload = json.loads(res.stdout)
        if not payload["ok"] or payload["passed"] != want_passed or payload["failed"] != 0:
            raise AssertionError(f"unexpected test payload for {rel}: {payload}")
        passed_total += want_passed
    tag = "wal" if only_wal else "pure"
    print(f"PASS [rain test --json --sanitize {tag}] {passed_total}/{passed_total} inline tests across {len(selected)} modules")


def check_cutoff_and_encapsulation(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    with tempfile.TemporaryDirectory(prefix="rain-fail-test-") as tmpd:
        fp = pathlib.Path(tmpd) / "fail_case.rain"
        fp.write_text("module FailCase\ntest \"should fail\" {\n    expect_eq(1, 2)\n}\n")
        res = run_cmd([sys.executable, str(RAIN_CLI), "test", "--json", "--sanitize", str(fp)], env=env)
        if res.returncode == 0:
            raise AssertionError("expected failing test to exit non-zero")
        payload = json.loads(res.stdout)
        if payload["ok"] or payload["failed"] != 1 or payload["tests"][0]["code"] != 3:
            raise AssertionError(f"unexpected failing test JSON: {payload}")
    print("PASS [rain test negative] failing expect_eq reports exact line & non-zero exit")

    work = pathlib.Path(tempfile.mkdtemp(prefix="rain-cutoff-"))
    cutoff_cache = pathlib.Path(tempfile.mkdtemp(prefix="rain-cutoff-cache-"))
    try:
        for sub in ("toolchain", "runtime"):
            src_dir = cache_dir / sub
            if src_dir.is_dir():
                dst_dir = cutoff_cache / sub
                dst_dir.mkdir(parents=True, exist_ok=True)
                for item in src_dir.iterdir():
                    if item.is_file():
                        try:
                            os.link(item, dst_dir / item.name)
                        except OSError:
                            shutil.copy2(item, dst_dir / item.name)
        proj = work / "proj"
        shutil.copytree(REPO_ROOT / "examples" / "multi_module", proj)
        cenv = {"RAIN_CACHE_DIR": str(cutoff_cache), "RAIN_CACHE_STATS": "1"}
        app = proj / "app.rain"
        mops = proj / "math_ops.rain"

        r1 = run_cmd([sys.executable, str(RAIN_CLI), "run", str(app)], env=cenv)
        s1 = json.loads(r1.stderr.strip().splitlines()[-1])
        if r1.returncode != 0 or r1.stdout.strip() != "225" or s1 != {"obj_hits": 0, "obj_misses": 3, "modules": 3}:
            raise AssertionError(f"cold multi-module build mismatch: out={r1.stdout!r} stats={s1}")

        r2 = run_cmd([sys.executable, str(RAIN_CLI), "run", str(app)], env=cenv)
        s2 = json.loads(r2.stderr.strip().splitlines()[-1])
        if r2.returncode != 0 or s2 != {"obj_hits": 3, "obj_misses": 0, "modules": 3}:
            raise AssertionError(f"warm multi-module build mismatch: stats={s2}")

        mops.write_text(mops.read_text().replace("return 3", "return 4"))
        r3 = run_cmd([sys.executable, str(RAIN_CLI), "run", str(app)], env=cenv)
        s3 = json.loads(r3.stderr.strip().splitlines()[-1])
        if r3.returncode != 0 or r3.stdout.strip() != "235" or s3 != {"obj_hits": 2, "obj_misses": 1, "modules": 3}:
            raise AssertionError(f"interface-hash cutoff failed on body edit: out={r3.stdout!r} stats={s3}")

        mops.write_text(mops.read_text() + "\npub fn bonus() -> Int {\n    return 1\n}\n")
        r4 = run_cmd([sys.executable, str(RAIN_CLI), "run", str(app)], env=cenv)
        s4 = json.loads(r4.stderr.strip().splitlines()[-1])
        if r4.returncode != 0 or s4 != {"obj_hits": 1, "obj_misses": 2, "modules": 3}:
            raise AssertionError(f"interface invalidation failed on pub signature change: stats={s4}")

        for name, bad_code, want_code in [
            ("private_fn", "module Bad\nimport Vault\nfn main() -> Int { _ = Vault.calc_fee(100)\n return 0 }\n", "R402"),
            ("foreign_linear_ctor", "module Bad\nimport Vault\nfn main() -> Int { let t = VaultToken { id: 1, amount: 10 }\n Vault.revoke(take t)\n return 0 }\n", "R403"),
            ("foreign_linear_unpack", "module Bad\nimport Vault\nfn main() -> Int { let t = Vault.mint(1, 10)\n let VaultToken { id: _, amount: _ } = t\n return 0 }\n", "R403"),
        ]:
            bp = proj / f"{name}.rain"
            bp.write_text(bad_code)
            br = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", "--sanitize", str(bp)], env=env)
            bpayload = json.loads(br.stdout)
            codes = [d["code"] for d in bpayload.get("diagnostics", [])]
            if br.returncode == 0 or want_code not in codes:
                raise AssertionError(f"cross-module case {name} expected {want_code}, got {bpayload}")

        defs_m = proj / "defs_const.rain"
        defs_m.write_text(
            "module DefsConst\n"
            "pub const PORT: Int = 8080\n"
            "pub const MIN_I64: Int = 1 << 63\n"
            "pub const ENABLED: Bool = true\n"
            "pub const TAG_BYTES: Bytes = \"v02\"\n"
            "pub const TAG_SLICE: Slice(static) = str_slice(\"SL\")\n"
            "pub value struct TwoS[r1, r2] { a: Slice(r1), b: Slice(r2) }\n"
        )
        use_m = proj / "use_const.rain"
        use_m.write_text(
            "module UseConst\n"
            "import DefsConst // comment on import line\n"
            "fn main() -> Int {\n"
            "    print_int(PORT)\n"
            "    if ENABLED { print_int(1) } else { print_int(0) }\n"
            "    if MIN_I64 < 0 { print_int(1) } else { print_int(0) }\n"
            "    print_int(bytes_len(read TAG_BYTES))\n"
            "    print_int(slice_len(TAG_SLICE))\n"
            "    return 0\n"
            "}\n"
        )
        rcm = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(use_m)], env=env)
        if rcm.returncode != 0 or [ln.strip() for ln in rcm.stdout.strip().splitlines()] != ["8080", "1", "1", "3", "2"]:
            raise AssertionError(f"cross-module pub const export failed: out={rcm.stdout!r} err={rcm.stderr!r}")
        print("PASS [interface-hash cutoff & module encapsulation] body edit 2/3 hits, iface edit 1/3 hit, R402/R403 enforced")
    finally:
        shutil.rmtree(work, ignore_errors=True)
        shutil.rmtree(cutoff_cache, ignore_errors=True)


def check_boc_multithread_tsan(cache_dir: pathlib.Path, only_wal: bool) -> None:
    cc = "/usr/bin/clang" if (sys.platform == "darwin" and pathlib.Path("/usr/bin/clang").is_file()) else "clang"
    rainc = next((cache_dir / "toolchain").glob("rainc-*"))
    sys.path.insert(0, str(RAIN_CLI.parent))
    import rain
    inc_flags, tsan_rt = rain.runtime_compile_args(cache_dir, tsan=True)
    _, san_rt = rain.runtime_compile_args(cache_dir, sanitize=True)
    with tempfile.TemporaryDirectory(prefix="rain-boc-tsan-") as tmpd:
        td = pathlib.Path(tmpd)
        if only_wal:
            single_workloads = [
                ("examples/workloads/kv_store.rain", ["4000", "4000", "4"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "kv_store_tsan"),
                ("examples/workloads/event_broker.rain", ["6607"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "event_broker_tsan"),
                ("examples/v03b_vopr_sim.rain", ["611"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "v03b_vopr_sim_tsan"),
                ("examples/workloads/raft_lite.rain", ["1616"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "raft_lite_tsan"),
            ]
            multi_workloads = [("resp_db", "1111"), ("telemetry_node", "2225")]
        else:
            single_workloads = [
                ("examples/boc_bank.rain", ["1000", "1000", "1000", "3000"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "boc_TSan"),
                ("examples/boc_bank.rain", ["1000", "1000", "1000", "3000"], ["-O1", "-fsanitize=address,undefined", "-pthread"], san_rt, "boc_ASan"),
                ("examples/boc_parallel.rain", ["6000", "3000"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "boc_parallel_tsan"),
                ("examples/workloads/http_server.rain", ["4", "200", "200", "200", "404", "4", "3", "1", "350"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "http_server_tsan"),
                ("examples/region_memory_v02.rain", ["155", "648", "48"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "region_memory_tsan"),
                ("examples/boc_retry_or.rain", ["2422"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "boc_retry_or_tsan"),
                ("examples/sim_kv_cluster.rain", ["1020"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "sim_kv_cluster_tsan"),
                ("examples/v03c_isolate.rain", ["505"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "v03c_isolate_tsan"),
                ("examples/v07a_mn_fibers.rain", ["220"], ["-O1", "-fsanitize=thread", "-pthread"], tsan_rt, "v07a_mn_fibers_tsan"),
            ]
            multi_workloads = [("http_gateway", "1300")]

        def compile_single(item: Tuple[str, List[str], List[str], pathlib.Path, str]) -> Tuple[str, List[str], pathlib.Path]:
            wrel, wwant, wflags, wrt, wname = item
            wc = td / f"{wname}.c"
            wbin = td / wname
            we = run_cmd([str(rainc), "emit-c", "--mode", "bin", wrel, "-o", str(wc)])
            if we.returncode != 0:
                raise AssertionError(f"emit-c {wrel} failed: {we.stderr}")
            wcr = subprocess.run(
                [cc, "-std=c17", "-ffp-contract=off", *wflags, *inc_flags, str(wc), str(wrt), "-o", str(wbin), "-lm"],
                text=True, capture_output=True,
            )
            if wcr.returncode != 0:
                raise AssertionError(f"compile {wname} failed: {wcr.stderr}")
            return wname, wwant, wbin

        def compile_multi(item: Tuple[str, str]) -> Tuple[str, List[str], pathlib.Path]:
            name, expected = item
            source = (REPO_ROOT / "examples" / "workloads" / f"{name}.rain").resolve()
            order, deps = rain.collect_module_order(source)
            interfaces = {}
            compiled = []
            for idx, module in enumerate(order):
                iface_args = [arg for d in deps[module] for arg in ("-I", interfaces[d])]
                if module != source:
                    iface = str(td / f"{name}_{idx}.raini")
                    subprocess.run([rainc, "iface", *iface_args, module, "-o", iface], check=True)
                    interfaces[module] = iface
                c_file = td / f"{name}_{idx}.c"
                mode = "bin" if module == source else "obj"
                subprocess.run([rainc, "emit-c", "--mode", mode, *iface_args, module,
                                "-o", c_file], check=True)
                compiled.append(c_file)
            exe = td / f"{name}_tsan"
            subprocess.run([cc, "-std=c17", "-O1", "-ffp-contract=off", "-fsanitize=thread",
                            "-pthread", *inc_flags, *compiled, str(tsan_rt), "-o", exe, "-lm"], check=True)
            return name, [expected], exe

        with ThreadPoolExecutor(max_workers=4) as tpool:
            sfuts = [tpool.submit(compile_single, it) for it in single_workloads]
            mfuts = [tpool.submit(compile_multi, it) for it in multi_workloads]
            built = [f.result() for f in sfuts] + [f.result() for f in mfuts]

        for wname, wwant, wbin in built:
            wrr = subprocess.run([str(wbin)], text=True, capture_output=True, timeout=30)
            if only_wal:
                pathlib.Path("/tmp/rain_m51_kv.wal").unlink(missing_ok=True)
                pathlib.Path("/tmp/rain_v02_broker.wal").unlink(missing_ok=True)
                pathlib.Path("/tmp/rain_v03b_vopr.wal").unlink(missing_ok=True)
                pathlib.Path("/tmp/rain_resp_db.wal").unlink(missing_ok=True)
                pathlib.Path("/tmp/rain_resp_db.tmp").unlink(missing_ok=True)
                for nid in (0, 1, 2):
                    pathlib.Path(f"/tmp/rain_raft_n{nid}.wal").unlink(missing_ok=True)
            if wrr.returncode != 0 or [ln.strip() for ln in wrr.stdout.strip().splitlines() if ln.strip()] != wwant:
                raise AssertionError(f"{wname} failed rc={wrr.returncode} out={wrr.stdout!r} err={wrr.stderr!r}")
    tag = "WAL workloads" if only_wal else "pure workloads"
    print(f"PASS [TSan + ASan/UBSan {tag}] {len(built)}/{len(built)} threaded workloads: 0 deadlocks, 0 races")


def check_ffi_security_gates(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir)}
    with tempfile.TemporaryDirectory(prefix="rain-ffi-sec-") as tmpd:
        td = pathlib.Path(tmpd)
        proj = td / "ffi_demo"
        shutil.copytree(REPO_ROOT / "examples" / "ffi_demo", proj)
        app = proj / "app.rain"
        c_src = proj / "native_codec.c"
        manifest = proj / "rain.ffi.json"

        orig_c = c_src.read_text()
        c_src.write_text(orig_c + "\n")
        tamper = run_cmd([sys.executable, str(RAIN_CLI), "build", str(app)], env=env)
        if tamper.returncode == 0 or "FFI SHA-256 mismatch" not in tamper.stderr:
            raise AssertionError(f"expected SHA-256 tamper rejection, got rc={tamper.returncode} err={tamper.stderr!r}")
        c_src.write_text(orig_c)

        orig_app = app.read_text()
        app.write_text(orig_app.replace(
            "extern fn rain_native_popcount(x: Int) -> Int with Ffi",
            "extern fn rain_native_popcount(x: Int) -> Int with Ffi\nextern fn rain_unlisted_fn(x: Int) -> Int with Ffi",
        ))
        unlisted = run_cmd([sys.executable, str(RAIN_CLI), "build", str(app)], env=env)
        if unlisted.returncode == 0 or "not audited/pinned" not in unlisted.stderr:
            raise AssertionError(f"expected unlisted FFI symbol rejection, got rc={unlisted.returncode} err={unlisted.stderr!r}")
        app.write_text(orig_app)

        manifest.unlink()
        missing = run_cmd([sys.executable, str(RAIN_CLI), "build", str(app)], env=env)
        if missing.returncode == 0 or "require a SHA-256-pinned" not in missing.stderr:
            raise AssertionError(f"expected missing manifest rejection, got rc={missing.returncode} err={missing.stderr!r}")
    print("PASS [M4.2 audited FFI security gates] SHA-256 tamper, unlisted symbol, and missing manifest rejected")


def check_agent_tooling(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir)}
    with tempfile.TemporaryDirectory(prefix="rain-m43-tools-") as tmpd:
        td = pathlib.Path(tmpd)
        shutil.copytree(REPO_ROOT / "examples", td / "examples")
        all_examples = sorted((REPO_ROOT / "examples").rglob("*.rain"))
        for ex in all_examples:
            r1 = run_cmd([sys.executable, str(RAIN_CLI), "format", str(ex)], env=env)
            if r1.returncode != 0:
                raise AssertionError(f"rain format failed on {ex}: {r1.stderr}")
            tmp_f = td / ex.relative_to(REPO_ROOT)
            tmp_f.write_text(r1.stdout)
            r2 = run_cmd([sys.executable, str(RAIN_CLI), "format", "--check", str(tmp_f)], env=env)
            if r2.returncode != 0:
                raise AssertionError(f"rain format not idempotent on {ex}")
            if ex.parent == REPO_ROOT / "examples":
                chk = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(tmp_f)], env=env)
                if chk.returncode != 0 or not json.loads(chk.stdout).get("ok"):
                    raise AssertionError(f"formatted {ex} failed rain check: {chk.stdout}")
        ll_fmt = run_cmd([sys.executable, str(RAIN_CLI), "format", "examples/linear_ledger.rain"], env=env).stdout
        wb_fmt = run_cmd([sys.executable, str(RAIN_CLI), "format", "examples/wuffs_bounds.rain"], env=env).stdout
        if "a * b + a - b" not in wb_fmt or "xs[n - 1]" not in wb_fmt or "unwrap_or(a1, -1)" not in ll_fmt:
            raise AssertionError("binary/unary minus spacing regression in rain format")

        ugly = td / "ugly.rain"
        ugly.write_text("module   Demo\nstruct  Point{x:Int,y:Int}\nfn   add(a:Int,b:Int)->Int{let s=a+b\nreturn   s}\n")
        chk_ugly = run_cmd([sys.executable, str(RAIN_CLI), "format", "--check", str(ugly)], env=env)
        if chk_ugly.returncode == 0:
            raise AssertionError("expected --check to exit non-zero on unformatted file")
        wr = run_cmd([sys.executable, str(RAIN_CLI), "format", "--write", str(ugly)], env=env)
        if wr.returncode != 0:
            raise AssertionError(f"format --write failed: {wr.stderr}")
        want_clean = "module Demo\n\nstruct Point {\n    x: Int,\n    y: Int\n}\n\nfn add(a: Int, b: Int) -> Int {\n    let s = a + b\n    return s\n}\n"
        if ugly.read_text() != want_clean:
            raise AssertionError(f"unexpected formatted output:\n{ugly.read_text()!r}")
        chk_clean = run_cmd([sys.executable, str(RAIN_CLI), "format", "--check", str(ugly)], env=env)
        if chk_clean.returncode != 0:
            raise AssertionError("expected --check to pass after --write")

        bad_cmt = td / "bad_cmt.rain"
        bad_cmt.write_text(
            "module C\n// header comment\nconst MAX_VAL: Int = 9\nfn f(x: Int) -> Int {\n    if x == 0 {\n        return 0\n    } else if x == MAX_VAL {\n        let y = 1  // keep me\n        return y\n    }\n    return 2\n}\n"
        )
        fmt_cmt = run_cmd([sys.executable, str(RAIN_CLI), "format", str(bad_cmt)], env=env)
        if fmt_cmt.returncode != 0:
            raise AssertionError("expected rain format to accept '//' comment by default")
        if "// header comment" not in fmt_cmt.stdout or "// keep me" not in fmt_cmt.stdout:
            raise AssertionError(f"rain format erased '//' comments:\n{fmt_cmt.stdout!r}")
        if "} else if x == MAX_VAL {\n        let y = 1" not in fmt_cmt.stdout:
            raise AssertionError(f"rain format collapsed else-if UPPER block:\n{fmt_cmt.stdout!r}")
        bad_cmt.write_text(fmt_cmt.stdout)
        if run_cmd([sys.executable, str(RAIN_CLI), "format", "--check", str(bad_cmt)], env=env).returncode != 0:
            raise AssertionError("rain format with comments is not idempotent")
        if run_cmd([sys.executable, str(RAIN_CLI), "format", "--forbid-comments", str(bad_cmt)], env=env).returncode == 0:
            raise AssertionError("expected rain format --forbid-comments to reject '//' comment")

        old_f = td / "old.rain"
        new_f = td / "new.rain"
        old_f.write_text(
            "module Api\npub struct Token { id: Int }\npub enum Mode { Fast, Safe }\npub const VER: Int = 1\npub fn calc(x: Int) -> Int { return x +% 1 }\nfn helper(x: Int) -> Int { return x }\n"
        )
        same_f = td / "same.rain"
        same_f.write_text(
            "module Api\n// pub fn fake_in_comment() -> Int with Ffi\npub struct Token { id: Int }\npub enum Mode { Fast, Safe }\npub const VER: Int = 1\npub fn calc(x: Int) -> Int { return x +% 2 }\nfn helper(x: Int) -> Int { return x }\n"
        )
        new_f.write_text(
            "module Api\nextern fn raw_hash(x: Int) -> Int with Ffi\npub enum Mode { Fast }\npub const VER: Int = 2\npub fn calc(x: Int) -> Int with Net { return x +% 1 }\npub fn added() -> Int { return 0 }\nfn helper(x: Int) -> Int with Files { return x }\n"
        )
        d_same = json.loads(run_cmd([sys.executable, str(RAIN_CLI), "diff", "--json", str(old_f), str(same_f)], env=env).stdout)
        if d_same["breaking"] or d_same["capability_escalation"]:
            raise AssertionError(f"body/comment-only edit should not be breaking/escalation: {d_same}")
        d_esc = json.loads(run_cmd([sys.executable, str(RAIN_CLI), "diff", "--json", str(old_f), str(new_f)], env=env).stdout)
        if (
            not d_esc["breaking"]
            or not d_esc["capability_escalation"]
            or d_esc["pub_structs"]["removed"] != ["Token"]
            or d_esc["pub_enums"]["changed"] != ["Mode"]
            or d_esc["pub_consts"]["changed"] != ["VER"]
            or d_esc["pub_fns"]["added"] != ["added"]
            or d_esc["ffi_externs"]["added"] != ["raw_hash"]
            or len(d_esc["effect_deltas"]) != 3
        ):
            raise AssertionError(f"unexpected semantic diff report: {d_esc}")

        reqs = [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}},
            {"jsonrpc": "2.0", "method": "notifications/initialized"},
            {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
            {"jsonrpc": "2.0", "id": 3, "method": "tools/call", "params": {"name": "rain_check", "arguments": {"path": "examples/ffi_demo/app.rain"}}},
            {"jsonrpc": "2.0", "id": 4, "method": "tools/call", "params": {"name": "rain_test", "arguments": {"path": "examples/os_capabilities.rain"}}},
            {"jsonrpc": "2.0", "id": 5, "method": "tools/call", "params": {"name": "rain_diff", "arguments": {"old_path": str(old_f), "new_path": str(new_f)}}},
            {"jsonrpc": "2.0", "id": 6, "method": "tools/call", "params": {"name": "rain_format", "arguments": {"path": str(ugly)}}},
            {"jsonrpc": "2.0", "id": 7, "method": "tools/call", "params": {"name": "rain_sim", "arguments": {"path": "examples/sim_kv_cluster.rain", "seeds": 5, "faults": "net,files,clock,oom,sched"}}},
        ]
        stdin_blob = "\n".join(json.dumps(r) for r in reqs) + "\n"
        merged_env = os.environ.copy()
        merged_env.update(env)
        mcp = subprocess.run(
            [sys.executable, str(RAIN_CLI), "mcp"],
            cwd=REPO_ROOT,
            input=stdin_blob,
            text=True,
            capture_output=True,
            env=merged_env,
            timeout=30,
        )
        if mcp.returncode != 0:
            raise AssertionError(f"rain mcp failed rc={mcp.returncode} err={mcp.stderr}")
        resps = [json.loads(ln) for ln in mcp.stdout.strip().splitlines() if ln.strip()]
        if [r["id"] for r in resps] != [1, 2, 3, 4, 5, 6, 7]:
            raise AssertionError(f"unexpected MCP response ids: {resps}")
        tool_names = [t["name"] for t in resps[1]["result"]["tools"]]
        if tool_names != [
            "rain_check",
            "rain_doc",
            "rain_inspect",
            "rain_test",
            "rain_sim",
            "rain_diff",
            "rain_format",
            "rain_audit",
        ]:
            raise AssertionError(f"unexpected MCP tool list: {tool_names}")
        chk_res = json.loads(resps[2]["result"]["content"][0]["text"])
        tst_res = json.loads(resps[3]["result"]["content"][0]["text"])
        dif_res = json.loads(resps[4]["result"]["content"][0]["text"])
        fmt_res = json.loads(resps[5]["result"]["content"][0]["text"])
        sim_res = json.loads(resps[6]["result"]["content"][0]["text"])
        if not chk_res["ok"] or not tst_res["ok"] or tst_res["passed"] != 1 or not dif_res["capability_escalation"] or fmt_res["changed"] or not sim_res["ok"] or sim_res["passed"] != 5:
            raise AssertionError(f"unexpected MCP tool call payloads: {chk_res} {tst_res} {dif_res} {fmt_res} {sim_res}")
    print(f"PASS [M4.3 agent tooling] rain format ({len(all_examples)} examples idempotent), rain diff, rain mcp (5 live JSON-RPC tools)")


def check_deterministic_sim(cache_dir: pathlib.Path, tier: str = "full") -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir)}
    r1 = run_cmd(
        [sys.executable, str(RAIN_CLI), "sim", "--seeds", "100", "--faults", "net,files,clock,oom,sched", "--rate", "25", "--sanitize", "--json", "examples/sim_kv_cluster.rain"],
        env=env,
    )
    if r1.returncode != 0:
        raise AssertionError(f"sim_kv_cluster failed: {r1.stdout} {r1.stderr}")
    p1 = json.loads(r1.stdout)
    if not p1["ok"] or p1["passed"] != 100 or p1["faults_injected"] < 50:
        raise AssertionError(f"unexpected sim_kv_cluster report: {p1}")

    r_brk = run_cmd(
        [sys.executable, str(RAIN_CLI), "sim", "--seeds", "250", "--faults", "net,files,clock,oom,sched", "--rate", "20", "--sanitize", "--json", "examples/workloads/event_broker.rain"],
        env=env,
    )
    if r_brk.returncode != 0:
        raise AssertionError(f"sim event_broker failed: {r_brk.stdout} {r_brk.stderr}")
    p_brk = json.loads(r_brk.stdout)
    if not p_brk["ok"] or p_brk["passed"] != 250 or p_brk["faults_injected"] < 200:
        raise AssertionError(f"unexpected sim event_broker report: {p_brk}")

    for wrel, flt in [
        ("examples/workloads/kv_store.rain", "sched,clock"),
        ("examples/boc_retry_or.rain", "sched"),
    ]:
        rw = run_cmd(
            [sys.executable, str(RAIN_CLI), "sim", "--seeds", "25", "--faults", flt, "--sanitize", "--json", wrel],
            env=env,
        )
        pw = json.loads(rw.stdout)
        if rw.returncode != 0 or not pw["ok"] or pw["passed"] != 25:
            raise AssertionError(f"rain sim failed on {wrel}: {pw}")

    with tempfile.TemporaryDirectory(prefix="rain-sim-shrink-") as tmpd:
        buggy = pathlib.Path(tmpd) / "fragile_wal.rain"
        buggy.write_text(
            "module FragileWal\n"
            "fn write_once(p: read Bytes, d: read Bytes) -> Result(Int, Int) with Files, Net {\n"
            "    _ = net_loopback_roundtrip(read d)\n"
            "    _ = file_write(read p, read d)\n"
            "    _ = try file_write(read p, read d)\n"
            "    return ok(1)\n"
            "}\n"
            "test \"fragile write fails on injected file fault\" {\n"
            "    let p = \"/sim/f.wal\"\n"
            "    let d = \"REC\"\n"
            "    handle Files with MockFiles {\n"
            "        handle Net with MockNet {\n"
            "            expect_eq(try write_once(read p, read d), 1)\n"
            "        }\n"
            "    }\n"
            "}\n"
        )
        fb = run_cmd(
            [sys.executable, str(RAIN_CLI), "sim", "--seeds", "50", "--faults", "files,net", "--rate", "40", "--shrink", "--sanitize", "--json", str(buggy)],
            env=env,
        )
        pb = json.loads(fb.stdout)
        if fb.returncode == 0 or pb["ok"] or pb["shrunk"] is None or pb["shrunk"]["minimal_fault_count"] != 1:
            raise AssertionError(f"expected sim to find & shrink to 1 fault: {pb}")
        seed_hex = pb["shrunk"]["seed"]
        min_mask = pb["shrunk"]["minimal_mask"]
        rep = run_cmd(
            [sys.executable, str(RAIN_CLI), "sim", "--seed", seed_hex, "--mask", min_mask, "--faults", "files,net", "--sanitize", "--json", str(buggy)],
            env=env,
        )
        prep = json.loads(rep.stdout)
        if rep.returncode == 0 or prep["ok"] or prep["first_failure"]["mask"] != min_mask:
            raise AssertionError(f"exact seed+mask replay did not reproduce deterministically: {prep}")
        clean = run_cmd(
            [sys.executable, str(RAIN_CLI), "sim", "--seed", seed_hex, "--mask", "0x0", "--faults", "files,net", "--sanitize", "--json", str(buggy)],
            env=env,
        )
        if clean.returncode != 0 or not json.loads(clean.stdout)["ok"]:
            raise AssertionError(f"expected zero-fault mask to pass: {clean.stdout}")

        bin_sim = pathlib.Path(tmpd) / "bin_only_sim.rain"
        bin_sim.write_text(
            "module BinOnlySim\n"
            "fn main() -> Int {\n"
            "    handle Files with MockFiles {\n"
            "        handle Clock with OsClock {\n"
            "            let p = \"/sim/b.txt\"\n"
            "            let d = \"ok\"\n"
            "            _ = file_write(read p, read d)\n"
            "            let t = clock_now_ms()\n"
            "            print_int(t)\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        )
        bs_unmasked = json.loads(
            run_cmd([sys.executable, str(RAIN_CLI), "sim", "--seed", "0x1234", "--rate", "0", "--faults", "files", "--json", str(bin_sim)], env=env).stdout
        )
        bs_masked = json.loads(
            run_cmd([sys.executable, str(RAIN_CLI), "sim", "--seed", "0x1234", "--mask", "0x0", "--faults", "files", "--json", str(bin_sim)], env=env).stdout
        )
        if bs_unmasked["mode"] != "bin" or not bs_masked["ok"] or bs_unmasked["events_observed"] < 1:
            raise AssertionError(f"expected auto bin mode with >=1 event: {bs_unmasked} {bs_masked}")
        if str(REPO_ROOT / "tools") not in sys.path:
            sys.path.insert(0, str(REPO_ROOT / "tools"))
        from rain import build_rain_target, ensure_rainc
        b_exe = build_rain_target(ensure_rainc(cache_dir, False), cache_dir, bin_sim, "bin", False, False, sim=True)
        r_u = subprocess.run([str(b_exe)], text=True, capture_output=True, env={**os.environ, "RAIN_SIM_SEED": "0x1234", "RAIN_SIM_FAULTS": "files", "RAIN_SIM_RATE": "0"})
        r_m = subprocess.run([str(b_exe)], text=True, capture_output=True, env={**os.environ, "RAIN_SIM_SEED": "0x1234", "RAIN_SIM_FAULTS": "files", "RAIN_SIM_FAULT_MASK": "0x0"})
        if r_u.stdout.strip() != r_m.stdout.strip() or not r_u.stdout.strip():
            raise AssertionError(f"PRNG clock diverged under --mask: unmasked={r_u.stdout!r} masked={r_m.stdout!r}")

        deep_ev = pathlib.Path(tmpd) / "deep_event_75.rain"
        deep_ev.write_text(
            "module DeepEvent75\n"
            "fn run_many() -> Result(Int, Int) with Files {\n"
            "    let p = \"/sim/d.txt\"\n"
            "    let d = \"x\"\n"
            "    var i = 0\n"
            "    while i < 75 {\n"
            "        _ = file_write(read p, read d)\n"
            "        i = i + 1\n"
            "    }\n"
            "    _ = try file_write(read p, read d)\n"
            "    return ok(1)\n"
            "}\n"
            "test \"fault past event 64 shrinks and replays\" {\n"
            "    handle Files with MockFiles {\n"
            "        expect_eq(try run_many(), 1)\n"
            "    }\n"
            "}\n"
        )
        fd75 = json.loads(
            run_cmd([sys.executable, str(RAIN_CLI), "sim", "--seeds", "50", "--faults", "files", "--rate", "50", "--shrink", "--json", str(deep_ev)], env=env).stdout
        )
        if fd75["ok"] or fd75["shrunk"] is None or fd75["shrunk"]["minimal_fault_count"] != 1:
            raise AssertionError(f"expected >64-event fault to shrink to 1 fault: {fd75}")
        rep75 = json.loads(
            run_cmd(
                [sys.executable, str(RAIN_CLI), "sim", "--seed", fd75["shrunk"]["seed"], "--mask", fd75["shrunk"]["minimal_mask"], "--faults", "files", "--json", str(deep_ev)],
                env=env,
            ).stdout
        )
        if rep75["ok"] or rep75["first_failure"]["mask"] != fd75["shrunk"]["minimal_mask"]:
            raise AssertionError(f"expected >64-event replay to reproduce failure: {rep75}")

        r_v03b = run_cmd(
            [sys.executable, str(RAIN_CLI), "sim", "--seeds", "50", "--faults", "net,files,clock,oom,sched,crash", "--rate", "25", "--sanitize", "--json", "examples/v03b_vopr_sim.rain"],
            env=env,
        )
        p_v03b = json.loads(r_v03b.stdout)
        if r_v03b.returncode != 0 or not p_v03b["ok"] or p_v03b["passed"] != 50 or p_v03b["faults_injected"] < 50:
            raise AssertionError(f"v03b_vopr_sim failed: {p_v03b}")

        det_f = pathlib.Path(tmpd) / "det_sched.rain"
        det_f.write_text(
            "module DetSched\n"
            "fn main() -> Int {\n"
            "    with cown acc = 0 {\n"
            "        scope {\n"
            "            spawn [acc] {\n"
            "                var i = 0\n"
            "                while i < 6 {\n"
            "                    when (inout acc) { acc = acc *% 31 +% 1 }\n"
            "                    sim_yield()\n"
            "                    i = i + 1\n"
            "                }\n"
            "            }\n"
            "            spawn [acc] {\n"
            "                var i = 0\n"
            "                while i < 6 {\n"
            "                    when (inout acc) { acc = acc *% 31 +% 2 }\n"
            "                    sim_yield()\n"
            "                    i = i + 1\n"
            "                }\n"
            "            }\n"
            "            spawn [acc] {\n"
            "                var i = 0\n"
            "                while i < 6 {\n"
            "                    when (inout acc) { acc = acc *% 31 +% 3 }\n"
            "                    sim_yield()\n"
            "                    i = i + 1\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "        let fin = when (read acc) { yield acc }\n"
            "        print_int(fin)\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        )
        det_exe = build_rain_target(ensure_rainc(cache_dir, True), cache_dir, det_f, "bin", False, True, sim=True)
        d_run1 = subprocess.run([str(det_exe)], text=True, capture_output=True, env={**os.environ, "RAIN_SIM_SEED": "0xA1B2C3", "RAIN_SIM_FAULTS": "sched", "RAIN_SIM_RATE": "0"}, timeout=10)
        d_run2 = subprocess.run([str(det_exe)], text=True, capture_output=True, env={**os.environ, "RAIN_SIM_SEED": "0xA1B2C3", "RAIN_SIM_FAULTS": "sched", "RAIN_SIM_RATE": "0"}, timeout=10)
        if d_run1.returncode != 0 or d_run1.stdout != d_run2.stdout or not d_run1.stdout.strip():
            raise AssertionError(f"VOPR single-token schedule not bit-for-bit reproducible: {d_run1.stdout!r} vs {d_run2.stdout!r}")
        distinct_traces = set()
        for sv in range(1, 17):
            dr = subprocess.run([str(det_exe)], text=True, capture_output=True, env={**os.environ, "RAIN_SIM_SEED": hex(sv), "RAIN_SIM_FAULTS": "sched", "RAIN_SIM_RATE": "0"}, timeout=10)
            distinct_traces.add(dr.stdout.strip())
        if len(distinct_traces) < 4:
            raise AssertionError(f"expected VOPR scheduler to explore diverse interleavings across seeds, got {distinct_traces}")

        dl_f = pathlib.Path(tmpd) / "deadlock_retry.rain"
        dl_f.write_text(
            "module DeadlockRetry\n"
            "fn main() -> Int {\n"
            "    with cown a = 0 {\n"
            "        with cown b = 0 {\n"
            "            scope {\n"
            "                spawn [a, b] {\n"
            "                    when (read a) { if a == 0 { retry } }\n"
            "                    when (inout b) { b = 1 }\n"
            "                }\n"
            "                spawn [a, b] {\n"
            "                    when (read b) { if b == 0 { retry } }\n"
            "                    when (inout a) { a = 1 }\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        )
        dl_res = run_cmd([sys.executable, str(RAIN_CLI), "sim", "--seed", "0x1", "--faults", "sched", "--rate", "0", "--json", str(dl_f)], env=env)
        dl_pay = json.loads(dl_res.stdout)
        if dl_res.returncode == 0 or dl_pay["ok"] or not dl_pay["first_failure"]["deadlock"] or dl_pay["first_failure"]["rc"] != 99:
            raise AssertionError(f"expected instant deterministic deadlock detection (rc=99, deadlock=true): {dl_pay}")

        part_f = pathlib.Path(tmpd) / "tcp_partition.rain"
        part_f.write_text(
            "module TcpPartition\n"
            "value struct Gate { ready: Int, step: Int }\n"
            "fn node_a(g: Cown(Gate)) -> Result(Int, Int) with Net {\n"
            "    let l = try tcp_listen(9101)\n"
            "    defer tcp_close_listener(take l)\n"
            "    when (inout g) { g.ready +%= 1 }\n"
            "    when (read g) { if g.ready < 2 { retry } }\n"
            "    sim_net_partition(9101, 9102)\n"
            "    match tcp_connect_local(9102) {\n"
            "        ok(s) => { tcp_close_stream(take s)\n return err(1) }\n"
            "        err(ec) => { if ec != 11 { return err(ec) } }\n"
            "    }\n"
            "    when (inout g) { g.step = 1 }\n"
            "    let acc = try tcp_accept(read l)\n"
            "    defer tcp_close_stream(take acc)\n"
            "    let req = try tcp_recv(read acc)\n"
            "    let okm = \"Y\"\n"
            "    if is_ok(tcp_send(read acc, read okm)) { return err(2) }\n"
            "    sim_net_heal()\n"
            "    _ = try tcp_send(read acc, read okm)\n"
            "    let c2 = try tcp_connect_local(9102)\n"
            "    defer tcp_close_stream(take c2)\n"
            "    let ping = \"P\"\n"
            "    _ = try tcp_send(read c2, read ping)\n"
            "    return ok(bytes_len(read req))\n"
            "}\n"
            "fn node_b(g: Cown(Gate)) -> Result(Int, Int) with Net {\n"
            "    let l = try tcp_listen(9102)\n"
            "    defer tcp_close_listener(take l)\n"
            "    when (inout g) { g.ready +%= 1 }\n"
            "    when (read g) { if g.step < 1 { retry } }\n"
            "    let c1 = try tcp_connect_local(9101)\n"
            "    defer tcp_close_stream(take c1)\n"
            "    let hi = \"HI\"\n"
            "    _ = try tcp_send(read c1, read hi)\n"
            "    let rep = try tcp_recv(read c1)\n"
            "    let acc2 = try tcp_accept(read l)\n"
            "    defer tcp_close_stream(take acc2)\n"
            "    let p2 = try tcp_recv(read acc2)\n"
            "    return ok(bytes_len(read rep) +% bytes_len(read p2))\n"
            "}\n"
            "test \"asymmetric TCP partition blocks A->B while B->A works, heal restores A->B\" {\n"
            "    with cown g = (Gate { ready: 0, step: 0 }) {\n"
            "        var ra = 0\n"
            "        var rb = 0\n"
            "        handle Net with Blocking {\n"
            "            scope {\n"
            "                spawn [g, var ra] { ra = unwrap_or(node_a(g), -1) }\n"
            "                spawn [g, var rb] { rb = unwrap_or(node_b(g), -1) }\n"
            "            }\n"
            "        }\n"
            "        expect_eq(ra, 2)\n"
            "        expect_eq(rb, 2)\n"
            "    }\n"
            "}\n"
        )
        part_res = run_cmd([sys.executable, str(RAIN_CLI), "sim", "--seeds", "10", "--faults", "sched", "--rate", "0", "--sanitize", "--json", str(part_f)], env=env)
        if part_res.returncode != 0 or not json.loads(part_res.stdout)["ok"]:
            raise AssertionError(f"TCP asymmetric partition/heal test failed: {part_res.stdout} {part_res.stderr}")

        wal_f = pathlib.Path(tmpd) / "wal_torn.rain"
        wal_f.write_text(
            "module WalTorn\n"
            "fn main() -> Int {\n"
            "    let p = \"/sim/torn.wal\"\n"
            "    let d1 = \"SYNC1234\"\n"
            "    let d2 = \"SYNC1234_UNSYNCED_RECORD_99\"\n"
            "    handle Files with OsFiles {\n"
            "        _ = file_write(read p, read d1)\n"
            "        _ = file_sync(read p)\n"
            "        _ = file_write(read p, read d2)\n"
            "        sim_crash_recover()\n"
            "        match file_read(read p) {\n"
            "            ok(got) => { print_int(bytes_len(read got)) }\n"
            "            err(_) => { print_int(-1) }\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        )
        wal_exe = build_rain_target(ensure_rainc(cache_dir, True), cache_dir, wal_f, "bin", False, True, sim=True)
        w_clean = subprocess.run([str(wal_exe)], text=True, capture_output=True, env={**os.environ, "RAIN_SIM_SEED": "0x7", "RAIN_SIM_FAULTS": "crash", "RAIN_SIM_RATE": "0"}, timeout=10)
        w_torn = subprocess.run([str(wal_exe)], text=True, capture_output=True, env={**os.environ, "RAIN_SIM_SEED": "0x7", "RAIN_SIM_FAULTS": "crash", "RAIN_SIM_RATE": "100"}, timeout=10)
        clean_len = int(w_clean.stdout.strip())
        torn_len = int(w_torn.stdout.strip())
        if clean_len != 8 or not (8 < torn_len < 27):
            raise AssertionError(f"WAL crash/torn-write check failed: clean_len={clean_len} (want 8), torn_len={torn_len} (want 9..26)")
        t_trace = next(json.loads(ln[15:]) for ln in w_torn.stderr.splitlines() if ln.startswith("RAIN_SIM_TRACE:"))
        w_rep = subprocess.run([str(wal_exe)], text=True, capture_output=True, env={**os.environ, "RAIN_SIM_SEED": "0x7", "RAIN_SIM_FAULTS": "crash", "RAIN_SIM_FAULT_MASK": t_trace["mask"]}, timeout=10)
        w_zero = subprocess.run([str(wal_exe)], text=True, capture_output=True, env={**os.environ, "RAIN_SIM_SEED": "0x7", "RAIN_SIM_FAULTS": "crash", "RAIN_SIM_FAULT_MASK": "0x0"}, timeout=10)
        if int(w_rep.stdout.strip()) != torn_len or int(w_zero.stdout.strip()) != 8:
            raise AssertionError(f"crash mask replay mismatch: rep={w_rep.stdout!r} zero={w_zero.stdout!r} want={torn_len}/8")
    raft_seeds = 100 if tier == "fast" else 1000
    raft_min_faults = 2000 if tier == "fast" else 20000
    r_raft = run_cmd(
        [sys.executable, str(RAIN_CLI), "sim", "--jobs", "8", "--seeds", str(raft_seeds), "--faults", "net,files,clock,oom,sched,crash", "--rate", "15", "--sanitize", "--json", "examples/workloads/raft_lite.rain"],
        env=env,
    )
    p_raft = json.loads(r_raft.stdout)
    if r_raft.returncode != 0 or not p_raft["ok"] or p_raft["passed"] != raft_seeds or p_raft["faults_injected"] < raft_min_faults:
        raise AssertionError(f"{raft_seeds}-seed Raft-lite VOPR hammer failed: {p_raft}")
    print(f"PASS [v0.3d VOPR rain sim] {raft_seeds}/{raft_seeds} Raft-lite ({p_raft['faults_injected']} faults / {p_raft['events_observed']} events) + 100/100 cluster ({p1['faults_injected']} faults) + 250/250 event_broker ({p_brk['faults_injected']} faults) + 50/50 v03b_vopr ({p_v03b['faults_injected']} faults) + bit-for-bit schedule determinism ({len(distinct_traces)} schedules) + instant deadlock (rc=99) + asymmetric TCP partition/heal + WAL torn-write crash recovery ({clean_len}B clean / {torn_len}B torn)")


def check_lean_differential_oracle(cache_dir: pathlib.Path) -> None:
    rainc = next((cache_dir / "toolchain").glob("rainc-*"))
    env = {"RAIN_CACHE_DIR": str(cache_dir)}
    rng = random.Random(0x5241494E)

    iso_seq = [0]

    def gen_expr(depth: int, target: str = "res") -> Tuple[str, str]:
        if depth <= 0:
            kind = rng.choice(["val", "cdiv", "udiv", "net"])
        else:
            kind = rng.choice(["val", "cdiv", "udiv", "net", "handle", "isolate", "seq", "seq"])
        if kind == "val":
            n = rng.randint(1, 50)
            return f"(.val {n})", f"    {target} = {n}\n"
        if kind == "cdiv":
            a = rng.randint(1, 50)
            b = rng.choice([0, 3])
            dv = "z" if b == 0 else "p3"
            return f"(.checkedDiv {a} {b})", f"    {target} = unwrap_or(div_checked({a}, {dv}), 0)\n"
        if kind == "udiv":
            a = rng.randint(1, 50)
            b = rng.choice([0, 3])
            dv = "z" if b == 0 else "p3"
            return f"(.uncheckedDiv {a} {b})", f"    {target} = {a} / {dv}\n"
        if kind == "net":
            fd = rng.randint(1, 9)
            return f"(.netRead {fd})", f"    _ = net_loopback_roundtrip(read msg)\n    {target} = {fd}\n"
        if kind == "handle":
            le, re_code = gen_expr(depth - 1, target)
            indented = "".join("    " + ln for ln in re_code.splitlines(keepends=True))
            return f"(.handleNet {le})", f"    handle Net with MockNet {{\n{indented}    }}\n"
        if kind == "isolate":
            iso_seq[0] += 1
            k = iso_seq[0]
            iv = f"iv_{k}"
            ir = f"ir_{k}"
            le, re_code = gen_expr(depth - 1, iv)
            indented = "".join("    " + ln for ln in re_code.splitlines(keepends=True))
            code = (
                f"    let {ir} = isolate {{\n"
                f"        var {iv} = 0\n"
                f"{indented}"
                f"        yield {iv}\n"
                f"    }}\n"
                f"    {target} = unwrap_or({ir}, 90)\n"
            )
            return f"(.isolate {le})", code
        le1, r1 = gen_expr(depth - 1, target)
        le2, r2 = gen_expr(depth - 1, target)
        return f"(.seq {le1} {le2})", r1 + r2

    cases_lean: List[str] = []
    cases_meta: List[Tuple[bool, bool, str]] = []
    cases_rain: List[str] = []
    for idx in range(250):
        has_net = (idx & 1) != 0
        has_panic = (idx & 2) != 0
        le, body = gen_expr(rng.randint(1, 3))
        l_net = "true" if has_net else "false"
        l_pan = "true" if has_panic else "false"
        cases_lean.append(
            f"  IO.println s!\"{{RainCore.checkEffectBool {{ net := {l_net}, panic := {l_pan} }} {le}}}|{{fmtOut (evalExpr {le})}}\""
        )
        effs = []
        if has_net:
            effs.append("Net")
        if has_panic:
            effs.append("Panic")
        wclause = (" with " + ", ".join(effs)) if effs else ""
        rain_src = (
            f"module DiffOracle{idx}\n"
            f"fn probe(z: Int, p3: Int) -> Int{wclause} {{\n"
            f"    let msg = \"ok\"\n"
            f"    var res = 0\n"
            f"{body}"
            f"    return res\n"
            f"}}\n"
        )
        cases_meta.append((has_net, has_panic, body))
        cases_rain.append(rain_src)

    lean_eval_defs = (
        "\ndef evalExpr : RainCore.Expr → RainCore.Outcome\n"
        "  | .val n => .ok n\n"
        "  | .checkedDiv _ 0 => .ok 0\n"
        "  | .checkedDiv a (b + 1) => .ok (a / (b + 1))\n"
        "  | .uncheckedDiv _ 0 => .trapped\n"
        "  | .uncheckedDiv a (b + 1) => .ok (a / (b + 1))\n"
        "  | .netRead fd => .ok fd\n"
        "  | .handleNet e => evalExpr e\n"
        "  | .isolate e =>\n"
        "    match evalExpr e with\n"
        "    | .trapped => .ok 90\n"
        "    | .ok v => .ok v\n"
        "  | .seq e1 e2 =>\n"
        "    match evalExpr e1 with\n"
        "    | .trapped => .trapped\n"
        "    | .ok _ => evalExpr e2\n"
        "\ntheorem evalExpr_sound : ∀ e, RainCore.Eval e (evalExpr e)\n"
        "  | .val n => RainCore.Eval.val n\n"
        "  | .checkedDiv a 0 => RainCore.Eval.checkedDivZero a\n"
        "  | .checkedDiv a (b + 1) => RainCore.Eval.checkedDivPos a (b + 1) (Nat.succ_pos b)\n"
        "  | .uncheckedDiv a 0 => RainCore.Eval.uncheckedDivZero a\n"
        "  | .uncheckedDiv a (b + 1) => RainCore.Eval.uncheckedDivPos a (b + 1) (Nat.succ_pos b)\n"
        "  | .netRead fd => RainCore.Eval.netRead fd\n"
        "  | .handleNet e => RainCore.Eval.handleNet e (evalExpr e) (evalExpr_sound e)\n"
        "  | .isolate e => by\n"
        "    have h1 := evalExpr_sound e\n"
        "    simp only [evalExpr]\n"
        "    split\n"
        "    · rename_i heq\n"
        "      rw [heq] at h1\n"
        "      exact RainCore.Eval.isolateTrap e h1\n"
        "    · rename_i v heq\n"
        "      rw [heq] at h1\n"
        "      exact RainCore.Eval.isolateOk e v h1\n"
        "  | .seq e1 e2 => by\n"
        "    have h1 := evalExpr_sound e1\n"
        "    simp only [evalExpr]\n"
        "    split\n"
        "    · rename_i heq\n"
        "      rw [heq] at h1\n"
        "      exact RainCore.Eval.seqTrap e1 e2 h1\n"
        "    · rename_i v heq\n"
        "      rw [heq] at h1\n"
        "      exact RainCore.Eval.seqOk e1 e2 v (evalExpr e2) h1 (evalExpr_sound e2)\n"
        "\ndef fmtOut : RainCore.Outcome → String\n"
        "  | .ok n => s!\"ok:{n}\"\n"
        "  | .trapped => \"trapped\"\n"
    )

    with tempfile.TemporaryDirectory(prefix="rain-lean-oracle-") as tmpd:
        td = pathlib.Path(tmpd)
        driver = td / "oracle_driver.lean"
        core_src = (REPO_ROOT / "formal" / "RainCore.lean").read_text()
        driver.write_text(core_src + lean_eval_defs + "\ndef main : IO Unit := do\n" + "\n".join(cases_lean) + "\n")
        lr = subprocess.run(
            ["lean", "-DwarningAsError=true", "-DautoImplicit=false", "--run", str(driver)],
            cwd=REPO_ROOT,
            text=True,
            capture_output=True,
            timeout=60,
        )
        if lr.returncode != 0:
            raise AssertionError(f"Lean oracle driver failed: {lr.stdout}\n{lr.stderr}")
        lean_rows = [ln.strip().split("|", 1) for ln in lr.stdout.strip().splitlines() if ln.strip()]
        if len(lean_rows) != 250:
            raise AssertionError(f"Expected 250 Lean verdicts, got {len(lean_rows)}")
        accepts = 0
        rejects = 0
        dyn_checked = 0
        dyn_trapped = 0
        for idx, ((verdict_s, out_s), (has_net, has_panic, _), rain_src) in enumerate(zip(lean_rows, cases_meta, cases_rain)):
            want_ok = verdict_s == "true"
            rp = td / f"case_{idx}.rain"
            rp.write_text(rain_src)
            cr = subprocess.run([str(rainc), "check", "--json", str(rp)], text=True, capture_output=True)
            got_ok = (cr.returncode == 0) and json.loads(cr.stdout).get("ok", False)
            if got_ok != want_ok:
                raise AssertionError(
                    f"Lean oracle vs rainc mismatch on case {idx}: lean={want_ok}, rainc={got_ok}\n"
                    f"source:\n{rain_src}\nrainc out: {cr.stdout}"
                )
            if want_ok:
                accepts += 1
                if dyn_checked < 24 or (out_s == "trapped" and dyn_trapped < 8):
                    mw = " with Panic" if has_panic else ""
                    call_s = "print_int(probe(0, 3))"
                    if has_net:
                        call_s = f"handle Net with MockNet {{ {call_s} }}"
                    run_p = td / f"run_{idx}.rain"
                    run_p.write_text(rain_src + f"fn main() -> Int{mw} {{\n    {call_s}\n    return 0\n}}\n")
                    rr = run_cmd([sys.executable, str(RAIN_CLI), "run", str(run_p)], env=env)
                    if out_s == "trapped":
                        if rr.returncode == 0:
                            raise AssertionError(f"Lean Eval expected trap on case {idx}, got ok {rr.stdout!r}")
                        dyn_trapped += 1
                    else:
                        want_val = out_s.split(":", 1)[1]
                        if rr.returncode != 0 or rr.stdout.strip() != want_val:
                            raise AssertionError(
                                f"Lean Eval vs runtime mismatch on case {idx}: lean={out_s}, rc={rr.returncode}, out={rr.stdout!r}, err={rr.stderr!r}"
                            )
                    dyn_checked += 1
            else:
                rejects += 1
    print(
        f"PASS [v0.3c Lean 4 differential oracle] 250/250 static ({accepts} accept, {rejects} reject, incl. isolate) + "
        f"{dyn_checked} dynamic ({dyn_trapped} trap) runs matched kernel-proved RainCore.Eval"
    )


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


def strip_c_line_literals(line: str) -> str:
    out: List[str] = []
    i = 0
    n = len(line)
    in_str = False
    in_chr = False
    while i < n:
        c = line[i]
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
            out.append('""')
            i += 1
            continue
        if c == "'":
            in_chr = True
            out.append("''")
            i += 1
            continue
        out.append(c)
        i += 1
    return "".join(out)


def check_v03_adversarial_regressions(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    rainc = next((cache_dir / "toolchain").glob("rainc-*"))
    if str(REPO_ROOT / "tools") not in sys.path:
        sys.path.insert(0, str(REPO_ROOT / "tools"))
    from rain import build_rain_target, ensure_rainc

    wide_wire = "\n".join(
        ["wire(le) struct W0 { a: i64, b: i64 }"]
        + [f"wire(le) struct W{k} {{ x: W{k - 1}, y: W{k - 1} }}" for k in range(1, 18)]
    )
    deep_sum = " + ".join(["1"] * 200)
    reject_cases: List[Tuple[str, str, str]] = [
        (
            "c1_retry_in_isolate",
            "module T\nfn f() -> Int {\n    with cown c = 0 {\n        when (read c) {\n            let _r = isolate { retry\n yield 1 }\n        }\n    }\n    return 0\n}\n",
            "R608",
        ),
        (
            "c2_freeze_outer_arena_in_isolate",
            "module T\nvalue struct Node { v: Int }\nfn f() -> Result(Int, Int) {\n    var a = try arena_new(Node, 8)\n    let _r = isolate {\n        var fa = freeze(take a)\n        frozen_free(take fa)\n        yield 1\n    }\n    return ok(0)\n}\n",
            "R608",
        ),
        (
            "c3a_expect_with_live_linear",
            "module T\ntest \"leak on expect\" {\n    match pool_new(Int, 16) {\n        ok(b0) => {\n            var b = b0\n            expect(false)\n            pool_free(take b)\n        }\n        err(_) => {}\n    }\n}\n",
            "R201",
        ),
        (
            "c3b_pending_linear_temp_across_panic",
            "module T\nlinear struct Tok { v: Int }\nfn mk() -> Tok { return Tok { v: 1 } }\nfn boom() -> Int with Panic { panic(1) }\nfn eat(t: take Tok, x: Int) -> Int { let Tok { v: v0 } = t\n return v0 +% x }\nfn bad() -> Int with Panic { return eat(mk(), boom()) }\n",
            "R201",
        ),
        (
            "c6a_cyclic_wire_struct",
            "module T\nwire(le) struct Loop { a: u8, next: Loop }\nfn main() -> Int { return 0 }\n",
            "R311",
        ),
        (
            "c6b_empty_wire_struct",
            "module T\nwire(be) struct Empty {}\nfn main() -> Int { return 0 }\n",
            "R311",
        ),
        (
            "c6c_oversized_wire_struct",
            f"module T\n{wide_wire}\nfn main() -> Int {{ return 0 }}\n",
            "R311",
        ),
        (
            "c7_wrapping_add_not_narrowed",
            "module T\nfn bad(b: read Bytes, i: Int) -> Int {\n    if i >= 0 and i +% 1 < bytes_len(read b) {\n        return b[i]\n    }\n    return 0\n}\n",
            "R504",
        ),
        (
            "c8a_subslice_locks_owner_clear",
            "module T\nfn bad() -> Result(Int, Int) {\n    var b = try buf_new(16)\n    defer buf_free(take b)\n    try buf_push_byte(inout b, 7)\n    let s = b[0 .. 1]\n    buf_clear(inout b)\n    return ok(slice_len(s))\n}\n",
            "R104",
        ),
        (
            "c8b_subslice_alias_in_call",
            "module T\nfn bad() -> Result(Int, Int) {\n    var b = try buf_new(16)\n    defer buf_free(take b)\n    try buf_push_byte(inout b, 7)\n    try buf_append_slice(inout b, b[0 .. 1])\n    return ok(buf_len(read b))\n}\n",
            "R107",
        ),
        (
            "c8c_subslice_alias_with_take",
            "module T\nfn eat[r](b: ByteBuf, s: Slice(r)) -> Int {\n    buf_free(take b)\n    return slice_len(s)\n}\nfn bad() -> Result(Int, Int) {\n    var b = try buf_new(16)\n    try buf_push_byte(inout b, 7)\n    return ok(eat(take b, b[0 .. 1]))\n}\n",
            "R107",
        ),
        (
            "c9a_inout_slice_region_invariance",
            "module T\nfn smuggle[r](src: Slice(r), dst: inout Slice(r)) -> Unit {\n    dst = src\n}\nfn bad() -> Result(Int, Int) {\n    var st: Slice(static) = str_slice(\"ok\")\n    var b = try buf_new(8)\n    defer buf_free(take b)\n    try buf_push_byte(inout b, 65)\n    let local_s = b[0 .. 1]\n    smuggle(local_s, inout st)\n    return ok(slice_len(st))\n}\n",
            "R108",
        ),
        (
            "c9b_region_view_in_generic_type_arg",
            "module T\nvalue struct Hold[T] { v: T }\nfn wrap[T](x: T) -> Hold(T) { return Hold { v: x } }\nfn bad() -> Result(Int, Int) {\n    var b = try buf_new(8)\n    defer buf_free(take b)\n    try buf_push_byte(inout b, 1)\n    let s = b[0 .. 1]\n    let _h = wrap(s)\n    return ok(0)\n}\n",
            "R303",
        ),
        (
            "c10_var_reassign_clears_len_fact",
            "module T\nfn bad() -> Int {\n    var s: Bytes = \"abc\"\n    if bytes_len(read s) > 0 {\n        s = \"\"\n        return s[0]\n    }\n    return 0\n}\n",
            "R504",
        ),
        (
            "c11a_linear_field_projection_move",
            "module T\nlinear struct Holder { b: Pool(Int) }\nfn bad(h: take Holder) -> Pool(Int) {\n    return h.b\n}\n",
            "R202",
        ),
        (
            "c11b_outer_field_inout_in_isolate",
            "module T\nvalue struct PairI { a: Int, b: Int }\nfn inc(x: inout Int) -> Unit { x +%= 1 }\nfn bad() -> Int {\n    var p = PairI { a: 1, b: 2 }\n    let _r = isolate {\n        inc(inout p.a)\n        yield 0\n    }\n    return p.a\n}\n",
            "R608",
        ),
        (
            "r4_wrong_generic_type_arity",
            "module T\nvalue struct Hold[T] { v: T }\nfn bad(h: Hold(Int, Bool)) -> Int { return 0 }\n",
            "R303",
        ),
        (
            "n1_handle_panic_forbidden",
            "module T\nfn bad() -> Int {\n    handle Panic with OsStdio {\n        panic(1)\n    }\n    return 0\n}\n",
            "R501",
        ),
        (
            "r6_deep_binary_expr_no_crash",
            f"module T\nfn bad() -> Int {{ return {deep_sum} }}\n",
            "R003",
        ),
    ]

    with tempfile.TemporaryDirectory(prefix="rain-v03-adv-") as tmpd:
        td = pathlib.Path(tmpd)
        for cname, src, want_code in reject_cases:
            fp = td / f"{cname}.rain"
            fp.write_text(src)
            cr = subprocess.run([str(rainc), "check", "--json", str(fp)], text=True, capture_output=True)
            payload = json.loads(cr.stdout)
            codes = [d["code"] for d in payload.get("diagnostics", [])]
            if cr.returncode == 0 or payload.get("ok") or want_code not in codes:
                raise AssertionError(f"Adversarial case {cname} expected {want_code}, got rc={cr.returncode} payload={payload}")

        combo = td / "combo_runtime.rain"
        combo.write_text(
            "module ComboRuntime\n"
            "linear struct Guard[T] { v: T }\n"
            "value struct PairI { a: Int, b: Int }\n"
            "fn close_guard[T](g: take Guard(T)) -> Unit {\n"
            "    let Guard { v: _ } = g\n"
            "}\n"
            "fn id[T](x: T) -> T { return x }\n"
            "fn id__Int(x: Int) -> Int { return x +% 100 }\n"
            "fn slice_pair[r, T](s: Slice(r), v: T) -> Int {\n"
            "    let _keep = v\n"
            "    return slice_len(s)\n"
            "}\n"
            "fn bump(x: inout Int) -> Unit { x +%= 5 }\n"
            "fn trap_generic(k: Int) -> Int with Panic {\n"
            "    let g1 = Guard { v: k }\n"
            "    defer close_guard(take g1)\n"
            "    with g2 = (Guard { v: true }) {\n"
            "        if k >= 0 { panic(k +% 1) }\n"
            "        return 0\n"
            "    } close close_guard(take g2)\n"
            "}\n"
            "fn run_combo() -> Result(Int, Int) {\n"
            "    var xs = try list_new(Result(Int, Int), 4)\n"
            "    defer list_free(take xs)\n"
            "    try list_push(inout xs, ok(11))\n"
            "    try list_push(inout xs, err(4))\n"
            "    var v0 = 0\n"
            "    var v1 = 0\n"
            "    if list_len(read xs) > 1 {\n"
            "        v0 = unwrap_or(xs[0], 0)\n"
            "        v1 = unwrap_err_or(xs[1], 0)\n"
            "    }\n"
            "    var ps = try list_new(PairI, 2)\n"
            "    defer list_free(take ps)\n"
            "    try list_push(inout ps, PairI { a: 10, b: 20 })\n"
            "    var pa = 0\n"
            "    if list_len(read ps) > 0 {\n"
            "        bump(inout ps[0].a)\n"
            "    }\n"
            "    if list_len(read ps) > 0 {\n"
            "        pa = ps[0].a\n"
            "    }\n"
            "    var i = 0\n"
            "    var traps = 0\n"
            "    while i < 25 {\n"
            "        let r = isolate { yield trap_generic(i) }\n"
            "        traps +%= unwrap_err_or(r, 0)\n"
            "        i = i + 1\n"
            "    }\n"
            "    let default = id(7)\n"
            "    let inline = id__Int(7)\n"
            "    let register = slice_pair(str_slice(\"ABC\"), default)\n"
            "    let oct_safe = \"\\01\"\n"
            "    var oct_ok = 0\n"
            "    if bytes_len(read oct_safe) > 1 {\n"
            "        oct_ok = bytes_len(read oct_safe) * 100 +% oct_safe[0] * 10 +% oct_safe[1]\n"
            "    }\n"
            "    return ok(v0 +% v1 +% pa +% traps +% default +% inline +% register +% oct_ok)\n"
            "}\n"
            "test \"quote \\\" and slash \\\\ in name\" {\n"
            "    expect_eq(try run_combo(), 721)\n"
            "}\n"
        )
        tc = run_cmd([sys.executable, str(RAIN_CLI), "test", "--json", "--sanitize", str(combo)], env=env)
        if tc.returncode != 0:
            raise AssertionError(f"combo_runtime test failed: {tc.stdout} {tc.stderr}")
        tpay = json.loads(tc.stdout)
        if not tpay["ok"] or tpay["passed"] != 1 or '"quote ' not in tc.stdout:
            raise AssertionError(f"unexpected combo_runtime JSON: {tpay}")

        mm_dir = td / "mm_iso"
        mm_dir.mkdir()
        (mm_dir / "helper_mod.rain").write_text(
            "module HelperMod\n"
            "pub value struct GenBox[T] { item: T }\n"
            "pub fn box_it[T](x: T) -> GenBox(T) {\n"
            "    return GenBox { item: x }\n"
            "}\n"
            "pub fn remote_trap_and_log(flag: Bool) -> Int with Stdio, Panic {\n"
            "    let msg = \"ok\"\n"
            "    _ = stdio_write(read msg)\n"
            "    if flag {\n"
            "        panic(42)\n"
            "    }\n"
            "    return 9\n"
            "}\n"
            "pub fn sync_op() -> Int {\n"
            "    with cown c = 1 {\n"
            "        return when (read c) { yield c }\n"
            "    }\n"
            "}\n"
            "pub fn par_op() -> Int {\n"
            "    var x = 0\n"
            "    scope {\n"
            "        spawn [var x] { x = 3 }\n"
            "    }\n"
            "    return x\n"
            "}\n"
        )
        app_ok = mm_dir / "main_mod.rain"
        app_ok.write_text(
            "module MainMod\n"
            "import HelperMod\n"
            "fn main() -> Int {\n"
            "    let b = HelperMod.box_it(100)\n"
            "    handle Stdio with MockStdio {\n"
            "        let r1 = isolate { yield HelperMod.remote_trap_and_log(true) }\n"
            "        let r2 = isolate { yield HelperMod.remote_trap_and_log(false) }\n"
            "        print_int(b.item +% unwrap_err_or(r1, 0) +% unwrap_or(r2, 0) +% stdio_mock_len())\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        )
        rmm = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(app_ok)], env=env)
        if rmm.returncode != 0 or rmm.stdout.strip() != "155":
            raise AssertionError(f"multi-module isolate/handle/generic failed: rc={rmm.returncode} out={rmm.stdout!r} err={rmm.stderr!r}")

        bad_sync = mm_dir / "bad_sync.rain"
        bad_sync.write_text(
            "module BadSync\n"
            "import HelperMod\n"
            "fn main() -> Int {\n"
            "    with cown a = 0 {\n"
            "        when (inout a) {\n"
            "            a = HelperMod.sync_op()\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        )
        bs_r = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(bad_sync)], env=env)
        if bs_r.returncode == 0 or "R606" not in bs_r.stdout:
            raise AssertionError(f"expected cross-module .raini CownSync R606 rejection: {bs_r.stdout} {bs_r.stderr}")

        bad_par = mm_dir / "bad_par.rain"
        bad_par.write_text(
            "module BadPar\n"
            "import HelperMod\n"
            "fn main() -> Int {\n"
            "    let _r = isolate { yield HelperMod.par_op() }\n"
            "    return 0\n"
            "}\n"
        )
        bp_r = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(bad_par)], env=env)
        if bp_r.returncode == 0 or "R608" not in bp_r.stdout:
            raise AssertionError(f"expected cross-module .raini TaskScope R608 rejection: {bp_r.stdout} {bp_r.stderr}")

        ffi_adv = td / "ffi_adv"
        shutil.copytree(REPO_ROOT / "examples" / "ffi_demo", ffi_adv)
        (ffi_adv / "app.rain").write_text(
            (ffi_adv / "app.rain").read_text().replace(
                "extern fn rain_native_popcount(x: Int) -> Int with Ffi",
                "extern fn rain_native_popcount(x: Int) -> Int with Ffi\nextern fn _unlisted_under(xs: read List(Int)) -> Int with Ffi",
            )
        )
        ffi_ur = run_cmd([sys.executable, str(RAIN_CLI), "build", str(ffi_adv / "app.rain")], env=env)
        if ffi_ur.returncode == 0 or "_unlisted_under" not in ffi_ur.stderr:
            raise AssertionError(f"expected leading-underscore parameterized extern fn rejection: {ffi_ur.stderr}")

        vfs_f = td / "vfs_fifo_and_prefix.rain"
        vfs_f.write_text(
            "module VfsFifoPrefix\n"
            "value struct Gate { ready: Int }\n"
            "fn srv(g: Cown(Gate)) -> Result(Int, Int) with Net {\n"
            "    let l = try tcp_listen(9199)\n"
            "    defer tcp_close_listener(take l)\n"
            "    when (inout g) { g.ready = 1 }\n"
            "    let c = try tcp_accept(read l)\n"
            "    defer tcp_close_stream(take c)\n"
            "    var acc = 0\n"
            "    var reading = true\n"
            "    while reading {\n"
            "        let ch = try tcp_recv(read c)\n"
            "        let n = bytes_len(read ch)\n"
            "        if n == 0 {\n"
            "            reading = false\n"
            "        } else {\n"
            "            var i = 0\n"
            "            while i < n {\n"
            "                acc = acc *% 10 +% ch[i]\n"
            "                i = i + 1\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "    return ok(acc)\n"
            "}\n"
            "fn cli(g: Cown(Gate)) -> Result(Int, Int) with Net {\n"
            "    when (read g) { if g.ready == 0 { retry } }\n"
            "    let c = try tcp_connect_local(9199)\n"
            "    defer tcp_close_stream(take c)\n"
            "    let a = \"A\"\n"
            "    let b = \"B\"\n"
            "    let d = \"C\"\n"
            "    _ = try tcp_send(read c, read a)\n"
            "    _ = try tcp_send(read c, read b)\n"
            "    _ = try tcp_send(read c, read d)\n"
            "    return ok(1)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    let p = \"/sim/prefix.wal\"\n"
            "    let long_d = \"DURABLE_16_BYTES\"\n"
            "    let short_u = \"SHORT\"\n"
            "    var plen = 0\n"
            "    handle Files with OsFiles {\n"
            "        _ = file_write(read p, read long_d)\n"
            "        _ = file_sync(read p)\n"
            "        _ = file_write(read p, read short_u)\n"
            "        sim_crash_recover()\n"
            "        match file_read(read p) {\n"
            "            ok(got) => { plen = bytes_len(read got) }\n"
            "            err(_) => { plen = -1 }\n"
            "        }\n"
            "    }\n"
            "    var got_fifo = 0\n"
            "    with cown g = (Gate { ready: 0 }) {\n"
            "        handle Net with Blocking {\n"
            "            scope {\n"
            "                spawn [g, var got_fifo] { got_fifo = unwrap_or(srv(g), -1) }\n"
            "                spawn [g] { _ = cli(g) }\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "    print_int(plen *% 10000 +% got_fifo)\n"
            "    return 0\n"
            "}\n"
        )
        vfs_exe = build_rain_target(ensure_rainc(cache_dir, True), cache_dir, vfs_f, "bin", False, True, sim=True)
        vr = subprocess.run(
            [str(vfs_exe)],
            text=True,
            capture_output=True,
            env={**os.environ, "RAIN_SIM_SEED": "0x42", "RAIN_SIM_FAULTS": "crash", "RAIN_SIM_RATE": "100"},
            timeout=10,
        )
        if vr.returncode != 0 or vr.stdout.strip() != "167227":
            raise AssertionError(f"VFS durable prefix + virtual TCP FIFO check failed: rc={vr.returncode} out={vr.stdout!r} err={vr.stderr!r}")

        d_old = td / "d_old.rain"
        d_new = td / "d_new.rain"
        d_old.write_text(
            "module W\n"
            "pub wire(le) struct Hdr { tag: u16 }\n"
            "pub enum Opt[T] { None, Some(T) }\n"
            "pub fn parse[r](s: Slice(r), xs: read List(Int)) -> Int { return slice_len(s) +% list_len(read xs) }\n"
        )
        d_new.write_text(
            "module W\n"
            "pub wire(be) struct Hdr { tag: u16 }\n"
            "pub enum Opt[T] { None }\n"
            "pub fn parse[r](s: Slice(r), xs: read List(Int)) -> Int with Files, Panic { return slice_len(s) }\n"
        )
        dr = json.loads(run_cmd([sys.executable, str(RAIN_CLI), "diff", "--json", str(d_old), str(d_new)], env=env).stdout)
        if not dr["breaking"] or not dr["capability_escalation"] or dr["pub_structs"]["changed"] != ["Hdr"] or dr["pub_enums"]["changed"] != ["Opt"]:
            raise AssertionError(f"rain diff missed wire(le/be), generic enum, or Slice(r)/List(Int) effect escalation: {dr}")

        fmt_in = td / "inline_cmt_paren.rain"
        fmt_in.write_text("module F\nfn f(a: Int, // inline arg note\nb: Int) -> Int {\n    return - -1 +% a +% b\n}\n")
        f1 = run_cmd([sys.executable, str(RAIN_CLI), "format", str(fmt_in)], env=env)
        if f1.returncode != 0 or "--1" in f1.stdout:
            raise AssertionError(f"rain format corrupted paren comment or double unary minus: {f1.stdout!r} {f1.stderr!r}")
        fmt_in.write_text(f1.stdout)
        f2 = run_cmd([sys.executable, str(RAIN_CLI), "format", "--check", str(fmt_in)], env=env)
        c_chk = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(fmt_in)], env=env)
        if f2.returncode != 0 or c_chk.returncode != 0 or not json.loads(c_chk.stdout).get("ok"):
            raise AssertionError(f"formatted paren-comment file not idempotent or invalid Rain: {fmt_in.read_text()!r}")

    print(
        f"PASS [v0.3 adversarial regressions] {len(reject_cases)} static exploit blocks + "
        "multi-module isolate/handle/generics/.raini + runtime leak audit + VFS/TCP FIFO + diff/format"
    )


def audit_tiger_style() -> None:
    src_dir = REPO_ROOT / "src"
    col_violations: List[str] = []
    fn_violations: List[str] = []
    compound_asserts: List[str] = []
    fn_count = 0
    assert_count = 0
    col_targets = (
        sorted(src_dir.glob("*.[ch]"))
        + sorted((REPO_ROOT / "runtime").glob("*.[ch]"))
        + sorted((REPO_ROOT / "grammar").glob("*.[cy]"))
        + sorted((REPO_ROOT / "grammar").glob("*.py"))
        + sorted((REPO_ROOT / "tools").glob("*.py"))
        + sorted((REPO_ROOT / "site").glob("*.py"))
        + sorted((REPO_ROOT / "formal").glob("*.py"))
    )
    for p in col_targets:
        rel = p.relative_to(REPO_ROOT).as_posix()
        for idx, line in enumerate(p.read_text().splitlines(), 1):
            if len(line) > 100:
                col_violations.append(f"{rel}:{idx}: length {len(line)} > 100")

    for p in sorted(src_dir.glob("*.[ch]")) + sorted((REPO_ROOT / "runtime").glob("*.[ch]")):
        rel = p.relative_to(REPO_ROOT).as_posix()
        lines = p.read_text().splitlines()
        for idx, line in enumerate(lines, 1):
            clean = strip_c_line_literals(line)
            if "assert(" in clean or "_Static_assert(" in clean:
                assert_count += 1
            if "assert(" in clean and "&&" in clean:
                compound_asserts.append(f"{rel}:{idx}: compound assert&& forbidden")
        if p.suffix != ".c":
            continue
        depth = 0
        fn_start = 0
        fn_header = ""
        in_fn = False
        sig_start = 0
        sig_buf = ""
        for idx, line in enumerate(lines, 1):
            clean = strip_c_line_literals(line)
            stripped = clean.strip()
            if depth == 0 and not in_fn:
                if not stripped or stripped.startswith("#"):
                    sig_start = 0
                    sig_buf = ""
                else:
                    if sig_start == 0:
                        sig_start = idx
                    sig_buf = (sig_buf + " " + stripped).strip()
                    if "{" in clean:
                        head = sig_buf.split("{", 1)[0].strip()
                        is_type_decl = head.startswith(("typedef", "struct", "enum", "union"))
                        if ")" in head and "=" not in head and not is_type_decl:
                            in_fn = True
                            fn_start = sig_start
                            fn_header = head
                            fn_count += 1
                    if ";" in clean or "{" in clean:
                        sig_start = 0
                        sig_buf = ""
            depth += clean.count("{") - clean.count("}")
            if in_fn and depth == 0:
                length = idx - fn_start + 1
                if length > 70:
                    fn_violations.append(f"{rel}:{fn_start}: {length} lines > 70 ({fn_header})")
                in_fn = False
                sig_start = 0
                sig_buf = ""

    rain_targets = (
        sorted((REPO_ROOT / "examples").rglob("*.rain"))
        + sorted((REPO_ROOT / "std").rglob("*.rain"))
    )
    fmt_violations: List[str] = []
    for rf in rain_targets:
        rrel = rf.relative_to(REPO_ROOT).as_posix()
        fr = run_cmd([sys.executable, str(RAIN_CLI), "format", "--check", "--forbid-comments", rrel])
        if fr.returncode != 0:
            fmt_violations.append(f"{rrel}: not canonically formatted or contains comments")

    all_errs = col_violations + fn_violations + compound_asserts + fmt_violations
    if all_errs:
        raise AssertionError("Rain TigerStyle lint failed:\n" + "\n".join(all_errs))
    if assert_count < 25:
        raise AssertionError(f"Expected >= 25 assertions in src/, found {assert_count}")
    print(
        f"PASS [Rain TigerStyle lint] {fn_count} C functions all <= 70 lines, "
        f"all src/grammar/tools/formal lines <= 100 cols, {assert_count} paired/static assertions, "
        f"{len(rain_targets)} .rain files formatted"
    )


def check_v04a_traits_and_luf(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    tr = run_cmd([sys.executable, str(RAIN_CLI), "test", "--sanitize", "examples/v04a_traits_luf.rain"], env=env)
    if tr.returncode != 0 or "1 passed, 0 failed" not in tr.stdout:
        raise AssertionError(f"v04a inline test failed: {tr.stdout} {tr.stderr}")

    with tempfile.TemporaryDirectory(prefix="rain-v04a-tests-") as tmp:
        td = pathlib.Path(tmp)
        lib = td / "TraitsLib.rain"
        app = td / "TraitsApp.rain"
        lib.write_text(
            "module TraitsLib\n"
            "pub trait Tag {\n"
            "    fn tag_id(x: read Self) -> Int\n"
            "}\n"
            "pub value struct Item {\n"
            "    id: Int,\n"
            "    cat: Int\n"
            "}\n"
            "impl Eq for Item {\n"
            "    fn eq(a: read Item, b: read Item) -> Bool {\n"
            "        return a.id == b.id and a.cat == b.cat\n"
            "    }\n"
            "}\n"
            "impl Tag for Item {\n"
            "    fn tag_id(x: read Item) -> Int {\n"
            "        return x.cat\n"
            "    }\n"
            "}\n"
            "pub fn same_tag[T: Eq + Tag](a: read T, b: read T) -> Int {\n"
            "    if Eq.eq(read a, read b) {\n"
            "        return Tag.tag_id(read a)\n"
            "    }\n"
            "    return -1\n"
            "}\n"
        )
        app.write_text(
            "module TraitsApp\n"
            "import TraitsLib\n"
            "fn main() -> Int with Stdio {\n"
            "    let a = Item { id: 7, cat: 42 }\n"
            "    let b = Item { id: 7, cat: 42 }\n"
            "    let r = TraitsLib.same_tag(read a, read b)\n"
            "    print_int(r)\n"
            "    return 0\n"
            "}\n"
        )
        xr = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(app)], env=env)
        if xr.returncode != 0 or xr.stdout.strip() != "42":
            raise AssertionError(f"v04a cross-module trait run failed: rc={xr.returncode} out={xr.stdout} err={xr.stderr}")

        orphan_app = td / "OrphanApp.rain"
        orphan_app.write_text(
            "module OrphanApp\n"
            "import TraitsLib\n"
            "impl Hash for Item {\n"
            "    fn hash(x: read Item) -> Int {\n"
            "        return x.id\n"
            "    }\n"
            "}\n"
            "fn main() -> Int { return 0 }\n"
        )
        orp = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(orphan_app)], env=env)
        if orp.returncode == 0 or "R315" not in orp.stdout:
            raise AssertionError(f"v04a orphan impl should fail with R315: {orp.stdout} {orp.stderr}")

        neg_cases = [
            (
                "missing_bound_instantiation",
                "value struct NoEq { x: Int }\n"
                "fn check_eq[T: Eq](a: read T, b: read T) -> Bool { return Eq.eq(read a, read b) }\n"
                "fn main() -> Int {\n"
                "    let p = NoEq { x: 1 }\n"
                "    let q = NoEq { x: 1 }\n"
                "    if check_eq(read p, read q) { return 1 }\n"
                "    return 0\n"
                "}\n",
                "R315",
            ),
            (
                "duck_typing_direct_bypass",
                "fn sneak[T](a: read T, b: read T) -> Bool { return Eq.eq(read a, read b) }\n"
                "fn main() -> Int {\n"
                "    let x = 1\n"
                "    let y = 1\n"
                "    if sneak(read x, read y) { return 1 }\n"
                "    return 0\n"
                "}\n",
                "R315",
            ),
            (
                "duck_typing_local_alias",
                "fn sneak[T](a: read T, b: read T) -> Bool {\n"
                "    let x = a\n"
                "    return Eq.eq(read x, read b)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "duck_typing_chained_generic",
                "fn need[U: Eq](a: read U, b: read U) -> Bool { return Eq.eq(read a, read b) }\n"
                "fn sneak[T](a: read T, b: read T) -> Bool { return need(read a, read b) }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "duplicate_impl_coherence",
                "value struct Foo { x: Int }\n"
                "impl Eq for Foo { fn eq(a: read Foo, b: read Foo) -> Bool { return a.x == b.x } }\n"
                "impl Eq for Foo { fn eq(a: read Foo, b: read Foo) -> Bool { return true } }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "builtin_prim_override",
                "impl Eq for Int { fn eq(a: read Int, b: read Int) -> Bool { return true } }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "blanket_generic_impl",
                "value struct Wrap[T] { v: T }\n"
                "impl Eq for Wrap { fn eq(a: read Wrap, b: read Wrap) -> Bool { return true } }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "wrong_method_signature",
                "value struct Foo { x: Int }\n"
                "impl Eq for Foo { fn eq(a: read Foo, b: read Foo) -> Int { return 1 } }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "missing_trait_method",
                "trait Two { fn a(x: read Self) -> Int\n fn b(x: read Self) -> Int }\n"
                "value struct Foo { x: Int }\n"
                "impl Two for Foo { fn a(x: read Foo) -> Int { return x.x } }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "luf_mutation_invalidation",
                "wire(be) struct H { a: u32, b: u32 }\n"
                "fn bad[r](buf: Slice(r), off0: Int) -> Int {\n"
                "    var off = off0\n"
                "    let sz = wire_size(H)\n"
                "    if off >= 0 and off <= 1000 {\n"
                "        let end = off + sz\n"
                "        if end <= slice_len(buf) {\n"
                "            off = off + 1\n"
                "            let seg = buf[off .. end]\n"
                "            let v = wire_view(H, seg)\n"
                "            return i64(v.a)\n"
                "        }\n"
                "    }\n"
                "    return 0\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R504",
            ),
            (
                "luf_branch_join_drop",
                "wire(be) struct H { a: u32, b: u32 }\n"
                "fn bad[r](buf: Slice(r), off: Int, flag: Bool) -> Int {\n"
                "    let sz = wire_size(H)\n"
                "    if off >= 0 and off <= 1000 {\n"
                "        var end = 0\n"
                "        if flag {\n"
                "            end = off + sz\n"
                "        }\n"
                "        if end <= slice_len(buf) {\n"
                "            let seg = buf[off .. end]\n"
                "            return slice_len(seg)\n"
                "        }\n"
                "    }\n"
                "    return 0\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R504",
            ),
            (
                "luf_while_loop_invalidation",
                "wire(be) struct H { a: u32, b: u32 }\n"
                "fn bad[r](buf: Slice(r), off0: Int) -> Int {\n"
                "    var off = off0\n"
                "    let sz = wire_size(H)\n"
                "    if off >= 0 and off <= 1000 {\n"
                "        let end = off + sz\n"
                "        if end <= slice_len(buf) {\n"
                "            while off < end {\n"
                "                off = off + 1\n"
                "                let seg = buf[off .. end]\n"
                "                let v = wire_view(H, seg)\n"
                "                return i64(v.a)\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "    return 0\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R504",
            ),
        ]
        for cname, src, want_code in neg_cases:
            p = td / f"{cname}.rain"
            p.write_text(src)
            r = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(p)], env=env)
            if r.returncode == 0 or want_code not in r.stdout:
                raise AssertionError(
                    f"v04a negative case {cname} expected {want_code}, got rc={r.returncode} out={r.stdout} err={r.stderr}"
                )

        old_f = td / "diff_old.rain"
        new_f = td / "diff_new.rain"
        old_f.write_text(
            "module D\n"
            "pub trait T { fn f(x: read Self) -> Int }\n"
            "pub value struct S { a: Int }\n"
            "impl T for S { fn f(x: read S) -> Int { return x.a } }\n"
        )
        new_f.write_text("module D\npub value struct S { a: Int }\n")
        dr = run_cmd([sys.executable, str(RAIN_CLI), "diff", "--json", str(old_f), str(new_f)], env=env)
        if dr.returncode != 0:
            raise AssertionError(f"v04a rain diff failed: {dr.stderr}")
        dobj = json.loads(dr.stdout)
        if not dobj.get("breaking") or "T" not in dobj.get("pub_traits", {}).get("removed", []):
            raise AssertionError(f"v04a rain diff missed breaking trait removal: {dobj}")
    print("PASS [v0.4a traits + PLDI 2025 LUF] inline tests, cross-module .raini, 13 negative R315/R504 gates, rain diff")


def check_v04b_map_and_set(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    tr = run_cmd([sys.executable, str(RAIN_CLI), "test", "--sanitize", "examples/v04b_map_set.rain"], env=env)
    if tr.returncode != 0 or "1 passed, 0 failed" not in tr.stdout:
        raise AssertionError(f"v04b inline test failed: {tr.stdout} {tr.stderr}")

    sr = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--faults",
            "oom",
            "--rate",
            "20",
            "--seeds",
            "50",
            "--mode",
            "run",
            "--json",
            "examples/v04b_map_set.rain",
        ],
        env=env,
    )
    if sr.returncode != 0:
        raise AssertionError(f"v04b OOM sim failed: {sr.stdout} {sr.stderr}")
    srep = json.loads(sr.stdout.strip())
    if not srep.get("ok") or srep.get("passed") != 50 or srep.get("faults_injected", 0) < 20:
        raise AssertionError(f"v04b OOM sim unexpected report: {srep}")

    with tempfile.TemporaryDirectory(prefix="rain-v04b-tests-") as tmp:
        td = pathlib.Path(tmp)
        churn = td / "churn_50k.rain"
        churn.write_text(
            "fn main() -> Int with Stdio {\n"
            "    let res = run_churn()\n"
            "    print_int(unwrap_or(res, -1))\n"
            "    return 0\n"
            "}\n"
            "fn run_churn() -> Result(Int, Int) {\n"
            "    with var m = try map_new(Int, Int, 16) {\n"
            "        with var s = try set_new(Int, 16) {\n"
            "            var i = 0\n"
            "            while i < 50000 {\n"
            "                let v = i *% 3 +% 1\n"
            "                _ = try map_put(inout m, read i, read v)\n"
            "                _ = try set_add(inout s, read i)\n"
            "                if i >= 1000 {\n"
            "                    let old = i - 1000\n"
            "                    _ = try map_remove(inout m, read old)\n"
            "                    if not set_remove(inout s, read old) {\n"
            "                        return err(9)\n"
            "                    }\n"
            "                }\n"
            "                i = i + 1\n"
            "            }\n"
            "            if map_len(read m) != 1000 or set_len(read s) != 1000 {\n"
            "                return err(10)\n"
            "            }\n"
            "            let last_k = 49999\n"
            "            let last_v = try map_get(read m, read last_k)\n"
            "            if not set_has(read s, read last_k) {\n"
            "                return err(11)\n"
            "            }\n"
            "            return ok(last_v)\n"
            "        } close set_free(take s)\n"
            "    } close map_free(take m)\n"
            "}\n"
        )
        cr = run_cmd([sys.executable, str(RAIN_CLI), "run", "--release", str(churn)], env=env)
        if cr.returncode != 0 or cr.stdout.strip() != "149998":
            raise AssertionError(f"v04b 50k churn failed: rc={cr.returncode} out={cr.stdout} err={cr.stderr}")

        neg_cases = [
            (
                "map_copy_borrowed_forbidden",
                "fn bad(m: read Map(Int, Int)) -> Int {\n"
                "    let m2 = m\n"
                "    return map_len(read m2)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R106",
            ),
            (
                "set_copy_borrowed_forbidden",
                "fn bad(s: read Set(Int)) -> Int {\n"
                "    let s2 = s\n"
                "    return set_len(read s2)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R106",
            ),
            (
                "map_key_missing_eq_hash",
                "value struct BadK { x: Int }\n"
                "fn bad() -> Result(Int, Int) {\n"
                "    with var m = try map_new(BadK, Int, 8) {\n"
                "        return ok(map_len(read m))\n"
                "    } close map_free(take m)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "set_key_missing_hash",
                "value struct OnlyEq { x: Int }\n"
                "impl Eq for OnlyEq { fn eq(a: read OnlyEq, b: read OnlyEq) -> Bool { return a.x == b.x } }\n"
                "fn bad() -> Result(Int, Int) {\n"
                "    with var s = try set_new(OnlyEq, 8) {\n"
                "        return ok(set_len(read s))\n"
                "    } close set_free(take s)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "generic_set_missing_bound",
                "fn bad[K](x: read K) -> Result(Int, Int) {\n"
                "    with var s = try set_new(K, 8) {\n"
                "        _ = try set_add(inout s, read x)\n"
                "        return ok(set_len(read s))\n"
                "    } close set_free(take s)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "map_linear_value_forbidden",
                "fn bad() -> Result(Int, Int) {\n"
                "    var m = try map_new(Int, Pool(Int), 8)\n"
                "    return ok(map_len(read m))\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R303",
            ),
            (
                "map_region_key_forbidden",
                "fn bad[r](m: read Map(Slice(r), Int)) -> Int {\n"
                "    return map_len(read m)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R303",
            ),
            (
                "map_wrong_closer",
                "fn bad() -> Result(Int, Int) {\n"
                "    with var m = try map_new(Int, Int, 8) {\n"
                "        return ok(map_len(read m))\n"
                "    } close set_free(take m)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R204",
            ),
            (
                "map_double_free",
                "fn bad() -> Result(Int, Int) {\n"
                "    var m = try map_new(Int, Int, 8)\n"
                "    map_free(take m)\n"
                "    map_free(take m)\n"
                "    return ok(0)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R206",
            ),
        ]
        for cname, src, want_code in neg_cases:
            p = td / f"{cname}.rain"
            p.write_text(src)
            r = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(p)], env=env)
            if r.returncode == 0 or want_code not in r.stdout:
                raise AssertionError(
                    f"v04b negative case {cname} expected {want_code}, got rc={r.returncode} out={r.stdout} err={r.stderr}"
                )
    print(
        f"PASS [v0.4b Robin Hood Map/Set] inline tests, 50/50 OOM sim ({srep['faults_injected']} faults, 0 leaks), "
        f"50k backward-shift churn, 9 negative safety gates"
    )


def check_v04c_io_std_parallel_vopr(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    for std_f in ("std/sort.rain", "std/fmt.rain"):
        tr = run_cmd([sys.executable, str(RAIN_CLI), "test", "--sanitize", std_f], env=env)
        if tr.returncode != 0 or "1 passed, 0 failed" not in tr.stdout:
            raise AssertionError(f"v04c std test failed on {std_f}: {tr.stdout} {tr.stderr}")

    s1 = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--jobs",
            "1",
            "--seeds",
            "30",
            "--faults",
            "net,files,clock,oom,sched,crash",
            "--rate",
            "15",
            "--mode",
            "run",
            "--json",
            "examples/v04c_io_std.rain",
        ],
        env=env,
    )
    s4 = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--jobs",
            "4",
            "--seeds",
            "30",
            "--faults",
            "net,files,clock,oom,sched,crash",
            "--rate",
            "15",
            "--mode",
            "run",
            "--json",
            "examples/v04c_io_std.rain",
        ],
        env=env,
    )
    if s1.returncode != 0 or s4.returncode != 0:
        raise AssertionError(f"v04c parallel sim failed: s1={s1.stdout} s4={s4.stdout}")
    r1 = json.loads(s1.stdout.strip())
    r4 = json.loads(s4.stdout.strip())
    if r1 != r4 or not r4.get("ok") or r4.get("passed") != 30:
        raise AssertionError(f"v04c parallel --jobs 4 != --jobs 1: {r1} vs {r4}")

    with tempfile.TemporaryDirectory(prefix="rain-v04c-tests-") as tmp:
        td = pathlib.Path(tmp)
        pkg_dep = td / "pkg_codec"
        pkg_app = td / "pkg_app"
        (pkg_dep / "src").mkdir(parents=True)
        pkg_app.mkdir(parents=True)
        (pkg_dep / "src" / "codec.rain").write_text(
            "module Codec\n"
            "pub fn tag_score(x: Int) -> Int {\n"
            "    return (x *% 3) +% 7\n"
            "}\n"
        )
        (pkg_app / "rain.toml").write_text(
            "[package]\n"
            'name = "demo_app"\n'
            'version = "0.1.0"\n'
            "[dependencies]\n"
            'codec = { path = "../pkg_codec" }\n'
        )
        app_src = pkg_app / "main.rain"
        app_src.write_text(
            "module DemoApp\n"
            "import codec.Codec\n"
            "import std.Sort\n"
            "fn run_demo() -> Result(Int, Int) with Stdio {\n"
            "    with var xs = try list_new(Int, 4) {\n"
            "        _ = try list_push(inout xs, Codec.tag_score(10))\n"
            "        _ = try list_push(inout xs, Codec.tag_score(2))\n"
            "        Sort.sort_list(inout xs)\n"
            "        print_int(try list_get(read xs, 0))\n"
            "        print_int(try list_get(read xs, 1))\n"
            "    } close list_free(take xs)\n"
            "    return ok(0)\n"
            "}\n"
            "fn main() -> Int with Stdio {\n"
            "    _ = run_demo()\n"
            "    return 0\n"
            "}\n"
        )
        pr = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(app_src)], env=env)
        if pr.returncode != 0 or [ln.strip() for ln in pr.stdout.strip().splitlines()] != ["13", "37"]:
            raise AssertionError(f"v04c rain.toml pkg run failed: rc={pr.returncode} out={pr.stdout} err={pr.stderr}")

        fail_t = td / "rich_fail.rain"
        fail_t.write_text(
            'test "rich failure json" {\n'
            "    expect_eq(2 + 2, 5)\n"
            "}\n"
        )
        fr = run_cmd([sys.executable, str(RAIN_CLI), "test", "--json", str(fail_t)], env=env)
        if fr.returncode == 0:
            raise AssertionError("rich_fail test should have failed")
        fobj = json.loads(fr.stdout.strip())
        ft0 = fobj["tests"][0]
        if ft0.get("line") != 2 or ft0.get("expected") != 5 or ft0.get("actual") != 4:
            raise AssertionError(f"rich rain test --json missing expected/actual/line: {fobj}")

        to_sim = td / "timeout_and_rename_sim.rain"
        to_sim.write_text(
            "fn srv_timeout_worker(pc: Cown(Int)) -> Result(Int, Int) with Net {\n"
            "    with lst = try tcp_listen(0) {\n"
            "        let p = tcp_local_port(read lst)\n"
            "        when (inout pc) { pc = p }\n"
            "        with srv = try tcp_accept(read lst) {\n"
            "            _ = tcp_set_timeout(read srv, 25)\n"
            "            with var b = try buf_new(64) {\n"
            "                _ = tcp_recv_buf(read srv, inout b, 64)\n"
            "            } close buf_free(take b)\n"
            "        } close tcp_close_stream(take srv)\n"
            "    } close tcp_close_listener(take lst)\n"
            "    return ok(0)\n"
            "}\n"
            "fn cli_timeout_worker(p: Int) -> Result(Int, Int) with Net {\n"
            "    with cli = try tcp_connect_local(p) {\n"
            "        _ = tcp_set_timeout(read cli, 15)\n"
            "        with var b = try buf_new(64) {\n"
            "            let r = tcp_recv_buf(read cli, inout b, 64)\n"
            "            return ok(unwrap_err_or(r, 0))\n"
            "        } close buf_free(take b)\n"
            "    } close tcp_close_stream(take cli)\n"
            "}\n"
            "fn check_timeout() -> Result(Int, Int) with Net {\n"
            "    var err_code = 0\n"
            "    with cown pc = 0 {\n"
            "        scope {\n"
            "            spawn [pc] {\n"
            "                _ = srv_timeout_worker(pc)\n"
            "            }\n"
            "            spawn [pc, var err_code] {\n"
            "                let p = when (read pc) {\n"
            "                    if pc == 0 { retry }\n"
            "                    yield pc\n"
            "                }\n"
            "                err_code = unwrap_or(cli_timeout_worker(p), 0)\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "    return ok(err_code)\n"
            "}\n"
            "fn check_rename_crash() -> Result(Int, Int) with Files {\n"
            '    let dst: Bytes = "snap.db"\n'
            '    let tmp: Bytes = "snap.tmp"\n'
            "    with var v1 = try buf_new(16) {\n"
            '        _ = try buf_append_slice(inout v1, str_slice("OLD1"))\n'
            "        _ = try file_write_buf(read dst, read v1)\n"
            "    } close buf_free(take v1)\n"
            "    try file_sync(read dst)\n"
            "    with var v2 = try buf_new(16) {\n"
            '        _ = try buf_append_slice(inout v2, str_slice("NEW2"))\n'
            "        _ = try file_write_buf(read tmp, read v2)\n"
            "    } close buf_free(take v2)\n"
            "    try file_sync(read tmp)\n"
            "    try file_rename(read tmp, read dst)\n"
            "    sim_crash_recover()\n"
            "    with rd = try file_read_buf(read dst, 32) {\n"
            "        let sl = try buf_slice(read rd, 0, buf_len(read rd))\n"
            '        if slice_eq(sl, str_slice("NEW2")) { return ok(1) }\n'
            "        return err(99)\n"
            "    } close buf_free(take rd)\n"
            "}\n"
            'test "sim timeout and atomic rename" {\n'
            "    expect(sim_is_active())\n"
            "    var ec = 0\n"
            "    handle Net with Evented {\n"
            "        ec = unwrap_or(check_timeout(), 0)\n"
            "    }\n"
            "    expect_eq(ec, 12)\n"
            "    var rc = 0\n"
            "    handle Files with OsFiles {\n"
            "        rc = unwrap_or(check_rename_crash(), 0)\n"
            "    }\n"
            "    expect_eq(rc, 1)\n"
            "}\n"
        )
        tsr = run_cmd(
            [
                sys.executable,
                str(RAIN_CLI),
                "sim",
                "--jobs",
                "4",
                "--seeds",
                "20",
                "--faults",
                "crash,sched",
                "--rate",
                "50",
                "--json",
                str(to_sim),
            ],
            env=env,
        )
        if tsr.returncode != 0 or not json.loads(tsr.stdout.strip()).get("ok"):
            raise AssertionError(f"v04c sim timeout+rename test failed: {tsr.stdout} {tsr.stderr}")

        neg_cases = [
            (
                "tcp_recv_buf_missing_net",
                "fn bad(s: read TcpStream, b: inout ByteBuf) -> Result(Int, Int) {\n"
                "    return tcp_recv_buf(read s, inout b, 64)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R501",
            ),
            (
                "file_rename_missing_files",
                'fn bad() -> Result(Unit, Int) { let a: Bytes = "a"\n let b: Bytes = "b"\n return file_rename(read a, read b) }\n'
                "fn main() -> Int { return 0 }\n",
                "R501",
            ),
            (
                "tcp_recv_buf_immutable_buf",
                "fn bad(s: read TcpStream, b: read ByteBuf) -> Result(Int, Int) with Net {\n"
                "    return tcp_recv_buf(read s, inout b, 64)\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R302",
            ),
            (
                "tcp_recv_buf_in_when",
                "fn bad(c: Cown(Int), s: read TcpStream, b: inout ByteBuf) -> Int with Net {\n"
                "    when (read c) { _ = tcp_recv_buf(read s, inout b, 64) }\n"
                "    return 0\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R606",
            ),
        ]
        for cname, src, want_code in neg_cases:
            p = td / f"{cname}.rain"
            p.write_text(src)
            r = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(p)], env=env)
            if r.returncode == 0 or want_code not in r.stdout:
                raise AssertionError(f"v04c negative {cname} expected {want_code}, got {r.stdout}")

    print(
        "PASS [v0.4c ByteBuf I/O + kqueue + std + rain.toml + parallel VOPR] "
        "std/{sort,fmt}, rain.toml deps, rich test JSON, --jobs 4 == --jobs 1 parity, "
        "virtual-clock timeout + atomic rename crash, 4 negative gates"
    )


def check_v04d_resp_db_vopr_hammer(cache_dir: pathlib.Path, tier: str = "full") -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    resp_seeds = 100 if tier == "fast" else 5000
    resp_min_faults = 20 if tier == "fast" else 1000
    r = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--jobs",
            "8",
            "--seeds",
            str(resp_seeds),
            "--faults",
            "net,files,clock,oom,sched,crash",
            "--rate",
            "15",
            "--sanitize",
            "--json",
            "examples/workloads/resp_db.rain",
        ],
        env=env,
    )
    if r.returncode != 0:
        raise AssertionError(f"resp_db {resp_seeds}-seed VOPR failed: {r.stdout} {r.stderr}")
    p = json.loads(r.stdout)
    if not p.get("ok") or p.get("passed") != resp_seeds or p.get("failed") != 0:
        raise AssertionError(f"resp_db {resp_seeds}-seed VOPR payload mismatch: {p}")
    if p.get("faults_injected", 0) < resp_min_faults:
        raise AssertionError(f"resp_db {resp_seeds}-seed VOPR too few faults injected: {p}")
    with tempfile.TemporaryDirectory(prefix="rain-v04d-reg-") as td_s:
        td = pathlib.Path(td_s)
        sub_ok = td / "sub_luf_ok.rain"
        sub_ok.write_text(
            "module SubLuf\n"
            "wire(be) struct Hdr { magic: u32, code: u32 }\n"
            "fn parse(raw: read ByteBuf) -> Int {\n"
            "    let total = buf_len(read raw)\n"
            "    let sl = raw[0 .. total]\n"
            "    let hsz = wire_size(Hdr)\n"
            "    var off = 0\n"
            "    var sum = 0\n"
            "    while off >= 0 and off <= 65536 {\n"
            "        let end = off + hsz\n"
            "        if end > total { return sum }\n"
            "        let seg = sl[off .. end]\n"
            "        let h = wire_view(Hdr, seg)\n"
            "        sum = sum +% i64(h.magic) +% i64(h.code)\n"
            "        off = end\n"
            "    }\n"
            "    return sum\n"
            "}\n"
            "fn main() -> Int { return 0 }\n"
        )
        sr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(sub_ok)], env=env)
        if sr.returncode != 0:
            raise AssertionError(f"v04d subslice LUF propagation regression failed: {sr.stdout}")
        bad_diag = td / "bad_diag.rain"
        bad_diag.write_text(
            "module BadDiag\n"
            "fn f(mybuf: read ByteBuf, start_pos: Int, end_pos: Int) -> Int {\n"
            "    let bad_s = mybuf[start_pos .. end_pos]\n"
            "    return slice_len(bad_s)\n"
            "}\n"
            "fn main() -> Int { return 0 }\n"
        )
        dr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(bad_diag)], env=env)
        if dr.returncode == 0 or "buf_len(read mybuf)" not in dr.stdout or "mybuf[start_pos .. end_pos]" not in dr.stdout:
            raise AssertionError(f"v04d concrete R504 fix_hint regression failed: {dr.stdout}")
        bad_ty = td / "bad_ty.rain"
        bad_ty.write_text(
            "module BadTy\n"
            "fn f(mybuf: read ByteBuf) -> Result(Int, Int) {\n"
            "    let bad_t: Bool = buf_byte_at(read mybuf, 0)\n"
            "    let bad_try = try 42\n"
            "    return ok(bad_try)\n"
            "}\n"
            "fn main() -> Int { return 0 }\n"
        )
        tr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(bad_ty)], env=env)
        if tr.returncode == 0 or "Result(Int, Int)" not in tr.stdout or "got Int" not in tr.stdout:
            raise AssertionError(f"v04d parameterized type diagnostic regression failed: {tr.stdout}")
    print(
        f"PASS [v0.4d RESP/KV {resp_seeds}-seed parallel VOPR] {resp_seeds}/{resp_seeds} seeds "
        f"({p['events_observed']} events, {p['faults_injected']} faults, 0 leaks, 0 deadlocks) "
        "+ LUF subslice & concrete diagnostic regressions"
    )


def check_v04_adversarial_regressions(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    with tempfile.TemporaryDirectory(prefix="rain-v04-adv-") as td_s:
        td = pathlib.Path(td_s)
        reject_cases = [
            (
                "same_call_uaf_map_put",
                "module T\n"
                "fn killer(m: take Map(Int, Int)) -> Int { map_free(take m)\n return 1 }\n"
                "fn bad() -> Result(Int, Int) {\n"
                "    var m = try map_new(Int, Int, 8)\n"
                "    _ = try map_put(inout m, killer(take m), 42)\n"
                "    return ok(0)\n"
                "}\n",
                "R107",
            ),
            (
                "same_call_uaf_read_map",
                "module T\n"
                "fn killer(m: take Map(Int, Int)) -> Int { map_free(take m)\n return 1 }\n"
                "fn use_m(m: read Map(Int, Int), x: Int) -> Int { return map_len(read m) +% x }\n"
                "fn bad() -> Result(Int, Int) {\n"
                "    let m = try map_new(Int, Int, 8)\n"
                "    return ok(use_m(read m, killer(take m)))\n"
                "}\n",
                "R107",
            ),
            (
                "same_call_uaf_slice_grow",
                "module T\n"
                "fn grow(b: inout ByteBuf) -> Int { _ = buf_append_bytes(inout b, \"abcdef\")\n return 1 }\n"
                "fn use_s[r](s: Slice(r), x: Int) -> Int { return slice_len(s) +% x }\n"
                "fn bad() -> Result(Int, Int) {\n"
                "    with var b = try buf_new(4) {\n"
                "        _ = try buf_append_bytes(inout b, \"abcd\")\n"
                "        if buf_len(read b) >= 4 { return ok(use_s(b[0 .. 4], grow(inout b))) }\n"
                "        return ok(0)\n"
                "    } close buf_free(take b)\n"
                "}\n",
                "R107",
            ),
            (
                "same_call_bytes_append_alias",
                "module T\n"
                "fn bad() -> Result(Unit, Int) {\n"
                "    var b: Bytes = \"hi\"\n"
                "    return bytes_append(inout b, read b)\n"
                "}\n",
                "R107",
            ),
            (
                "temp_linear_rvalue_is_ok",
                "module T\n"
                "fn bad() -> Bool { return is_ok(pool_new(Int, 8)) }\n",
                "R201",
            ),
            (
                "temp_linear_rvalue_try_borrow",
                "module T\n"
                "fn bad() -> Result(Int, Int) { return ok(pool_len(try pool_new(Int, 8))) }\n",
                "R201",
            ),
            (
                "temp_linear_field_proj",
                "module T\n"
                "linear struct Tok { id: Int }\n"
                "fn mk() -> Tok { return Tok { id: 7 } }\n"
                "fn bad() -> Int { return mk().id }\n",
                "R201",
            ),
            (
                "while_reinit_moved_linear",
                "module T\n"
                "fn bad() -> Result(Int, Int) {\n"
                "    var m = try pool_new(Int, 8)\n"
                "    pool_free(take m)\n"
                "    var i = 0\n"
                "    while i < 3 {\n"
                "        m = try pool_new(Int, 8)\n"
                "        i = i + 1\n"
                "    }\n"
                "    return ok(0)\n"
                "}\n",
                "R201",
            ),
            (
                "redeclare_builtin_trait_eq",
                "module T\n"
                "trait Eq { fn bogus(a: Int) -> Int }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "reserved_impl_fn_prefix",
                "module T\n"
                "fn __impl_fake() -> Int { return 0 }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "bogus_trait_prim_suffix",
                "module T\n"
                "fn main() -> Int { return __trait_Eq_Int_bogus(1, 2) }\n",
                "R308",
            ),
            (
                "extern_fn_in_user_impl",
                "module T\n"
                "value struct K { x: Int }\n"
                "impl Eq for K {\n"
                "    extern fn eq(a: read K, b: read K) -> Bool\n"
                "}\n"
                "fn main() -> Int { return 0 }\n",
                "R002",
            ),
            (
                "map_key_eq_when_r606",
                "module T\n"
                "value struct BadK { id: Int }\n"
                "impl Eq for BadK {\n"
                "    fn eq(a: read BadK, b: read BadK) -> Bool {\n"
                "        with cown tmp = a.id {\n"
                "            return when (read tmp) { yield tmp == b.id }\n"
                "        }\n"
                "    }\n"
                "}\n"
                "impl Hash for BadK { fn hash(a: read BadK) -> Int { return a.id } }\n"
                "fn put_it(m: inout Map(BadK, Int), k: read BadK) -> Result(Bool, Int) {\n"
                "    return map_put(inout m, read k, 1)\n"
                "}\n"
                "fn bad() -> Result(Int, Int) {\n"
                "    let k = BadK { id: 1 }\n"
                "    with cown m = try map_new(BadK, Int, 8) {\n"
                "        when (inout m) { _ = put_it(inout m, read k) }\n"
                "    } close map_free(take m)\n"
                "    return ok(0)\n"
                "}\n",
                "R606",
            ),
            (
                "map_new_unknown_val_type",
                "module T\n"
                "fn bad() -> Result(Int, Int) {\n"
                "    with m = try map_new(Int, NoSuchType, 8) {\n"
                "        return ok(map_len(read m))\n"
                "    } close map_free(take m)\n"
                "}\n",
                "R307",
            ),
            (
                "let_annot_bad_map_key",
                "module T\n"
                "value struct NoEq { x: Int }\n"
                "fn bad() -> Int {\n"
                "    let r: Result(Int, Map(NoEq, Int)) = ok(1)\n"
                "    match r { ok(v) => { return v } err(m) => { map_free(take m)\n return 0 } }\n"
                "}\n",
                "R315",
            ),
            (
                "builtin_bad_mode_map_free",
                "module T\n"
                "fn bad() -> Result(Int, Int) {\n"
                "    let m = try map_new(Int, Int, 8)\n"
                "    map_free(read m)\n"
                "    return ok(0)\n"
                "}\n",
                "R310",
            ),
            (
                "builtin_missing_inout_map_put",
                "module T\n"
                "fn bad() -> Result(Int, Int) {\n"
                "    with var m = try map_new(Int, Int, 8) {\n"
                "        _ = try map_put(m, 1, 2)\n"
                "        return ok(0)\n"
                "    } close map_free(take m)\n"
                "}\n",
                "R310",
            ),
            (
                "generic_container_bound_leak",
                "module T\n"
                "fn need[U: Ord](xs: inout List(U)) -> Unit { _ = list_len(read xs) }\n"
                "fn sneak[T](xs: inout List(T)) -> Unit { need(inout xs) }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "map_cap_wuffs_overflow",
                "module T\n"
                "fn bad(m: read Map(Int, Int)) -> Int {\n"
                "    let c = map_cap(read m)\n"
                "    return c * 8796093022207\n"
                "}\n",
                "R503",
            ),
            (
                "while_cond_inout_oob",
                "module T\n"
                "fn step(v: Int, x: inout Int) -> Bool { x = x +% 100\n return v >= 0 }\n"
                "fn bad(b: read Bytes) -> Int {\n"
                "    var i = 0\n"
                "    if bytes_len(read b) > 0 {\n"
                "        while step(b[i], inout i) { _ = 0 }\n"
                "    }\n"
                "    return 0\n"
                "}\n",
                "R504",
            ),
            (
                "parser_deep_elseif_cap",
                "module T\nfn f(x: Int) -> Int {\n    if x == 0 { return 0 }"
                + "".join(f" else if x == {k} {{ return {k} }}" for k in range(1, 300))
                + "\n    return 0\n}\n",
                "R003",
            ),
            (
                "parser_deep_field_lval_cap",
                "module T\nfn f() -> Unit {\n    x" + ".a" * 300 + " = 1\n}\n",
                "R003",
            ),
        ]
        for cname, src, want_code in reject_cases:
            p = td / f"{cname}.rain"
            p.write_text(src)
            r = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(p)], env=env)
            if r.returncode == 0 or want_code not in r.stdout:
                raise AssertionError(
                    f"v04 adversarial {cname} expected {want_code}, rc={r.returncode} out={r.stdout} err={r.stderr}"
                )

        sync_lib = td / "sync_lib.rain"
        sync_lib.write_text(
            "module SyncLib\n"
            "pub value struct SyncKey { id: Int }\n"
            "impl Eq for SyncKey {\n"
            "    fn eq(a: read SyncKey, b: read SyncKey) -> Bool {\n"
            "        with cown tmp = a.id {\n"
            "            return when (read tmp) { yield tmp == b.id }\n"
            "        }\n"
            "    }\n"
            "}\n"
        )
        sync_app = td / "sync_app.rain"
        sync_app.write_text(
            "module SyncApp\n"
            "import SyncLib\n"
            "fn bad() -> Int {\n"
            "    let a = SyncKey { id: 1 }\n"
            "    let b = SyncKey { id: 2 }\n"
            "    with cown g = 0 {\n"
            "        when (inout g) {\n"
            "            if Eq.eq(read a, read b) { g = 1 }\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        )
        xr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(sync_app)], env=env)
        if xr.returncode == 0 or "R606" not in xr.stdout:
            raise AssertionError(f"cross-module impl R606 bypass not caught: {xr.stdout} {xr.stderr}")

        rt_prog = td / "rt_adv.rain"
        rt_prog.write_text(
            "module RtAdv\n"
            "value struct CollKey { id: Int }\n"
            "impl Eq for CollKey {\n"
            "    fn eq(a: read CollKey, b: read CollKey) -> Bool { return a.id == b.id }\n"
            "}\n"
            "impl Hash for CollKey {\n"
            "    fn hash(a: read CollKey) -> Int { return 0 }\n"
            "}\n"
            "fn test_collision_wrap() -> Result(Int, Int) {\n"
            "    with var m = try map_new(CollKey, Int, 8) {\n"
            "        var i = 0\n"
            "        while i < 14 {\n"
            "            let k = CollKey { id: i }\n"
            "            _ = try map_put(inout m, read k, i *% 10)\n"
            "            i = i + 1\n"
            "        }\n"
            "        let k0 = CollKey { id: 0 }\n"
            "        let k5 = CollKey { id: 5 }\n"
            "        _ = try map_remove(inout m, read k0)\n"
            "        _ = try map_remove(inout m, read k5)\n"
            "        var sum = 0\n"
            "        var j = 0\n"
            "        while j < 14 {\n"
            "            let kj = CollKey { id: j }\n"
            "            if j == 0 or j == 5 {\n"
            "                if map_has(read m, read kj) { return err(10) }\n"
            "            } else {\n"
            "                let v = try map_get(read m, read kj)\n"
            "                if v != j *% 10 { return err(11) }\n"
            "                sum = sum +% v\n"
            "            }\n"
            "            j = j + 1\n"
            "        }\n"
            "        return ok(sum)\n"
            "    } close map_free(take m)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    handle Files with OsFiles {\n"
            "        var p: Bytes = \"/tmp/rain_adv_nul\"\n"
            "        _ = bytes_push_byte(inout p, 0)\n"
            "        _ = bytes_append(inout p, \".txt\")\n"
            "        if is_ok(file_write(read p, \"x\")) { return 1 }\n"
            "        if file_exists(read p) { return 2 }\n"
            "    }\n"
            "    handle Net with Blocking {\n"
            "        let r = tcp_listen(65536)\n"
            "        match r { ok(l) => { tcp_close_listener(take l)\n return 3 } err(_) => {} }\n"
            "    }\n"
            "    if is_ok(slice_find_byte(str_slice(\"abc\"), 4294967296, 97)) { return 4 }\n"
            "    if unwrap_or(test_collision_wrap(), -1) != 860 { return 5 }\n"
            "    return 0\n"
            "}\n"
            "test \"café try err\" {\n"
            "    let r: Result(Int, Int) = err(42)\n"
            "    _ = try r\n"
            "}\n"
        )
        rr = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(rt_prog)], env=env)
        if rr.returncode != 0:
            raise AssertionError(f"v04 runtime adversarial checks failed: rc={rr.returncode} out={rr.stdout} err={rr.stderr}")
        tj = run_cmd([sys.executable, str(RAIN_CLI), "test", "--json", "--sanitize", str(rt_prog)], env=env)
        tjd = json.loads(tj.stdout)
        t0 = tjd["tests"][0]
        if t0["name"] != "café try err" or t0["code"] != 42 or "line" in t0:
            raise AssertionError(f"test JSON UTF-8 / non-expect line check failed: {t0}")

        imp_old = td / "imp_old.rain"
        imp_new = td / "imp_new.rain"
        imp_old.write_text(
            "module I\npub trait T { fn f(x: Int) -> Int }\n"
            "pub value struct S { a: Int }\n"
            "impl T for S { fn f(x: Int) -> Int { return x } }\n"
        )
        imp_new.write_text(
            "module I\npub trait T { fn f(x: Int) -> Int with Files }\n"
            "pub value struct S { a: Int }\n"
            "impl T for S { fn f(x: Int) -> Int with Files { return x } }\n"
        )
        idiff = json.loads(run_cmd([sys.executable, str(RAIN_CLI), "diff", "--json", str(imp_old), str(imp_new)], env=env).stdout)
        if not idiff["capability_escalation"] or not idiff["effect_deltas"]:
            raise AssertionError(f"rain diff missed impl/trait capability escalation: {idiff}")

        fail_sim = td / "fail_sim.rain"
        fail_sim.write_text(
            "module FailSim\n"
            "test \"oom fail\" {\n"
            "    with var b = try buf_new(32) {\n"
            "        _ = try buf_push_byte(inout b, 1)\n"
            "    } close buf_free(take b)\n"
            "}\n"
        )
        s1 = run_cmd([sys.executable, str(RAIN_CLI), "sim", "--jobs", "1", "--seeds", "20", "--faults", "oom", "--rate", "40", "--json", str(fail_sim)], env=env)
        s4 = run_cmd([sys.executable, str(RAIN_CLI), "sim", "--jobs", "4", "--seeds", "20", "--faults", "oom", "--rate", "40", "--json", str(fail_sim)], env=env)
        p1 = json.loads(s1.stdout)
        p4 = json.loads(s4.stdout)
        if p1["ok"] or p4["ok"] or p1["first_failure"]["seed"] != p4["first_failure"]["seed"] or "stderr" not in p1["first_failure"]:
            raise AssertionError(f"parallel VOPR failing-seed parity failed: p1={p1} p4={p4}")
        bad_arg = run_cmd([sys.executable, str(RAIN_CLI), "sim", "--seeds", "0", str(fail_sim)], env=env)
        if bad_arg.returncode != 2:
            raise AssertionError(f"rain sim --seeds 0 should exit 2, got {bad_arg.returncode}")

        vfs_ren = td / "vfs_ren.rain"
        vfs_ren.write_text(
            "module VfsRen\n"
            "test \"unsynced rename crash preserves durable dst\" {\n"
            "    handle Files with OsFiles {\n"
            "        let dst: Bytes = \"/tmp/r_dur.db\"\n"
            "        let tmp: Bytes = \"/tmp/r_tmp.db\"\n"
            "        _ = try file_write(read dst, \"GOOD_V1\")\n"
            "        try file_sync(read dst)\n"
            "        _ = try file_write(read tmp, \"UNSYNCED_V2\")\n"
            "        try file_rename(read tmp, read dst)\n"
            "        sim_crash_recover()\n"
            "        let got = try file_read(read dst)\n"
            "        expect(bytes_eq(read got, \"GOOD_V1\"))\n"
            "    }\n"
            "}\n"
        )
        vr = run_cmd([sys.executable, str(RAIN_CLI), "sim", "--seeds", "5", "--faults", "crash", "--rate", "0", "--json", str(vfs_ren)], env=env)
        if vr.returncode != 0 or not json.loads(vr.stdout).get("ok"):
            raise AssertionError(f"unsynced rename crash recovery failed: {vr.stdout} {vr.stderr}")

    print(
        f"PASS [v0.4 adversarial regressions] {len(reject_cases)} static exploit blocks + "
        "cross-module impl R606 + collision wrap + NUL/port/find_byte + UTF-8 test JSON + "
        "impl diff + failing-seed VOPR parity + unsynced-rename crash durability"
    )


def check_v05a_sso_and_for(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    tr = run_cmd([sys.executable, str(RAIN_CLI), "test", "--sanitize", "examples/v05a_sso_for.rain"], env=env)
    if tr.returncode != 0 or "1 passed, 0 failed" not in tr.stdout:
        raise AssertionError(f"v05a inline test failed: {tr.stdout} {tr.stderr}")

    sr = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--seeds",
            "50",
            "--faults",
            "oom",
            "--rate",
            "25",
            "--mode",
            "run",
            "--json",
            "examples/v05a_sso_for.rain",
        ],
        env=env,
    )
    if sr.returncode != 0:
        raise AssertionError(f"v05a OOM sim failed: {sr.stdout} {sr.stderr}")
    srep = json.loads(sr.stdout)
    if not srep.get("ok") or srep.get("passed") != 50 or srep.get("faults_injected", 0) < 10:
        raise AssertionError(f"v05a OOM sim unexpected: {srep}")

    neg_cases = [
        (
            "for_map_rejected",
            "fn bad() -> Result(Int, Int) {\n"
            "    with var m = try map_new(Int, Int, 8) {\n"
            "        for k in read m { _ = k }\n"
            "        return ok(0)\n"
            "    } close map_free(take m)\n"
            "}\nfn main() -> Int { return 0 }\n",
            "R303",
        ),
        (
            "for_set_rejected",
            "fn bad() -> Result(Int, Int) {\n"
            "    with var s = try set_new(Int, 8) {\n"
            "        for k in read s { _ = k }\n"
            "        return ok(0)\n"
            "    } close set_free(take s)\n"
            "}\nfn main() -> Int { return 0 }\n",
            "R303",
        ),
        (
            "for_mutate_container",
            "fn bad() -> Result(Int, Int) {\n"
            "    with var xs = try list_new(Int, 4) {\n"
            "        for x in read xs { _ = try list_push(inout xs, x) }\n"
            "        return ok(0)\n"
            "    } close list_free(take xs)\n"
            "}\nfn main() -> Int { return 0 }\n",
            "R104",
        ),
        (
            "for_move_container",
            "fn bad() -> Result(Int, Int) {\n"
            "    var xs = try list_new(Int, 4)\n"
            "    for x in read xs { _ = x\n list_free(take xs)\n break }\n"
            "    return ok(0)\n"
            "}\nfn main() -> Int { return 0 }\n",
            "R105",
        ),
        (
            "for_move_borrowed_elem",
            "fn consume(b: take Bytes) -> Int { return bytes_len(read b) }\n"
            "fn bad() -> Result(Int, Int) {\n"
            "    with var xs = try list_new(Bytes, 4) {\n"
            "        for item in read xs { _ = consume(take item) }\n"
            "        return ok(0)\n"
            "    } close list_free(take xs)\n"
            "}\nfn main() -> Int { return 0 }\n",
            "R106",
        ),
        (
            "for_missing_read_nonfree",
            "fn bad() -> Result(Int, Int) {\n"
            "    with var xs = try list_new(Int, 4) {\n"
            "        for x in xs { _ = x }\n"
            "        return ok(0)\n"
            "    } close list_free(take xs)\n"
            "}\nfn main() -> Int { return 0 }\n",
            "R310",
        ),
        (
            "break_unmanaged_linear",
            "fn bad() -> Result(Int, Int) {\n"
            "    for i in 0 .. 4 {\n"
            "        var b = try pool_new(Int, 8)\n"
            "        if i == 1 { break }\n"
            "        pool_free(take b)\n"
            "    }\n"
            "    return ok(0)\n"
            "}\nfn main() -> Int { return 0 }\n",
            "R201",
        ),
        (
            "continue_unmanaged_linear",
            "fn bad() -> Result(Int, Int) {\n"
            "    for i in 0 .. 4 {\n"
            "        var b = try pool_new(Int, 8)\n"
            "        if i == 1 { continue }\n"
            "        pool_free(take b)\n"
            "    }\n"
            "    return ok(0)\n"
            "}\nfn main() -> Int { return 0 }\n",
            "R201",
        ),
        (
            "break_outside_loop",
            "fn main() -> Int { break\n return 0 }\n",
            "R306",
        ),
        (
            "continue_outside_loop",
            "fn main() -> Int { continue\n return 0 }\n",
            "R306",
        ),
        (
            "break_across_isolate",
            "fn main() -> Int {\n"
            "    for i in 0 .. 3 {\n"
            "        _ = isolate { if i == 1 { break }\n yield 0 }\n"
            "    }\n"
            "    return 0\n"
            "}\n",
            "R608",
        ),
        (
            "break_across_when",
            "fn main() -> Int {\n"
            "    with cown c = 1 {\n"
            "        for i in 0 .. 3 {\n"
            "            _ = i\n"
            "            when (c) { break }\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n",
            "R605",
        ),
        (
            "for_reassign_loop_var",
            "fn main() -> Int {\n"
            "    for i in 0 .. 3 { i = 2 }\n"
            "    return 0\n"
            "}\n",
            "R302",
        ),
        (
            "break_moves_outer_nonfree",
            "fn consume(b: take Bytes) -> Int { return bytes_len(read b) }\n"
            "fn main() -> Int {\n"
            "    let s = \"hello-world-heap-bytes-over-23\"\n"
            "    for i in 0 .. 3 {\n"
            "        if i == 1 { _ = consume(take s)\n break }\n"
            "    }\n"
            "    return 0\n"
            "}\n",
            "R208",
        ),
    ]
    with tempfile.TemporaryDirectory(prefix="rain-v05a-") as td_s:
        td = pathlib.Path(td_s)
        for cname, src, want_code in neg_cases:
            p = td / f"{cname}.rain"
            p.write_text(src)
            r = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(p)], env=env)
            if r.returncode == 0 or want_code not in r.stdout:
                raise AssertionError(
                    f"v05a negative case {cname} expected {want_code}, got rc={r.returncode} out={r.stdout} err={r.stderr}"
                )
    print(
        f"PASS [v0.5a 32B SSO Bytes + for/break/continue] inline tests, 50/50 OOM sim "
        f"({srep['faults_injected']} faults, 0 leaks), {len(neg_cases)} negative safety gates"
    )


def check_v05b_float_and_derive(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    tr = run_cmd(
        [sys.executable, str(RAIN_CLI), "test", "--sanitize", "examples/v05b_float_derive.rain"],
        env=env,
    )
    if tr.returncode != 0 or "1 passed, 0 failed" not in tr.stdout:
        raise AssertionError(f"v05b inline test failed: {tr.stdout} {tr.stderr}")

    sr = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--faults",
            "oom",
            "--rate",
            "20",
            "--seeds",
            "50",
            "--jobs",
            "4",
            "--json",
            "examples/v05b_float_derive.rain",
        ],
        env=env,
    )
    if sr.returncode != 0:
        raise AssertionError(f"v05b OOM sim failed: {sr.stdout} {sr.stderr}")
    srep = json.loads(sr.stdout)
    if not srep.get("ok") or srep.get("passed") != 50 or srep.get("faults_injected", 0) <= 0:
        raise AssertionError(f"v05b OOM sim report unexpected: {srep}")

    with tempfile.TemporaryDirectory(prefix="rain-v05b-") as td_s:
        td = pathlib.Path(td_s)
        lib = td / "derive_lib.rain"
        app = td / "derive_app.rain"
        lib.write_text(
            "module DeriveLib\n"
            "pub const RATE: Float64 = 2.5\n"
            "derive(Eq, Hash, Ord)\n"
            "pub struct Key {\n"
            "    name: Bytes,\n"
            "    score: f64\n"
            "}\n"
            "derive(Eq, Hash, Ord)\n"
            "pub enum Msg {\n"
            "    Empty,\n"
            "    Data(Bytes)\n"
            "}\n"
            "derive(Eq, Hash, Ord)\n"
            "pub struct Box2[A, B] {\n"
            "    a: A,\n"
            "    b: B\n"
            "}\n"
        )
        app.write_text(
            "module DeriveApp\n"
            "import DeriveLib\n"
            "import std.Sort\n"
            "fn run_check() -> Result(Int, Int) {\n"
            "    let k1 = Key { name: \"long-cross-module-heap-key-string\", score: -0.0 }\n"
            "    let k2 = Key { name: \"long-cross-module-heap-key-string\", score: 0.0 }\n"
            "    if not Eq.eq(read k1, read k2) or Hash.hash(read k1) != Hash.hash(read k2) {\n"
            "        return err(1)\n"
            "    }\n"
            "    with var m = try map_new(Key, Int, 8) {\n"
            "        try map_put(inout m, k1, 55)\n"
            "        let got = try map_get(read m, read k2)\n"
            "        if got != 55 { return err(2) }\n"
            "    } close map_free(take m)\n"
            "    let m1 = Msg.Data(\"cross-module-enum-heap-bytes-string\")\n"
            "    let m2 = Msg.Data(\"cross-module-enum-heap-bytes-string\")\n"
            "    if not Eq.eq(read m1, read m2) or Ord.cmp(read m1, read m2) != 0 {\n"
            "        return err(3)\n"
            "    }\n"
            "    with var xs = try list_new(Box2(Int, Bytes), 4) {\n"
            "        try list_push(inout xs, Box2(Int, Bytes) { a: 2, b: \"b\" })\n"
            "        try list_push(inout xs, Box2(Int, Bytes) { a: 1, b: \"a\" })\n"
            "        Sort.sort_list(inout xs)\n"
            "        let first = try list_get(read xs, 0)\n"
            "        if first.a != 1 { return err(4) }\n"
            "    } close list_free(take xs)\n"
            "    let iv = try float_to_int(RATE * 4.0)\n"
            "    return ok(iv)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    match run_check() {\n"
            "        ok(v) => { print_int(v)\n return 0 }\n"
            "        err(e) => { print_int(e)\n return 1 }\n"
            "    }\n"
            "}\n"
        )
        xr = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(app)], env=env)
        if xr.returncode != 0 or xr.stdout.strip() != "10":
            raise AssertionError(
                f"v05b cross-module derive run failed: rc={xr.returncode} out={xr.stdout} err={xr.stderr}"
            )

        d1 = td / "d1.rain"
        d2 = td / "d2.rain"
        d3 = td / "d3.rain"
        d4 = td / "d4.rain"
        d1.write_text("module D\nderive(Eq, Hash)\npub value struct P { x: f64 }\n")
        d2.write_text("module D\nderive(Eq, Hash, Ord)\npub value struct P { x: f64 }\n")
        d3.write_text("module D\nderive(Eq)\npub value struct P { x: f64 }\n")
        d4.write_text(
            "module D\npub value struct P { x: f64 }\n"
            "impl Eq for P { fn eq(a: read P, b: read P) -> Bool { return Eq.eq(a.x, b.x) } }\n"
        )
        r_add = json.loads(
            run_cmd([sys.executable, str(RAIN_CLI), "diff", "--json", str(d1), str(d2)], env=env).stdout
        )
        if r_add["breaking"] or "Ord for P" not in r_add["pub_impls"]["added"]:
            raise AssertionError(f"v05b rain diff add derive unexpected: {r_add}")
        r_rem = json.loads(
            run_cmd([sys.executable, str(RAIN_CLI), "diff", "--json", str(d1), str(d3)], env=env).stdout
        )
        if not r_rem["breaking"] or "Hash for P" not in r_rem["pub_impls"]["removed"]:
            raise AssertionError(f"v05b rain diff remove derive unexpected: {r_rem}")
        r_eqv = json.loads(
            run_cmd([sys.executable, str(RAIN_CLI), "diff", "--json", str(d3), str(d4)], env=env).stdout
        )
        if r_eqv["breaking"]:
            raise AssertionError(f"v05b rain diff derive->manual should not break: {r_eqv}")

        neg_cases = [
            (
                "derive_dup_manual_impl",
                "derive(Eq)\nvalue struct S { x: Int }\n"
                "impl Eq for S { fn eq(a: read S, b: read S) -> Bool { return a.x == b.x } }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "derive_linear_struct",
                "derive(Eq)\nlinear struct L { x: Int }\nfn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "derive_arena_struct",
                "derive(Eq)\narena struct A { x: Int }\nfn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "derive_unknown_trait",
                "derive(Bogus)\nvalue struct S { x: Int }\nfn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "derive_dup_trait",
                "derive(Eq, Eq)\nvalue struct S { x: Int }\nfn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "derive_missing_field_impl",
                "value struct NoEq { x: Int }\n"
                "derive(Eq)\nvalue struct Wrap { inner: NoEq }\n"
                "fn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "derive_on_fn",
                "derive(Eq)\nfn main() -> Int { return 0 }\n",
                "R315",
            ),
            (
                "derive_generic_missing_bound",
                "value struct NoOrd { x: Int }\n"
                "derive(Ord)\nvalue struct Box1[T] { v: T }\n"
                "fn main() -> Int {\n"
                "    let a = Box1(NoOrd) { v: NoOrd { x: 1 } }\n"
                "    let b = Box1(NoOrd) { v: NoOrd { x: 2 } }\n"
                "    return Ord.cmp(read a, read b)\n"
                "}\n",
                "R315",
            ),
            (
                "float_int_add_mismatch",
                "fn main() -> Int { let x = 1 + 1.0\n _ = x\n return 0 }\n",
                "R303",
            ),
            (
                "float_overflow_literal",
                "fn main() -> Int { let x = 1.0e400\n _ = x\n return 0 }\n",
                "R001",
            ),
            (
                "f32_overflow_literal",
                "fn main() -> Int { let x: f32 = 1.0e40\n _ = x\n return 0 }\n",
                "R303",
            ),
            (
                "float_modulo_rejected",
                "fn main() -> Int { let x = 1.5 % 1.0\n _ = x\n return 0 }\n",
                "R303",
            ),
            (
                "float_wrap_add_rejected",
                "fn main() -> Int { let x = 1.5 +% 1.0\n _ = x\n return 0 }\n",
                "R303",
            ),
        ]
        for cname, src, want_code in neg_cases:
            p = td / f"{cname}.rain"
            p.write_text(src)
            r = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(p)], env=env)
            if r.returncode == 0 or want_code not in r.stdout:
                raise AssertionError(
                    f"v05b negative case {cname} expected {want_code}, got rc={r.returncode} out={r.stdout} err={r.stderr}"
                )
    print(
        f"PASS [v0.5b Float64 + derive(Eq, Hash, Ord)] inline tests, 50/50 OOM sim "
        f"({srep['faults_injected']} faults, 0 leaks), cross-module .raini, rain diff, "
        f"{len(neg_cases)} negative safety gates"
    )


def check_v05c_io_std_and_dwarf(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    for mod in ("std/utf8.rain", "std/crypto.rain", "std/json.rain", "std/sort.rain"):
        tr = run_cmd([sys.executable, str(RAIN_CLI), "test", "--sanitize", "--json", mod], env=env)
        wanted = 2 if mod == "std/json.rain" else 1
        data = json.loads(tr.stdout) if tr.returncode == 0 else {}
        if not data.get("ok") or data.get("passed") != wanted or data.get("failed") != 0:
            raise AssertionError(f"v05c std test failed for {mod}: {tr.stdout} {tr.stderr}")

    tr = run_cmd(
        [sys.executable, str(RAIN_CLI), "test", "--sanitize", "examples/v05c_io_std.rain"],
        env=env,
    )
    if tr.returncode != 0 or "1 passed, 0 failed" not in tr.stdout:
        raise AssertionError(f"v05c inline test failed: {tr.stdout} {tr.stderr}")

    sr = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--faults",
            "net,files,clock,oom,sched,crash",
            "--rate",
            "20",
            "--seeds",
            "50",
            "--jobs",
            "4",
            "--json",
            "examples/v05c_io_std.rain",
        ],
        env=env,
    )
    if sr.returncode != 0:
        raise AssertionError(f"v05c VOPR sim failed: {sr.stdout} {sr.stderr}")
    srep = json.loads(sr.stdout)
    if not srep.get("ok") or srep.get("passed") != 50 or srep.get("faults_injected", 0) <= 0:
        raise AssertionError(f"v05c VOPR sim report unexpected: {srep}")

    with tempfile.TemporaryDirectory(prefix="rain-v05c-") as td_s:
        td = pathlib.Path(td_s)
        crash_p = td / "file_crash.rain"
        crash_p.write_text(
            "fn run_crash() -> Result(Int, Int) with Files {\n"
            "    let p = \"/tmp/rain_v05c_vfs_dur.log\"\n"
            "    with var f = try file_open(read p, 1) {\n"
            "        with var b = try buf_new(32) {\n"
            "            try buf_append_bytes(inout b, \"SYNCED!!\")\n"
            "            _ = try file_write_chunk(read f, read b)\n"
            "            try file_sync_fd(read f)\n"
            "            buf_clear(inout b)\n"
            "            try buf_append_bytes(inout b, \"UNSYNCED_TAIL\")\n"
            "            _ = try file_write_chunk(read f, read b)\n"
            "        } close buf_free(take b)\n"
            "    } close file_close(take f)\n"
            "    sim_crash_recover()\n"
            "    with var rf = try file_open(read p, 0) {\n"
            "        with var b = try buf_new(21) {\n"
            "            let n = try file_read_chunk(read rf, inout b, 21)\n"
            "            let got = try buf_slice(read b, 0, n)\n"
            "            let wanted = str_slice(\"SYNCED!!UNSYNCED_TAIL\")\n"
            "            if n >= 8 and n < 21 and n <= slice_len(wanted) {\n"
            "                if slice_eq(got, wanted[0 .. n]) { return ok(n) }\n"
            "            }\n"
            "            return err(101)\n"
            "        } close buf_free(take b)\n"
            "    } close file_close(take rf)\n"
            "}\n"
            "test \"stream file crash\" {\n"
            "    handle Files with OsFiles {\n"
            "        let sz = try run_crash()\n"
            "        expect(sz >= 8 and sz < 21)\n"
            "    }\n"
            "    return ok(())\n"
            "}\n"
        )
        cr = run_cmd(
            [
                sys.executable,
                str(RAIN_CLI),
                "sim",
                "--faults",
                "crash",
                "--rate",
                "50",
                "--seeds",
                "20",
                "--json",
                str(crash_p),
            ],
            env=env,
        )
        if cr.returncode != 0 or not json.loads(cr.stdout).get("ok"):
            raise AssertionError(f"v05c streaming file crash sim failed: {cr.stdout} {cr.stderr}")

        udp_to = td / "udp_timeout.rain"
        udp_to.write_text(
            "fn run_to() -> Result(Int, Int) with Net {\n"
            "    with var u = try udp_bind(0) {\n"
            "        try udp_set_timeout(read u, 50)\n"
            "        with var rx = try buf_new(32) {\n"
            "            match udp_recv_from_buf(read u, inout rx, 32) {\n"
            "                ok(_) => { return err(99) }\n"
            "                err(c) => { return ok(c) }\n"
            "            }\n"
            "        } close buf_free(take rx)\n"
            "    } close udp_close(take u)\n"
            "}\n"
            "test \"udp timeout\" {\n"
            "    handle Net with Evented {\n"
            "        let code = try run_to()\n"
            "        expect_eq(code, 12)\n"
            "    }\n"
            "    return ok(())\n"
            "}\n"
        )
        ur = run_cmd(
            [
                sys.executable,
                str(RAIN_CLI),
                "sim",
                "--faults",
                "clock",
                "--rate",
                "0",
                "--seeds",
                "5",
                "--json",
                str(udp_to),
            ],
            env=env,
        )
        if ur.returncode != 0 or not json.loads(ur.stdout).get("ok"):
            raise AssertionError(f"v05c UDP virtual-clock timeout failed: {ur.stdout} {ur.stderr}")

        sys.path.insert(0, str(REPO_ROOT / "tools"))
        import rain as rain_tool
        rainc_bin = rain_tool.ensure_rainc(cache_dir, sanitize=False)
        line_src = td / "line_probe.rain"
        line_src.write_text(
            "fn helper(x: Int) -> Int {\n"
            "    return x +% 1\n"
            "}\n"
            "fn main() -> Int {\n"
            "    return helper(41)\n"
            "}\n"
        )
        c_file = td / "line_probe.c"
        o_file = td / "line_probe.o"
        ec = run_cmd(
            [str(rainc_bin), "emit-c", "--mode", "bin", "--emit-lines", str(line_src), "-o", str(c_file)],
            env=env,
        )
        if ec.returncode != 0 or '#line 2 "' not in c_file.read_text():
            raise AssertionError(f"v05c #line emission failed: {ec.stderr}")
        cc_r = run_cmd(
            [rain_tool.find_cc(), "-std=c17", "-g", "-O0", "-I", str(REPO_ROOT / "runtime"), "-c", str(c_file), "-o", str(o_file)],
            env=env,
        )
        if cc_r.returncode != 0:
            raise AssertionError(f"v05c DWARF compile failed: {cc_r.stderr}")
        if sys.platform == "darwin":
            dw = run_cmd(["xcrun", "dwarfdump", "--debug-line", str(o_file)])
            if dw.returncode != 0 or "line_probe.rain" not in dw.stdout:
                raise AssertionError(f"v05c DWARF line table missing .rain source: {dw.stderr} {dw.stdout[:400]}")
        elif shutil.which("readelf"):
            dw = run_cmd(["readelf", "--debug-dump=decodedline", str(o_file)])
            if dw.returncode != 0 or "line_probe.rain" not in dw.stdout:
                raise AssertionError(f"v05c ELF DWARF line table missing .rain source: {dw.stdout[:400]}")

        neg_cases = [
            (
                "file_unclosed_linear",
                "fn bad() -> Result(Int, Int) with Files {\n"
                "    let p = \"/tmp/x\"\n"
                "    let f = try file_open(read p, 0)\n"
                "    return ok(0)\n"
                "}\nfn main() -> Int { return 0 }\n",
                "R201",
            ),
            (
                "udp_unclosed_linear",
                "fn bad() -> Result(Int, Int) with Net {\n"
                "    let u = try udp_bind(0)\n"
                "    return ok(0)\n"
                "}\nfn main() -> Int { return 0 }\n",
                "R201",
            ),
            (
                "file_missing_effect",
                "fn bad() -> Result(Int, Int) {\n"
                "    let p = \"/tmp/x\"\n"
                "    with var f = try file_open(read p, 0) {\n"
                "        return ok(0)\n"
                "    } close file_close(take f)\n"
                "}\nfn main() -> Int { return 0 }\n",
                "R501",
            ),
            (
                "udp_missing_effect",
                "fn bad() -> Result(Int, Int) {\n"
                "    with var u = try udp_bind(0) {\n"
                "        return ok(0)\n"
                "    } close udp_close(take u)\n"
                "}\nfn main() -> Int { return 0 }\n",
                "R501",
            ),
            (
                "file_in_when_rejected",
                "fn bad() -> Int with Files {\n"
                "    with cown c = 1 {\n"
                "        when (c) {\n"
                "            let p = \"/tmp/x\"\n"
                "            match file_open(read p, 0) {\n"
                "                ok(f) => { file_close(take f) }\n"
                "                err(_) => {}\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "    return 0\n"
                "}\nfn main() -> Int { return 0 }\n",
                "R606",
            ),
            (
                "udp_in_when_rejected",
                "fn bad() -> Int with Net {\n"
                "    with cown c = 1 {\n"
                "        when (c) {\n"
                "            match udp_bind(0) {\n"
                "                ok(u) => { udp_close(take u) }\n"
                "                err(_) => {}\n"
                "            }\n"
                "        }\n"
                "    }\n"
                "    return 0\n"
                "}\nfn main() -> Int { return 0 }\n",
                "R606",
            ),
            (
                "file_close_missing_effect",
                "fn bad(f: take File) -> Unit {\n"
                "    file_close(take f)\n"
                "}\nfn main() -> Int { return 0 }\n",
                "R501",
            ),
            (
                "udp_packet_bad_field",
                "fn bad(p: UdpPacket) -> Int { return p.bogus }\n"
                "fn main() -> Int { return 0 }\n",
                "R305",
            ),
        ]
        for cname, src, want_code in neg_cases:
            p = td / f"{cname}.rain"
            p.write_text(src)
            r = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(p)], env=env)
            if r.returncode == 0 or want_code not in r.stdout:
                raise AssertionError(
                    f"v05c negative case {cname} expected {want_code}, got rc={r.returncode} out={r.stdout} err={r.stderr}"
                )

    ci_yml = REPO_ROOT / ".github" / "workflows" / "ci.yml"
    if not ci_yml.is_file():
        raise AssertionError("missing .github/workflows/ci.yml")
    ci_txt = ci_yml.read_text()
    if "ubuntu-latest" not in ci_txt or "macos-latest" not in ci_txt or "tests/run_all.py" not in ci_txt:
        raise AssertionError("ci.yml missing ubuntu-latest/macos-latest matrix or tests/run_all.py")
    print(
        f"PASS [v0.5c File/UdpSocket + std/{{utf8,crypto,json,sort}} + #line DWARF + CI] "
        f"4 std suites, 50/50 VOPR ({srep['faults_injected']} faults, 0 leaks), "
        f"stream crash + UDP timeout, DWARF .rain lines, {len(neg_cases)} negative gates"
    )


def check_v05d_telemetry_vopr_hammer(cache_dir: pathlib.Path, tier: str = "full") -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    tel_seeds = 100 if tier == "fast" else 5000
    tel_min_faults = 20 if tier == "fast" else 1000
    r = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--jobs",
            "8",
            "--seeds",
            str(tel_seeds),
            "--faults",
            "net,files,clock,oom,sched,crash",
            "--rate",
            "15",
            "--sanitize",
            "--json",
            "examples/workloads/telemetry_node.rain",
        ],
        env=env,
    )
    if r.returncode != 0:
        raise AssertionError(f"telemetry_node {tel_seeds}-seed VOPR failed: {r.stdout} {r.stderr}")
    p = json.loads(r.stdout)
    if not p.get("ok") or p.get("passed") != tel_seeds or p.get("failed") != 0:
        raise AssertionError(f"telemetry_node {tel_seeds}-seed VOPR payload mismatch: {p}")
    if p.get("faults_injected", 0) < tel_min_faults:
        raise AssertionError(f"telemetry_node {tel_seeds}-seed VOPR too few faults injected: {p}")
    with tempfile.TemporaryDirectory(prefix="rain-v05d-reg-") as td_s:
        td = pathlib.Path(td_s)
        bad_arg = td / "bad_arg_col.rain"
        bad_arg.write_text(
            "module BadArgCol\n"
            "fn takes_slice[r](s: Slice(r)) -> Int { return slice_len(s) }\n"
            "fn f(b: read Bytes) -> Int {\n"
            "    return takes_slice(bytes_slice(read b, 0, 1))\n"
            "}\n"
            "fn main() -> Int { return 0 }\n"
        )
        ar = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(bad_arg)], env=env)
        if ar.returncode == 0:
            raise AssertionError("expected R303 on bad_arg_col.rain")
        ap = json.loads(ar.stdout)
        r303 = [d for d in ap.get("diagnostics", []) if d.get("code") == "R303"]
        if not r303 or r303[0].get("col", 0) <= 1 or "Result(" not in r303[0].get("message", ""):
            raise AssertionError(f"v05d R303 column/type diagnostic regression failed: {ap}")
        bad_match_expr = td / "bad_match_expr.rain"
        bad_match_expr.write_text(
            "module BadMatchExpr\n"
            "fn f(b: Bool) -> Int {\n"
            "    let x = match b { true => { _ = 1 }\n false => { _ = 0 } }\n"
            "    return 0\n"
            "}\n"
            "fn main() -> Int { return 0 }\n"
        )
        mr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(bad_match_expr)], env=env)
        if mr.returncode == 0 or "must yield a value" not in mr.stdout:
            raise AssertionError(f"v05d match-in-expr hint regression failed: {mr.stdout}")
        bad_when_expr = td / "bad_when_expr.rain"
        bad_when_expr.write_text(
            "module BadWhenExpr\n"
            "fn f(c: Cown(Int)) -> Result(Int, Int) {\n"
            "    return ok(when (read c) { yield c })\n"
            "}\n"
            "fn main() -> Int { return 0 }\n"
        )
        wr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(bad_when_expr)], env=env)
        if wr.returncode == 0 or "cannot be nested inside expressions" not in wr.stdout:
            raise AssertionError(f"v05d when-in-expr hint regression failed: {wr.stdout}")
    print(
        f"PASS [v0.5d Telemetry Node {tel_seeds}-seed parallel VOPR] {tel_seeds}/{tel_seeds} seeds "
        f"({p['events_observed']} events, {p['faults_injected']} faults, 0 leaks, 0 deadlocks) "
        "+ R303 col/type & match/when hint regressions"
    )


def check_v06a_closures(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    r = run_cmd(
        [sys.executable, str(RAIN_CLI), "test", "--sanitize", "--json", "examples/v06a_closures.rain"],
        env=env,
    )
    if r.returncode != 0:
        raise AssertionError(f"v06a_closures.rain test failed: {r.stdout} {r.stderr}")
    r_sort = run_cmd(
        [sys.executable, str(RAIN_CLI), "test", "--sanitize", "--json", "std/sort.rain"],
        env=env,
    )
    if r_sort.returncode != 0:
        raise AssertionError(f"std/sort.rain (sort_by) failed: {r_sort.stdout} {r_sort.stderr}")
    neg_cases = [
        (
            "r105_return_closure",
            "R105",
            "module BadRetClos\n"
            "fn make() -> fn(Int) -> Int {\n"
            "    let k = 1\n"
            "    return |x: Int| -> Int { return x +% k }\n"
            "}\n"
            "fn main() -> Int { return 0 }\n",
        ),
        (
            "r105_struct_field",
            "R105",
            "module BadStructClos\n"
            "struct Box { cb: fn(Int) -> Int }\n"
            "fn main() -> Int {\n"
            "    let k = 1\n"
            "    let b = Box { cb: |x: Int| -> Int { return x +% k } }\n"
            "    _ = b\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "r105_list_elem",
            "R105",
            "module BadListClos\n"
            "fn f(xs: inout List(fn(Int) -> Int)) -> Result(Unit, Int) {\n"
            "    let k = 1\n"
            "    return list_push(inout xs, |x: Int| -> Int { return x +% k })\n"
            "}\n"
            "fn main() -> Int { return 0 }\n",
        ),
        (
            "r105_var_binding",
            "R105",
            "module BadVarClos\n"
            "fn main() -> Int {\n"
            "    let k = 1\n"
            "    var f = |x: Int| -> Int { return x +% k }\n"
            "    return f(1)\n"
            "}\n",
        ),
        (
            "r105_spawn_capture",
            "R105",
            "module BadSpawnClos\n"
            "fn main() -> Int {\n"
            "    let k = 1\n"
            "    let f = |x: Int| -> Int { return x +% k }\n"
            "    scope {\n"
            "        spawn [f] {\n"
            "            _ = f(1)\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "r107_inout_and_read_cap",
            "R107",
            "module BadAlias1\n"
            "fn run(a: inout Int, f: fn(Int) -> Int) -> Int {\n"
            "    a = a +% 1\n"
            "    return f(a)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    var x = 5\n"
            "    return run(inout x, |v| { return v +% x })\n"
            "}\n",
        ),
        (
            "r107_read_cap_then_inout",
            "R107",
            "module BadAlias2\n"
            "fn run(f: fn(Int) -> Int, a: inout Int) -> Int {\n"
            "    a = a +% 1\n"
            "    return f(a)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    var x = 5\n"
            "    return run(|v| { return v +% x }, inout x)\n"
            "}\n",
        ),
        (
            "r107_two_mut_closures",
            "R107",
            "module BadAlias3\n"
            "fn both(f: fn() -> Int, g: fn() -> Int) -> Int { return f() +% g() }\n"
            "fn main() -> Int {\n"
            "    var x = 1\n"
            "    return both(|| { x = x +% 1\n return x }, || { x = x +% 2\n return x })\n"
            "}\n",
        ),
        (
            "r107_read_while_mut_closure_live",
            "R107",
            "module BadAlias4\n"
            "fn main() -> Int {\n"
            "    var x = 1\n"
            "    let f = || -> Int { x = x +% 1\n return x }\n"
            "    let snap = x\n"
            "    return snap +% f()\n"
            "}\n",
        ),
        (
            "r203_take_outer_linear",
            "R203",
            "module BadTakeLin\n"
            "fn call_it(f: fn() -> Unit) -> Unit { f() }\n"
            "fn main() -> Int {\n"
            "    let r = list_new(Int, 4)\n"
            "    match r {\n"
            "        ok(xs) => {\n"
            "            call_it(|| { list_free(take xs) })\n"
            "            list_free(take xs)\n"
            "        }\n"
            "        err(e) => { _ = e }\n"
            "    }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "r501_panic_closure_in_pure_param",
            "R501",
            "module BadPanicClos\n"
            "fn apply(x: Int, f: fn(Int) -> Int) -> Int { return f(x) }\n"
            "fn main() -> Int with Panic {\n"
            "    return apply(2, |v: Int| -> Int with Panic { return 10 / v })\n"
            "}\n",
        ),
        (
            "r501_unhandled_cap_in_closure",
            "R501",
            "module BadCapClos\n"
            "fn run(f: fn() -> Int) -> Int { return f() }\n"
            "fn main() -> Int {\n"
            "    return run(|| { return clock_now_ms() })\n"
            "}\n",
        ),
        (
            "r501_call_panic_fn_param_without_panic",
            "R501",
            "module BadCallPanicParam\n"
            "fn apply(x: Int, f: fn(Int) -> Int with Panic) -> Int { return f(x) }\n"
            "fn main() -> Int { return 0 }\n",
        ),
        (
            "r503_overflow_in_panic_free_closure",
            "R503",
            "module BadOvfClos\n"
            "fn apply(x: Int, f: fn(Int) -> Int) -> Int { return f(x) }\n"
            "fn main() -> Int {\n"
            "    return apply(5, |v| { return v + 1 })\n"
            "}\n",
        ),
        (
            "r606_call_closure_in_when",
            "R606",
            "module BadWhenClos\n"
            "fn run(f: fn(Int) -> Int) -> Int {\n"
            "    with cown c = 1 {\n"
            "        when (inout c) {\n"
            "            c = f(c)\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n"
            "fn main() -> Int { return 0 }\n",
        ),
        (
            "r606_call_hof_in_when",
            "R606",
            "module BadWhenHof\n"
            "fn apply(x: Int, f: fn(Int) -> Int) -> Int { return f(x) }\n"
            "fn run(f: fn(Int) -> Int) -> Int {\n"
            "    with cown c = 1 {\n"
            "        when (inout c) {\n"
            "            c = apply(c, f)\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n"
            "fn main() -> Int { return 0 }\n",
        ),
        (
            "r608_outer_closure_in_isolate",
            "R608",
            "module BadIsoClos\n"
            "fn run(f: fn(Int) -> Int) -> Result(Int, Int) {\n"
            "    return isolate { yield f(1) }\n"
            "}\n"
            "fn main() -> Int { return 0 }\n",
        ),
    ]
    with tempfile.TemporaryDirectory(prefix="rain-v06a-neg-") as td_s:
        td = pathlib.Path(td_s)
        for name, want_code, src in neg_cases:
            p = td / f"{name}.rain"
            p.write_text(src)
            cr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(p)], env=env)
            if cr.returncode == 0:
                raise AssertionError(f"v06a negative {name} unexpectedly succeeded")
            payload = json.loads(cr.stdout)
            codes = [d.get("code") for d in payload.get("diagnostics", [])]
            if want_code not in codes:
                raise AssertionError(
                    f"v06a negative {name}: expected {want_code}, got {codes}: {payload}"
                )
    print(
        f"PASS [v0.6a Closures & Sort.sort_by] examples/v06a_closures.rain + std/sort.rain "
        f"+ {len(neg_cases)} negative gates (R105/R107/R203/R501/R503/R606/R608)"
    )


def check_v06b_os_caps(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    tr = run_cmd(
        [sys.executable, str(RAIN_CLI), "test", "--sanitize", "examples/v06b_os_caps.rain"],
        env=env,
    )
    if tr.returncode != 0 or "1 passed, 0 failed" not in tr.stdout:
        raise AssertionError(f"v06b inline test failed: {tr.stdout}\n{tr.stderr}")

    sr = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--seeds",
            "50",
            "--jobs",
            "4",
            "--faults",
            "net,files,clock,oom,sched",
            "--rate",
            "15",
            "--sanitize",
            "examples/v06b_os_caps.rain",
        ],
        env=env,
    )
    if sr.returncode != 0 or "50/50 seeds passed" not in sr.stdout:
        raise AssertionError(f"v06b 50-seed VOPR failed: {sr.stdout}\n{sr.stderr}")

    with tempfile.TemporaryDirectory(prefix="rain-v06b-test-") as td_s:
        td = pathlib.Path(td_s)
        jail = td / "jail"
        jail.mkdir()
        outside = td / "secret.txt"
        outside.write_text("TOP_SECRET")
        sub = jail / "sub"
        sub.mkdir()
        (jail / "ok.txt").write_text("allowed")
        os.symlink(str(outside), str(jail / "evil_file"))
        os.symlink(str(td), str(jail / "evil_dir"))
        sym_prog = td / "symlink_test.rain"
        sym_prog.write_text(
            "module SymTest\n"
            "fn main() -> Int {\n"
            "    var score = 0\n"
            "    handle Files with OsFiles {\n"
            f'        match dir_open("{jail}") {{\n'
            "            ok(d0) => {\n"
            "                with var d = d0 {\n"
            '                    match dir_open_file(read d, "evil_file", 0) {\n'
            "                        ok(f) => { file_close(take f) }\n"
            "                        err(e) => { if e == 3 { score = score +% 10 } }\n"
            "                    }\n"
            '                    match dir_stat(read d, "evil_file") {\n'
            "                        ok(_) => {}\n"
            "                        err(e) => { if e == 3 { score = score +% 10 } }\n"
            "                    }\n"
            '                    match dir_open_file(read d, "evil_dir/secret.txt", 0) {\n'
            "                        ok(f) => { file_close(take f) }\n"
            "                        err(e) => { if e == 3 { score = score +% 10 } }\n"
            "                    }\n"
            '                    match dir_open_file(read d, "ok.txt", 0) {\n'
            "                        ok(f) => { file_close(take f)\n score = score +% 1 }\n"
            "                        err(_) => {}\n"
            "                    }\n"
            "                } close dir_close(take d)\n"
            "            }\n"
            "            err(_) => {}\n"
            "        }\n"
            "    }\n"
            "    print_int(score)\n"
            "    return 0\n"
            "}\n"
        )
        sym_r = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(sym_prog)], env=env)
        if sym_r.returncode != 0 or sym_r.stdout.strip() != "31":
            raise AssertionError(
                f"v06b symlink CWE-22 escape check failed: rc={sym_r.returncode} "
                f"out={sym_r.stdout} err={sym_r.stderr}"
            )

        det_prog = td / "det_vopr.rain"
        det_prog.write_text(
            "module DetVopr\n"
            "fn main() -> Int {\n"
            "    handle Entropy with OsEntropy {\n"
            "        handle Clock with OsClock {\n"
            "            let a = entropy_u64()\n"
            "            clock_sleep_ms(25)\n"
            "            let b = entropy_u64()\n"
            "            let t = clock_wall_ms()\n"
            "            print_int(a)\n"
            "            print_int(b)\n"
            "            print_int(t)\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        )
        sys.path.insert(0, str(RAIN_CLI.parent))
        from rain import build_rain_target, ensure_rainc

        rainc = ensure_rainc(cache_dir, sanitize=True)
        det_exe = build_rain_target(rainc, cache_dir, det_prog, "bin", False, True, sim=True)
        samples = []
        for seed in (777, 777, 778):
            replay_env = {**os.environ, **env, "RAIN_SIM_SEED": str(seed), "RAIN_SIM_RATE": "0",
                          "RAIN_SIM_FAULTS": "clock", "RAIN_SIM_FAULT_MASK": "0"}
            replay = subprocess.run([str(det_exe)], text=True, capture_output=True,
                                    env=replay_env, timeout=30, check=True)
            values = tuple(int(line) for line in replay.stdout.splitlines())
            if len(values) != 3:
                raise AssertionError(f"v06b expected two entropy samples and wall time: {values}")
            samples.append(values)
        if samples[0] != samples[1] or samples[0][:2] == samples[2][:2]:
            raise AssertionError(f"v06b VOPR entropy/clock replay mismatch: {samples}")

        ev_prog = td / "iouring_net.rain"
        ev_sock = td / "ev.sock"
        ev_prog.write_text(
            "module EvNet\n"
            "fn main() -> Int {\n"
            "    var ok_cnt = 0\n"
            "    handle Net with Evented {\n"
            "        match udp_bind_addr(\"127.0.0.1\", 0) {\n"
            "            ok(u0) => {\n"
            "                with var u = u0 {\n"
            "                    let p = udp_local_port(read u)\n"
            "                    match buf_new(16) {\n"
            "                        ok(b0) => {\n"
            "                            with var b = b0 {\n"
            "                                _ = buf_append_bytes(inout b, \"ev\")\n"
            "                                _ = udp_send_to_addr(read u, \"127.0.0.1\", p, read b)\n"
            "                                buf_clear(inout b)\n"
            "                                match udp_recv_from_buf(read u, inout b, 16) {\n"
            "                                    ok(pk) => { if pk.len == 2 { ok_cnt = ok_cnt +% 1 } }\n"
            "                                    err(_) => {}\n"
            "                                }\n"
            "                            } close buf_free(take b)\n"
            "                        }\n"
            "                        err(_) => {}\n"
            "                    }\n"
            "                } close udp_close(take u)\n"
            "            }\n"
            "            err(_) => {}\n"
            "        }\n"
            f'        match unix_listen("{ev_sock}") {{\n'
            "            ok(ul0) => {\n"
            "                with var ul = ul0 {\n"
            "                    ok_cnt = ok_cnt +% 1\n"
            "                } close unix_close_listener(take ul)\n"
            "            }\n"
            "            err(_) => {}\n"
            "        }\n"
            "    }\n"
            "    print_int(ok_cnt)\n"
            "    return 0\n"
            "}\n"
        )
        ev_r = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(ev_prog)], env=env)
        if ev_r.returncode != 0 or ev_r.stdout.strip() != "2":
            raise AssertionError(f"v06b Evented net test failed: {ev_r.stdout} {ev_r.stderr}")

        neg_cases = [
            (
                "r501_entropy_missing",
                "R501",
                "module BadEnt\nfn main() -> Int { let _ = entropy_u64()\n return 0 }\n",
            ),
            (
                "r501_process_missing",
                "R501",
                "module BadProc\nfn main() -> Int {\n"
                "    with var a = list_new(Bytes, 1) {\n"
                "    } close list_free(take a)\n"
                "    return 0\n}\n",
            ),
            (
                "r501_dir_missing",
                "R501",
                "module BadDir\nfn main() -> Int { _ = dir_create(\"/tmp/x\")\n return 0 }\n",
            ),
            (
                "r501_unix_missing",
                "R501",
                "module BadUx\nfn connect() -> Result(UnixStream, Int) {\n"
                "    return unix_connect(\"/tmp/rain-test.sock\")\n}\n",
            ),
            (
                "r501_dns_missing",
                "R501",
                "module BadDns\nfn resolve() -> Result(List(Bytes), Int) {\n"
                "    return dns_resolve(\"localhost\")\n}\n",
            ),
            (
                "r501_bad_entropy_handler",
                "R501",
                "module BadEntH\nfn main() -> Int { handle Entropy with Blocking { return 0 } }\n",
            ),
            (
                "r501_bad_proc_handler",
                "R501",
                "module BadProcH\nfn main() -> Int { handle Process with OsFiles { return 0 } }\n",
            ),
            (
                "r201_dir_leak",
                "R201",
                "module LeakDir\nfn f() -> Result(Int, Int) with Files {\n"
                "    let d = try dir_open(\"/tmp\")\n"
                "    return ok(0)\n}\n"
                "fn main() -> Int { return 0 }\n",
            ),
            (
                "r201_unix_listener_leak",
                "R201",
                "module LeakUl\nfn f() -> Result(Int, Int) with Net {\n"
                "    let u = try unix_listen(\"/tmp/leak.sock\")\n"
                "    return ok(0)\n}\n"
                "fn main() -> Int { return 0 }\n",
            ),
            (
                "r201_unix_stream_leak",
                "R201",
                "module LeakUs\nfn f() -> Result(Int, Int) with Net {\n"
                "    let u = try unix_connect(\"/tmp/leak.sock\")\n"
                "    return ok(0)\n}\n"
                "fn main() -> Int { return 0 }\n",
            ),
            (
                "r606_sleep_in_when",
                "R606",
                "module BadSleepWhen\nfn main() -> Int {\n"
                "    with cown c = 0 {\n"
                "        handle Clock with OsClock {\n"
                "            when (c) { clock_sleep_ms(1) }\n"
                "        }\n"
                "    }\n"
                "    return 0\n}\n",
            ),
            (
                "r606_dir_in_when",
                "R606",
                "module BadDirWhen\nfn main() -> Int {\n"
                "    with cown c = 0 {\n"
                "        handle Files with OsFiles {\n"
                "            when (c) { _ = dir_create(\"/tmp/z\") }\n"
                "        }\n"
                "    }\n"
                "    return 0\n}\n",
            ),
        ]
        neg_cases[0] = (
            "r501_entropy_missing",
            "R501",
            "module BadEnt\nfn main() -> Int { _ = entropy_u64()\n return 0 }\n",
        )
        neg_cases[1] = (
            "r501_process_missing",
            "R501",
            "module BadProc\nfn f() -> Result(Int, Int) {\n"
            "    with var a = try list_new(Bytes, 2) {\n"
            "        with var o = try buf_new(8) {\n"
            "            with var e = try buf_new(8) {\n"
            "                _ = proc_run(\"echo\", read a, inout o, inout e)\n"
            "            } close buf_free(take e)\n"
            "        } close buf_free(take o)\n"
            "    } close list_free(take a)\n"
            "    return ok(0)\n}\n"
            "fn main() -> Int { return 0 }\n",
        )
        for name, want_code, src in neg_cases:
            p = td / f"{name}.rain"
            p.write_text(src)
            cr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(p)], env=env)
            if cr.returncode == 0:
                raise AssertionError(f"v06b negative {name} unexpectedly succeeded")
            payload = json.loads(cr.stdout)
            codes = [d.get("code") for d in payload.get("diagnostics", [])]
            if want_code not in codes:
                raise AssertionError(
                    f"v06b negative {name}: expected {want_code}, got {codes}: {payload}"
                )
    print(
        f"PASS [v0.6b OS Capabilities & CWE-22 Dir] examples/v06b_os_caps.rain + 50-seed VOPR "
        f"+ symlink O_NOFOLLOW + Evented + determinism + {len(neg_cases)} negative gates"
    )


def check_v06c_float_and_std(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    for mod_path in (
        "std/math.rain",
        "std/path.rain",
        "std/cli.rain",
        "std/http.rain",
        "examples/v06c_std_http_math.rain",
    ):
        tr = run_cmd(
            [sys.executable, str(RAIN_CLI), "test", "--sanitize", mod_path],
            env=env,
        )
        want_pass = "2 passed, 0 failed" if mod_path == "std/http.rain" else "1 passed, 0 failed"
        if tr.returncode != 0 or want_pass not in tr.stdout:
            raise AssertionError(f"v06c test {mod_path} failed: {tr.stdout}\n{tr.stderr}")

    sr = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--seeds",
            "50",
            "--jobs",
            "4",
            "--faults",
            "net,clock,oom,sched",
            "--rate",
            "15",
            "--sanitize",
            "examples/v06c_std_http_math.rain",
        ],
        env=env,
    )
    if sr.returncode != 0 or "50/50 seeds passed" not in sr.stdout:
        raise AssertionError(f"v06c 50-seed VOPR failed: {sr.stdout}\n{sr.stderr}")

    with tempfile.TemporaryDirectory(prefix="rain-v06c-chk-") as td_s:
        td = pathlib.Path(td_s)
        fp_prog = td / "fp_fast.rain"
        fp_c = td / "fp_fast.c"
        fp_prog.write_text(
            "module FpFast\n"
            "fn main() -> Int {\n"
            "    let q = float_from_bits(9221120237041090563)\n"
            "    let r = float_sqrt(float_fma(q, 2.0, 1.0))\n"
            "    let bits = float_to_bits(r)\n"
            "    print_int(bits)\n"
            "    return 0\n"
            "}\n"
        )
        rr = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(fp_prog)], env=env)
        if rr.returncode != 0:
            raise AssertionError(f"v06c fp_fast run failed: {rr.stderr}")
        lines = [ln.strip() for ln in rr.stdout.strip().splitlines() if ln.strip()]
        if lines != ["9221120237041090560"]:
            raise AssertionError(f"v06c canonical NaN boundary mismatch: {lines}")

        sys.path.insert(0, str(RAIN_CLI.parent))
        from rain import ensure_rainc

        rainc = ensure_rainc(cache_dir, sanitize=True)
        er = run_cmd([str(rainc), "emit-c", "--mode", "bin", str(fp_prog), "-o", str(fp_c)], env)
        if er.returncode != 0:
            raise AssertionError(f"v06c fp_fast emit-c failed: {er.stderr}")
        ctext = fp_c.read_text()
        if '#include "rain_rt.h"' not in ctext:
            raise AssertionError("v06c emitted C missing #include \"rain_rt.h\"")
        rt_hdr = (
            (REPO_ROOT / "runtime" / "rain_rt_core.h").read_text()
            + "\n"
            + (REPO_ROOT / "runtime" / "rain_rt.h").read_text()
        )
        for operation in ("return fma(a, b, c);", "return sqrt(x);"):
            if operation not in rt_hdr:
                raise AssertionError(f"v06c Float64 fast-path missing {operation}")
        if "double c = rain_float_canon(x);" not in rt_hdr:
            raise AssertionError("v06c missing boundary rain_float_canon")

        ka_prog = td / "http_keepalive.rain"
        ka_prog.write_text(
            "module HttpKa\n"
            "import std.Http\n"
            "fn check_response(buf: read ByteBuf, start: Int, expected: read Bytes) -> Result(Int, Int) {\n"
            "    let raw = try buf_slice(read buf, start, buf_len(read buf) -% start)\n"
            "    let res = try map_err(Http.parse_response(raw), |e| { return 1 })\n"
            "    if res.status != 200 or res.is_chunked or res.content_length != bytes_len(read expected) {\n"
            "        return err(1)\n"
            "    }\n"
            "    let body = try buf_slice(read buf, start +% res.body_offset, res.content_length)\n"
            "    if not slice_eq_bytes(body, read expected) { return err(1) }\n"
            "    return ok(start +% res.total_len)\n"
            "}\n"
            "fn check_pipeline(buf: read ByteBuf) -> Result(Int, Int) {\n"
            "    let next = try check_response(read buf, 0, \"/a\")\n"
            "    let end = try check_response(read buf, next, \"/b\")\n"
            "    if end != buf_len(read buf) { return err(1) }\n"
            "    return ok(2)\n"
            "}\n"
            "fn main() -> Int {\n"
            "    var ok_cnt = 0\n"
            "    handle Net with Blocking {\n"
            "        var srv_n = 0\n"
            "        with cown pc = 0 {\n"
            "            scope {\n"
            "                spawn [pc, var srv_n] {\n"
            "                    match tcp_listen_addr(\"127.0.0.1\", 0) {\n"
            "                        ok(l0) => {\n"
            "                            with var lst = l0 {\n"
            "                                let p = tcp_local_port(read lst)\n"
            "                                when (pc) { pc = p }\n"
            "                                srv_n = unwrap_or(Http.serve(read lst, 1, 2, |m, t, b, o| {\n"
            "                                    _ = buf_append_bytes(inout o, read t)\n"
            "                                    return 200\n"
            "                                }), 0)\n"
            "                            } close tcp_close_listener(take lst)\n"
            "                        }\n"
            "                        err(_) => { when (pc) { pc = -1 } }\n"
            "                    }\n"
            "                }\n"
            "                spawn [pc, var ok_cnt] {\n"
            "                    let p = when (read pc) { if pc == 0 { retry }\n yield pc }\n"
            "                    if p > 0 {\n"
            "                        match tcp_connect(\"127.0.0.1\", p) {\n"
            "                            ok(s0) => {\n"
            "                                with var s = s0 {\n"
            "                                    match buf_new(256) {\n"
            "                                        ok(b0) => {\n"
            "                                            with var wb = b0 {\n"
            "                                                _ = buf_append_bytes(inout wb, \"GET /a HTTP/1.1\\r\\nHost: h\\r\\n\\r\\nGET /b HTTP/1.1\\r\\nHost: h\\r\\nConnection: close\\r\\n\\r\\n\")\n"
            "                                                _ = tcp_send_buf(read s, read wb)\n"
            "                                                buf_clear(inout wb)\n"
            "                                                while buf_len(read wb) < 1024 {\n"
            "                                                    let n = unwrap_or(tcp_recv_buf(read s, inout wb, 256), 0)\n"
            "                                                    if n == 0 { break }\n"
            "                                                }\n"
            "                                                ok_cnt = unwrap_or(check_pipeline(read wb), 0)\n"
            "                                            } close buf_free(take wb)\n"
            "                                        }\n"
            "                                        err(_) => {}\n"
            "                                    }\n"
            "                                } close tcp_close_stream(take s)\n"
            "                            }\n"
            "                            err(_) => {}\n"
            "                        }\n"
            "                    }\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "        print_int(srv_n *% 10 +% ok_cnt)\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        )
        kar = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(ka_prog)], env=env)
        if kar.returncode != 0 or kar.stdout.strip() != "22":
            raise AssertionError(f"v06c HTTP keep-alive pipelining failed: {kar.stdout} {kar.stderr}")
    print(
        "PASS [v0.6c Float64 Fast-Path & std/{math,path,cli,http}] 4 std suites + keep-alive "
        "+ RFC 9112 smuggling + boundary NaN canon + 50-seed VOPR"
    )


def check_v06d_lsp_lock_and_gateway(cache_dir: pathlib.Path, tier: str = "full") -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}

    ir = run_cmd([sys.executable, str(RAIN_CLI), "inspect", "--json", "examples/v06a_closures.rain"], env=env)
    if ir.returncode != 0:
        raise AssertionError(f"rain inspect failed: {ir.stdout}\n{ir.stderr}")
    ipay = json.loads(ir.stdout)
    if not ipay.get("ok") or len(ipay.get("symbols", [])) < 5 or len(ipay.get("references", [])) < 5:
        raise AssertionError(f"unexpected rain inspect payload: {ipay}")

    with tempfile.TemporaryDirectory(prefix="rain-v06d-lsp-pkg-") as td_s:
        td = pathlib.Path(td_s)
        lsp_file = td / "lsp_demo.rain"
        lsp_clean = (
            "module LspDemo\n\n"
            "fn helper(x: Int) -> Int {\n"
            "    return x +% 7\n"
            "}\n\n"
            "fn main() -> Int {\n"
            "    let v = helper(35)\n"
            "    return v\n"
            "}\n"
        )
        lsp_file.write_text(lsp_clean)
        lsp_uri = lsp_file.resolve().as_uri()
        lsp_bad = lsp_clean.replace("helper(35)", "helper(true)")

        def frame(msg: dict) -> bytes:
            raw = json.dumps(msg, separators=(",", ":")).encode("utf-8")
            return f"Content-Length: {len(raw)}\r\n\r\n".encode("ascii") + raw

        reqs = [
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}},
            {"jsonrpc": "2.0", "method": "initialized", "params": {}},
            {"jsonrpc": "2.0", "method": "textDocument/didOpen", "params": {"textDocument": {"uri": lsp_uri, "languageId": "rain", "version": 1, "text": lsp_clean}}},
            {"jsonrpc": "2.0", "id": 2, "method": "textDocument/hover", "params": {"textDocument": {"uri": lsp_uri}, "position": {"line": 7, "character": 14}}},
            {"jsonrpc": "2.0", "id": 3, "method": "textDocument/definition", "params": {"textDocument": {"uri": lsp_uri}, "position": {"line": 7, "character": 14}}},
            {"jsonrpc": "2.0", "id": 4, "method": "textDocument/documentSymbol", "params": {"textDocument": {"uri": lsp_uri}}},
            {"jsonrpc": "2.0", "id": 5, "method": "textDocument/formatting", "params": {"textDocument": {"uri": lsp_uri}, "options": {"tabSize": 4, "insertSpaces": True}}},
            {"jsonrpc": "2.0", "method": "textDocument/didChange", "params": {"textDocument": {"uri": lsp_uri, "version": 2}, "contentChanges": [{"text": lsp_bad}]}},
            {"jsonrpc": "2.0", "id": 6, "method": "shutdown", "params": {}},
            {"jsonrpc": "2.0", "method": "exit", "params": {}},
        ]
        lsp_env = os.environ.copy()
        lsp_env.update(env)
        lp = subprocess.run(
            [sys.executable, str(RAIN_CLI), "lsp"],
            cwd=REPO_ROOT,
            input=b"".join(frame(r) for r in reqs),
            capture_output=True,
            env=lsp_env,
            timeout=30,
        )
        if lp.returncode != 0:
            raise AssertionError(f"rain lsp exited {lp.returncode}: {lp.stderr.decode('utf-8', 'replace')}")
        buf = lp.stdout
        pos = 0
        msgs: List[dict] = []
        while pos < len(buf):
            hend = buf.find(b"\r\n\r\n", pos)
            if hend < 0:
                break
            hdr_text = buf[pos:hend].decode("ascii")
            clen = int(hdr_text.split(":", 1)[1].strip())
            body_start = hend + 4
            msgs.append(json.loads(buf[body_start : body_start + clen].decode("utf-8")))
            pos = body_start + clen
        by_id = {m["id"]: m for m in msgs if "id" in m}
        notifs = [m for m in msgs if m.get("method") == "textDocument/publishDiagnostics"]
        if not by_id.get(1, {}).get("result", {}).get("capabilities", {}).get("hoverProvider"):
            raise AssertionError(f"LSP initialize capabilities missing: {by_id.get(1)}")
        hover_val = by_id.get(2, {}).get("result", {}).get("contents", {}).get("value", "")
        if "helper" not in hover_val:
            raise AssertionError(f"LSP hover missing helper signature: {by_id.get(2)}")
        def_line = by_id.get(3, {}).get("result", {}).get("range", {}).get("start", {}).get("line")
        if def_line != 2:
            raise AssertionError(f"LSP definition expected line 2, got: {by_id.get(3)}")
        syms = [s.get("name") for s in by_id.get(4, {}).get("result", [])]
        if "helper" not in syms or "main" not in syms:
            raise AssertionError(f"LSP documentSymbol missing helper/main: {syms}")
        if not by_id.get(5, {}).get("result"):
            raise AssertionError(f"LSP formatting returned empty edits: {by_id.get(5)}")
        if len(notifs) < 2 or notifs[0]["params"]["diagnostics"] != []:
            raise AssertionError(f"LSP expected clean first diagnostics: {notifs}")
        bad_codes = [d.get("code") for d in notifs[-1]["params"]["diagnostics"]]
        if "R303" not in bad_codes:
            raise AssertionError(f"LSP unsaved didChange expected R303 diagnostic, got: {notifs[-1]}")

        local_lib = td / "local_lib"
        local_lib.mkdir()
        (local_lib / "add.rain").write_text("module Add\npub fn add_ten(x: Int) -> Int { return x +% 10 }\n")

        git_repo = td / "git_mul"
        git_repo.mkdir()
        (git_repo / "mul.rain").write_text("module Mul\npub fn mul_three(x: Int) -> Int { return x *% 3 }\n")
        git_env = {
            **os.environ,
            "GIT_AUTHOR_NAME": "Rain Test",
            "GIT_AUTHOR_EMAIL": "test@rain.local",
            "GIT_COMMITTER_NAME": "Rain Test",
            "GIT_COMMITTER_EMAIL": "test@rain.local",
        }
        subprocess.run(["git", "init", "-q"], cwd=git_repo, check=True, env=git_env)
        subprocess.run(["git", "add", "mul.rain"], cwd=git_repo, check=True, env=git_env)
        subprocess.run(["git", "commit", "-q", "-m", "init"], cwd=git_repo, check=True, env=git_env)
        git_rev = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=git_repo, text=True).strip()

        app_dir = td / "app"
        app_dir.mkdir()
        (app_dir / "rain.toml").write_text(
            f"[package]\nname = \"app\"\nversion = \"0.1.0\"\n\n"
            f"[dependencies]\n"
            f"local_lib = {{ path = \"../local_lib\" }}\n"
            f"git_mul = {{ git = \"file://{git_repo.resolve()}\", rev = \"{git_rev}\" }}\n"
        )
        (app_dir / "main.rain").write_text(
            "module App\n"
            "import local_lib.Add\n"
            "import git_mul.Mul\n"
            "fn main() -> Int {\n"
            "    print_int(Add.add_ten(Mul.mul_three(14)))\n"
            "    return 0\n"
            "}\n"
        )
        lk = subprocess.run(
            [sys.executable, str(RAIN_CLI), "lock", str(app_dir / "rain.toml")],
            cwd=app_dir,
            text=True,
            capture_output=True,
            env=lsp_env,
        )
        if lk.returncode != 0 or not (app_dir / "rain.lock").is_file():
            raise AssertionError(f"rain lock failed: {lk.stdout}\n{lk.stderr}")
        orig_lock = (app_dir / "rain.lock").read_text()
        if "git_mul" not in orig_lock or "local_lib" not in orig_lock:
            raise AssertionError(f"rain.lock missing dependencies:\n{orig_lock}")

        ar = subprocess.run(
            [sys.executable, str(RAIN_CLI), "run", "--sanitize", str(app_dir / "main.rain")],
            cwd=app_dir,
            text=True,
            capture_output=True,
            env=lsp_env,
        )
        if ar.returncode != 0 or ar.stdout.strip() != "52":
            raise AssertionError(f"locked path+git dep run failed: rc={ar.returncode} out={ar.stdout!r} err={ar.stderr!r}")

        pkgs = pathlib.Path(lsp_env["RAIN_CACHE_DIR"]) / "pkgs"
        digest = (pkgs / f"rev-{git_rev}.txt").read_text().strip()
        cached = pkgs / digest / "mul.rain"
        original = cached.read_bytes()
        cached.write_bytes(original + b"\n")
        changed = run_cmd([sys.executable, str(RAIN_CLI), "check", str(app_dir / "main.rain")],
                          env=lsp_env)
        cached.write_bytes(original)
        if changed.returncode == 0 or "lockfile integrity mismatch" not in changed.stderr:
            raise AssertionError(f"changed cached dependency was not detected: {changed.stderr}")

        (local_lib / "add.rain").write_text("module Add\npub fn add_ten(x: Int) -> Int { return x +% 99 }\n")
        tm = subprocess.run(
            [sys.executable, str(RAIN_CLI), "check", str(app_dir / "main.rain")],
            cwd=app_dir,
            text=True,
            capture_output=True,
            env=lsp_env,
        )
        if tm.returncode == 0 or "lockfile integrity mismatch" not in tm.stderr:
            raise AssertionError(f"expected path-dep tamper rejection, got rc={tm.returncode} err={tm.stderr!r}")
        (local_lib / "add.rain").write_text("module Add\npub fn add_ten(x: Int) -> Int { return x +% 10 }\n")

        (app_dir / "rain.lock").write_text(orig_lock.replace('sha256 = "', 'sha256 = "0000', 1))
        tm2 = subprocess.run(
            [sys.executable, str(RAIN_CLI), "check", str(app_dir / "main.rain")],
            cwd=app_dir,
            text=True,
            capture_output=True,
            env=lsp_env,
        )
        if tm2.returncode == 0 or "lockfile integrity mismatch" not in tm2.stderr:
            raise AssertionError(f"expected rain.lock hash tamper rejection, got rc={tm2.returncode} err={tm2.stderr!r}")

        qconst = td / "qual_const.rain"
        qconst.write_text("module QConst\nimport std.Math\nfn main() -> Int {\n    let x = Math.E\n    print_float(x)\n    return 0\n}\n")
        qcr = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(qconst)], env=env)
        if qcr.returncode == 0:
            raise AssertionError("expected Math.E qualified const to fail")
        qdiags = json.loads(qcr.stdout).get("diagnostics", [])
        if len(qdiags) != 1 or qdiags[0].get("code") != "R307" or "unqualified: write 'E'" not in qdiags[0].get("fix_hint", ""):
            raise AssertionError(f"expected single targeted R307 hint for Math.E, got: {qdiags}")

    gt = run_cmd([sys.executable, str(RAIN_CLI), "test", "--sanitize", "examples/workloads/http_gateway.rain"], env=env)
    if gt.returncode != 0 or "1 passed, 0 failed" not in gt.stdout:
        raise AssertionError(f"http_gateway test failed: {gt.stdout}\n{gt.stderr}")

    zero = run_cmd(
        [sys.executable, str(RAIN_CLI), "sim", "--mode", "test", "--seeds", "32", "--jobs", "8",
         "--rate", "0", "--sanitize", "--json", "examples/workloads/http_gateway.rain"],
        env=env,
    )
    if zero.returncode != 0:
        raise AssertionError(f"http_gateway zero-fault parity failed: {zero.stdout}\n{zero.stderr}")
    zp = json.loads(zero.stdout)
    if not zp["ok"] or zp["passed"] != 32 or zp["events_observed"] == 0 or zp["faults_injected"] != 0:
        raise AssertionError(f"http_gateway zero-fault parity unexpected payload: {zp}")

    gw_seeds = 100 if tier == "fast" else 5000
    gw_min_faults = 400 if tier == "fast" else 20000
    gs = run_cmd(
        [
            sys.executable,
            str(RAIN_CLI),
            "sim",
            "--jobs",
            "8",
            "--seeds",
            str(gw_seeds),
            "--faults",
            "net,files,clock,oom,sched,crash",
            "--rate",
            "15",
            "--sanitize",
            "--json",
            "examples/workloads/http_gateway.rain",
        ],
        env=env,
    )
    if gs.returncode != 0:
        raise AssertionError(f"http_gateway {gw_seeds}-seed VOPR failed: {gs.stdout}\n{gs.stderr}")
    gp = json.loads(gs.stdout)
    if not gp.get("ok") or gp.get("passed") != gw_seeds or gp.get("faults_injected", 0) < gw_min_faults:
        raise AssertionError(f"http_gateway {gw_seeds}-seed VOPR unexpected payload: {gp}")
    print(
        f"PASS [v0.6d LSP, rain.lock & HttpGateway {gw_seeds}-seed VOPR] rain inspect + stdio rain lsp "
        f"(hover/def/symbols/format/unsaved-diag) + path+git rain.lock tamper gates + "
        f"{gw_seeds}/{gw_seeds} HttpGateway VOPR ({gp['events_observed']} events, {gp['faults_injected']} faults)"
    )


def check_phase2_typed_errors_and_map_err(cache_dir: pathlib.Path) -> None:
    hits = []
    for path in sorted((REPO_ROOT / "std").glob("*.rain")):
        for lineno, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
            if line.startswith("pub fn ") and re.search(r"Result\([^)]*,\s*Int\)", line):
                hits.append(f"{path.name}:{lineno}: {line}")
    if hits:
        raise AssertionError("Public Result(..., Int) signatures remain in std/:\n" + "\n".join(hits))
    expected_enums = {
        "std/base64.rain": "pub enum Base64Error",
        "std/cli.rain": "pub enum CliError",
        "std/crypto.rain": "pub enum CryptoError",
        "std/fmt.rain": "pub enum FmtError",
        "std/http.rain": "pub enum HttpError",
        "std/json.rain": "pub enum JsonError",
        "std/log.rain": "pub enum LogError",
        "std/path.rain": "pub enum PathError",
        "std/rand.rain": "pub enum RandError",
        "std/regex.rain": "pub enum RegexError",
        "std/time.rain": "pub enum TimeError",
        "std/url.rain": "pub enum UrlError",
        "std/utf8.rain": "pub enum Utf8Error",
        "examples/tls_kit/tls.rain": "pub enum TlsError",
    }
    for rel, decl in expected_enums.items():
        text = (REPO_ROOT / rel).read_text(encoding="utf-8")
        if f"derive(Eq)\n{decl}" not in text:
            raise AssertionError(f"missing derive(Eq) {decl} in {rel}")
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1"}
    with tempfile.TemporaryDirectory(prefix="rain-maperr-") as td_s:
        td = pathlib.Path(td_s)
        pos = td / "map_err_pos.rain"
        pos.write_text(
            "module MapErrPos\n"
            "derive(Eq)\n"
            "enum E { Oom, Io(Int), Bad(Int) }\n"
            "fn to_io(c: Int) -> E { return E.Io(c) }\n"
            "fn mk_buf(n: Int) -> Result(ByteBuf, E) {\n"
            "    return map_err(buf_new(n), |e| { return E.Oom })\n"
            "}\n"
            "fn mk_bytes() -> Result(Bytes, E) {\n"
            "    with var b = try mk_buf(8) {\n"
            "        try map_err(buf_push_byte(inout b, 65), |e| { return E.Oom })\n"
            "        try map_err(buf_push_byte(inout b, 66), |e| { return E.Oom })\n"
            "        let sl = try map_err(buf_slice(read b, 0, buf_len(read b)), to_io)\n"
            "        return map_err(bytes_from_slice(sl), to_io)\n"
            "    } close buf_free(take b)\n"
            "}\n"
            "fn map_gen[T](r: Result(T, Int)) -> Result(T, E) {\n"
            "    return map_err(r, |c| { return E.Bad(c) })\n"
            "}\n"
            "fn main() -> Int {\n"
            "    var calls = 0\n"
            "    let r_ok: Result(Int, Int) = ok(40)\n"
            "    let m_ok = map_err(r_ok, |c| { calls = calls +% 1\n return E.Bad(c) })\n"
            "    let r_err: Result(Int, Int) = err(7)\n"
            "    let m_err = map_err(r_err, |c| { calls = calls +% 1\n return E.Bad(c) })\n"
            "    var total = calls\n"
            "    match mk_bytes() { ok(bs) => { total = total +% bytes_len(read bs) } err(_) => { return 1 } }\n"
            "    match m_ok { ok(v) => { total = total +% v } err(_) => { return 2 } }\n"
            "    match m_err { ok(_) => { return 3 } err(e) => { if Eq.eq(read e, read E.Bad(7)) { total = total +% 100 } } }\n"
            "    let er: Result(Int, Int) = err(9)\n"
            "    match map_gen(er) { ok(_) => { return 4 } err(e) => { if Eq.eq(read e, read E.Bad(9)) { total = total +% 10 } } }\n"
            "    print_int(total)\n"
            "    return 0\n"
            "}\n",
            encoding="utf-8",
        )
        run_pos = run_cmd([sys.executable, "-B", str(RAIN_CLI), "run", "--sanitize", str(pos)], env=env)
        if run_pos.returncode != 0 or run_pos.stdout.strip() != "153":
            raise AssertionError(f"map_err positive run failed: {run_pos.stdout} {run_pos.stderr}")
        neg_cases = [
            ("r105", "R105", "module N1\nfn main() -> Int { let k = 1\n let f = |x: Int| -> Int { return x +% k }\n let r: Result(Int, Int) = err(1)\n _ = map_err(r, |e| { return f })\n return 0 }\n"),
            ("r107", "R107", "module N2\nfn main() -> Int { let r = buf_new(8)\n let f = |e: Int| -> Int { if is_ok(read r) { return e }\n return 0 }\n let r2 = map_err(r, f)\n match r2 { ok(b) => { buf_free(b) } err(_) => {} }\n return 0 }\n"),
            ("r203", "R203", "module N3\nfn main() -> Int { let s = \"hi\"\n let r: Result(Int, Int) = err(1)\n _ = map_err(r, |e| { return s })\n return 0 }\n"),
            ("r501", "R501", "module N4\nfn bad() -> Result(Int, Int) { let r: Result(Int, Int) = err(1)\n return map_err(r, |e| { _ = clock_now_ms()\n return e }) }\nfn main() -> Int { return 0 }\n"),
            ("r606", "R606", "module N5\nfn bad(f: fn(Int) -> Int) -> Int { with cown c = 1 { when (inout c) { let r: Result(Int, Int) = err(c)\n _ = map_err(r, f) } }\n return 0 }\nfn main() -> Int { return 0 }\n"),
            ("r201", "R201", "module N6\nfn bad() -> Result(Int, Int) { let b = try map_err(pool_new(Int, 8), |e| { return e })\n return ok(1) }\nfn main() -> Int { return 0 }\n"),
        ]
        for label, code, src_txt in neg_cases:
            np = td / f"neg_{label}.rain"
            np.write_text(src_txt, encoding="utf-8")
            nr = run_cmd([sys.executable, "-B", str(RAIN_CLI), "check", "--json", str(np)], env=env)
            if nr.returncode == 0 or code not in {d["code"] for d in json.loads(nr.stdout)["diagnostics"]}:
                raise AssertionError(f"map_err negative {label} expected {code}: {nr.stdout} {nr.stderr}")
    print("PASS [v0.8b typed std/Tls errors + map_err] 0 Result(_, Int) in std/, 11 derive(Eq) error enums, linear-safe map_err + 6 negative gates")


def check_v09_phase0_runtime_archive(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    sys.path.insert(0, str(RAIN_CLI.parent))
    import rain
    rainc = rain.ensure_rainc(cache_dir)
    with tempfile.TemporaryDirectory(prefix="rain-v09-p0-") as tmpd:
        td = pathlib.Path(tmpd)
        fib_c = td / "fib.c"
        ec = run_cmd([str(rainc), "emit-c", "--mode", "bin", "examples/fibonacci.rain", "-o", str(fib_c)], env=env)
        if ec.returncode != 0:
            raise AssertionError(f"v0.9-0 emit-c fibonacci failed: {ec.stderr}")
        ctext = fib_c.read_text(encoding="utf-8")
        clines = ctext.splitlines()
        if '#include "rain_rt.h"' not in ctext or len(clines) > 200:
            raise AssertionError(f"v0.9-0 expected compact emitted C <= 200 lines, got {len(clines)}")
        br = run_cmd([sys.executable, "-B", str(RAIN_CLI), "build", "--release", "examples/fibonacci.rain"], env=env)
        if br.returncode != 0:
            raise AssertionError(f"v0.9-0 release build fibonacci failed: {br.stderr}")
        bin_p = pathlib.Path(br.stdout.strip().splitlines()[-1].removeprefix("BUILT "))
        size_b = bin_p.stat().st_size
        max_size_b = 65536 if sys.platform == "darwin" else 20480
        if size_b > max_size_b:
            raise AssertionError(
                f"v0.9-0 fibonacci --release binary bloated: {size_b} > {max_size_b} bytes"
            )
        rr = subprocess.run([str(bin_p)], text=True, capture_output=True, env=env, timeout=15)
        if rr.returncode != 0 or rr.stdout.splitlines() != ["55", "55", "832040"]:
            raise AssertionError(f"v0.9-0 fibonacci --release output mismatch: {rr.stdout!r} {rr.stderr!r}")
        rt_arcs = list((cache_dir / "runtime").glob("librain_rt-*.a"))
        if not rt_arcs:
            raise AssertionError("v0.9-0 expected cached runtime archive under cache_dir/runtime/")
    print(
        f"PASS [v0.9-0 runtime archive] fib.c={len(clines)} lines, "
        f"fib --release={size_b}B (<={max_size_b}B), {len(rt_arcs)} cached librain_rt archive(s)"
    )


def prewarm_seed_cache(seed_cache: pathlib.Path, workers: int) -> None:
    tools_dir = str(RAIN_CLI.parent)
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    import rain
    formal_dir = str(REPO_ROOT / "formal")
    if formal_dir not in sys.path:
        sys.path.insert(0, formal_dir)
    import check_certs

    (seed_cache / "toolchain").mkdir(parents=True, exist_ok=True)
    (seed_cache / "runtime").mkdir(parents=True, exist_ok=True)
    (seed_cache / "ifaces").mkdir(parents=True, exist_ok=True)
    (seed_cache / "objs").mkdir(parents=True, exist_ok=True)

    def build_compiler(sanitize: bool) -> pathlib.Path:
        sub = pathlib.Path(tempfile.mkdtemp(prefix="rain-prewarm-cc-"))
        try:
            built = rain.ensure_rainc(sub, sanitize=sanitize)
            dst = seed_cache / "toolchain" / built.name
            shutil.copy2(built, dst)
            return dst
        finally:
            shutil.rmtree(sub, ignore_errors=True)

    def build_rt(release: bool, sanitize: bool, sim: bool, tsan: bool) -> pathlib.Path:
        sub = pathlib.Path(tempfile.mkdtemp(prefix="rain-prewarm-rt-"))
        try:
            built = rain.ensure_runtime_archive(
                sub, release=release, sanitize=sanitize, sim=sim, tsan=tsan, pinned=set()
            )
            dst = seed_cache / "runtime" / built.name
            shutil.copy2(built, dst)
            return dst
        finally:
            shutil.rmtree(sub, ignore_errors=True)

    tasks: List[Callable[[], object]] = [
        lambda: build_compiler(False),
        lambda: build_compiler(True),
        lambda: build_rt(False, False, False, False),
        lambda: build_rt(True, False, False, False),
        lambda: build_rt(False, True, False, False),
        lambda: build_rt(False, True, True, False),
        lambda: build_rt(False, False, False, True),
        check_certs.ensure_raincore_olean,
    ]
    with ThreadPoolExecutor(max_workers=max(1, min(workers, len(tasks)))) as pool:
        futs = [pool.submit(fn) for fn in tasks]
        rainc_std = futs[0].result()
        for fut in futs[1:]:
            fut.result()

    std_mods = [
        "Base64", "Cli", "Crypto", "Fmt", "Http", "Json",
        "Log", "Math", "Path", "Rand", "Regex", "Sort",
        "Str", "Time", "Url", "Utf8",
    ]
    stub_dir = pathlib.Path(tempfile.mkdtemp(prefix="rain-prewarm-std-"))
    try:
        stub = stub_dir / "prewarm_std.rain"
        stub.write_text(
            "module PrewarmStd\n"
            + "".join(f"import std.{m}\n" for m in std_mods)
            + "fn main() -> Int { return 0 }\n",
            encoding="utf-8",
        )

        def build_std_mode(release: bool, sanitize: bool, sim: bool) -> None:
            sub = pathlib.Path(tempfile.mkdtemp(prefix="rain-prewarm-std-cache-"))
            try:
                clone_seed_cache(seed_cache, sub)
                rain.build_rain_target(
                    rainc_std,
                    sub,
                    stub,
                    "bin",
                    release=release,
                    sanitize=sanitize,
                    sim=sim,
                )
                for folder in ("ifaces", "objs"):
                    sdir = sub / folder
                    if not sdir.is_dir():
                        continue
                    for item in sdir.iterdir():
                        if not item.is_file():
                            continue
                        dst = seed_cache / folder / item.name
                        if not dst.exists():
                            tmp = dst.with_suffix(f".{os.getpid()}.{id(item)}.tmp")
                            shutil.copy2(item, tmp)
                            tmp.replace(dst)
            finally:
                shutil.rmtree(sub, ignore_errors=True)

        std_modes = [
            (False, False, False),
            (False, True, False),
            (True, False, False),
            (False, True, True),
        ]
        with ThreadPoolExecutor(max_workers=max(1, min(workers, len(std_modes)))) as pool:
            sfuts = [pool.submit(build_std_mode, rel, san, sim) for rel, san, sim in std_modes]
            for fut in sfuts:
                fut.result()
    finally:
        shutil.rmtree(stub_dir, ignore_errors=True)


def clone_seed_cache(seed_cache: pathlib.Path, worker_dir: pathlib.Path) -> pathlib.Path:
    for sub in ("toolchain", "runtime", "ifaces", "objs"):
        src_dir = seed_cache / sub
        if not src_dir.is_dir():
            continue
        dst_dir = worker_dir / sub
        dst_dir.mkdir(parents=True, exist_ok=True)
        for item in src_dir.iterdir():
            if not item.is_file():
                continue
            dst = dst_dir / item.name
            try:
                os.link(item, dst)
            except OSError:
                shutil.copy2(item, dst)
    return worker_dir


def run_isolated_job(
    seed_cache: pathlib.Path,
    label: str,
    fn: Callable[[pathlib.Path], None],
) -> Tuple[str, float]:
    t0 = time.monotonic()
    wdir = pathlib.Path(tempfile.mkdtemp(prefix="rain-worker-cache-"))
    try:
        clone_seed_cache(seed_cache, wdir)
        fn(wdir)
    finally:
        shutil.rmtree(wdir, ignore_errors=True)
    return label, time.monotonic() - t0


def check_cert_provenance_tamper(cache_dir: pathlib.Path) -> None:
    result = run_cmd(
        [sys.executable, "-B", "formal/check_certs.py", "--test-provenance-tamper"],
        env={"RAIN_CACHE_DIR": str(cache_dir)},
    )
    if result.returncode != 0:
        raise AssertionError(
            f"cert_provenance_tamper regressions: {result.stdout}\n{result.stderr}"
        )
    out = result.stdout.strip()
    if out:
        print(out, flush=True)


def run_subprocess_suite(suite: str, extra: List[str], cache_dir: pathlib.Path) -> None:
    result = run_cmd(
        [sys.executable, "-B", f"tests/{suite}", *extra],
        env={"RAIN_CACHE_DIR": str(cache_dir)},
    )
    if result.returncode != 0:
        raise AssertionError(f"{suite} regressions: {result.stdout}\n{result.stderr}")
    out = result.stdout.strip()
    if out:
        print(out, flush=True)


def run_command_gate(cmd: List[str], cache_dir: pathlib.Path | None, banner: str | None) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir)} if cache_dir is not None else None
    res = run_cmd(cmd, env=env)
    if res.returncode != 0:
        raise AssertionError(f"{' '.join(cmd)} failed:\n{res.stdout}\n{res.stderr}")
    if banner is not None:
        print(banner, flush=True)
    else:
        out = res.stdout.strip()
        if out:
            print(out, flush=True)


def main() -> int:
    t_start = time.monotonic()
    default_tier = os.environ.get("RAIN_TEST_TIER", "full")
    if default_tier not in ("fast", "full"):
        raise ValueError(f"invalid RAIN_TEST_TIER: {default_tier!r}")
    default_jobs = max(1, min(8, os.cpu_count() or 4))
    parser = argparse.ArgumentParser()
    parser.add_argument("--tier", choices=("fast", "full"), default=default_tier)
    parser.add_argument("--jobs", type=int, default=default_jobs)
    args = parser.parse_args()
    tier = args.tier
    workers = max(1, args.jobs)
    before = snapshot_repo_files()

    seed_cache = pathlib.Path(tempfile.mkdtemp(prefix="rain-seed-cache-"))
    try:
        prewarm_seed_cache(seed_cache, workers)

        def shared_wal_group(cdir: pathlib.Path) -> None:
            check_examples(cdir, only=WAL_EXAMPLES)
            check_inline_tests(cdir, only_wal=True)
            check_boc_multithread_tsan(cdir, only_wal=True)

        pure_examples = [
            "examples/fibonacci.rain",
            "examples/linear_ledger.rain",
            "examples/panic_free_math.rain",
            "examples/http_slice.rain",
            "examples/arena_graph.rain",
            "examples/multi_module/app.rain",
            "examples/boc_bank.rain",
            "examples/boc_parallel.rain",
            "examples/net_effects.rain",
            "examples/ffi_demo/app.rain",
            "examples/workloads/http_server.rain",
            "examples/wuffs_bounds.rain",
            "examples/ergonomics_v02.rain",
            "examples/region_memory_v02.rain",
            "examples/boc_retry_or.rain",
            "examples/sim_kv_cluster.rain",
            "examples/v03a_generics_wire.rain",
            "examples/v03c_isolate.rain",
            "examples/v04a_traits_luf.rain",
            "examples/v04b_map_set.rain",
            "examples/v05a_sso_for.rain",
            "examples/v05b_float_derive.rain",
            "examples/v05c_io_std.rain",
            "examples/v06a_closures.rain",
            "examples/v06b_os_caps.rain",
            "examples/v06c_std_http_math.rain",
            "examples/workloads/http_gateway.rain",
        ]
        ex_chunks = [set(pure_examples[i::3]) for i in range(3)]

        suites = [f"pr4_{s}.py" for s in ("loops", "emitter", "traits", "io", "library", "tooling")]
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr5_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr7_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr8_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr9_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr10_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr11_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr12_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr13_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr14_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr15_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr16_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr17_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr18_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr19_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr20_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr21_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr22_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr23_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr24_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr25_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr26_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr27_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr28_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr29_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr30_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr31_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr32_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr33_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr34_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr35_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr36_*.py"))
        suites += sorted(p.name for p in (REPO_ROOT / "tests").glob("pr37_*.py"))
        serial_suites = ("pr8_phase2_scale.py", "pr28_phase2c_stdlib_and_http.py")
        parallel_suites = [s for s in suites if s not in serial_suites]
        heavy_first = [
            "pr7_edge.py",
            "pr8_phase3_cli.py",
            "pr7_closure.py",
            "pr8_phase1.py",
            "pr9_containers.py",
            "pr7_tls.py",
            "pr7_spawn.py",
            "pr11_phase1_hygiene.py",
            "pr12_phase2_rigor.py",
            "pr13_phase3_runtime_tooling.py",
            "pr14_phase3_stdlib.py",
            "pr15_phase_a_dx.py",
            "pr16_phase_b1_dogfood.py",
            "pr17_phase_b2_ffi_dx.py",
            "pr18_v091_drain_gaps.py",
            "pr19_v010_ergonomics.py",
            "pr20_v011_mist_dogfood.py",
            "pr21_v012_batch_b_compiler.py",
            "pr22_phase1a_owned_containers.py",
            "pr23_phase1b_arrays_widths.py",
            "pr24_phase1c_container_ceilings.py",
            "pr25_phase1d_expr_fnptr_derive.py",
            "pr26_phase2a_generalized_ffi.py",
            "pr27_phase2b_embeddable_c_lib.py",
            "pr28_phase2c_stdlib_and_http.py",
            "pr29_phase3a_core_runtime_split.py",
            "pr30_phase3b_wasm_wasi.py",
            "pr31_phase_a_cown_cpu.py",
            "pr32_phase_b_streaming_json.py",
            "pr33_phase_c_swisstable.py",
            "pr34_phase_d_fast_cli.py",
            "pr35_phase_e_alloc_count.py",
            "pr36_v014_phase0_trust.py",
            "pr37_v014_phase1_ax.py",
            "pr38_perf_dx_sprint2.py",
            "pr8_phase3_repair.py",
            "pr8_phase2_certs.py",
            "pr10_phase0_soundness.py",
        ]
        ordered_suites = [s for s in heavy_first if s in parallel_suites] + [
            s for s in parallel_suites if s not in heavy_first
        ]
        edge_seeds = "100" if tier == "fast" else "5000"

        def run_kernel_check(_c: pathlib.Path) -> None:
            res = run_cmd(
                [sys.executable, "formal/kernel_check.py", "--test-tamper"],
                env={"RAIN_LEAN_JOBS": str(max(1, min(4, workers)))},
            )
            if res.returncode != 0:
                raise AssertionError(f"formal/kernel_check.py failed:\n{res.stdout}\n{res.stderr}")
            out = res.stdout.strip()
            if out:
                print(out, flush=True)

        jobs: List[Tuple[str, Callable[[pathlib.Path], None]]] = [
            ("formal/kernel_check.py", run_kernel_check),
            ("shared_wal_group", shared_wal_group),
            (
                "pr7_edge.py",
                lambda c, ex=["--seeds", edge_seeds]: run_subprocess_suite("pr7_edge.py", ex, c),
            ),
            ("pr9_containers.py", lambda c: run_subprocess_suite("pr9_containers.py", [], c)),
            ("negative_positive", check_negative_and_positive_cases),
            ("examples_chunk_0", lambda c, s=ex_chunks[0]: check_examples(c, only=s)),
            ("examples_chunk_1", lambda c, s=ex_chunks[1]: check_examples(c, only=s)),
            ("examples_chunk_2", lambda c, s=ex_chunks[2]: check_examples(c, only=s)),
            ("tsan_pure", lambda c: check_boc_multithread_tsan(c, only_wal=False)),
            ("inline_tests_pure", lambda c: check_inline_tests(c, only_wal=False)),
            ("cutoff_and_encap", check_cutoff_and_encapsulation),
            (
                "formal/tla/check_tla.py",
                lambda _c: run_command_gate(
                    [sys.executable, "formal/tla/check_tla.py"], None, None
                ),
            ),
            (
                "grammar/check_grammar.py",
                lambda c: run_command_gate(
                    [sys.executable, "grammar/check_grammar.py"],
                    c,
                    "PASS [M1.1 grammar] Bison IELR(1) 0 conflicts + differential src/parse.c parity",
                ),
            ),
        ]
        for suite in ordered_suites:
            if suite in ("pr7_edge.py", "pr9_containers.py"):
                continue
            jobs.append((suite, lambda c, s=suite: run_subprocess_suite(s, [], c)))

        jobs.extend([
            ("v06d_lsp_lock_gateway", lambda c: check_v06d_lsp_lock_and_gateway(c, tier)),
            ("v04d_resp_db_vopr", lambda c: check_v04d_resp_db_vopr_hammer(c, tier)),
            ("v05d_telemetry_vopr", lambda c: check_v05d_telemetry_vopr_hammer(c, tier)),
            ("deterministic_sim", lambda c: check_deterministic_sim(c, tier)),
            ("v04_adversarial", check_v04_adversarial_regressions),
            ("v06b_os_caps", check_v06b_os_caps),
            ("v06c_float_std", check_v06c_float_and_std),
            ("v05c_io_std_dwarf", check_v05c_io_std_and_dwarf),
            ("v04c_io_std_vopr", check_v04c_io_std_parallel_vopr),
            ("lean_diff_oracle", check_lean_differential_oracle),
            ("v03_adversarial", check_v03_adversarial_regressions),
            ("v06a_closures", check_v06a_closures),
            ("v05b_float_derive", check_v05b_float_and_derive),
            ("v05a_sso_for", check_v05a_sso_and_for),
            ("v04a_traits_luf", check_v04a_traits_and_luf),
            ("v04b_map_set", check_v04b_map_and_set),
            ("ffi_security", check_ffi_security_gates),
            ("agent_tooling", check_agent_tooling),
            ("phase2_typed_errors", check_phase2_typed_errors_and_map_err),
            ("v09_runtime_archive", check_v09_phase0_runtime_archive),
            ("test_docs_site.py", lambda c: run_subprocess_suite("test_docs_site.py", [], c)),
            ("test_audit.py", lambda c: run_subprocess_suite("test_audit.py", [], c)),
            ("test_proof_diag.py", lambda c: run_subprocess_suite("test_proof_diag.py", [], c)),
            ("test_twin_specs.py", lambda c: run_subprocess_suite("test_twin_specs.py", [], c)),
            (
                "test_diff_fuzz.py",
                lambda c: run_subprocess_suite("test_diff_fuzz.py", ["--count", "30"], c),
            ),
            ("cert_provenance_tamper", check_cert_provenance_tamper),
            ("lru_cache_eviction", lambda _c: check_lru_cache_eviction()),
            ("zero_comments", lambda _c: audit_zero_comments()),
            ("tiger_style", lambda _c: audit_tiger_style()),
        ])

        errors: List[str] = []
        timings: List[Tuple[float, str]] = []
        if workers == 1:
            for label, fn in jobs:
                lb, dt = run_isolated_job(seed_cache, label, fn)
                timings.append((dt, lb))
        else:
            with ThreadPoolExecutor(max_workers=workers) as pool:
                fut_map = {
                    pool.submit(run_isolated_job, seed_cache, label, fn): label
                    for label, fn in jobs
                }
                for fut in as_completed(fut_map):
                    label = fut_map[fut]
                    try:
                        lb, dt = fut.result()
                        timings.append((dt, lb))
                    except Exception as exc:
                        errors.append(f"[{label}] {exc}")
        if errors:
            raise AssertionError("Verification failures:\n" + "\n\n".join(errors))

        for s_suite in serial_suites:
            if s_suite in suites:
                lb, dt = run_isolated_job(
                    seed_cache,
                    s_suite,
                    lambda c, s=s_suite: run_subprocess_suite(s, [], c),
                )
                timings.append((dt, lb))
    finally:
        shutil.rmtree(seed_cache, ignore_errors=True)

    after = snapshot_repo_files()
    diff = sorted(after - before)
    if diff:
        raise AssertionError(f"Zero-repo-bloat violated! New files left in repo: {diff}")
    elapsed = time.monotonic() - t_start
    top = ", ".join(f"{lb}={dt:.1f}s" for dt, lb in sorted(timings, reverse=True)[:6])
    print(f"PASS [slowest jobs] {top}")
    print("PASS [zero-repo-bloat] 0 bytes of build artifacts created in repo")
    print(f"\nALL RAIN VERIFICATION CHECKS PASSED (tier={tier}, jobs={workers}, elapsed={elapsed:.1f}s)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
