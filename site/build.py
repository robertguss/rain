import argparse
import ast
import html
import json
import pathlib
import re
import shutil
import sys
from typing import Dict, List, Tuple

sys.dont_write_bytecode = True

SCRIPT_DIR = pathlib.Path(__file__).resolve().parent
if str(SCRIPT_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPT_DIR))

from assets import SITE_CSS, SITE_JS, render_home_body, render_shell
from md import extract_rain_exports, highlight_rain, render_markdown


REPO_ROOT = SCRIPT_DIR.parent
GH_MAIN = "https://github.com/robertguss/rain/blob/main/"


def count_tamper_checks() -> int:
    tree = ast.parse((REPO_ROOT / "formal" / "kernel_check.py").read_text(encoding="utf-8"))
    for node in ast.walk(tree):
        if isinstance(node, ast.FunctionDef) and node.name == "run_tamper_tests":
            base_cases = 0
            mut_count = 0
            for stmt in node.body:
                targets: List[ast.expr] = []
                val: ast.expr | None = None
                if isinstance(stmt, ast.Assign):
                    targets = list(stmt.targets)
                    val = stmt.value
                elif isinstance(stmt, ast.AnnAssign):
                    targets = [stmt.target]
                    val = stmt.value
                if not isinstance(val, ast.List):
                    continue
                for tgt in targets:
                    if isinstance(tgt, ast.Name) and tgt.id == "cases":
                        base_cases = len(val.elts)
                    elif isinstance(tgt, ast.Name) and tgt.id == "mutations":
                        mut_count = len(val.elts)
            return base_cases + mut_count
    return 0


def read_rain_version() -> str:
    txt = (REPO_ROOT / "cli" / "cli_version.rain").read_text(encoding="utf-8")
    m = re.search(r'^pub const RAIN_VERSION: Bytes = "([^"]+)"', txt, re.MULTILINE)
    return m.group(1) if m else "0.14.0"


def collect_metrics() -> Dict[str, str]:
    src_files = sorted((REPO_ROOT / "src").glob("*.[ch]"))
    src_loc = sum(len(p.read_text().splitlines()) for p in src_files)
    base = json.loads((REPO_ROOT / "formal" / "baseline.json").read_text())
    std_files = sorted((REPO_ROOT / "std").glob("*.rain"))
    std_names = [extract_rain_exports(p)[0] for p in std_files]
    wk_files = sorted((REPO_ROOT / "examples" / "workloads").glob("*.rain"))
    return {
        "version": read_rain_version(),
        "src_loc": f"{src_loc / 1000:.1f}K",
        "src_files": str(len(src_files)),
        "theorems": str(len(base["theorems"])),
        "definitions": str(len(base["definitions"])),
        "tamper_checks": str(count_tamper_checks()),
        "std_count": str(len(std_files)),
        "std_names": ", ".join(std_names),
        "workload_count": str(len(wk_files)),
    }


def load_slice(rel_path: str, start_line: int, end_line: int) -> str:
    lines = (REPO_ROOT / rel_path).read_text().splitlines()
    return "\n".join(lines[start_line - 1 : end_line])


def build_route_map() -> Dict[str, str]:
    return {
        "README.md": "docs/readme.html",
        "docs/AGENT_SPEC.md": "docs/agent_spec.html",
        "docs/QUICKSTART.md": "docs/quickstart.html",
        "docs/THREAT_MODEL.md": "docs/threat_model.html",
        "docs/BENCHMARKS.md": "docs/benchmarks.html",
        "docs/CHARTER.md": "docs/charter.html",
        "docs/REFERENCE.md": "docs/reference.html",
        "docs/STRATEGIC_ROADMAP.md": "docs/strategic_roadmap.html",
        "docs/ROADMAP.md": "docs/roadmap.html",
        "docs/STYLE.md": "docs/style.html",
    }


def make_resolver(
    src_rel: str,
    out_rel: str,
    routes: Dict[str, str],
) -> Tuple[str, Dict[str, str]]:
    depth = len(pathlib.PurePosixPath(out_rel).parts) - 1
    rel_root = "./" if depth == 0 else "../" * depth
    return (rel_root, routes)


