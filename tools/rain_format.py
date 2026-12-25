import pathlib
import sys
from typing import List, Optional, Tuple


KEYWORDS = {
    "module", "import", "pub", "export", "value", "linear", "arena", "struct", "enum", "const",
    "trait", "impl", "for", "in", "derive", "extern", "fn", "test", "let", "var", "if",
    "else", "while", "break", "continue", "match", "return", "try", "with", "close",
    "defer", "errdefer", "when", "cown", "retry", "yield", "isolate", "handle", "scope", "spawn",
    "read", "inout", "take", "ok", "err", "true", "false", "and", "or", "not",
}
BIN_OPS = {
    "->", "=>", "==", "!=", "<=", ">=", "+%", "-%", "*%",
    "+=", "-=", "+%=", "-%=", "<<", ">>", "..",
    "=", "<", ">", "+", "*", "/", "%", "&", "|", "^", "and", "or",
}
UNARY_PREV = {
    "", "(", "[", ",", ":", ";", "=", "==", "!=", "<=", ">=", "=>", "+%", "-%", "*%",
    "+=", "-=", "+%=", "-%=", "<<", ">>", "..",
    "<", ">", "+", "-", "*", "/", "%", "&", "|", "^", "~",
    "return", "yield", "try", "else", "and", "or", "not", "{",
}
TOP_STARTERS = {
    "module", "import", "pub", "export", "value", "linear", "arena", "struct", "enum", "const",
    "trait", "impl", "derive", "extern", "fn", "test",
}


def tokenize_rain(src: str, forbid_comments: bool = False) -> List[Tuple[str, str]]:
    tokens: List[Tuple[str, str]] = []
    i = 0
    n = len(src)
    while i < n:
        c = src[i]
        if c in (" ", "\t", "\r"):
            i += 1
            continue
        if c == "\n":
            if tokens and tokens[-1][0] != "NL":
                tokens.append(("NL", "\n"))
            i += 1
            continue
        if c == "#":
            raise ValueError("Rain forbids '#' comments")
        if c == "/" and i + 1 < n and src[i + 1] == "/":
            if forbid_comments:
                raise ValueError("comments are forbidden under --forbid-comments")
            j = i
            while j < n and src[j] != "\n":
                j += 1
            raw_c = src[i + 2 : j].strip()
            norm_c = ("// " + raw_c) if raw_c else "//"
            tokens.append(("COMMENT", norm_c))
            i = j
            continue
        if c == "/" and i + 1 < n and src[i + 1] == "*":
            raise ValueError("Rain forbids '/*' block comments")
        if c == "-" and i + 1 < n and src[i + 1] == "-":
            raise ValueError("Rain forbids '--' comments")
        if c == "'":
            j = i + 1
            if j < n and src[j] == "\\":
                j += 2
            elif j < n:
                j += 1
            if j >= n or src[j] != "'":
                raise ValueError("unterminated char literal")
            j += 1
            tokens.append(("CHAR", src[i:j]))
            i = j
            continue
        if c == '"':
            j = i + 1
            while j < n:
                if src[j] == "\\" and j + 1 < n:
                    j += 2
                    continue
                if src[j] == '"':
                    j += 1
                    break
                j += 1
            else:
                raise ValueError("unterminated string literal")
            tokens.append(("STR", src[i:j]))
            i = j
            continue
        if c.isdigit():
            if c == "0" and i + 1 < n and src[i + 1] in ("x", "X"):
                j = i + 2
                while j < n and src[j] in "0123456789abcdefABCDEF":
                    j += 1
                tokens.append(("INT", src[i:j]))
                i = j
                continue
            j = i + 1
            while j < n and src[j].isdigit():
                j += 1
            is_flt = False
            if j + 1 < n and src[j] == "." and src[j + 1].isdigit():
                is_flt = True
                j += 1
                while j < n and src[j].isdigit():
                    j += 1
            if j < n and src[j] in ("e", "E"):
                is_flt = True
                j += 1
                if j < n and src[j] in ("+", "-"):
                    j += 1
                while j < n and src[j].isdigit():
                    j += 1
            tokens.append(("FLOAT" if is_flt else "INT", src[i:j]))
            i = j
            continue
        if c.isalpha() or c == "_":
            j = i + 1
            while j < n and (src[j].isalnum() or src[j] == "_"):
                j += 1
            word = src[i:j]
            kind = "KW" if word in KEYWORDS else ("UPPER" if word[0].isupper() else "LOWER")
            tokens.append((kind, word))
            i = j
            continue
        three = src[i : i + 3]
        if three in ("+%=", "-%="):
            tokens.append(("OP", three))
            i += 3
            continue
        two = src[i : i + 2]
        two_ops = (
            "->", "=>", "==", "!=", "<=", ">=", "+%", "-%", "*%", "+=", "-=", "<<", ">>", ".."
        )
        if two in two_ops:
            tokens.append(("OP", two))
            i += 2
            continue
        if c in "{}()[],:;.=<>+-*/%&|^~":
            tokens.append(("PUNCT", c))
            i += 1
            continue
        raise ValueError(f"illegal character {c!r}")
    if tokens and tokens[-1][0] == "NL":
        tokens.pop()
    return tokens


