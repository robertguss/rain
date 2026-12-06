import json
import pathlib
import re
import subprocess
import sys
from typing import Any, Dict, List, Set, Tuple


MODULE_RE = re.compile(r"^\s*module\s+([A-Z][A-Za-z0-9_]*)\s*$", re.MULTILINE)
STRUCT_RE = re.compile(
    r"^\s*(pub\s+)?(?:(value|linear|arena)\s+)?struct\s+([A-Z][A-Za-z0-9_]*(?:\[[^\]]+\])?)\s*\{([^}]*)\}",
    re.MULTILINE | re.DOTALL,
)
ENUM_RE = re.compile(
    r"^\s*(pub\s+)?enum\s+([A-Z][A-Za-z0-9_]*)\s*\{([^}]*)\}",
    re.MULTILINE | re.DOTALL,
)
CONST_RE = re.compile(
    r"^\s*(pub\s+)?const\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*([^\n=]+?)\s*=\s*([^\n]+)",
    re.MULTILINE,
)
FN_RE = re.compile(
    r"^\s*(pub\s+)?(extern\s+)?fn\s+([a-z][A-Za-z0-9_]*)(\[[^\]]+\])?\s*\(([^)]*)\)\s*->\s*([^\n{]+?)(?:\s+with\s+([^\n{]+?))?\s*(?:\{|$)",
    re.MULTILINE,
)


def norm_ws(s: str) -> str:
    return re.sub(r"\s+", " ", s.strip())


def parse_effects(raw: str | None) -> List[str]:
    if not raw:
        return []
    return sorted({tok.strip() for tok in raw.split(",") if tok.strip()})


def parse_module_surface(path: pathlib.Path) -> Dict[str, Any]:
    from rain import strip_line_comments

    text = strip_line_comments(path.read_text())
    mm = MODULE_RE.search(text)
    mod_name = mm.group(1) if mm else ""
    pub_structs: Dict[str, str] = {}
    for m in STRUCT_RE.finditer(text):
        is_pub = bool(m.group(1))
        kind = (m.group(2) or "").strip()
        name = m.group(3).strip()
        fields = norm_ws(m.group(4))
        if is_pub:
            prefix = f"{kind} " if kind else ""
            pub_structs[name] = f"{prefix}struct {name} {{ {fields} }}"
    pub_enums: Dict[str, str] = {}
    for m in ENUM_RE.finditer(text):
        if m.group(1):
            ename = m.group(2).strip()
            variants = norm_ws(m.group(3))
            pub_enums[ename] = f"enum {ename} {{ {variants} }}"
    pub_consts: Dict[str, str] = {}
    for m in CONST_RE.finditer(text):
        if m.group(1):
            cname = m.group(2).strip()
            cty = norm_ws(m.group(3))
            cval = norm_ws(m.group(4))
            pub_consts[cname] = f"const {cname}: {cty} = {cval}"
    fns: Dict[str, Dict[str, Any]] = {}
    ffi_externs: Set[str] = set()
    for m in FN_RE.finditer(text):
        is_pub = bool(m.group(1))
        is_extern = bool(m.group(2))
        name = m.group(3).strip()
        regs = (m.group(4) or "").strip()
        params = norm_ws(m.group(5))
        ret = norm_ws(m.group(6))
        effs = parse_effects(m.group(7))
        if is_extern and "Ffi" in effs:
            ffi_externs.add(name)
        sig = f"fn {name}{regs}({params}) -> {ret}"
        if effs:
            sig += " with " + ", ".join(effs)
        fns[name] = {
            "pub": is_pub,
            "extern": is_extern,
            "sig": sig,
            "effects": effs,
        }
    return {
        "module": mod_name,
        "pub_structs": pub_structs,
        "pub_enums": pub_enums,
        "pub_consts": pub_consts,
        "fns": fns,
        "ffi_externs": sorted(ffi_externs),
    }


def diff_dict_surface(old_d: Dict[str, str], new_d: Dict[str, str]) -> Dict[str, List[str]]:
    return {
        "added": sorted(k for k in new_d if k not in old_d),
        "removed": sorted(k for k in old_d if k not in new_d),
        "changed": sorted(k for k in old_d if k in new_d and old_d[k] != new_d[k]),
    }


