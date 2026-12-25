import json
import pathlib
import sys
import tomllib
from typing import Any, Dict, List, Tuple

sys.dont_write_bytecode = True

SECTIONS: List[Tuple[str, str, str]] = [
    ("struct", "structs", "Structs"),
    ("enum", "enums", "Enums"),
    ("trait", "traits", "Traits"),
    ("const", "consts", "Constants"),
    ("function", "functions", "Functions"),
]


def default_doc_target() -> pathlib.Path | None:
    cwd = pathlib.Path.cwd()
    manifest = cwd / "rain.toml"
    if not manifest.is_file():
        return None
    src_rel = "src"
    try:
        meta = tomllib.loads(manifest.read_text(encoding="utf-8"))
        pkg = meta.get("package", {})
        if isinstance(pkg, dict) and isinstance(pkg.get("src_dir"), str) and pkg["src_dir"]:
            src_rel = pkg["src_dir"]
    except (OSError, tomllib.TOMLDecodeError):
        pass
    cand = cwd / src_rel
    if cand.is_dir():
        return cand
    return None


def collect_rain_files(target: pathlib.Path) -> List[pathlib.Path]:
    if target.is_file():
        return [target]
    if not target.is_dir():
        return []
    found: List[pathlib.Path] = []
    for p in sorted(target.rglob("*.rain")):
        rel = p.relative_to(target)
        if any(part.startswith(".") for part in rel.parts):
            continue
        if p.is_file():
            found.append(p)
    return found


def build_module_doc(
    cli: Any, rainc: pathlib.Path, src_path: pathlib.Path, forbid_comments: bool
) -> Tuple[Dict[str, Any] | None, List[Dict[str, Any]]]:
    from rain_inspect import inspect_project

    info = inspect_project(cli, rainc, src_path, forbid_comments=forbid_comments)
    if not info.get("ok"):
        return None, list(info.get("diagnostics", []))
    grouped: Dict[str, List[Dict[str, Any]]] = {key: [] for _, key, _ in SECTIONS}
    kind_to_key = {kind: key for kind, key, _ in SECTIONS}
    for sym in info.get("symbols", []):
        if not sym.get("exported"):
            continue
        bucket = kind_to_key.get(sym.get("kind", ""))
        if bucket is None:
            continue
        entry: Dict[str, Any] = {
            "name": sym["name"],
            "kind": sym["kind"],
            "line": sym["line"],
            "signature": sym["signature"],
            "effects": list(sym.get("effects", [])),
            "extern": bool(sym.get("extern", False)),
            "c_export": bool(sym.get("c_export", False)),
        }
        if "fields" in sym:
            entry["fields"] = list(sym["fields"])
        if "variants" in sym:
            entry["variants"] = list(sym["variants"])
        if "methods" in sym:
            entry["methods"] = list(sym["methods"])
        if "value" in sym:
            entry["value"] = sym["value"]
        grouped[bucket].append(entry)
    for bucket in grouped.values():
        bucket.sort(key=lambda item: (item["line"], item["name"]))
    impls_out: List[Dict[str, Any]] = []
    for im in info.get("impls", []):
        if not im.get("exported", False):
            continue
        impls_out.append({
            "trait": im.get("trait", ""),
            "target": im.get("target", ""),
            "derived": bool(im.get("derived", False)),
            "methods": list(im.get("methods", [])),
        })
    impls_out.sort(key=lambda item: (item["target"], item["trait"]))
    doc = {
        "module": info.get("module") or src_path.stem,
        "file": str(src_path),
        "structs": grouped["structs"],
        "enums": grouped["enums"],
        "traits": grouped["traits"],
        "consts": grouped["consts"],
        "functions": grouped["functions"],
        "impls": impls_out,
    }
    return doc, []


