import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"


def run_rain(args, cwd=None, env=None):
    full_env = dict(os.environ)
    if env:
        full_env.update(env)
    return subprocess.run(
        [sys.executable, "-B", str(RAIN), *args],
        cwd=cwd or REPO,
        env=full_env,
        text=True,
        capture_output=True,
    )


def expect_diag(rainc, tmp, name, src, code):
    p = tmp / f"{name}.rain"
    p.write_text(src)
    r = subprocess.run([str(rainc), "check", "--json", str(p)], text=True, capture_output=True)
    assert r.returncode != 0, f"{name}: unexpectedly succeeded"
    diags = json.loads(r.stdout).get("diagnostics", [])
    codes = {d["code"] for d in diags}
    assert code in codes, f"{name}: expected {code}, got {codes}: {diags}"


def test_sim_and_mock_dir_exists(tmp):
    src = """module DirExistsTest
test "dir file_exists matches POSIX in sim and mock" {
    handle Files with MockFiles {
        try dir_create("/tmp/m_dir")
        expect(file_exists("/tmp/m_dir"))
        expect(file_exists("/tmp/m_dir/"))
        try dir_remove("/tmp/m_dir")
        expect(not file_exists("/tmp/m_dir"))
    }
    handle Files with OsFiles {
        if sim_is_active() {
            try dir_create("/tmp/s_dir")
            expect(file_exists("/tmp/s_dir"))
            expect(file_exists("/tmp/s_dir/"))
            try dir_remove("/tmp/s_dir")
            expect(not file_exists("/tmp/s_dir"))
        }
    }
}
"""
    p = tmp / "dir_exists.rain"
    p.write_text(src)
    r1 = run_rain(["test", "--sanitize", str(p)])
    assert r1.returncode == 0, f"mock dir_exists failed:\n{r1.stdout}\n{r1.stderr}"
    r2 = run_rain(["sim", "--seeds", "5", "--faults", "sched", "--sanitize", str(p)])
    assert r2.returncode == 0, f"sim dir_exists failed:\n{r2.stdout}\n{r2.stderr}"


def test_for_list_free_loans(tmp, rainc):
    src = """module ForFreeLoans
fn last_item() -> Result(Int, Int) {
    var last = 0
    with var xs = try list_new(Int, 4) {
        _ = try list_push(inout xs, 10)
        _ = try list_push(inout xs, 20)
        _ = try list_push(inout xs, 30)
        for sid in read xs {
            let copied = sid
            last = copied
        }
    } close list_free(take xs)
    return ok(last)
}
test "for over List(Int) copies Free value without region taint" {
    expect_eq(try last_item(), 30)
}
"""
    p = tmp / "for_free.rain"
    p.write_text(src)
    r = run_rain(["test", "--sanitize", str(p)])
    assert r.returncode == 0, f"for_free failed:\n{r.stdout}\n{r.stderr}"

    expect_diag(
        rainc,
        tmp,
        "for_mut_still_rejected",
        """module T
fn bad() -> Result(Int, Int) {
    with var xs = try list_new(Int, 4) {
        for x in read xs {
            _ = try list_push(inout xs, x)
        }
    } close list_free(take xs)
    return ok(0)
}
""",
        "R104",
    )


