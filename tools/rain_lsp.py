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

COMPLETION_KIND = {
    "function": 3,
    "struct": 22,
    "enum": 13,
    "trait": 8,
    "const": 21,
    "variant": 20,
}


def format_hover_item(item: Dict[str, Any]) -> str:
    sig = item["signature"]
    fields = item.get("fields")
    if fields:
        body = "\n".join(f"    {f['name']}: {f['type']}," for f in fields)
        return f"{sig} {{\n{body}\n}}"
    variants = item.get("variants")
    if variants:
        rows = []
        for var in variants:
            pl = var.get("payload") or []
            vsig = f"{var['name']}({', '.join(pl)})" if pl else var["name"]
            rows.append(f"    {vsig},")
        return f"{sig} {{\n" + "\n".join(rows) + "\n}"
    return sig


def uri_to_path(uri: str) -> Optional[pathlib.Path]:
    if not isinstance(uri, str) or not uri:
        return None
    parsed = urllib.parse.urlparse(uri)
    if parsed.scheme != "file" or not parsed.path:
        return None
    try:
        return pathlib.Path(urllib.parse.unquote(parsed.path)).resolve()
    except (OSError, ValueError):
        return None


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
            try:
                content_length = int(line.split(":", 1)[1].strip())
            except ValueError:
                return None
    if content_length is None or content_length < 0 or content_length > 16 * 1024 * 1024:
        return None
    body = stream.read(content_length)
    if not body or len(body) < content_length:
        return None
    try:
        msg = json.loads(body.decode("utf-8"))
    except (UnicodeError, ValueError):
        return None
    return msg if isinstance(msg, dict) else None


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
            "imported_symbols": [],
            "diagnostics": [{"line": 1, "col": 1, "code": "R901", "message": message}]}


def compiler_json(cmd, path):
    try:
        result = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
    except subprocess.TimeoutExpired:
        return inspection_error(path, "compiler inspection timed out")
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


