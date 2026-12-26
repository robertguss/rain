import json
import pathlib
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
RAIN_CLI = REPO_ROOT / "bin" / "rain"
if str(REPO_ROOT / "tests") not in sys.path:
    sys.path.insert(0, str(REPO_ROOT / "tests"))

import _rain_test_util as rtu


def check_src(src_text: str, as_json: bool = True) -> tuple[int, str, str]:
    with tempfile.TemporaryDirectory(prefix="rain-proof-diag-") as td:
        p = pathlib.Path(td) / "case.rain"
        p.write_text(src_text, encoding="utf-8")
        cmd = [str(RAIN_CLI), "check"]
        if as_json:
            cmd.append("--json")
        cmd.append(str(p))
        res = subprocess.run(cmd, cwd=REPO_ROOT, text=True, capture_output=True, timeout=60)
        return res.returncode, res.stdout, res.stderr


def first_diag(src_text: str, code: str) -> dict:
    rc, out, err = check_src(src_text, as_json=True)
    assert rc != 0, f"expected {code}, got ok:\n{out}\n{err}"
    payload = json.loads(out)
    assert payload["ok"] is False
    hits = [d for d in payload["diagnostics"] if d["code"] == code]
    assert hits, f"expected {code} in {payload['diagnostics']}"
    return hits[0]