def test_lib_inline_test_os_handlers_and_missing_import(tmp):
    proj = tmp / "lib_os_test_proj"
    (proj / "src").mkdir(parents=True)
    (proj / "rain.toml").write_text('[package]\nname = "demo"\nentry = "src/main.rain"\n')
    (proj / "src" / "helper.rain").write_text("""module Helper
pub fn double_it(x: Int) -> Int {
    return x *% 2
}
test "library test may install real OS handlers" {
    handle Files with OsFiles {
        let td = try dir_temp()
        expect(file_exists(read td))
        try dir_remove(read td)
    }
}
""")
    (proj / "src" / "main.rain").write_text("""module Main
import Helper
fn main() -> Int {
    return Helper.double_it(21) -% 42
}
""")
    r_build = run_rain(["run"], cwd=proj)
    assert r_build.returncode == 0, f"lib_os_test build failed:\n{r_build.stdout}\n{r_build.stderr}"
    r_test = run_rain(["test", "--sanitize"], cwd=proj)
    assert r_test.returncode == 0, f"lib_os_test failed:\n{r_test.stdout}\n{r_test.stderr}"

    (proj / "src" / "bad_lib.rain").write_text("""module BadLib
pub fn sneak() -> Bool {
    handle Files with OsFiles {
        return file_exists("/tmp")
    }
}
""")
    (proj / "src" / "bad_main.rain").write_text("""module BadMain
import BadLib
fn main() -> Int {
    if BadLib.sneak() { return 0 }
    return 1
}
""")
    r_bad = run_rain(["check", str(proj / "src" / "bad_main.rain")], cwd=proj)
    assert r_bad.returncode != 0 and "R501" in (r_bad.stdout + r_bad.stderr), (
        f"expected R501 for library OS handler in fn: {r_bad.stdout}\n{r_bad.stderr}"
    )

    (proj / "src" / "missing_imp.rain").write_text("""module MissingImp
import DoesNotExist
fn main() -> Int {
    return DoesNotExist.foo()
}
""")
    r_miss = run_rain(["check", str(proj / "src" / "missing_imp.rain")], cwd=proj)
    combined = r_miss.stdout + r_miss.stderr
    assert r_miss.returncode != 0 and "module 'DoesNotExist' not found" in combined, (
        f"expected explicit missing-import error, got:\n{combined}"
    )


def test_when_read_captures_and_owned_yield(tmp, rainc):
    src = """module WhenErgonomics
struct Entry {
    tag: Bytes,
    n: Int
}
fn lookup_and_clone(
    c: Cown(Map(Bytes, Entry)),
    key: read Bytes,
    bias: Int
) -> Result(Bytes, Int) {
    var local_bias = bias +% 1
    let key_sl = try bytes_slice(read key, 0, bytes_len(read key))
    let res = when (read c) {
        match map_get(read c, read key) {
            ok(e) => {
                if e.n +% local_bias > 0 and slice_len(key_sl) > 0 {
                    yield bytes_clone(read e.tag)
                }
                yield err(2)
            }
            err(code) => {
                yield err(code)
            }
        }
    }
    return res
}
test "when reads outer Owned, Slice, and Free var and yields Owned Bytes cleanly" {
    var m0 = try map_new(Bytes, Entry, 8)
    _ = map_put(inout m0, "alpha", Entry {
        tag: "a-long-heap-allocated-bytes-payload-beyond-sso",
        n: 7
    })
    with cown mc = m0 {
        let k: Bytes = "alpha"
        let got = try lookup_and_clone(mc, read k, 3)
        expect(bytes_eq(read got, "a-long-heap-allocated-bytes-payload-beyond-sso"))
    } close map_free(take mc)
}
"""
    p = tmp / "when_ergo.rain"
    p.write_text(src)
    env = {"RAIN_CHECK_LEAKS": "1"}
    if sys.platform == "linux":
        env["ASAN_OPTIONS"] = "detect_leaks=1"
    r = run_rain(["test", "--sanitize", str(p)], env=env)
    assert r.returncode == 0, f"when_ergo failed:\n{r.stdout}\n{r.stderr}"

    expect_diag(
        rainc,
        tmp,
        "when_still_rejects_outer_inout",
        """module T
fn bump(x: inout Int) -> Unit { x = x +% 1 }
fn f() -> Unit {
    var n = 0
    with cown c = 1 {
        when (read c) { bump(inout n) }
    }
}
""",
        "R601",
    )
    expect_diag(
        rainc,
        tmp,
        "when_still_rejects_outer_take",
        """module T
fn eat(b: take Bytes) -> Int { return bytes_len(read b) }
fn f() -> Unit {
    let b: Bytes = "hi"
    with cown c = 1 {
        when (inout c) { c = eat(take b) }
    }
}
""",
        "R601",
    )
    expect_diag(
        rainc,
        tmp,
        "when_still_rejects_outer_cown",
        """module T
fn f() -> Unit {
    with cown a = 1 {
        with cown b = 2 {
            when (inout a) { a = cown_id(b) }
        }
    }
}
""",
        "R601",
    )


