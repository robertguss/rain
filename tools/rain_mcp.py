import json
import pathlib
import subprocess
import sys
from typing import Any, Dict, List

sys.dont_write_bytecode = True

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
RAIN_CLI = TOOLS_DIR / "rain.py"

if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from rain_diff import compute_semantic_diff
from rain_format import format_file


TOOL_SPECS: List[Dict[str, Any]] = [
    {
        "name": "rain_check",
        "description": "Type-check, borrow-check, linear-check, and effect-check a Rain source file.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "sanitize": {"type": "boolean"},
            },
            "required": ["path"],
        },
    },
    {
        "name": "rain_test",
        "description": "Compile and run inline Rain test blocks with structured JSON output.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "sanitize": {"type": "boolean"},
            },
            "required": ["path"],
        },
    },
    {
        "name": "rain_sim",
        "description": "Run deterministic simulation with virtual clock, fault injection, replay, and trace shrinking.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "seeds": {"type": "integer"},
                "seed": {"type": "string"},
                "faults": {"type": "string"},
                "shrink": {"type": "boolean"},
                "sanitize": {"type": "boolean"},
            },
            "required": ["path"],
        },
    },
    {
        "name": "rain_diff",
        "description": "Audit semantic public-API, capability, effect, and FFI deltas between two Rain files.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "old_path": {"type": "string"},
                "new_path": {"type": "string"},
            },
            "required": ["old_path", "new_path"],
        },
    },
    {
        "name": "rain_format",
        "description": "Format a Rain source file canonically with zero comments.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "write": {"type": "boolean"},
            },
            "required": ["path"],
        },
    },
]


def call_tool(name: str, args: Dict[str, Any]) -> Dict[str, Any]:
    if name == "rain_check":
        cmd = [sys.executable, str(RAIN_CLI), "check", "--json"]
        if args.get("sanitize"):
            cmd.append("--sanitize")
        cmd.append(str(args["path"]))
        res = subprocess.run(cmd, text=True, capture_output=True)
        out = res.stdout.strip() or json.dumps({"ok": False, "error": res.stderr.strip()})
        return {"content": [{"type": "text", "text": out}], "isError": res.returncode != 0}

    if name == "rain_test":
        cmd = [sys.executable, str(RAIN_CLI), "test", "--json"]
        if args.get("sanitize"):
            cmd.append("--sanitize")
        cmd.append(str(args["path"]))
        res = subprocess.run(cmd, text=True, capture_output=True)
        out = res.stdout.strip() or json.dumps({"ok": False, "error": res.stderr.strip()})
        return {"content": [{"type": "text", "text": out}], "isError": res.returncode != 0}

    if name == "rain_sim":
        cmd = [sys.executable, str(RAIN_CLI), "sim", "--json"]
        if args.get("seeds") is not None:
            cmd += ["--seeds", str(args["seeds"])]
        if args.get("seed"):
            cmd += ["--seed", str(args["seed"])]
        if args.get("faults"):
            cmd += ["--faults", str(args["faults"])]
        if args.get("shrink"):
            cmd.append("--shrink")
        if args.get("sanitize"):
            cmd.append("--sanitize")
        cmd.append(str(args["path"]))
        res = subprocess.run(cmd, text=True, capture_output=True)
        out = res.stdout.strip() or json.dumps({"ok": False, "error": res.stderr.strip()})
        return {"content": [{"type": "text", "text": out}], "isError": res.returncode != 0}

    if name == "rain_diff":
        report = compute_semantic_diff(pathlib.Path(args["old_path"]), pathlib.Path(args["new_path"]))
        return {"content": [{"type": "text", "text": json.dumps(report)}], "isError": False}

    if name == "rain_format":
        p = pathlib.Path(args["path"])
        try:
            formatted, changed = format_file(p, check_only=False, write_in_place=bool(args.get("write")))
            payload = {"path": str(p), "changed": changed, "formatted": formatted}
            return {"content": [{"type": "text", "text": json.dumps(payload)}], "isError": False}
        except ValueError as exc:
            return {
                "content": [{"type": "text", "text": json.dumps({"ok": False, "error": str(exc)})}],
                "isError": True,
            }

    return {
        "content": [{"type": "text", "text": json.dumps({"ok": False, "error": f"unknown tool {name}"})}],
        "isError": True,
    }


def handle_request(req: Dict[str, Any]) -> Dict[str, Any] | None:
    method = req.get("method")
    req_id = req.get("id")
    if method == "notifications/initialized":
        return None
    if method == "initialize":
        return {
            "jsonrpc": "2.0",
            "id": req_id,
            "result": {
                "protocolVersion": "2024-11-05",
                "capabilities": {"tools": {}},
                "serverInfo": {"name": "rain-mcp", "version": "0.1.0"},
            },
        }
    if method == "ping":
        return {"jsonrpc": "2.0", "id": req_id, "result": {}}
    if method == "tools/list":
        return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOL_SPECS}}
    if method == "tools/call":
        params = req.get("params", {})
        result = call_tool(params.get("name", ""), params.get("arguments", {}))
        return {"jsonrpc": "2.0", "id": req_id, "result": result}
    if req_id is None:
        return None
    return {
        "jsonrpc": "2.0",
        "id": req_id,
        "error": {"code": -32601, "message": f"Method not found: {method}"},
    }


def serve_stdio() -> int:
    for line in sys.stdin:
        raw = line.strip()
        if not raw:
            continue
        try:
            req = json.loads(raw)
        except json.JSONDecodeError as exc:
            err = {
                "jsonrpc": "2.0",
                "id": None,
                "error": {"code": -32700, "message": str(exc)},
            }
            sys.stdout.write(json.dumps(err) + "\n")
            sys.stdout.flush()
            continue
        resp = handle_request(req)
        if resp is not None:
            sys.stdout.write(json.dumps(resp) + "\n")
            sys.stdout.flush()
    return 0


if __name__ == "__main__":
    sys.exit(serve_stdio())
