import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
from typing import Any, Dict, List, Optional

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN_BIN = REPO / "bin" / "rain"
TESTS_DIR = REPO / "tests"
for extra_dir in (str(REPO), str(TESTS_DIR)):
    if extra_dir not in sys.path:
        sys.path.insert(0, extra_dir)
import _rain_test_util as rtu


def run_rain(
    args: List[str],
    env: Dict[str, str],
    *,
    cwd: Optional[pathlib.Path] = None,
    stdin_text: Optional[str] = None,
    binary: Optional[pathlib.Path] = None,
) -> subprocess.CompletedProcess[str]:
    cmd = [str(binary), *args] if binary is not None else [str(RAIN_BIN), *args]
    return subprocess.run(
        cmd,
        cwd=str(cwd or REPO),
        env=env,
        input=stdin_text,
        text=True,
        capture_output=True,
        timeout=60,
    )


def test_low_token_agent_context() -> None:
    agents_b = len((REPO / "AGENTS.md").read_bytes())
    assert agents_b < 2048, f"AGENTS.md too large: {agents_b} B"
    res = subprocess.run(
        [sys.executable, "-B", str(REPO / "tools" / "build_agent_spec.py"), "--check"],
        cwd=str(REPO),
        text=True,
        capture_output=True,
        timeout=30,
    )
    assert res.returncode == 0, f"build_agent_spec --check failed: {res.stdout}\n{res.stderr}"
    spec_txt = (REPO / "docs" / "AGENT_SPEC.md").read_text(encoding="utf-8")
    assert (len(spec_txt.encode("utf-8")) + 3) // 4 < 4000
    print("PASS [pr37] low-token AGENTS.md (<2 KB) & CI-compiled AGENT_SPEC.md (<4k tokens)")


def test_symbol_scoped_doc_and_inspect(env: Dict[str, str]) -> None:
    r_full = run_rain(["doc", "--json", "std.Http"], env)
    r_sym = run_rain(["doc", "--json", "--symbol", "parse_request", "std.Http"], env)
    assert r_full.returncode == 0 and r_sym.returncode == 0, (r_full.stderr, r_sym.stderr)
    p_sym = json.loads(r_sym.stdout)
    assert p_sym["ok"] is True and p_sym["symbol"] == "parse_request"
    assert len(p_sym["modules"]) == 1
    assert [f["name"] for f in p_sym["modules"][0]["functions"]] == ["parse_request"]
    assert len(r_sym.stdout) * 5 < len(r_full.stdout), "expected >80% doc --symbol reduction"

    r_miss = run_rain(["doc", "--json", "--symbol", "no_such_symbol_xyz", "std.Http"], env)
    assert r_miss.returncode == 1
    p_miss = json.loads(r_miss.stdout)
    assert p_miss["ok"] is False and "available_symbols" in p_miss

    i_full = run_rain(["inspect", "std/http.rain"], env)
    i_sym = run_rain(["inspect", "--symbol", "parse_request", "std/http.rain"], env)
    assert i_full.returncode == 0 and i_sym.returncode == 0
    pi = json.loads(i_sym.stdout)
    assert pi["ok"] is True and pi["symbol"] == "parse_request"
    assert any(s["name"] == "parse_request" for s in pi["symbols"])
    assert len(i_sym.stdout) * 5 < len(i_full.stdout), "expected >80% inspect --symbol reduction"

    i_miss = run_rain(["inspect", "--symbol", "no_such_symbol_xyz", "std/http.rain"], env)
    assert i_miss.returncode == 1
    pm = json.loads(i_miss.stdout)
    assert pm["ok"] is False and "available_symbols" in pm
    print("PASS [pr37] symbol-scoped rain doc & rain inspect (>80% reduction + negative JSON)")


