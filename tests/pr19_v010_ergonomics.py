import json
import os
import pathlib
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"


def run_rain(args, cwd=None, env=None):
    full_env = dict(os.environ)
    if env:
        full_env.update(env)
    return subprocess.run(
        [sys.executable, "-B", str(RAIN), *args],
        cwd=cwd or REPO,
        env=full_env,
        text=True,
        capture_output=True,
    )


def expect_diag(rainc, tmp, name, src, code, hint_sub=None):
    p = tmp / f"{name}.rain"
    p.write_text(src)
    r = subprocess.run([str(rainc), "check", "--json", str(p)], text=True, capture_output=True)
    assert r.returncode != 0, f"{name}: unexpectedly succeeded"
    diags = json.loads(r.stdout).get("diagnostics", [])
    matched = [d for d in diags if d.get("code") == code]
    assert matched, f"{name}: expected {code}, got {[d.get('code') for d in diags]}: {diags}"
    if hint_sub is not None:
        assert any(hint_sub in (d.get("fix_hint") or "") for d in matched), (
            f"{name}: expected hint containing {hint_sub!r}, got {matched}"
        )


def lsp_encode(obj):
    raw = json.dumps(obj).encode("utf-8")
    return f"Content-Length: {len(raw)}\r\n\r\n".encode("ascii") + raw


def lsp_decode_all(raw):
    msgs = []
    pos = 0
    while pos < len(raw):
        hdr_end = raw.find(b"\r\n\r\n", pos)
        if hdr_end < 0:
            break
        hdr = raw[pos:hdr_end].decode("ascii")
        clen = 0
        for ln in hdr.split("\r\n"):
            if ln.lower().startswith("content-length:"):
                clen = int(ln.split(":", 1)[1].strip())
        body_start = hdr_end + 4
        msgs.append(json.loads(raw[body_start : body_start + clen].decode("utf-8")))
        pos = body_start + clen
    return msgs


