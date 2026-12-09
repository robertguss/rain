import argparse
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

from rain_docs_assets import SITE_CSS, SITE_JS, render_home_body, render_shell
from rain_docs_md import extract_rain_exports, highlight_rain, render_markdown
from rain_docs_zed import render_zed_body


REPO_ROOT = SCRIPT_DIR.parent
GH_MAIN = "https://github.com/robertguss/rain/blob/main/"


def collect_metrics() -> Dict[str, str]:
    src_files = sorted((REPO_ROOT / "src").glob("*.[ch]"))
    src_loc = sum(len(p.read_text().splitlines()) for p in src_files)
    base = json.loads((REPO_ROOT / "formal" / "baseline.json").read_text())
    std_files = sorted((REPO_ROOT / "std").glob("*.rain"))
    wk_files = sorted((REPO_ROOT / "examples" / "workloads").glob("*.rain"))
    return {
        "src_loc": f"{src_loc / 1000:.1f}K",
        "src_files": str(len(src_files)),
        "theorems": str(len(base["theorems"])),
        "definitions": str(len(base["definitions"])),
        "std_count": str(len(std_files)),
        "workload_count": str(len(wk_files)),
    }


def load_slice(rel_path: str, start_line: int, end_line: int) -> str:
    lines = (REPO_ROOT / rel_path).read_text().splitlines()
    return "\n".join(lines[start_line - 1 : end_line])


def build_route_map() -> Dict[str, str]:
    routes: Dict[str, str] = {
        "README.md": "docs/readme.html",
        "docs/CHARTER.md": "docs/charter.html",
        "docs/REFERENCE.md": "docs/reference.html",
        "docs/ROADMAP.md": "docs/roadmap.html",
        "docs/STYLE.md": "docs/style.html",
        "docs/compare/README.md": "compare/index.html",
        "docs/compare/rust.md": "compare/rust.html",
        "docs/compare/go.md": "compare/go.html",
        "docs/compare/zig.md": "compare/zig.html",
        "docs/compare/c.md": "compare/c.html",
        "docs/decisions/000-mission-and-spike-plan.md": "research/000-mission-and-spike-plan.html",
        "spikes/README.md": "spikes/index.html",
    }
    for p in sorted((REPO_ROOT / "docs" / "research").glob("*.md")):
        routes[f"docs/research/{p.name}"] = f"research/{p.stem}.html"
    for p in sorted((REPO_ROOT / "spikes").glob("*/REPORT.md")):
        slug = p.parent.name
        routes[f"spikes/{slug}/REPORT.md"] = f"spikes/{slug}.html"
    return routes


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
    if norm in ("docs/zed.html", "zed.html"):
        return f"{rel_root}zed.html"
    if norm in routes:
        target = f"{rel_root}{routes[norm]}"
        if frag and not re.fullmatch(r"L\d+(?:-L?\d+)?", frag):
            return f"{target}#{frag}"
        return target
    if norm.rstrip("/") == "docs/research":
        return f"{rel_root}research/15-v07-pressure-test.html"
    if norm.rstrip("/") == "spikes":
        return f"{rel_root}spikes/index.html"
    if norm.rstrip("/") == "std":
        return f"{rel_root}stdlib.html"
    if norm.rstrip("/") == "examples":
        return f"{rel_root}workloads.html"
    suffix = f"#{frag}" if frag else ""
    return f"{GH_MAIN}{norm}{suffix}"