def render_inline(toks: List[Tuple[str, str]]) -> str:
    out: List[str] = []
    prev_prev_val = ""
    prev_val = ""
    prev_kind = ""
    in_clos_params = False
    clos_open_just_now = False
    for idx, (kind, val) in enumerate(toks):
        if kind == "NL":
            continue
        if kind == "COMMENT":
            if out:
                out.append("  " + val)
            else:
                out.append(val)
            prev_val = val
            prev_kind = kind
            continue
        if not out:
            out.append(val)
            if val == "|":
                nxt_v = toks[idx + 1][1] if idx + 1 < len(toks) else ""
                if nxt_v == "|":
                    clos_open_just_now = True
                else:
                    in_clos_params = True
                    clos_open_just_now = True
            prev_val = val
            prev_kind = kind
            continue
        need_space = True
        if clos_open_just_now:
            need_space = False
            clos_open_just_now = False
            if val == "|" and not in_clos_params:
                out.append(val)
                prev_prev_val = prev_val
                prev_val = val
                prev_kind = kind
                continue
        elif in_clos_params and val == "|":
            need_space = False
            in_clos_params = False
        elif not in_clos_params and val == "|" and prev_val in UNARY_PREV:
            need_space = prev_val not in ("(", "[")
            nxt_v = toks[idx + 1][1] if idx + 1 < len(toks) else ""
            if nxt_v != "|":
                in_clos_params = True
            clos_open_just_now = True
        elif prev_val == "-" and val in ("-", "-=", "-%", "-%="):
            need_space = True
        elif val in (")", "]", ",", ".", ":", ";"):
            need_space = False
        elif prev_val in ("(", "[", ".", "~"):
            need_space = False
        elif val == "(":
            need_space = (
                prev_val in (
                    "when", "if", "while", "return", "yield", "try", "else",
                    "and", "or", "not", ":", ",", ";",
                )
                or prev_val in BIN_OPS
                or prev_val == "-"
            )
        elif val == "[":
            is_mode_reg_close = (
                prev_val == "]"
                and idx >= 4
                and toks[idx - 4][1] in ("read", "inout")
                and toks[idx - 3][1] == "["
            )
            if is_mode_reg_close:
                need_space = True
            elif prev_kind in ("LOWER", "UPPER", "STR") or prev_val in (")", "]", "(", "["):
                need_space = False
            elif (
                prev_val in ("read", "inout")
                and idx + 3 < len(toks)
                and toks[idx + 1][0] == "LOWER"
                and toks[idx + 2][1] == "]"
                and toks[idx + 3][1] not in (",", ")")
            ):
                need_space = False
            else:
                need_space = True
        elif val == "{":
            need_space = True
        elif prev_val == "{":
            need_space = val != "}"
        elif val == "}":
            need_space = prev_val != "{"
        elif prev_val == "-" and prev_prev_val in UNARY_PREV:
            need_space = False
        elif val == "-" and prev_val in UNARY_PREV:
            need_space = prev_val not in ("(", "[")
        if need_space:
            out.append(" ")
        out.append(val)
        prev_prev_val = prev_val
        prev_val = val
        prev_kind = kind
    return "".join(out)


def is_inline_brace(buf: List[Tuple[str, str]], depth: int, paren_depth: int) -> bool:
    if depth == 0 or not buf:
        return False
    if paren_depth > 0:
        return True
    block_kws = (
        "fn", "trait", "impl", "handle", "match", "if", "while", "for", "with",
        "when", "scope", "spawn", "defer", "errdefer", "isolate",
    )
    if any(t[1] in block_kws for t in buf) or buf[0][1] == "else" or any(t[1] == "|" for t in buf):
        return False
    if len(buf) >= 2 and buf[-2][1] == ".":
        return False
    last_kind, last_val = buf[-1]
    if last_val == ")" and any(t[0] == "UPPER" for t in buf):
        bal = 0
        for idx in range(len(buf) - 1, -1, -1):
            if buf[idx][1] == ")":
                bal += 1
            elif buf[idx][1] == "(":
                bal -= 1
                if bal == 0:
                    return idx > 0 and buf[idx - 1][0] == "UPPER"
        return False
    if last_kind != "UPPER":
        return False
    if "_" in last_val and last_val.isupper():
        return False
    return True


