import json
import os
import pathlib
import shutil
import subprocess
import sys


ROOT = pathlib.Path(__file__).resolve().parent
REPO = ROOT.parent
BUILD = pathlib.Path("/tmp/rain-grammar-build")


def find_bison() -> str:
    hb = pathlib.Path("/opt/homebrew/opt/bison/bin/bison")
    if hb.is_file():
        return str(hb)
    found = shutil.which("bison")
    if not found:
        raise RuntimeError("GNU Bison 3.8+ not found")
    return found


def ensure_stage0_rainc() -> pathlib.Path:
    tests_dir = str(REPO / "tests")
    if tests_dir not in sys.path:
        sys.path.insert(0, tests_dir)
    import _rain_test_util as rain
    cache_env = os.environ.get("RAIN_CACHE_DIR")
    cache_root = pathlib.Path(cache_env) if cache_env else (BUILD / "cache")
    cache_root.mkdir(parents=True, exist_ok=True)
    return rain.ensure_rainc(cache_root)


def rainc_parse_codes(rainc: pathlib.Path, path: pathlib.Path) -> list[str]:
    r = subprocess.run(
        [str(rainc), "check", "--json", str(path)],
        text=True,
        capture_output=True,
    )
    if not r.stdout.strip():
        return ["R900"]
    data = json.loads(r.stdout)
    return [
        d["code"]
        for d in data.get("diagnostics", [])
        if d.get("code", "").startswith("R0")
    ]


def check_accept_case(
    bison_bin: pathlib.Path,
    rainc: pathlib.Path,
    path: pathlib.Path,
    label: str,
) -> bool:
    r = subprocess.run([str(bison_bin), str(path)], text=True, capture_output=True)
    if r.returncode != 0:
        print(f"FAIL {label} [bison]: {r.stderr.strip()}")
        return False
    codes = rainc_parse_codes(rainc, path)
    if codes:
        print(f"FAIL {label} [rainc drift]: parse errors {codes}")
        return False
    print(f"PASS {label}")
    return True


def check_reject_case(
    bison_bin: pathlib.Path,
    rainc: pathlib.Path,
    path: pathlib.Path,
    label: str,
) -> bool:
    r = subprocess.run([str(bison_bin), str(path)], text=True, capture_output=True)
    if r.returncode == 0:
        print(f"FAIL {label} [bison]: unexpectedly accepted")
        return False
    codes = rainc_parse_codes(rainc, path)
    if not codes:
        print(f"FAIL {label} [rainc drift]: unexpectedly parsed without R0xx error")
        return False
    first = r.stderr.strip().splitlines()[0]
    print(f"PASS {label} ({first}; rainc={codes[0]})")
    return True


