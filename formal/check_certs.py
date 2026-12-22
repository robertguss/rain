import hashlib
import json
import os
import pathlib
import subprocess
import sys
import tempfile
from typing import Any, Dict, List, Optional, Set, Tuple


ROOT = pathlib.Path(__file__).resolve().parent
REPO_ROOT = ROOT.parent
CORE_FILE = ROOT / "RainCore.lean"

OP_MAP = {
    "add": ".add",
    "sub": ".sub",
    "sub_rel": ".subRel",
    "sub_luf": ".subLuf",
    "mul": ".mul",
    "neg": ".neg",
}

INDEX_MODE_MAP = {
    "interval": ".interval",
    "rel_direct": ".relDirect",
    "luf_rel": ".lufRel",
    "trans_rel": ".transRel",
}

ORD_MODE_MAP = {
    "interval": ".interval",
    "same_var": ".sameVar",
    "luf": ".luf",
    "rel": ".rel",
    "end_is_len_direct": ".endIsLenDirect",
    "end_is_len_luf": ".endIsLenLuf",
    "end_is_len_trans": ".endIsLenTrans",
}

HI_MODE_MAP = {
    "interval": ".interval",
    "end_is_len": ".endIsLen",
    "rel_direct": ".relDirect",
    "luf_rel": ".lufRel",
    "trans_rel": ".transRel",
}

GUARD_KEYWORDS = {"if", "while", "for", "else"}
ASSIGN_OPS = {"=", "+=", "-=", "+%=", "-%="}
DECL_PREFIXES = {"fn", "struct", "enum", "trait", "impl"}
SCALAR_TYPE_NAMES = {
    "u8", "u16", "u32", "u64", "i8", "i16", "i32", "i64", "f32", "f64",
}
NON_INDEX_PREV = {
    "spawn", "impl", "fn", "struct", "enum", "trait", "return", "let", "var",
    "if", "while", "for", "match", "in", "else", "yield", "try", "and", "or",
    "not", "read", "inout", "take", "when", "with", "close", "defer", "errdefer",
}


def lean_int(v: Any) -> str:
    if type(v) is not int:
        raise ValueError(f"expected int, got {type(v).__name__}")
    return f"({v} : Int)"


def encode_edges(edges: Any, var_ids: Dict[str, int]) -> str:
    if not isinstance(edges, list):
        raise ValueError("luf_edges must be a list")

    def vid(name: Any) -> int:
        if not isinstance(name, str):
            raise ValueError("variable tag must be a string")
        if name == "":
            return 0
        if name not in var_ids:
            var_ids[name] = len(var_ids) + 1
        return var_ids[name]

    items: List[str] = []
    for edge in edges:
        if not isinstance(edge, dict):
            raise ValueError("luf_edge must be an object")
        lhs = vid(edge["lhs"])
        rhs = vid(edge["rhs"])
        delta = lean_int(edge["delta"])
        items.append(f"RainCore.LufEdge.mk {lhs} {rhs} {delta}")
    return "[" + ", ".join(items) + "]"