def test_stdin_virtual_path_and_dep_cache(env: Dict[str, str], tmp: pathlib.Path) -> None:
    vdir = tmp / "virt_proj"
    vdir.mkdir()
    (vdir / "helper.rain").write_text(
        "module Helper\n\npub fn add_one(x: Int) -> Int {\n    if x < 1000 {\n"
        "        return x + 1\n    }\n    return 0\n}\n",
        encoding="utf-8",
    )
    virt = vdir / "unsaved_main.rain"
    code = (
        "module UnsavedMain\n\nimport Helper\n\n"
        "pub fn run_it() -> Int {\n    return Helper.add_one(41)\n}\n"
    )
    r_ok = run_rain(
        ["check", "--stdin", "--virtual-path", str(virt), "--json"], env, stdin_text=code
    )
    assert r_ok.returncode == 0, f"stdin check failed: {r_ok.stdout}\n{r_ok.stderr}"
    payload = json.loads(r_ok.stdout)
    assert payload["ok"] is True and payload["file"] == str(virt)
    assert not virt.exists(), "virtual-path must not write to disk"

    bad_code = "module BadVirt\n\nimport Helper\n\nfn f() -> Int {\n    return Helper.nope()\n}\n"
    r_bad = run_rain(
        ["check", "--stdin", "--virtual-path", str(virt), "--json"], env, stdin_text=bad_code
    )
    assert r_bad.returncode != 0
    pb = json.loads(r_bad.stdout)
    assert pb["ok"] is False and pb["file"] == str(virt) and len(pb["diagnostics"]) >= 1

    raw_proc = subprocess.run(
        [
            str(RAIN_BIN),
            "check",
            "--stdin",
            "--virtual-path",
            str(virt),
            "--json",
        ],
        input=b"\xff\xfe\xfd",
        capture_output=True,
        env=env,
        cwd=str(REPO),
        timeout=30,
    )
    assert raw_proc.returncode != 0
    pu = json.loads(raw_proc.stdout.decode("utf-8"))
    assert pu["ok"] is False and "UTF-8" in pu["error"]

    lsp_dir = pathlib.Path(env["RAIN_CACHE_DIR"]) / "lsp_ifaces"
    info1 = rtu.inspect_file(virt, code=code, env=env)
    assert info1["ok"] is True
    snap1 = {p.name: p.stat().st_mtime_ns for p in lsp_dir.glob("*")}
    code2 = code.replace("41", "42")
    info2 = rtu.inspect_file(virt, code=code2, env=env)
    assert info2["ok"] is True
    snap2 = {p.name: p.stat().st_mtime_ns for p in lsp_dir.glob("*")}
    assert snap2 == snap1, (snap1, snap2)
    print("PASS [pr37] --stdin --virtual-path, invalid UTF-8 JSON error, & warm dep cache")


def test_universal_json_errors(env: Dict[str, str], tmp: pathlib.Path) -> None:
    missing = str(tmp / "missing_xyz.rain")
    cases = [
        ["check", "--json", missing],
        ["check", "--json", "--bogus-flag", missing],
        ["doc", "--json", "does.NotExist"],
        ["format", "--json", missing],
        ["audit", "--json", missing],
        ["diff", "--json", missing],
        ["sim", "--json", missing],
    ]
    for args in cases:
        res = run_rain(args, env)
        assert res.returncode != 0, f"expected non-zero for {args}"
        payload = json.loads(res.stdout)
        assert payload.get("ok") is False, f"expected ok:false JSON for {args}, got {payload}"

    ok_file = tmp / "ok_build.rain"
    ok_file.write_text("module OkB\n\nfn main() -> Int {\n    return 0\n}\n", encoding="utf-8")
    rb = run_rain(["build", "--json", str(ok_file), "-o", str(tmp / "ok_bin")], env)
    assert rb.returncode == 0, rb.stderr
    pb = json.loads(rb.stdout)
    assert pb["ok"] is True and pb["output"] == str(tmp / "ok_bin")
    rf = run_rain(["format", "--check", "--json", str(ok_file)], env)
    assert rf.returncode == 0
    pf = json.loads(rf.stdout)
    assert pf["ok"] is True and len(pf["files"]) == 1
    print("PASS [pr37] universal --json envelopes on error & success paths")