def main() -> int:
    if BUILD.exists():
        shutil.rmtree(BUILD)
    BUILD.mkdir(parents=True, exist_ok=True)
    bison = find_bison()
    tab_c = BUILD / "rain.tab.c"
    tab_h = BUILD / "rain.tab.h"
    bin_path = BUILD / "rain_grammar"

    b_cmd = [
        bison,
        "-Werror",
        "-Wcounterexamples",
        f"--header={tab_h}",
        "-o",
        str(tab_c),
        str(ROOT / "rain.y"),
    ]
    bres = subprocess.run(b_cmd, text=True, capture_output=True)
    if bres.returncode != 0:
        print("FAIL [Bison LR(1)]:")
        print(bres.stdout)
        print(bres.stderr)
        return 1
    print("PASS [Bison LR(1)] 0 shift/reduce, 0 reduce/reduce conflicts")

    c_cmd = [
        "clang",
        "-std=c17",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-I",
        str(BUILD),
        str(tab_c),
        str(ROOT / "lex.c"),
        "-o",
        str(bin_path),
    ]
    cres = subprocess.run(c_cmd, text=True, capture_output=True)
    if cres.returncode != 0:
        print("FAIL [C17 compile]:", cres.stderr)
        return 1
    print("PASS [C17 compile] clean under -Wall -Wextra -Werror")

    rainc = ensure_stage0_rainc()
    failures = 0
    accept_count = 0
    reject_count = 0
    accept_dir = ROOT / "fixtures" / "accept"
    reject_dir = ROOT / "fixtures" / "reject"
    for p in sorted(accept_dir.glob("*.rain")):
        accept_count += 1
        if not check_accept_case(bin_path, rainc, p, f"accept/{p.name}"):
            failures += 1
    for sub in ("examples", "std"):
        sub_dir = REPO / sub
        if sub_dir.is_dir():
            for p in sorted(sub_dir.rglob("*.rain")):
                rel = p.relative_to(sub_dir).as_posix()
                accept_count += 1
                if not check_accept_case(bin_path, rainc, p, f"{sub}/{rel}"):
                    failures += 1
    for p in sorted(reject_dir.glob("*.rain")):
        reject_count += 1
        if not check_reject_case(bin_path, rainc, p, f"reject/{p.name}"):
            failures += 1
    inline_accepts = [
        (
            "errdefer_and_match_read",
            "module T\nenum E { A, B(Int) }\n"
            "fn f(x: read E) -> Result(Int, Int) {\n"
            "    var xs = try list_new(Int, 4)\n"
            "    errdefer list_free(take xs)\n"
            "    match read x { E.A => { list_free(take xs)\n return ok(0) }\n"
            "        E.B(n) => { list_free(take xs)\n return ok(n) } }\n"
            "}\n",
        ),
        (
            "errdefer_mod_closer",
            "module T\nfn f() -> Result(Int, Int) {\n"
            "    let a = try list_new(Int, 2)\n"
            "    errdefer M.drop_it(take a)\n"
            "    return ok(0)\n"
            "}\n",
        ),
        (
            "arrays_and_u64_syntax",
            "module T\n"
            "const N: Int = 4\n"
            "const K: [u32; 4] = [0x428a2f98, 1, 2, 3,]\n"
            "fn f[r](a: read [u8; N], b: read[r] [u8; 4], c: inout [u64; 2]) -> [u32; 4] {\n"
            "    let w: [u64; 2] = [0xffffffffffffffff; 2]\n"
            "    let xs = list_new([List(Int); 2], 4)\n"
            "    _ = a\n    _ = b\n    _ = c\n    _ = w\n    _ = xs\n"
            "    return K\n"
            "}\n",
        ),
        (
            "expr_if_match_and_fn_effects",
            "module T\n"
            "struct H { cb: fn(Int) -> Int with Files + Clock }\n"
            "fn mk() -> (fn(Int) -> Int with Stdio + Clock) {\n"
            "    return |x: Int| -> Int with Stdio, Clock => x\n"
            "}\n"
            "fn f(c: Bool, r: Result(Int, Int)) -> Int {\n"
            "    let xs = list_new(fn(Int) -> Int with Clock, 2)\n"
            "    let a = if c {\n"
            "        yield 1\n"
            "    } else if not c {\n"
            "        yield match read r { ok(v) => { yield v } err(e) => { yield e } }\n"
            "    } else {\n"
            "        yield 0\n"
            "    }\n"
            "    _ = xs\n"
            "    return match r {\n"
            "        ok(v) => { yield if v > a { yield v } else { yield a } }\n"
            "        err(_) => { yield 0 }\n"
            "    }\n"
            "}\n",
        ),
        (
            "extern_struct_and_extern_c_fn",
            "module T\n"
            "pub extern struct DbTag {}\n"
            "derive(Eq, Clone, Json)\n"
            "pub extern struct Vec2 {\n"
            "    x: f32,\n"
            "    y: f32,\n"
            "    cb: extern \"C\" fn(ExternPtr(DbTag), i32) -> i32,\n"
            "}\n"
            "extern fn c_get_cb(\n"
            "    h: inout ExternPtr(DbTag),\n"
            ") -> extern \"C\" fn(read Vec2) -> Unit with Ffi\n"
            "fn use_null() -> Int {\n"
            "    let p = extern_ptr_null(DbTag)\n"
            "    let f = extern_fn_null(extern \"C\" fn(i32) -> Unit)\n"
            "    let xs = list_new(extern \"C\" fn(i32) -> i32, 2)\n"
            "    _ = p\n    _ = f\n    _ = xs\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "export_fn_decls",
            "module T\n"
            "extern struct CtxTag {}\n"
            "extern struct Vec2i { x: i32, y: i32 }\n"
            "export fn c_ping() -> Unit {}\n"
            "export fn c_hash_slice[r](\n"
            "    s: Slice(r),\n"
            "    ctx: ExternPtr(CtxTag),\n"
            "    io: inout Vec2i,\n"
            ") -> i32 with Panic {\n"
            "    _ = ctx\n"
            "    io.x = io.x +% i32(1)\n"
            "    return truncate(i32, slice_len(s))\n"
            "}\n",
        ),
        (
            "int_and_float64_scalar_casts",
            "module T\n"
            "fn widen(a: u32, b: f32) -> Float64 {\n"
            "    let x: Int = Int(a)\n"
            "    let y: Float64 = Float64(b)\n"
            "    let xs = list_new(Int, 4)\n"
            "    _ = cast_checked(Int, x)\n"
            "    _ = add_checked(Int(a), 1)\n"
            "    _ = xs\n"
            "    return y\n"
            "}\n",
        ),
    ]
    for aname, asrc in inline_accepts:
        ap = BUILD / f"{aname}.rain"
        ap.write_text(asrc)
        accept_count += 1
        if not check_accept_case(bin_path, rainc, ap, f"inline_accept/{aname}"):
            failures += 1
    inline_rejects = [
        ("method_call_expr", "module T\nfn main() -> Int { let x = 1\n return x.foo(2) }\n"),
        ("upper_call_expr", "module T\nfn main() -> Int { return Foo(1) }\n"),
        ("postfix_dot_upper", "module T\nfn main() -> Int { let x = 1\n return x.Bar }\n"),
        ("empty_module", "module Empty\n"),
        (
            "try_non_call_stmt",
            "module T\nfn main() -> Result(Int, Int) { try -1\n return ok(0) }\n",
        ),
        ("bad_str_escape", "module T\nfn main() -> Int { let s = \"a\\qb\"\n return 0 }\n"),
        ("bad_hex_empty", "module T\nfn main() -> Int { return 0x }\n"),
        ("bad_hex_tail", "module T\nfn main() -> Int { return 0x1g }\n"),
        ("bad_hex_overflow", "module T\nfn main() -> Int { return 0x10000000000000000 }\n"),
        ("bad_dec_overflow", "module T\nfn main() -> Int { return 18446744073709551616 }\n"),
        ("bad_empty_array_lit", "module T\nfn main() -> Int { let a = []\n return 0 }\n"),
        ("bad_array_type_no_len", "module T\nfn main(a: [u32;]) -> Int { return 0 }\n"),
        ("bad_semi_stmt", "module T\nfn main() -> Int { let x = 1;\n return x }\n"),
        ("try_try_unparen", "module T\nfn f() -> Result(Int, Int) { return ok(try try ok(1)) }\n"),
        ("errdefer_no_take", "module T\nfn f() -> Int { errdefer close_it(x)\n return 0 }\n"),
        ("errdefer_block", "module T\nfn f() -> Int { errdefer { return 0 }\n return 0 }\n"),
        ("match_inout", "module T\nfn f(x: Int) -> Int { match inout x { _ => { return 0 } } }\n"),
        (
            "if_expr_no_else",
            "module T\nfn f(c: Bool) -> Int { let x = if c { yield 1 }\n return x }\n",
        ),
        (
            "if_expr_in_binop",
            "module T\nfn f(c: Bool) -> Int { return 1 + if c { yield 1 } else { yield 2 } }\n",
        ),
        (
            "extern_bad_abi_str",
            "module T\nfn f(cb: extern \"Rust\" fn(i32) -> i32) -> Int { return 0 }\n",
        ),
        (
            "extern_c_fn_with_effects",
            "module T\nfn f() -> Int {\n"
            "    let cb: extern \"C\" fn(i32) -> i32 with Files = extern_fn_null(Int)\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "bad_extern_decl",
            "module T\nextern const X: Int = 1\n",
        ),
        (
            "pub_export_fn",
            "module T\npub export fn f(x: i32) -> i32 { return x }\n",
        ),
        (
            "export_extern_fn",
            "module T\nexport extern fn f(x: i32) -> i32 with Ffi\n",
        ),
        (
            "export_struct_decl",
            "module T\nexport struct S { x: i32 }\n",
        ),
    ]
    for rname, rsrc in inline_rejects:
        rp = BUILD / f"{rname}.rain"
        rp.write_text(rsrc)
        reject_count += 1
        if not check_reject_case(bin_path, rainc, rp, f"inline_reject/{rname}"):
            failures += 1
    shutil.rmtree(BUILD, ignore_errors=True)
    if failures == 0:
        print(
            f"PASS [differential syntax parity] Bison IELR(1) and src/parse.c agreed on "
            f"{accept_count} accept and {reject_count} reject cases"
        )
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