def cert_to_lean(cert: Dict[str, Any]) -> str:
    if "module" in cert and not isinstance(cert["module"], str):
        raise ValueError("module must be a string")
    kind = cert.get("kind")
    var_ids: Dict[str, int] = {}

    def vid(key: str) -> int:
        name = cert.get(key, "")
        if not isinstance(name, str):
            raise ValueError(f"{key} must be a string")
        if name == "":
            return 0
        if name not in var_ids:
            var_ids[name] = len(var_ids) + 1
        return var_ids[name]

    if kind == "arith_safe":
        op = OP_MAP[cert["op"]]
        a_lo = lean_int(cert["a_lo"])
        a_hi = lean_int(cert["a_hi"])
        b_lo = lean_int(cert["b_lo"])
        b_hi = lean_int(cert["b_hi"])
        lv = vid("lhs_var")
        rv = vid("rhs_var")
        edges = encode_edges(cert.get("luf_edges", []), var_ids)
        return (
            f"RainCore.WuffsCert.check (RainCore.WuffsCert.arithSafe {op} "
            f"{a_lo} {a_hi} {b_lo} {b_hi} {lv} {rv} {edges})"
        )

    if kind == "bounded_arith_safe":
        op = OP_MAP[cert["op"]]
        a_lo = lean_int(cert["a_lo"])
        a_hi = lean_int(cert["a_hi"])
        b_lo = lean_int(cert["b_lo"])
        b_hi = lean_int(cert["b_hi"])
        w_lo = lean_int(cert["w_lo"])
        w_hi = lean_int(cert["w_hi"])
        return (
            f"RainCore.checkBoundedArith {op} {a_lo} {a_hi} "
            f"{b_lo} {b_hi} {w_lo} {w_hi}"
        )

    if kind == "width_fits":
        v_lo = lean_int(cert["v_lo"])
        v_hi = lean_int(cert["v_hi"])
        w_lo = lean_int(cert["w_lo"])
        w_hi = lean_int(cert["w_hi"])
        return (
            f"RainCore.WuffsCert.check "
            f"(RainCore.WuffsCert.widthFits {v_lo} {v_hi} {w_lo} {w_hi})"
        )

    if kind == "index_bounds":
        i_lo = lean_int(cert["i_lo"])
        i_hi = lean_int(cert["i_hi"])
        len_lo = lean_int(cert["len_lo"])
        mode = INDEX_MODE_MAP[cert["witness_mode"]]
        iv = vid("idx_var")
        av = vid("anchor_var")
        eoff = lean_int(cert.get("expr_offset", 0))
        roff = lean_int(cert.get("rel_offset", 0))
        tgap = lean_int(cert.get("trans_gap", 0))
        edges = encode_edges(cert.get("luf_edges", []), var_ids)
        return (
            f"RainCore.WuffsCert.check (RainCore.WuffsCert.indexBounds "
            f"{i_lo} {i_hi} {len_lo} {mode} {iv} {av} {eoff} {roff} {tgap} {edges})"
        )

    if kind == "subslice_bounds":
        s_lo = lean_int(cert["s_lo"])
        s_hi = lean_int(cert["s_hi"])
        e_lo = lean_int(cert["e_lo"])
        e_hi = lean_int(cert["e_hi"])
        len_lo = lean_int(cert["len_lo"])
        need = lean_int(cert.get("need_len", 0))
        ord_raw = cert["ord_mode"]
        hi_raw = cert["hi_mode"]
        ord_m = ORD_MODE_MAP[ord_raw]
        hi_m = HI_MODE_MAP[hi_raw]
        sv = vid("s_var")
        ev = vid("e_var")
        oa = vid("ord_anchor_var")
        ha = vid("hi_anchor_var")
        soff = lean_int(cert.get("s_off", 0))
        eoff = lean_int(cert.get("e_off", 0))
        oro = lean_int(cert.get("ord_rel_offset", 0))
        hro = lean_int(cert.get("hi_rel_offset", 0))
        ord_uses_luf = ord_raw in ("luf", "end_is_len_luf")
        raw_ord = cert.get("luf_edges", []) if ord_uses_luf else []
        raw_hi = (
            (cert.get("hi_luf_edges", []) if ord_uses_luf else cert.get("luf_edges", []))
            if hi_raw == "luf_rel"
            else []
        )
        oe = encode_edges(raw_ord, var_ids)
        he = encode_edges(raw_hi, var_ids)
        return (
            f"RainCore.WuffsCert.check (RainCore.WuffsCert.subsliceBounds "
            f"{s_lo} {s_hi} {e_lo} {e_hi} {len_lo} {need} {ord_m} {hi_m} "
            f"{sv} {ev} {oa} {ha} {soff} {eoff} {oro} {hro} {oe} {he})"
        )

    raise ValueError(f"unknown certificate kind: {kind!r}")


