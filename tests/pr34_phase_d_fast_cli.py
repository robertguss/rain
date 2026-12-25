import os
import pathlib
import subprocess
import tempfile
import time

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN_BIN = str(REPO / "bin" / "rain")


def run_cli(args, cwd, cache_dir, fast=True, extra_env=None):
    env = dict(os.environ)
    env["RAIN_CC"] = env.get("RAIN_CC", "clang")
    env["RAIN_CACHE_DIR"] = str(cache_dir)
    env.pop("RAIN_HOME", None)
    if fast:
        env.pop("RAIN_NO_FAST_CLI", None)
    else:
        env["RAIN_NO_FAST_CLI"] = "1"
    if extra_env:
        env.update(extra_env)
    return subprocess.run(
        [RAIN_BIN] + args, capture_output=True, text=True, env=env, cwd=str(cwd)
    )


def main():
    with tempfile.TemporaryDirectory(prefix="rain_phase_d_") as td:
        root = pathlib.Path(td)
        cache = root / "cache"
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

        w0 = run_cli(["check", str(entry)], work, cache, fast=True)
        assert w0.returncode == 0, f"warmup check failed:\n{w0.stdout}\n{w0.stderr}"
        assert (cache / "toolchain" / "rain-fast").is_file(), "rain-fast not compiled"

        for flag in ("version", "--version", "-V"):
            rf = run_cli([flag], work, cache, fast=True)
            rp = run_cli([flag], work, cache, fast=False)
            assert rf.returncode == rp.returncode == 0
            assert rf.stdout == rp.stdout, f"version mismatch: {rf.stdout!r} != {rp.stdout!r}"
        print("PASS [Phase D version parity]")

        for extra in ([], ["--json"], ["--forbid-comments"]):
            rf = run_cli(["check"] + extra + [str(entry)], work, cache, fast=True)
            rp = run_cli(["check"] + extra + [str(entry)], work, cache, fast=False)
            assert rf.returncode == rp.returncode == 0
            assert rf.stdout == rp.stdout and rf.stderr == rp.stderr
        print("PASS [Phase D check / --json / --forbid-comments parity]")

        entry.write_text(
            "module Main\n\nimport Helper\n\nfn main() -> Int {\n"
            "    let bad: Int = true\n    return Helper.add_one(bad)\n}\n",
            encoding="utf-8",
        )
        rf_err = run_cli(["check", "--json", str(entry)], work, cache, fast=True)
        rp_err = run_cli(["check", "--json", str(entry)], work, cache, fast=False)
        assert rf_err.returncode != 0 and rf_err.returncode == rp_err.returncode
        assert rf_err.stdout == rp_err.stdout and rf_err.stderr == rp_err.stderr
        print("PASS [Phase D edited-entry fast check diagnostic parity]")

        entry.write_text(
            "module Main\n\nimport Helper\nimport std.Json\n\n"
            "derive(Json)\nstruct Box { v: Int }\n\n"
            "fn main() -> Int {\n    let b = Box { v: Helper.add_one(41) }\n"
            "    _ = Json.to_json(read b)\n    print_int(b.v)\n    return 0\n}\n",
            encoding="utf-8",
        )
        rf_imp = run_cli(["check", str(entry)], work, cache, fast=True)
        assert rf_imp.returncode == 0, f"added import failed:\n{rf_imp.stdout}\n{rf_imp.stderr}"
        print("PASS [Phase D added-import invalidation]")

        out_bin = work / "app_out"
        rb0 = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache, fast=True)
        assert rb0.returncode == 0, f"build failed:\n{rb0.stdout}\n{rb0.stderr}"
        rb1 = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache, fast=True)
        rb_py = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache, fast=False)
        assert rb1.returncode == 0 and rb1.stdout == rb_py.stdout
        run0 = subprocess.run([str(out_bin)], capture_output=True, text=True, check=True)
        assert run0.stdout.strip() == "42"

        out_bin.unlink()
        rb_rest = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache, fast=True)
        assert rb_rest.returncode == 0 and out_bin.is_file()
        print("PASS [Phase D build no-op parity + deleted-output invalidation]")

        time.sleep(0.02)
        helper.write_text(
            "module Helper\n\npub fn add_one(x: Int) -> Int {\n    return x +% 100\n}\n",
            encoding="utf-8",
        )
        rb_dep = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache, fast=True)
        assert rb_dep.returncode == 0, f"dep rebuild failed:\n{rb_dep.stdout}\n{rb_dep.stderr}"
        run1 = subprocess.run([str(out_bin)], capture_output=True, text=True, check=True)
        assert run1.stdout.strip() == "141", f"expected 141 after dep edit, got {run1.stdout!r}"

        rr0 = run_cli(["run", str(entry)], work, cache, fast=True)
        rr1 = run_cli(["run", str(entry)], work, cache, fast=True)
        assert rr0.returncode == 0 and rr1.returncode == 0
        assert rr0.stdout.strip() == "141" and rr1.stdout.strip() == "141"
        print("PASS [Phase D dep-edit invalidation + fast rain run]")

        rc_warm = run_cli(["check", str(entry)], work, cache, fast=True)
        assert rc_warm.returncode == 0
        t0 = time.perf_counter()
        rc_fast = run_cli(["check", str(entry)], work, cache, fast=True)
        dt_chk = (time.perf_counter() - t0) * 1000.0
        assert rc_fast.returncode == 0
        t1 = time.perf_counter()
        rb_fast = run_cli(["build", str(entry), "-o", str(out_bin)], work, cache, fast=True)
        dt_bld = (time.perf_counter() - t1) * 1000.0
        assert rb_fast.returncode == 0
        assert dt_chk < 40.0, f"fast check too slow: {dt_chk:.2f} ms"
        assert dt_bld < 40.0, f"fast no-op build too slow: {dt_bld:.2f} ms"
        print(f"PASS [Phase D speed check: check={dt_chk:.2f} ms, noop_build={dt_bld:.2f} ms]")
    print("ALL PHASE D FAST CLI TESTS PASSED")


if __name__ == "__main__":
    main()
