import html
import pathlib
import re
from typing import Callable, Dict, List, Tuple


RAIN_KEYWORDS = frozenset({
    "module", "import", "pub", "derive", "value", "linear", "arena", "struct",
    "enum", "const", "trait", "impl", "for", "in", "extern", "fn", "test",
    "let", "var", "if", "else", "while", "break", "continue", "match",
    "return", "try", "with", "close", "defer", "when", "cown", "retry",
    "yield", "isolate", "handle", "scope", "spawn", "read", "inout", "take",
    "ok", "err", "true", "false", "and", "or", "not", "wire",
})

RAIN_TYPES = frozenset({
    "Int", "Float64", "Bool", "Unit", "Bytes", "ByteBuf", "Slice", "WireView",
    "Handle", "PoolHandle", "Arena", "FrozenArena", "Pool", "List", "Map",
    "Set", "Cown", "Result", "File", "Dir", "FileStat", "TcpListener",
    "TcpStream", "UdpSocket", "UdpPacket", "UnixListener", "UnixStream",
    "Net", "Files", "Clock", "Env", "Stdio", "Alloc", "Panic", "Ffi",
    "Entropy", "Process", "Signal", "Eq", "Hash", "Ord", "Self",
    "u8", "u16", "u32", "i8", "i16", "i32", "i64", "f32", "f64",
})

RAIN_TOK_RE = re.compile(
    r'("(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|'
    r'\b\d+(?:\.\d+)?(?:e[+-]?\d+)?\b|'
    r'\b[A-Za-z_][A-Za-z0-9_]*\b)'
)

BASH_TOK_RE = re.compile(
    r'("(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|'
    r'--?[A-Za-z0-9_-]+|'
    r'\b(?:python3|git|clang|bison|curl|sudo|brew|export)\b)'
)

CLIST_TOK_RE = re.compile(
    r'(//[^\n]*|'
    r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|'
    r'\b\d+(?:\.\d+)?(?:e[+-]?\d+)?\b|'
    r'\b[A-Za-z_][A-Za-z0-9_]*\b)'
)

LANG_KEYWORDS: Dict[str, frozenset] = {
    "rust": frozenset({
        "use", "struct", "enum", "fn", "let", "mut", "if", "else", "match",
        "return", "for", "in", "while", "loop", "pub", "impl", "trait",
        "move", "async", "await", "unsafe", "const", "type", "where", "as",
    }),
    "go": frozenset({
        "package", "import", "type", "struct", "interface", "func", "var",
        "const", "if", "else", "for", "range", "return", "defer", "go",
        "chan", "select", "case", "switch", "map", "make", "nil",
    }),
    "zig": frozenset({
        "const", "var", "fn", "struct", "enum", "union", "if", "else",
        "while", "for", "return", "try", "catch", "defer", "errdefer",
        "pub", "comptime", "or", "and", "error", "switch", "orelse",
    }),
    "c": frozenset({
        "include", "define", "struct", "enum", "typedef", "const", "static",
        "inline", "if", "else", "while", "for", "return", "void", "sizeof",
        "switch", "case", "break", "continue", "goto",
    }),
}

LANG_TYPES: Dict[str, frozenset] = {
    "rust": frozenset({
        "i8", "i16", "i32", "i64", "isize", "u8", "u16", "u32", "u64",
        "usize", "f32", "f64", "bool", "str", "String", "Vec", "Option",
        "Result", "Arc", "Mutex", "Box", "Ok", "Err", "Some", "None",
    }),
    "go": frozenset({
        "int", "int8", "int16", "int32", "int64", "uint", "uint8", "uint16",
        "uint32", "uint64", "byte", "rune", "string", "bool", "error",
        "float32", "float64",
    }),
    "zig": frozenset({
        "u8", "u16", "u32", "u64", "usize", "i8", "i16", "i32", "i64",
        "isize", "f32", "f64", "bool", "void", "anyerror",
    }),
    "c": frozenset({
        "int", "char", "long", "short", "unsigned", "signed", "double",
        "float", "size_t", "ssize_t", "uint8_t", "uint16_t", "uint32_t",
        "uint64_t", "int32_t", "int64_t", "bool",
    }),
}

