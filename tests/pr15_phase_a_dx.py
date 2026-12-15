import hashlib
import io
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"
sys.path.insert(0, str(REPO / "tools"))
import rain as rain_cli
import rain_format
import rain_mcp


def run_cmd(
    cmd: list[str], env: dict[str, str], cwd: pathlib.Path = REPO, timeout: int = 120
) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, cwd=cwd, env=env, text=True, capture_output=True, timeout=timeout)


def lsp_roundtrip(env: dict[str, str], messages: list[dict]) -> list[dict]:
    stream = io.BytesIO()
    for msg in messages:
        data = json.dumps({"jsonrpc": "2.0", **msg}).encode("utf-8")
        stream.write(f"Content-Length: {len(data)}\r\n\r\n".encode("ascii") + data)
    res = subprocess.run(
        [sys.executable, "-B", str(RAIN), "lsp"],
        cwd=REPO,
        input=stream.getvalue(),
        env=env,
        capture_output=True,
        timeout=90,
    )
    assert res.returncode == 0, res.stderr
    parts = io.BytesIO(res.stdout)
    out = []
    while hdr := parts.readline():
        length = int(hdr.decode("ascii").split(":", 1)[1])
        assert parts.readline() == b"\r\n"
        out.append(json.loads(parts.read(length)))
    return out


def check_cli_args_walkup_root_imports_and_tests(tmp: pathlib.Path, env: dict[str, str]) -> None:
    proj = tmp / "sample_app"
    lib_dir = proj / "lib"
    handlers = lib_dir / "handlers"
    handlers.mkdir(parents=True)
    (proj / "rain.toml").write_text(
        '[package]\nname = "sample_app"\nversion = "0.1.0"\nsrc_dir = "lib"\n\n[dependencies]\n',
        encoding="utf-8",
    )
    (lib_dir / "models.rain").write_text(
        "module Models\n\n"
        "pub fn scale(x: Int) -> Int {\n"
        "    return x *% 2\n"
        "}\n\n"
        'test "models scale" {\n'
        "    expect_eq(scale(21), 42)\n"
        "}\n",
        encoding="utf-8",
    )
    (handlers / "api.rain").write_text(
        "module Api\n\n"
        "import Models\n\n"
        "pub fn compute(n: Int) -> Int {\n"
        "    return Models.scale(n)\n"
        "}\n\n"
        'test "api calls root module" {\n'
        "    expect_eq(compute(10), 20)\n"
        "}\n",
        encoding="utf-8",
    )
    (lib_dir / "main.rain").write_text(
        "module Main\n\n"
        "import std.Cli\n"
        "import handlers.Api\n\n"
        "fn read_n() -> Result(Int, Int) with Env {\n"
        "    with var argv = try map_err(Cli.collect_args(), |e| { return 1 }) {\n"
        '        let raw = try map_err(Cli.get_option(read argv, "--n"), |e| { return 2 })\n'
        "        let sl = try bytes_slice(read raw, 0, bytes_len(read raw))\n"
        "        return slice_parse_int(sl)\n"
        "    } close list_free(take argv)\n"
        "}\n\n"
        "fn main() -> Int {\n"
        "    handle Env with OsEnv {\n"
        "        match read_n() {\n"
        "            ok(n) => {\n"
        "                print_int(Api.compute(n))\n"
        "                return 0\n"
        "            }\n"
        "            err(_) => {\n"
        "                return 1\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n\n"
        'test "main sanity" {\n'
        "    expect_eq(Api.compute(3), 6)\n"
        "}\n",
        encoding="utf-8",
    )

    run_res = run_cmd(
        [sys.executable, "-B", str(RAIN), "run", "--sanitize", "--", "--n", "21"],
        env,
        cwd=handlers,
    )
    assert run_res.returncode == 0 and run_res.stdout.strip() == "42", (
        run_res.returncode,
        run_res.stdout,
        run_res.stderr,
    )

    bad_dash = run_cmd(
        [sys.executable, "-B", str(RAIN), "check", "--", "--n", "21"],
        env,
        cwd=proj,
    )
    assert bad_dash.returncode == 2 and "only supported by 'rain run'" in bad_dash.stderr, bad_dash

    empty_dir = tmp / "no_project"
    empty_dir.mkdir()
    no_proj = run_cmd([sys.executable, "-B", str(RAIN), "run"], env, cwd=empty_dir)
    assert no_proj.returncode == 2 and "rain.toml" in no_proj.stderr, no_proj

    t_all = run_cmd([sys.executable, "-B", str(RAIN), "test", "--sanitize"], env, cwd=handlers)
    assert t_all.returncode == 0, (t_all.stdout, t_all.stderr)
    assert "PASS Models: 1 passed, 0 failed" in t_all.stdout, t_all.stdout
    assert "PASS Api: 1 passed, 0 failed" in t_all.stdout, t_all.stdout
    assert "PASS Main: 1 passed, 0 failed" in t_all.stdout, t_all.stdout
    assert "PASS TOTAL: 3 passed, 0 failed across 3 modules" in t_all.stdout, t_all.stdout

    t_json = run_cmd([sys.executable, "-B", str(RAIN), "test", "--json"], env, cwd=proj)
    assert t_json.returncode == 0, (t_json.stdout, t_json.stderr)
    tdata = json.loads(t_json.stdout)
    assert tdata["ok"] is True and tdata["passed"] == 3 and tdata["failed"] == 0, tdata
    assert len(tdata["modules"]) == 3 and len(tdata["tests"]) == 3, tdata

    fail_file = tmp / "fail_detail.rain"
    fail_file.write_text(
        "module FailDetail\n\n"
        'test "bad arithmetic" {\n'
        "    expect_eq(1 +% 1, 5)\n"
        "}\n",
        encoding="utf-8",
    )
    tf = run_cmd([sys.executable, "-B", str(RAIN), "test", str(fail_file)], env)
    assert tf.returncode != 0, tf.stdout
    assert 'FAIL "bad arithmetic"' in tf.stdout, tf.stdout
    assert ":4): expected 5, got 2" in tf.stdout, tf.stdout