def lex_rain_source(src: str) -> List[Tuple[str, str, int, int]]:
    out: List[Tuple[str, str, int, int]] = []
    i = 0
    n = len(src)
    line = 1
    col = 1
    multi = ("+%=", "-%=", "+=", "-=", "==", "!=", "<=", ">=", "..")
    while i < n:
        ch = src[i]
        if ch == "\n":
            i += 1
            line += 1
            col = 1
            continue
        if ch in " \t\r":
            i += 1
            col += 1
            continue
        if ch == '"':
            sc = col
            i += 1
            col += 1
            while i < n and src[i] != '"':
                if src[i] == "\\" and i + 1 < n:
                    i += 2
                    col += 2
                else:
                    if src[i] == "\n":
                        line += 1
                        col = 1
                    else:
                        col += 1
                    i += 1
            if i < n:
                i += 1
                col += 1
            out.append(("STR", '""', line, sc))
            continue
        if ch.isalpha() or ch == "_":
            st = i
            sc = col
            while i < n and (src[i].isalnum() or src[i] == "_"):
                i += 1
                col += 1
            out.append(("ID", src[st:i], line, sc))
            continue
        if ch.isdigit():
            st = i
            sc = col
            while i < n and (src[i].isalnum() or src[i] in "_."):
                if src[i] == "." and i + 1 < n and src[i + 1] == ".":
                    break
                i += 1
                col += 1
            out.append(("NUM", src[st:i], line, sc))
            continue
        matched = False
        for op in multi:
            if src.startswith(op, i):
                out.append((op, op, line, col))
                i += len(op)
                col += len(op)
                matched = True
                break
        if matched:
            continue
        out.append((ch, ch, line, col))
        i += 1
        col += 1
    return out


def parse_module_name(toks: List[Tuple[str, str, int, int]]) -> str:
    if len(toks) >= 2 and toks[0][1] == "module" and toks[1][0] == "ID":
        return toks[1][1]
    return ""


def scan_source_sites(
    toks: List[Tuple[str, str, int, int]]
) -> Tuple[List[Tuple[str, int, int]], Dict[int, List[Tuple[str, str, int]]]]:
    sites: List[Tuple[str, int, int]] = []
    line_toks: Dict[int, List[Tuple[str, str, int]]] = {}
    arena_vars: Set[str] = set()
    brace_depth = 0
    in_exec_body = False
    exec_root_depth = 0
    pending_exec = False
    pending_extern = False
    n = len(toks)
    i = 0
    while i < n:
        kind, text, line, col = toks[i]
        line_toks.setdefault(line, []).append((kind, text, brace_depth))
        if brace_depth == 0:
            if text == "extern":
                pending_extern = True
            elif text in ("fn", "test") and not pending_extern:
                pending_exec = True
            elif text in ("struct", "enum", "trait", "const"):
                pending_exec = False
                pending_extern = False
        if kind == "ID" and i + 2 < n and toks[i + 1][1] == ":":
            t_idx = i + 2
            if toks[t_idx][1] in ("read", "inout", "take") and t_idx + 1 < n:
                t_idx += 1
                if (
                    t_idx + 3 < n
                    and toks[t_idx][0] == "["
                    and toks[t_idx + 2][0] == "]"
                ):
                    t_idx += 3
            if toks[t_idx][1] in ("Arena", "FrozenArena"):
                arena_vars.add(text)
        if kind == "{":
            brace_depth += 1
            if brace_depth == 1 and pending_exec:
                in_exec_body = True
                exec_root_depth = 1
                pending_exec = False
            elif brace_depth == 1:
                pending_extern = False
        elif kind == "}":
            brace_depth = max(0, brace_depth - 1)
            if in_exec_body and brace_depth < exec_root_depth:
                in_exec_body = False
        elif kind == "[" and in_exec_body:
            prev = toks[i - 1] if i > 0 else ("", "", 0, 0)
            prev2 = toks[i - 2] if i > 1 else ("", "", 0, 0)
            is_decl_generic = prev2[1] in DECL_PREFIXES or prev[1] in NON_INDEX_PREV
            is_base_expr = prev[0] in ("ID", "STR") or prev[1] in (")", "]")
            is_arena = prev[0] == "ID" and prev[1] in arena_vars
            if is_base_expr and not is_decl_generic and not is_arena:
                j = i + 1
                bdepth = 1
                pdepth = 0
                has_dotdot = False
                has_array_sep = False
                while j < n and bdepth > 0:
                    tk_j = toks[j][0]
                    if tk_j == "[":
                        bdepth += 1
                    elif tk_j == "]":
                        bdepth -= 1
                    elif tk_j == "(":
                        pdepth += 1
                    elif tk_j == ")" and pdepth > 0:
                        pdepth -= 1
                    elif tk_j == ".." and bdepth == 1 and pdepth == 0:
                        has_dotdot = True
                    elif tk_j in (";", ",") and bdepth == 1 and pdepth == 0:
                        has_array_sep = True
                    j += 1
                after = toks[j][0] if j < n else ""
                first_in = toks[i + 1] if i + 1 < n else ("", "", 0, 0)
                first_is_type = first_in[0] == "[" or (
                    first_in[0] == "ID"
                    and (first_in[1][:1].isupper() or first_in[1] in SCALAR_TYPE_NAMES)
                )
                is_type_call = not has_dotdot and after == "(" and first_is_type
                if not is_type_call and not has_array_sep and j > i + 2:
                    skind = "subslice_bounds" if has_dotdot else "index_bounds"
                    sites.append((skind, line, col))
        i += 1
    return sites, line_toks


