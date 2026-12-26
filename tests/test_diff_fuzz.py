import argparse
import concurrent.futures
import os
import pathlib
import random
import subprocess
import sys
import tempfile
from typing import List, Tuple

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "tests"))
sys.path.insert(0, str(REPO_ROOT / "tests"))

import _rain_test_util as rain_cli
import ref_eval


def gen_arith_expr(rng: random.Random, vnames: List[str], depth: int) -> str:
    if depth <= 0 or rng.random() < 0.35:
        if vnames and rng.random() < 0.7:
            return rng.choice(vnames)
        return str(rng.choice([-4096, -17, -1, 0, 1, 2, 7, 19, 255, 1024, 65535]))
    choice = rng.randint(0, 7)
    a = gen_arith_expr(rng, vnames, depth - 1)
    b = gen_arith_expr(rng, vnames, depth - 1)
    if choice == 0:
        return f"({a} +% {b})"
    if choice == 1:
        return f"({a} -% {b})"
    if choice == 2:
        return f"({a} *% {b})"
    if choice == 3:
        return f"({a} & {b})"
    if choice == 4:
        return f"({a} | {b})"
    if choice == 5:
        return f"({a} ^ {b})"
    if choice == 6:
        sh = rng.choice([0, 1, 2, 3, 5, 12, 31, 63])
        return f"({a} << {sh})"
    sh = rng.choice([0, 1, 2, 4, 8, 16, 31, 63])
    return f"({a} >> {sh})"