INLINE_RE = re.compile(
    r'(`[^`]+`|'
    r'\[([^\]]+)\]\(([^)]+)\)|'
    r'\*\*([^*]+)\*\*|'
    r'(?<!\*)\*([^*]+)\*(?!\*))'
)


def slugify(text: str, seen: Dict[str, int]) -> str:
    plain = re.sub(r"`([^`]+)`", r"\1", text)
    plain = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", plain)
    plain = re.sub(r"[*_~]", "", plain)
    base = re.sub(r"[^a-z0-9]+", "-", plain.lower()).strip("-") or "section"
    count = seen.get(base, 0)
    seen[base] = count + 1
    return base if count == 0 else f"{base}-{count}"


def highlight_rain(code: str) -> str:
    parts: List[str] = []
    pos = 0
    for m in RAIN_TOK_RE.finditer(code):
        if m.start() > pos:
            parts.append(html.escape(code[pos:m.start()]))
        tok = m.group(0)
        esc = html.escape(tok)
        if tok[0] in ('"', "'"):
            parts.append(f'<span class="tok-str">{esc}</span>')
        elif tok[0].isdigit():
            parts.append(f'<span class="tok-num">{esc}</span>')
        elif tok in RAIN_KEYWORDS:
            parts.append(f'<span class="tok-kw">{esc}</span>')
        elif tok in RAIN_TYPES or (tok[0].isupper() and len(tok) > 1):
            parts.append(f'<span class="tok-ty">{esc}</span>')
        else:
            parts.append(esc)
        pos = m.end()
    if pos < len(code):
        parts.append(html.escape(code[pos:]))
    return "".join(parts)


def highlight_bash(code: str) -> str:
    parts: List[str] = []
    pos = 0
    for m in BASH_TOK_RE.finditer(code):
        if m.start() > pos:
            parts.append(html.escape(code[pos:m.start()]))
        tok = m.group(0)
        esc = html.escape(tok)
        if tok[0] in ('"', "'"):
            parts.append(f'<span class="tok-str">{esc}</span>')
        elif tok.startswith("-"):
            parts.append(f'<span class="tok-num">{esc}</span>')
        else:
            parts.append(f'<span class="tok-kw">{esc}</span>')
        pos = m.end()
    if pos < len(code):
        parts.append(html.escape(code[pos:]))
    return "".join(parts)


def highlight_clike(code: str, lang: str) -> str:
    kws = LANG_KEYWORDS[lang]
    tys = LANG_TYPES[lang]
    parts: List[str] = []
    pos = 0
    for m in CLIST_TOK_RE.finditer(code):
        if m.start() > pos:
            parts.append(html.escape(code[pos:m.start()]))
        tok = m.group(0)
        esc = html.escape(tok)
        if tok.startswith("//"):
            parts.append(f'<span class="tok-cmt">{esc}</span>')
        elif tok[0] in ('"', "'"):
            parts.append(f'<span class="tok-str">{esc}</span>')
        elif tok[0].isdigit():
            parts.append(f'<span class="tok-num">{esc}</span>')
        elif tok in kws:
            parts.append(f'<span class="tok-kw">{esc}</span>')
        elif tok in tys or (tok[0].isupper() and len(tok) > 1):
            parts.append(f'<span class="tok-ty">{esc}</span>')
        else:
            parts.append(esc)
        pos = m.end()
    if pos < len(code):
        parts.append(html.escape(code[pos:]))
    return "".join(parts)


def highlight_code(code: str, lang: str) -> str:
    clean = lang.strip().lower()
    if clean in ("rain", "text"):
        if clean == "rain" or ("fn " in code and "->" in code):
            return highlight_rain(code)
    if clean in ("bash", "sh", "shell"):
        return highlight_bash(code)
    if clean in ("rust", "rs"):
        return highlight_clike(code, "rust")
    if clean in ("go", "golang"):
        return highlight_clike(code, "go")
    if clean == "zig":
        return highlight_clike(code, "zig")
    if clean in ("c", "c17", "c23"):
        return highlight_clike(code, "c")
    return html.escape(code)