def decl_group(first_kind: str, first_tok: str, second_tok: str, third_tok: str = "") -> str:
    if first_kind == "COMMENT":
        return "comment"
    if first_tok == "module":
        return "module"
    if first_tok == "import":
        return "import"
    if first_tok == "const" or (first_tok == "pub" and second_tok == "const"):
        return "const"
    if (first_tok == "extern" and second_tok == "fn") or (
        first_tok == "pub" and second_tok == "extern" and third_tok == "fn"
    ):
        return "extern"
    if first_tok == "derive":
        return "derive"
    return "decl"


def format_rain(src: str, forbid_comments: bool = False) -> str:
    tokens = tokenize_rain(src, forbid_comments=forbid_comments)
    lines: List[str] = []
    buf: List[Tuple[str, str]] = []
    stack: List[str] = []
    saved_parens: List[int] = []
    paren_depth = 0
    inline_depth = 0
    line_paren_indent = 0
    line_in_paren = False
    prev_top_group = ""

    def flush_line(next_indent: int = 0) -> None:
        nonlocal prev_top_group, line_paren_indent, line_in_paren
        if not buf:
            line_paren_indent = next_indent
            line_in_paren = next_indent > 0
            return
        text = render_inline(buf)
        if len(stack) == 0 and line_paren_indent == 0 and not line_in_paren:
            k0, t0 = buf[0]
            t1 = buf[1][1] if len(buf) > 1 else ""
            t2 = buf[2][1] if len(buf) > 2 else ""
            grp = decl_group(k0, t0, t1, t2)
            if lines:
                if prev_top_group in ("comment", "derive"):
                    pass
                elif grp in ("comment", "decl", "derive") or grp != prev_top_group:
                    lines.append("")
            if grp == "derive" and buf[-1][1] != ")":
                grp = "decl"
            prev_top_group = grp
        lvl = len(stack) + line_paren_indent
        lines.append(f"{'    ' * lvl}{text}")
        buf.clear()
        line_paren_indent = next_indent
        line_in_paren = next_indent > 0

    i = 0
    n = len(tokens)
    while i < n:
        kind, val = tokens[i]
        if kind == "NL":
            if inline_depth == 0 and buf:
                flush_line(paren_depth)
            i += 1
            continue
        if kind == "COMMENT" and (paren_depth > 0 or inline_depth > 0):
            if not buf:
                line_paren_indent = paren_depth
            buf.append((kind, val))
            flush_line(paren_depth)
            i += 1
            continue
        if val in ("(", "["):
            paren_depth += 1
            buf.append((kind, val))
            i += 1
            continue
        if val in (")", "]"):
            paren_depth = max(0, paren_depth - 1)
            if not buf:
                line_paren_indent = paren_depth
            buf.append((kind, val))
            i += 1
            continue
        if val == "{":
            is_ml_clos = (
                inline_depth == 0
                and paren_depth > 0
                and any(t[1] == "|" for t in buf)
                and i + 1 < n
                and tokens[i + 1][0] == "NL"
            )
            if is_ml_clos:
                buf.append((kind, val))
                flush_line(0)
                saved_parens.append(paren_depth)
                paren_depth = 0
                stack.append("CLOSURE")
                i += 1
                continue
            if inline_depth > 0 or is_inline_brace(buf, len(stack), paren_depth):
                inline_depth += 1
                buf.append((kind, val))
                i += 1
                continue
            is_struct = len(stack) == 0 and any(t[1] in ("struct", "enum") for t in buf)
            if is_struct and i + 1 < n and tokens[i + 1][1] == "}":
                inline_depth += 1
                buf.append((kind, val))
                i += 1
                continue
            buf.append((kind, val))
            if i + 1 < n and tokens[i + 1][0] == "COMMENT":
                buf.append(tokens[i + 1])
                i += 1
            flush_line(0)
            stack.append("STRUCT" if is_struct else "BLOCK")
            i += 1
            continue
        if val == "}":
            if inline_depth > 0:
                inline_depth -= 1
                buf.append((kind, val))
                i += 1
                continue
            flush_line(0)
            popped = stack.pop() if stack else ""
            if popped == "CLOSURE" and saved_parens:
                paren_depth = saved_parens.pop()
            nxt = tokens[i + 1][1] if i + 1 < n else ""
            nxt2 = tokens[i + 2][1] if i + 2 < n else ""
            if (
                nxt == "else"
                or nxt == "close"
                or (nxt == "or" and nxt2 == "when")
                or (popped == "CLOSURE" and nxt in (")", ","))
            ):
                line_paren_indent = 0
                buf.append((kind, val))
            else:
                indent = "    " * len(stack)
                lines.append(f"{indent}}}")
            i += 1
            continue
        if (
            val == ","
            and stack
            and stack[-1] == "STRUCT"
            and paren_depth == 0
            and inline_depth == 0
        ):
            buf.append((kind, val))
            if i + 1 < n and tokens[i + 1][0] == "COMMENT":
                buf.append(tokens[i + 1])
                i += 1
            flush_line(0)
            i += 1
            continue
        buf.append((kind, val))
        i += 1

    flush_line(0)
    return "\n".join(lines) + ("\n" if lines else "")