def resolve_md_href(
    href: str,
    src_rel: str,
    rel_root: str,
    routes: Dict[str, str],
) -> str:
    if href.startswith(("http://", "https://", "mailto:", "#")):
        return href
    path_part, _, frag = href.partition("#")
    base_dir = pathlib.PurePosixPath(src_rel).parent
    raw_joined = pathlib.PurePosixPath(base_dir, path_part)
    parts: List[str] = []
    for part in raw_joined.parts:
        if part in ("", "."):
            continue
        if part == "..":
            if parts:
                parts.pop()
        else:
            parts.append(part)
    norm = "/".join(parts)
    if norm in routes:
        target = f"{rel_root}{routes[norm]}"
        if frag and not re.fullmatch(r"L\d+(?:-L?\d+)?", frag):
            return f"{target}#{frag}"
        return target
    if norm.rstrip("/") == "std":
        return f"{rel_root}stdlib.html"
    if norm.rstrip("/") == "examples":
        return f"{rel_root}workloads.html"
    suffix = f"#{frag}" if frag else ""
    return f"{GH_MAIN}{norm}{suffix}"


def build_sidebar_groups() -> List[Tuple[str, List[Tuple[str, str]]]]:
    return [
        (
            "Living docs",
            [
                ("Overview & CLI", "docs/readme.html"),
                ("Agent Spec (<4k tok)", "docs/agent_spec.html"),
                ("Quickstart & Limits", "docs/quickstart.html"),
                ("Threat Model", "docs/threat_model.html"),
                ("Benchmarks", "docs/benchmarks.html"),
                ("Language Reference", "docs/reference.html"),
                ("Rain Charter", "docs/charter.html"),
                ("Strategic Roadmap", "docs/strategic_roadmap.html"),
                ("Remediation History", "docs/roadmap.html"),
                ("Rain TigerStyle", "docs/style.html"),
            ],
        ),
        (
            "Code indexes",
            [
                ("Standard Library", "stdlib.html"),
                ("Capstone Workloads", "workloads.html"),
            ],
        ),
    ]


def render_sidebar(
    groups: List[Tuple[str, List[Tuple[str, str]]]],
    rel_root: str,
    current_out: str,
) -> str:
    blocks: List[str] = []
    for gtitle, links in groups:
        items: List[str] = []
        for label, target in links:
            cur = ' aria-current="page"' if target == current_out else ""
            items.append(f'<li><a href="{rel_root}{target}"{cur}>{html.escape(label)}</a></li>')
        blocks.append(
            f'<div class="side-group"><p class="side-title">{html.escape(gtitle)}</p>'
            f'<ul class="side-list">{"".join(items)}</ul></div>'
        )
    return '<aside id="docs-sidebar" class="sidebar">' + "".join(blocks) + "</aside>"


def render_toc(toc: List[Tuple[int, str, str]]) -> str:
    if not toc:
        return '<aside class="toc-rail" aria-label="On this page"></aside>'
    items: List[str] = []
    for lvl, slug, label in toc:
        cls = ' class="toc-h3"' if lvl == 3 else ""
        items.append(f'<li{cls}><a href="#{slug}">{html.escape(label)}</a></li>')
    return (
        '<aside class="toc-rail" aria-label="On this page">'
        '<p class="side-title">On this page</p>'
        f'<ul>{"".join(items)}</ul></aside>'
    )


def render_doc_layout(
    title: str,
    meta_line: str,
    article_html: str,
    toc: List[Tuple[int, str, str]],
    groups: List[Tuple[str, List[Tuple[str, str]]]],
    rel_root: str,
    current_out: str,
    archive_banner: str = "",
    prev_next: Tuple[Tuple[str, str] | None, Tuple[str, str] | None] = (None, None),
    wide: bool = False,
) -> str:
    pager_parts: List[str] = []
    prv, nxt = prev_next
    if prv:
        pager_parts.append(f'<a href="{rel_root}{prv[1]}">Previous: {html.escape(prv[0])}</a>')
    else:
        pager_parts.append("<span></span>")
    if nxt:
        pager_parts.append(f'<a href="{rel_root}{nxt[1]}">Next: {html.escape(nxt[0])}</a>')
    pager = f'<nav class="pager" aria-label="Pagination">{"".join(pager_parts)}</nav>'
    banner = f'<div class="archive-note">{archive_banner}</div>' if archive_banner else ""
    shell_cls = "docs-shell docs-shell-wide" if wide else "docs-shell"
    toc_html = "" if wide else render_toc(toc)
    return (
        f'<div class="{shell_cls}">'
        '<div class="mobile-drawer-bar">'
        '<button type="button" id="drawer-toggle" class="drawer-toggle" '
        'aria-expanded="false" aria-controls="docs-sidebar">Documentation menu</button>'
        "</div>"
        + render_sidebar(groups, rel_root, current_out)
        + '<article class="doc-article">'
        f"<h1>{html.escape(title)}</h1>"
        f'<div class="doc-meta-line">{meta_line}</div>'
        + banner
        + article_html
        + pager
        + "</article>"
        + toc_html
        + "</div>"
    )


