import contextlib
import io
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import urllib.parse
from typing import Any, Dict, List, Optional

sys.dont_write_bytecode = True

KIND_MAP = {
    "function": 12,
    "struct": 23,
    "enum": 10,
    "trait": 11,
    "const": 14,
}


def uri_to_path(uri: str) -> pathlib.Path:
    parsed = urllib.parse.urlparse(uri)
    return pathlib.Path(urllib.parse.unquote(parsed.path)).resolve()


def read_lsp_message(stream: Any) -> Optional[Dict[str, Any]]:
    content_length: Optional[int] = None
    while True:
        raw = stream.readline()
        if not raw:
            return None
        line = raw.decode("utf-8", errors="replace").strip()
        if line == "":
            break
        if line.lower().startswith("content-length:"):
            content_length = int(line.split(":", 1)[1].strip())
    if content_length is None:
        return None
    body = stream.read(content_length)
    if not body:
        return None
    return json.loads(body.decode("utf-8"))


def write_lsp_message(stream: Any, payload: Dict[str, Any]) -> None:
    raw = json.dumps(payload, separators=(",", ":")).encode("utf-8")
    hdr = f"Content-Length: {len(raw)}\r\n\r\n".encode("ascii")
    stream.write(hdr + raw)
    stream.flush()


def inspection_order(cli, entry, buffers, inputs):
    if buffers is None:
        return cli.collect_module_order(entry)
    import rain_pkg
    manifest = rain_pkg.find_manifest_dir(entry.parent, cli.REPO_ROOT)
    locked = manifest is not None and (manifest / "rain.lock").is_file()
    manifests = {}

    def packages(directory):
        mdir = rain_pkg.find_manifest_dir(directory, cli.REPO_ROOT)
        if mdir is None:
            return {}
        if mdir not in manifests:
            manifests[mdir], _ = rain_pkg.resolve_manifest_deps(
                mdir, cli.cache_root(), require_lock=locked and mdir != manifest
            )
        return manifests[mdir]

    root_deps = packages(entry.parent)
    order, edges, active = [], {}, set()

    def visit(path):
        if path in active:
            raise ValueError(f"cyclic module import involving {path}")
        if path in edges:
            return
        active.add(path)
        deps = {**root_deps, **packages(path.parent)}
        edges[path] = []
        names = (cli.IMPORT_RE.findall(cli.strip_line_comments(buffers[path]))
                 if path in buffers else cli.parse_imports(path))
        for name in names:
            dep = cli.resolve_module_path(path.parent, name, deps).resolve()
            inputs.add(dep)
            if dep not in buffers and not dep.is_file():
                raise ValueError(f"{path}: cannot resolve import {name}")
            edges[path].append(dep)
            visit(dep)
        active.remove(path)
        order.append(path)

    visit(entry)
    return order, edges


def inspection_error(path, message):
    return {"ok": False, "file": str(path), "module": "", "symbols": [], "references": [],
            "diagnostics": [{"line": 1, "col": 1, "code": "R901", "message": message}]}


def compiler_json(cmd, path):
    result = subprocess.run(cmd, capture_output=True, text=True)
    if result.returncode in (0, 1) and result.stdout:
        try:
            payload = json.loads(result.stdout)
            if isinstance(payload, dict) and isinstance(payload.get("diagnostics"), list):
                payload["file"] = str(path)
                return payload
        except ValueError:
            pass
    detail = result.stderr.strip() or f"unexpected compiler response (exit {result.returncode})"
    return inspection_error(path, detail)