def format_file(
    path: pathlib.Path,
    check_only: bool = False,
    write_in_place: bool = False,
    forbid_comments: bool = False,
) -> Tuple[str, bool]:
    raw = path.read_text()
    formatted = format_rain(raw, forbid_comments=forbid_comments)
    changed = formatted != raw
    if write_in_place and changed and not check_only:
        path.write_text(formatted)
    return formatted, changed


def first_diff_line(raw: str, formatted: str) -> int:
    rl = raw.splitlines()
    fl = formatted.splitlines()
    for idx in range(max(len(rl), len(fl))):
        a = rl[idx] if idx < len(rl) else None
        b = fl[idx] if idx < len(fl) else None
        if a != b:
            return idx + 1
    return 1


def expand_format_targets(
    raw_targets: List[str],
) -> Tuple[List[pathlib.Path], Optional[str]]:
    out: List[pathlib.Path] = []
    for raw in raw_targets:
        tp = pathlib.Path(raw)
        if not tp.exists():
            return [], f"path not found: {raw}"
        if tp.is_dir():
            found = sorted(tp.rglob("*.rain"))
            if not found:
                return [], f"no .rain files found in {raw}"
            out.extend(found)
        else:
            out.append(tp)
    return out, None


def fmt_fail(as_json: bool, message: str, rc: int) -> int:
    if as_json:
        import json

        print(json.dumps({"ok": False, "error": message, "diagnostics": []}))
    else:
        print(message, file=sys.stderr)
    return rc


def main() -> int:
    import json

    args = sys.argv[1:]
    check_only = "--check" in args
    write_flag = "--write" in args
    forbid_comments = "--forbid-comments" in args
    as_json = "--json" in args
    known = {"--check", "--write", "--forbid-comments", "--json"}
    for a in args:
        if a.startswith("--") and a not in known:
            return fmt_fail(as_json, f"rain format: unknown option '{a}'", 2)
    raw_targets = [a for a in args if not a.startswith("--")]
    paths: List[pathlib.Path] = []
    if not raw_targets:
        tools_dir = str(pathlib.Path(__file__).resolve().parent)
        if tools_dir not in sys.path:
            sys.path.insert(0, tools_dir)
        from rain import find_project_root, project_src_dir

        proj = find_project_root()
        if proj is not None:
            src_dir = project_src_dir(proj)
            if src_dir.is_dir():
                paths = sorted(src_dir.rglob("*.rain"))
    else:
        paths, err = expand_format_targets(raw_targets)
        if err is not None:
            return fmt_fail(as_json, f"format error: {err}", 1)
    if not paths:
        return fmt_fail(
            as_json,
            "usage: rain format [--check] [--write] [--json] [--forbid-comments] FILE_OR_DIR...",
            2,
        )
    rc = 0
    records = []
    for p in paths:
        try:
            raw = p.read_text()
            formatted, changed = format_file(
                p,
                check_only=check_only,
                write_in_place=write_flag,
                forbid_comments=forbid_comments,
            )
        except (OSError, ValueError) as exc:
            return fmt_fail(as_json, f"format error in {p}: {exc}", 1)
        rec = {"path": str(p), "changed": changed}
        if check_only and changed:
            dl = first_diff_line(raw, formatted)
            rec["diff_line"] = dl
            if not as_json:
                print(
                    f"{p}:{dl}: needs formatting (run 'rain format --write {p}')",
                    file=sys.stderr,
                )
            rc = 1
        elif not check_only and not write_flag:
            if as_json:
                rec["formatted"] = formatted
            else:
                sys.stdout.write(formatted)
        elif write_flag:
            rec["written"] = True
        records.append(rec)
    if as_json:
        print(json.dumps({"ok": rc == 0, "files": records, "diagnostics": []}))
    return rc


if __name__ == "__main__":
    sys.exit(main())