def verify_guard_provenance(
    cert: Dict[str, Any],
    idx: int,
    line_toks: Dict[int, List[Tuple[str, str, int]]],
    max_line: int,
) -> Optional[str]:
    prov = cert.get("prov")
    if not isinstance(prov, dict):
        return f"cert #{idx} missing provenance object"
    origin = prov.get("origin")
    gline = prov.get("guard_line")
    var = prov.get("var")
    ver = prov.get("var_ver")
    if not isinstance(origin, str) or type(gline) is not int:
        return f"cert #{idx} malformed provenance fields"
    if not isinstance(var, str) or type(ver) is not int or ver < 0:
        return f"cert #{idx} malformed provenance var/var_ver"
    if origin not in ("branch_guard", "loop_cond") or gline <= 0:
        return None
    cline = int(cert.get("line", 0))
    if gline < 1 or gline > cline or gline > max_line:
        return f"cert #{idx} fabricated guard_line {gline} for site at line {cline}"
    gtoks = line_toks.get(gline, [])
    has_kw = any(t[1] in GUARD_KEYWORDS for t in gtoks)
    has_short = gline == cline and any(t[1] in ("and", "or") for t in gtoks)
    if not has_kw and not has_short:
        return (
            f"cert #{idx} fabricated guard_line {gline}: "
            f"no guard keyword (if/while/for) found"
        )
    if not var:
        return None
    cond_ids: Set[str] = set()
    guard_end = gline
    for ln in range(gline, min(max_line, gline + 4) + 1):
        lt = line_toks.get(ln, [])
        for tk, txt, _d in lt:
            if tk == "ID":
                cond_ids.add(txt)
        guard_end = ln
        if any(tk == "{" for tk, _txt, _d in lt):
            break
    if var not in cond_ids:
        return (
            f"cert #{idx} fabricated guard_line {gline}: "
            f"guarded var '{var}' not present in guard condition"
        )
    ctoks = line_toks.get(cline, [])
    if not ctoks:
        return None
    site_depth = ctoks[0][2]
    for ln in range(guard_end + 1, cline):
        lt = line_toks.get(ln, [])
        for k in range(len(lt) - 1):
            tk, txt, d = lt[k]
            ntk, _ntxt, _nd = lt[k + 1]
            if d <= site_depth and tk == "ID" and txt == var and ntk in ASSIGN_OPS:
                return (
                    f"cert #{idx} stale guard after mutation: "
                    f"'{var}' reassigned at line {ln} between guard {gline} and site {cline}"
                )
    return None