def gen_program(seed: int) -> str:
    rng = random.Random(seed)
    a0 = rng.randint(-5000, 5000)
    b0 = rng.randint(-5000, 5000)
    c0 = rng.randint(1, 200)
    d0 = rng.choice([-13, -5, -1, 0, 1, 3, 7, 11])
    loop_n = rng.randint(4, 14)
    for_lo = rng.randint(0, 4)
    for_hi = for_lo + rng.randint(3, 10)
    slice_n = rng.randint(4, 12)
    sub_lo = rng.randint(0, slice_n - 2)
    sub_hi = rng.randint(sub_lo + 1, slice_n)
    idx_k = rng.randint(0, sub_hi - sub_lo - 1)
    trap_code = rng.randint(20, 79)
    fail_errdefer = rng.choice([True, False])
    e1 = gen_arith_expr(rng, ["a", "b", "c"], 3)
    e2 = gen_arith_expr(rng, ["a", "b", "c", "x1"], 3)
    e3 = gen_arith_expr(rng, ["x1", "x2", "c"], 2)
    tag_choice = rng.randint(0, 2)
    u64_choice = rng.choice([0, 1, 42, 9223372036854775807, 9223372036854775808, 18446744073709551615])
    u32_seed = rng.choice([0, 1, 255, 65535, 2147483647, 4294967295])
    i8_seed = rng.choice([-128, -1, 0, 1, 127])
    u8_seed = rng.choice([0, 1, 127, 255])
    f32_seed = rng.choice([0.0, 1.5, -2.25, 16777216.0])
    init_list = [rng.randint(-100, 100) for _ in range(rng.randint(3, 7))]
    buf_bytes = [rng.randint(0, 255) for _ in range(slice_n)]

    lines: List[str] = [
        f"module Fuzz{seed}",
        "",
        "value struct Pair {",
        "    x: Int,",
        "    y: Int",
        "}",
        "",
        "enum Op {",
        "    Zero,",
        "    Add(Int),",
        "    Mix(Int, Int)",
        "}",
        "",
        "linear struct TraceTok {",
        "    id: Int",
        "}",
        "",
        "fn close_tok(t: take TraceTok) -> Unit {",
        "    let TraceTok { id: tid } = t",
        "    print_int(tid)",
        "}",
        "",
        "fn eval_op(op: Op, base: Int) -> Int {",
        "    var res = base",
        "    match op {",
        "        Op.Zero => {",
        "            res = res ^ 17",
        "        }",
        "        Op.Add(v) => {",
        "            res = res +% v",
        "        }",
        "        Op.Mix(p, q) => {",
        "            res = (res *% p) -% q",
        "        }",
        "    }",
        "    return res",
        "}",
        "",
        "fn checked_arith(x: Int, y: Int) -> Int {",
        "    if x >= -10000 and x <= 10000 and y >= -10000 and y <= 10000 {",
        "        let s = x + y",
        "        let d = x - y",
        "        let p = x * y",
        "        return (s +% d) ^ p",
        "    }",
        "    return x +% y",
        "}",
        "",
        "fn div_map(x: Int, y: Int, ecode: Int) -> Result(Int, Int) {",
        "    let q = try div_checked(x, y) else ecode",
        "    return ok(q)",
        "}",
        "",
        "fn rem_map(x: Int, y: Int, ecode: Int) -> Result(Int, Int) {",
        "    let r = try rem_checked(x, y) else ecode",
        "    return ok(r)",
        "}",
        "",
        "fn res_to_int(r: Result(Int, Int)) -> Int {",
        "    var out = 0",
        "    match r {",
        "        ok(v) => { out = v }",
        "        err(e) => { out = e }",
        "    }",
        "    return out",
        "}",
        "",
        "fn run_defer_flow(should_fail: Bool) -> Result(Int, Int) {",
        f"    let t1 = TraceTok {{ id: {100 + (seed % 50)} }}",
        "    defer close_tok(take t1)",
        f"    let t2 = TraceTok {{ id: {200 + (seed % 50)} }}",
        "    errdefer close_tok(take t2)",
        "    if should_fail {",
        f"        let _q = try div_checked({a0}, 0)",
        "        close_tok(take t2)",
        "        return ok(0)",
        "    }",
        "    close_tok(take t2)",
        f"    return ok({c0})",
        "}",
        "",
        "fn run_containers(seed_acc: Int) -> Result(Int, Int) {",
        "    var acc = seed_acc",
        "    with var xs = try list_new(Int, 8) {",
    ]
    for v in init_list:
        lines.append(f"        _ = try list_push(inout xs, {v})")
    lines += [
        "        let n0 = list_len(read xs)",
        "        if n0 > 1 {",
        "            let old0 = try list_get(read xs, 0)",
        "            _ = try list_set(inout xs, 0, old0 +% 13)",
        "            let popped = try list_pop(inout xs)",
        "            acc = acc +% popped",
        "        }",
        "        var idx = 0",
        "        while idx < list_len(read xs) {",
        "            let item = try list_get(read xs, idx)",
        "            acc = (acc *% 31) +% item",
        "            idx = idx +% 1",
        "        }",
        "    } close list_free(take xs)",
        f"    with var b = try buf_new({slice_n + 4}) {{",
    ]
    for bv in buf_bytes:
        lines.append(f"        _ = try buf_push_byte(inout b, {bv})")
    lines += [
        "        let sl = try buf_slice(read b, 0, buf_len(read b))",
        "        let slen = slice_len(sl)",
        f"        if {sub_lo} >= 0 and {sub_lo} <= {sub_hi} and {sub_hi} <= slen {{",
        f"            let sub = sl[{sub_lo} .. {sub_hi}]",
        "            let sub_len = slice_len(sub)",
        f"            if {idx_k} >= 0 and {idx_k} < sub_len {{",
        f"                acc = acc +% sub[{idx_k}]",
        "            }",
        "            var k = 0",
        "            while k < sub_len {",
        "                acc = acc ^ (sub[k] << (k & 7))",
        "                k = k +% 1",
        "            }",
        "        }",
        "    } close buf_free(take b)",
        "    return ok(acc)",
        "}",
        "",
        "fn make_u64_res(flag: Bool, v: u64) -> Result(u64, Int) {",
        "    if flag {",
        "        return ok(v)",
        "    }",
        "    return err(7)",
        "}",
        "",
        "fn run_widths_arrays_owned(u_in: u64, u32_in: u32, s8: i8, b8: u8, fv: f32) -> Result(u64, Int) {",
        "    let got = unwrap_or(make_u64_res(true, u_in), u64(9))",
        "    let got_fb = unwrap_or(make_u64_res(false, u_in), u64(9))",
        "    let picked = if got < u64(1000) {",
        "        yield got + u64(3)",
        "    } else {",
        "        yield got -% u64(5)",
        "    }",
        "    let mres = match make_u64_res(true, picked) {",
        "        ok(v) => { yield v +% got_fb }",
        "        err(_) => { yield u64(0) }",
        "    }",
        "    let tr32 = truncate(u32, mres)",
        "    let c16 = unwrap_or(cast_checked(u16, u32_in), u16(55))",
        "    var arr: [u32; 4] = [u32_in, tr32, u32(c16), u32(b8)]",
        "    let rep: [u32; 4] = [u32(11); 4]",
        "    arr[1] = arr[1] +% rep[2]",
        "    let s8_w = s8 +% i8(5)",
        "    var olist = try list_new(u32, 4)",
        "    _ = try list_push(inout olist, arr[0])",
        "    _ = try list_push(inout olist, arr[1])",
        "    _ = try list_push(inout olist, arr[2] ^ arr[3])",
        "    var acc32: u32 = u32(array_len(read arr))",
        "    var k = 0",
        "    while k < list_len(read olist) {",
        "        acc32 = (acc32 *% u32(31)) +% olist[k]",
        "        k = k +% 1",
        "    }",
        "    let fsum: f32 = fv + f32(1.25)",
        "    let fbits = f32_to_bits(fsum)",
        "    let nan32 = f32_from_bits(u32(2143289652))",
        "    let nan32_b = f32_to_bits(nan32)",
        "    let nan64 = float_from_bits(9221120237041095220)",
        "    let nan64_b = float_to_bits(nan64)",
        "    let z_u64 = (mres ^ u64(acc32)) +% u64(fbits) +% u64(nan32_b)",
        "    let tail = truncate(u64, nan64_b) +% truncate(u64, i64(s8_w))",
        "    return ok(z_u64 +% tail)",
        "}",
        "",
        "fn main() -> Int {",
        f"    var a = {a0}",
        f"    var b = {b0}",
        f"    let c = {c0}",
        f"    let x1 = {e1}",
        f"    let x2 = {e2}",
        f"    let x3 = {e3}",
        "    print_int(x1)",
        "    print_int(x2)",
        "    print_int(x3)",
        "    let ca = checked_arith(a, b)",
        "    print_int(ca)",
        f"    let q_ok = res_to_int(div_map(a, {d0}, -777))",
        f"    let r_ok = res_to_int(rem_map(b, {d0}, -888))",
        "    let min_i = -9223372036854775807 -% 1",
        "    let ovf_q = res_to_int(div_map(min_i, -1, -999))",
        "    let ovf_r = res_to_int(rem_map(min_i, -1, -998))",
        "    print_int(q_ok)",
        "    print_int(r_ok)",
        "    print_int(ovf_q)",
        "    print_int(ovf_r)",
        "    var acc = (x1 +% x2) ^ x3",
        "    var i = 0",
        f"    while i < {loop_n} {{",
        "        i = i +% 1",
        "        if (i & 3) == 1 {",
        "            continue",
        "        }",
        "        acc = acc +% (i *% 17)",
        f"        if i == {max(2, loop_n - 2)} {{",
        "            break",
        "        }",
        "    }",
        f"    for j in {for_lo} .. {for_hi} {{",
        "        acc = acc +% (j * 3 + 1)",
        "    }",
        "    print_int(acc)",
        f"    let pr = Pair {{ x: a, y: b }}",
    ]
    if tag_choice == 0:
        lines.append("    let op = Op.Zero")
    elif tag_choice == 1:
        lines.append("    let op = Op.Add(pr.x +% pr.y)")
    else:
        lines.append("    let op = Op.Mix(pr.x & 255, pr.y & 255)")
    lines += [
        "    let op_res = eval_op(op, acc)",
        "    print_int(op_res)",
        f"    let df1 = run_defer_flow({'true' if fail_errdefer else 'false'})",
        "    match df1 {",
        "        ok(v) => { print_int(v) }",
        "        err(e) => { print_int(0 -% e) }",
        "    }",
        f"    let df2 = run_defer_flow({'false' if fail_errdefer else 'true'})",
        "    match df2 {",
        "        ok(v) => { print_int(v) }",
        "        err(e) => { print_int(0 -% e) }",
        "    }",
        "    let cres = run_containers(op_res)",
        "    match cres {",
        "        ok(v) => { print_int(v) }",
        "        err(e) => { print_int(0 -% e) }",
        "    }",
        "    let iso_trap = isolate {",
        "        var trig = true",
        f"        if trig and (op_res & 1) == 0 {{ panic({trap_code}) }}",
        f"        if trig {{ panic({trap_code + 1}) }}",
        "        yield 0",
        "    }",
        "    match iso_trap {",
        "        ok(v) => { print_int(v) }",
        "        err(code) => { print_int(code) }",
        "    }",
        "    let iso_ok = isolate {",
        "        let z = checked_arith(12, 34)",
        "        yield z +% 5",
        "    }",
        "    match iso_ok {",
        "        ok(v) => { print_int(v) }",
        "        err(code) => { print_int(0 -% code) }",
        "    }",
        f"    let u_seed: u64 = {u64_choice}",
        f"    let u32_s: u32 = {u32_seed}",
        f"    let i8_s: i8 = {i8_seed}",
        f"    let u8_s: u8 = {u8_seed}",
        f"    let f32_s: f32 = f32({f32_seed})",
        "    match run_widths_arrays_owned(u_seed, u32_s, i8_s, u8_s, f32_s) {",
        "        ok(v) => { print_u64(v) }",
        "        err(e) => { print_int(e) }",
        "    }",
        "    return 0",
        "}",
        "",
    ]
    return "\n".join(lines)


