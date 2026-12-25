import hashlib
import json
import os
import pathlib
import subprocess
import sys
import tempfile
from typing import Any, List

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"
INSTALL_PREFIX = REPO / "tools" / "install_prefix.py"
CHECK_CERTS = REPO / "formal" / "check_certs.py"


def run_rain(
    args: List[str],
    env: dict[str, str],
    cwd: pathlib.Path | None = None,
) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, "-B", str(RAIN), *args],
        text=True,
        capture_output=True,
        env=env,
        cwd=str(cwd) if cwd is not None else str(REPO),
    )


def test_w01_u64_interval_soundness(tmp: pathlib.Path, env: dict[str, str]) -> None:
    bad_add = tmp / "w01_u64_add.rain"
    bad_add.write_text(
        "module W01Add\n"
        "fn get_max() -> Result(u64, Int) {\n"
        "    let m: u64 = 18446744073709551615\n"
        "    return ok(m)\n"
        "}\n"
        "fn bad_try() -> Result(u64, Int) {\n"
        "    let x = try get_max()\n"
        "    return ok(x + 1)\n"
        "}\n",
        encoding="utf-8",
    )
    r1 = run_rain(["check", "--json", str(bad_add)], env)
    assert r1.returncode != 0, r1.stdout
    d1 = json.loads(r1.stdout)["diagnostics"]
    assert any(d["code"] == "R503" for d in d1), d1

    bad_unwrap = tmp / "w01_u64_unwrap.rain"
    bad_unwrap.write_text(
        "module W01Unwrap\n"
        "fn get_max() -> Result(u64, Int) {\n"
        "    let m: u64 = 18446744073709551615\n"
        "    return ok(m)\n"
        "}\n"
        "fn bad_cast() -> i64 {\n"
        "    let z: u64 = 0\n"
        "    let x = unwrap_or(get_max(), z)\n"
        "    return i64(x)\n"
        "}\n",
        encoding="utf-8",
    )
    r2 = run_rain(["check", "--json", str(bad_unwrap)], env)
    assert r2.returncode != 0, r2.stdout
    d2 = json.loads(r2.stdout)["diagnostics"]
    assert any(d["code"] == "R505" for d in d2), d2

    bad_match = tmp / "w01_u64_match.rain"
    bad_match.write_text(
        "module W01Match\n"
        "fn get_max() -> Result(u64, Int) {\n"
        "    let m: u64 = 18446744073709551615\n"
        "    return ok(m)\n"
        "}\n"
        "fn bad_m() -> i64 {\n"
        "    match get_max() {\n"
        "        ok(v) => { return i64(v) }\n"
        "        err(_) => { return 0 }\n"
        "    }\n"
        "}\n",
        encoding="utf-8",
    )
    r3 = run_rain(["check", "--json", str(bad_match)], env)
    assert r3.returncode != 0, r3.stdout
    d3 = json.loads(r3.stdout)["diagnostics"]
    assert any(d["code"] == "R505" for d in d3), d3

    good_u64 = tmp / "w01_u64_good.rain"
    good_u64.write_text(
        "module W01Good\n"
        "fn get_val() -> Result(u64, Int) {\n"
        "    let m: u64 = 9223372036854775808\n"
        "    return ok(m)\n"
        "}\n"
        "test \"guarded u64 and cast_checked\" {\n"
        "    let x = try get_val()\n"
        "    let c = cast_checked(i64, x)\n"
        "    expect(not is_ok(c))\n"
        "    let y = if x <= 18446744073709551610 { yield x + 5 } else { yield x }\n"
        "    let exp_y: u64 = 9223372036854775813\n"
        "    expect_eq(y, exp_y)\n"
        "}\n",
        encoding="utf-8",
    )
    r4 = run_rain(["test", "--json", "--sanitize", str(good_u64)], env)
    assert r4.returncode == 0, (r4.stdout, r4.stderr)
    assert json.loads(r4.stdout)["ok"] is True