def verify_provenance(
    certs: List[Dict[str, Any]], source_path: pathlib.Path
) -> Tuple[bool, str]:
    raw_bytes = source_path.read_bytes()
    actual_sha = hashlib.sha256(raw_bytes).hexdigest()
    src_text = raw_bytes.decode("utf-8")
    toks = lex_rain_source(src_text)
    mod_name = parse_module_name(toks)
    max_line = src_text.count("\n") + 1
    sites, line_toks = scan_source_sites(toks)
    mod_certs = [c for c in certs if c.get("module", "") == mod_name]
    emitted_pos: Set[Tuple[str, int, int]] = set()
    for idx, cert in enumerate(mod_certs):
        csha = cert.get("source_sha256", "")
        if csha != actual_sha:
            return (
                False,
                f"source_sha256 mismatch on cert #{idx}: "
                f"expected {actual_sha}, got {csha!r}",
            )
        err = verify_guard_provenance(cert, idx, line_toks, max_line)
        if err is not None:
            return False, err
        emitted_pos.add(
            (str(cert.get("kind", "")), int(cert.get("line", 0)), int(cert.get("col", 0)))
        )
    for skind, sline, scol in sites:
        if (skind, sline, scol) not in emitted_pos:
            return (
                False,
                f"missing certificate for {skind} site at "
                f"{source_path.name}:{sline}:{scol}",
            )
    return True, f"provenance OK ({len(mod_certs)} certs, {len(sites)} indexed sites)"


def ensure_raincore_olean() -> pathlib.Path:
    ver = subprocess.run(
        ["lean", "--version"], text=True, capture_output=True, check=True, cwd=ROOT
    ).stdout
    digest = hashlib.sha256(CORE_FILE.read_bytes() + ver.encode("utf-8")).hexdigest()[:16]
    cache_dir = pathlib.Path.home() / ".cache" / "rain" / "lean" / digest
    olean = cache_dir / "RainCore.olean"
    if olean.is_file():
        return cache_dir
    cache_dir.mkdir(parents=True, exist_ok=True)
    tmp_olean = cache_dir / f"RainCore.{os.getpid()}.olean"
    cmd = [
        "lean",
        "-DwarningAsError=true",
        "-DautoImplicit=false",
        "-Dwarn.sorry=true",
        "-o",
        str(tmp_olean),
        str(CORE_FILE),
    ]
    res = subprocess.run(cmd, text=True, capture_output=True, cwd=ROOT)
    if res.returncode != 0:
        tmp_olean.unlink(missing_ok=True)
        raise RuntimeError(f"failed compiling RainCore.lean:\n{res.stdout}\n{res.stderr}")
    os.replace(tmp_olean, olean)
    return cache_dir


