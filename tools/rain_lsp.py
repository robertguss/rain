import contextlib
import hashlib
import io
import json
import os
import pathlib
import re
import select
import subprocess
import sys
import tempfile
import time
import urllib.parse
from typing import Any, Dict, List, Optional, Tuple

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
    "module": 9,
    "keyword": 14,
}

RAIN_KEYWORDS = (
    "arena",
    "break",
    "close",
    "const",
    "continue",
    "cown",
    "defer",
    "derive",
    "else",
    "enum",
    "errdefer",
    "extern",
    "false",
    "fn",
    "for",
    "handle",
    "if",
    "impl",
    "import",
    "in",
    "inout",
    "isolate",
    "let",
    "linear",
    "match",
    "module",
    "pub",
    "read",
    "retry",
    "return",
    "scope",
    "spawn",
    "struct",
    "take",
    "test",
    "trait",
    "true",
    "try",
    "value",
    "var",
    "when",
    "while",
    "wire",
    "with",
    "yield",
)

RAINC_TAG_CACHE: Dict[Tuple[str, int, int], str] = {}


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


class LspStreamReader:
    def __init__(self, stream: Any) -> None:
        self.stream = stream
        self.buf = bytearray()
        self.eof = False
        self.fd: Optional[int] = None
        try:
            self.fd = stream.fileno()
        except (AttributeError, io.UnsupportedOperation, OSError):
            self.fd = None

    def try_parse(self) -> Tuple[bool, Optional[Dict[str, Any]]]:
        sep = self.buf.find(b"\r\n\r\n")
        sep_len = 4
        if sep < 0:
            sep = self.buf.find(b"\n\n")
            sep_len = 2
        if sep < 0:
            return False, None
        header = bytes(self.buf[:sep]).decode("utf-8", errors="replace")
        content_length: Optional[int] = None
        for line in header.splitlines():
            if line.lower().startswith("content-length:"):
                try:
                    content_length = int(line.split(":", 1)[1].strip())
                except ValueError:
                    self.eof = True
                    return True, None
        if content_length is None or content_length < 0 or content_length > 16 * 1024 * 1024:
            self.eof = True
            return True, None
        total = sep + sep_len + content_length
        if len(self.buf) < total:
            return False, None
        body = bytes(self.buf[sep + sep_len : total])
        del self.buf[:total]
        try:
            msg = json.loads(body.decode("utf-8"))
        except (UnicodeError, ValueError):
            return True, None
        return True, msg if isinstance(msg, dict) else None

    def read_message(self, timeout: Optional[float] = None) -> Tuple[str, Optional[Dict[str, Any]]]:
        if self.fd is None:
            if timeout is not None:
                return "timeout", None
            msg = read_lsp_message(self.stream)
            return ("eof", None) if msg is None else ("msg", msg)
        deadline = None if timeout is None else time.monotonic() + timeout
        while True:
            found, msg = self.try_parse()
            if found:
                return ("eof", None) if msg is None else ("msg", msg)
            if self.eof:
                return "eof", None
            wait = None if deadline is None else max(0.0, deadline - time.monotonic())
            ready, _, _ = select.select([self.fd], [], [], wait)
            if not ready:
                return "timeout", None
            chunk = os.read(self.fd, 65536)
            if not chunk:
                self.eof = True
                return "eof", None
            self.buf.extend(chunk)


def write_lsp_message(stream: Any, payload: Dict[str, Any]) -> None:
    raw = json.dumps(payload, separators=(",", ":")).encode("utf-8")
    hdr = f"Content-Length: {len(raw)}\r\n\r\n".encode("ascii")
    stream.write(hdr + raw)
    stream.flush()


def rainc_cache_tag(rainc: pathlib.Path) -> str:
    st = rainc.stat()
    key = (str(rainc), st.st_mtime_ns, st.st_size)
    tag = RAINC_TAG_CACHE.get(key)
    if tag is None:
        tag = hashlib.sha256(rainc.read_bytes()).hexdigest()[:16]
        RAINC_TAG_CACHE[key] = tag
    return tag


def inspection_order(cli, entry, buffers, inputs):
    if buffers is None:
        return cli.collect_module_order(entry, allow_missing=True)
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
        mod_src = cli.module_project_src(path, entry.parent)
        for name in names:
            dep = cli.resolve_module_path(path.parent, name, deps, project_src=mod_src).resolve()
            if dep not in buffers and not dep.is_file() and mod_src is not None:
                parts = name.split(".")
                if parts[0] != "std" and parts[0] not in deps:
                    base_d = mod_src
                    for seg in parts[:-1]:
                        base_d = base_d / seg
                    alt = cli.find_mod_in_dir(base_d, parts[-1]).resolve()
                    if alt in buffers or alt.is_file():
                        dep = alt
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


