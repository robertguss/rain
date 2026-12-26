import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CLI = [str(ROOT / "bin" / "rain")]


def run_cli(*args, env=None, input_bytes=None):
    merged = os.environ.copy()
    if env:
        merged.update(env)
    return subprocess.run(
        [*CLI, *args],
        cwd=ROOT,
        env=merged,
        input=input_bytes,
        capture_output=True,
        timeout=180,
    )


def check_positive_os_builtins(cache_dir: Path, td: Path) -> None:
    sub = td / "sub_dir"
    sub.mkdir()
    target_file = td / "script.sh"
    target_file.write_text("#!/bin/sh\necho hi\n")
    os.chmod(target_file, 0o644)
    link_path = td / "script_link.sh"
    os.symlink(target_file, link_path)

    src = td / "os_probe.rain"
    src.write_text(
        "module OsProbe\n"
        "import std.Str\n"
        "fn main() -> Result(Int, Int) {\n"
        "    handle Env with OsEnv {\n"
        "        handle Files with OsFiles {\n"
        "            handle Process with OsProcess {\n"
        "                handle Stdio with OsStdio {\n"
        "                    let cwd0 = try env_cwd()\n"
        "                    let exe0 = try env_exe_path()\n"
        "                    let cpus = env_cpu_count()\n"
        "                    let plat = env_platform()\n"
        "                    if bytes_len(read cwd0) == 0 { return err(1) }\n"
        "                    if bytes_len(read exe0) == 0 { return err(2) }\n"
        "                    if cpus < 1 or cpus > 1024 { return err(3) }\n"
        "                    if bytes_len(read plat) == 0 { return err(4) }\n"
        "                    let fpath = try args_get(1)\n"
        "                    let lpath = try args_get(2)\n"
        "                    let subdir = try args_get(3)\n"
        "                    let new_path = try args_get(4)\n"
        "                    if try file_write_new(read new_path, \"new\") != 3 { return err(21) }\n"
        "                    if is_ok(read file_write_new(read new_path, \"bad\")) { return err(22) }\n"
        "                    if is_ok(read file_write_new(read lpath, \"bad\")) { return err(23) }\n"
        "                    if try file_is_symlink(read fpath) { return err(5) }\n"
        "                    if not try file_is_symlink(read lpath) { return err(6) }\n"
        "                    let rf = try file_realpath(read fpath)\n"
        "                    let rl = try file_realpath(read lpath)\n"
        "                    if not bytes_eq(read rf, read rl) { return err(7) }\n"
        "                    if file_is_executable(read fpath) { return err(8) }\n"
        "                    if file_is_executable(read subdir) { return err(9) }\n"
        "                    try file_chmod(read fpath, 493)\n"
        "                    try file_touch(read fpath)\n"
        "                    if not file_is_executable(read fpath) { return err(10) }\n"
        "                    let raw = try file_read(read fpath)\n"
        "                    if file_matches_regular(read lpath, read raw, 493) { return err(24) }\n"
        "                    if file_matches_regular(read fpath, read raw, 420) { return err(25) }\n"
        "                    if file_matches_regular(read fpath, read raw, 4096) { return err(26) }\n"
        "                    if file_matches_regular(read subdir, \"\", 493) { return err(27) }\n"
        "                    var args1 = try list_new(Bytes, 4)\n"
        "                    _ = try list_push(inout args1, \"-c\")\n"
        "                    _ = try list_push(inout args1,\n"
        "                        \"pwd; printf '%s:%s' \\\"$RAIN_SET\\\" \\\"${RAIN_DROP:-gone}\\\"\")\n"
        "                    var opts1 = try list_new(Bytes, 4)\n"
        "                    var cwd_opt = try buf_new(64)\n"
        "                    try buf_append_slice(inout cwd_opt, str_slice(\"cwd=\"))\n"
        "                    try buf_append_bytes(inout cwd_opt, read subdir)\n"
        "                    let cwd_opt_b = try bytes_from_slice(\n"
        "                        try buf_slice(read cwd_opt, 0, buf_len(read cwd_opt)))\n"
        "                    _ = try list_push(inout opts1, take cwd_opt_b)\n"
        "                    _ = try list_push(inout opts1, \"env:RAIN_DROP=first\")\n"
        "                    _ = try list_push(inout opts1, \"unset:RAIN_SET\")\n"
        "                    _ = try list_push(inout opts1, \"env:RAIN_SET=okval\")\n"
        "                    _ = try list_push(inout opts1, \"unset:RAIN_DROP\")\n"
        "                    var ob1 = try buf_new(64)\n"
        "                    var eb1 = try buf_new(64)\n"
        "                    let rc1 = try proc_run_ex(\"/bin/sh\", read args1, read opts1,\n"
        "                        \"\", inout ob1, inout eb1)\n"
        "                    if rc1 != 0 { return err(11) }\n"
        "                    let out1 = try buf_slice(read ob1, 0, buf_len(read ob1))\n"
        "                    if not Str.contains(out1, str_slice(\"sub_dir\")) { return err(12) }\n"
        "                    if not Str.contains(out1, str_slice(\"okval:gone\")) { return err(13) }\n"
        "                    let cwd1 = try env_cwd()\n"
        "                    if not bytes_eq(read cwd0, read cwd1) { return err(14) }\n"
        "                    var big_in = try buf_new(70000)\n"
        "                    var bi = 0\n"
        "                    while bi < 65536 {\n"
        "                        try buf_push_byte(inout big_in, 65)\n"
        "                        bi += 1\n"
        "                    }\n"
        "                    let big_b = try bytes_from_slice(\n"
        "                        try buf_slice(read big_in, 0, buf_len(read big_in)))\n"
        "                    var cat_args = try list_new(Bytes, 1)\n"
        "                    var empty_opts = try list_new(Bytes, 1)\n"
        "                    var ob2 = try buf_new(64)\n"
        "                    var eb2 = try buf_new(64)\n"
        "                    let rc2 = try proc_run_ex(\"cat\", read cat_args, read empty_opts,\n"
        "                        read big_b, inout ob2, inout eb2)\n"
        "                    if rc2 != 0 or buf_len(read ob2) != 65536 { return err(15) }\n"
        "                    var early_args = try list_new(Bytes, 2)\n"
        "                    _ = try list_push(inout early_args, \"-c\")\n"
        "                    _ = try list_push(inout early_args, \"exit 0\")\n"
        "                    var ob3 = try buf_new(16)\n"
        "                    var eb3 = try buf_new(16)\n"
        "                    let rc3 = try proc_run_ex(\"/bin/sh\", read early_args, read empty_opts,\n"
        "                        read big_b, inout ob3, inout eb3)\n"
        "                    if rc3 != 0 { return err(16) }\n"
        "                    var slp_args = try list_new(Bytes, 2)\n"
        "                    _ = try list_push(inout slp_args, \"-c\")\n"
        "                    _ = try list_push(inout slp_args, \"sleep 5\")\n"
        "                    var to_opts = try list_new(Bytes, 1)\n"
        "                    _ = try list_push(inout to_opts, \"timeout_ms=80\")\n"
        "                    var ob4 = try buf_new(16)\n"
        "                    var eb4 = try buf_new(16)\n"
        "                    let to_res = proc_run_ex(\"/bin/sh\", read slp_args, read to_opts,\n"
        "                        \"\", inout ob4, inout eb4)\n"
        "                    match to_res {\n"
        "                        ok(_) => { return err(17) }\n"
        "                        err(ec) => { if ec != 11 { return err(18) } }\n"
        "                    }\n"
        "                    var bad_opts = try list_new(Bytes, 1)\n"
        "                    _ = try list_push(inout bad_opts, \"bogus=1\")\n"
        "                    var ob5 = try buf_new(16)\n"
        "                    var eb5 = try buf_new(16)\n"
        "                    if is_ok(read proc_run_ex(\"/bin/sh\", read early_args,\n"
        "                        read bad_opts, \"\", inout ob5, inout eb5)) { return err(19) }\n"
        "                    var inh_args = try list_new(Bytes, 2)\n"
        "                    _ = try list_push(inout inh_args, \"-c\")\n"
        "                    _ = try list_push(inout inh_args,\n"
        "                        \"printf 'INHERIT:%s:%s' \\\"$INH_V\\\" \\\"${INH_DROP:-gone}\\\"; exit 7\")\n"
        "                    var inh_env = try list_new(Bytes, 1)\n"
        "                    _ = try list_push(inout inh_env, \"INH_DROP=first\")\n"
        "                    _ = try list_push(inout inh_env, \"INH_V=yes\")\n"
        "                    _ = try list_push(inout inh_env, \"INH_DROP\")\n"
        "                    let rc_inh = try proc_run_inherit(\"/bin/sh\", read inh_args,\n"
        "                        read subdir, read inh_env)\n"
        "                    if rc_inh != 7 { return err(20) }\n"
        "                    return ok(0)\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n"
    )
    env = {
        "RAIN_CACHE_DIR": str(cache_dir),
        "RAIN_CHECK_LEAKS": "1",
        "RAIN_DROP": "should_be_unset",
    }
    res = run_cli(
        "run", "--sanitize", str(src), "--", str(target_file), str(link_path), str(sub),
        str(td / "new-file"),
        env=env,
    )
    assert res.returncode == 0, (res.returncode, res.stdout, res.stderr)
    assert b"INHERIT:yes:gone" in res.stdout, res.stdout
    assert (td / "new-file").read_text() == "new"
    assert target_file.read_text() == "#!/bin/sh\necho hi\n"
    print("PASS [Phase 0 OS builtins] env/file/proc_run_ex/proc_run_inherit ASan+UBSan+leaks")