def build_stdlib_page(
    groups: List[Tuple[str, List[Tuple[str, str]]]],
    search_items: List[Dict[str, str]],
) -> str:
    toc: List[Tuple[int, str, str]] = []
    sections: List[str] = [
        "<p>Every standard library module in Rain is written in pure, zero-comment Rain "
        "and extracted directly from <code>std/*.rain</code> at build time.</p>"
    ]
    std_paths = sorted((REPO_ROOT / "std").glob("*.rain"))
    for path in std_paths:
        mod, loc, exports, tests = extract_rain_exports(path)
        slug = f"std-{path.stem}"
        toc.append((2, slug, f"std.{mod}"))
        search_items.append({
            "title": f"std.{mod}",
            "url": f"stdlib.html#{slug}",
            "section": "Standard Library",
            "summary": f"{loc} LOC · {len(exports)} public declarations · {tests} tests",
        })
        for sig in exports:
            m = re.match(r"^pub\s+(?:value\s+|linear\s+)?(?:fn|struct|enum|const)\s+(\w+)", sig)
            if m:
                search_items.append({
                    "title": f"{mod}.{m.group(1)}",
                    "url": f"stdlib.html#{slug}",
                    "section": f"std.{mod}",
                    "summary": sig[:96],
                })
        sigs = "".join(f"<li><code>{html.escape(s)}</code></li>" for s in exports)
        gh = f"{GH_MAIN}std/{path.name}"
        sections.append(
            f'<div class="mod-block" id="{slug}"><div class="mod-head">'
            f'<h3><code>import std.{html.escape(mod)}</code></h3>'
            f'<span class="mod-meta">{loc} LOC · {len(exports)} exports · {tests} inline tests · '
            f'<a href="{gh}">std/{path.name}</a></span></div>'
            f'<ul class="sig-list">{sigs}</ul></div>'
        )
    body = render_doc_layout(
        "Standard Library",
        f"Auto-generated directly from std/*.rain ({len(std_paths)} pure-Rain modules)",
        "".join(sections),
        toc,
        groups,
        "./",
        "stdlib.html",
        prev_next=(
            ("Rain TigerStyle", "docs/style.html"),
            ("Capstone Workloads", "workloads.html"),
        ),
    )
    return render_shell(
        "Standard Library · Rain",
        "Pure-Rain standard library modules and public signatures extracted from std/*.rain.",
        "./",
        "stdlib",
        body,
        "Rain Documentation · Generated from main",
    )


def build_workloads_page(
    groups: List[Tuple[str, List[Tuple[str, str]]]],
    search_items: List[Dict[str, str]],
) -> str:
    notes = {
        "edge_proxy": "TLS 1.3 reverse proxy (native TLS, plaintext transport in sim mode).",
        "http_gateway": "HTTP/1.1 API gateway, CWE-22 Dir server, UnixSocket IPC.",
        "telemetry_node": "Authenticated UDP/TCP telemetry node with wire(be) f64.",
        "resp_db": "Multi-client RESP/KV database with Robin Hood Map and WAL.",
        "raft_lite": "3-node Raft-lite consensus cluster with partitions and crashes.",
        "event_broker": "Concurrent pub/sub event broker with WAL persistence and Cowns.",
        "kv_store": "4-shard concurrent BoC key-value store with linear WAL durability.",
        "http_server": "5-thread concurrent HTTP/1.1 TCP server with zero-copy routing.",
        "sim_expect": "Focused deterministic simulator expectation harness.",
    }
    toc: List[Tuple[int, str, str]] = []
    sections: List[str] = [
        "<p>Systems workloads in <code>examples/workloads/</code> exercised under "
        "ASan/UBSan, ThreadSanitizer, and deterministic simulation.</p>"
    ]
    for path in sorted((REPO_ROOT / "examples" / "workloads").glob("*.rain")):
        mod, loc, _, tests = extract_rain_exports(path)
        slug = f"wl-{path.stem}"
        desc = notes.get(path.stem, "Native Rain systems workload.")
        toc.append((2, slug, path.stem))
        search_items.append({
            "title": path.stem,
            "url": f"workloads.html#{slug}",
            "section": "Capstone Workloads",
            "summary": f"{loc} LOC · {desc}",
        })
        preview = "\n".join(path.read_text().splitlines()[:28])
        gh = f"{GH_MAIN}examples/workloads/{path.name}"
        sections.append(
            f'<div class="mod-block" id="{slug}"><div class="mod-head">'
            f"<h3>{html.escape(path.stem)} (<code>module {html.escape(mod)}</code>)</h3>"
            f'<span class="mod-meta">{loc} LOC · {tests} inline tests · '
            f'<a href="{gh}">examples/workloads/{path.name}</a></span></div>'
            f"<p>{html.escape(desc)}</p>"
            f'<pre><code class="lang-rain">{highlight_rain(preview)}</code></pre></div>'
        )
    body = render_doc_layout(
        "Capstone Workloads",
        "Auto-generated from examples/workloads/*.rain",
        "".join(sections),
        toc,
        groups,
        "./",
        "workloads.html",
        prev_next=(("Standard Library", "stdlib.html"), None),
    )
    return render_shell(
        "Capstone Workloads · Rain",
        "Systems workloads exercised in Rain (pre-1.0).",
        "./",
        "workloads",
        body,
        "Rain Documentation · Generated from main",
    )


