import json
import os
import pathlib
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "bin" / "rain"


def run_rain(args, cwd=None, env=None):
    full_env = dict(os.environ)
    if env:
        full_env.update(env)
    return subprocess.run(
        [str(RAIN), *args],
        cwd=cwd or REPO,
        env=full_env,
        text=True,
        capture_output=True,
    )


def git_commit_all(repo):
    subprocess.run(["git", "init", "-q"], cwd=repo, check=True)
    subprocess.run(["git", "config", "user.email", "test@rain.dev"], cwd=repo, check=True)
    subprocess.run(["git", "config", "user.name", "Rain Test"], cwd=repo, check=True)
    subprocess.run(["git", "add", "."], cwd=repo, check=True)
    subprocess.run(["git", "commit", "-q", "-m", "init"], cwd=repo, check=True)
    return subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=repo, text=True).strip()


def test_rf12_deep_fiber_stack_non_asan(tmp):
    src = """module DeepFiber

value struct Frame {
    a0: Int, a1: Int, a2: Int, a3: Int, a4: Int, a5: Int, a6: Int, a7: Int,
    b0: Int, b1: Int, b2: Int, b3: Int, b4: Int, b5: Int, b6: Int, b7: Int,
    c0: Int, c1: Int, c2: Int, c3: Int, c4: Int, c5: Int, c6: Int, c7: Int,
    d0: Int, d1: Int, d2: Int, d3: Int, d4: Int, d5: Int, d6: Int, d7: Int
}

fn recurse_deep(n: Int, acc: Int) -> Int {
    let f = Frame {
        a0: n, a1: acc, a2: n +% 1, a3: n +% 2, a4: n +% 3, a5: n +% 4, a6: n +% 5, a7: n +% 6,
        b0: n, b1: acc, b2: n +% 1, b3: n +% 2, b4: n +% 3, b5: n +% 4, b6: n +% 5, b7: n +% 6,
        c0: n, c1: acc, c2: n +% 1, c3: n +% 2, c4: n +% 3, c5: n +% 4, c6: n +% 5, c7: n +% 6,
        d0: n, d1: acc, d2: n +% 1, d3: n +% 2, d4: n +% 3, d5: n +% 4, d6: n +% 5, d7: n +% 6
    }
    if n <= 0 {
        return f.a1 +% f.d7
    }
    let sub = recurse_deep(n -% 1, acc +% 1)
    return sub +% (f.a0 & 1)
}

fn main() -> Int {
    with cown out = 0 {
        scope {
            spawn [out] {
                let v = recurse_deep(280, 0)
                when (inout out) {
                    out = v
                }
            }
        }
        let ans = when (read out) {
            yield out
        }
        print_int(ans)
    }
    return 0
}
"""
    f = tmp / "deep_fiber.rain"
    f.write_text(src)
    r_plain = run_rain(["run", str(f)])
    assert r_plain.returncode == 0, f"non-ASan deep fiber failed: {r_plain.stderr}"
    assert r_plain.stdout.strip() == "426", r_plain.stdout
    r_san = run_rain(["run", "--sanitize", str(f)])
    assert r_san.returncode == 0, f"ASan deep fiber failed: {r_san.stderr}"
    assert r_san.stdout.strip() == "426", r_san.stdout


def test_rf11_wire_diagnostic_mentions_floats(tmp):
    good = tmp / "wire_good.rain"
    good.write_text("module WireGood\nwire(le) struct Packet { a: u32, b: f32, c: f64 }\n")
    rg = run_rain(["check", "--json", str(good)])
    assert rg.returncode == 0, rg.stdout + rg.stderr

    bad = tmp / "wire_bad.rain"
    bad.write_text("module WireBad\nwire(le) struct Bad { flag: Bool }\n")
    rb = run_rain(["check", "--json", str(bad)])
    assert rb.returncode != 0
    diags = json.loads(rb.stdout)["diagnostics"]
    r303 = [d for d in diags if d["code"] == "R303"]
    assert r303, diags
    assert "f32" in r303[0]["message"] and "f64" in r303[0]["message"], r303[0]
    assert "f32" in r303[0]["fix_hint"] and "f64" in r303[0]["fix_hint"], r303[0]