def test_errdefer_positive_and_isolate(tmp):
    src = """module ErrdeferPos

linear struct Inner {
    xs: List(Int)
}

linear struct Engine {
    inner: Inner,
    ys: List(Int),
    m: Map(Int, Int)
}

fn inner_free(x: take Inner) -> Unit {
    let Inner { xs: xs } = x
    list_free(take xs)
}

fn engine_free(e: take Engine) -> Unit {
    let Engine { inner: inner, ys: ys, m: m } = e
    inner_free(take inner)
    list_free(take ys)
    map_free(take m)
}

fn fail_if(cond: Bool, code: Int) -> Result(Int, Int) {
    if cond {
        return err(code)
    }
    return ok(1)
}

fn open_engine(fail_at: Int) -> Result(Engine, Int) {
    var xs = try list_new(Int, 4)
    errdefer list_free(take xs)
    _ = try list_push(inout xs, 11)
    if fail_at == 1 {
        return err(101)
    }
    let inner = Inner { xs: xs }
    errdefer inner_free(take inner)
    _ = try fail_if(fail_at == 2, 102)
    var ys = try list_new(Int, 4)
    errdefer list_free(take ys)
    _ = try list_push(inout ys, 22)
    _ = try fail_if(fail_at == 3, 103)
    var m = try map_new(Int, Int, 8)
    errdefer map_free(take m)
    _ = try map_put(inout m, 1, 99)
    _ = try fail_if(fail_at == 4, 104)
    return ok(Engine { inner: inner, ys: ys, m: m })
}

fn gen_make[T](x: T, should_fail: Bool) -> Result(List(T), Int) {
    var xs = try list_new(T, 4)
    errdefer list_free(take xs)
    _ = try list_push(inout xs, x)
    _ = try fail_if(should_fail, 55)
    return ok(xs)
}

fn trap_after_errdefer(repack: Bool) -> Result(Int, Int) with Panic {
    var a = try list_new(Int, 4)
    errdefer list_free(take a)
    _ = try list_push(inout a, 7)
    if repack {
        let inner = Inner { xs: a }
        errdefer inner_free(take inner)
        panic(77)
    }
    panic(88)
}

test "errdefer happy, try, err, repack, generic, and isolate trap" {
    match open_engine(1) {
        ok(e) => {
            engine_free(take e)
            expect(false)
        }
        err(c) => { expect_eq(c, 101) }
    }
    match open_engine(2) {
        ok(e) => {
            engine_free(take e)
            expect(false)
        }
        err(c) => { expect_eq(c, 102) }
    }
    match open_engine(3) {
        ok(e) => {
            engine_free(take e)
            expect(false)
        }
        err(c) => { expect_eq(c, 103) }
    }
    match open_engine(4) {
        ok(e) => {
            engine_free(take e)
            expect(false)
        }
        err(c) => { expect_eq(c, 104) }
    }
    with e = try open_engine(0) {
        expect_eq(list_len(read e.inner.xs), 1)
        expect_eq(list_len(read e.ys), 1)
        expect_eq(map_len(read e.m), 1)
    } close engine_free(take e)
    match gen_make(42, true) {
        ok(xs) => {
            list_free(take xs)
            expect(false)
        }
        err(c) => { expect_eq(c, 55) }
    }
    with xs = try gen_make(42, false) {
        expect_eq(list_len(read xs), 1)
    } close list_free(take xs)
    let r1 = isolate {
        _ = trap_after_errdefer(false)
        yield 0
    }
    match r1 {
        ok(_) => { expect(false) }
        err(c) => { expect_eq(c, 88) }
    }
    let r2 = isolate {
        _ = trap_after_errdefer(true)
        yield 0
    }
    match r2 {
        ok(_) => { expect(false) }
        err(c) => { expect_eq(c, 77) }
    }
}
"""
    p = tmp / "errdefer_pos.rain"
    p.write_text(src)
    r = run_rain(["test", "--sanitize", "--json", str(p)], env={"RAIN_CHECK_LEAKS": "1"})
    assert r.returncode == 0, f"errdefer_pos failed:\n{r.stdout}\n{r.stderr}"
    payload = json.loads(r.stdout)
    assert payload["ok"] and payload["passed"] == 1 and payload["failed"] == 0

    fail_src = """module ErrdeferExpectFail
test "errdefer cleans up on expect failure" {
    var xs = try list_new(Int, 4)
    errdefer list_free(take xs)
    _ = try list_push(inout xs, 1)
    expect_eq(1, 2)
    list_free(take xs)
}
"""
    fp = tmp / "errdefer_expect_fail.rain"
    fp.write_text(fail_src)
    fr = run_rain(["test", "--sanitize", "--json", str(fp)], env={"RAIN_CHECK_LEAKS": "1"})
    assert fr.returncode == 1, f"expected failing test rc=1, got {fr.returncode}"
    assert "RAIN_LEAK_DETECTED" not in fr.stderr
    assert "LeakSanitizer" not in fr.stderr
    print("PASS [pr19] errdefer positive, repack, generic, isolate trap, and expect cleanup")


