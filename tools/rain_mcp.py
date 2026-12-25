import json
import os
import pathlib
import subprocess
import sys
from typing import Any, Dict, List, Optional, Set, Tuple

sys.dont_write_bytecode = True

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
RAIN_CLI = TOOLS_DIR / "rain.py"

if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

from rain import RAIN_VERSION
from rain_format import format_file

VALID_FAULTS: Set[str] = {"net", "files", "clock", "oom", "sched", "crash", "all", "none"}
VALID_MODES: Set[str] = {"auto", "test", "run", "bin"}

TOOL_SPECS: List[Dict[str, Any]] = [
    {
        "name": "rain_check",
        "description": (
            "Type-check, borrow-check, linear-check, and effect-check a Rain source file "
            "(or virtual buffer via optional code)."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "code": {"type": "string"},
                "sanitize": {"type": "boolean"},
                "forbid_comments": {"type": "boolean"},
            },
            "required": ["path"],
            "additionalProperties": False,
        },
    },
    {
        "name": "rain_doc",
        "description": (
            "Read public Rain API signatures for a std/local module or file, optionally "
            "scoped to a single --symbol for low-token lookup."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "target": {"type": "string"},
                "symbol": {"type": "string"},
                "forbid_comments": {"type": "boolean"},
            },
            "required": ["target"],
            "additionalProperties": False,
        },
    },
    {
        "name": "rain_inspect",
        "description": (
            "Inspect symbols, impls, references, and diagnostics for a Rain file (or virtual "
            "code buffer), optionally filtered to one symbol."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "symbol": {"type": "string"},
                "code": {"type": "string"},
                "forbid_comments": {"type": "boolean"},
            },
            "required": ["path"],
            "additionalProperties": False,
        },
    },
    {
        "name": "rain_test",
        "description": "Compile and run inline Rain test blocks with structured JSON output.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "filter": {"type": "string"},
                "sanitize": {"type": "boolean"},
                "forbid_comments": {"type": "boolean"},
            },
            "required": ["path"],
            "additionalProperties": False,
        },
    },
    {
        "name": "rain_sim",
        "description": (
            "Run deterministic simulation with virtual clock, fault injection, "
            "replay, and trace shrinking."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "seeds": {"type": "integer", "minimum": 1, "maximum": 10000},
                "seed": {"type": "string"},
                "mask": {"type": "string"},
                "faults": {"type": "string"},
                "rate": {"type": "integer", "minimum": 0, "maximum": 100},
                "max_events": {"type": "integer", "minimum": 64, "maximum": 262144},
                "max_file_bytes": {"type": "integer", "minimum": 1024, "maximum": 268435456},
                "mode": {"type": "string", "enum": sorted(VALID_MODES)},
                "jobs": {"type": "integer", "minimum": 1, "maximum": 16},
                "shrink": {"type": "boolean"},
                "sanitize": {"type": "boolean"},
            },
            "required": ["path"],
            "additionalProperties": False,
        },
    },
    {
        "name": "rain_diff",
        "description": (
            "Audit semantic public-API, capability, effect, handler, and FFI deltas "
            "between two Rain files."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "old_path": {"type": "string"},
                "new_path": {"type": "string"},
            },
            "required": ["old_path", "new_path"],
            "additionalProperties": False,
        },
    },
    {
        "name": "rain_format",
        "description": "Format a Rain source file canonically, optionally rejecting comments.",
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "write": {"type": "boolean"},
                "forbid_comments": {"type": "boolean"},
            },
            "required": ["path"],
            "additionalProperties": False,
        },
    },
    {
        "name": "rain_audit",
        "description": (
            "Generate a deterministic Binary Trust Receipt (OS handlers, with Panic, "
            "pinned with Ffi SHA-256s, Wuffs cert counts, and TCB boundary)."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "certs": {"type": "boolean"},
                "verify_lean": {"type": "boolean"},
                "forbid_comments": {"type": "boolean"},
            },
            "required": ["path"],
            "additionalProperties": False,
        },
    },
]

