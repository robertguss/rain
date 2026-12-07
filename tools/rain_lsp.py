import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import urllib.parse
from typing import Any, Dict, List, Optional, Tuple

sys.dont_write_bytecode = True

IDENT_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")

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


def word_at_position(text: str, line_0: int, char_0: int) -> str:
    lines = text.splitlines()
    if line_0 < 0 or line_0 >= len(lines):
        return ""
    ln = lines[line_0]
    for m in IDENT_RE.finditer(ln):
        if m.start() <= char_0 <= m.end():
            return m.group(0)
    return ""


class RainLspServer:
    def __init__(self) -> None:
        import rain as rain_cli
        self.rain_cli = rain_cli
        self.root = rain_cli.cache_root()
        self.rainc = rain_cli.ensure_rainc(self.root, sanitize=False)
        self.docs: Dict[str, str] = {}
        self.cache: Dict[str, Dict[str, Any]] = {}
        self.shutdown_req = False

    def inspect_uri(self, uri: str) -> Dict[str, Any]:
        real_path = uri_to_path(uri)
        text = self.docs.get(uri)
        if text is None and real_path.is_file():
            text = real_path.read_text()
        if text is None:
            return {"ok": False, "diagnostics": [], "symbols": [], "references": []}
        tmp_dir = pathlib.Path(tempfile.mkdtemp(prefix="rain-lsp-"))
        try:
            tmp_src = tmp_dir / real_path.name
            tmp_src.write_text(text)
            pinned = {f"toolchain/{self.rainc.name}"}
            iface_args: List[str] = []
            try:
                deps_map_cfg = self.rain_cli.load_rain_toml_deps(
                    real_path.parent, self.root
                )
                for imp in self.rain_cli.parse_imports(tmp_src):
                    dep_p = self.rain_cli.resolve_module_path(
                        real_path.parent, imp, deps_map_cfg
                    )
                    if dep_p.is_file():
                        order, dmap = self.rain_cli.collect_module_order(dep_p)
                        icache: Dict[pathlib.Path, Tuple[pathlib.Path, str]] = {}
                        for m in order:
                            dif = [icache[d] for d in dmap[m]]
                            icache[m] = self.rain_cli.ensure_iface(
                                self.rainc, self.root, m, dif, pinned
                            )
                        iface_args += ["-I", str(icache[dep_p.resolve()][0])]
            except SystemExit:
                pass
            cmd = [str(self.rainc), "inspect", "--json"] + iface_args + [str(tmp_src)]
            res = subprocess.run(cmd, text=True, capture_output=True)
            data = json.loads(res.stdout) if res.stdout.strip() else {}
            self.cache[uri] = data
            return data
        finally:
            for p in tmp_dir.glob("*"):
                p.unlink(missing_ok=True)
            tmp_dir.rmdir()

    def build_diagnostics_notif(self, uri: str, info: Dict[str, Any]) -> Dict[str, Any]:
        diags = []
        for d in info.get("diagnostics", []):
            ln = max(0, int(d.get("line", 1)) - 1)
            col = max(0, int(d.get("col", 1)) - 1)
            msg = d.get("message", "")
            hint = d.get("fix_hint", "")
            full_msg = f"{msg} (hint: {hint})" if hint else msg
            diags.append({
                "range": {
                    "start": {"line": ln, "character": col},
                    "end": {"line": ln, "character": col + 1},
                },
                "severity": 1,
                "code": d.get("code", "R000"),
                "source": "rainc",
                "message": full_msg,
            })
        return {
            "jsonrpc": "2.0",
            "method": "textDocument/publishDiagnostics",
            "params": {"uri": uri, "diagnostics": diags},
        }

    def handle_hover(self, uri: str, line_0: int, char_0: int) -> Optional[Dict[str, Any]]:
        info = self.cache.get(uri) or self.inspect_uri(uri)
        text = self.docs.get(uri, "")
        word = word_at_position(text, line_0, char_0)
        if not word:
            return None
        for sym in info.get("symbols", []):
            if sym.get("name") == word:
                sig = sym.get("signature", word)
                effs = sym.get("effects", [])
                if effs:
                    sig = f"{sig} with {', '.join(effs)}"
                return {"contents": {"kind": "markdown", "value": f"```rain\n{sig}\n```"}}
        return None

    def handle_definition(self, uri: str, line_0: int, char_0: int) -> Optional[Dict[str, Any]]:
        info = self.cache.get(uri) or self.inspect_uri(uri)
        word = word_at_position(self.docs.get(uri, ""), line_0, char_0)
        line_1 = line_0 + 1
        for ref in info.get("references", []):
            if ref.get("line") == line_1 and (not word or ref.get("name") == word):
                dl = max(0, int(ref.get("def_line", 1)) - 1)
                dc = max(0, int(ref.get("def_col", 1)) - 1)
                return {
                    "uri": uri,
                    "range": {
                        "start": {"line": dl, "character": dc},
                        "end": {"line": dl, "character": dc + len(ref.get("name", ""))},
                    },
                }
        for sym in info.get("symbols", []):
            if sym.get("name") == word:
                dl = max(0, int(sym.get("line", 1)) - 1)
                dc = max(0, int(sym.get("col", 1)) - 1)
                return {
                    "uri": uri,
                    "range": {
                        "start": {"line": dl, "character": dc},
                        "end": {"line": dl, "character": dc + len(word)},
                    },
                }
        return None

    def handle_symbols(self, uri: str) -> List[Dict[str, Any]]:
        info = self.cache.get(uri) or self.inspect_uri(uri)
        out: List[Dict[str, Any]] = []
        for sym in info.get("symbols", []):
            ln = max(0, int(sym.get("line", 1)) - 1)
            name = sym.get("name", "")
            rng = {
                "start": {"line": ln, "character": 0},
                "end": {"line": ln, "character": len(name)},
            }
            out.append({
                "name": name,
                "detail": sym.get("signature", ""),
                "kind": KIND_MAP.get(sym.get("kind", ""), 13),
                "range": rng,
                "selectionRange": rng,
            })
        return out

    def handle_formatting(self, uri: str) -> List[Dict[str, Any]]:
        import rain_format
        text = self.docs.get(uri)
        if text is None:
            p = uri_to_path(uri)
            text = p.read_text() if p.is_file() else ""
        formatted = rain_format.format_rain(text)
        lines = text.splitlines()
        end_line = len(lines)
        return [{
            "range": {
                "start": {"line": 0, "character": 0},
                "end": {"line": end_line, "character": 0},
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
                info = self.inspect_uri(uri)
                write_lsp_message(out_s, self.build_diagnostics_notif(uri, info))
            elif method == "textDocument/didChange":
                uri = params.get("textDocument", {}).get("uri", "")
                changes = params.get("contentChanges", [])
                if changes:
                    self.docs[uri] = changes[-1].get("text", "")
                info = self.inspect_uri(uri)
                write_lsp_message(out_s, self.build_diagnostics_notif(uri, info))
            elif method == "textDocument/didClose":
                uri = params.get("textDocument", {}).get("uri", "")
                self.docs.pop(uri, None)
                self.cache.pop(uri, None)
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
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": None})


def serve_stdio() -> int:
    return RainLspServer().serve_stdio()