def compiler_json(cmd, path, stats=None):
    if stats is not None:
        stats["rainc_calls"] = stats.get("rainc_calls", 0) + 1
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


def load_cached_dep(cache_dir, dep_cache, key):
    if dep_cache is not None and key in dep_cache:
        entry = dep_cache[key]
        if entry[0].is_file():
            return entry
    iface = cache_dir / f"{key}.raini"
    meta_path = cache_dir / f"{key}.json"
    if iface.is_file() and meta_path.is_file():
        try:
            meta = json.loads(meta_path.read_text(encoding="utf-8"))
            if isinstance(meta, dict) and isinstance(meta.get("exports"), list):
                entry = (iface, meta["module"], meta["exports"])
                if dep_cache is not None:
                    dep_cache[key] = entry
                return entry
        except (OSError, ValueError, KeyError):
            pass
    return None


def store_cached_dep(cache_dir, dep_cache, key, tmp_iface, module, exp_list):
    cache_dir.mkdir(parents=True, exist_ok=True)
    iface = cache_dir / f"{key}.raini"
    meta_path = cache_dir / f"{key}.json"
    pid = os.getpid()
    tmp_dst = cache_dir / f".{key}.{pid}.raini"
    tmp_dst.write_bytes(tmp_iface.read_bytes())
    tmp_dst.replace(iface)
    tmp_meta = cache_dir / f".{key}.{pid}.json"
    tmp_meta.write_text(json.dumps({"module": module, "exports": exp_list}), encoding="utf-8")
    tmp_meta.replace(meta_path)
    entry = (iface, module, exp_list)
    if dep_cache is not None:
        dep_cache[key] = entry
    return entry


def inspect_project(
    cli, rainc, entry, buffers=None, forbid_comments=False, inputs=None,
    dep_cache=None, stats=None,
):
    entry = entry.resolve()
    if buffers is not None:
        buffers = {pathlib.Path(k).resolve(): v for k, v in buffers.items()}
    inputs = set() if inputs is None else inputs
    errors = io.StringIO()
    cache_dir = cli.cache_root() / "lsp_ifaces"
    rtag = rainc_cache_tag(pathlib.Path(rainc))
    try:
        with tempfile.TemporaryDirectory(prefix="rain-inspect-") as tmp:
            work = pathlib.Path(tmp)
            with contextlib.redirect_stderr(errors):
                order, edges = inspection_order(cli, entry, buffers, inputs)
            exports, interfaces, dep_keys = {}, {}, {}
            for i, path in enumerate(order):
                if path != entry:
                    raw_b = (buffers[path].encode("utf-8")
                             if buffers is not None and path in buffers else path.read_bytes())
                    src_sha = hashlib.sha256(raw_b).hexdigest()
                    key_blob = json.dumps(
                        [rtag, str(path), src_sha, [dep_keys[d] for d in edges[path]],
                         bool(forbid_comments)]
                    ).encode("utf-8")
                    ckey = hashlib.sha256(key_blob).hexdigest()[:32]
                    dep_keys[path] = ckey
                    cached = load_cached_dep(cache_dir, dep_cache, ckey)
                    if cached is not None:
                        interfaces[path], mod_name, exp_list = cached
                        if path in edges[entry]:
                            for item in exp_list:
                                exports[(mod_name, item["kind"], item["name"])] = item
                        continue
                args = ["--json"] + (["--forbid-comments"] if forbid_comments else [])
                for dep in cli.transitive_deps(path, edges):
                    args += ["-I", str(interfaces[dep])]
                source = path
                if buffers is not None and path in buffers:
                    source = work / f"buffer-{i}.rain"
                    source.write_text(buffers[path], encoding="utf-8")
                args.append(str(source))
                info = compiler_json([str(rainc), "inspect", *args], path, stats)
                if path == entry:
                    return resolve_inspection_origins(info, exports)
                if not info["ok"]:
                    return info
                exp_list = []
                for sym in info["symbols"]:
                    if sym["exported"]:
                        exp_list.append({**sym, "origin_module": info["module"],
                                         "origin_file": str(path), "origin_line": sym["line"],
                                         "origin_col": sym["col"]})
                tmp_iface = work / f"{i}.raini"
                result = compiler_json(
                    [str(rainc), "iface", "--emit-lines", *args, "-o", str(tmp_iface)],
                    path, stats,
                )
                if not result["ok"]:
                    return result
                stored = store_cached_dep(
                    cache_dir, dep_cache, dep_keys[path], tmp_iface, info["module"], exp_list
                )
                interfaces[path] = stored[0]
                if path in edges[entry]:
                    for item in exp_list:
                        exports[(info["module"], item["kind"], item["name"])] = item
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