def test_r504_index_missing_strict_upper_bound() -> None:
    src = (
        "module OffByOne\n\n"
        "fn get_at[r](buf: Slice(r), i: Int) -> Int {\n"
        "    if i >= 0 and i <= slice_len(buf) {\n"
        "        return buf[i]\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )
    d = first_diag(src, "R504")
    p = d["proof"]
    assert p["obligation"] == "0 <= i && i < slice_len(buf)", p
    assert "0 <= i" in p["established"], p
    assert "i <= slice_len(buf)" in p["established"], p
    assert p["missing"] == ["i < slice_len(buf)"], p

    rc, _, err = check_src(src, as_json=False)
    assert rc != 0
    assert "goal: 0 <= i && i < slice_len(buf)" in err, err
    assert "missing: i < slice_len(buf)" in err, err


def test_r504_index_missing_lower_bound() -> None:
    src = (
        "module NegIdx\n\n"
        "fn get_at[r](buf: Slice(r), i: Int) -> Int {\n"
        "    if i < slice_len(buf) {\n"
        "        return buf[i]\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )
    d = first_diag(src, "R504")
    p = d["proof"]
    assert "i < slice_len(buf)" in p["established"], p
    assert p["missing"] == ["0 <= i"], p


def test_r504_subslice_and_wire_view() -> None:
    sub_src = (
        "module SubFail\n\n"
        "fn cut[r](buf: Slice(r), a: Int, b: Int) -> Slice(r) {\n"
        "    if a >= 0 and b <= slice_len(buf) {\n"
        "        return buf[a .. b]\n"
        "    }\n"
        "    return buf[0 .. 0]\n"
        "}\n"
    )
    d = first_diag(sub_src, "R504")
    p = d["proof"]
    assert "a <= b" in p["missing"], p
    assert "b <= slice_len(buf)" in p["established"], p

    wire_src = (
        "module WireFail\n\n"
        "wire(le) struct Hdr {\n"
        "    tag: u32,\n"
        "    len: u32,\n"
        "}\n\n"
        "fn peek[r](s: Slice(r)) -> Int {\n"
        "    let h = wire_view(Hdr, s)\n"
        "    return i64(h.tag)\n"
        "}\n"
    )
    wd = first_diag(wire_src, "R504")
    wp = wd["proof"]
    assert wp["obligation"] == "slice_len(s) >= 8", wp
    assert wp["missing"] == ["slice_len(s) >= 8"], wp


def test_r503_arith_and_r505_width() -> None:
    add_src = (
        "module AddFail\n\n"
        "fn bump(x: Int) -> Int {\n"
        "    if x >= 0 {\n"
        "        return x + 1\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )
    ad = first_diag(add_src, "R503")
    ap = ad["proof"]
    assert "x + rhs in [INT64_MIN, INT64_MAX]" == ap["obligation"], ap
    assert "x in [0, INT64_MAX]" in ap["established"], ap
    assert ap["missing"] == ["x + rhs <= INT64_MAX"], ap

    neg_src = (
        "module NegFail\n\n"
        "fn flip(x: Int) -> Int {\n"
        "    return -x\n"
        "}\n"
    )
    nd = first_diag(neg_src, "R503")
    assert nd["proof"]["missing"] == ["x > INT64_MIN"], nd["proof"]

    w_src = (
        "module WidthFail\n\n"
        "value struct ByteBox {\n"
        "    b: u8,\n"
        "}\n\n"
        "fn make(x: Int) -> ByteBox {\n"
        "    if x >= 0 and x <= 300 {\n"
        "        return ByteBox { b: u8(x) }\n"
        "    }\n"
        "    return ByteBox { b: 0 }\n"
        "}\n"
    )
    wd = first_diag(w_src, "R505")
    wp = wd["proof"]
    assert wp["obligation"] == "x in [0, 255]", wp
    assert "x in [0, 300]" in wp["established"], wp
    assert wp["missing"] == ["x <= 255"], wp


def test_non_proof_compat_lsp_and_mcp() -> None:
    bad_ty = "module BadTy\n\nfn f() -> Int {\n    return true\n}\n"
    td = first_diag(bad_ty, "R303")
    assert "proof" not in td, td

    with tempfile.TemporaryDirectory(prefix="rain-proof-mcp-") as td_path:
        src = pathlib.Path(td_path) / "idx.rain"
        src.write_text(
            "module IdxMcp\n\n"
            "fn g[r](s: Slice(r), i: Int) -> Int {\n"
            "    if i >= 0 {\n"
            "        return s[i]\n"
            "    }\n"
            "    return 0\n"
            "}\n",
            encoding="utf-8",
        )
        mcp_out = rtu.mcp_call("rain_check", {"path": str(src)})
        assert mcp_out["isError"] is True, mcp_out
        mcp_json = json.loads(mcp_out["content"][0]["text"])
        r504 = next(d for d in mcp_json["diagnostics"] if d["code"] == "R504")
        assert r504["proof"]["missing"] == ["i < slice_len(s)"], r504

        uri = src.resolve().as_uri()
        rc, lmsgs, lerr = rtu.lsp_session(
            [
                {"jsonrpc": "2.0", "id": 1, "method": "initialize", "params": {"rootUri": pathlib.Path(td_path).resolve().as_uri()}},
                {
                    "jsonrpc": "2.0",
                    "method": "textDocument/didOpen",
                    "params": {"textDocument": {"uri": uri, "languageId": "rain", "version": 1, "text": src.read_text(encoding="utf-8")}},
                },
                {"jsonrpc": "2.0", "id": 2, "method": "shutdown"},
                {"jsonrpc": "2.0", "method": "exit"},
            ]
        )
        assert rc == 0, lerr
        notif = next(m for m in lmsgs if m.get("method") == "textDocument/publishDiagnostics")
        lsp_d = notif["params"]["diagnostics"][0]
        assert "[missing: i < slice_len(s)]" in lsp_d["message"], lsp_d
        assert lsp_d["data"]["proof"]["obligation"] == "0 <= i && i < slice_len(s)", lsp_d


def main() -> int:
    test_r504_index_missing_strict_upper_bound()
    test_r504_index_missing_lower_bound()
    test_r504_subslice_and_wire_view()
    test_r503_arith_and_r505_width()
    test_non_proof_compat_lsp_and_mcp()
    print("PASS [test_proof_diag] R504/R503/R505 proof goals (JSON, text, LSP, MCP, compat)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