def test_w02_diff_audit_doc_truth(tmp: pathlib.Path, env: dict[str, str]) -> None:
    rmiss = run_rain(["diff", "--json", str(tmp / "no1.rain"), str(tmp / "no2.rain")], env)
    assert rmiss.returncode == 1, (rmiss.returncode, rmiss.stdout)
    jmiss = json.loads(rmiss.stdout)
    assert jmiss["ok"] is False and jmiss["errors"], jmiss

    good = tmp / "w02_good.rain"
    good.write_text("module Good\npub fn f(x: Int) -> Int { return x }\n", encoding="utf-8")
    broken = tmp / "w02_bad.rain"
    broken.write_text("module Bad\npub fn f( -> Int { return 1 }\n", encoding="utf-8")
    rbad = run_rain(["diff", "--json", str(good), str(broken)], env)
    assert rbad.returncode == 1, rbad.stdout
    assert json.loads(rbad.stdout)["ok"] is False

    sys.path.insert(0, str(REPO / "tools"))
    import rain_mcp
    mres = rain_mcp.call_tool("rain_diff", {"old_path": str(good), "new_path": str(broken)})
    assert mres["isError"] is True, mres

    renamed = tmp / "w02_renamed.rain"
    renamed.write_text(
        "module Good\npub fn f(param_renamed: Int) -> Int { return param_renamed }\n",
        encoding="utf-8",
    )
    rren = run_rain(["diff", "--json", str(good), str(renamed)], env)
    assert rren.returncode == 0, rren.stderr
    jren = json.loads(rren.stdout)
    assert jren["ok"] is True and jren["breaking"] is False and not jren["pub_fns"]["changed"]

    mod2 = tmp / "w02_mod2.rain"
    mod2.write_text("module Other\npub fn f(x: Int) -> Int { return x }\n", encoding="utf-8")
    rmod = run_rain(["diff", "--json", str(good), str(mod2)], env)
    assert rmod.returncode == 0, rmod.stderr
    jmod = json.loads(rmod.stdout)
    assert jmod["breaking"] is True and jmod["module_changed"] is True

    c1 = tmp / "w02_c1.rain"
    c2 = tmp / "w02_c2.rain"
    c1.write_text(
        "module CAbi\nextern struct Priv { a: i32 }\n"
        "export fn take_p(p: Priv) -> i32 { return p.a }\n",
        encoding="utf-8",
    )
    c2.write_text(
        "module CAbi\nextern struct Priv { a: i32, b: i64 }\n"
        "export fn take_p(p: Priv) -> i32 { return p.a }\n",
        encoding="utf-8",
    )
    rc = run_rain(["diff", "--json", str(c1), str(c2)], env)
    assert rc.returncode == 0, rc.stderr
    jc = json.loads(rc.stdout)
    assert jc["breaking"] is True and jc["c_exports"]["changed"], jc

    s1 = tmp / "w02_s1.rain"
    s2 = tmp / "w02_s2.rain"
    s1.write_text(
        "module SMod\npub fn run(c: read Cown(Int)) -> Int { return 1 }\n",
        encoding="utf-8",
    )
    s2.write_text(
        "module SMod\npub fn run(c: read Cown(Int)) -> Int {\n"
        "    return when (read c) { yield c }\n"
        "}\n",
        encoding="utf-8",
    )
    rs = run_rain(["diff", "--json", str(s1), str(s2)], env)
    assert rs.returncode == 0, rs.stderr
    js = json.loads(rs.stdout)
    assert js["breaking"] is True and js["pub_fns"]["changed"], js

    f1 = tmp / "w02_f1.rain"
    f2 = tmp / "w02_f2.rain"
    f1.write_text("module FMod\npub fn run() -> Int { return 1 }\n", encoding="utf-8")
    f2.write_text(
        "module FMod\npub fn run() -> Int { handle Ffi with AuditedFfi { return 1 } }\n",
        encoding="utf-8",
    )
    rf = run_rain(["diff", "--json", str(f1), str(f2)], env)
    assert rf.returncode == 0, rf.stderr
    assert json.loads(rf.stdout)["capability_escalation"] is True

    af = run_rain(["audit", "--json", str(f2)], env)
    assert af.returncode == 0, af.stderr
    jaf = json.loads(af.stdout)
    assert len(jaf["ffi_handlers"]) == 1 and len(jaf["mock_handlers"]) == 0, jaf

    aud = tmp / "w02_aud.rain"
    aud.write_text(
        "module Aud\n"
        "pub const MASK: Int = 1 << 4\n"
        "pub trait Greeter { fn greet(self: Self) -> Int }\n"
        "pub struct S { v: Int }\n"
        "impl Greeter for S { fn greet(self: S) -> Int { return self.v } }\n"
        "pub fn fn_eff(cb: fn(Int) -> Int with Clock + Net) -> Int with Clock, Net {\n"
        "    return cb(1)\n"
        "}\n"
        "pub fn nested_clock(flag: Bool) -> Int {\n"
        "    let t: Int = if flag {\n"
        "        handle Clock with OsClock { yield clock_now_ms() }\n"
        "    } else {\n"
        "        yield 0\n"
        "    }\n"
        "    return t\n"
        "}\n"
        "export fn noisy(x: i32) -> i32 {\n"
        "    print_int(i64(x))\n"
        "    return x\n"
        "}\n"
        "test \"test handler isolation\" {\n"
        "    handle Clock with OsClock { _ = clock_now_ms() }\n"
        "    handle Clock with MockClock { _ = clock_now_ms() }\n"
        "}\n",
        encoding="utf-8",
    )
    ar = run_rain(["audit", "--json", str(aud)], env)
    assert ar.returncode == 0, (ar.stdout, ar.stderr)
    aj = json.loads(ar.stdout)
    assert aj["ok"] is True and aj["artifact_scope"] == "source_audit"
    assert aj["toolchain"]["target"] == "native" and aj["toolchain"]["rainc_sha256"]
    assert any(h["owner"] == "nested_clock" for h in aj["os_handlers"]), aj["os_handlers"]
    assert len(aj["test_handlers"]) == 2, aj["test_handlers"]
    assert len(aj["ambient_stdout_in_exports"]) == 1, aj["ambient_stdout_in_exports"]

    dummy_bin = tmp / "dummy.bin"
    dummy_bin.write_bytes(b"artifact-bytes")
    ar_bin = run_rain(["audit", "--json", "--binary", str(dummy_bin), str(aud)], env)
    assert ar_bin.returncode == 0, ar_bin.stderr
    aj_bin = json.loads(ar_bin.stdout)
    assert aj_bin["artifact_scope"] == "binary_audit"
    assert aj_bin["binary"]["sha256"] == hashlib.sha256(b"artifact-bytes").hexdigest()

    dr = run_rain(["doc", "--json", str(aud)], env)
    assert dr.returncode == 0, dr.stderr
    dj = json.loads(dr.stdout)["modules"][0]
    assert dj["traits"][0]["methods"] and dj["consts"][0]["value"] == "16" and dj["impls"]