def test_errdefer_negative(rainc, tmp):
    expect_diag(
        rainc, tmp, "ed_non_result",
        "module T\nfn f() -> Int {\n"
        "    match list_new(Int, 2) {\n"
        "        ok(xs) => {\n"
        "            errdefer list_free(take xs)\n"
        "            list_free(take xs)\n"
        "            return 0\n"
        "        }\n"
        "        err(_) => { return 1 }\n"
        "    }\n"
        "}\n",
        "R306",
    )
    expect_diag(
        rainc, tmp, "ed_leak_ok",
        "module T\nfn f() -> Result(Int, Int) {\n"
        "    let xs = try list_new(Int, 2)\n"
        "    errdefer list_free(take xs)\n"
        "    return ok(0)\n"
        "}\n",
        "R201",
    )
    expect_diag(
        rainc, tmp, "ed_leak_ambig_ret",
        "module T\nfn other() -> Result(Int, Int) { return ok(1) }\n"
        "fn f() -> Result(Int, Int) {\n"
        "    let xs = try list_new(Int, 2)\n"
        "    errdefer list_free(take xs)\n"
        "    return other()\n"
        "}\n",
        "R201",
    )
    expect_diag(
        rainc, tmp, "ed_leak_break",
        "module T\nfn f() -> Result(Int, Int) {\n"
        "    var i = 0\n"
        "    while i < 1 {\n"
        "        let xs = try list_new(Int, 2)\n"
        "        errdefer list_free(take xs)\n"
        "        break\n"
        "    }\n"
        "    return ok(0)\n"
        "}\n",
        "R201",
    )
    expect_diag(
        rainc, tmp, "ed_dup",
        "module T\nfn f() -> Result(Int, Int) {\n"
        "    let xs = try list_new(Int, 2)\n"
        "    errdefer list_free(take xs)\n"
        "    errdefer list_free(take xs)\n"
        "    list_free(take xs)\n"
        "    return ok(0)\n"
        "}\n",
        "R205",
    )
    expect_diag(
        rainc, tmp, "ed_moved",
        "module T\nfn f() -> Result(Int, Int) {\n"
        "    let xs = try list_new(Int, 2)\n"
        "    list_free(take xs)\n"
        "    errdefer list_free(take xs)\n"
        "    return ok(0)\n"
        "}\n",
        "R206",
    )
    expect_diag(
        rainc, tmp, "ed_outer_scope",
        "module T\nfn f(c: Bool) -> Result(Int, Int) {\n"
        "    let xs = try list_new(Int, 2)\n"
        "    if c {\n"
        "        errdefer list_free(take xs)\n"
        "    }\n"
        "    list_free(take xs)\n"
        "    return ok(0)\n"
        "}\n",
        "R204",
    )
    expect_diag(
        rainc, tmp, "ed_missing_files_eff",
        "module T\nfn f(fl: take File) -> Result(Int, Int) {\n"
        "    let g = fl\n"
        "    errdefer file_close(take g)\n"
        "    return err(1)\n"
        "}\n",
        "R501",
    )
    print("PASS [pr19] errdefer negative diagnostics (R306/R201/R204/R205/R206/R501)")