def check_unbuffered_stdio_interplay(cache_dir: Path, td: Path) -> None:
    src = td / "stdio_probe.rain"
    src.write_text(
        "module StdioProbe\n"
        "fn main() -> Result(Int, Int) {\n"
        "    handle Stdio with OsStdio {\n"
        "        var hdr = try buf_new(64)\n"
        "        let n1 = try stdio_read_line(inout hdr, 64)\n"
        "        if n1 != 10 { return err(1) }\n"
        "        let ready = try stdio_poll_readable(200)\n"
        "        if not ready { return err(2) }\n"
        "        var body = try buf_new(64)\n"
        "        while buf_len(read body) < 5 {\n"
        "            let got = try stdio_read_bytes(inout body, 5)\n"
        "            if got == 0 { return err(3) }\n"
        "        }\n"
        "        let bs = try buf_slice(read body, 0, buf_len(read body))\n"
        "        if not slice_eq(bs, str_slice(\"hello\")) { return err(4) }\n"
        "        var eof_b = try buf_new(16)\n"
        "        let n_eof = try stdio_read_bytes(inout eof_b, 16)\n"
        "        if n_eof != 0 { return err(5) }\n"
        "        return ok(0)\n"
        "    }\n"
        "}\n"
    )
    bin_out = td / "stdio_probe_bin"
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    b = run_cli("build", "--sanitize", str(src), "-o", str(bin_out), env=env)
    assert b.returncode == 0, (b.stdout, b.stderr)
    r = subprocess.run(
        [str(bin_out)],
        input=b"Header: 5\nhello",
        env={**os.environ, "RAIN_CHECK_LEAKS": "1"},
        capture_output=True,
        timeout=30,
    )
    assert r.returncode == 0, (r.returncode, r.stdout, r.stderr)
    print("PASS [Phase 0 unbuffered stdio] read_line + poll_readable + read_bytes + EOF")