def test_w03_generic_arrays_and_mangling(tmp: pathlib.Path, env: dict[str, str]) -> None:
    arr_gen = tmp / "w03_arr_gen.rain"
    arr_gen.write_text(
        "module W03Arr\n"
        "fn id[T](x: T) -> T { return x }\n"
        "fn pair_arr[T](x: T) -> [T; 2] { return [id(x), id(x)] }\n"
        "fn rep_arr[T](x: T) -> [T; 3] { return [id(x); 3] }\n"
        "fn call_pure(f: fn(Int) -> Int, x: Int) -> Int { return f(x) }\n"
        "fn call_clk(f: fn(Int) -> Int with Clock, x: Int) -> Int with Clock { return f(x) }\n"
        "fn wrap_fn[F](f: F, x: Int) -> Int { return x }\n"
        "fn add1(x: Int) -> Int { return x +% 1 }\n"
        "fn add_clk(x: Int) -> Int with Clock { return x +% clock_now_ms() }\n"
        "struct BoxA[T] { v: T }\n"
        "struct BoxB[T] { v: T }\n"
        "fn deep_id[T](x: T) -> T { return x }\n"
        "test \"generic arrays, fn sig mangling, and hash fallback\" {\n"
        "    let a = pair_arr(7)\n"
        "    let b = pair_arr(u8(9))\n"
        "    let c = rep_arr(i32(4))\n"
        "    expect_eq(a[0] +% a[1], 14)\n"
        "    expect_eq(i64(b[0]) +% i64(b[1]), 18)\n"
        "    expect_eq(i64(c[2]), 4)\n"
        "    handle Clock with MockClock {\n"
        "        let p1 = wrap_fn(add1, 5)\n"
        "        let p2 = wrap_fn(add_clk, 6)\n"
        "        expect_eq(p1 +% p2, 11)\n"
        "        expect_eq(call_pure(add1, 10) +% call_clk(add_clk, 20), 1031)\n"
        "    }\n"
        "    let d1 = deep_id(BoxA { v: BoxB { v: BoxA { v: BoxB { v: BoxA { v: 1 } } } } })\n"
        "    let d2 = deep_id(BoxA { v: BoxB { v: BoxA { v: BoxB { v: BoxA { v: u8(2) } } } } })\n"
        "    expect_eq(d1.v.v.v.v.v +% i64(d2.v.v.v.v.v), 3)\n"
        "}\n",
        encoding="utf-8",
    )
    r = run_rain(["test", "--json", "--sanitize", str(arr_gen)], env)
    assert r.returncode == 0, (r.stdout, r.stderr)
    assert json.loads(r.stdout)["ok"] is True

    r315 = tmp / "w03_r315.rain"
    r315.write_text(
        "module W03R315\n"
        "trait Show { fn show(self: read Self) -> Int }\n"
        "struct NoShow { x: Int }\n"
        "fn mk[T: Show](v: T) -> [Int; 1] { return [Show.show(read v)] }\n"
        "fn main() -> Int {\n"
        "    let a = mk(NoShow { x: 1 })\n"
        "    return a[0]\n"
        "}\n",
        encoding="utf-8",
    )
    rneg = run_rain(["check", "--json", str(r315)], env)
    assert rneg.returncode != 0, rneg.stdout
    diags = json.loads(rneg.stdout)["diagnostics"]
    assert any(d["code"] == "R315" for d in diags), diags