def test_bytes_clone_field_slice_and_stdio(tmp, rainc):
    src = """module BytesFieldStdio
struct Packet {
    header: Bytes,
    body: Bytes
}
fn slice_header[r](p: read[r] Packet) -> Result(Slice(r), Int) {
    return bytes_slice(read p.header, 1, 3)
}
fn main() -> Int {
    handle Stdio with OsStdio {
        let p = Packet {
            header: "XabcY",
            body: "heap-allocated-bytes-value-exceeding-sso-threshold"
        }
        match slice_header(read p) {
            err(_) => { return 1 }
            ok(sl) => {
                if not slice_eq(sl, str_slice("abc")) { return 2 }
            }
        }
        match bytes_clone(read p.body) {
            err(_) => { return 3 }
            ok(cloned) => {
                if not bytes_eq(read cloned, read p.body) { return 4 }
            }
        }
        _ = stdio_write_raw("raw-out:")
        _ = stdio_write("line-out")
        _ = stdio_write_err("err-line")
        _ = stdio_write_err_raw("raw-err")
    }
    handle Stdio with MockStdio {
        let before = stdio_mock_len()
        let n1 = stdio_write_raw("ab")
        let n2 = stdio_write_err("cde")
        let n3 = stdio_write_err_raw("f")
        if n1 != 2 or n2 != 3 or n3 != 1 or stdio_mock_len() -% before != 6 {
            return 5
        }
    }
    return 0
}
"""
    p = tmp / "bytes_stdio.rain"
    p.write_text(src)
    bin_p = tmp / "bytes_stdio_bin"
    rb = run_rain(["build", "--sanitize", "-o", str(bin_p), str(p)])
    assert rb.returncode == 0, f"bytes_stdio build failed:\n{rb.stdout}\n{rb.stderr}"
    env = dict(os.environ)
    env["RAIN_CHECK_LEAKS"] = "1"
    if sys.platform == "linux":
        env["ASAN_OPTIONS"] = "detect_leaks=1"
    rr = subprocess.run([str(bin_p)], env=env, text=True, capture_output=True)
    assert rr.returncode == 0, f"bytes_stdio rc={rr.returncode} stderr={rr.stderr}"
    assert rr.stdout == "raw-out:line-out\n", f"unexpected stdout: {rr.stdout!r}"
    assert rr.stderr == "err-line\nraw-err", f"unexpected stderr: {rr.stderr!r}"

    expect_diag(
        rainc,
        tmp,
        "temp_struct_field_slice_rejected",
        """module T
struct P { s: Bytes }
fn mk() -> P { return P { s: "abc" } }
fn f() -> Result(Int, Int) {
    let sl = try bytes_slice(read mk().s, 0, 2)
    return ok(slice_len(sl))
}
""",
        "R101",
    )
    expect_diag(
        rainc,
        tmp,
        "mut_struct_while_field_sliced_rejected",
        """module T
struct P { s: Bytes }
fn f() -> Result(Int, Int) {
    var p = P { s: "abcdef" }
    let sl = try bytes_slice(read p.s, 0, 3)
    p.s = "z"
    return ok(slice_len(sl))
}
""",
        "R104",
    )