def test_rf01_module_collision_diagnosed_at_check(tmp):
    self_dir = tmp / "rf01_self"
    self_dir.mkdir()
    m = self_dir / "math.rain"
    m.write_text("module Math\nimport std.Math\npub fn f(x: Float64) -> Float64 { return Math.cos(x) }\n")
    r_self = run_rain(["check", "--json", str(m)])
    assert r_self.returncode != 0
    diags = json.loads(r_self.stdout)["diagnostics"]
    assert any(d["code"] == "R401" and "collides" in d["message"] for d in diags), diags

    dup_dir = tmp / "rf01_dup"
    (dup_dir / "local").mkdir(parents=True)
    (dup_dir / "local" / "math.rain").write_text("module Math\npub fn custom() -> Int { return 7 }\n")
    main_dup = dup_dir / "main.rain"
    main_dup.write_text(
        "module Main\nimport local.Math\nimport std.Math\n"
        "fn main() -> Int { return Math.custom() }\n"
    )
    r_dup = run_rain(["check", "--json", str(main_dup)])
    assert r_dup.returncode != 0
    diags_dup = json.loads(r_dup.stdout)["diagnostics"]
    assert any(d["code"] == "R401" and "duplicate imported module name" in d["message"] for d in diags_dup), diags_dup

    ok_dir = tmp / "rf01_ok"
    ok_dir.mkdir()
    geom = ok_dir / "geometry.rain"
    geom.write_text(
        "module Geometry\nimport std.Math\n"
        "pub fn unit_x() -> Float64 { return Math.cos(0.0) }\n"
        "fn main() -> Int { if unit_x() == 1.0 { print_int(1) }\n return 0 }\n"
    )
    r_ok = run_rain(["run", str(geom)])
    assert r_ok.returncode == 0 and r_ok.stdout.strip() == "1", r_ok.stderr


def test_rf08_inspect_emits_builtin_references(tmp):
    src = """module BuiltinInspect

fn helper(x: Int) -> Int {
    return x +% 1
}

fn main() -> Int {
    let decoy = "print_int(999)"
    let n = bytes_len(read decoy)
    print_int(helper(n))
    print_float(1.5)
    bytes_print(read decoy)
    return 0
}
"""
    p = tmp / "builtin_inspect.rain"
    p.write_text(src)
    r = run_rain(["inspect", "--json", str(p)])
    assert r.returncode == 0, r.stderr
    info = json.loads(r.stdout)
    refs = info["references"]
    builtin_names = {x["name"] for x in refs if x["kind"] == "builtin" and x["def_module"] == "builtin"}
    assert {"print_int", "print_float", "bytes_print", "bytes_len"}.issubset(builtin_names), refs
    fn_names = {x["name"] for x in refs if x["kind"] == "function"}
    assert "helper" in fn_names, refs
    print_int_refs = [x for x in refs if x["name"] == "print_int"]
    assert len(print_int_refs) == 1 and print_int_refs[0]["line"] == 10, print_int_refs