def verify_cert_file(
    cert_path: pathlib.Path, source_path: Optional[pathlib.Path] = None
) -> Tuple[bool, Dict[str, int], str]:
    raw = json.loads(cert_path.read_text(encoding="utf-8"))
    if not isinstance(raw, list):
        return False, {}, "certificate JSON root must be a list"
    counts: Dict[str, int] = {}
    terms: List[str] = []
    for idx, cert in enumerate(raw):
        if not isinstance(cert, dict):
            return False, counts, f"cert #{idx} is not an object"
        kind = str(cert.get("kind", "unknown"))
        counts[kind] = counts.get(kind, 0) + 1
        try:
            terms.append(f"  ({idx}, {cert_to_lean(cert)})")
        except (KeyError, ValueError) as exc:
            return False, counts, f"cert #{idx} malformed: {exc}"

    if source_path is not None:
        prov_ok, prov_msg = verify_provenance(raw, source_path)
        if not prov_ok:
            return False, counts, prov_msg

    lean_lines = [
        "import RainCore",
        "",
        "def certChecks : List (Nat × Bool) := [",
        ",\n".join(terms),
        "]",
        "",
        "def main : IO UInt32 := do",
        "  let mut failed : Nat := 0",
        "  for (idx, ok) in certChecks do",
        "    if !ok then",
        '      IO.eprintln s!"FAIL cert #{idx}"',
        "      failed := failed + 1",
        "  if failed > 0 then",
        "    return 1",
        '  IO.println s!"VERIFIED {certChecks.length}"',
        "  return 0",
        "",
    ]
    cache_dir = ensure_raincore_olean()
    env = os.environ.copy()
    existing = env.get("LEAN_PATH", "")
    env["LEAN_PATH"] = str(cache_dir) + (os.pathsep + existing if existing else "")
    with tempfile.NamedTemporaryFile(
        "w", suffix=".lean", prefix="rain_cert_check_", dir="/tmp", delete=False, encoding="utf-8"
    ) as tf:
        tf.write("\n".join(lean_lines))
        driver = pathlib.Path(tf.name)
    try:
        res = subprocess.run(
            ["lean", "-DwarningAsError=true", "-DautoImplicit=false", "--run", str(driver)],
            env=env,
            text=True,
            capture_output=True,
            cwd=ROOT,
        )
    finally:
        driver.unlink(missing_ok=True)
    if res.returncode != 0:
        detail = (res.stdout + "\n" + res.stderr).strip()
        return False, counts, detail
    return True, counts, res.stdout.strip()