def inspect_project(cli, rainc, entry, buffers=None, forbid_comments=False, inputs=None):
    entry = entry.resolve()
    inputs = set() if inputs is None else inputs
    errors = io.StringIO()
    try:
        with tempfile.TemporaryDirectory(prefix="rain-inspect-") as tmp:
            work = pathlib.Path(tmp)
            with contextlib.redirect_stderr(errors):
                order, edges = inspection_order(cli, entry, buffers, inputs)
            exports, interfaces = {}, {}
            for i, path in enumerate(order):
                args = ["--json"] + (["--forbid-comments"] if forbid_comments else [])
                for dep in edges[path]:
                    args += ["-I", str(interfaces[dep])]
                source = path
                if buffers is not None and path in buffers:
                    source = work / f"buffer-{i}.rain"
                    source.write_text(buffers[path], encoding="utf-8")
                args.append(str(source))
                info = compiler_json([str(rainc), "inspect", *args], path)
                if path == entry:
                    for ref in info.get("references", []):
                        if ref["def_module"] == info["module"]:
                            continue
                        key = (ref["def_module"], ref["kind"], ref["name"])
                        if key in exports:
                            target, sym = exports[key]
                            ref.update(def_file=str(target), def_line=sym["line"],
                                       def_col=sym["col"], signature=sym["signature"])
                    return info
                if not info["ok"]:
                    return info
                if path in edges[entry]:
                    for sym in info["symbols"]:
                        exports[info["module"], sym["kind"], sym["name"]] = (path, sym)
                interfaces[path] = work / f"{i}.raini"
                result = compiler_json(
                    [str(rainc), "iface", *args, "-o", str(interfaces[path])], path
                )
                if not result["ok"]:
                    return result
    except (SystemExit, OSError, ValueError, RecursionError) as exc:
        return inspection_error(entry, errors.getvalue().strip() or str(exc))
    return inspection_error(entry, "missing entry module")


def utf16_length(text):
    return len(text.encode("utf-16-le")) // 2


def source_range(lines, line, byte_col, width):
    line = max(0, line - 1)
    raw = lines[line].removesuffix("\r").encode("utf-8") if line < len(lines) else b""
    i = max(0, byte_col - 1)
    start = utf16_length(raw[:i].decode("utf-8", errors="ignore"))
    if width is None:
        tail = raw[i:].decode("utf-8", errors="ignore")
        width = utf16_length(tail[:1])
    return {"start": {"line": line, "character": start},
            "end": {"line": line, "character": start + width}}


