import os
import pathlib
import subprocess
import tempfile
import time

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN_BIN = str(REPO / "bin" / "rain")


def run_cli(args, cwd, cache_dir, extra_env=None, bin_path=None):
    env = dict(os.environ)
    env["RAIN_CACHE_DIR"] = str(cache_dir)
    env.pop("RAIN_HOME", None)
    if extra_env:
        env.update(extra_env)
    exe = str(bin_path) if bin_path is not None else RAIN_BIN
    return subprocess.run(
        [exe] + args, capture_output=True, text=True, env=env, cwd=str(cwd)
    )


def main():
    with tempfile.TemporaryDirectory(prefix="rain_phase_d_") as td:
        root = pathlib.Path(td)
        cache = pathlib.Path(os.getenv("RAIN_CACHE_DIR") or root / "cache").absolute()
        work = root / "work"
        work.mkdir()
        helper = work / "helper.rain"
        entry = work / "main.rain"
        helper.write_text(
            "module Helper\n\npub fn add_one(x: Int) -> Int {\n    return x +% 1\n}\n",
            encoding="utf-8",
        )
        entry.write_text(
            "module Main\n\nimport Helper\n\nfn main() -> Int {\n"
            "    print_int(Helper.add_one(41))\n    return 0\n}\n",
            encoding="utf-8",
        )

        w0 = run_cli(["check", str(entry)], work, cache)
        assert w0.returncode == 0, f"warmup check failed:\n{w0.stdout}\n{w0.stderr}"

        vers = []
        for flag in ("version", "--version", "-V"):
            rf = run_cli([flag], work, cache)
            assert rf.returncode == 0
            vers.append(rf.stdout)
        assert vers[0] == vers[1] == vers[2] and vers[0].startswith("rain 0."), vers
        print("PASS [Phase D native version parity]")

        for extra in ([], ["--json"], ["--forbid-comments"]):
            rf = run_cli(["check"] + extra + [str(entry)], work, cache)
            assert rf.returncode == 0, (extra, rf.stdout, rf.stderr)
        print("PASS [Phase D native check / --json / --forbid-comments]")

        entry.write_text(
            "module Main\n\nimport Helper\n\nfn main() -> Int {\n"
            "    let bad: Int = true\n    return Helper.add_one(bad)\n}\n",
            encoding="utf-8",
        )
        rf_err = run_cli(["check", "--json", str(entry)], work, cache)
        assert rf_err.returncode != 0 and '"ok":false' in rf_err.stdout.replace(" ", "")
        print("PASS [Phase D edited-entry check diagnostic]")

        entry.write_text(
            "module Main\n\nimport Helper\nimport std.Json\n\n"
            "derive(Json)\nstruct Box { v: Int }\n\n"
            "fn main() -> Int {\n    let b = Box { v: Helper.add_one(41) }\n"
            "    _ = Json.to_json(read b)\n    print_int(b.v)\n    return 0\n}\n",
            encoding="utf-8",
        )
        rf_imp = run_cli(["check", str(entry)], work, cache)
        assert rf_imp.returncode == 0, f"added import failed:\n{rf_imp.stdout}\n{rf_imp.stderr}"
        print("PASS [Phase D added-import invalidation]")

        out_bin = work / "app_out"
        rb0 = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache)
        assert rb0.returncode == 0, f"build failed:\n{rb0.stdout}\n{rb0.stderr}"
        rb1 = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache)
        assert rb1.returncode == 0 and rb1.stdout == rb0.stdout
        run0 = subprocess.run([str(out_bin)], capture_output=True, text=True, check=True)
        assert run0.stdout.strip() == "42"

        out_bin.unlink()
        rb_rest = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache)
        assert rb_rest.returncode == 0 and out_bin.is_file()
        print("PASS [Phase D build no-op + deleted-output invalidation]")

        time.sleep(0.02)
        helper.write_text(
            "module Helper\n\npub fn add_one(x: Int) -> Int {\n    return x +% 100\n}\n",
            encoding="utf-8",
        )
        rb_dep = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache)
        assert rb_dep.returncode == 0, f"dep rebuild failed:\n{rb_dep.stdout}\n{rb_dep.stderr}"
        run1 = subprocess.run([str(out_bin)], capture_output=True, text=True, check=True)
        assert run1.stdout.strip() == "141", f"expected 141 after dep edit, got {run1.stdout!r}"

        rr0 = run_cli(["run", str(entry)], work, cache)
        rr1 = run_cli(["run", str(entry)], work, cache)
        assert rr0.returncode == 0 and rr1.returncode == 0
        assert rr0.stdout.strip() == "141" and rr1.stdout.strip() == "141"
        print("PASS [Phase D dep-edit invalidation + native rain run]")

        pfx = root / "prefix"
        ri = run_cli(["install", "--prefix", str(pfx)], work, cache)
        assert ri.returncode == 0, f"prefix install failed:\n{ri.stdout}\n{ri.stderr}"
        assert not list(pfx.rglob("*.py")), f"unexpected .py files in prefix: {list(pfx.rglob('*.py'))}"
        pfx_bin = pfx / "bin" / "rain"
        rc_warm = run_cli(["check", str(entry)], work, cache, bin_path=pfx_bin)
        assert rc_warm.returncode == 0
        rb_warm = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache, bin_path=pfx_bin)
        assert rb_warm.returncode == 0
        chk_times = []
        bld_times = []
        for _ in range(3):
            t0 = time.perf_counter()
            rc_fast = run_cli(["check", str(entry)], work, cache, bin_path=pfx_bin)
            chk_times.append((time.perf_counter() - t0) * 1000.0)
            assert rc_fast.returncode == 0
            t1 = time.perf_counter()
            rb_fast = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache, bin_path=pfx_bin)
            bld_times.append((time.perf_counter() - t1) * 1000.0)
            assert rb_fast.returncode == 0
        dt_chk = min(chk_times)
        dt_bld = min(bld_times)
        assert dt_chk < 40.0, f"fast check too slow: {dt_chk:.2f} ms"
        assert dt_bld < 40.0, f"fast no-op build too slow: {dt_bld:.2f} ms"
        print(f"PASS [Phase D speed check: check={dt_chk:.2f} ms, noop_build={dt_bld:.2f} ms]")
    print("ALL PHASE D FAST CLI TESTS PASSED")


if __name__ == "__main__":
    main()