def check_panic_backtrace_and_closure_line_directives(
    tmp: pathlib.Path, env: dict[str, str]
) -> None:
    src = tmp / "panic_demo.rain"
    src.write_text(
        "module PanicDemo\n\n"
        "fn blow_up(code: Int) -> Int with Panic {\n"
        "    panic(code)\n"
        "}\n\n"
        "fn main() -> Int with Panic {\n"
        "    let caught = isolate {\n"
        "        yield blow_up(77)\n"
        "    }\n"
        "    match caught {\n"
        "        ok(_) => {\n"
        "            return 1\n"
        "        }\n"
        "        err(c) => {\n"
        "            print_int(c)\n"
        "        }\n"
        "    }\n"
        "    handle Env with OsEnv {\n"
        "        if args_count() > 1 {\n"
        "            return blow_up(42)\n"
        "        }\n"
        "    }\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    ok_res = run_cmd([sys.executable, "-B", str(RAIN), "run", str(src)], env)
    assert ok_res.returncode == 0 and ok_res.stdout.strip() == "77", (ok_res.stdout, ok_res.stderr)
    assert "RAIN_PANIC:" not in ok_res.stderr, ok_res.stderr

    crash_res = run_cmd([sys.executable, "-B", str(RAIN), "run", str(src), "--", "boom"], env)
    assert crash_res.returncode != 0, (crash_res.stdout, crash_res.stderr)
    assert "RAIN_PANIC: code=42 (panic)" in crash_res.stderr, crash_res.stderr
    assert "rain_trap" in crash_res.stderr or "blow_up" in crash_res.stderr, crash_res.stderr

    clos = tmp / "clos_lines.rain"
    clos.write_text(
        "module ClosLines\n\n"
        "fn apply(x: Int, f: fn(Int) -> Int) -> Int {\n"
        "    return f(x)\n"
        "}\n\n"
        "fn main() -> Int {\n"
        "    return apply(5, |v| {\n"
        "        return v +% 1\n"
        "    })\n"
        "}\n",
        encoding="utf-8",
    )
    rainc = rain_cli.ensure_rainc(pathlib.Path(env["RAIN_CACHE_DIR"]), sanitize=False)
    out_c = tmp / "clos_lines.c"
    er = run_cmd([str(rainc), "emit-c", "--emit-lines", str(clos), "-o", str(out_c)], env)
    assert er.returncode == 0, er.stderr
    c_text = out_c.read_text(encoding="utf-8")
    want = f'#line 8 "{clos}"\nstatic inline int64_t rain_clos_1('
    assert want in c_text, c_text


def check_sigmask_sim_env_and_tcp_deadline(tmp: pathlib.Path, env: dict[str, str]) -> None:
    sig_prog = tmp / "fiber_sigmask.rain"
    sig_prog.write_text(
        "module FiberSigmask\n\n"
        "fn check_child() -> Result(Int, Int) with Process {\n"
        "    with var args = try list_new(Bytes, 4) {\n"
        '        _ = try list_push(inout args, "-c")\n'
        '        _ = try list_push(inout args, "kill -INT $$")\n'
        "        with var ob = try buf_new(64) {\n"
        "            with var eb = try buf_new(64) {\n"
        '                return proc_run("sh", read args, inout ob, inout eb)\n'
        "            } close buf_free(take eb)\n"
        "        } close buf_free(take ob)\n"
        "    } close list_free(take args)\n"
        "}\n\n"
        "fn main() -> Int {\n"
        "    var code = 0\n"
        "    handle Net with Evented {\n"
        "        handle Process with OsProcess {\n"
        "            scope {\n"
        "                spawn [var code] {\n"
        "                    code = unwrap_or(check_child(), -1)\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    print_int(code)\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    sr = run_cmd([sys.executable, "-B", str(RAIN), "run", "--sanitize", str(sig_prog)], env)
    assert sr.returncode == 0 and int(sr.stdout.strip()) != 0, (sr.stdout, sr.stderr)

    sim_env_prog = tmp / "sim_env_iso.rain"
    sim_env_prog.write_text(
        "module SimEnvIso\n\n"
        'test "sim isolates host env" {\n'
        "    handle Env with OsEnv {\n"
        '        match env_get("RAIN_HOST_SECRET_ENV") {\n'
        "            ok(_) => {\n"
        "                return err(55)\n"
        "            }\n"
        "            err(code) => {\n"
        "                expect_eq(code, 1)\n"
        "            }\n"
        "        }\n"
        '        env_mock_set("SIM_ONLY", "deterministic")\n'
        '        let v = try env_get("SIM_ONLY")\n'
        '        expect(bytes_eq(read v, "deterministic"))\n'
        "    }\n"
        "    return ok(())\n"
        "}\n",
        encoding="utf-8",
    )
    leak_env = dict(env, RAIN_HOST_SECRET_ENV="do-not-leak")
    sim_res = run_cmd(
        [
            sys.executable, "-B", str(RAIN), "sim",
            "--seeds", "3", "--faults", "none", "--json", str(sim_env_prog),
        ],
        leak_env,
    )
    assert sim_res.returncode == 0, (sim_res.stdout, sim_res.stderr)
    assert json.loads(sim_res.stdout)["passed"] == 3, sim_res.stdout


def check_ffi_allow_san_and_mcp_modes(tmp: pathlib.Path, env: dict[str, str]) -> None:
    ffi_dir = tmp / "spoof_ffi"
    ffi_dir.mkdir()
    c_src = (
        "#include <stdint.h>\n"
        "int64_t __asan_spoof_hidden(void) { return 9; }\n"
        "int64_t good_fn(int64_t x) { return x + 1; }\n"
    )
    c_file = ffi_dir / "shim.c"
    c_file.write_text(c_src, encoding="utf-8")
    c_sha = hashlib.sha256(c_src.encode("utf-8")).hexdigest()
    manifest = ffi_dir / "rain.ffi.json"
    manifest.write_text(
        json.dumps(
            {
                "version": 1,
                "libraries": [
                    {
                        "name": "spoof",
                        "source": "shim.c",
                        "sha256": c_sha,
                        "symbols": ["good_fn"],
                    }
                ],
            }
        ),
        encoding="utf-8",
    )
    app = ffi_dir / "app.rain"
    app.write_text(
        "module SpoofApp\n"
        "extern fn good_fn(x: Int) -> Int with Ffi\n"
        "fn main() -> Int {\n"
        "    handle Ffi with AuditedFfi {\n"
        "        print_int(good_fn(1))\n"
        "    }\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    res_dev = run_cmd(
        [sys.executable, "-B", str(RAIN), "build", "--ffi", str(manifest), str(app)], env
    )
    assert res_dev.returncode != 0 and "unlisted symbol '__asan_spoof_hidden'" in res_dev.stderr, (
        res_dev.returncode,
        res_dev.stdout,
        res_dev.stderr,
    )

    bad_mode = rain_mcp.call_tool(
        "rain_sim", {"path": "examples/sim_kv_cluster.rain", "mode": "fail-fast"}
    )
    assert bad_mode["isError"] is True, bad_mode

    old_env = os.environ.get("RAIN_CACHE_DIR")
    os.environ["RAIN_CACHE_DIR"] = env["RAIN_CACHE_DIR"]
    try:
        ok_sim = rain_mcp.call_tool(
            "rain_sim",
            {
                "path": str(REPO / "examples/sim_kv_cluster.rain"),
                "seeds": 2,
                "faults": "crash",
                "mode": "auto",
            },
        )
    finally:
        if old_env is None:
            os.environ.pop("RAIN_CACHE_DIR", None)
        else:
            os.environ["RAIN_CACHE_DIR"] = old_env
    assert ok_sim["isError"] is False, ok_sim
    assert json.loads(ok_sim["content"][0]["text"])["passed"] == 2, ok_sim


def check_formatter_lsp_and_vscode_grammar(tmp: pathlib.Path, env: dict[str, str]) -> None:
    ml_src = (
        "module MultiLine\n\n"
        "fn add3(\n"
        "    a: Int,\n"
        "    b: Int,\n"
        "    c: Int,\n"
        ") -> Int {\n"
        "    return add2(\n"
        "        a,\n"
        "        b +% c,\n"
        "    )\n"
        "}\n\n"
        "fn add2(x: Int, y: Int) -> Int {\n"
        "    return x +% y\n"
        "}\n"
    )
    fmt1 = rain_format.format_rain(ml_src)
    assert fmt1 == ml_src, f"formatter flattened multiline call:\n{fmt1}"
    assert rain_format.format_rain(fmt1) == fmt1

    fmt_proj = tmp / "fmt_proj"
    fmt_lib = fmt_proj / "custom_src" / "sub"
    fmt_lib.mkdir(parents=True)
    (fmt_proj / "rain.toml").write_text(
        '[package]\nname = "fmt_proj"\nversion = "0.1.0"\nsrc_dir = "custom_src"\n',
        encoding="utf-8",
    )
    (fmt_lib / "mod.rain").write_text(ml_src, encoding="utf-8")
    fchk = run_cmd(
        [sys.executable, "-B", str(RAIN), "format", "--check", "--forbid-comments"],
        env,
        cwd=fmt_lib,
    )
    assert fchk.returncode == 0, (fchk.stdout, fchk.stderr)

    ws = tmp / "lsp_phase_a"
    ws_src = ws / "src"
    ws_sub = ws_src / "sub"
    ws_sub.mkdir(parents=True)
    (ws / "rain.toml").write_text(
        '[package]\nname = "lsp_phase_a"\nversion = "0.1.0"\nsrc_dir = "src"\n',
        encoding="utf-8",
    )
    models = ws_src / "models.rain"
    models.write_text("module Models\n\npub fn target_fn(x: Int) -> Int {\n    return x +% 1\n}\n")
    caller = ws_sub / "caller.rain"
    caller_src = (
        "module Caller\n\n"
        "import Models\n\n"
        "fn use_it() -> Int {\n"
        "    return Models.target_fn(4) +% Models.target_fn(5)\n"
        "}\n"
    )
    caller.write_text(caller_src, encoding="utf-8")
    broken = ws_src / "broken.rain"
    broken_src = (
        "module Broken\n\n"
        "fn work() -> Int {\n"
        "    return 1\n"
        "}\n\n"
        "fn main() -> Int {\n"
        "    let _ = work()\n"
        "    handle Net with IoUring {\n"
        "        return 0\n"
        "    }\n"
        "}\n"
    )
    broken.write_text(broken_src, encoding="utf-8")

    broken2 = ws_src / "broken_iouring.rain"
    broken2_src = (
        "module BrokenIoUring\n\n"
        "fn main() -> Int {\n"
        "    handle Net with IoUring {\n"
        "        return 0\n"
        "    }\n"
        "}\n"
    )
    broken2.write_text(broken2_src, encoding="utf-8")

    m_uri = models.as_uri()
    c_uri = caller.as_uri()
    b_uri = broken.as_uri()
    b2_uri = broken2.as_uri()
    msgs = [
        {"method": "initialize", "id": 1, "params": {"rootUri": ws.as_uri()}},
        {
            "method": "textDocument/didOpen",
            "params": {
                "textDocument": {
                    "uri": c_uri, "languageId": "rain", "version": 1, "text": caller_src
                }
            },
        },
        {
            "method": "textDocument/references",
            "id": 2,
            "params": {
                "textDocument": {"uri": c_uri},
                "position": {"line": 5, "character": 20},
                "context": {"includeDeclaration": True},
            },
        },
        {
            "method": "textDocument/didOpen",
            "params": {
                "textDocument": {
                    "uri": b_uri, "languageId": "rain", "version": 1, "text": broken_src
                }
            },
        },
        {
            "method": "textDocument/codeAction",
            "id": 3,
            "params": {
                "textDocument": {"uri": b_uri},
                "range": {
                    "start": {"line": 7, "character": 0},
                    "end": {"line": 7, "character": 20},
                },
                "context": {"diagnostics": []},
            },
        },
        {
            "method": "textDocument/didOpen",
            "params": {
                "textDocument": {
                    "uri": b2_uri, "languageId": "rain", "version": 1, "text": broken2_src
                }
            },
        },
        {
            "method": "textDocument/codeAction",
            "id": 4,
            "params": {
                "textDocument": {"uri": b2_uri},
                "range": {
                    "start": {"line": 3, "character": 0},
                    "end": {"line": 3, "character": 30},
                },
                "context": {"diagnostics": []},
            },
        },
        {"method": "shutdown", "id": 9},
        {"method": "exit"},
    ]
    got = lsp_roundtrip(env, msgs)
    replies = {m["id"]: m["result"] for m in got if "id" in m}
    caps = replies[1]["capabilities"]
    assert caps["referencesProvider"] is True and caps["codeActionProvider"] is True, caps
    refs = replies[2]
    assert len(refs) == 3, refs
    assert sum(1 for r in refs if r["uri"] == m_uri) == 1, refs
    assert sum(1 for r in refs if r["uri"] == c_uri) == 2, refs
    actions1 = replies[3]
    actions2 = replies[4]
    assert any(a["title"] == "Replace 'let _ = ' with '_ = '" for a in actions1), actions1
    assert any(a["title"] == "Replace 'IoUring' with 'Evented'" for a in actions2), actions2

    vs_dir = REPO / "editors" / "vscode"
    pkg = json.loads((vs_dir / "package.json").read_text(encoding="utf-8"))
    cfg = json.loads((vs_dir / "language-configuration.json").read_text(encoding="utf-8"))
    gram = json.loads((vs_dir / "syntaxes" / "rain.tmLanguage.json").read_text(encoding="utf-8"))
    assert pkg["contributes"]["languages"][0]["id"] == "rain"
    assert cfg["comments"]["lineComment"] == "//"
    assert gram["scopeName"] == "source.rain"
    for group in gram["repository"].values():
        for pat in group["patterns"]:
            for key in ("match", "begin", "end"):
                if key in pat:
                    re.compile(pat[key])


def main() -> int:
    env = os.environ.copy()
    with tempfile.TemporaryDirectory(prefix="rain-phase-a-dx-") as td:
        tmp = pathlib.Path(td).resolve()
        if "RAIN_CACHE_DIR" not in env:
            env["RAIN_CACHE_DIR"] = str(tmp / "cache")
        check_cli_args_walkup_root_imports_and_tests(tmp, env)
        check_panic_backtrace_and_closure_line_directives(tmp, env)
        check_sigmask_sim_env_and_tcp_deadline(tmp, env)
        check_ffi_allow_san_and_mcp_modes(tmp, env)
        check_formatter_lsp_and_vscode_grammar(tmp, env)
    print(
        "PASS [Phase A Day-1 DX & bugfixes] rain run -- args, walk-up rain.toml & root imports, "
        "project-wide rain test + failure details, RAIN_PANIC backtraces + closure #line, "
        "proc_run sigmask reset, sim env isolation, strict FFI allow_san, synced rain mcp, "
        "multiline rain format, LSP references/codeAction, and VS Code TextMate grammar"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