def test_rf09_library_check_entry_and_git_subdir(tmp):
    lib_dir = tmp / "pure_lib"
    (lib_dir / "src").mkdir(parents=True)
    (lib_dir / "rain.toml").write_text('[package]\nname = "pure_lib"\nversion = "0.1.0"\nsrc_dir = "src"\n')
    (lib_dir / "src" / "a.rain").write_text("module A\npub fn add1(x: Int) -> Int { return x +% 1 }\n")
    (lib_dir / "src" / "b.rain").write_text("module B\nimport A\npub fn add2(x: Int) -> Int { return A.add1(A.add1(x)) }\n")
    r_lib = run_rain(["check", "--json"], cwd=lib_dir)
    assert r_lib.returncode == 0, r_lib.stdout + r_lib.stderr
    j_lib = json.loads(r_lib.stdout)
    assert j_lib["ok"] is True and len(j_lib["files"]) == 2, j_lib

    (lib_dir / "src" / "broken.rain").write_text("module Broken\npub fn bad() -> Int { return true }\n")
    r_bad_lib = run_rain(["check", "--json"], cwd=lib_dir)
    assert r_bad_lib.returncode != 0
    (lib_dir / "src" / "broken.rain").unlink()

    mono = tmp / "monorepo"
    sub_src = mono / "packages" / "sublib" / "src"
    sub_src.mkdir(parents=True)
    (mono / "README.md").write_text("root readme v1\n")
    (mono / "packages" / "sublib" / "rain.toml").write_text(
        '[package]\nname = "sublib"\nversion = "0.1.0"\nsrc_dir = "src"\nentry = "src/sublib.rain"\n'
    )
    (sub_src / "sublib.rain").write_text(
        "module Sublib\npub fn magic() -> Int { return 77 }\n"
        'test "sublib magic" { expect_eq(magic(), 77) }\n'
    )
    rev1 = git_commit_all(mono)

    r_audit = run_rain(["audit", "--json"], cwd=mono / "packages" / "sublib")
    assert r_audit.returncode == 0 and json.loads(r_audit.stdout)["ok"] is True, r_audit.stderr
    r_sim = run_rain(["sim", "--seeds", "5", "--json"], cwd=mono / "packages" / "sublib")
    assert r_sim.returncode == 0, r_sim.stdout + r_sim.stderr

    app = tmp / "consumer"
    (app / "src").mkdir(parents=True)
    (app / "rain.toml").write_text(
        f'[package]\nname = "consumer"\nversion = "0.1.0"\n\n'
        f'[dependencies]\nsublib = {{ git = "file://{mono}", rev = "{rev1}", subdir = "packages/sublib" }}\n'
    )
    (app / "src" / "main.rain").write_text(
        "module Main\nimport sublib.Sublib\n"
        "fn main() -> Int { print_int(Sublib.magic())\n return 0 }\n"
    )
    cache = pathlib.Path(os.getenv("RAIN_CACHE_DIR") or tmp / "cache").absolute()
    cache_env = {"RAIN_CACHE_DIR": str(cache)}
    r_lock = run_rain(["lock"], cwd=app, env=cache_env)
    assert r_lock.returncode == 0, r_lock.stderr
    lock_txt = (app / "rain.lock").read_text()
    assert f"#{rev1}:packages/sublib" in lock_txt, lock_txt
    r_run = run_rain(["run"], cwd=app, env=cache_env)
    assert r_run.returncode == 0 and r_run.stdout.strip() == "77", r_run.stderr

    (mono / "README.md").write_text("root readme v2\n")
    subprocess.run(["git", "add", "README.md"], cwd=mono, check=True)
    subprocess.run(["git", "commit", "-q", "-m", "readme"], cwd=mono, check=True)
    rev2 = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=mono, text=True).strip()
    app2 = tmp / "consumer2"
    (app2 / "src").mkdir(parents=True)
    (app2 / "rain.toml").write_text(
        f'[package]\nname = "consumer2"\nversion = "0.1.0"\n\n'
        f'[dependencies]\nsublib = {{ git = "file://{mono}", rev = "{rev2}", subdir = "packages/sublib" }}\n'
    )
    (app2 / "src" / "main.rain").write_text("module Main\nimport sublib.Sublib\nfn main() -> Int { return Sublib.magic() }\n")
    assert run_rain(["lock"], cwd=app2, env=cache_env).returncode == 0
    sha1 = [ln for ln in lock_txt.splitlines() if ln.startswith("sha256 = ")][0]
    sha2 = [ln for ln in (app2 / "rain.lock").read_text().splitlines() if ln.startswith("sha256 = ")][0]
    assert sha1 == sha2, (sha1, sha2)

    (mono / "packages" / "sym").symlink_to("sublib")
    subprocess.run(["git", "add", "packages/sym"], cwd=mono, check=True)
    subprocess.run(["git", "commit", "-q", "-m", "symlink"], cwd=mono, check=True)
    rev3 = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=mono, text=True).strip()
    bad_sym = tmp / "bad_sym"
    (bad_sym / "src").mkdir(parents=True)
    (bad_sym / "rain.toml").write_text(
        f'[package]\nname = "bad_sym"\nversion = "0.1.0"\n\n'
        f'[dependencies]\nsublib = {{ git = "file://{mono}", rev = "{rev3}", subdir = "packages/sym" }}\n'
    )
    (bad_sym / "src" / "main.rain").write_text("module Main\nfn main() -> Int { return 0 }\n")
    r_sym = run_rain(["lock"], cwd=bad_sym, env=cache_env)
    assert r_sym.returncode != 0 and "symlink" in r_sym.stderr, r_sym.stderr

    for bad_sub in ("../escape", "/abs/path", "packages//sublib", "packages/missing"):
        bad_app = tmp / f"bad_{abs(hash(bad_sub))}"
        (bad_app / "src").mkdir(parents=True)
        (bad_app / "rain.toml").write_text(
            f'[package]\nname = "bad"\nversion = "0.1.0"\n\n'
            f'[dependencies]\nsublib = {{ git = "file://{mono}", rev = "{rev1}", subdir = "{bad_sub}" }}\n'
        )
        (bad_app / "src" / "main.rain").write_text("module Main\nfn main() -> Int { return 0 }\n")
        r_b = run_rain(["lock"], cwd=bad_app, env=cache_env)
        assert r_b.returncode != 0, f"subdir {bad_sub!r} unexpectedly succeeded"


