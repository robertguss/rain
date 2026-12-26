import hashlib
import json
import os
import pathlib
import stat
import subprocess
import sys
import tempfile


ROOT = pathlib.Path(__file__).resolve().parents[1]
CLI = ROOT / "bin" / "rain"


def run_rain(env: dict, cwd: pathlib.Path, *args: object) -> subprocess.CompletedProcess:
    return subprocess.run(
        [str(CLI), *(str(a) for a in args)],
        cwd=cwd,
        env=env,
        text=True,
        capture_output=True,
    )


def make_env(cache_dir: pathlib.Path) -> dict:
    env = dict(os.environ)
    env["RAIN_CACHE_DIR"] = str(cache_dir)
    env["RAIN_CHECK_LEAKS"] = "1"
    env["UBSAN_OPTIONS"] = "halt_on_error=1"
    if sys.platform == "linux":
        env["ASAN_OPTIONS"] = "detect_leaks=1"
    else:
        env.pop("ASAN_OPTIONS", None)
    return env


def write_ffi_manifest(path: pathlib.Path, libs: list[dict]) -> None:
    path.write_text(json.dumps({"libraries": libs}, indent=2) + "\n", encoding="utf-8")


def test_multi_ffi_package_root_and_pin(root: pathlib.Path, env: dict) -> None:
    pkg_a = root / "pkg_a"
    pkg_b = root / "pkg_b"
    app = root / "app"
    for d in (pkg_a / "src", pkg_b / "src", app / "src"):
        d.mkdir(parents=True)

    (pkg_a / "rain.toml").write_text('[package]\nname = "pkg_a"\nsrc_dir = "src"\n')
    (pkg_a / "a_hdr.h").write_text("#define PKG_A_BIAS 7\n")
    (pkg_a / "a_shim.c").write_text(
        '#include <stdint.h>\n'
        '#include "a_hdr.h"\n'
        'double rain_a_fma(double a, double b, double c) {\n'
        '    return a * b + c + (double)PKG_A_BIAS;\n'
        '}\n'
        'void rain_a_scale(double *v, double factor) {\n'
        '    *v = (*v) * factor;\n'
        '}\n'
    )
    (pkg_a / "src" / "alpha.rain").write_text(
        "module Alpha\n"
        "extern fn rain_a_fma(a: Float64, b: Float64, c: Float64) -> Float64 with Ffi\n"
        "extern fn rain_a_scale(v: inout Float64, factor: Float64) -> Unit with Ffi\n"
        "pub fn compute(a: Float64, b: Float64, c: Float64) -> Float64 with Ffi {\n"
        "    var res = rain_a_fma(a, b, c)\n"
        "    rain_a_scale(inout res, 2.0)\n"
        "    return res\n"
        "}\n"
        'test "alpha_ffi_at_pkg_root" {\n'
        "    handle Ffi with AuditedFfi {\n"
        "        let v = compute(2.0, 3.0, 1.0)\n"
        "        expect_eq(float_to_bits(v), float_to_bits(28.0))\n"
        "    }\n"
        "    return ok(())\n"
        "}\n"
    )
    write_ffi_manifest(
        pkg_a / "rain.ffi.json",
        [
            {
                "name": "a_shim",
                "source": "a_shim.c",
                "sha256": "0" * 64,
                "headers": {"a_hdr.h": "0" * 64},
                "symbols": ["rain_a_fma", "rain_a_scale"],
            }
        ],
    )

    chk_stale = run_rain(env, pkg_a, "ffi", "pin", "--check")
    assert chk_stale.returncode == 1 and "out of date" in chk_stale.stderr, chk_stale
    pin_a = run_rain(env, pkg_a, "ffi", "pin")
    assert pin_a.returncode == 0 and "PINNED" in pin_a.stdout, pin_a
    assert stat.S_IMODE((pkg_a / "rain.ffi.json").stat().st_mode) == 0o644
    chk_ok = run_rain(env, pkg_a, "ffi", "pin", "--check")
    assert chk_ok.returncode == 0 and "OK" in chk_ok.stdout, chk_ok

    test_a = run_rain(env, pkg_a, "test", "--sanitize")
    assert test_a.returncode == 0 and "1 passed, 0 failed" in test_a.stdout, test_a

    (pkg_b / "rain.toml").write_text('[package]\nname = "pkg_b"\nsrc_dir = "src"\n')
    (pkg_b / "b_shim.c").write_text(
        "#include <stdint.h>\n"
        "int64_t rain_b_slice_sum(const uint8_t *ptr, uint32_t len) {\n"
        "    int64_t total = 0;\n"
        "    for (uint32_t i = 0u; i < len; i++) { total += (int64_t)ptr[i]; }\n"
        "    return total;\n"
        "}\n"
    )
    (pkg_b / "src" / "beta.rain").write_text(
        "module Beta\n"
        "extern fn rain_b_slice_sum[r](s: Slice(r)) -> Int with Ffi\n"
        "pub fn sum_slice[r](s: Slice(r)) -> Int with Ffi {\n"
        "    return rain_b_slice_sum(s)\n"
        "}\n"
        "pub fn sum_static() -> Int with Ffi {\n"
        '    return rain_b_slice_sum(str_slice("ABC"))\n'
        "}\n"
    )
    write_ffi_manifest(
        pkg_b / "rain.ffi.json",
        [
            {
                "name": "b_shim",
                "source": "b_shim.c",
                "sha256": "0" * 64,
                "symbols": ["rain_b_slice_sum"],
            }
        ],
    )
    assert run_rain(env, pkg_b, "ffi", "pin").returncode == 0

    (app / "rain.toml").write_text(
        '[package]\nname = "app"\nsrc_dir = "src"\n\n'
        '[dependencies]\npkg_a = { path = "../pkg_a" }\npkg_b = { path = "../pkg_b" }\n'
    )
    (app / "local_shim.c").write_text(
        "#include <stdint.h>\n"
        "int64_t rain_app_tag(void) { return 5; }\n"
    )
    write_ffi_manifest(
        app / "rain.ffi.json",
        [
            {
                "name": "local_shim",
                "source": "local_shim.c",
                "sha256": "0" * 64,
                "symbols": ["rain_app_tag"],
            }
        ],
    )
    assert run_rain(env, app, "ffi", "pin").returncode == 0

    (app / "src" / "main.rain").write_text(
        "module Main\n"
        "import pkg_a.Alpha\n"
        "import pkg_b.Beta\n"
        "extern fn rain_app_tag() -> Int with Ffi\n"
        "fn run_all() -> Result(Int, Int) with Ffi {\n"
        "    let f = Alpha.compute(2.0, 3.0, 1.0)\n"
        '    let raw = "xxABCyy"\n'
        "    let sub = try bytes_slice(read raw, 2, 3)\n"
        "    let s1 = Beta.sum_slice(sub)\n"
        "    let s2 = Beta.sum_static()\n"
        "    if s1 != 198 or s2 != 198 { return err(1) }\n"
        "    if float_to_bits(f) != float_to_bits(28.0) { return err(2) }\n"
        "    return ok(s1 +% rain_app_tag())\n"
        "}\n"
        "fn main() -> Int {\n"
        "    handle Ffi with AuditedFfi {\n"
        "        match run_all() {\n"
        "            ok(v) => {\n"
        "                print_int(v)\n"
        "                return 0\n"
        "            }\n"
        "            err(c) => {\n"
        "                return c\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n"
    )

    unpinned = run_rain(env, app, "build", "-o", str(root / "app_unpinned"))
    assert unpinned.returncode != 0 and "unpinned external FFI manifest" in unpinned.stderr, unpinned

    lk = run_rain(env, app, "lock")
    assert lk.returncode == 0, lk
    assert stat.S_IMODE((app / "rain.lock").stat().st_mode) == 0o644

    san = run_rain(env, app, "run", "--sanitize")
    assert san.returncode == 0 and san.stdout.strip() == "203", san
    rel = run_rain(env, app, "run", "--release")
    assert rel.returncode == 0 and rel.stdout.strip() == "203", rel

    (pkg_a / "README.md").write_text("# Docs added after lock\n")
    (pkg_a / ".DS_Store").write_bytes(b"\x00\x01finder")
    chk_docs = run_rain(env, app, "check")
    assert chk_docs.returncode == 0, chk_docs

    orig_hdr = (pkg_a / "a_hdr.h").read_text()
    (pkg_a / "a_hdr.h").write_text("#define PKG_A_BIAS 99\n")
    chk_tamper_h = run_rain(env, app, "check")
    assert chk_tamper_h.returncode != 0 and "lockfile integrity mismatch" in chk_tamper_h.stderr
    (pkg_a / "a_hdr.h").write_text(orig_hdr)

    doc_std = run_rain(env, app, "doc", "--json", "std.Json")
    assert doc_std.returncode == 0, doc_std
    std_payload = json.loads(doc_std.stdout)
    assert std_payload["ok"] and std_payload["modules"][0]["module"] == "Json"
    fn_names = {f["name"] for f in std_payload["modules"][0]["functions"]}
    assert "stringify" in fn_names and "parse" in fn_names

    doc_dep = run_rain(env, app, "doc", "--json", "pkg_a.Alpha")
    assert doc_dep.returncode == 0, doc_dep
    dep_payload = json.loads(doc_dep.stdout)
    assert dep_payload["modules"][0]["module"] == "Alpha"
    assert dep_payload["modules"][0]["functions"][0]["name"] == "compute"

    doc_missing = run_rain(env, app, "doc", "does.NotExist")
    assert doc_missing.returncode == 1 and "no .rain files or module found" in doc_missing.stderr, doc_missing

    orig_b = (pkg_b / "src" / "beta.rain").read_text()
    (pkg_b / "src" / "beta.rain").write_text(
        orig_b + "extern fn rain_a_fma(a: Float64, b: Float64, c: Float64) -> Float64 with Ffi\n"
    )
    assert run_rain(env, app, "lock").returncode == 0
    hijack = run_rain(env, app, "build", "-o", str(root / "app_hijack"))
    assert hijack.returncode != 0 and "not audited/pinned" in hijack.stderr, hijack
    (pkg_b / "src" / "beta.rain").write_text(orig_b)

    orig_b_ffi = (pkg_b / "rain.ffi.json").read_text()
    dup_spec = json.loads(orig_b_ffi)
    dup_spec["libraries"][0]["symbols"].append("rain_a_fma")
    (pkg_b / "rain.ffi.json").write_text(json.dumps(dup_spec, indent=2) + "\n")
    assert run_rain(env, app, "lock").returncode == 0
    dup = run_rain(env, app, "build", "-o", str(root / "app_dup"))
    assert dup.returncode != 0 and "duplicate FFI symbol" in dup.stderr, dup
    (pkg_b / "rain.ffi.json").write_text(orig_b_ffi)

    bad_pin_dir = root / "bad_pin"
    bad_pin_dir.mkdir()
    write_ffi_manifest(
        bad_pin_dir / "rain.ffi.json",
        [{"name": "esc", "source": "../escape.c", "sha256": "0" * 64, "symbols": []}],
    )
    esc = run_rain(env, bad_pin_dir, "ffi", "pin")
    assert esc.returncode != 0 and "escapes manifest directory" in esc.stderr, esc


