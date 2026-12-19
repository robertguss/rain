import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
TOOLS_DIR = REPO_ROOT / "tools"
RAIN_CLI = TOOLS_DIR / "rain.py"

if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import rain_mcp


def run_audit(args: list[str], cwd: pathlib.Path | None = None) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, "-B", str(RAIN_CLI), "audit", *args],
        cwd=cwd or REPO_ROOT,
        text=True,
        capture_output=True,
        timeout=60,
    )


def test_pure_program() -> None:
    res = run_audit(["--json", "--certs", "examples/fibonacci.rain"])
    assert res.returncode == 0, res.stderr + res.stdout
    data = json.loads(res.stdout)
    assert data["schema"] == "rain.trust_receipt.v1"
    assert data["ok"] is True
    assert data["os_handlers"] == []
    assert data["ffi"]["extern_symbols"] == []
    assert data["ffi"]["manifests"] == []
    assert data["panic_sites"]["uncaught_in_main"] is False
    assert data["wuffs_certs"]["checked"] is True
    assert data["wuffs_certs"]["certs_emitted"] is True
    assert len(data["tcb"]) >= 4


def test_network_workload_and_text_output() -> None:
    res = run_audit(["--json", "--certs", "examples/workloads/http_gateway.rain"])
    assert res.returncode == 0, res.stderr + res.stdout
    data = json.loads(res.stdout)
    assert data["ok"] is True
    assert len(data["modules"]) >= 2
    effects = {(h["effect"], h["handler"]) for h in data["os_handlers"]}
    assert ("Clock", "OsClock") in effects, effects
    assert data["wuffs_certs"]["sites_emitted"] > 0, data["wuffs_certs"]
    txt = run_audit(["examples/workloads/http_gateway.rain"])
    assert txt.returncode == 0, txt.stderr
    assert "AUDIT OK" in txt.stdout
    assert "os_handlers" in txt.stdout
    assert "tcb" in txt.stdout


def test_ffi_positive_and_tamper_negative() -> None:
    res = run_audit(["--json", "examples/ffi_demo/app.rain"])
    assert res.returncode == 0, res.stderr + res.stdout
    data = json.loads(res.stdout)
    assert data["ok"] is True
    assert len(data["ffi"]["extern_symbols"]) >= 1
    assert len(data["ffi"]["manifests"]) == 1
    assert data["ffi"]["manifests"][0]["pinned_ok"] is True
    assert any("foreign C code" in item for item in data["tcb"])

    with tempfile.TemporaryDirectory(prefix="rain-audit-tamper-") as td:
        dst = pathlib.Path(td) / "ffi_demo"
        shutil.copytree(REPO_ROOT / "examples" / "ffi_demo", dst)
        c_file = dst / "native_codec.c"
        c_file.write_text(c_file.read_text(encoding="utf-8") + "\n", encoding="utf-8")
        bad = run_audit(["--json", str(dst / "app.rain")], cwd=dst)
        assert bad.returncode == 1, bad.stdout + bad.stderr
        bdata = json.loads(bad.stdout)
        assert bdata["ok"] is False
        assert bdata["ffi"]["manifests"][0]["pinned_ok"] is False
        assert any("SHA-256 mismatch" in e for e in bdata["errors"]), bdata["errors"]


def test_panic_detection_and_mcp() -> None:
    with tempfile.TemporaryDirectory(prefix="rain-audit-panic-") as td:
        src = pathlib.Path(td) / "panicky.rain"
        src.write_text(
            "module Panicky\n\n"
            "fn risky(a: Int, b: Int) -> Int with Panic {\n"
            "    return a / b\n"
            "}\n\n"
            "fn main() -> Int with Panic {\n"
            "    return risky(10, 2)\n"
            "}\n",
            encoding="utf-8",
        )
        res = run_audit(["--json", str(src)])
        assert res.returncode == 0, res.stderr + res.stdout
        data = json.loads(res.stdout)
        assert data["ok"] is True
        assert data["panic_sites"]["uncaught_in_main"] is True
        assert "Panicky.risky" in data["panic_sites"]["functions_with_panic"]

        mcp_res = rain_mcp.call_tool("rain_audit", {"path": str(src), "certs": True})
        assert mcp_res["isError"] is False, mcp_res
        mcp_data = json.loads(mcp_res["content"][0]["text"])
        assert mcp_data["schema"] == "rain.trust_receipt.v1"
        assert mcp_data["panic_sites"]["uncaught_in_main"] is True


def main() -> int:
    test_pure_program()
    test_network_workload_and_text_output()
    test_ffi_positive_and_tamper_negative()
    test_panic_detection_and_mcp()
    print("PASS [test_audit] pure, workload+--certs, FFI pinned + tamper control, Panic, MCP")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