SPEC_BY_NAME: Dict[str, Dict[str, Any]] = {spec["name"]: spec for spec in TOOL_SPECS}


def mcp_timeout() -> float:
    raw = os.environ.get("RAIN_MCP_TIMEOUT", "120")
    try:
        val = float(raw)
    except ValueError:
        return 120.0
    return max(0.05, val)


def err_result(message: str) -> Dict[str, Any]:
    payload = json.dumps({"ok": False, "error": message})
    return {"content": [{"type": "text", "text": payload}], "isError": True}


def check_keys(name: str, args: Any) -> Optional[str]:
    if not isinstance(args, dict):
        return "arguments must be a JSON object"
    spec = SPEC_BY_NAME[name]["inputSchema"]
    allowed = set(spec["properties"].keys())
    unknown = sorted(set(args.keys()) - allowed)
    if unknown:
        return f"unknown argument(s) for {name}: {', '.join(unknown)}"
    for req in spec.get("required", []):
        if req not in args:
            return f"missing required argument '{req}'"
    return None


def validate_file_path(
    args: Dict[str, Any], key: str, *, must_exist: bool = True
) -> Tuple[Optional[pathlib.Path], Optional[str]]:
    val = args.get(key)
    if not isinstance(val, str) or not val or "\x00" in val:
        return None, f"argument '{key}' must be a non-empty file path string"
    p = pathlib.Path(val)
    if must_exist and not p.is_file():
        return None, f"file not found for '{key}': {val}"
    return p, None


def validate_bool(args: Dict[str, Any], key: str) -> Tuple[bool, Optional[str]]:
    if key not in args or args[key] is None:
        return False, None
    if not isinstance(args[key], bool):
        return False, f"argument '{key}' must be a boolean"
    return args[key], None


def validate_int(
    args: Dict[str, Any], key: str, lo: int, hi: int
) -> Tuple[Optional[int], Optional[str]]:
    if key not in args or args[key] is None:
        return None, None
    val = args[key]
    if isinstance(val, bool) or not isinstance(val, int):
        return None, f"argument '{key}' must be an integer"
    if not (lo <= val <= hi):
        return None, f"argument '{key}' must be between {lo} and {hi}"
    return val, None


def validate_str(
    args: Dict[str, Any], key: str, max_len: int = 128
) -> Tuple[Optional[str], Optional[str]]:
    if key not in args or args[key] is None:
        return None, None
    val = args[key]
    if not isinstance(val, str) or not val or "\x00" in val or len(val) > max_len:
        return None, f"argument '{key}' must be a non-empty string"
    return val, None


def validate_code(args: Dict[str, Any], key: str) -> Tuple[Optional[str], Optional[str]]:
    if key not in args or args[key] is None:
        return None, None
    val = args[key]
    if not isinstance(val, str) or "\x00" in val or len(val.encode("utf-8")) > 16 * 1024 * 1024:
        return None, f"argument '{key}' must be a valid UTF-8 source string (<= 16 MiB)"
    return val, None


def run_subproc(cmd: List[str], *, stdin_text: Optional[str] = None) -> Dict[str, Any]:
    timeout = mcp_timeout()
    try:
        res = subprocess.run(
            cmd, input=stdin_text, text=True, capture_output=True, timeout=timeout
        )
    except subprocess.TimeoutExpired:
        return err_result(f"command timed out after {timeout:g}s")
    out = res.stdout.strip() or json.dumps({"ok": False, "error": res.stderr.strip()})
    return {"content": [{"type": "text", "text": out}], "isError": res.returncode != 0}


