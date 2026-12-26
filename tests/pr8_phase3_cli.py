import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
from typing import Dict, Set

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN_BIN = REPO / "bin" / "rain"
if str(REPO / "tests") not in sys.path:
    sys.path.insert(0, str(REPO / "tests"))
import _rain_test_util as rain_cli

STD_CONSUMER_RAIN = """module StdConsumer

import std.Url
import std.Base64
import std.Math

fn check_std() -> Result(Int, Int) {
    let raw = str_slice("https://example.com:8443/v1?k=rain")
    let u = try map_err(Url.parse(raw), |e| { return 1 })
    let v = try map_err(Url.query_get(read u, str_slice("k")), |e| { return 2 })
    with var out = try buf_new(32) {
        let n = try map_err(Base64.encode(v, inout out), |e| { return 3 })
        let port = u.port
        if port == 8443 and n == 8 and PI > 3.14 {
            return ok(port + n)
        }
    } close buf_free(take out)
    return err(4)
}

fn main() -> Int {
    let r = check_std()
    match r {
        ok(v) => {
            print_int(v)
            return 0
        }
        err(code) => {
            print_int(code)
            return 1
        }
    }
}
"""


def snapshot_tree(root: pathlib.Path) -> Set[str]:
    out: Set[str] = set()
    for p in root.rglob("*"):
        if ".git" in p.parts:
            continue
        out.add(p.relative_to(root).as_posix())
    return out


def run(cmd: list[str], cwd: pathlib.Path, env: Dict[str, str]) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, cwd=cwd, env=env, text=True, capture_output=True)