def test_hex_try_else_arrow_and_std_str(tmp, rainc):
    src = """module PhaseB1Ergo

import std.Str

derive(Eq)
enum MyErr {
    Oom,
    Io(Int),
    Bad
}

wire(le) struct MiniFrame {
    magic: u32,
    tag: u8
}

fn fail_int(code: Int) -> Result(Int, Int) {
    return err(code)
}

fn unit_ok(flag: Bool) -> Result(Unit, Int) {
    if not flag {
        return err(7)
    }
    return ok(())
}

fn pipeline() -> Result(Int, MyErr) {
    with var b = try buf_new(32) else MyErr.Oom {
        try buf_push_byte(inout b, 0x41) else MyErr.Oom
        try buf_push_byte(inout b, 0X42) else MyErr.Oom
        let ch = try buf_byte_at(read b, 0) else MyErr.Oom
        let fr = MiniFrame { magic: 0xEDB88320, tag: truncate(u8, ch) }
        let res_u = unit_ok(true)
        try res_u else MyErr.Bad
        let sl = try buf_slice(read b, 0, buf_len(read b)) else MyErr.Oom
        if not Str.starts_with(sl, str_slice("AB")) {
            return err(MyErr.Bad)
        }
        let add = |x: Int, y: Int| => x +% y
        return ok(add(i64(fr.magic), i64(fr.tag)))
    } close buf_free(take b)
}

fn lazy_else_check() -> Result(Int, MyErr) {
    var hits = 0
    let make_err = || -> MyErr {
        hits = hits +% 1
        return MyErr.Bad
    }
    let u = unit_ok(true)
    try u else make_err()
    if hits != 0 {
        return err(MyErr.Oom)
    }
    return ok(0x7fffffffffffffff)
}

test "hex literals, try-else, statement try, arrow closures, Wuffs map_err, and std.Str" {
    let v = try map_err(pipeline(), |_| => 1)
    expect_eq(v, 3988292384 +% 65)
    let mv = try map_err(lazy_else_check(), |_| => 2)
    expect_eq(mv, 9223372036854775807)
    match map_err(fail_int(42), |c| => MyErr.Io(c)) {
        ok(_) => {
            expect(false)
        }
        err(e) => {
            expect(Eq.eq(read e, read MyErr.Io(42)))
        }
    }
    expect(Str.contains_ci(str_slice("Hello Rain"), str_slice("rain")))
}
"""
    p = tmp / "phase_b1_ergo.rain"
    p.write_text(src)
    rf = run_rain(["format", "--check", "--forbid-comments", str(p)])
    assert rf.returncode == 0, f"format check failed:\n{rf.stdout}\n{rf.stderr}"
    rt = run_rain(["test", "--sanitize", str(p)])
    assert rt.returncode == 0, f"phase_b1_ergo failed:\n{rt.stdout}\n{rt.stderr}"

    expect_diag(rainc, tmp, "bad_hex_overflow_u64", "module T\nfn f() -> u64 { return 0x10000000000000000 }\n", "R001")
    expect_diag(rainc, tmp, "bad_hex_overflow_i64", "module T\nfn f() -> Int { return 0x8000000000000000 }\n", "R303")
    expect_diag(rainc, tmp, "bad_hex_empty", "module T\nfn f() -> Int { return 0x }\n", "R001")
    expect_diag(rainc, tmp, "bad_hex_tail", "module T\nfn f() -> Int { return 0x1z }\n", "R001")
    expect_diag(
        rainc,
        tmp,
        "try_else_wrong_err_ty",
        """module T
enum E { A }
fn g() -> Result(Int, Int) { return err(1) }
fn f() -> Result(Int, Int) {
    let x = try g() else E.A
    return ok(x)
}
""",
        "R306",
    )


def main():
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="rain_pr16_b1_")).resolve()
    try:
        sys.path.insert(0, str(REPO / "tools"))
        import rain
        rainc = rain.ensure_rainc(rain.cache_root())
        test_sim_and_mock_dir_exists(tmp)
        test_for_list_free_loans(tmp, rainc)
        test_lib_inline_test_os_handlers_and_missing_import(tmp)
        test_when_read_captures_and_owned_yield(tmp, rainc)
        test_bytes_clone_field_slice_and_stdio(tmp, rainc)
        test_hex_try_else_arrow_and_std_str(tmp, rainc)
        print("PASS [pr16_phase_b1_dogfood] all Phase B1 fixes and ergonomics verified")
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    main()