def generate_site(out_dir: pathlib.Path) -> None:
    if out_dir.exists():
        shutil.rmtree(out_dir)
    (out_dir / "assets").mkdir(parents=True, exist_ok=True)
    (out_dir / "docs").mkdir(parents=True, exist_ok=True)

    (out_dir / ".nojekyll").write_text("")
    (out_dir / "assets" / "site.css").write_text(SITE_CSS + "\n")
    (out_dir / "assets" / "site.js").write_text(SITE_JS + "\n")

    routes = build_route_map()
    groups = build_sidebar_groups()
    metrics = collect_metrics()
    search_items: List[Dict[str, str]] = [
        {
            "title": "Rain Home",
            "url": "index.html",
            "section": "Overview",
            "summary": "Overview, current repository metrics, and live code examples",
        },
    ]

    samples = [
        (
            "tab-fibers",
            "Scoped M:N fibers",
            "examples/v07a_mn_fibers.rain",
            "Linear TcpStream transfer and zero-spin Cown barrier under guarded M:N fibers.",
            highlight_rain(load_slice("examples/v07a_mn_fibers.rain", 55, 80)),
        ),
        (
            "tab-wire",
            "Zero-copy wire(be)",
            "examples/v03a_generics_wire.rain",
            "Alignment-1 explicit-endian structs and monomorphized generic types.",
            highlight_rain(load_slice("examples/v03a_generics_wire.rain", 10, 44)),
        ),
        (
            "tab-isolate",
            "Fault-contained isolate",
            "examples/v03c_isolate.rain",
            "Zero-GC trap unwinding with deterministic LIFO defer cleanup under ASan/UBSan.",
            highlight_rain(load_slice("examples/v03c_isolate.rain", 49, 78)),
        ),
    ]
    home_html = render_shell(
        "Rain · Experimental Pre-1.0 Systems Language",
        "Rain (pre-1.0): C17 compiler and runtime with region memory safety, "
        "scoped concurrency, deterministic simulation, and mechanized Lean 4 models.",
        "./",
        "home",
        render_home_body(metrics, samples),
        "Rain · Experimental pre-1.0 C17 compiler and systems runtime",
    )
    (out_dir / "index.html").write_text(home_html)

    (out_dir / "stdlib.html").write_text(build_stdlib_page(groups, search_items))
    (out_dir / "workloads.html").write_text(build_workloads_page(groups, search_items))

    flat_pages: List[Tuple[str, str]] = []
    for _, items in groups:
        flat_pages.extend(items)
    pos_map = {out_rel: idx for idx, (_, out_rel) in enumerate(flat_pages)}

    for src_rel, out_rel in sorted(routes.items()):
        rel_root, rmap = make_resolver(src_rel, out_rel, routes)
        raw = (REPO_ROOT / src_rel).read_text()

        def _res(h: str, sr: str = src_rel, rr: str = rel_root) -> str:
            return resolve_md_href(h, sr, rr, rmap)

        body_md, title, toc = render_markdown(raw, _res, drop_first_h1=True)
        page_title = title or pathlib.PurePosixPath(src_rel).stem
        idx = pos_map.get(out_rel, -1)
        prv = flat_pages[idx - 1] if idx > 0 else None
        nxt = flat_pages[idx + 1] if 0 <= idx < len(flat_pages) - 1 else None
        meta_line = (
            f'Source: <a href="{GH_MAIN}{src_rel}"><code>{src_rel}</code></a>'
            " · Living documentation"
        )
        doc_html = render_doc_layout(
            page_title,
            meta_line,
            body_md,
            toc,
            groups,
            rel_root,
            out_rel,
            prev_next=(prv, nxt),
        )
        active_nav = (
            "agent_spec"
            if out_rel == "docs/agent_spec.html"
            else "benchmarks"
            if out_rel == "docs/benchmarks.html"
            else "roadmap"
            if out_rel in ("docs/strategic_roadmap.html", "docs/roadmap.html")
            else "reference"
        )
        full = render_shell(
            f"{page_title} · Rain",
            f"Rain documentation rendered directly from {src_rel}.",
            rel_root,
            active_nav,
            doc_html,
            "Rain Documentation · Generated from main",
        )
        out_path = out_dir / out_rel
        out_path.parent.mkdir(parents=True, exist_ok=True)
        out_path.write_text(full)

        search_items.append({
            "title": page_title,
            "url": out_rel,
            "section": "Living Docs",
            "summary": src_rel,
        })
        for lvl, slug, htxt in toc:
            if lvl == 2:
                search_items.append({
                    "title": f"{page_title}: {htxt}",
                    "url": f"{out_rel}#{slug}",
                    "section": "Living Docs",
                    "summary": htxt,
                })

    (out_dir / "search-index.json").write_text(json.dumps(search_items, indent=2))