def test_match_read_pos_and_neg(rainc, tmp):
    pos_src = """module MatchReadPos

enum SqlVal {
    Null,
    Num(Int),
    Text(Bytes)
}

enum Holder {
    Empty,
    Full(List(Int))
}

fn holder_free(h: take Holder) -> Unit {
    match h {
        Holder.Empty => {}
        Holder.Full(xs) => { list_free(take xs) }
    }
}

fn val_len(v: read SqlVal) -> Int {
    match read v {
        SqlVal.Null => { return 0 }
        SqlVal.Num(n) => { return n }
        SqlVal.Text(s) => { return bytes_len(read s) }
    }
}

fn res_len(r: read Result(Bytes, Int)) -> Int {
    match read r {
        ok(b) => { return bytes_len(read b) }
        err(e) => { return e }
    }
}

fn make_text() -> SqlVal {
    return SqlVal.Text("temporary_heap_string_over_23_bytes_long")
}

test "match read on borrowed param, local twice, temp owned, Result, and linear enum" {
    let v = SqlVal.Text("abcdefghijklmnopqrstuvwxyz0123456789")
    expect_eq(val_len(read v), 36)
    var seen = 0
    match read v {
        SqlVal.Text(s) => { seen = bytes_len(read s) }
        _ => { seen = -1 }
    }
    expect_eq(seen, 36)
    match read v {
        SqlVal.Text(s) => { expect_eq(bytes_len(read s), 36) }
        _ => { expect(false) }
    }
    let moved = v
    expect_eq(val_len(read moved), 36)
    let r: Result(Bytes, Int) = ok("result_payload_longer_than_23_bytes")
    expect_eq(res_len(read r), 35)
    match read make_text() {
        SqlVal.Text(s) => { expect_eq(bytes_len(read s), 40) }
        _ => { expect(false) }
    }
    var xs = try list_new(Int, 4)
    errdefer list_free(take xs)
    _ = try list_push(inout xs, 9)
    let h = Holder.Full(xs)
    errdefer holder_free(take h)
    match read h {
        Holder.Full(lst) => { expect_eq(list_len(read lst), 1) }
        _ => { expect(false) }
    }
    holder_free(take h)
}
"""
    p = tmp / "match_read_pos.rain"
    p.write_text(pos_src)
    r = run_rain(["test", "--sanitize", "--json", str(p)], env={"RAIN_CHECK_LEAKS": "1"})
    assert r.returncode == 0, f"match_read_pos failed:\n{r.stdout}\n{r.stderr}"
    assert json.loads(r.stdout)["ok"]

    expect_diag(
        rainc, tmp, "mr_move_payload",
        "module T\nenum E { Text(Bytes) }\n"
        "fn f(v: read E) -> Bytes {\n"
        "    match read v { E.Text(s) => { return s } }\n"
        "}\n",
        "R106",
    )
    expect_diag(
        rainc, tmp, "mr_uaf_mutate_owner",
        "module T\nenum E { Empty, Text(Bytes) }\n"
        "fn f() -> Int {\n"
        "    var v = E.Text(\"aaaaaaaaaaaaaaaaaaaaaaaaaaaa\")\n"
        "    match read v {\n"
        "        E.Empty => { return 0 }\n"
        "        E.Text(s) => {\n"
        "            v = E.Empty\n"
        "            return bytes_len(read s)\n"
        "        }\n"
        "    }\n"
        "}\n",
        "R104",
    )
    expect_diag(
        rainc, tmp, "mr_uaf_move_owner",
        "module T\nenum E { Empty, Text(Bytes) }\n"
        "fn consume(x: take E) -> Int { match x { E.Empty => { return 0 }\n"
        "    E.Text(s) => { return bytes_len(read s) } } }\n"
        "fn f() -> Int {\n"
        "    let v = E.Text(\"aaaaaaaaaaaaaaaaaaaaaaaaaaaa\")\n"
        "    match read v {\n"
        "        E.Empty => { return 0 }\n"
        "        E.Text(s) => {\n"
        "            let n = consume(take v)\n"
        "            return n + bytes_len(read s)\n"
        "        }\n"
        "    }\n"
        "}\n",
        "R105",
    )
    expect_diag(
        rainc, tmp, "mr_linear_temp",
        "module T\nfn mk() -> Result(List(Int), Int) { return list_new(Int, 2) }\n"
        "fn f() -> Int {\n"
        "    match read mk() { ok(_) => { return 1 }\n err(_) => { return 0 } }\n"
        "}\n",
        "R201",
    )
    expect_diag(
        rainc, tmp, "mr_hint_on_consuming_match",
        "module T\nenum E { A, Text(Bytes) }\n"
        "fn f(v: read E) -> Int {\n"
        "    match v { E.A => { return 0 }\n E.Text(s) => { return bytes_len(read s) } }\n"
        "}\n",
        "R106",
        hint_sub="match read",
    )
    print("PASS [pr19] match read positive, UAF loan guards, and R106 hint")