def test_w04_wasm_honest_contract(tmp: pathlib.Path, env: dict[str, str]) -> None:
    iso = tmp / "w04_iso.rain"
    iso.write_text(
        "module W04Iso\n"
        "fn main() -> Int {\n"
        "    let r = isolate { yield 42 }\n"
        "    return unwrap_or(r, 0)\n"
        "}\n",
        encoding="utf-8",
    )
    r_nat = run_rain(["check", "--json", str(iso)], env)
    assert r_nat.returncode == 0, r_nat.stdout
    r_w = run_rain(["check", "--json", "--target", "wasm32-wasip1", str(iso)], env)
    assert r_w.returncode != 0, r_w.stdout
    assert any(d["code"] == "R502" for d in json.loads(r_w.stdout)["diagnostics"])

    ping = tmp / "w04_ping.rain"
    ping.write_text(
        "module W04Ping\n"
        "test \"two-task retry handshake native only\" {\n"
        "    with cown gate = (0) {\n"
        "        scope {\n"
        "            spawn [gate] {\n"
        "                when (gate) {\n"
        "                    if gate < 1 { retry }\n"
        "                    gate = 2\n"
        "                }\n"
        "            }\n"
        "            spawn [gate] {\n"
        "                when (gate) { gate = 1 }\n"
        "                when (gate) {\n"
        "                    if gate < 2 { retry }\n"
        "                    gate = 3\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "        let done = when (read gate) { yield gate }\n"
        "        expect_eq(done, 3)\n"
        "    }\n"
        "}\n",
        encoding="utf-8",
    )
    rn = run_rain(["test", "--json", "--sanitize", str(ping)], env)
    assert rn.returncode == 0, (rn.stdout, rn.stderr)
    assert json.loads(rn.stdout)["ok"] is True
    rw = run_rain(["check", "--json", "--target", "wasm32-wasip1", str(ping)], env)
    assert rw.returncode != 0, rw.stdout
    assert any(d["code"] == "R607" for d in json.loads(rw.stdout)["diagnostics"])