def test_rf06_rf07_http_crypto_json_and_mock_stdio_large_lines(tmp):
    src = """module DogfoodStdlib

import std.Http
import std.Crypto
import std.Json

fn run_stdio_large_line() -> Result(Int, Int) with Stdio {
    with var big = try buf_new(4200) {
        for i in 0 .. 4096 {
            _ = i
            try buf_push_byte(inout big, 65)
        }
        try buf_push_byte(inout big, 10)
        let sl = try buf_slice(read big, 0, buf_len(read big))
        let line_bytes = try bytes_from_slice(sl)
        _ = stdio_mock_push_input(read line_bytes)
        _ = stdio_mock_push_input(read line_bytes)
    } close buf_free(take big)
    with var out = try buf_new(4200) {
        let n = try stdio_read_line(inout out, 8192)
        if n != 4097 or buf_len(read out) != 4097 {
            return err(45)
        }
        if out[0] != 65 or out[4095] != 65 or out[4096] != 10 {
            return err(46)
        }
        return ok(n)
    } close buf_free(take out)
}

fn main() -> Int {
    let req = str_slice("GET / HTTP/1.1\\r\\nHost: h\\r\\nCookie: first=1\\r\\nX-Skip: y\\r\\ncookie: second=2\\r\\nCOOKIE: third=3\\r\\n\\r\\n")
    match Http.parse_request(req) {
        ok(v) => {
            var pos = 0
            var count = 0
            while true {
                match Http.header_get_from(v.headers_block, str_slice("cookie"), pos) {
                    ok(m) => {
                        count = count +% 1
                        pos = m.next_pos
                    }
                    err(_) => {
                        break
                    }
                }
            }
            if count != 3 {
                return 10
            }
            if is_ok(Http.header_get_from(v.headers_block, str_slice("cookie"), -1)) {
                return 11
            }
        }
        err(_) => {
            return 12
        }
    }
    match Crypto.sha1_hex(str_slice("dGhlIHNhbXBsZSBub25jZQ==258EAFA5-E914-47DA-95CA-C5AB0DC85B11")) {
        ok(h) => {
            if not bytes_eq(read h, "b37a4f2cc0624f1690f64606cf385945b2bec4ea") {
                return 20
            }
        }
        err(_) => {
            return 21
        }
    }
    match Json.parse(str_slice("{\\"a\\":1,\\"nested\\":{\\"k\\":1,\\"k\\":2}}")) {
        ok(doc) => {
            var dup = false
            match Json.has_duplicate_keys(read doc) {
                ok(b) => {
                    dup = b
                }
                err(_) => {
                    Json.free_doc(take doc)
                    return 30
                }
            }
            Json.free_doc(take doc)
            if not dup {
                return 31
            }
        }
        err(_) => {
            return 32
        }
    }
    match Json.parse(str_slice("{\\"a\\":1,\\"nested\\":{\\"k\\":1,\\"m\\":2}}")) {
        ok(doc) => {
            var dup = true
            match Json.has_duplicate_keys(read doc) {
                ok(b) => {
                    dup = b
                }
                err(_) => {
                    Json.free_doc(take doc)
                    return 33
                }
            }
            Json.free_doc(take doc)
            if dup {
                return 34
            }
        }
        err(_) => {
            return 35
        }
    }
    handle Stdio with MockStdio {
        match run_stdio_large_line() {
            ok(n) => {
                if n != 4097 {
                    return 47
                }
            }
            err(code) => {
                return code
            }
        }
        with cown fiber_ok = 0 {
            scope {
                spawn [fiber_ok] {
                    match run_stdio_large_line() {
                        ok(fn_len) => {
                            when (inout fiber_ok) {
                                fiber_ok = fn_len
                            }
                        }
                        err(_) => {
                        }
                    }
                }
            }
            let got_f = when (read fiber_ok) {
                yield fiber_ok
            }
            if got_f != 4097 {
                return 48
            }
        }
    }
    print_int(999)
    return 0
}
"""
    p = tmp / "dogfood_stdlib.rain"
    p.write_text(src)
    r = run_rain(["run", "--sanitize", str(p)])
    assert r.returncode == 0, f"stdlib/MockStdio test failed (rc={r.returncode}): {r.stdout}\n{r.stderr}"
    assert r.stdout.strip() == "999", r.stdout


def main():
    with tempfile.TemporaryDirectory(prefix="rain_pr20_") as td:
        tmp = pathlib.Path(td)
        test_rf12_deep_fiber_stack_non_asan(tmp)
        print("PASS test_rf12_deep_fiber_stack_non_asan")
        test_rf11_wire_diagnostic_mentions_floats(tmp)
        print("PASS test_rf11_wire_diagnostic_mentions_floats")
        test_rf01_module_collision_diagnosed_at_check(tmp)
        print("PASS test_rf01_module_collision_diagnosed_at_check")
        test_rf08_inspect_emits_builtin_references(tmp)
        print("PASS test_rf08_inspect_emits_builtin_references")
        test_rf09_library_check_entry_and_git_subdir(tmp)
        print("PASS test_rf09_library_check_entry_and_git_subdir")
        test_rf06_rf07_http_crypto_json_and_mock_stdio_large_lines(tmp)
        print("PASS test_rf06_rf07_http_crypto_json_and_mock_stdio_large_lines")
    print("ALL PR20 MIST DOGFOOD TESTS PASSED")


if __name__ == "__main__":
    main()