def build_sidebar_groups() -> List[Tuple[str, List[Tuple[str, str]]]]:
    research_links: List[Tuple[str, str]] = [
        ("Mission & Spike Plan", "research/000-mission-and-spike-plan.html"),
    ]
    for p in sorted((REPO_ROOT / "docs" / "research").glob("*.md"), reverse=True):
        label = p.stem.replace("-", " ").title()
        research_links.append((label, f"research/{p.stem}.html"))
    spike_links: List[Tuple[str, str]] = [("Spike Lab Overview", "spikes/index.html")]
    for p in sorted((REPO_ROOT / "spikes").glob("*/REPORT.md")):
        slug = p.parent.name
        spike_links.append((slug.replace("-", " ").title(), f"spikes/{slug}.html"))
    return [
        (
            "Core living docs",
            [
                ("Quickstart & Overview", "docs/readme.html"),
                ("Language Reference", "docs/reference.html"),
                ("Rain Charter", "docs/charter.html"),
                ("Roadmap", "docs/roadmap.html"),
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
        (
            "Comparisons",
            [
                ("Overview (Rust, Go, Zig, C)", "compare/index.html"),
                ("Rain vs. Rust", "compare/rust.html"),
                ("Rain vs. Go", "compare/go.html"),
                ("Rain vs. Zig", "compare/zig.html"),
                ("Rain vs. C (C17/C23)", "compare/c.html"),
                ("Rain vs. Zed (WIP audit)", "zed.html"),
            ],
        ),
        ("Research archive", research_links),
        ("Phase 0 spikes", spike_links),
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
    for path in sorted((REPO_ROOT / "std").glob("*.rain")):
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
        "Auto-generated directly from std/*.rain (12 pure-Rain modules)",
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
        "edge_proxy": "TLS 1.3 reverse proxy with Base64 bearer auth, Signal drain, 5,000 VOPR.",
        "http_gateway": "HTTP/1.1 API gateway, CWE-22 Dir server, UnixSocket IPC, 5,000 VOPR.",
        "telemetry_node": "Authenticated UDP/TCP telemetry node with wire(be) f64, 5,000 VOPR.",
        "resp_db": "Multi-client RESP/KV database with Robin Hood Map and WAL, 5,000 VOPR.",
        "raft_lite": "3-node Raft-lite consensus cluster with partitions & crashes, 1,000 VOPR.",
        "event_broker": "Concurrent pub/sub event broker with WAL persistence and Cowns.",
        "kv_store": "4-shard concurrent BoC key-value store with linear WAL durability.",
        "http_server": "5-thread concurrent HTTP/1.1 TCP server with zero-copy routing.",
        "sim_expect": "Focused deterministic simulator expectation harness.",
    }
    toc: List[Tuple[int, str, str]] = []
    sections: List[str] = [
        "<p>Every Rain release ships complete end-to-end systems workloads verified under "
        "ASan/UBSan, ThreadSanitizer, and parallel VOPR fault injection.</p>"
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
        prev_next=(("Standard Library", "stdlib.html"), ("Comparing Rain", "compare/index.html")),
    )
    return render_shell(
        "Capstone Workloads · Rain",
        "Real systems applications built and verified in Rain v0.7.",
        "./",
        "workloads",
        body,
        "Rain Documentation · Generated from main",
    )


def generate_site(out_dir: pathlib.Path) -> None:
    if out_dir.exists():
        shutil.rmtree(out_dir)
    (out_dir / "assets").mkdir(parents=True, exist_ok=True)
    (out_dir / "compare").mkdir(parents=True, exist_ok=True)
    (out_dir / "docs").mkdir(parents=True, exist_ok=True)
    (out_dir / "research").mkdir(parents=True, exist_ok=True)
    (out_dir / "spikes").mkdir(parents=True, exist_ok=True)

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
            "summary": "Editorial overview, verified metrics, and live code examples",
        },
        {
            "title": "Rain v0.7 vs. Zed",
            "url": "zed.html",
            "section": "Comparisons",
            "summary": "Source-verified audit of Zed (b5bc26f) and response to rain.html",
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
        "Rain · Formally Verified Native Systems Language",
        "Rain v0.7: zero-dependency C17 systems language with region memory safety, "
        "deadlock-free concurrency, parallel VOPR simulation, and Lean 4 proofs.",
        "./",
        "home",
        render_home_body(metrics, samples),
        "Rain · Zero-dependency C17 compiler and verified systems runtime",
    )
    (out_dir / "index.html").write_text(home_html)

    zed_html = render_shell(
        "Rain v0.7 and Zed: Source-Verified Comparative Response",
        "Direct code, test, and formal-proof audit of Zed (b5bc26f) and factual response "
        "to Zed's comparative review of Rain (ab0fd7c).",
        "./",
        "compare",
        f'<main class="page">{render_zed_body()}</main>',
        "Published from robertguss/rain · Direct source audit of Rain ab0fd7c and Zed b5bc26f",
    )
    (out_dir / "zed.html").write_text(zed_html)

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
        is_archive = out_rel.startswith(("research/", "spikes/"))
        is_compare = out_rel.startswith("compare/")
        active_nav = "compare" if is_compare else "reference"
        archive_msg = ""
        if is_archive:
            archive_msg = (
                "Point-in-time historical archive retained verbatim as an engineering record. "
                f'For current Rain v0.7 semantics, see <a href="{rel_root}docs/reference.html">'
                "Language Reference</a>."
            )
        idx = pos_map.get(out_rel, -1)
        prv = flat_pages[idx - 1] if idx > 0 else None
        nxt = flat_pages[idx + 1] if 0 <= idx < len(flat_pages) - 1 else None
        meta_line = (
            f'Source: <a href="{GH_MAIN}{src_rel}"><code>{src_rel}</code></a>'
            + (" · Historical archive" if is_archive else " · Living documentation")
        )
        doc_html = render_doc_layout(
            page_title,
            meta_line,
            body_md,
            toc,
            groups,
            rel_root,
            out_rel,
            archive_banner=archive_msg,
            prev_next=(prv, nxt),
            wide=(out_rel == "compare/index.html"),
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

        section_name = (
            "Comparisons"
            if is_compare
            else ("Research Archive" if is_archive else "Living Docs")
        )
        search_items.append({
            "title": page_title,
            "url": out_rel,
            "section": section_name,
            "summary": src_rel,
        })
        for lvl, slug, htxt in toc:
            if lvl == 2:
                search_items.append({
                    "title": f"{page_title}: {htxt}",
                    "url": f"{out_rel}#{slug}",
                    "section": section_name,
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
    for name in ("index.html", "zed.html", "stdlib.html", "workloads.html"):
        text = (out_dir / name).read_text()
        assert "\u2014" not in text, f"em-dash found in {name}"
        assert " \u2013 " not in text, f"spaced en-dash found in {name}"

    html_files = sorted(out_dir.rglob("*.html"))
    assert len(html_files) >= 25, f"expected >= 25 HTML files, got {len(html_files)}"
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