def test_w05_stdlib_certs_and_installed_prefix(tmp: pathlib.Path, env: dict[str, str]) -> None:
    std_files = sorted((REPO / "std").glob("*.rain"))
    assert len(std_files) == 16
    for p in std_files:
        cf = tmp / f"{p.stem}.certs.json"
        r = run_rain(["check", "--emit-certs", str(cf), str(p)], env)
        assert r.returncode == 0, (p.name, r.stderr)
        vr = subprocess.run(
            [sys.executable, "-B", str(CHECK_CERTS), "--source", str(p), str(cf)],
            text=True,
            capture_output=True,
            env=env,
        )
        assert vr.returncode == 0, (p.name, vr.stdout, vr.stderr)

    pfx = tmp / "installed_prefix"
    ri = subprocess.run(
        [sys.executable, "-B", str(INSTALL_PREFIX), "--prefix", str(pfx)],
        text=True,
        capture_output=True,
        env=env,
    )
    assert ri.returncode == 0, (ri.stdout, ri.stderr)
    ext_src = tmp / "ext_verify.rain"
    ext_src.write_text(
        "module ExtVerify\n"
        "fn add_u8(a: u8, b: u8) -> u8 {\n"
        "    if a <= 100 and b <= 100 { return a + b }\n"
        "    return 0\n"
        "}\n"
        "fn main() -> Int { return i64(add_u8(20, 22)) }\n",
        encoding="utf-8",
    )
    ra = subprocess.run(
        [str(pfx / "bin" / "rain"), "audit", "--verify-lean", "--json", str(ext_src)],
        cwd=str(tmp),
        text=True,
        capture_output=True,
        env=env,
    )
    assert ra.returncode == 0, (ra.stdout, ra.stderr)
    ja = json.loads(ra.stdout)
    assert ja["ok"] is True and ja["wuffs_certs"]["lean_verified"] is True, ja