def render_module_markdown(doc: Dict[str, Any]) -> str:
    lines: List[str] = [f"# Module `{doc['module']}`", "", f"Source: `{doc['file']}`", ""]
    any_section = False
    for _, key, heading in SECTIONS:
        items = doc[key]
        if not items:
            continue
        any_section = True
        lines.append(f"## {heading}")
        lines.append("")
        for item in items:
            effs = item["effects"]
            eff_text = f" — effects: `{', '.join(effs)}`" if effs else ""
            val_text = f" = `{item['value']}`" if "value" in item else ""
            lines.append(f"- `{item['signature']}`{val_text} (line {item['line']}){eff_text}")
            for field in item.get("fields", []):
                lines.append(f"  - `{field['name']}: {field['type']}`")
            for var in item.get("variants", []):
                payload = var.get("payload", [])
                vsig = f"{var['name']}({', '.join(payload)})" if payload else var["name"]
                lines.append(f"  - `{vsig}`")
            for meth in item.get("methods", []):
                lines.append(f"  - `{meth['signature']}`")
        lines.append("")
    if doc.get("impls"):
        any_section = True
        lines.append("## Implementations")
        lines.append("")
        for im in doc["impls"]:
            tag = " (derived)" if im.get("derived") else ""
            lines.append(f"- `impl {im['trait']} for {im['target']}`{tag}")
            for meth in im.get("methods", []):
                lines.append(f"  - `{meth['signature']}`")
        lines.append("")
    if not any_section:
        lines.append("_No public symbols exported._")
        lines.append("")
    return "\n".join(lines)


def render_index_markdown(entries: List[Tuple[Dict[str, Any], str]]) -> str:
    lines = [
        "# Rain API Reference",
        "",
        "| Module | Structs | Enums | Traits | Consts | Functions |",
        "| --- | ---: | ---: | ---: | ---: | ---: |",
    ]
    for doc, rel_md in entries:
        lines.append(
            f"| [`{doc['module']}`]({rel_md}) "
            f"| {len(doc['structs'])} "
            f"| {len(doc['enums'])} "
            f"| {len(doc['traits'])} "
            f"| {len(doc['consts'])} "
            f"| {len(doc['functions'])} |"
        )
    lines.append("")
    return "\n".join(lines)


def filter_module_doc_symbol(doc: Dict[str, Any], symbol: str) -> Tuple[Dict[str, Any], bool]:
    out: Dict[str, Any] = {
        "module": doc["module"],
        "file": doc["file"],
    }
    found = False
    for _, key, _ in SECTIONS:
        matched = [item for item in doc.get(key, []) if item.get("name") == symbol]
        out[key] = matched
        if matched:
            found = True
    impls = [
        im
        for im in doc.get("impls", [])
        if im.get("target") == symbol
        or im.get("trait") == symbol
        or any(m.get("name") == symbol for m in im.get("methods", []))
    ]
    out["impls"] = impls
    if impls:
        found = True
    return out, found


def available_doc_symbols(modules: List[Dict[str, Any]]) -> List[str]:
    names = []
    for doc in modules:
        for _, key, _ in SECTIONS:
            for item in doc.get(key, []):
                if item.get("name"):
                    names.append(str(item["name"]))
    return sorted(set(names))


def parse_args(
    args: List[str],
) -> Tuple[bool, pathlib.Path | None, bool, str | None, List[str]]:
    as_json = False
    out_dir: pathlib.Path | None = None
    forbid_comments = False
    symbol: str | None = None
    targets: List[str] = []
    i = 0
    while i < len(args):
        if args[i] == "--json":
            as_json = True
            i += 1
        elif args[i] == "--forbid-comments":
            forbid_comments = True
            i += 1
        elif args[i] == "--out":
            if i + 1 >= len(args) or not args[i + 1]:
                raise ValueError("--out requires a directory path")
            out_dir = pathlib.Path(args[i + 1])
            i += 2
        elif args[i] == "--symbol":
            if i + 1 >= len(args) or not args[i + 1]:
                raise ValueError("--symbol requires a non-empty symbol name")
            symbol = args[i + 1]
            i += 2
        elif args[i].startswith("--symbol="):
            symbol = args[i].split("=", 1)[1]
            if not symbol:
                raise ValueError("--symbol requires a non-empty symbol name")
            i += 1
        elif args[i].startswith("--"):
            raise ValueError(f"unknown option '{args[i]}'")
        else:
            targets.append(args[i])
            i += 1
    return as_json, out_dir, forbid_comments, symbol, targets


def resolve_doc_target(rain: Any, raw: str) -> pathlib.Path | None:
    direct = pathlib.Path(raw)
    if direct.exists():
        return direct
    if raw == "std":
        return rain.STD_DIR
    import rain_pkg

    cwd = pathlib.Path.cwd()
    mdir = rain_pkg.find_manifest_dir(cwd, rain.REPO_ROOT)
    deps: Dict[str, pathlib.Path] = {}
    project_src: pathlib.Path | None = None
    if mdir is not None:
        deps, _ = rain_pkg.resolve_manifest_deps(mdir, rain.cache_root(), verify_lock=True)
        project_src = rain.project_src_dir(mdir)
    if raw in deps:
        return deps[raw]
    cand = rain.resolve_module_path(cwd, raw, deps, project_src=project_src)
    if cand.is_file():
        return cand
    return None


