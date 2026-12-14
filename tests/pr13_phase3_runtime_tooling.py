import io
import json
import os
import pathlib
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"
RUNTIME = REPO / "runtime"
sys.path.insert(0, str(REPO / "tools"))
import rain as rain_cli
import rain_diff
import rain_lsp
import rain_mcp


def run_cmd(cmd: list[str], env: dict[str, str], timeout: int = 120) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, cwd=REPO, env=env, text=True, capture_output=True, timeout=timeout)


def check_evented_and_rejected_iouring(tmp: pathlib.Path, env: dict[str, str]) -> None:
    bad = tmp / "bad_iouring.rain"
    bad.write_text(
        "module BadIoUring\n"
        "fn main() -> Int {\n"
        "    handle Net with IoUring {\n"
        "        return 0\n"
        "    }\n"
        "}\n",
        encoding="utf-8",
    )
    res = run_cmd([sys.executable, "-B", str(RAIN), "check", "--json", str(bad)], env)
    assert res.returncode != 0, (res.stdout, res.stderr)
    payload = json.loads(res.stdout)
    diags = [d for d in payload["diagnostics"] if d["code"] == "R501"]
    assert diags and "Evented" in diags[0]["fix_hint"], payload

    good = tmp / "good_evented_dns.rain"
    good.write_text(
        "module GoodEventedDns\n"
        "fn main() -> Int {\n"
        "    handle Net with Evented {\n"
        "        var port = 0\n"
        "        scope {\n"
        "            spawn [var port] {\n"
        "                match tcp_listen_addr(\"localhost\", 0) {\n"
        "                    ok(l0) => {\n"
        "                        with lst = l0 {\n"
        "                            port = tcp_local_port(read lst)\n"
        "                        } close tcp_close_listener(take lst)\n"
        "                    }\n"
        "                    err(_) => {}\n"
        "                }\n"
        "                match udp_bind_addr(\"localhost\", 0) {\n"
        "                    ok(u0) => {\n"
        "                        with u = u0 {\n"
        "                            let up = udp_local_port(read u)\n"
        "                            match buf_new(16) {\n"
        "                                ok(b0) => {\n"
        "                                    with var b = b0 {\n"
        "                                        _ = buf_append_bytes(inout b, \"hi\")\n"
        "                                        _ = udp_send_to_addr(read u, \"localhost\", up, read b)\n"
        "                                    } close buf_free(take b)\n"
        "                                }\n"
        "                                err(_) => {}\n"
        "                            }\n"
        "                        } close udp_close(take u)\n"
        "                    }\n"
        "                    err(_) => {}\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "        if port > 0 { print_int(1) } else { print_int(0) }\n"
        "    }\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    ok_res = run_cmd([sys.executable, "-B", str(RAIN), "run", "--sanitize", str(good)], env)
    assert ok_res.returncode == 0 and ok_res.stdout.strip() == "1", (ok_res.stdout, ok_res.stderr)


def check_release_zero_alloc_atomics(tmp: pathlib.Path, env: dict[str, str]) -> None:
    src = tmp / "alloc_rel.rain"
    src.write_text(
        "module AllocRel\n"
        "fn work() -> Result(Int, Int) {\n"
        "    with var xs = try list_new(Bytes, 8) {\n"
        "        _ = try list_push(inout xs, \"this-string-exceeds-23-bytes-for-heap-allocation\")\n"
        "        return ok(list_len(read xs))\n"
        "    } close list_free(take xs)\n"
        "}\n"
        "fn main() -> Int {\n"
        "    print_int(unwrap_or(work(), 0))\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    rel_bin = tmp / "alloc_rel_bin"
    dev_bin = tmp / "alloc_dev_bin"
    r1 = run_cmd(
        [sys.executable, "-B", str(RAIN), "build", "--release", str(src), "-o", str(rel_bin)],
        env,
    )
    assert r1.returncode == 0, (r1.stdout, r1.stderr)
    r2 = run_cmd(
        [sys.executable, "-B", str(RAIN), "build", str(src), "-o", str(dev_bin)],
        env,
    )
    assert r2.returncode == 0, (r2.stdout, r2.stderr)
    rr = run_cmd([str(rel_bin)], env)
    assert rr.returncode == 0 and rr.stdout.strip() == "1", (rr.stdout, rr.stderr)
    nm_rel = run_cmd(["nm", str(rel_bin)], env)
    nm_dev = run_cmd(["nm", str(dev_bin)], env)
    assert nm_rel.returncode == 0 and nm_dev.returncode == 0
    for sym in ("rain_alloc_inc", "rain_alloc_dec", "g_rain_live_allocs"):
        assert sym not in nm_rel.stdout, f"unexpected {sym} in --release binary"
        assert sym in nm_dev.stdout, f"expected {sym} in dev binary"


def check_proc_fork_fallback_and_vma_layout(tmp: pathlib.Path, env: dict[str, str]) -> None:
    cc = os.environ.get("RAIN_CC", "clang")
    harness = tmp / "rt_probe.c"
    harness.write_text(
        '#include "rain_rt_internal.h"\n'
        "static Rain_Bytes mk_b(const char *s) {\n"
        "    Rain_Bytes b = {0};\n"
        "    if (!rain_bytes_from_raw((const uint8_t *)s, (uint32_t)strlen(s), &b)) abort();\n"
        "    return b;\n"
        "}\n"
        "int main(void) {\n"
        "    Rain_FiberStack st = {0};\n"
        "    if (!rain_fiber_stack_map(&st)) return 10;\n"
        "    long page = sysconf(_SC_PAGESIZE);\n"
        "    if (st.mapping_size != RAIN_FIBER_STACK_BYTES + (size_t)page) return 11;\n"
        "    if (st.bottom != (uint8_t *)st.mapping + (size_t)page) return 12;\n"
        "    rain_fiber_stack_unmap(&st);\n"
        "    rain_fd_timeout_set(70000, 1234LL);\n"
        "    Rain_TcpStream ts = { .fd = 70000 };\n"
        "    if (RAIN_FD_CAP_MAX != 1048576u) return 13;\n"
        "    (void)ts;\n"
        "#if defined(__linux__)\n"
        "    int leak_pipe[2];\n"
        "    if (pipe(leak_pipe) != 0) return 20;\n"
        "    if (dup2(leak_pipe[0], 42) != 42) return 20;\n"
        "    g_rain_caps.process_h = RAIN_CAP_OS;\n"
        "    Rain_Bytes cmd = mk_b(\"sh\");\n"
        "    RainRes_List_Bytes_Int lr = rain_list_new_Bytes(2);\n"
        "    if (!lr.is_ok) return 21;\n"
        "    Rain_List_Bytes args = lr.ok;\n"
        "    (void)rain_list_push_Bytes(&args, mk_b(\"-c\"));\n"
        "    (void)rain_list_push_Bytes(&args, mk_b(\"ls /proc/self/fd\"));\n"
        "    RainRes_ByteBuf_Int ob = rain_buf_new(256);\n"
        "    RainRes_ByteBuf_Int eb = rain_buf_new(256);\n"
        "    RainRes_Int_Int pr = rain_proc_run(&cmd, &args, &ob.ok, &eb.ok);\n"
        "    close(42); close(leak_pipe[0]); close(leak_pipe[1]);\n"
        "    int rc = 0;\n"
        "    if (!pr.is_ok || pr.ok != 0) rc = 22;\n"
        "    char outbuf[512];\n"
        "    size_t n = ob.ok.len < 500u ? ob.ok.len : 500u;\n"
        "    outbuf[0] = '\\n';\n"
        "    memcpy(outbuf + 1, ob.ok.data, n);\n"
        "    outbuf[n + 1] = '\\n'; outbuf[n + 2] = '\\0';\n"
        "    if (strstr(outbuf, \"\\n42\\n\") != NULL) rc = 23;\n"
        "    rain_drop_Bytes(&cmd);\n"
        "    (void)rain_list_free_Bytes(args);\n"
        "    (void)rain_buf_free(ob.ok);\n"
        "    (void)rain_buf_free(eb.ok);\n"
        "    if (rc != 0) return rc;\n"
        "#endif\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )
    exe = tmp / "rt_probe"
    rt_srcs = [str(p) for p in sorted(RUNTIME.glob("rain_rt_*.c"))]
    res = run_cmd(
        [
            cc, "-std=c17", "-O1", "-DRAIN_FORCE_PROC_FORK",
            "-fsanitize=address,undefined", "-pthread",
            "-I", str(RUNTIME), str(harness), *rt_srcs, "-o", str(exe), "-lm",
        ],
        env,
    )
    assert res.returncode == 0, (res.stdout, res.stderr)
    rr = run_cmd([str(exe)], env)
    assert rr.returncode == 0, (rr.returncode, rr.stdout, rr.stderr)
    sys_src = (RUNTIME / "rain_rt_sys.c").read_text(encoding="utf-8")
    assert "u->fd >= 4096" not in sys_src and "s->fd >= 16384" not in sys_src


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


def check_lsp_cache_coalesce_and_completions(tmp: pathlib.Path, env: dict[str, str]) -> None:
    ws = tmp / "lsp_ws"
    ws.mkdir()
    helper = ws / "helper.rain"
    helper.write_text("module Helper\npub fn answer() -> Int { return 42 }\n", encoding="utf-8")
    app = ws / "app.rain"
    base = (
        "module App\n"
        "import std.Http\n"
        "import Helper\n"
        "fn local_helper(x: Int) -> Int { return x +% 1 }\n"
        "fn main() -> Int { return local_helper(Helper.answer()) }\n"
    )
    app.write_text(base, encoding="utf-8")

    old_cache_env = os.environ.get("RAIN_CACHE_DIR")
    os.environ["RAIN_CACHE_DIR"] = env["RAIN_CACHE_DIR"]
    try:
        rainc = rain_cli.ensure_rainc(rain_cli.cache_root(), sanitize=False)
        dep_cache: dict = {}
        cold_stats: dict = {}
        info1 = rain_lsp.inspect_project(
            rain_cli, rainc, app, {app: base}, dep_cache=dep_cache, stats=cold_stats
        )
        assert info1["ok"], info1
        assert cold_stats["rainc_calls"] >= 3, cold_stats

        warm_stats: dict = {}
        edited = base.replace("x +% 1", "x +% 2")
        info2 = rain_lsp.inspect_project(
            rain_cli, rainc, app, {app: edited}, dep_cache=dep_cache, stats=warm_stats
        )
        assert info2["ok"], info2
        assert warm_stats["rainc_calls"] == 1, warm_stats

        inv_stats: dict = {}
        new_helper = "module Helper\npub fn answer() -> Int { return 99 }\npub fn extra() -> Int { return 1 }\n"
        info3 = rain_lsp.inspect_project(
            rain_cli, rainc, app, {app: edited, helper: new_helper},
            dep_cache=dep_cache, stats=inv_stats,
        )
        assert info3["ok"], info3
        assert inv_stats["rainc_calls"] == 3, inv_stats
        assert any(s["name"] == "extra" for s in info3["imported_symbols"]), info3
    finally:
        if old_cache_env is None:
            os.environ.pop("RAIN_CACHE_DIR", None)
        else:
            os.environ["RAIN_CACHE_DIR"] = old_cache_env

    uri = app.as_uri()
    msgs = [
        {"method": "initialize", "id": 1, "params": {"rootUri": ws.as_uri()}},
        {"method": "textDocument/didOpen", "params": {
            "textDocument": {"uri": uri, "languageId": "rain", "version": 1, "text": base}
        }},
    ]
    for idx in range(2, 22):
        msgs.append({
            "method": "textDocument/didChange",
            "params": {
                "textDocument": {"uri": uri, "version": idx},
                "contentChanges": [{"text": base.replace("x +% 1", f"x +% {idx}")}],
            },
        })
    probe_src = base + "fn probe() -> Int { let a = lo\n    ret\n    let b = Http\n    // ret\n    return 0\n}\n"
    msgs += [
        {"method": "textDocument/didChange", "params": {
            "textDocument": {"uri": uri, "version": 22},
            "contentChanges": [{"text": probe_src}],
        }},
        {"method": "textDocument/completion", "id": 2, "params": {
            "textDocument": {"uri": uri}, "position": {"line": 5, "character": len("fn probe() -> Int { let a = lo")}
        }},
        {"method": "textDocument/completion", "id": 3, "params": {
            "textDocument": {"uri": uri}, "position": {"line": 6, "character": len("    ret")}
        }},
        {"method": "textDocument/completion", "id": 4, "params": {
            "textDocument": {"uri": uri}, "position": {"line": 7, "character": len("    let b = Http")}
        }},
        {"method": "textDocument/completion", "id": 5, "params": {
            "textDocument": {"uri": uri}, "position": {"line": 8, "character": len("    // ret")}
        }},
        {"method": "shutdown", "id": 9},
        {"method": "exit"},
    ]
    got = lsp_roundtrip(env, msgs)
    pub_diags = [m for m in got if m.get("method") == "textDocument/publishDiagnostics"]
    assert len(pub_diags) <= 3, f"expected burst didChange coalescing, got {len(pub_diags)} publishes"
    replies = {m["id"]: m["result"] for m in got if "id" in m}
    assert "local_helper" in {x["label"] for x in replies[2]}, replies[2]
    assert {"return", "retry"} <= {x["label"] for x in replies[3]}, replies[3]
    assert {"Http", "HttpError"} <= {x["label"] for x in replies[4]}, replies[4]
    assert replies[5] == [], replies[5]


def check_compiler_backed_diff_and_mcp(tmp: pathlib.Path, env: dict[str, str]) -> None:
    assert not (REPO / "tools" / "rain_docs.py").exists()
    assert (REPO / "site" / "build.py").is_file()

    d_mock = tmp / "diff_mock.rain"
    d_mock2 = tmp / "diff_mock2.rain"
    d_os = tmp / "diff_os.rain"
    d_mock.write_text(
        "module Cap\nfn run() -> Int {\n    handle Files with MockFiles {\n        return 0\n    }\n}\n",
        encoding="utf-8",
    )
    d_mock2.write_text(
        "module Cap\nfn run() -> Int {\n    handle Clock with MockClock {\n        return 0\n    }\n}\n",
        encoding="utf-8",
    )
    d_os.write_text(
        "module Cap\nfn run() -> Int {\n    handle Files with OsFiles {\n        return 0\n    }\n}\n",
        encoding="utf-8",
    )
    r_mock = rain_diff.compute_semantic_diff(d_mock, d_mock2)
    assert not r_mock["capability_escalation"] and r_mock["handler_deltas"], r_mock
    r_esc = rain_diff.compute_semantic_diff(d_mock, d_os)
    assert r_esc["capability_escalation"], r_esc
    assert r_esc["handler_deltas"] == [
        {"owner": "run", "added_handlers": ["Files:OsFiles"], "removed_handlers": ["Files:MockFiles"]}
    ], r_esc

    bad_calls = [
        ("rain_sim", {"path": str(d_mock), "seeds": 0}),
        ("rain_sim", {"path": str(d_mock), "rate": 101}),
        ("rain_sim", {"path": str(d_mock), "jobs": 99}),
        ("rain_sim", {"path": str(d_mock), "faults": "bogus"}),
        ("rain_sim", {"path": str(d_mock), "mode": "nope"}),
        ("rain_check", {"path": str(tmp / "missing.rain")}),
        ("rain_check", {"path": str(d_mock), "extra": True}),
        ("rain_check", ["not-a-dict"]),
    ]
    for tname, targs in bad_calls:
        out = rain_mcp.call_tool(tname, targs)
        assert out["isError"], (tname, targs, out)
        payload = json.loads(out["content"][0]["text"])
        assert payload["ok"] is False and payload["error"], payload

    timeout_env = dict(env, RAIN_MCP_TIMEOUT="0.05")
    reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/call", "params": {
            "name": "rain_sim",
            "arguments": {"path": "examples/sim_kv_cluster.rain", "seeds": 100},
        }},
    ]
    mcp_res = subprocess.run(
        [sys.executable, "-B", str(RAIN), "mcp"],
        cwd=REPO,
        input="\n".join(json.dumps(r) for r in reqs) + "\n",
        env=timeout_env,
        text=True,
        capture_output=True,
        timeout=30,
    )
    assert mcp_res.returncode == 0, mcp_res.stderr
    resps = [json.loads(ln) for ln in mcp_res.stdout.splitlines() if ln.strip()]
    assert len(resps) == 2 and resps[1]["result"]["isError"], resps
    assert "timed out" in resps[1]["result"]["content"][0]["text"], resps[1]


def main() -> int:
    env = os.environ.copy()
    with tempfile.TemporaryDirectory(prefix="rain-phase3-rt-") as td:
        tmp = pathlib.Path(td)
        if "RAIN_CACHE_DIR" not in env:
            env["RAIN_CACHE_DIR"] = str(tmp / "cache")
        check_evented_and_rejected_iouring(tmp, env)
        check_release_zero_alloc_atomics(tmp, env)
        check_proc_fork_fallback_and_vma_layout(tmp, env)
        check_lsp_cache_coalesce_and_completions(tmp, env)
        check_compiler_backed_diff_and_mcp(tmp, env)
    print(
        "PASS [Phase 3A/3B runtime & tooling] Evented handler + IoUring rejected, "
        "0 alloc atomics in --release, Linux proc_run fork/close_range fallback, "
        "1M FD ceiling & 2-VMA stacks, LSP .raini cache + coalescing + unqualified completion, "
        "compiler-backed rain diff handler_deltas, hardened rain mcp + site/build.py"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