def check_mock_and_negative_gates(cache_dir: Path, td: Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    mock_src = td / "mock_probe.rain"
    mock_src.write_text(
        "module MockProbe\n"
        "test \"mock os cli builtins\" {\n"
        "    handle Env with MockEnv {\n"
        "        let cw = try env_cwd()\n"
        "        expect(bytes_eq(read cw, \".\"))\n"
        "        let ex = try env_exe_path()\n"
        "        expect(bytes_eq(read ex, \"/mock/exe\"))\n"
        "        expect_eq(env_cpu_count(), 1)\n"
        "        expect(bytes_len(read env_platform()) > 0)\n"
        "    }\n"
        "    handle Files with MockFiles {\n"
        "        expect_eq(try file_write_new(\"a.txt\", \"hi\"), 2)\n"
        "        expect(not is_ok(read file_write_new(\"a.txt\", \"bad\")))\n"
        "        let original = try file_read(\"a.txt\")\n"
        "        expect(bytes_eq(read original, \"hi\"))\n"
        "        let rp = try file_realpath(\"a.txt\")\n"
        "        expect(bytes_eq(read rp, \"a.txt\"))\n"
        "        try file_chmod(\"a.txt\", 493)\n"
        "        expect(file_is_executable(\"a.txt\"))\n"
        "        expect(file_matches_regular(\"a.txt\", \"hi\", 493))\n"
        "        expect(not file_matches_regular(\"a.txt\", \"ho\", 493))\n"
        "        expect(not file_matches_regular(\"a.txt\", \"hi\", 420))\n"
        "        expect(not file_matches_regular(\"a.txt\", \"hi\", -1))\n"
        "        try file_rename_unsynced(\"a.txt\", \"b.txt\")\n"
        "        expect(not file_matches_regular(\"a.txt\", \"hi\", 493))\n"
        "        expect(file_matches_regular(\"b.txt\", \"hi\", 493))\n"
        "        expect(not is_ok(read file_rename_unsynced(\"a.txt\", \"b.txt\")))\n"
        "        try file_rename(\"b.txt\", \"a.txt\")\n"
        "        try file_chmod(\"a.txt\", 420)\n"
        "        handle Clock with MockClock {\n"
        "            let before = try file_stat(\"a.txt\")\n"
        "            clock_tick(1000)\n"
        "            try file_touch(\"a.txt\")\n"
        "            let after = try file_stat(\"a.txt\")\n"
        "            expect(after.mtime_ms > before.mtime_ms)\n"
        "        }\n"
        "        expect(not try file_is_symlink(\"a.txt\"))\n"
        "        expect(not file_is_executable(\"a.txt\"))\n"
        "    }\n"
        "    handle Stdio with MockStdio {\n"
        "        expect(not try stdio_poll_readable(0))\n"
        "        stdio_mock_push_input(\"ab\\ncd\")\n"
        "        expect(try stdio_poll_readable(0))\n"
        "        var b1 = try buf_new(16)\n"
        "        expect_eq(try stdio_read_line(inout b1, 16), 3)\n"
        "        var b2 = try buf_new(16)\n"
        "        expect_eq(try stdio_read_bytes(inout b2, 16), 2)\n"
        "        expect(not try stdio_poll_readable(0))\n"
        "    }\n"
        "    handle Process with MockProcess {\n"
        "        proc_mock_register(\"tool\", 3, \"out\", \"err\")\n"
        "        var a = try list_new(Bytes, 1)\n"
        "        var o = try list_new(Bytes, 1)\n"
        "        var ob = try buf_new(16)\n"
        "        var eb = try buf_new(16)\n"
        "        expect_eq(try proc_run_ex(\"tool\", read a, read o, \"\", inout ob, inout eb), 3)\n"
        "        expect_eq(try proc_run_inherit(\"tool\", read a, \"\", read o), 3)\n"
        "    }\n"
        "}\n"
    )
    t_res = run_cli("test", "--sanitize", str(mock_src), env=env)
    assert t_res.returncode == 0, (t_res.stdout, t_res.stderr)

    neg_cases = [
        ("R501", 'module N\nfn f() -> Bool { return file_matches_regular("a", "b", 420) }\n'),
        ("R501", 'module N\nfn f() -> Result(Unit, Int) { return file_rename_unsynced("a", "b") }\n'),
        ("R501", "module N\nfn f() -> Result(Bytes, Int) { return env_cwd() }\n"),
        ("R501", "module N\nfn f() -> Result(Unit, Int) { return file_chmod(\"a\", 420) }\n"),
        ("R501", "module N\nfn f() -> Result(Int, Int) { return file_write_new(\"a\", \"b\") }\n"),
        ("R501", "module N\nfn f() -> Result(Bool, Int) { return stdio_poll_readable(0) }\n"),
        (
            "R501",
            "module N\nfn f() -> Result(Int, Int) {\n"
            "    var a = try list_new(Bytes, 1)\n"
            "    var o = try list_new(Bytes, 1)\n"
            "    return proc_run_inherit(\"x\", read a, \"\", read o)\n"
            "}\n",
        ),
        (
            "R606",
            "module N\nfn h() -> Result(Bool, Int) with Stdio {\n"
            "    return stdio_poll_readable(0)\n"
            "}\n"
            "fn f() -> Unit with Stdio {\n"
            "    with cown c = 1 { when (read c) { _ = h() } }\n"
            "}\n",
        ),
        (
            "R606",
            "module N\nfn h() -> Result(Int, Int) with Process {\n"
            "    var a = try list_new(Bytes, 1)\n"
            "    var o = try list_new(Bytes, 1)\n"
            "    return proc_run_inherit(\"x\", read a, \"\", read o)\n"
            "}\n"
            "fn f() -> Unit with Process {\n"
            "    with cown c = 1 { when (read c) { _ = h() } }\n"
            "}\n",
        ),
    ]
    for idx, (want, code) in enumerate(neg_cases):
        p = td / f"neg_{idx}.rain"
        p.write_text(code)
        r = run_cli("check", "--json", str(p), env=env)
        data = json.loads(r.stdout.decode("utf-8"))
        codes = [d["code"] for d in data["diagnostics"]]
        assert not data["ok"] and want in codes, (idx, want, data)

    w_res = run_cli("test", "--target", "wasm32-wasip1", str(mock_src), env=env)
    assert w_res.returncode == 0, (w_res.stdout, w_res.stderr)
    print("PASS [Phase 0 mocks/negative/wasm] Mock*, R501/R606, and wasm32-wasip1 verified")


def check_sim_metadata(cache_dir: Path, td: Path) -> None:
    src = td / "sim_metadata.rain"
    src.write_text("""module SimMetadata
fn main() -> Result(Int, Int) {
    handle Files with OsFiles {
        handle Clock with OsClock {
            expect_eq(try file_write_new("note", "data"), 4)
            expect(not is_ok(read file_write_new("note", "bad")))
            let original = try file_read("note")
            expect(bytes_eq(read original, "data"))
            let before = try file_stat("note")
            clock_sleep_ms(10)
            try file_touch("note")
            let touched = try file_stat("note")
            expect(touched.mtime_ms > before.mtime_ms)
            try file_chmod("note", 493)
            expect(file_is_executable("note"))
            expect(file_matches_regular("note", "data", 493))
            expect(not file_matches_regular("note", "Data", 493))
            try file_rename_unsynced("note", "other")
            expect(file_matches_regular("other", "data", 493))
            try file_rename("other", "note")
            try file_sync("note")
            try file_chmod("note", 420)
            expect(not file_is_executable("note"))
            sim_crash_recover()
            expect(file_is_executable("note"))
            return ok(0)
        }
    }
}
""")
    r = run_cli(
        "sim", "--seeds", "1", "--faults", "none", "--json", str(src),
        env={"RAIN_CACHE_DIR": str(cache_dir)},
    )
    assert r.returncode == 0 and json.loads(r.stdout)["ok"], (r.stdout, r.stderr)
    print("PASS [Phase 0 simulated exclusive writes, metadata and recovery]")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="rain-p39-phase0-") as tmp:
        td = Path(tmp)
        cache_dir = Path(os.environ.get("RAIN_CACHE_DIR", str(td / "cache")))
        cache_dir.mkdir(parents=True, exist_ok=True)
        check_positive_os_builtins(cache_dir, td)
        check_unbuffered_stdio_interplay(cache_dir, td)
        check_mock_and_negative_gates(cache_dir, td)
        check_sim_metadata(cache_dir, td)


if __name__ == "__main__":
    main()