def test_mcp_hardening_and_readonly_tools(env: Dict[str, str], tmp: pathlib.Path) -> None:
    ugly = tmp / "mcp_fmt.rain"
    ugly.write_text("module M\nfn f()->Int{return 1}\n", encoding="utf-8")
    virt = tmp / "mcp_virt.rain"
    vcode = "module MV\n\npub fn add(a: Int) -> Int {\n    if a < 10 {\n        return a + 1\n    }\n    return 0\n}\n"
    reqs = [
        {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}},
        {"jsonrpc": "2.0", "id": 2, "method": "tools/list"},
        {
            "jsonrpc": "2.0",
            "id": 3,
            "method": "tools/call",
            "params": {"name": "rain_check", "arguments": {"path": str(ugly), "filter": "dead"}},
        },
        {
            "jsonrpc": "2.0",
            "id": 4,
            "method": "tools/call",
            "params": {"name": "rain_check", "arguments": {"path": str(virt), "code": vcode}},
        },
        {
            "jsonrpc": "2.0",
            "id": 5,
            "method": "tools/call",
            "params": {
                "name": "rain_doc",
                "arguments": {"target": "std.Http", "symbol": "parse_request"},
            },
        },
        {
            "jsonrpc": "2.0",
            "id": 6,
            "method": "tools/call",
            "params": {
                "name": "rain_inspect",
                "arguments": {"path": str(virt), "code": vcode, "symbol": "add"},
            },
        },
        {
            "jsonrpc": "2.0",
            "id": 7,
            "method": "tools/call",
            "params": {"name": "rain_format", "arguments": {"path": str(ugly), "write": True}},
        },
    ]
    res = run_rain(["mcp"], env, stdin_text="\n".join(json.dumps(r) for r in reqs) + "\n")
    assert res.returncode == 0, res.stderr
    replies = {r["id"]: r["result"] for r in (json.loads(ln) for ln in res.stdout.splitlines())}
    names = [t["name"] for t in replies[2]["tools"]]
    assert names == [
        "rain_check",
        "rain_doc",
        "rain_inspect",
        "rain_test",
        "rain_sim",
        "rain_diff",
        "rain_format",
        "rain_audit",
    ], names
    assert replies[3]["isError"] is True, "dead 'filter' argument on rain_check must fail"
    assert replies[4]["isError"] is False
    assert json.loads(replies[4]["content"][0]["text"])["ok"] is True
    assert replies[5]["isError"] is False
    assert json.loads(replies[5]["content"][0]["text"])["symbol"] == "parse_request"
    assert replies[6]["isError"] is False
    assert json.loads(replies[6]["content"][0]["text"])["symbol"] == "add"
    fmt_p = json.loads(replies[7]["content"][0]["text"])
    assert fmt_p["ok"] is True and fmt_p["written"] is True and "formatted" not in fmt_p, fmt_p

    t_env = dict(env, RAIN_MCP_TIMEOUT="0.05")
    t_reqs = [
        {
            "jsonrpc": "2.0",
            "id": 10,
            "method": "tools/call",
            "params": {
                "name": "rain_audit",
                "arguments": {"path": str(REPO / "std" / "http.rain"), "verify_lean": True},
            },
        },
        {
            "jsonrpc": "2.0",
            "id": 11,
            "method": "tools/call",
            "params": {
                "name": "rain_diff",
                "arguments": {
                    "old_path": str(REPO / "std" / "http.rain"),
                    "new_path": str(REPO / "std" / "json.rain"),
                },
            },
        },
    ]
    tres = run_rain(["mcp"], t_env, stdin_text="\n".join(json.dumps(r) for r in t_reqs) + "\n")
    assert tres.returncode == 0
    trep = {r["id"]: r["result"] for r in (json.loads(ln) for ln in tres.stdout.splitlines())}
    assert trep[10]["isError"] is True and "timed out" in trep[10]["content"][0]["text"]
    assert trep[11]["isError"] is True and "timed out" in trep[11]["content"][0]["text"]
    print("PASS [pr37] MCP 8 tools, dead filter rejected, write:true compact, & timeout enforced")