class RainLspServer:
    def __init__(self) -> None:
        import rain as rain_cli
        self.rain_cli = rain_cli
        os.environ["RAIN_PKG_OFFLINE"] = "1"
        self.rainc = rain_cli.ensure_rainc(rain_cli.cache_root(), sanitize=False)
        self.docs: Dict[str, str] = {}
        self.cache: Dict[str, Dict[str, Any]] = {}
        self.dependencies = {}
        self.shutdown_req = False

    def text(self, uri):
        if uri in self.docs:
            return self.docs[uri]
        return uri_to_path(uri).read_text(encoding="utf-8")

    def inspect_uri(self, uri):
        buffers = {uri_to_path(key): text for key, text in self.docs.items()}
        self.dependencies[uri] = set()
        info = inspect_project(self.rain_cli, self.rainc, uri_to_path(uri), buffers,
                               inputs=self.dependencies[uri])
        self.cache[uri] = info
        return info

    def build_diagnostics_notif(self, uri, info):
        diags = []
        lines = self.docs.get(uri, "").split("\n")
        foreign = info.get("file") and pathlib.Path(info["file"]) != uri_to_path(uri)
        for d in info.get("diagnostics", []):
            msg = d["message"]
            if d.get("fix_hint"):
                msg += f" (hint: {d['fix_hint']})"
            if foreign:
                msg = f"{info['file']}:{d['line']}:{d['col']}: {msg}"
            rng = source_range(lines, 1 if foreign else d["line"],
                               1 if foreign else d["col"], None)
            diags.append({"range": rng, "severity": 1, "code": d["code"],
                          "source": "rainc", "message": msg})
        return {"jsonrpc": "2.0", "method": "textDocument/publishDiagnostics",
                "params": {"uri": uri, "diagnostics": diags}}

    def target(self, uri, line, character):
        info = self.cache.get(uri) or self.inspect_uri(uri)
        if info.get("file") != str(uri_to_path(uri)) or not (
            info.get("symbols") or info.get("references")
        ):
            return None
        lines = self.text(uri).split("\n")
        for item in [*info.get("references", []), *info.get("symbols", [])]:
            if item["line"] != line + 1:
                continue
            rng = source_range(lines, item["line"], item["col"], len(item["name"]))
            if not rng["start"]["character"] <= character < rng["end"]["character"]:
                continue
            if "def_module" not in item:
                return uri, item
            if "def_file" in item:
                path = pathlib.Path(item["def_file"])
                dest = next((u for u in self.docs if uri_to_path(u) == path), path.as_uri())
                return dest, {**item, "line": item["def_line"], "col": item["def_col"]}
            for sym in info["symbols"]:
                if (sym["line"], sym["col"]) == (item.get("def_line"), item.get("def_col")):
                    return uri, sym
        return None

    def handle_hover(self, uri, line, character):
        hit = self.target(uri, line, character)
        if hit:
            return {"contents": {"kind": "plaintext", "value": hit[1]["signature"]}}
        return None

    def handle_definition(self, uri, line, character):
        hit = self.target(uri, line, character)
        if not hit:
            return None
        dest, item = hit
        try:
            lines = self.text(dest).split("\n")
        except OSError:
            return None
        rng = source_range(lines, item["line"], item["col"], len(item["name"]))
        return {"uri": dest, "range": rng}

    def handle_symbols(self, uri):
        info = self.cache.get(uri) or self.inspect_uri(uri)
        out = []
        if info.get("file") != str(uri_to_path(uri)) or not info.get("symbols"):
            return out
        lines = self.text(uri).split("\n")
        for sym in info.get("symbols", []):
            rng = source_range(lines, sym["line"], sym["col"], len(sym["name"]))
            out.append({"name": sym["name"], "detail": sym["signature"],
                        "kind": KIND_MAP.get(sym["kind"], 13), "range": rng, "selectionRange": rng})
        return out

    def refresh(self, stream, changed):
        path = uri_to_path(changed)
        for uri in self.docs:
            if uri != changed and path not in self.dependencies.get(uri, ()):
                continue
            info = self.inspect_uri(uri)
            write_lsp_message(stream, self.build_diagnostics_notif(uri, info))

    def handle_formatting(self, uri: str) -> List[Dict[str, Any]]:
        import rain_format
        text = self.docs.get(uri)
        if text is None:
            p = uri_to_path(uri)
            text = p.read_text() if p.is_file() else ""
        try:
            formatted = rain_format.format_rain(text)
        except ValueError:
            return []
        lines = text.split("\n")
        end_line = len(lines) - 1
        return [{
            "range": {
                "start": {"line": 0, "character": 0},
                "end": {"line": end_line, "character": utf16_length(lines[-1])},
            },
            "newText": formatted,
        }]

    def serve_stdio(self) -> int:
        in_s = sys.stdin.buffer
        out_s = sys.stdout.buffer
        while True:
            msg = read_lsp_message(in_s)
            if msg is None:
                return 0
            method = msg.get("method", "")
            req_id = msg.get("id")
            params = msg.get("params") or {}
            if method == "initialize":
                write_lsp_message(out_s, {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "result": {
                        "capabilities": {
                            "textDocumentSync": 1,
                            "hoverProvider": True,
                            "definitionProvider": True,
                            "documentSymbolProvider": True,
                            "documentFormattingProvider": True,
                        },
                        "serverInfo": {"name": "rain-lsp", "version": "0.6.0"},
                    },
                })
            elif method == "shutdown":
                self.shutdown_req = True
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": None})
            elif method == "exit":
                return 0 if self.shutdown_req else 1
            elif method == "textDocument/didOpen":
                td = params.get("textDocument", {})
                uri = td.get("uri", "")
                self.docs[uri] = td.get("text", "")
                self.refresh(out_s, uri)
            elif method == "textDocument/didChange":
                uri = params.get("textDocument", {}).get("uri", "")
                changes = params.get("contentChanges", [])
                if changes:
                    self.docs[uri] = changes[-1].get("text", "")
                self.refresh(out_s, uri)
            elif method == "textDocument/didClose":
                uri = params.get("textDocument", {}).get("uri", "")
                self.docs.pop(uri, None)
                self.cache.pop(uri, None)
                self.dependencies.pop(uri, None)
                write_lsp_message(out_s, self.build_diagnostics_notif(uri, {}))
                self.refresh(out_s, uri)
            elif method == "textDocument/hover":
                uri = params.get("textDocument", {}).get("uri", "")
                pos = params.get("position", {})
                res = self.handle_hover(uri, int(pos.get("line", 0)), int(pos.get("character", 0)))
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
            elif method == "textDocument/definition":
                uri = params.get("textDocument", {}).get("uri", "")
                pos = params.get("position", {})
                res = self.handle_definition(
                    uri, int(pos.get("line", 0)), int(pos.get("character", 0))
                )
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
            elif method == "textDocument/documentSymbol":
                uri = params.get("textDocument", {}).get("uri", "")
                res = self.handle_symbols(uri)
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
            elif method == "textDocument/formatting":
                uri = params.get("textDocument", {}).get("uri", "")
                res = self.handle_formatting(uri)
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
            elif req_id is not None:
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "error": {
                    "code": -32601, "message": "Method not found"}})


def serve_stdio() -> int:
    return RainLspServer().serve_stdio()