def test_configurable_sim_limits(tmp):
    src = """module SimScaleTest

fn run_workload() -> Result(Int, Int) with Files, Clock {
    var i = 0
    while i < 4500 {
        _ = clock_now_ms()
        i = i + 1
    }
    with var b = try buf_new(131072) {
        var j = 0
        while j < 131072 {
            _ = try buf_push_byte(inout b, 66)
            j = j + 1
        }
        with var f = try file_open("wal.bin", 1) {
            let nw = try file_write_chunk(read f, read b)
            expect_eq(nw, 131072)
            _ = try file_sync_fd(read f)
            let sz = try file_size(read f)
            expect_eq(sz, 131072)
        } close file_close(take f)
    } close buf_free(take b)
    return ok(0)
}

test "high event and large file vfs" {
    handle Files with OsFiles {
        handle Clock with OsClock {
            _ = try run_workload()
        }
    }
}
"""
    p = tmp / "sim_scale.rain"
    p.write_text(src)
    r_def = run_rain(["sim", "--seeds", "1", "--faults", "clock", "--rate", "0", "--json", str(p)])
    assert r_def.returncode != 0
    j_def = json.loads(r_def.stdout)
    assert j_def["overflows"] == 1 and j_def["first_failure"]["overflow"] is True

    r_ok = run_rain([
        "sim", "--seeds", "2", "--faults", "clock", "--rate", "5",
        "--max-events", "8192", "--max-file-bytes", "262144",
        "--sanitize", "--json", str(p),
    ])
    assert r_ok.returncode == 0, f"high-limit sim failed:\n{r_ok.stdout}\n{r_ok.stderr}"
    j_ok = json.loads(r_ok.stdout)
    assert j_ok["ok"] and j_ok["passed"] == 2 and j_ok["events_observed"] == 9000
    assert j_ok["max_events"] == 8192 and j_ok["max_file_bytes"] == 262144

    r_bad_ev = run_rain(["sim", "--max-events", "32", str(p)])
    assert r_bad_ev.returncode == 2
    r_bad_fs = run_rain(["sim", "--max-file-bytes", "512", str(p)])
    assert r_bad_fs.returncode == 2

    shrink_src = """module SimShrinkHigh
fn run_fail() -> Result(Int, Int) with Clock {
    var i = 0
    var prev = clock_now_ms()
    while i < 4200 {
        let cur = clock_now_ms()
        if i == 4150 and cur - prev >= 5000 {
            return err(9)
        }
        prev = cur
        i = i + 1
    }
    return ok(0)
}
test "shrink high event fault" {
    handle Clock with OsClock {
        _ = try run_fail()
    }
}
"""
    sp = tmp / "sim_shrink_high.rain"
    sp.write_text(shrink_src)
    r_sh = run_rain([
        "sim", "--seed", "0x5", "--faults", "clock", "--rate", "100",
        "--max-events", "8192", "--shrink", "--json", str(sp),
    ])
    assert r_sh.returncode == 1, f"expected shrink failure:\n{r_sh.stdout}\n{r_sh.stderr}"
    j_sh = json.loads(r_sh.stdout)
    assert j_sh["shrunk"] is not None
    assert j_sh["shrunk"]["minimal_fault_count"] == 1
    assert "--max-events 8192" in j_sh["shrunk"]["replay_cmd"]
    min_mask = j_sh["shrunk"]["minimal_mask"]
    assert int(min_mask, 0) >= (1 << 4096)
    r_rep = run_rain([
        "sim", "--seed", "0x5", "--mask", min_mask, "--faults", "clock", "--rate", "100",
        "--max-events", "8192", "--json", str(sp),
    ])
    assert r_rep.returncode == 1
    assert json.loads(r_rep.stdout)["first_failure"]["mask"] == min_mask
    print("PASS [pr19] configurable rain sim limits, large VFS, and >4096-bit --shrink replay")