def resolve_inspection_origins(info, exports):
    info["imported_symbols"] = list(exports.values())
    for ref in info.get("references", []):
        key = (ref["def_module"], ref["kind"], ref["name"])
        if symbol := exports.get(key):
            ref.update(def_file=symbol["origin_file"], def_line=symbol["origin_line"],
                       def_col=symbol["origin_col"], signature=symbol["signature"],
                       origin_module=symbol["origin_module"], origin_file=symbol["origin_file"],
                       origin_line=symbol["origin_line"], origin_col=symbol["origin_col"])
            if "fields" in symbol:
                ref["fields"] = symbol["fields"]
            if "variants" in symbol:
                ref["variants"] = symbol["variants"]
    return info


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
                    return resolve_inspection_origins(info, exports)
                if not info["ok"]:
                    return info
                if path in edges[entry]:
                    for sym in info["symbols"]:
                        if sym["exported"]:
                            key = (info["module"], sym["kind"], sym["name"])
                            exports[key] = {**sym, "origin_module": info["module"],
                                            "origin_file": str(path), "origin_line": sym["line"],
                                            "origin_col": sym["col"]}
                interfaces[path] = work / f"{i}.raini"
                result = compiler_json(
                    [str(rainc), "iface", "--emit-lines", *args, "-o", str(interfaces[path])], path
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


def qualified_prefix(text, line, character):
    from rain_format import tokenize_rain

    lines = text.split("\n")
    if not (0 <= line < len(lines)) or character < 0:
        return None
    try:
        raw = lines[line].encode("utf-16-le")
        if 2 * character > len(raw):
            return None
        prefix = raw[:2 * character].decode("utf-16-le")
        if not prefix or prefix[-1].isspace():
            return None
        tokens = tokenize_rain(prefix)
    except ValueError:
        return None
    member = ""
    if tokens and tokens[-1][0] in ("LOWER", "UPPER"):
        member = tokens.pop()[1]
    if len(tokens) >= 3 and tokens[-3] in (("PUNCT", "."), ("KW", "import")):
        return None
    if len(tokens) >= 2 and tokens[-2][0] == "UPPER" and tokens[-1] == ("PUNCT", "."):
        return tokens[-2][1], member
    return None


class RainLspServer:
    def __init__(self) -> None:
        import rain as rain_cli
        self.rain_cli = rain_cli
        os.environ["RAIN_PKG_OFFLINE"] = "1"
        self.rainc = rain_cli.ensure_rainc(rain_cli.cache_root(), sanitize=False)
        self.docs: Dict[str, str] = {}
        self.cache: Dict[str, Dict[str, Any]] = {}
        self.good_cache: Dict[str, Dict[str, Any]] = {}
        self.dependencies = {}
        self.workspace_roots: List[pathlib.Path] = []
        self.workspace_cache = {}
        self.shutdown_req = False

    def set_workspace(self, params):
        if not isinstance(params, dict):
            return
        folders = params.get("workspaceFolders")
        uris: List[str] = []
        if isinstance(folders, list):
            for item in folders:
                if isinstance(item, dict) and isinstance(item.get("uri"), str):
                    uris.append(item["uri"])
        if not uris and isinstance(params.get("rootUri"), str):
            uris = [params["rootUri"]]
        roots: List[pathlib.Path] = []
        for uri in uris:
            p = uri_to_path(uri)
            if p is not None:
                roots.append(p)
        if not roots and isinstance(params.get("rootPath"), str) and params["rootPath"]:
            roots.append(pathlib.Path(params["rootPath"]).resolve())
        self.workspace_roots = roots

    def is_allowed_path(self, path: pathlib.Path) -> bool:
        for doc_uri in self.docs:
            dp = uri_to_path(doc_uri)
            if dp is not None and dp == path:
                return True
        for deps in self.dependencies.values():
            if path in deps:
                return True
        std_root = getattr(self.rain_cli, "STD_DIR", self.rain_cli.REPO_ROOT / "std").resolve()
        cache_dir = self.rain_cli.cache_root().resolve()
        for root in (*self.workspace_roots, std_root, cache_dir):
            if path.is_relative_to(root):
                return True
        return False

    def resolve_allowed_uri(self, uri: str) -> Optional[pathlib.Path]:
        path = uri_to_path(uri)
        if path is None or not self.is_allowed_path(path):
            return None
        return path

    def text(self, uri):
        if uri in self.docs:
            return self.docs[uri]
        path = self.resolve_allowed_uri(uri)
        if path is None:
            raise OSError("disallowed URI")
        return path.read_text(encoding="utf-8")

    def inspect_uri(self, uri):
        path = self.resolve_allowed_uri(uri)
        if path is None:
            return inspection_error(uri, "disallowed URI")
        buffers = {}
        for key, text in self.docs.items():
            kp = uri_to_path(key)
            if kp is not None:
                buffers[kp] = text
        self.dependencies[uri] = set()
        info = inspect_project(self.rain_cli, self.rainc, path, buffers,
                               inputs=self.dependencies[uri])
        self.cache[uri] = info
        if info.get("file") == str(path) and (
            info.get("symbols") or info.get("imported_symbols") or info.get("references")
        ):
            self.good_cache[uri] = info
        return info

    def cached_info(self, uri):
        path = self.resolve_allowed_uri(uri)
        if path is None:
            return None
        info = self.cache.get(uri) or self.inspect_uri(uri)
        if info.get("file") != str(path):
            return self.good_cache.get(uri)
        return info

    def build_diagnostics_notif(self, uri, info):
        diags = []
        lines = self.docs.get(uri, "").split("\n")
        path = uri_to_path(uri)
        foreign = bool(info.get("file") and path is not None and pathlib.Path(info["file"]) != path)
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
        path = self.resolve_allowed_uri(uri)
        if path is None:
            return None
        info = self.cached_info(uri)
        if not info or info.get("file") != str(path) or not (
            info.get("symbols") or info.get("references")
        ):
            return None
        try:
            lines = self.text(uri).split("\n")
        except (OSError, UnicodeError):
            return None
        for item in [*info.get("references", []), *info.get("symbols", [])]:
            if item["line"] != line + 1:
                continue
            rng = source_range(lines, item["line"], item["col"], len(item["name"]))
            if not rng["start"]["character"] <= character < rng["end"]["character"]:
                continue
            if "def_module" not in item:
                return uri, item
            if "def_file" in item:
                def_path = pathlib.Path(item["def_file"])
                dest = next((u for u in self.docs if uri_to_path(u) == def_path),
                            def_path.as_uri())
                return dest, {**item, "line": item["def_line"], "col": item["def_col"]}
            for sym in info["symbols"]:
                if (sym["line"], sym["col"]) == (item.get("def_line"), item.get("def_col")):
                    return uri, sym
        return None

    def handle_hover(self, uri, line, character):
        hit = self.target(uri, line, character)
        if hit:
            return {"contents": {"kind": "plaintext", "value": format_hover_item(hit[1])}}
        return None

    def handle_definition(self, uri, line, character):
        hit = self.target(uri, line, character)
        if not hit:
            return None
        dest, item = hit
        try:
            lines = self.text(dest).split("\n")
        except (OSError, UnicodeError):
            return None
        rng = source_range(lines, item["line"], item["col"], len(item["name"]))
        return {"uri": dest, "range": rng}

    def handle_symbols(self, uri):
        path = self.resolve_allowed_uri(uri)
        if path is None:
            return []
        info = self.cached_info(uri)
        out = []
        if not info or info.get("file") != str(path) or not info.get("symbols"):
            return out
        try:
            lines = self.text(uri).split("\n")
        except (OSError, UnicodeError):
            return []
        for sym in info.get("symbols", []):
            rng = source_range(lines, sym["line"], sym["col"], len(sym["name"]))
            out.append({"name": sym["name"], "detail": sym["signature"],
                        "kind": KIND_MAP.get(sym["kind"], 13), "range": rng, "selectionRange": rng})
        return out

    def handle_completion(self, uri, line, character):
        if self.resolve_allowed_uri(uri) is None:
            return []
        qualifier = qualified_prefix(self.text(uri), line, character)
        if qualifier is None:
            return []
        owner, prefix = qualifier
        info = self.cached_info(uri)
        if not info:
            return []
        items = [
            {"label": symbol["name"], "detail": symbol["signature"],
             "kind": COMPLETION_KIND[symbol["kind"]]}
            for symbol in info.get("imported_symbols", [])
            if symbol["origin_module"] == owner and symbol["name"].startswith(prefix)
        ]
        seen = {(it["label"], it["kind"]) for it in items}
        for symbol in [*info.get("symbols", []), *info.get("imported_symbols", [])]:
            if symbol.get("kind") != "enum" or symbol.get("name") != owner:
                continue
            for var in symbol.get("variants", []):
                vname = var["name"]
                if not vname.startswith(prefix):
                    continue
                key = (vname, COMPLETION_KIND["variant"])
                if key in seen:
                    continue
                seen.add(key)
                pl = var.get("payload") or []
                detail = f"{owner}.{vname}({', '.join(pl)})" if pl else f"{owner}.{vname}"
                items.append({"label": vname, "detail": detail, "kind": COMPLETION_KIND["variant"]})
        return sorted(items, key=lambda item: item["label"])

    def workspace_files(self):
        files = set()
        for uri in self.docs:
            p = uri_to_path(uri)
            if p is not None:
                files.add(p)
        for info in self.cache.values():
            files.update(pathlib.Path(item["origin_file"]).resolve() for item in
                         info.get("imported_symbols", []) if item.get("origin_file"))
        for root in self.workspace_roots:
            for directory, children, names in os.walk(root):
                children[:] = [name for name in children if not name.startswith(".")]
                for name in names:
                    if name.endswith(".rain"):
                        path = pathlib.Path(directory) / name
                        if not path.is_symlink():
                            files.add(path.resolve())
        for stale in list(self.workspace_cache):
            if stale not in files or not stale.is_file():
                del self.workspace_cache[stale]
        return sorted(files)

    def workspace_module(self, path, overlay):
        if overlay is not None:
            with tempfile.TemporaryDirectory(prefix="rain-lsp-symbols-") as tmp:
                source = pathlib.Path(tmp) / path.name
                source.write_text(overlay, encoding="utf-8")
                return compiler_json([str(self.rainc), "inspect", "--json", str(source)], path)
        stat = path.stat()
        stamp = (stat.st_mtime_ns, stat.st_ctime_ns, stat.st_size)
        cached = self.workspace_cache.get(path)
        if cached is not None and cached[0] == stamp:
            return cached[1]
        info = compiler_json([str(self.rainc), "inspect", "--json", str(path)], path)
        self.workspace_cache[path] = (stamp, info)
        return info

    def handle_workspace_symbol(self, query):
        if not isinstance(query, str):
            query = ""
        overlays = {}
        for uri in self.docs:
            p = uri_to_path(uri)
            if p is not None:
                overlays[p] = uri
        out = []
        query = query.casefold()
        for path in self.workspace_files():
            uri = overlays.get(path, path.as_uri())
            in_ws = any(path.is_relative_to(root) for root in self.workspace_roots)
            try:
                info = self.workspace_module(path, self.docs.get(uri))
                module = info["module"]
                matches = [
                    sym for sym in info["symbols"]
                    if (in_ws or sym.get("exported", False))
                    and query in f"{module}.{sym['name']}".casefold()
                ]
                if not matches:
                    continue
                lines = (self.docs[uri] if uri in self.docs else path.read_text(encoding="utf-8")
                         ).split("\n")
            except (OSError, UnicodeError):
                continue
            for sym in matches:
                name = sym["name"]
                rng = source_range(lines, sym["line"], sym["col"], len(name))
                out.append({"name": name, "kind": KIND_MAP.get(sym["kind"], 13),
                            "containerName": module, "location": {"uri": uri, "range": rng}})
        return out

    def refresh(self, stream, changed):
        path = uri_to_path(changed)
        if path is None:
            return
        for uri in list(self.docs):
            if uri != changed and path not in self.dependencies.get(uri, ()):
                continue
            info = self.inspect_uri(uri)
            write_lsp_message(stream, self.build_diagnostics_notif(uri, info))

    def handle_formatting(self, uri: str) -> List[Dict[str, Any]]:
        import rain_format
        text = self.docs.get(uri)
        if text is None:
            p = self.resolve_allowed_uri(uri)
            if p is None or not p.is_file():
                return []
            try:
                text = p.read_text(encoding="utf-8")
            except (OSError, UnicodeError):
                return []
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

    def parse_position(self, params) -> Optional[tuple]:
        pos = params.get("position")
        if not isinstance(pos, dict):
            return None
        line, char = pos.get("line"), pos.get("character")
        if isinstance(line, bool) or isinstance(char, bool):
            return None
        if not isinstance(line, int) or not isinstance(char, int):
            return None
        return line, char

    def doc_uri(self, params) -> str:
        td = params.get("textDocument")
        if not isinstance(td, dict):
            return ""
        uri = td.get("uri")
        return uri if isinstance(uri, str) else ""

    def serve_stdio(self) -> int:
        in_s = sys.stdin.buffer
        out_s = sys.stdout.buffer
        while True:
            msg = read_lsp_message(in_s)
            if msg is None:
                return 0
            method = msg.get("method", "")
            req_id = msg.get("id")
            raw_params = msg.get("params")
            params = raw_params if isinstance(raw_params, dict) else {}
            if method == "initialize":
                self.set_workspace(params)
                write_lsp_message(out_s, {
                    "jsonrpc": "2.0",
                    "id": req_id,
                    "result": {
                        "capabilities": {
                            "textDocumentSync": 1,
                            "hoverProvider": True,
                            "definitionProvider": True,
                            "documentSymbolProvider": True,
                            "workspaceSymbolProvider": True,
                            "completionProvider": {"triggerCharacters": ["."]},
                            "documentFormattingProvider": True,
                        },
                        "serverInfo": {"name": "rain-lsp", "version": self.rain_cli.RAIN_VERSION},
                    },
                })
            elif method == "shutdown":
                self.shutdown_req = True
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": None})
            elif method == "exit":
                return 0 if self.shutdown_req else 1
            elif method == "textDocument/didOpen":
                td = params.get("textDocument")
                uri = self.doc_uri(params)
                text = td.get("text", "") if isinstance(td, dict) else ""
                if uri and isinstance(text, str) and uri_to_path(uri) is not None:
                    self.docs[uri] = text
                    self.refresh(out_s, uri)
            elif method == "textDocument/didChange":
                uri = self.doc_uri(params)
                changes = params.get("contentChanges")
                if uri and isinstance(changes, list) and changes and isinstance(changes[-1], dict):
                    nt = changes[-1].get("text")
                    if isinstance(nt, str):
                        self.docs[uri] = nt
                if uri:
                    self.refresh(out_s, uri)
            elif method == "textDocument/didClose":
                uri = self.doc_uri(params)
                self.docs.pop(uri, None)
                self.cache.pop(uri, None)
                self.good_cache.pop(uri, None)
                self.dependencies.pop(uri, None)
                write_lsp_message(out_s, self.build_diagnostics_notif(uri, {}))
                self.refresh(out_s, uri)
            elif method == "textDocument/hover":
                uri = self.doc_uri(params)
                pos = self.parse_position(params)
                res = self.handle_hover(uri, pos[0], pos[1]) if pos else None
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
            elif method == "textDocument/definition":
                uri = self.doc_uri(params)
                pos = self.parse_position(params)
                res = self.handle_definition(uri, pos[0], pos[1]) if pos else None
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
            elif method == "textDocument/documentSymbol":
                uri = self.doc_uri(params)
                res = self.handle_symbols(uri)
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
            elif method == "textDocument/completion":
                uri = self.doc_uri(params)
                pos = self.parse_position(params)
                try:
                    res = self.handle_completion(uri, pos[0], pos[1]) if pos else []
                except (OSError, UnicodeError, KeyError):
                    res = []
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
            elif method == "workspace/symbol":
                res = self.handle_workspace_symbol(params.get("query", ""))
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
            elif method == "textDocument/formatting":
                uri = self.doc_uri(params)
                res = self.handle_formatting(uri)
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
            elif req_id is not None:
                write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "error": {
                    "code": -32601, "message": "Method not found"}})


def serve_stdio() -> int:
    return RainLspServer().serve_stdio()