def render_inline(text: str, resolve_href: Callable[[str], str]) -> str:
    text = text.replace("$O(n)$", "O(n)").replace("$O(1)$", "O(1)")
    text = text.replace("$O(n \\cdot \\alpha(n))$", "O(n * alpha(n))")
    text = text.replace("$N$", "N")
    parts: List[str] = []
    pos = 0
    for m in INLINE_RE.finditer(text):
        if m.start() > pos:
            parts.append(html.escape(text[pos:m.start()]))
        tok = m.group(0)
        if tok.startswith("`"):
            parts.append(f"<code>{html.escape(tok[1:-1])}</code>")
        elif tok.startswith("["):
            label = render_inline(m.group(2), resolve_href)
            href = html.escape(resolve_href(m.group(3)), quote=True)
            parts.append(f'<a href="{href}">{label}</a>')
        elif tok.startswith("**"):
            inner = render_inline(m.group(4), resolve_href)
            parts.append(f"<strong>{inner}</strong>")
        else:
            inner = render_inline(m.group(5), resolve_href)
            parts.append(f"<em>{inner}</em>")
        pos = m.end()
    if pos < len(text):
        parts.append(html.escape(text[pos:]))
    return "".join(parts)


def split_table_row(line: str) -> List[str]:
    stripped = line.strip()
    if stripped.startswith("|"):
        stripped = stripped[1:]
    if stripped.endswith("|"):
        stripped = stripped[:-1]
    cells: List[str] = []
    buf: List[str] = []
    i = 0
    while i < len(stripped):
        if stripped[i] == "\\" and i + 1 < len(stripped) and stripped[i + 1] == "|":
            buf.append("|")
            i += 2
            continue
        if stripped[i] == "|":
            cells.append("".join(buf).strip())
            buf = []
            i += 1
            continue
        buf.append(stripped[i])
        i += 1
    cells.append("".join(buf).strip())
    return cells


def is_table_sep(line: str) -> bool:
    cells = split_table_row(line)
    if not cells:
        return False
    return all(bool(re.fullmatch(r":?-{3,}:?", c)) for c in cells)


def is_list_item(line: str) -> Tuple[str, int, str]:
    m_ul = re.match(r"^(\s*)[-*]\s+(.*)$", line)
    if m_ul:
        return ("ul", len(m_ul.group(1)), m_ul.group(2))
    m_ol = re.match(r"^(\s*)\d+\.\s+(.*)$", line)
    if m_ol:
        return ("ol", len(m_ol.group(1)), m_ol.group(2))
    return ("", 0, "")


def render_list_block(
    lines: List[str],
    start: int,
    resolve_href: Callable[[str], str],
) -> Tuple[str, int]:
    kind, base_indent, _ = is_list_item(lines[start])
    items: List[str] = []
    i = start
    n = len(lines)
    while i < n:
        cur_kind, cur_indent, cur_body = is_list_item(lines[i])
        if cur_kind == kind and cur_indent == base_indent:
            body_lines = [cur_body]
            i += 1
            sub_html = ""
            while i < n:
                nxt = lines[i]
                if not nxt.strip():
                    if i + 1 < n and is_list_item(lines[i + 1])[0] == kind:
                        i += 1
                        break
                    break
                nk, ni, _ = is_list_item(nxt)
                if nk and ni > base_indent:
                    sub, i = render_list_block(lines, i, resolve_href)
                    sub_html += sub
                    continue
                if nk and ni <= base_indent:
                    break
                if nxt.startswith(" " * (base_indent + 2)):
                    body_lines.append(nxt.strip())
                    i += 1
                    continue
                break
            joined = " ".join(body_lines)
            prefix = ""
            if joined.startswith("[x] "):
                prefix = '<span class="chk chk-done" aria-label="Done">Done</span> '
                joined = joined[4:]
            elif joined.startswith("[ ] "):
                prefix = '<span class="chk chk-open" aria-label="Deferred">Open</span> '
                joined = joined[4:]
            items.append(f"<li>{prefix}{render_inline(joined, resolve_href)}{sub_html}</li>")
            continue
        break
    return (f"<{kind}>\n" + "\n".join(items) + f"\n</{kind}>", i)