def run_provenance_tamper_tests() -> int:
    sys.path.insert(0, str(REPO_ROOT / "tools"))
    import rain as rain_cli

    rainc = rain_cli.ensure_rainc(rain_cli.cache_root(), sanitize=False)
    sample_src = (
        "module ProvFixture\n"
        "\n"
        "fn read_at[r](sl: Slice(r), i: Int) -> Int {\n"
        "    let n = slice_len(sl)\n"
        "    if i >= 0 and i < n {\n"
        "        let sub = sl[0 .. n]\n"
        "        return sub[i]\n"
        "    }\n"
        "    return 0\n"
        "}\n"
        "\n"
        "fn main() -> Int {\n"
        "    return read_at(str_slice(\"hello\"), 2)\n"
        "}\n"
    )
    stale_src = (
        "module ProvStale\n"
        "\n"
        "fn read_stale[r](sl: Slice(r), start: Int) -> Int {\n"
        "    var i = start\n"
        "    let n = slice_len(sl)\n"
        "    if i >= 0 and i < n {\n"
        "        i = 0\n"
        "        if n > 0 {\n"
        "            return sl[i]\n"
        "        }\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )
    with tempfile.TemporaryDirectory(prefix="rain_prov_tamper_") as td:
        tdir = pathlib.Path(td)
        src_path = tdir / "fixture.rain"
        cert_path = tdir / "fixture.certs.json"
        src_path.write_text(sample_src, encoding="utf-8")
        res = subprocess.run(
            [str(rainc), "check", "--emit-certs", str(cert_path), str(src_path)],
            capture_output=True,
            text=True,
        )
        if res.returncode != 0:
            print(f"FAIL [ProvTamper] rainc check failed:\n{res.stderr}", file=sys.stderr)
            return 1
        ok, counts, detail = verify_cert_file(cert_path, source_path=src_path)
        if not ok:
            print(f"FAIL [ProvTamper] clean fixture rejected: {detail}", file=sys.stderr)
            return 1
        base_certs = json.loads(cert_path.read_text(encoding="utf-8"))

        t1 = json.loads(json.dumps(base_certs))
        old_sha = t1[0]["source_sha256"]
        t1[0]["source_sha256"] = ("0" if old_sha[0] != "0" else "1") + old_sha[1:]
        ok1, msg1 = verify_provenance(t1, src_path)
        if ok1 or "source_sha256 mismatch" not in msg1:
            print(f"FAIL [ProvTamper] #1 wrong sha not rejected: {msg1}", file=sys.stderr)
            return 1

        t2 = [c for c in base_certs if c.get("kind") != "index_bounds"]
        ok2, msg2 = verify_provenance(t2, src_path)
        if ok2 or "missing certificate for index_bounds" not in msg2:
            print(f"FAIL [ProvTamper] #2 omitted cert not rejected: {msg2}", file=sys.stderr)
            return 1

        t3 = json.loads(json.dumps(base_certs))
        for c in t3:
            if c.get("kind") == "index_bounds":
                c["prov"]["origin"] = "branch_guard"
                c["prov"]["guard_line"] = 4
                c["prov"]["var"] = "i"
        ok3, msg3 = verify_provenance(t3, src_path)
        if ok3 or "fabricated guard_line" not in msg3:
            print(f"FAIL [ProvTamper] #3 fabricated guard not rejected: {msg3}", file=sys.stderr)
            return 1

        stale_path = tdir / "stale.rain"
        stale_cert = tdir / "stale.certs.json"
        stale_path.write_text(stale_src, encoding="utf-8")
        r4 = subprocess.run(
            [str(rainc), "check", "--emit-certs", str(stale_cert), str(stale_path)],
            capture_output=True,
            text=True,
        )
        if r4.returncode != 0:
            print(f"FAIL [ProvTamper] stale fixture compile failed:\n{r4.stderr}", file=sys.stderr)
            return 1
        t4 = json.loads(stale_cert.read_text(encoding="utf-8"))
        for c in t4:
            if c.get("kind") == "index_bounds":
                c["prov"]["origin"] = "branch_guard"
                c["prov"]["guard_line"] = 6
                c["prov"]["var"] = "i"
                c["line"] = 9
        ok4, msg4 = verify_provenance(t4, stale_path)
        if ok4 or "stale guard after mutation" not in msg4:
            print(f"FAIL [ProvTamper] #4 stale guard not rejected: {msg4}", file=sys.stderr)
            return 1

        summary = ", ".join(f"{k}={v}" for k, v in sorted(counts.items()))
        print(
            f"PASS [ProvTamper] clean fixture verified by provenance + Lean 4 ({summary}); "
            "4/4 tamper controls rejected (sha256, omitted_site, fabricated_guard, stale_mutation)"
        )
    return 0


def main() -> int:
    argv = sys.argv[1:]
    if argv == ["--test-provenance-tamper"]:
        return run_provenance_tamper_tests()
    source_path: Optional[pathlib.Path] = None
    pos: List[str] = []
    i = 0
    while i < len(argv):
        if argv[i] == "--source" and i + 1 < len(argv):
            source_path = pathlib.Path(argv[i + 1])
            i += 2
        else:
            pos.append(argv[i])
            i += 1
    if len(pos) != 1:
        print(
            "usage: check_certs.py [--source FILE.rain] CERTS.json | --test-provenance-tamper",
            file=sys.stderr,
        )
        return 2
    cert_path = pathlib.Path(pos[0])
    ok, counts, detail = verify_cert_file(cert_path, source_path=source_path)
    total = sum(counts.values())
    if not ok:
        print(f"FAIL [WuffsCerts] {cert_path}: {detail}", file=sys.stderr)
        return 1
    summary = ", ".join(f"{k}={v}" for k, v in sorted(counts.items()))
    prov_note = " + provenance" if source_path is not None else ""
    print(
        f"PASS [WuffsCerts] {total}/{total} verified by Lean 4 "
        f"RainCore.WuffsCert.check{prov_note} ({summary})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