def completion_context(text, line, character):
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
    if not tokens or any(t[0] == "COMMENT" for t in tokens):
        return None
    last_kind, last_val = tokens[-1]
    if last_kind in ("LOWER", "UPPER", "KW"):
        if len(tokens) >= 3 and tokens[-2] == ("PUNCT", ".") and tokens[-3][0] == "UPPER":
            if len(tokens) >= 4 and tokens[-4] in (("PUNCT", "."), ("KW", "import")):
                return None
            return "qualified", tokens[-3][1], last_val
        if len(tokens) >= 2 and tokens[-2] == ("PUNCT", "."):
            return None
        return "unqualified", "", last_val
    if len(tokens) >= 2 and tokens[-2][0] == "UPPER" and tokens[-1] == ("PUNCT", "."):
        if len(tokens) >= 3 and tokens[-3] in (("PUNCT", "."), ("KW", "import")):
            return None
        return "qualified", tokens[-2][1], ""
    return None


def qualified_prefix(text, line, character):
    ctx = completion_context(text, line, character)
    if ctx is None or ctx[0] != "qualified":
        return None
    return ctx[1], ctx[2]


class RainLspServer:
    def __init__(self) -> None:
        import rain as rain_cli
        self.rain_cli = rain_cli
        os.environ["RAIN_PKG_OFFLINE"] = "1"
        self.rainc = rain_cli.ensure_rainc(rain_cli.cache_root(), sanitize=False)
        self.docs: Dict[str, str] = {}
        self.cache: Dict[str, Dict[str, Any]] = {}
        self.good_cache: Dict[str, Dict[str, Any]] = {}
        self.dep_cache: Dict[str, Any] = {}
        self.dependencies = {}
        self.workspace_roots: List[pathlib.Path] = []
        self.workspace_cache = {}
        self.shutdown_req = False
        self.debounce_sec = max(0.0, float(os.environ.get("RAIN_LSP_DEBOUNCE_MS", "15")) / 1000.0)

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
        info = inspect_project(
            self.rain_cli, self.rainc, path, buffers,
            inputs=self.dependencies[uri], dep_cache=self.dep_cache,
        )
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
            proof = d.get("proof")
            if isinstance(proof, dict) and proof.get("missing"):
                miss = ", ".join(str(x) for x in proof["missing"])
                msg += f" [missing: {miss}]"
            if d.get("fix_hint"):
                msg += f" (hint: {d['fix_hint']})"
            if foreign:
                msg = f"{info['file']}:{d['line']}:{d['col']}: {msg}"
            rng = source_range(lines, 1 if foreign else d["line"],
                               1 if foreign else d["col"], None)
            item = {"range": rng, "severity": 1, "code": d["code"],
                    "source": "rainc", "message": msg}
            if isinstance(proof, dict):
                item["data"] = {"proof": proof}
            diags.append(item)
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

    def handle_references(self, uri, line, character, include_decl=True):
        hit = self.target(uri, line, character)
        if not hit:
            return []
        dest_uri, def_item = hit
        dest_path = uri_to_path(dest_uri)
        if dest_path is None:
            return []
        target_file = str(dest_path.resolve())
        target_line = def_item["line"]
        target_col = def_item["col"]
        target_name = def_item["name"]
        out = []
        seen = set()

        def add_loc(loc_uri, loc_lines, ln, col, width):
            rng = source_range(loc_lines, ln, col, width)
            key = (
                loc_uri,
                rng["start"]["line"],
                rng["start"]["character"],
                rng["end"]["line"],
                rng["end"]["character"],
            )
            if key not in seen:
                seen.add(key)
                out.append({"uri": loc_uri, "range": rng})

        if include_decl:
            try:
                add_loc(
                    dest_uri,
                    self.text(dest_uri).split("\n"),
                    target_line,
                    target_col,
                    len(target_name),
                )
            except (OSError, UnicodeError):
                pass
        buffers = {}
        overlays = {}
        for doc_u, doc_txt in self.docs.items():
            dp = uri_to_path(doc_u)
            if dp is not None:
                buffers[dp] = doc_txt
                overlays[dp] = doc_u
        cand_paths = set(self.workspace_files())
        cur_p = uri_to_path(uri)
        if cur_p is not None:
            cand_paths.add(cur_p)
        for path in sorted(cand_paths):
            cand_uri = overlays.get(path, path.as_uri())
            try:
                src_text = self.docs[cand_uri] if cand_uri in self.docs else path.read_text(
                    encoding="utf-8"
                )
            except (OSError, UnicodeError):
                continue
            if target_name not in src_text:
                continue
            info = (
                self.cached_info(cand_uri)
                if cand_uri in self.docs
                else inspect_project(
                    self.rain_cli, self.rainc, path, buffers, dep_cache=self.dep_cache
                )
            )
            if not info or info.get("file") != str(path):
                continue
            cand_lines = src_text.split("\n")
            for ref in info.get("references", []):
                if ref.get("name") != target_name:
                    continue
                ref_file = str(pathlib.Path(ref.get("def_file", str(path))).resolve())
                if (ref_file, ref.get("def_line"), ref.get("def_col")) == (
                    target_file,
                    target_line,
                    target_col,
                ):
                    add_loc(cand_uri, cand_lines, ref["line"], ref["col"], len(ref["name"]))
        return sorted(
            out,
            key=lambda loc: (
                loc["uri"],
                loc["range"]["start"]["line"],
                loc["range"]["start"]["character"],
            ),
        )

    def build_quickfix(self, uri, lines, diag):
        ln = diag.get("line", 0)
        if ln < 1 or ln > len(lines):
            return None
        line_text = lines[ln - 1]
        code = diag.get("code", "")
        hint = diag.get("fix_hint", "") or ""
        edit = None
        title = ""
        if code == "R002" and "_ = expr" in hint and "let _ = " in line_text:
            pos = line_text.index("let _ = ")
            edit = (pos, pos + len("let _ = "), "_ = ")
            title = "Replace 'let _ = ' with '_ = '"
        elif code == "R501" and "Evented" in hint and "IoUring" in line_text:
            pos = line_text.index("IoUring")
            edit = (pos, pos + len("IoUring"), "Evented")
            title = "Replace 'IoUring' with 'Evented'"
        elif code == "R307":
            m = re.search(r"write '([A-Za-z0-9_]+)'", hint)
            if m:
                sym = m.group(1)
                qm = re.search(rf"\b[A-Z][A-Za-z0-9_]*\.{re.escape(sym)}\b", line_text)
                if qm:
                    edit = (qm.start(), qm.end(), sym)
                    title = f"Use unqualified '{sym}'"
        elif code == "R202" and "_ =" in hint:
            lead = len(line_text) - len(line_text.lstrip(" \t"))
            if not line_text[lead:].startswith("_ = "):
                edit = (lead, lead, "_ = ")
                title = "Discard Result with '_ = '"
        elif code == "R106" and "match read" in hint:
            mm = re.search(r"\bmatch\s+(?!read\b)", line_text)
            if mm:
                edit = (mm.start(), mm.end(), "match read ")
                title = "Use 'match read' to inspect without moving"
        elif code == "R503":
            for op, wrap in (("+", "+%"), ("-", "-%"), ("*", "*%")):
                if wrap not in hint:
                    continue
                col0 = max(0, diag.get("col", 1) - 1)
                idx = line_text.find(f" {op} ", max(0, col0 - 2))
                if idx < 0:
                    idx = line_text.find(f" {op} ")
                if idx >= 0:
                    edit = (idx + 1, idx + 2, wrap)
                    title = f"Use wrapping operator '{wrap}'"
                    break
        if edit is None:
            return None
        sc, ec, new_text = edit
        rng = {
            "start": {"line": ln - 1, "character": utf16_length(line_text[:sc])},
            "end": {"line": ln - 1, "character": utf16_length(line_text[:ec])},
        }
        return {
            "title": title,
            "kind": "quickfix",
            "edit": {"changes": {uri: [{"range": rng, "newText": new_text}]}},
        }

    def handle_code_action(self, uri, req_range):
        path = self.resolve_allowed_uri(uri)
        if path is None or not isinstance(req_range, dict):
            return []
        info = self.cached_info(uri)
        if not info or info.get("file") != str(path):
            return []
        try:
            lines = self.text(uri).split("\n")
        except (OSError, UnicodeError):
            return []
        start_ln = req_range.get("start", {}).get("line", 0)
        end_ln = req_range.get("end", {}).get("line", start_ln)
        actions = []
        seen = set()
        for diag in info.get("diagnostics", []):
            d_ln = diag.get("line", 0) - 1
            if not (start_ln <= d_ln <= end_ln):
                continue
            action = self.build_quickfix(uri, lines, diag)
            if action is None:
                continue
            key = (action["title"], d_ln)
            if key not in seen:
                seen.add(key)
                actions.append(action)
        return actions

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

    def complete_qualified(self, info, owner, prefix):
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

    def complete_unqualified(self, info, prefix):
        items = []
        seen = set()

        def add_item(label, detail, kind):
            key = (label, kind)
            if label.startswith(prefix) and key not in seen:
                seen.add(key)
                items.append({"label": label, "detail": detail, "kind": kind})

        if info:
            for sym in info.get("symbols", []):
                kind = COMPLETION_KIND.get(sym.get("kind", ""), 1)
                add_item(sym["name"], sym["signature"], kind)
            mods = set()
            for sym in info.get("imported_symbols", []):
                mod = sym.get("origin_module", "")
                if mod:
                    mods.add(mod)
                if sym.get("kind") in ("struct", "enum", "trait", "const"):
                    kind = COMPLETION_KIND[sym["kind"]]
                    add_item(sym["name"], f"{mod}.{sym['signature']}", kind)
            for mod in sorted(mods):
                add_item(mod, f"module {mod}", COMPLETION_KIND["module"])
        for kw in RAIN_KEYWORDS:
            add_item(kw, "keyword", COMPLETION_KIND["keyword"])
        return sorted(items, key=lambda item: item["label"])

    def handle_completion(self, uri, line, character):
        if self.resolve_allowed_uri(uri) is None:
            return []
        ctx = completion_context(self.text(uri), line, character)
        if ctx is None:
            return []
        mode, owner, prefix = ctx
        info = self.cached_info(uri)
        if mode == "qualified":
            return self.complete_qualified(info, owner, prefix) if info else []
        return self.complete_unqualified(info, prefix)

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

    def flush_dirty(self, stream, dirty_uris):
        if not dirty_uris:
            return
        to_refresh = list(dirty_uris)
        dirty_uris.clear()
        for uri in to_refresh:
            self.refresh(stream, uri)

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

    def dispatch(self, out_s, msg, dirty_uris) -> Optional[int]:
        method = msg.get("method", "")
        req_id = msg.get("id")
        raw_params = msg.get("params")
        params = raw_params if isinstance(raw_params, dict) else {}
        if method == "textDocument/didChange":
            uri = self.doc_uri(params)
            changes = params.get("contentChanges")
            if uri and isinstance(changes, list) and changes and isinstance(changes[-1], dict):
                nt = changes[-1].get("text")
                if isinstance(nt, str):
                    self.docs[uri] = nt
            if uri and uri not in dirty_uris:
                dirty_uris.append(uri)
            return None
        self.flush_dirty(out_s, dirty_uris)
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
                        "referencesProvider": True,
                        "codeActionProvider": True,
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
        elif method == "textDocument/references":
            uri = self.doc_uri(params)
            pos = self.parse_position(params)
            ctx = params.get("context")
            inc = bool(ctx.get("includeDeclaration", True)) if isinstance(ctx, dict) else True
            res = self.handle_references(uri, pos[0], pos[1], include_decl=inc) if pos else []
            write_lsp_message(out_s, {"jsonrpc": "2.0", "id": req_id, "result": res})
        elif method == "textDocument/codeAction":
            uri = self.doc_uri(params)
            res = self.handle_code_action(uri, params.get("range"))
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
        return None

    def serve_stdio(self) -> int:
        reader = LspStreamReader(sys.stdin.buffer)
        out_s = sys.stdout.buffer
        dirty_uris: List[str] = []
        burst = 0
        while True:
            timeout = self.debounce_sec if dirty_uris else None
            status, msg = reader.read_message(timeout=timeout)
            if status == "timeout":
                self.flush_dirty(out_s, dirty_uris)
                burst = 0
                continue
            if status == "eof" or msg is None:
                self.flush_dirty(out_s, dirty_uris)
                return 0
            rc = self.dispatch(out_s, msg, dirty_uris)
            if rc is not None:
                return rc
            if msg.get("method") == "textDocument/didChange":
                burst += 1
                if burst >= 64:
                    self.flush_dirty(out_s, dirty_uris)
                    burst = 0
            else:
                burst = 0


def serve_stdio() -> int:
    return RainLspServer().serve_stdio()
