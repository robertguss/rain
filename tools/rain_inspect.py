import contextlib
import hashlib
import io
import json
import os
import pathlib
import subprocess
import sys
import tempfile
from typing import Any, Dict, List, Optional, Set, Tuple

sys.dont_write_bytecode = True

RAINC_TAG_CACHE: Dict[Tuple[str, int, int], str] = {}


def rainc_cache_tag(rainc: pathlib.Path) -> str:
    st = rainc.stat()
    key = (str(rainc), st.st_mtime_ns, st.st_size)
    tag = RAINC_TAG_CACHE.get(key)
    if tag is None:
        tag = hashlib.sha256(rainc.read_bytes()).hexdigest()[:16]
        RAINC_TAG_CACHE[key] = tag
    return tag


def inspection_order(
    cli: Any,
    entry: pathlib.Path,
    buffers: Optional[Dict[pathlib.Path, str]],
    inputs: Set[pathlib.Path],
) -> Tuple[List[pathlib.Path], Dict[pathlib.Path, List[pathlib.Path]]]:
    if buffers is None:
        return cli.collect_module_order(entry, allow_missing=True)
    import rain_pkg

    manifest = rain_pkg.find_manifest_dir(entry.parent, cli.REPO_ROOT)
    locked = manifest is not None and (manifest / "rain.lock").is_file()
    manifests: Dict[pathlib.Path, Dict[str, pathlib.Path]] = {}

    def packages(directory: pathlib.Path) -> Dict[str, pathlib.Path]:
        mdir = rain_pkg.find_manifest_dir(directory, cli.REPO_ROOT)
        if mdir is None:
            return {}
        if mdir not in manifests:
            manifests[mdir], _ = rain_pkg.resolve_manifest_deps(
                mdir, cli.cache_root(), require_lock=locked and mdir != manifest
            )
        return manifests[mdir]

    root_deps = packages(entry.parent)
    order: List[pathlib.Path] = []
    edges: Dict[pathlib.Path, List[pathlib.Path]] = {}
    active: Set[pathlib.Path] = set()

    def visit(path: pathlib.Path) -> None:
        if path in active:
            raise ValueError(f"cyclic module import involving {path}")
        if path in edges:
            return
        active.add(path)
        deps = {**root_deps, **packages(path.parent)}
        edges[path] = []
        names = (
            cli.IMPORT_RE.findall(cli.strip_line_comments(buffers[path]))
            if path in buffers
            else cli.parse_imports(path)
        )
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


def inspection_error(path: pathlib.Path, message: str) -> Dict[str, Any]:
    return {
        "ok": False,
        "file": str(path),
        "module": "",
        "symbols": [],
        "references": [],
        "imported_symbols": [],
        "diagnostics": [
            {
                "line": 1,
                "col": 1,
                "end_line": 1,
                "end_col": 1,
                "code": "R901",
                "message": message,
            }
        ],
    }


def compiler_json(
    cmd: List[str], path: pathlib.Path, stats: Optional[Dict[str, int]] = None
) -> Dict[str, Any]:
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


def resolve_inspection_origins(
    info: Dict[str, Any], exports: Dict[Tuple[str, str, str], Dict[str, Any]]
) -> Dict[str, Any]:
    info["imported_symbols"] = list(exports.values())
    for ref in info.get("references", []):
        key = (ref["def_module"], ref["kind"], ref["name"])
        if symbol := exports.get(key):
            ref.update(
                def_file=symbol["origin_file"],
                def_line=symbol["origin_line"],
                def_col=symbol["origin_col"],
                signature=symbol["signature"],
                origin_module=symbol["origin_module"],
                origin_file=symbol["origin_file"],
                origin_line=symbol["origin_line"],
                origin_col=symbol["origin_col"],
            )
            if "fields" in symbol:
                ref["fields"] = symbol["fields"]
            if "variants" in symbol:
                ref["variants"] = symbol["variants"]
    return info


def load_cached_dep(
    cache_dir: pathlib.Path,
    dep_cache: Optional[Dict[str, Tuple[pathlib.Path, str, List[Dict[str, Any]]]]],
    key: str,
) -> Optional[Tuple[pathlib.Path, str, List[Dict[str, Any]]]]:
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


def store_cached_dep(
    cache_dir: pathlib.Path,
    dep_cache: Optional[Dict[str, Tuple[pathlib.Path, str, List[Dict[str, Any]]]]],
    key: str,
    tmp_iface: pathlib.Path,
    module: str,
    exp_list: List[Dict[str, Any]],
) -> Tuple[pathlib.Path, str, List[Dict[str, Any]]]:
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
    cli: Any,
    rainc: pathlib.Path,
    entry: pathlib.Path,
    buffers: Optional[Dict[pathlib.Path, str]] = None,
    forbid_comments: bool = False,
    inputs: Optional[Set[pathlib.Path]] = None,
    dep_cache: Optional[Dict[str, Tuple[pathlib.Path, str, List[Dict[str, Any]]]]] = None,
    stats: Optional[Dict[str, int]] = None,
) -> Dict[str, Any]:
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
            exports: Dict[Tuple[str, str, str], Dict[str, Any]] = {}
            interfaces: Dict[pathlib.Path, pathlib.Path] = {}
            dep_keys: Dict[pathlib.Path, str] = {}
            for i, path in enumerate(order):
                if path != entry:
                    raw_b = (
                        buffers[path].encode("utf-8")
                        if buffers is not None and path in buffers
                        else path.read_bytes()
                    )
                    src_sha = hashlib.sha256(raw_b).hexdigest()
                    key_blob = json.dumps(
                        [
                            rtag,
                            str(path),
                            src_sha,
                            [dep_keys[d] for d in edges[path]],
                            bool(forbid_comments),
                        ]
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
                        exp_list.append(
                            {
                                **sym,
                                "origin_module": info["module"],
                                "origin_file": str(path),
                                "origin_line": sym["line"],
                                "origin_col": sym["col"],
                            }
                        )
                tmp_iface = work / f"{i}.raini"
                result = compiler_json(
                    [str(rainc), "iface", "--emit-lines", *args, "-o", str(tmp_iface)],
                    path,
                    stats,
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


def filter_inspection_symbol(info: Dict[str, Any], symbol: str) -> Dict[str, Any]:
    if not info.get("ok"):
        return info
    syms = [s for s in info.get("symbols", []) if s.get("name") == symbol]
    imp_syms = [s for s in info.get("imported_symbols", []) if s.get("name") == symbol]
    impls = [
        im
        for im in info.get("impls", [])
        if im.get("target") == symbol
        or im.get("trait") == symbol
        or any(m.get("name") == symbol for m in im.get("methods", []))
    ]
    refs = [r for r in info.get("references", []) if r.get("name") == symbol]
    if not syms and not imp_syms and not impls and not refs:
        avail = sorted({str(s.get("name", "")) for s in info.get("symbols", []) if s.get("name")})
        return {
            "ok": False,
            "file": info.get("file", ""),
            "module": info.get("module", ""),
            "symbol": symbol,
            "error": f"symbol '{symbol}' not found in {info.get('module') or info.get('file')}",
            "available_symbols": avail[:40],
            "diagnostics": [],
        }
    out: Dict[str, Any] = {
        "ok": True,
        "file": info.get("file", ""),
        "module": info.get("module", ""),
        "symbol": symbol,
        "symbols": syms,
        "impls": impls,
        "references": refs,
        "imported_symbols": imp_syms,
        "diagnostics": list(info.get("diagnostics", [])),
    }
    return out