def test_spans_safe_edits_and_lsp_no_unsafe(env: Dict[str, str], tmp: pathlib.Path) -> None:
    from benchmarks.ax_bench import apply_edits_to_text

    unsafe_cases = [
        (
            "unsafe_r207.rain",
            "module U1\n\nfn g() -> Result(Int, Int) {\n    return ok(1)\n}\n\n"
            "fn f() -> Int {\n    g()\n    return 0\n}\n",
            {"R202", "R207"},
        ),
        (
            "unsafe_r503.rain",
            "module U2\n\nfn f(a: Int, b: Int) -> Int {\n    return a + b\n}\n",
            {"R503"},
        ),
        (
            "unsafe_r501.rain",
            "module U3\n\nfn f(a: Int, b: Int) -> Int {\n    return a / b\n}\n",
            {"R501"},
        ),
    ]
    lsp_msgs: List[Dict[str, Any]] = [
        {"id": 1, "method": "initialize", "params": {"rootUri": tmp.as_uri()}},
        {"method": "initialized", "params": {}},
    ]
    req_ids: List[int] = []
    for idx, (fname, src, want_codes) in enumerate(unsafe_cases, start=10):
        up = tmp / fname
        up.write_text(src, encoding="utf-8")
        r_un = run_rain(["check", "--json", str(up)], env)
        assert r_un.returncode != 0, fname
        pu = json.loads(r_un.stdout)
        codes = {d["code"] for d in pu["diagnostics"]}
        assert codes & want_codes, f"{fname}: expected {want_codes}, got {codes}"
        for d in pu["diagnostics"]:
            assert not d.get("suggested_edits"), f"unsafe suggested_edit emitted for {d}"
            assert isinstance(d.get("end_line"), int) and isinstance(d.get("end_col"), int)
        lsp_msgs.append(
            {
                "method": "textDocument/didOpen",
                "params": {"textDocument": {"uri": up.as_uri(), "languageId": "rain", "version": 1, "text": src}},
            }
        )
        lsp_msgs.append(
            {
                "id": idx,
                "method": "textDocument/codeAction",
                "params": {
                    "textDocument": {"uri": up.as_uri()},
                    "range": {"start": {"line": 0, "character": 0}, "end": {"line": 20, "character": 0}},
                    "context": {"diagnostics": []},
                },
            }
        )
        req_ids.append(idx)
    lsp_msgs.extend([{"id": 99, "method": "shutdown", "params": None}, {"method": "exit", "params": None}])
    lsp_rc, lsp_out, lsp_err = rtu.lsp_session(lsp_msgs, env=env)
    assert lsp_rc == 0, lsp_err
    lsp_replies = {m["id"]: m for m in lsp_out if "id" in m}
    for rid in req_ids:
        acts = lsp_replies[rid].get("result") or []
        assert acts == [], f"LSP must never emit unsafe quickfix: {acts}"

    const_src = (
        "module QConst\n\nimport std.Time\n\n"
        "fn f() -> Int {\n    return Time.MS_PER_SEC\n}\n"
    )
    cp = tmp / "qconst.rain"
    cp.write_text(const_src, encoding="utf-8")
    rc = run_rain(["check", "--json", str(cp)], env)
    assert rc.returncode != 0
    pc = json.loads(rc.stdout)
    edits = [ed for d in pc["diagnostics"] for ed in d.get("suggested_edits", [])]
    assert len(edits) == 1 and edits[0]["safety"] == "behavior_preserving"
    cp.write_text(apply_edits_to_text(const_src, edits), encoding="utf-8")
    assert run_rain(["check", "--json", str(cp)], env).returncode == 0
    print("PASS [pr37] spans, safe behavior_preserving suggested_edits, & 0 unsafe LSP/CLI edits")


def test_bounded_parser_recovery(env: Dict[str, str], tmp: pathlib.Path) -> None:
    broken = tmp / "recover.rain"
    broken.write_text(
        "module Rec\n\n"
        "fn a(x: Int) -> Int {\n    let y = x +\n    return 1\n}\n\n"
        "fn b(z: Int) -> Int {\n    return (z + 2\n}\n\n"
        "fn c() -> Int {\n    let k =\n    return 3\n}\n",
        encoding="utf-8",
    )
    r = run_rain(["check", "--json", str(broken)], env)
    assert r.returncode != 0
    p = json.loads(r.stdout)
    assert len(p["diagnostics"]) >= 3, p
    assert any("found" in d["message"] for d in p["diagnostics"]), p
    assert all("at least one declaration" not in d["message"] for d in p["diagnostics"]), p

    unclosed = tmp / "unclosed.rain"
    unclosed.write_text("module U\n\nfn a() -> Int {\n    if true {\n", encoding="utf-8")
    ru = run_rain(["check", "--json", str(unclosed)], env)
    assert ru.returncode != 0
    pu = json.loads(ru.stdout)
    assert len(pu["diagnostics"]) >= 1
    assert all("at least one declaration" not in d["message"] for d in pu["diagnostics"])
    print("PASS [pr37] bounded top-level declaration parser recovery & expected/found spans")


