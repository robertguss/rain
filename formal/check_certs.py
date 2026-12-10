import hashlib
import json
import os
import pathlib
import subprocess
import sys
import tempfile
from typing import Any, Dict, List, Tuple


ROOT = pathlib.Path(__file__).resolve().parent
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
        return f"RainCore.WuffsCert.arithSafe {op} {a_lo} {a_hi} {b_lo} {b_hi} {lv} {rv} {edges}"

    if kind == "width_fits":
        v_lo = lean_int(cert["v_lo"])
        v_hi = lean_int(cert["v_hi"])
        w_lo = lean_int(cert["w_lo"])
        w_hi = lean_int(cert["w_hi"])
        return f"RainCore.WuffsCert.widthFits {v_lo} {v_hi} {w_lo} {w_hi}"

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
            f"RainCore.WuffsCert.indexBounds {i_lo} {i_hi} {len_lo} {mode} "
            f"{iv} {av} {eoff} {roff} {tgap} {edges}"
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
            f"RainCore.WuffsCert.subsliceBounds {s_lo} {s_hi} {e_lo} {e_hi} "
            f"{len_lo} {need} {ord_m} {hi_m} {sv} {ev} {oa} {ha} "
            f"{soff} {eoff} {oro} {hro} {oe} {he}"
        )

    raise ValueError(f"unknown certificate kind: {kind!r}")


def ensure_raincore_olean() -> pathlib.Path:
    ver = subprocess.run(["lean", "--version"], text=True, capture_output=True, check=True).stdout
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
    res = subprocess.run(cmd, text=True, capture_output=True)
    if res.returncode != 0:
        tmp_olean.unlink(missing_ok=True)
        raise RuntimeError(f"failed compiling RainCore.lean:\n{res.stdout}\n{res.stderr}")
    os.replace(tmp_olean, olean)
    return cache_dir


def verify_cert_file(cert_path: pathlib.Path) -> Tuple[bool, Dict[str, int], str]:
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

    chunk_size = 256
    chunks = [terms[i : i + chunk_size] for i in range(0, len(terms), chunk_size)]
    lean_lines = ["import RainCore", ""]
    for ci, ch in enumerate(chunks):
        lean_lines.append(f"def certs_{ci} : List (Nat × RainCore.WuffsCert) := [")
        lean_lines.append(",\n".join(ch))
        lean_lines.append("]")
        lean_lines.append("")
    if chunks:
        batch_expr = "[" + ", ".join(f"certs_{ci}" for ci in range(len(chunks))) + "]"
    else:
        batch_expr = "([] : List (List (Nat × RainCore.WuffsCert)))"
    lean_lines += [
        "def main : IO UInt32 := do",
        "  let mut failed : Nat := 0",
        "  let mut total : Nat := 0",
        f"  for batch in {batch_expr} do",
        "    for (idx, cert) in batch do",
        "      total := total + 1",
        "      if !(RainCore.WuffsCert.check cert) then",
        '        IO.eprintln s!"FAIL cert #{idx}"',
        "        failed := failed + 1",
        "  if failed > 0 then",
        "    return 1",
        '  IO.println s!"VERIFIED {total}"',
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
        )
    finally:
        driver.unlink(missing_ok=True)
    if res.returncode != 0:
        detail = (res.stdout + "\n" + res.stderr).strip()
        return False, counts, detail
    return True, counts, res.stdout.strip()


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: check_certs.py CERTS.json", file=sys.stderr)
        return 2
    cert_path = pathlib.Path(sys.argv[1])
    ok, counts, detail = verify_cert_file(cert_path)
    total = sum(counts.values())
    if not ok:
        print(f"FAIL [WuffsCerts] {cert_path}: {detail}", file=sys.stderr)
        return 1
    summary = ", ".join(f"{k}={v}" for k, v in sorted(counts.items()))
    print(
        f"PASS [WuffsCerts] {total}/{total} verified by Lean 4 "
        f"RainCore.WuffsCert.check ({summary})"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