def render_markdown(
    text: str,
    resolve_href: Callable[[str], str],
    drop_first_h1: bool = False,
) -> Tuple[str, str, List[Tuple[int, str, str]]]:
    lines = text.splitlines()
    out: List[str] = []
    toc: List[Tuple[int, str, str]] = []
    seen_slugs: Dict[str, int] = {}
    title = ""
    i = 0
    n = len(lines)
    while i < n:
        line = lines[i]
        stripped = line.strip()
        if not stripped:
            i += 1
            continue
        if stripped.startswith("```"):
            lang = stripped[3:].strip()
            code_lines: List[str] = []
            i += 1
            while i < n and not lines[i].strip().startswith("```"):
                code_lines.append(lines[i])
                i += 1
            if i < n:
                i += 1
            raw = "\n".join(code_lines)
            highlighted = highlight_code(raw, lang)
            cls = f' class="lang-{html.escape(lang or "text")}"'
            out.append(f"<pre><code{cls}>{highlighted}</code></pre>")
            continue
        m_head = re.match(r"^(#{1,4})\s+(.*)$", stripped)
        if m_head:
            lvl = len(m_head.group(1))
            raw_h = m_head.group(2).strip()
            if lvl == 1 and not title:
                title = re.sub(r"[`*]", "", raw_h)
                if drop_first_h1:
                    i += 1
                    continue
            slug = slugify(raw_h, seen_slugs)
            if lvl in (2, 3):
                toc.append((lvl, slug, re.sub(r"[`*]", "", raw_h)))
            inner = render_inline(raw_h, resolve_href)
            out.append(f'<h{lvl} id="{slug}">{inner}</h{lvl}>')
            i += 1
            continue
        if re.fullmatch(r"-{3,}|\*{3,}", stripped):
            out.append("<hr>")
            i += 1
            continue
        if stripped.startswith(">"):
            q_lines: List[str] = []
            while i < n and lines[i].strip().startswith(">"):
                q_lines.append(lines[i].strip().lstrip(">").strip())
                i += 1
            q_body = "<br>".join(render_inline(q, resolve_href) for q in q_lines if q)
            out.append(f"<blockquote><p>{q_body}</p></blockquote>")
            continue
        if "|" in stripped and i + 1 < n and is_table_sep(lines[i + 1]):
            headers = split_table_row(stripped)
            i += 2
            rows: List[List[str]] = []
            while i < n and "|" in lines[i] and lines[i].strip():
                rows.append(split_table_row(lines[i]))
                i += 1
            th = "".join(f"<th>{render_inline(c, resolve_href)}</th>" for c in headers)
            body_rows: List[str] = []
            for row in rows:
                tds: List[str] = []
                for idx, col in enumerate(headers):
                    val = row[idx] if idx < len(row) else ""
                    lbl = html.escape(re.sub(r"[`*]", "", col), quote=True)
                    tds.append(f'<td data-label="{lbl}">{render_inline(val, resolve_href)}</td>')
                body_rows.append("<tr>" + "".join(tds) + "</tr>")
            tbl = (
                '<div class="table-wrap"><table><thead><tr>'
                + th
                + "</tr></thead><tbody>"
                + "".join(body_rows)
                + "</tbody></table></div>"
            )
            out.append(tbl)
            continue
        lk, _, _ = is_list_item(line)
        if lk:
            list_html, i = render_list_block(lines, i, resolve_href)
            out.append(list_html)
            continue
        p_lines: List[str] = [stripped]
        i += 1
        while i < n:
            nxt = lines[i].strip()
            if not nxt or nxt.startswith(("```", "#", ">", "---")):
                break
            if is_list_item(lines[i])[0]:
                break
            if "|" in nxt and i + 1 < n and is_table_sep(lines[i + 1]):
                break
            p_lines.append(nxt)
            i += 1
        out.append(f"<p>{render_inline(' '.join(p_lines), resolve_href)}</p>")
    return ("\n".join(out), title, toc)


def extract_rain_exports(path: pathlib.Path) -> Tuple[str, int, List[str], int]:
    text = path.read_text()
    lines = text.splitlines()
    mod = path.stem.title()
    exports: List[str] = []
    tests = 0
    for ln in lines:
        s = ln.strip()
        if s.startswith("module "):
            mod = s.split()[1]
        elif s.startswith("pub "):
            sig = s.split("{", 1)[0].strip()
            exports.append(sig)
        elif s.startswith('test "'):
            tests += 1
    return (mod, len(lines), exports, tests)