def verify_site(out_dir: pathlib.Path) -> None:
    css = (out_dir / "assets" / "site.css").read_text()
    js = (out_dir / "assets" / "site.js").read_text()
    assert "/*" not in css, "CSS comment found in site.css"
    assert "transition: all" not in css, "transition: all found in site.css"
    assert "prefers-reduced-motion" in css, "missing prefers-reduced-motion query"
    assert "/*" not in js, "JS comment found in site.js"
    for name in ("index.html", "stdlib.html", "workloads.html"):
        text = (out_dir / name).read_text()
        assert "\u2014" not in text, f"em-dash found in {name}"
        assert " \u2013 " not in text, f"spaced en-dash found in {name}"

    html_files = sorted(out_dir.rglob("*.html"))
    assert len(html_files) >= 8, f"expected >= 8 HTML files, got {len(html_files)}"
    ids_by_file: Dict[pathlib.Path, set] = {}
    for p in html_files:
        txt = p.read_text()
        assert "<!--" not in txt, f"HTML comment found in {p}"
        ids_by_file[p.resolve()] = set(re.findall(r'\bid="([^"]+)"', txt))

    broken: List[str] = []
    for p in html_files:
        txt = p.read_text()
        for href in re.findall(r'\bhref="([^"]+)"', txt):
            if href.startswith(("http://", "https://", "mailto:")):
                continue
            path_part, _, frag = href.partition("#")
            target = p.resolve() if not path_part else (p.parent / path_part).resolve()
            if not target.is_file():
                broken.append(f"{p.relative_to(out_dir)} -> missing {href}")
                continue
            if frag and target in ids_by_file and frag not in ids_by_file[target]:
                broken.append(f"{p.relative_to(out_dir)} -> missing anchor {href}")
    if broken:
        raise AssertionError("Broken links found:\n" + "\n".join(broken[:20]))
    idx_data = json.loads((out_dir / "search-index.json").read_text())
    assert len(idx_data) >= 40, f"search index unexpectedly small: {len(idx_data)}"
    print(
        f"PASS [rain_docs] built & verified {len(html_files)} pages, "
        f"{len(idx_data)} search items"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Build Rain static documentation site")
    parser.add_argument("--out", default="/tmp/rain-site", help="Output directory")
    parser.add_argument("--check", action="store_true", help="Verify generated HTML and links")
    args = parser.parse_args()
    out_dir = pathlib.Path(args.out).resolve()
    try:
        out_dir.relative_to(REPO_ROOT.resolve())
        print("FAIL: --out must be outside the repository root", file=sys.stderr)
        return 2
    except ValueError:
        pass
    generate_site(out_dir)
    if args.check:
        verify_site(out_dir)
    else:
        print(f"BUILT {out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