def test_field_path_wuffs_soundness(env: Dict[str, str], tmp: pathlib.Path) -> None:
    good = tmp / "field_wuffs_ok.rain"
    good.write_text(
        "module FieldOk\n\nstruct Bag { items: List(Int) }\n\n"
        "pub fn sum_bag(b: read Bag) -> Result(Int, Int) {\n"
        "    var acc = 0\n"
        "    var i = 0\n"
        "    while i < list_len(read b.items) {\n"
        "        acc = try add_checked(acc, b.items[i]) else 1\n"
        "        i = i + 1\n"
        "    }\n"
        "    return ok(acc)\n"
        "}\n\n"
        "pub fn first_after_push(b: inout Bag) -> Result(Int, Int) {\n"
        "    if list_len(read b.items) > 0 {\n"
        "        _ = try list_push(inout b.items, 9) else 1\n"
        "        return ok(b.items[0])\n"
        "    }\n"
        "    return err(1)\n"
        "}\n\n"
        "pub fn first_via_let_guard(b: read Bag) -> Result(Int, Int) {\n"
        "    let n = list_len(read b.items)\n"
        "    if n <= 0 {\n"
        "        return err(1)\n"
        "    }\n"
        "    return ok(b.items[0])\n"
        "}\n\n"
        "test \"field_wuffs_runs\" {\n"
        "    var xs = try list_new(Int, 4) else 1\n"
        "    _ = try list_push(inout xs, 10) else 1\n"
        "    _ = try list_push(inout xs, 20) else 1\n"
        "    var b = Bag { items: xs }\n"
        "    expect_eq(try sum_bag(read b) else 1, 30)\n"
        "    expect_eq(try first_via_let_guard(read b) else 1, 10)\n"
        "    expect_eq(try first_after_push(inout b) else 1, 10)\n"
        "}\n",
        encoding="utf-8",
    )
    cert_p = tmp / "field_wuffs.certs.json"
    rc = run_rain(["check", "--emit-certs", str(cert_p), str(good)], env)
    assert rc.returncode == 0, rc.stderr
    cc = subprocess.run(
        [str(RAIN_BIN), "verify-certs", str(cert_p), "--source", str(good)],
        cwd=str(REPO),
        text=True,
        capture_output=True,
        timeout=30,
    )
    assert cc.returncode == 0, f"field-path certs failed:\n{cc.stdout}\n{cc.stderr}"
    rt = run_rain(["test", "--sanitize", "--json", str(good)], env)
    assert rt.returncode == 0, f"field_wuffs_ok test failed:\n{rt.stdout}\n{rt.stderr}"

    neg_cases = {
        "pop_invalidates": (
            "module N1\n\nstruct Bag { items: List(Int) }\n\n"
            "fn f(b: inout Bag, i: Int) -> Int {\n"
            "    if i >= 0 and i < list_len(read b.items) {\n"
            "        _ = list_pop(inout b.items)\n"
            "        return b.items[i]\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
        "field_assign_invalidates": (
            "module N2\n\nstruct Bag { items: List(Int) }\n\n"
            "fn f(b: inout Bag, other: take List(Int), i: Int) -> Int {\n"
            "    if i >= 0 and i < list_len(read b.items) {\n"
            "        b.items = other\n"
            "        return b.items[i]\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
        "root_assign_invalidates": (
            "module N3\n\nstruct Bag { items: List(Int) }\n\n"
            "fn f(b: inout Bag, other: take Bag, i: Int) -> Int {\n"
            "    if i >= 0 and i < list_len(read b.items) {\n"
            "        b = other\n"
            "        return b.items[i]\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
        "loop_pop_invalidates": (
            "module N4\n\nstruct Bag { items: List(Int) }\n\n"
            "fn f(b: inout Bag, i: Int) -> Int {\n"
            "    if i >= 0 and i < list_len(read b.items) {\n"
            "        var k = 0\n"
            "        while k < 2 {\n"
            "            _ = list_pop(inout b.items)\n"
            "            k = k + 1\n"
            "        }\n"
            "        return b.items[i]\n"
            "    }\n"
            "    return 0\n"
            "}\n"
        ),
    }
    for name, src in neg_cases.items():
        np = tmp / f"{name}.rain"
        np.write_text(src, encoding="utf-8")
        rn = run_rain(["check", "--json", str(np)], env)
        assert rn.returncode != 0, f"{name} MUST be rejected with R504"
        pn = json.loads(rn.stdout)
        r504 = [d for d in pn["diagnostics"] if d["code"] == "R504"]
        assert r504, f"{name} expected R504, got {pn}"
        hint = r504[0]["fix_hint"]
        assert "b.items" in hint and "container" not in hint, f"{name} bad hint: {hint}"
    print("PASS [pr37] field-path Wuffs s.items[i] positive+certs & 4 mutation-invalidation negatives")


def test_width_hints_casts_and_r107(env: Dict[str, str], tmp: pathlib.Path) -> None:
    w_r503 = tmp / "width_r503.rain"
    w_r503.write_text(
        "module WidthR503\n\n"
        "fn add_u8(a: u8, b: u8) -> u8 {\n    return a + b\n}\n\n"
        "fn add_i64(a: Int, b: Int) -> Int {\n    return a + b\n}\n",
        encoding="utf-8",
    )
    rw1 = run_rain(["check", "--json", str(w_r503)], env)
    assert rw1.returncode != 0
    pw1 = json.loads(rw1.stdout)
    d_u8 = [d for d in pw1["diagnostics"] if d["line"] == 4][0]
    d_i64 = [d for d in pw1["diagnostics"] if d["line"] == 8][0]
    assert "u8" in d_u8["fix_hint"] and "add_checked" not in d_u8["fix_hint"], d_u8
    assert "add_checked" in d_i64["fix_hint"], d_i64

    w_r501 = tmp / "width_r501.rain"
    w_r501.write_text(
        "module WidthR501\n\n"
        "fn div_u32(a: u32, b: u32) -> u32 {\n    return a / b\n}\n\n"
        "fn div_i64(a: Int, b: Int) -> Int {\n    return a / b\n}\n",
        encoding="utf-8",
    )
    rw2 = run_rain(["check", "--json", str(w_r501)], env)
    assert rw2.returncode != 0
    pw2 = json.loads(rw2.stdout)
    d_u32 = [d for d in pw2["diagnostics"] if d["line"] == 4][0]
    d_div_i64 = [d for d in pw2["diagnostics"] if d["line"] == 8][0]
    assert "Int(a)" in d_u32["fix_hint"], d_u32
    assert "div_checked/rem_checked(a, b)" in d_div_i64["fix_hint"], d_div_i64

    cast_ok = tmp / "casts_r107_ok.rain"
    cast_ok.write_text(
        "module CastR107\n\n"
        "test \"int_float64_and_r107\" {\n"
        "    let a: u32 = u32(42)\n"
        "    let b: f32 = f32(1.5)\n"
        "    expect_eq(Int(a), 42)\n"
        "    let f: Float64 = Float64(b)\n"
        "    expect(f > 1.4 and f < 1.6)\n"
        "    let c = try cast_checked(Int, u64(99)) else 1\n"
        "    expect_eq(c, 99)\n"
        "    var xs = try list_new(Int, 4) else 1\n"
        "    _ = try list_push(inout xs, list_len(read xs)) else 1\n"
        "    _ = try list_push(inout xs, list_len(read xs)) else 1\n"
        "    _ = try list_set(inout xs, 0, list_len(read xs)) else 1\n"
        "    if list_len(read xs) >= 2 {\n"
        "        expect_eq(xs[0], 2)\n"
        "        expect_eq(xs[1], 1)\n"
        "    } else {\n"
        "        expect(false)\n"
        "    }\n"
        "}\n",
        encoding="utf-8",
    )
    rt = run_rain(["test", "--sanitize", "--json", str(cast_ok)], env)
    assert rt.returncode == 0, f"casts/r107 test failed:\n{rt.stdout}\n{rt.stderr}"

    narrow = tmp / "narrow_int.rain"
    narrow.write_text("module N\n\nfn bad(x: u64) -> Int {\n    return Int(x)\n}\n", encoding="utf-8")
    rn = run_rain(["check", "--json", str(narrow)], env)
    assert rn.returncode != 0
    assert any(d["code"] == "R505" for d in json.loads(rn.stdout)["diagnostics"])

    bad_r107 = tmp / "bad_r107.rain"
    bad_r107.write_text(
        "module BadR107\n\n"
        "fn pop_or_zero(xs: inout List(Int)) -> Int {\n"
        "    match list_pop(inout xs) {\n"
        "        ok(v) => { return v }\n"
        "        err(_) => { return 0 }\n"
        "    }\n"
        "}\n\n"
        "fn bad(xs: inout List(Int)) -> Result(Unit, Int) {\n"
        "    _ = try list_push(inout xs, pop_or_zero(inout xs)) else 1\n"
        "    return ok(())\n"
        "}\n",
        encoding="utf-8",
    )
    rb = run_rain(["check", "--json", str(bad_r107)], env)
    assert rb.returncode != 0
    assert any(d["code"] == "R107" for d in json.loads(rb.stdout)["diagnostics"])
    print("PASS [pr37] width-aware R503/R501 hints, Int/Float64 casts, & R107 Free-result builtins")


def test_installed_prefix_and_offline_ax(env: Dict[str, str], tmp: pathlib.Path) -> None:
    prefix = tmp / "prefix"
    inst = subprocess.run(
        [str(RAIN_BIN), "install", "--prefix", str(prefix)],
        cwd=str(REPO),
        text=True,
        capture_output=True,
        timeout=120,
    )
    assert inst.returncode == 0, f"rain install failed:\n{inst.stdout}\n{inst.stderr}"
    rain_bin = prefix / "bin" / "rain"
    assert not list(prefix.rglob("*.py")), f"prefix must contain zero .py files: {list(prefix.rglob('*.py'))}"
    r_doc = run_rain(["doc", "--json", "--symbol", "trim", "std.Str"], env, binary=rain_bin)
    assert r_doc.returncode == 0, r_doc.stderr
    assert json.loads(r_doc.stdout)["symbol"] == "trim"
    r_in = run_rain(
        ["check", "--stdin", "--virtual-path", str(tmp / "p.rain"), "--json"],
        env,
        stdin_text="module P\n\npub fn ok_fn() -> Int {\n    return 1\n}\n",
        binary=rain_bin,
    )
    assert r_in.returncode == 0, r_in.stderr
    assert json.loads(r_in.stdout)["ok"] is True

    ax = subprocess.run(
        [sys.executable, "-B", str(REPO / "benchmarks" / "ax_bench.py"), "--offline"],
        cwd=str(REPO),
        text=True,
        capture_output=True,
        timeout=60,
    )
    assert ax.returncode == 0, f"ax_bench --offline failed:\n{ax.stdout}\n{ax.stderr}"
    rep = json.loads(ax.stdout)
    assert rep["context"]["agents_md_bytes"] < 2048
    assert rep["context"]["agent_spec_tokens"] < 4000
    assert rep["symbol_lookup"]["doc_reduction_pct"] >= 80.0
    assert rep["symbol_lookup"]["inspect_reduction_pct"] >= 80.0
    assert rep["parser_recovery"]["errors_reported"] >= 3
    assert rep["suggested_edits"]["safe_auto_repaired"] == 5
    assert rep["suggested_edits"]["unsafe_edits_emitted"] == 0
    assert rep["turn_traps"]["passed"] == rep["turn_traps"]["total"]
    print("PASS [pr37] installed prefix rain_inspect/doc/stdin & offline AX benchmark gates")


def main() -> int:
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="rain-pr37-"))
    try:
        cache_dir = pathlib.Path(os.environ.get("RAIN_CACHE_DIR") or str(tmp / "cache"))
        env = dict(os.environ, RAIN_CACHE_DIR=str(cache_dir), RAIN_CHECK_LEAKS="1")
        test_low_token_agent_context()
        test_symbol_scoped_doc_and_inspect(env)
        test_stdin_virtual_path_and_dep_cache(env, tmp)
        test_universal_json_errors(env, tmp)
        test_mcp_hardening_and_readonly_tools(env, tmp)
        test_spans_safe_edits_and_lsp_no_unsafe(env, tmp)
        test_bounded_parser_recovery(env, tmp)
        test_field_path_wuffs_soundness(env, tmp)
        test_width_hints_casts_and_r107(env, tmp)
        test_installed_prefix_and_offline_ax(env, tmp)
        print("ALL PR37 v0.14.0 PHASE 1 AX TESTS PASSED")
        return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