def doc_fail(as_json: bool, message: str, rc: int, **extra: Any) -> int:
    if as_json:
        payload: Dict[str, Any] = {"ok": False, "error": message, "diagnostics": []}
        payload.update(extra)
        print(json.dumps(payload))
    else:
        print(message, file=sys.stderr)
    return rc


def main(args: List[str]) -> int:
    import rain

    want_json = "--json" in args
    try:
        as_json, out_dir, forbid_comments, symbol, targets = parse_args(args)
    except ValueError as exc:
        return doc_fail(want_json, f"rain doc error: {exc}", 2)
    if not targets:
        auto = default_doc_target()
        if auto is None:
            return doc_fail(
                as_json,
                "usage: rain doc [--json] [--symbol NAME] [--out DIR] "
                "[--forbid-comments] FILE_OR_DIR_OR_MODULE",
                2,
            )
        target = auto
    elif len(targets) == 1:
        resolved = resolve_doc_target(rain, targets[0])
        if resolved is None:
            return doc_fail(as_json, f"no .rain files or module found for '{targets[0]}'", 1)
        target = resolved
    else:
        return doc_fail(as_json, "rain doc accepts a single FILE_OR_DIR_OR_MODULE target", 2)

    files = collect_rain_files(target)
    if not files:
        return doc_fail(as_json, f"no .rain files found at {target}", 1)

    root = rain.cache_root()
    rainc = rain.ensure_rainc(root, sanitize=False)
    modules: List[Dict[str, Any]] = []
    for src_path in files:
        doc, diags = build_module_doc(rain, rainc, src_path, forbid_comments)
        if doc is None:
            if as_json:
                print(
                    json.dumps(
                        {
                            "ok": False,
                            "file": str(src_path),
                            "error": "documentation inspection failed",
                            "diagnostics": diags,
                        }
                    )
                )
            else:
                for d in diags:
                    line = d.get("line", 1)
                    col = d.get("col", 1)
                    code = d.get("code", "R901")
                    msg = d.get("message", "inspection failed")
                    print(f"{src_path}:{line}:{col}: {code}: {msg}", file=sys.stderr)
            return 1
        modules.append(doc)

    if symbol is not None:
        filtered: List[Dict[str, Any]] = []
        for doc in modules:
            fdoc, matched = filter_module_doc_symbol(doc, symbol)
            if matched:
                filtered.append(fdoc)
        if not filtered:
            return doc_fail(
                as_json,
                f"symbol '{symbol}' not found in {target}",
                1,
                symbol=symbol,
                available_symbols=available_doc_symbols(modules)[:40],
            )
        modules = filtered

    if out_dir is not None:
        out_dir.mkdir(parents=True, exist_ok=True)
        if as_json:
            payload = {"ok": True, "modules": modules}
            text = json.dumps(payload, indent=2) + "\n"
            (out_dir / "api.json").write_text(text, encoding="utf-8")
            print(json.dumps({"ok": True, "output": str(out_dir / "api.json")}))
            return 0
        index_entries: List[Tuple[Dict[str, Any], str]] = []
        base_dir = target if target.is_dir() else target.parent
        for doc, src_path in zip(modules, files):
            rel_md = src_path.relative_to(base_dir).with_suffix(".md")
            dest = out_dir / rel_md
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(render_module_markdown(doc), encoding="utf-8")
            index_entries.append((doc, rel_md.as_posix()))
        (out_dir / "INDEX.md").write_text(render_index_markdown(index_entries), encoding="utf-8")
        print(f"DOCS {out_dir}")
        return 0

    if as_json:
        out_obj: Dict[str, Any] = {"ok": True, "modules": modules}
        if symbol is not None:
            out_obj["symbol"] = symbol
        print(json.dumps(out_obj, indent=2))
        return 0

    rendered = "\n---\n\n".join(render_module_markdown(doc).rstrip() for doc in modules) + "\n"
    sys.stdout.write(rendered)
    return 0