def test_w06_export_extern_ptr_and_nan_canon(tmp: pathlib.Path, env: dict[str, str]) -> None:
    lib_rain = tmp / "w06_lib.rain"
    lib_rain.write_text(
        "module W06Lib\n"
        "extern struct OpaqueTag {}\n"
        "extern struct Inner { f32v: f32 }\n"
        "extern struct Pack { x: f64, arr: [f64; 2], inn: Inner }\n"
        "export fn ptr_roundtrip(\n"
        "    p: ExternPtr(OpaqueTag),\n"
        "    r: read ExternPtr(OpaqueTag),\n"
        "    io: inout ExternPtr(OpaqueTag)\n"
        ") -> ExternPtr(OpaqueTag) {\n"
        "    if extern_ptr_is_null(r) {\n"
        "        io = p\n"
        "        return p\n"
        "    }\n"
        "    io = r\n"
        "    return r\n"
        "}\n"
        "export fn canon_pack(a: Pack, b: read Pack, c: inout Pack) -> Pack {\n"
        "    let out = Pack {\n"
        "        x: a.x,\n"
        "        arr: [b.arr[0], c.arr[1]],\n"
        "        inn: Inner { f32v: a.inn.f32v },\n"
        "    }\n"
        "    return out\n"
        "}\n",
        encoding="utf-8",
    )
    lib_out = tmp / "libw06.a"
    rb = run_rain(["build", "--lib", str(lib_rain), "-o", str(lib_out)], env)
    assert rb.returncode == 0, (rb.stdout, rb.stderr)
    hdr = tmp / "libw06.h"
    assert hdr.is_file()

    host_c = tmp / "host_w06.c"
    host_c.write_text(
        '#include "libw06.h"\n'
        "#include <assert.h>\n"
        "#include <stdint.h>\n"
        "#include <string.h>\n"
        "static double mk_d(uint64_t b) { double d; memcpy(&d, &b, 8); return d; }\n"
        "static uint64_t dbits(double d) { uint64_t b; memcpy(&b, &d, 8); return b; }\n"
        "static float mk_f(uint32_t b) { float f; memcpy(&f, &b, 4); return f; }\n"
        "static uint32_t fbits(float f) { uint32_t b; memcpy(&b, &f, 4); return b; }\n"
        "struct OpaqueTag { int sentinel; };\n"
        "int main(void) {\n"
        "    struct OpaqueTag t1 = {11}, t2 = {22};\n"
        "    OpaqueTag *p = &t1;\n"
        "    OpaqueTag *const r = &t2;\n"
        "    OpaqueTag *io = NULL;\n"
        "    OpaqueTag *res = ptr_roundtrip(p, &r, &io);\n"
        "    assert(res == &t2 && io == &t2);\n"
        "    uint64_t dirty64 = 0x7ff8000000001234ULL;\n"
        "    uint32_t dirty32 = 0x7fc01234U;\n"
        "    Pack a = { mk_d(dirty64), { mk_d(dirty64), mk_d(dirty64) }, { mk_f(dirty32) } };\n"
        "    Pack b = a;\n"
        "    Pack c = a;\n"
        "    Pack out = canon_pack(a, &b, &c);\n"
        "    assert(dbits(out.x) == 0x7ff8000000000000ULL);\n"
        "    assert(dbits(out.arr[0]) == 0x7ff8000000000000ULL);\n"
        "    assert(dbits(out.arr[1]) == 0x7ff8000000000000ULL);\n"
        "    assert(fbits(out.inn.f32v) == 0x7fc00000U);\n"
        "    assert(dbits(c.x) == 0x7ff8000000000000ULL);\n"
        "    assert(dbits(c.arr[0]) == 0x7ff8000000000000ULL);\n"
        "    assert(fbits(c.inn.f32v) == 0x7fc00000U);\n"
        "    assert(dbits(b.x) == dirty64);\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )
    cc = os.environ.get("CC", "clang")
    host_bin = tmp / "host_w06"
    rc = subprocess.run(
        [
            cc, "-std=c17", "-Wall", "-Wextra", "-Werror",
            "-I", str(tmp), str(host_c), str(lib_out), "-lm", "-pthread", "-o", str(host_bin),
        ],
        text=True,
        capture_output=True,
    )
    assert rc.returncode == 0, (rc.stdout, rc.stderr)
    rexe = subprocess.run([str(host_bin)], text=True, capture_output=True)
    assert rexe.returncode == 0, (rexe.stdout, rexe.stderr)

    host_cpp = tmp / "host_w06.cpp"
    host_cpp.write_text('#include "libw06.h"\nint main() { return 0; }\n', encoding="utf-8")
    rcpp = subprocess.run(
        [
            "clang++", "-std=c++20", "-Wall", "-Wextra", "-Werror",
            "-fsyntax-only", "-I", str(tmp), str(host_cpp),
        ],
        text=True,
        capture_output=True,
    )
    assert rcpp.returncode == 0, (rcpp.stdout, rcpp.stderr)


def test_w07_protocol_and_sim_shrink(tmp: pathlib.Path, env: dict[str, str]) -> None:
    noisy = tmp / "w07_noisy.rain"
    noisy.write_text(
        "module W07Noisy\n"
        "test \"prints stdout and fake json\" {\n"
        "    print_int(12345)\n"
        "    let fake = \"{\\\"ok\\\":false,\\\"fake\\\":1}\"\n"
        "    handle Stdio with OsStdio {\n"
        "        _ = stdio_write(read fake)\n"
        "    }\n"
        "    expect(true)\n"
        "}\n"
        "test \"a \\\"quoted\\\" case\" {\n"
        "    expect_eq(1, 1)\n"
        "}\n",
        encoding="utf-8",
    )
    for extra in (["--sanitize"], ["--target", "wasm32-wasip1"]):
        r = run_rain(["test", "--json", *extra, str(noisy)], env)
        assert r.returncode == 0, (extra, r.stdout, r.stderr)
        j = json.loads(r.stdout)
        assert j["ok"] is True and j["passed"] == 2 and j["failed"] == 0, (extra, j)

        rf = run_rain(["test", "--json", *extra, "--filter", '"quoted"', str(noisy)], env)
        assert rf.returncode == 0, (extra, rf.stdout, rf.stderr)
        jf = json.loads(rf.stdout)
        assert jf["ok"] is True and jf["passed"] == 1 and jf["skipped"] == 1, (extra, jf)

    u64f = tmp / "w07_u64.rain"
    u64f.write_text(
        "module W07U64\n"
        "test \"u64 expect_eq\" {\n"
        "    let a: u64 = 18446744073709551614\n"
        "    let b: u64 = 18446744073709551615\n"
        "    expect_eq(a, b)\n"
        "}\n",
        encoding="utf-8",
    )
    for extra in ([], ["--target", "wasm32-wasip1"]):
        ru = run_rain(["test", "--json", *extra, str(u64f)], env)
        assert ru.returncode == 1, (extra, ru.stdout, ru.stderr)
        t0 = json.loads(ru.stdout)["tests"][0]
        assert t0["expected"] == 18446744073709551615
        assert t0["actual"] == 18446744073709551614

    uncond = tmp / "w07_uncond.rain"
    uncond.write_text(
        "module W07Uncond\n"
        "test \"unconditional fail\" {\n"
        "    handle Clock with OsClock {\n"
        "        var i = 0\n"
        "        while i < 8 {\n"
        "            _ = clock_now_ms()\n"
        "            i = i +% 1\n"
        "        }\n"
        "    }\n"
        "    expect_eq(1, 2)\n"
        "}\n",
        encoding="utf-8",
    )
    rs = run_rain(
        ["sim", "--seeds", "1", "--faults", "clock", "--rate", "100", "--shrink", "--json",
         str(uncond)],
        env,
    )
    assert rs.returncode == 1, (rs.stdout, rs.stderr)
    js: dict[str, Any] = json.loads(rs.stdout)
    assert js["shrunk"]["minimal_mask"] == "0x0"
    assert js["shrunk"]["minimal_fault_count"] == 0

    bad_utf8 = tmp / "w07_bad_utf8.rain"
    bad_utf8.write_bytes(b"\xff\xfe\xfd")
    rb = run_rain(["check", str(bad_utf8)], env)
    assert rb.returncode == 1 and "Traceback" not in rb.stderr

    rsin = run_rain(["check", "/dev/stdin"], env)
    assert rsin.returncode == 1 and "Traceback" not in rsin.stderr


def main() -> int:
    env = os.environ.copy()
    env["RAIN_CHECK_LEAKS"] = "1"
    with tempfile.TemporaryDirectory(prefix="rain-pr31-phase0-") as td:
        tmp = pathlib.Path(td)
        test_w01_u64_interval_soundness(tmp, env)
        test_w02_diff_audit_doc_truth(tmp, env)
        test_w03_generic_arrays_and_mangling(tmp, env)
        test_w04_wasm_honest_contract(tmp, env)
        test_w05_stdlib_certs_and_installed_prefix(tmp, env)
        test_w06_export_extern_ptr_and_nan_canon(tmp, env)
        test_w07_protocol_and_sim_shrink(tmp, env)
    print(
        "PASS [v0.14 Phase 0 trust & soundness] W0.1 u64 intervals,"
        " W0.2 fail-closed diff/audit/doc, W0.3 generic arrays/mangling,"
        " W0.4 wasm R502/R607, W0.5 16/16 stdlib + prefix Lean audit,"
        " W0.6 ExternPtr/NaN export parity, W0.7 isolated test JSON + sim 0x0 shrink"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