def call_sim(args: Dict[str, Any]) -> Dict[str, Any]:
    path, err = validate_file_path(args, "path")
    if err:
        return err_result(err)
    seeds, err = validate_int(args, "seeds", 1, 10000)
    if err:
        return err_result(err)
    rate, err = validate_int(args, "rate", 0, 100)
    if err:
        return err_result(err)
    max_events, err = validate_int(args, "max_events", 64, 262144)
    if err:
        return err_result(err)
    max_file_bytes, err = validate_int(args, "max_file_bytes", 1024, 268435456)
    if err:
        return err_result(err)
    jobs, err = validate_int(args, "jobs", 1, 16)
    if err:
        return err_result(err)
    seed, err = validate_str(args, "seed", 64)
    if err:
        return err_result(err)
    mask, err = validate_str(args, "mask", 65540)
    if err:
        return err_result(err)
    faults, err = validate_str(args, "faults", 64)
    if err:
        return err_result(err)
    if faults is not None:
        parts = [p.strip() for p in faults.split(",") if p.strip()]
        if not parts or any(p not in VALID_FAULTS for p in parts):
            return err_result(f"invalid faults list: {faults}")
    mode, err = validate_str(args, "mode", 32)
    if err:
        return err_result(err)
    if mode is not None and mode not in VALID_MODES:
        return err_result(f"invalid mode: {mode}")
    shrink, err = validate_bool(args, "shrink")
    if err:
        return err_result(err)
    sanitize, err = validate_bool(args, "sanitize")
    if err:
        return err_result(err)
    cmd = [sys.executable, "-B", str(RAIN_CLI), "sim", "--json"]
    if seeds is not None:
        cmd += ["--seeds", str(seeds)]
    if seed is not None:
        cmd += ["--seed", seed]
    if mask is not None:
        cmd += ["--mask", mask]
    if faults is not None:
        cmd += ["--faults", faults]
    if rate is not None:
        cmd += ["--rate", str(rate)]
    if max_events is not None:
        cmd += ["--max-events", str(max_events)]
    if max_file_bytes is not None:
        cmd += ["--max-file-bytes", str(max_file_bytes)]
    if mode is not None:
        cmd += ["--mode", mode]
    if jobs is not None:
        cmd += ["--jobs", str(jobs)]
    if shrink:
        cmd.append("--shrink")
    if sanitize:
        cmd.append("--sanitize")
    cmd.append(str(path))
    return run_subproc(cmd)