def compile_and_run_one(
    idx: int,
    seed: int,
    rainc: pathlib.Path,
    cc: str,
    rt_san: pathlib.Path,
    rt_rel: pathlib.Path,
    tmp_dir: pathlib.Path,
) -> Tuple[int, str]:
    src = gen_program(seed)
    ref = ref_eval.eval_rain_source(src)
    pdir = tmp_dir / f"p_{idx}"
    pdir.mkdir(parents=True, exist_ok=True)
    rain_file = pdir / "prog.rain"
    c_file = pdir / "prog.c"
    san_bin = pdir / "prog_san"
    rel_bin = pdir / "prog_rel"
    rain_file.write_text(src, encoding="utf-8")

    ec = subprocess.run(
        [str(rainc), "emit-c", str(rain_file), "-o", str(c_file)],
        capture_output=True,
        text=True,
    )
    if ec.returncode != 0:
        raise AssertionError(f"seed={seed} rainc emit-c failed:\n{ec.stdout}\n{ec.stderr}\n{src}")

    inc = str(REPO_ROOT / "runtime")
    san_cmd = [
        cc,
        "-std=c17",
        "-O0",
        "-g",
        "-fsanitize=address,undefined",
        "-fno-omit-frame-pointer",
        "-I",
        inc,
        str(c_file),
        str(rt_san),
        "-o",
        str(san_bin),
        "-lm",
        "-lpthread",
    ]
    cs = subprocess.run(san_cmd, capture_output=True, text=True)
    if cs.returncode != 0:
        raise AssertionError(f"seed={seed} sanitize cc failed:\n{cs.stderr}")

    rel_cmd = [
        cc,
        "-std=c17",
        "-O3",
        "-DRAIN_RELEASE",
        "-I",
        inc,
        str(c_file),
        str(rt_rel),
        "-o",
        str(rel_bin),
        "-lm",
        "-lpthread",
    ]
    cr = subprocess.run(rel_cmd, capture_output=True, text=True)
    if cr.returncode != 0:
        raise AssertionError(f"seed={seed} release cc failed:\n{cr.stderr}")

    san_env = os.environ.copy()
    san_env["RAIN_CHECK_LEAKS"] = "1"
    san_env["UBSAN_OPTIONS"] = "halt_on_error=1"
    rs = subprocess.run([str(san_bin)], env=san_env, capture_output=True, text=True)
    rr = subprocess.run([str(rel_bin)], capture_output=True, text=True)

    if rs.returncode != ref.exit_code or rs.stdout != ref.stdout:
        raise AssertionError(
            f"3-way mismatch (ref vs --sanitize -O0) on seed={seed}:\n"
            f"  ref: rc={ref.exit_code} out={ref.stdout!r}\n"
            f"  san: rc={rs.returncode} out={rs.stdout!r} err={rs.stderr!r}"
        )
    if rr.returncode != ref.exit_code or rr.stdout != ref.stdout:
        raise AssertionError(
            f"3-way mismatch (ref vs --release -O3) on seed={seed}:\n"
            f"  ref: rc={ref.exit_code} out={ref.stdout!r}\n"
            f"  rel: rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}"
        )
    return seed, src


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--count", type=int, default=50)
    ap.add_argument("--seed", type=int, default=20260419)
    ap.add_argument("--workers", type=int, default=4)
    args = ap.parse_args()

    root = rain_cli.cache_root()
    rainc = rain_cli.ensure_rainc(root, sanitize=False)
    rt_san = rain_cli.ensure_runtime_archive(root, release=False, sanitize=True)
    rt_rel = rain_cli.ensure_runtime_archive(root, release=True, sanitize=False)
    cc = rain_cli.find_cc()

    first_src = ""
    with tempfile.TemporaryDirectory(prefix="rain_diff_fuzz_") as td:
        tmp_dir = pathlib.Path(td)
        seeds = [args.seed + i for i in range(args.count)]
        with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, args.workers)) as ex:
            futs = [
                ex.submit(compile_and_run_one, i, s, rainc, cc, rt_san, rt_rel, tmp_dir)
                for i, s in enumerate(seeds)
            ]
            for idx, fut in enumerate(futs):
                _s, src = fut.result()
                if idx == 0:
                    first_src = src

    good_ref = ref_eval.eval_rain_source(first_src)
    bad_ref = ref_eval.eval_rain_source(first_src, mutate_op=("^", "|"))
    assert bad_ref.stdout != good_ref.stdout, "negative self-check failed: operator mutation undetected"

    print(
        f"PASS [test_diff_fuzz] {args.count}/{args.count} programs agreed 3-way "
        f"(ref_eval == --sanitize -O0 == --release -O3) + 1 negative mutation check"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