def compute_semantic_diff(old_path: pathlib.Path, new_path: pathlib.Path) -> Dict[str, Any]:
    old_s = parse_module_surface(old_path)
    new_s = parse_module_surface(new_path)

    st_diff = diff_dict_surface(old_s["pub_structs"], new_s["pub_structs"])
    en_diff = diff_dict_surface(old_s["pub_enums"], new_s["pub_enums"])
    cn_diff = diff_dict_surface(old_s["pub_consts"], new_s["pub_consts"])

    old_pub_fns = {k: v for k, v in old_s["fns"].items() if v["pub"] and not v["extern"]}
    new_pub_fns = {k: v for k, v in new_s["fns"].items() if v["pub"] and not v["extern"]}
    fn_added = sorted(k for k in new_pub_fns if k not in old_pub_fns)
    fn_removed = sorted(k for k in old_pub_fns if k not in new_pub_fns)
    fn_changed = [
        {"name": k, "old": old_pub_fns[k]["sig"], "new": new_pub_fns[k]["sig"]}
        for k in sorted(old_pub_fns)
        if k in new_pub_fns and old_pub_fns[k]["sig"] != new_pub_fns[k]["sig"]
    ]

    effect_deltas: List[Dict[str, Any]] = []
    cap_escalation = False
    all_fn_names = sorted(set(old_s["fns"].keys()) | set(new_s["fns"].keys()))
    for name in all_fn_names:
        oe = set(old_s["fns"][name]["effects"]) if name in old_s["fns"] else set()
        ne = set(new_s["fns"][name]["effects"]) if name in new_s["fns"] else set()
        added_e = sorted(ne - oe)
        removed_e = sorted(oe - ne)
        if added_e or removed_e:
            is_pub = bool(new_s["fns"].get(name, old_s["fns"].get(name, {})).get("pub", False))
            effect_deltas.append({
                "fn": name,
                "pub": is_pub,
                "added_effects": added_e,
                "removed_effects": removed_e,
            })
            if added_e:
                cap_escalation = True

    old_ffi = set(old_s["ffi_externs"])
    new_ffi = set(new_s["ffi_externs"])
    ffi_added = sorted(new_ffi - old_ffi)
    ffi_removed = sorted(old_ffi - new_ffi)
    if ffi_added:
        cap_escalation = True

    breaking = bool(
        st_diff["removed"]
        or st_diff["changed"]
        or en_diff["removed"]
        or en_diff["changed"]
        or cn_diff["removed"]
        or cn_diff["changed"]
        or fn_removed
        or fn_changed
    )
    return {
        "old_path": str(old_path),
        "new_path": str(new_path),
        "module_old": old_s["module"],
        "module_new": new_s["module"],
        "breaking": breaking,
        "capability_escalation": cap_escalation,
        "pub_structs": st_diff,
        "pub_enums": en_diff,
        "pub_consts": cn_diff,
        "pub_fns": {"added": fn_added, "removed": fn_removed, "changed": fn_changed},
        "effect_deltas": effect_deltas,
        "ffi_externs": {"added": ffi_added, "removed": ffi_removed},
    }


def format_diff_text(report: Dict[str, Any]) -> str:
    lines = [
        f"Rain Semantic Diff: {report['old_path']} -> {report['new_path']}",
        f"  breaking: {report['breaking']}",
        f"  capability_escalation: {report['capability_escalation']}",
    ]
    for d in report["effect_deltas"]:
        lines.append(
            f"  effect {d['fn']} (pub={d['pub']}): +{d['added_effects']} -{d['removed_effects']}"
        )
    if report["ffi_externs"]["added"] or report["ffi_externs"]["removed"]:
        lines.append(
            f"  ffi_externs: +{report['ffi_externs']['added']} -{report['ffi_externs']['removed']}"
        )
    if report["pub_fns"]["added"] or report["pub_fns"]["removed"] or report["pub_fns"]["changed"]:
        lines.append(
            f"  pub_fns: +{report['pub_fns']['added']} -{report['pub_fns']['removed']} ~{[c['name'] for c in report['pub_fns']['changed']]}"
        )
    if report["pub_structs"]["added"] or report["pub_structs"]["removed"] or report["pub_structs"]["changed"]:
        lines.append(
            f"  pub_structs: +{report['pub_structs']['added']} -{report['pub_structs']['removed']} ~{report['pub_structs']['changed']}"
        )
    if report["pub_enums"]["added"] or report["pub_enums"]["removed"] or report["pub_enums"]["changed"]:
        lines.append(
            f"  pub_enums: +{report['pub_enums']['added']} -{report['pub_enums']['removed']} ~{report['pub_enums']['changed']}"
        )
    if report["pub_consts"]["added"] or report["pub_consts"]["removed"] or report["pub_consts"]["changed"]:
        lines.append(
            f"  pub_consts: +{report['pub_consts']['added']} -{report['pub_consts']['removed']} ~{report['pub_consts']['changed']}"
        )
    return "\n".join(lines) + "\n"


def run_rain_diff(old_path: pathlib.Path, new_path: pathlib.Path, as_json: bool) -> int:
    report = compute_semantic_diff(old_path, new_path)
    if as_json:
        sys.stdout.write(json.dumps(report, indent=2) + "\n")
    else:
        sys.stdout.write(format_diff_text(report))
    return 0


def main() -> int:
    args = sys.argv[1:]
    as_json = "--json" in args
    files = [a for a in args if not a.startswith("--")]
    if len(files) != 2:
        print("usage: rain diff [--json] OLD.rain NEW.rain", file=sys.stderr)
        return 2
    return run_rain_diff(pathlib.Path(files[0]), pathlib.Path(files[1]), as_json)


if __name__ == "__main__":
    sys.exit(main())