def call_tool(name: str, args: Any) -> Dict[str, Any]:
    if not isinstance(name, str) or name not in SPEC_BY_NAME:
        return err_result(f"unknown tool {name}")
    err = check_keys(name, args)
    if err:
        return err_result(err)

    if name == "rain_check":
        code, err = validate_code(args, "code")
        if err:
            return err_result(err)
        path, err = validate_file_path(args, "path", must_exist=(code is None))
        if err:
            return err_result(err)
        sanitize, err = validate_bool(args, "sanitize")
        if err:
            return err_result(err)
        forbid, err = validate_bool(args, "forbid_comments")
        if err:
            return err_result(err)
        cmd = [sys.executable, "-B", str(RAIN_CLI), "check", "--json"]
        if sanitize:
            cmd.append("--sanitize")
        if forbid:
            cmd.append("--forbid-comments")
        if code is not None:
            cmd += ["--stdin", "--virtual-path", str(path)]
            return run_subproc(cmd, stdin_text=code)
        cmd.append(str(path))
        return run_subproc(cmd)

    if name == "rain_doc":
        target, err = validate_str(args, "target", 512)
        if err:
            return err_result(err)
        symbol, err = validate_str(args, "symbol", 128)
        if err:
            return err_result(err)
        forbid, err = validate_bool(args, "forbid_comments")
        if err:
            return err_result(err)
        cmd = [sys.executable, "-B", str(RAIN_CLI), "doc", "--json"]
        if symbol is not None:
            cmd += ["--symbol", symbol]
        if forbid:
            cmd.append("--forbid-comments")
        cmd.append(str(target))
        return run_subproc(cmd)

    if name == "rain_inspect":
        code, err = validate_code(args, "code")
        if err:
            return err_result(err)
        path, err = validate_file_path(args, "path", must_exist=(code is None))
        if err:
            return err_result(err)
        symbol, err = validate_str(args, "symbol", 128)
        if err:
            return err_result(err)
        forbid, err = validate_bool(args, "forbid_comments")
        if err:
            return err_result(err)
        cmd = [sys.executable, "-B", str(RAIN_CLI), "inspect"]
        if symbol is not None:
            cmd += ["--symbol", symbol]
        if forbid:
            cmd.append("--forbid-comments")
        if code is not None:
            cmd += ["--stdin", "--virtual-path", str(path)]
            return run_subproc(cmd, stdin_text=code)
        cmd.append(str(path))
        return run_subproc(cmd)

    if name == "rain_test":
        path, err = validate_file_path(args, "path")
        if err:
            return err_result(err)
        sanitize, err = validate_bool(args, "sanitize")
        if err:
            return err_result(err)
        forbid, err = validate_bool(args, "forbid_comments")
        if err:
            return err_result(err)
        test_filter, err = validate_str(args, "filter", 128)
        if err:
            return err_result(err)
        cmd = [sys.executable, "-B", str(RAIN_CLI), "test", "--json"]
        if sanitize:
            cmd.append("--sanitize")
        if forbid:
            cmd.append("--forbid-comments")
        if test_filter is not None:
            cmd += ["--filter", test_filter]
        cmd.append(str(path))
        return run_subproc(cmd)

    if name == "rain_sim":
        return call_sim(args)

    if name == "rain_diff":
        old_p, err = validate_file_path(args, "old_path")
        if err:
            return err_result(err)
        new_p, err = validate_file_path(args, "new_path")
        if err:
            return err_result(err)
        cmd = [sys.executable, "-B", str(RAIN_CLI), "diff", "--json", str(old_p), str(new_p)]
        return run_subproc(cmd)

    if name == "rain_format":
        path, err = validate_file_path(args, "path")
        if err:
            return err_result(err)
        write_flag, err = validate_bool(args, "write")
        if err:
            return err_result(err)
        forbid, err = validate_bool(args, "forbid_comments")
        if err:
            return err_result(err)
        try:
            formatted, changed = format_file(
                path, check_only=False, write_in_place=write_flag, forbid_comments=forbid
            )
            payload: Dict[str, Any] = {"ok": True, "path": str(path), "changed": changed}
            if write_flag:
                payload["written"] = True
            else:
                payload["formatted"] = formatted
            return {"content": [{"type": "text", "text": json.dumps(payload)}], "isError": False}
        except (OSError, ValueError) as exc:
            return err_result(str(exc))

    if name == "rain_audit":
        path, err = validate_file_path(args, "path")
        if err:
            return err_result(err)
        certs, err = validate_bool(args, "certs")
        if err:
            return err_result(err)
        verify_lean, err = validate_bool(args, "verify_lean")
        if err:
            return err_result(err)
        forbid, err = validate_bool(args, "forbid_comments")
        if err:
            return err_result(err)
        cmd = [sys.executable, "-B", str(RAIN_CLI), "audit", "--json"]
        if certs:
            cmd.append("--certs")
        if verify_lean:
            cmd.append("--verify-lean")
        if forbid:
            cmd.append("--forbid-comments")
        cmd.append(str(path))
        return run_subproc(cmd)

    return err_result(f"unknown tool {name}")


def handle_request(req: Any) -> Dict[str, Any] | None:
    if not isinstance(req, dict):
        return {
            "jsonrpc": "2.0",
            "id": None,
            "error": {"code": -32600, "message": "Invalid Request"},
        }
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
                "serverInfo": {"name": "rain-mcp", "version": RAIN_VERSION},
            },
        }
    if method == "ping":
        return {"jsonrpc": "2.0", "id": req_id, "result": {}}
    if method == "tools/list":
        return {"jsonrpc": "2.0", "id": req_id, "result": {"tools": TOOL_SPECS}}
    if method == "tools/call":
        params = req.get("params")
        if not isinstance(params, dict):
            return {"jsonrpc": "2.0", "id": req_id, "result": err_result("params must be object")}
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