def test_filter_format_lsp_and_mcp(tmp):
    src = """module FilterDx

enum Item {
    A,
    Text(Bytes)
}

fn check_item(x: read Item) -> Result(Int, Int) {
    var xs = try list_new(Int, 4)
    errdefer list_free(take xs)
    match read x {
        Item.A => {
            list_free(take xs)
            return ok(1)
        }
        Item.Text(s) => {
            list_free(take xs)
            return ok(bytes_len(read s))
        }
    }
}

test "alpha item" {
    let v = Item.Text("hello")
    let n = try check_item(read v)
    expect_eq(n, 5)
}

test "beta item" {
    let n = try check_item(read Item.A)
    expect_eq(n, 1)
}
"""
    p = tmp / "filter_dx.rain"
    p.write_text(src)
    r_fmt = run_rain(["format", "--check", "--forbid-comments", str(p)])
    assert r_fmt.returncode == 0, f"format check failed:\n{r_fmt.stdout}\n{r_fmt.stderr}"

    r_f = run_rain(["test", "--filter", "alpha", "--json", str(p)])
    assert r_f.returncode == 0, f"filter alpha failed:\n{r_f.stdout}\n{r_f.stderr}"
    jf = json.loads(r_f.stdout)
    assert jf["ok"] and jf["passed"] == 1 and jf["skipped"] == 1
    assert [t["name"] for t in jf["tests"]] == ["alpha item"]

    r_zero = run_rain(["test", "--filter", "does_not_exist", "--json", str(p)])
    assert r_zero.returncode == 1
    jz = json.loads(r_zero.stdout)
    assert not jz["ok"] and "does_not_exist" in jz.get("error", "")

    bad_src = (
        "module LspFix\n"
        "enum E { A, Text(Bytes) }\n"
        "fn f(v: read E) -> Int {\n"
        "    match v {\n"
        "        E.A => { return 0 }\n"
        "        E.Text(s) => { return bytes_len(read s) }\n"
        "    }\n"
        "}\n"
        "fn g() -> Int {\n"
        "    let errd = 0\n"
        "    return errd\n"
        "}\n"
    )
    lp = tmp / "lsp_fix.rain"
    lp.write_text(bad_src)
    uri = lp.resolve().as_uri()
    reqs = b"".join([
        lsp_encode({
            "jsonrpc": "2.0", "id": 1, "method": "initialize",
            "params": {"rootUri": tmp.resolve().as_uri(), "capabilities": {}},
        }),
        lsp_encode({
            "jsonrpc": "2.0", "method": "textDocument/didOpen",
            "params": {"textDocument": {"uri": uri, "languageId": "rain", "version": 1, "text": bad_src}},
        }),
        lsp_encode({
            "jsonrpc": "2.0", "id": 2, "method": "textDocument/codeAction",
            "params": {
                "textDocument": {"uri": uri},
                "range": {"start": {"line": 3, "character": 0}, "end": {"line": 3, "character": 12}},
                "context": {"diagnostics": []},
            },
        }),
        lsp_encode({
            "jsonrpc": "2.0", "id": 3, "method": "textDocument/completion",
            "params": {"textDocument": {"uri": uri}, "position": {"line": 9, "character": 12}},
        }),
        lsp_encode({"jsonrpc": "2.0", "id": 4, "method": "shutdown", "params": {}}),
        lsp_encode({"jsonrpc": "2.0", "method": "exit", "params": {}}),
    ])
    lsp_r = subprocess.run(
        [sys.executable, "-B", str(RAIN), "lsp"],
        input=reqs,
        capture_output=True,
        cwd=REPO,
    )
    assert lsp_r.returncode == 0, f"lsp failed: {lsp_r.stderr.decode()}"
    msgs = {m["id"]: m for m in lsp_decode_all(lsp_r.stdout) if "id" in m}
    actions = msgs[2]["result"]
    assert any("match read" in a["title"] for a in actions), f"missing R106 quickfix: {actions}"
    comp_labels = {it["label"] for it in msgs[3]["result"]}
    assert "errdefer" in comp_labels, f"errdefer missing from LSP completions: {comp_labels}"

    mcp_in = "\n".join([
        json.dumps({"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {}}),
        json.dumps({
            "jsonrpc": "2.0", "id": 2, "method": "tools/call",
            "params": {"name": "rain_test", "arguments": {"path": str(p), "filter": "beta"}},
        }),
    ]) + "\n"
    mcp_r = subprocess.run(
        [sys.executable, "-B", str(RAIN), "mcp"],
        input=mcp_in,
        text=True,
        capture_output=True,
        cwd=REPO,
    )
    assert mcp_r.returncode == 0, f"mcp failed: {mcp_r.stderr}"
    mcp_msgs = [json.loads(ln) for ln in mcp_r.stdout.splitlines() if ln.strip()]
    res_txt = mcp_msgs[1]["result"]["content"][0]["text"]
    mj = json.loads(res_txt)
    assert mj["ok"] and mj["passed"] == 1 and mj["skipped"] == 1
    print("PASS [pr19] rain test --filter, format, LSP R106 quickfix + completion, and MCP")


def main():
    tools_dir = str(REPO / "tools")
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    import rain
    with tempfile.TemporaryDirectory(prefix="rain-pr19-") as td:
        tmp = pathlib.Path(td)
        rainc = rain.ensure_rainc(rain.cache_root())
        test_errdefer_positive_and_isolate(tmp)
        test_errdefer_negative(rainc, tmp)
        test_match_read_pos_and_neg(rainc, tmp)
        test_configurable_sim_limits(tmp)
        test_filter_format_lsp_and_mcp(tmp)
    print("ALL PR19 v0.10.0 ERGONOMICS TESTS PASSED")


if __name__ == "__main__":
    main()