def test_ffi_slice_negative_and_try_else_diags(root: pathlib.Path, env: dict) -> None:
    bad_ret = root / "bad_ffi_ret.rain"
    bad_ret.write_text(
        "module BadRet\n"
        "extern fn bad() -> Slice(static) with Ffi\n"
        "fn main() -> Int { return 0 }\n"
    )
    r1 = run_rain(env, root, "check", "--json", bad_ret)
    assert r1.returncode != 0, r1
    d1 = json.loads(r1.stdout)["diagnostics"]
    assert any(d["code"] == "R502" for d in d1), d1

    bad_mode = root / "bad_ffi_inout_slice.rain"
    bad_mode.write_text(
        "module BadMode\n"
        "extern fn bad[r](s: inout Slice(r)) -> Int with Ffi\n"
        "fn main() -> Int { return 0 }\n"
    )
    r2 = run_rain(env, root, "check", "--json", bad_mode)
    assert r2.returncode != 0, r2
    d2 = json.loads(r2.stdout)["diagnostics"]
    assert any(d["code"] == "R502" for d in d2), d2

    bad_alias = root / "bad_ffi_alias.rain"
    bad_alias.write_text(
        "module BadAlias\n"
        "extern fn mutate_with_slice[r](s: Slice(r), b: inout ByteBuf) -> Int with Ffi\n"
        "fn f() -> Result(Int, Int) with Ffi {\n"
        "    with var b = try buf_new(32) {\n"
        '        try buf_append_bytes(inout b, "hello")\n'
        "        let s = try buf_slice(read b, 0, 5)\n"
        "        return ok(mutate_with_slice(s, inout b))\n"
        "    } close buf_free(take b)\n"
        "}\n"
        "fn main() -> Int { return 0 }\n"
    )
    r3 = run_rain(env, root, "check", "--json", bad_alias)
    assert r3.returncode != 0, r3
    d3 = json.loads(r3.stdout)["diagnostics"]
    assert any(d["code"] == "R104" for d in d3), d3

    te_typo = root / "try_else_typo.rain"
    te_typo.write_text(
        "module TeTypo\n"
        "enum MyErr { Fail }\n"
        "fn f() -> Result(Int, MyErr) {\n"
        "    let x = try nonexistent_fn(1) else MyErr.Fail\n"
        "    return ok(1)\n"
        "}\n"
        "fn main() -> Int { return 0 }\n"
    )
    r4 = run_rain(env, root, "check", "--json", te_typo)
    assert r4.returncode != 0, r4
    d4 = json.loads(r4.stdout)["diagnostics"]
    assert len(d4) == 1 and d4[0]["code"] == "R308", f"expected single R308, got {d4}"
    assert "map_err" not in r4.stdout and "_rain_te" not in r4.stdout, d4

    te_nonres = root / "try_else_nonres.rain"
    te_nonres.write_text(
        "module TeNonRes\n"
        "enum MyErr { Fail }\n"
        "fn f() -> Result(Int, MyErr) {\n"
        "    _ = try 42 else MyErr.Fail\n"
        "    return ok(1)\n"
        "}\n"
        "fn main() -> Int { return 0 }\n"
    )
    r5 = run_rain(env, root, "check", "--json", te_nonres)
    assert r5.returncode != 0, r5
    d5 = json.loads(r5.stdout)["diagnostics"]
    assert len(d5) == 1 and d5[0]["code"] == "R306", f"expected single R306, got {d5}"
    assert "map_err" not in r5.stdout and "_rain_te" not in r5.stdout, d5

    te_both = root / "try_else_both.rain"
    te_both.write_text(
        "module TeBoth\n"
        "enum MyErr { Fail }\n"
        "fn f() -> Result(Int, MyErr) {\n"
        "    _ = try nonexistent_fn(1) else 99\n"
        "    return ok(1)\n"
        "}\n"
        "fn main() -> Int { return 0 }\n"
    )
    r6 = run_rain(env, root, "check", "--json", te_both)
    assert r6.returncode != 0, r6
    d6 = json.loads(r6.stdout)["diagnostics"]
    codes6 = [d["code"] for d in d6]
    assert codes6 == ["R308", "R306"], f"expected [R308, R306], got {d6}"
    assert all("map_err" not in d["message"] and "_rain_te" not in d["message"] for d in d6), d6


def test_lean_toolchain_pin() -> None:
    tc = (ROOT / "lean-toolchain").read_text(encoding="utf-8").strip()
    assert tc == "leanprover/lean4:v4.36.0", tc
    clean_env = dict(os.environ)
    clean_env.pop("ELAN_TOOLCHAIN", None)
    res = subprocess.run(
        ["lean", "--version"],
        cwd=ROOT,
        env=clean_env,
        text=True,
        capture_output=True,
        check=True,
    )
    assert "4.36.0" in res.stdout, res.stdout


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="rain-phase-b2-") as tmp:
        root = pathlib.Path(tmp)
        cache = pathlib.Path(os.getenv("RAIN_CACHE_DIR") or root / "cache").absolute()
        env = make_env(cache)
        test_multi_ffi_package_root_and_pin(root, env)
        test_ffi_slice_negative_and_try_else_diags(root, env)
        test_lean_toolchain_pin()
    print(
        "PASS [Phase B2 FFI & DX] multi-FFI composition + pkg-root discovery + rain ffi pin + "
        "Float64/Slice FFI ABI + build-inputs rain.lock (0644) + rain doc modules + "
        "non-cascading try-else diagnostics + lean-toolchain pin"
    )


if __name__ == "__main__":
    main()
