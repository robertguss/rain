import json
import os
import pathlib
import subprocess
import sys
import tempfile


ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import _rain_test_util as rain


def verify_debug_objects(td, cache):
    modules = []
    for name in ("first", "second"):
        d = td / name
        d.mkdir()
        mod = d / "app.rain"
        mod.write_text("module App\nfn main() -> Int {\n    return 0\n}\n")
        modules.append(mod)
    env = dict(os.environ, RAIN_CACHE_DIR=str(cache))
    before = set((cache / "objs").glob("*.o")) if (cache / "objs").is_dir() else set()
    paths = []
    for idx, mod in enumerate(modules):
        out_bin = td / f"bin_{idx}"
        subprocess.run([str(rain.RAIN_BIN), "build", str(mod), "-o", str(out_bin)], env=env, check=True)
        after = set((cache / "objs").glob("*.o"))
        new_objs = sorted(after - before)
        assert new_objs, f"expected new debug object for {mod}"
        paths.append(new_objs[-1])
        before = after
    assert paths[0] != paths[1], "debug objects from different source paths cannot be reused"
    for obj, mod in zip(paths, modules):
        cmd = (["xcrun", "dwarfdump", "--debug-line"] if sys.platform == "darwin"
               else ["readelf", "--debug-dump=rawline"])
        table = subprocess.check_output([*cmd, str(obj)], text=True)
        assert mod.name in table and any(
            str(directory) in table and str(mod.parent.relative_to(directory)) in table
            for directory in mod.parent.parents
        ), table[:2000]
    compiler = rain.ensure_rainc(cache)
    app = td / "app.rain"
    app.write_text("module App\nimport Lib\nfn main() -> Int { return Lib.pick(1) }\n")
    out = td / "out.c"
    for mod in modules:
        lib = mod.with_name("lib.rain")
        lib.write_text("module Lib\n\n\npub fn pick[T](x: read T) -> Int {\n    return 17\n}\n")
        iface = rain.ensure_iface(compiler, cache, lib, [], debug_lines=True)
        subprocess.run([compiler, "emit-c", "--emit-lines", "-I", iface, app, "-o", out], check=True)
        assert f'#line 5 "{lib}"' in out.read_text(), "generic needs its defining source location"


def verify_private_impls(td):
    old, new = td / "old.rain", td / "new.rain"
    old.write_text("module A\nimpl Eq for Local { fn eq(a: read Local, b: read Local) -> Bool "
                   "{ return a.n == b.n } }\nstruct Local { n: Int }\n")
    new.write_text("module A\nderive(Eq)\nstruct Local { n: Int }\n")
    result = rain.diff_files(old, new)
    assert not result["breaking"] and not result["pub_impls"]["removed"], json.dumps(result)
    old.write_text(old.read_text().replace("struct Local", "pub struct Local"))
    new.write_text("module A\npub struct Local { n: Int }\n")
    assert rain.diff_files(old, new)["breaking"]


def verify_oom_contract(td):
    src = td / "literals.rain"
    src.write_text(
        'test "infallible literal and fallible copy" {\n'
        '    let x = "more than twenty-three bytes"\n'
        '    expect_eq(bytes_len(read x), 28)\n'
        '    let s = try bytes_slice(read x, 0, 28)\n'
        '    match bytes_from_slice(s) {\n'
        '        ok(_) => { return err(100) }\n'
        '        err(e) => { expect_eq(e, 2) }\n'
        '    }\n    return ok(())\n}\n'
    )
    cli = [str(ROOT / "bin/rain")]
    result = subprocess.check_output(cli + ["sim", "--seeds", "1", "--faults", "oom",
                                            "--rate", "100", "--json", str(src)], text=True)
    data = json.loads(result)
    assert data["passed"] == 1 and data["faults_injected"] > 0, result


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="rain-tooling-regression-") as tmp:
        td = pathlib.Path(tmp).resolve()
        verify_private_impls(td)
        verify_debug_objects(td, pathlib.Path(os.getenv("RAIN_CACHE_DIR", str(td / "cache"))))
        verify_oom_contract(td)
    print("PASS [debug object identity, generic source locations, private impl visibility]")