def main() -> int:
    repo_before = snapshot_tree(REPO)

    bad_install = subprocess.run(
        [str(RAIN_BIN), "install", "--prefix", str(REPO / "bad_prefix")],
        cwd=REPO,
        text=True,
        capture_output=True,
    )
    assert bad_install.returncode != 0, "installer must reject in-repo prefix"
    assert not (REPO / "bad_prefix").exists(), "installer created in-repo directory"

    with tempfile.TemporaryDirectory(prefix="rain-phase3-cli-") as td:
        base = pathlib.Path(td)
        prefix = base / "prefix"
        cache_dir = base / "cache"
        work_dir = base / "work"
        work_dir.mkdir()

        inst = subprocess.run(
            [str(RAIN_BIN), "install", "--prefix", str(prefix)],
            cwd=REPO,
            text=True,
            capture_output=True,
        )
        assert inst.returncode == 0, f"rain install failed:\n{inst.stdout}\n{inst.stderr}"
        py_files = list(prefix.rglob("*.py"))
        assert not py_files, f"shipped prefix must contain zero .py files: {py_files}"

        launcher = prefix / "bin" / "rain"
        prebuilt = prefix / "libexec" / "rain" / "rainc"
        rt_dev = prefix / "libexec" / "rain" / "librain_rt_dev.a"
        rt_rel = prefix / "libexec" / "rain" / "librain_rt_rel.a"
        rt_core_dev = prefix / "libexec" / "rain" / "librain_rt_core_dev.a"
        rt_core_rel = prefix / "libexec" / "rain" / "librain_rt_core_rel.a"
        assert launcher.is_file() and os.access(launcher, os.X_OK), "missing executable bin/rain"
        assert prebuilt.is_file() and os.access(prebuilt, os.X_OK), "missing libexec/rain/rainc"
        assert rt_dev.is_file() and rt_dev.stat().st_size > 0, "missing libexec/rain/librain_rt_dev.a"
        assert rt_rel.is_file() and rt_rel.stat().st_size > 0, "missing libexec/rain/librain_rt_rel.a"
        assert rt_core_dev.is_file() and rt_core_dev.stat().st_size > 0, (
            "missing libexec/rain/librain_rt_core_dev.a"
        )
        assert rt_core_rel.is_file() and rt_core_rel.stat().st_size > 0, (
            "missing libexec/rain/librain_rt_core_rel.a"
        )
        std_installed = sorted((prefix / "share" / "rain" / "std").glob("*.rain"))
        std_expected = sorted((REPO / "std").glob("*.rain"))
        assert len(std_installed) == len(std_expected), (
            f"expected {len(std_expected)} std modules, got {len(std_installed)}"
        )
        src_installed = list((prefix / "share" / "rain" / "src").glob("*.[ch]"))
        assert len(src_installed) == len(rain_cli.SRC_NAMES), (
            f"expected {len(rain_cli.SRC_NAMES)} src files, got {len(src_installed)}"
        )
        rt_installed = list((prefix / "share" / "rain" / "runtime").glob("*.[ch]"))
        assert len(rt_installed) == len(rain_cli.ALL_RUNTIME_NAMES), (
            f"expected {len(rain_cli.ALL_RUNTIME_NAMES)} runtime files, got {len(rt_installed)}"
        )
        prefix_before = snapshot_tree(prefix)

        env = os.environ.copy()
        env["PATH"] = f"{prefix / 'bin'}:{env.get('PATH', '')}"
        env["RAIN_CACHE_DIR"] = str(cache_dir)
        env["RAIN_CHECK_LEAKS"] = "1"
        env.pop("RAIN_HOME", None)

        ver = run(["rain", "version"], work_dir, env)
        assert ver.returncode == 0, f"rain version failed: {ver.stderr}"
        vtxt = ver.stdout.strip()
        assert re.match(r"^0\.\d+\.\d+(-[a-z0-9.]+)?$", rain_cli.RAIN_VERSION), rain_cli.RAIN_VERSION
        assert vtxt.startswith(f"rain {rain_cli.RAIN_VERSION} (") and vtxt.endswith(")"), f"bad version: {vtxt}"
        assert "1.0.0" not in vtxt, f"version must remain pre-1.0: {vtxt}"
        ver_num = vtxt.split()[1]

        mcp_init = json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}})
        mcp_res = subprocess.run(
            ["rain", "mcp"],
            cwd=work_dir,
            env=env,
            input=mcp_init + "\n",
            text=True,
            capture_output=True,
        )
        assert mcp_res.returncode == 0, f"rain mcp init failed: {mcp_res.stderr}"
        mcp_ver = json.loads(mcp_res.stdout.splitlines()[0])["result"]["serverInfo"]["version"]
        assert mcp_ver == ver_num, f"rain mcp version {mcp_ver!r} != {ver_num!r}"

        lsp_init_body = json.dumps(
            {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"rootUri": None}}
        ).encode("utf-8")
        lsp_shut_body = json.dumps({"jsonrpc": "2.0", "id": 2, "method": "shutdown"}).encode("utf-8")
        lsp_exit_body = json.dumps({"jsonrpc": "2.0", "method": "exit"}).encode("utf-8")
        lsp_wire = b"".join(
            f"Content-Length: {len(b)}\r\n\r\n".encode("ascii") + b
            for b in (lsp_init_body, lsp_shut_body, lsp_exit_body)
        )
        lsp_res = subprocess.run(
            ["rain", "lsp"],
            cwd=work_dir,
            env=env,
            input=lsp_wire,
            capture_output=True,
        )
        assert lsp_res.returncode == 0, f"rain lsp init failed: {lsp_res.stderr!r}"
        lsp_hdr, lsp_rest = lsp_res.stdout.split(b"\r\n\r\n", 1)
        lsp_len = int(lsp_hdr.decode("ascii").split(":", 1)[1].strip())
        lsp_ver = json.loads(lsp_rest[:lsp_len].decode("utf-8"))["result"]["serverInfo"]["version"]
        assert lsp_ver == ver_num, f"rain lsp version {lsp_ver!r} != {ver_num!r}"

        sym_bin = base / "symbin"
        sym_bin.mkdir()
        (sym_bin / "rain").symlink_to(launcher)
        sym_ver = run([str(sym_bin / "rain"), "version"], work_dir, env)
        assert sym_ver.returncode == 0 and sym_ver.stdout.strip() == vtxt, sym_ver.stderr

        env_home = env.copy()
        env_home["RAIN_HOME"] = str(prefix)
        home_ver = run([str(launcher), "version"], work_dir, env_home)
        assert home_ver.returncode == 0 and home_ver.stdout.strip() == vtxt, home_ver.stderr

        rn = run(["rain", "new", "demo"], work_dir, env)
        assert rn.returncode == 0, f"rain new failed: {rn.stdout} {rn.stderr}"
        demo_dir = work_dir / "demo"
        assert (demo_dir / "rain.toml").is_file()
        assert (demo_dir / "src" / "main.rain").is_file()
        assert (demo_dir / ".gitignore").is_file()

        chk = run(["rain", "check", "--json", "--forbid-comments"], demo_dir, env)
        assert chk.returncode == 0, f"rain check failed: {chk.stdout} {chk.stderr}"
        assert json.loads(chk.stdout)["ok"] is True
        assert not (cache_dir / "toolchain").exists(), "prebuilt rainc should skip toolchain build"

        fmt = run(["rain", "format", "--check", "--forbid-comments"], demo_dir, env)
        assert fmt.returncode == 0, f"rain format --check failed: {fmt.stdout} {fmt.stderr}"

        rr = run(["rain", "run"], demo_dir, env)
        assert rr.returncode == 0 and rr.stdout.strip() == "42", f"rain run: {rr.stdout} {rr.stderr}"

        rt = run(["rain", "test", "--sanitize", "--json"], demo_dir, env)
        assert rt.returncode == 0, f"rain test --sanitize failed: {rt.stdout} {rt.stderr}"
        tjson = json.loads(rt.stdout)
        assert tjson["ok"] is True and tjson["passed"] == 1 and tjson["failed"] == 0
        assert (cache_dir / "toolchain").is_dir(), "expected --sanitize to build rainc into cache"

        sim = [str(launcher), "sim", "--seeds", "2", "--jobs", "2", "--faults", "none",
               "--json", "src/main.rain"]
        warm = run(sim, demo_dir, env)
        assert warm.returncode == 0, warm
        result = json.loads(warm.stdout)
        assert result["ok"] and result["seeds_run"] == result["passed"] == 2, result
        if sys.platform == "linux":
            limited = run(["sh", "-c", 'ulimit -n 6 && exec "$@"', "sh", *sim], demo_dir, env)
            assert limited.returncode == 1, limited
            failure = json.loads(limited.stdout)
            assert not failure["ok"] and "scheduled seeds" in failure["error"], failure

        doc_out = base / "demo_docs"
        rd = run(["rain", "doc", "--out", str(doc_out), "src/main.rain"], demo_dir, env)
        assert rd.returncode == 0, f"rain doc failed: {rd.stdout} {rd.stderr}"
        assert (doc_out / "INDEX.md").is_file() and (doc_out / "main.md").is_file()
        assert "add_bounded" in (doc_out / "main.md").read_text(encoding="utf-8")

        rl = run(["rain", "lock"], demo_dir, env)
        assert rl.returncode == 0, f"rain lock failed: {rl.stdout} {rl.stderr}"
        assert (demo_dir / "rain.lock").is_file()

        cert_path = base / "demo_certs.json"
        rc = run(["rain", "check", "--emit-certs", str(cert_path), "src/main.rain"], demo_dir, env)
        assert rc.returncode == 0, f"rain check --emit-certs failed: {rc.stdout} {rc.stderr}"
        certs = json.loads(cert_path.read_text(encoding="utf-8"))
        assert len(certs) >= 1 and any(c["kind"] == "arith_safe" for c in certs), certs

        init_dir = work_dir / "inited_app"
        init_dir.mkdir()
        ri = run(["rain", "init"], init_dir, env)
        assert ri.returncode == 0, f"rain init failed: {ri.stdout} {ri.stderr}"
        ri_dup = run(["rain", "init"], init_dir, env)
        assert ri_dup.returncode != 0, "rain init must refuse overwriting existing project"
        ri_run = run(["rain", "run", "src/main.rain"], init_dir, env)
        assert ri_run.returncode == 0 and ri_run.stdout.strip() == "42", ri_run.stderr

        std_app = work_dir / "std_consumer.rain"
        std_app.write_text(STD_CONSUMER_RAIN, encoding="utf-8")
        sr = run(["rain", "run", str(std_app)], work_dir, env)
        assert sr.returncode == 0 and sr.stdout.strip() == "8451", f"std run: {sr.stdout} {sr.stderr}"

        std_doc = run(["rain", "doc", "--json", str(prefix / "share" / "rain" / "std")], work_dir, env)
        assert std_doc.returncode == 0, f"rain doc std failed: {std_doc.stdout} {std_doc.stderr}"
        sdata = json.loads(std_doc.stdout)
        assert sdata["ok"] is True and len(sdata["modules"]) == len(std_expected)
        by_mod = {m["module"]: m for m in sdata["modules"]}
        assert set(by_mod.keys()) == {
            "Base64", "Cli", "Crypto", "Fmt", "Http", "Json",
            "Log", "Math", "Path", "Rand", "Regex", "Sort",
            "Str", "Time", "Url", "Utf8",
        }
        assert any(c["name"] == "PI" for c in by_mod["Math"]["consts"])
        assert any(
            f["name"] == "emit_stdio" and set(f["effects"]) == {"Clock", "Stdio"}
            for f in by_mod["Log"]["functions"]
        )
        http_err = next(e for e in by_mod["Http"]["enums"] if e["name"] == "HttpError")
        assert {"name": "Smuggling", "payload": []} in http_err["variants"], http_err
        assert {"name": "Io", "payload": ["Int"]} in http_err["variants"], http_err
        http_req = next(s for s in by_mod["Http"]["structs"] if s["name"] == "HttpReqView")
        assert {"name": "method", "type": "Slice(r)"} in http_req["fields"], http_req
        assert {"name": "keep_alive", "type": "Bool"} in http_req["fields"], http_req
        json_val = next(e for e in by_mod["Json"]["enums"] if e["name"] == "JsonVal")
        assert {"name": "JNum", "payload": ["Float64"]} in json_val["variants"], json_val
        assert {"name": "JArr", "payload": ["Int", "Int"]} in json_val["variants"], json_val
        assert any(s["name"] == "JsonDoc" for s in by_mod["Json"]["structs"])
        http_md = run(["rain", "doc", str(prefix / "share" / "rain" / "std" / "http.rain")], work_dir, env)
        assert http_md.returncode == 0, http_md.stderr
        assert "- `method: Slice(r)`" in http_md.stdout and "- `Io(Int)`" in http_md.stdout, http_md.stdout

        prefix_after = snapshot_tree(prefix)
        assert prefix_after == prefix_before, (
            f"installed prefix mutated during CLI run: {sorted(prefix_after ^ prefix_before)}"
        )

    repo_after = snapshot_tree(REPO)
    assert repo_after == repo_before, f"repo mutated during CLI test: {sorted(repo_after ^ repo_before)}"

    print(
        "PASS [v0.8c relocatable CLI & packaging] prefix install, prebuilt rainc, "
        "version/new/init/check/test--sanitize/sim/run/format/doc(12 std)/lock/emit-certs, "
        "0 prefix & 0 repo bloat"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
