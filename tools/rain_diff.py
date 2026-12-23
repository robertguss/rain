import json
import pathlib
import re
import sys
from typing import Any, Dict, List, Set

sys.dont_write_bytecode = True

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import rain as rain_cli
import rain_lsp

LIVE_HANDLERS: Set[str] = {
    "OsFiles",
    "OsClock",
    "OsEnv",
    "OsStdio",
    "OsEntropy",
    "OsProcess",
    "OsSignal",
    "Blocking",
    "Evented",
    "Loopback",
}


def norm_ws(text: str) -> str:
    return re.sub(r"\s+", " ", text).strip()


def inspect_surface(path: pathlib.Path) -> Dict[str, Any]:
    resolved = path.resolve()
    rainc = rain_cli.ensure_rainc(rain_cli.cache_root(), sanitize=False)
    info = rain_lsp.inspect_project(rain_cli, rainc, resolved)
    if (
        not info.get("module")
        and not info.get("symbols")
        and not info.get("impls")
        and resolved.is_file()
    ):
        info = rain_lsp.compiler_json([str(rainc), "inspect", "--json", str(resolved)], resolved)
    return info


def extract_module_surface(path: pathlib.Path) -> Dict[str, Any]:
    info = inspect_surface(path)
    pub_structs: Dict[str, str] = {}
    pub_enums: Dict[str, str] = {}
    pub_consts: Dict[str, str] = {}
    pub_traits: Dict[str, str] = {}
    pub_impls: Dict[str, str] = {}
    fns: Dict[str, Dict[str, Any]] = {}
    c_exports: Dict[str, str] = {}
    ffi_externs: Set[str] = set()
    handlers: Dict[str, Set[str]] = {}

    for sym in info.get("symbols", []):
        kind = sym.get("kind", "")
        name = sym.get("name", "")
        exported = bool(sym.get("exported", False))
        sig = norm_ws(sym.get("signature", ""))
        if kind == "struct" and exported:
            fields = json.dumps(sym.get("fields", []), sort_keys=True)
            pub_structs[name] = f"{sig} {fields}"
        elif kind == "enum" and exported:
            variants = json.dumps(sym.get("variants", []), sort_keys=True)
            pub_enums[name] = f"{sig} {variants}"
        elif kind == "const" and exported:
            pub_consts[name] = f"{sig} = {sym.get('value', '')}"
        elif kind == "trait":
            methods = sym.get("methods", [])
            if exported:
                pub_traits[name] = f"{sig} {json.dumps(methods, sort_keys=True)}"
            for m in methods:
                effs = sorted(set(m.get("effects", [])))
                fns[f"trait {name}.{m['name']}"] = {
                    "pub": exported,
                    "extern": False,
                    "c_export": False,
                    "in_block": True,
                    "sig": norm_ws(m.get("signature", "")),
                    "effects": effs,
                }
        elif kind == "function":
            is_ext = bool(sym.get("extern", False))
            is_cexp = bool(sym.get("c_export", False))
            effs = sorted(set(sym.get("effects", [])))
            if is_ext and "Ffi" in effs:
                ffi_externs.add(name)
            if is_cexp:
                c_exports[name] = sig
            fns[name] = {
                "pub": exported,
                "extern": is_ext,
                "c_export": is_cexp,
                "in_block": False,
                "sig": sig,
                "effects": effs,
            }

    for im in info.get("impls", []):
        key = f"{im['trait']} for {im['target']}"
        exported = bool(im.get("exported", False))
        if exported:
            pub_impls[key] = f"impl {key}"
        for m in im.get("methods", []):
            effs = sorted(set(m.get("effects", [])))
            fns[f"impl {key}.{m['name']}"] = {
                "pub": exported,
                "extern": False,
                "c_export": False,
                "in_block": True,
                "sig": norm_ws(m.get("signature", "")),
                "effects": effs,
            }

    for h in info.get("handlers", []):
        owner = h.get("owner", "")
        entry = f"{h.get('effect', '')}:{h.get('handler', '')}"
        handlers.setdefault(owner, set()).add(entry)

    return {
        "module": info.get("module", ""),
        "pub_structs": pub_structs,
        "pub_enums": pub_enums,
        "pub_consts": pub_consts,
        "pub_traits": pub_traits,
        "pub_impls": pub_impls,
        "fns": fns,
        "c_exports": c_exports,
        "ffi_externs": sorted(ffi_externs),
        "handlers": handlers,
    }


def diff_dict_surface(old_d: Dict[str, str], new_d: Dict[str, str]) -> Dict[str, List[str]]:
    return {
        "added": sorted(k for k in new_d if k not in old_d),
        "removed": sorted(k for k in old_d if k not in new_d),
        "changed": sorted(k for k in old_d if k in new_d and old_d[k] != new_d[k]),
    }


def compute_semantic_diff(old_path: pathlib.Path, new_path: pathlib.Path) -> Dict[str, Any]:
    old_s = extract_module_surface(old_path)
    new_s = extract_module_surface(new_path)

    st_diff = diff_dict_surface(old_s["pub_structs"], new_s["pub_structs"])
    en_diff = diff_dict_surface(old_s["pub_enums"], new_s["pub_enums"])
    cn_diff = diff_dict_surface(old_s["pub_consts"], new_s["pub_consts"])
    tr_diff = diff_dict_surface(old_s["pub_traits"], new_s["pub_traits"])
    im_diff = diff_dict_surface(old_s["pub_impls"], new_s["pub_impls"])
    cexp_diff = diff_dict_surface(old_s["c_exports"], new_s["c_exports"])

    old_pub_fns = {
        k: v
        for k, v in old_s["fns"].items()
        if v["pub"] and not v["extern"] and not v.get("in_block")
    }
    new_pub_fns = {
        k: v
        for k, v in new_s["fns"].items()
        if v["pub"] and not v["extern"] and not v.get("in_block")
    }
    fn_added = sorted(k for k in new_pub_fns if k not in old_pub_fns)
    fn_removed = sorted(k for k in old_pub_fns if k not in new_pub_fns)
    fn_changed = [
        {"name": k, "old": old_pub_fns[k]["sig"], "new": new_pub_fns[k]["sig"]}
        for k in sorted(old_pub_fns)
        if k in new_pub_fns and old_pub_fns[k]["sig"] != new_pub_fns[k]["sig"]
    ]

    effect_deltas: List[Dict[str, Any]] = []
    cap_escalation = False
    for name in sorted(set(old_s["fns"]) | set(new_s["fns"])):
        oe = set(old_s["fns"][name]["effects"]) if name in old_s["fns"] else set()
        ne = set(new_s["fns"][name]["effects"]) if name in new_s["fns"] else set()
        added_e = sorted(ne - oe)
        removed_e = sorted(oe - ne)
        if added_e or removed_e:
            is_pub = bool(
                new_s["fns"].get(name, old_s["fns"].get(name, {})).get("pub", False)
            )
            effect_deltas.append(
                {
                    "fn": name,
                    "pub": is_pub,
                    "added_effects": added_e,
                    "removed_effects": removed_e,
                }
            )
            if added_e:
                cap_escalation = True

    handler_deltas: List[Dict[str, Any]] = []
    for owner in sorted(set(old_s["handlers"]) | set(new_s["handlers"])):
        oh = old_s["handlers"].get(owner, set())
        nh = new_s["handlers"].get(owner, set())
        added_h = sorted(nh - oh)
        removed_h = sorted(oh - nh)
        if added_h or removed_h:
            handler_deltas.append(
                {
                    "owner": owner,
                    "added_handlers": added_h,
                    "removed_handlers": removed_h,
                }
            )
            for item in added_h:
                if item.split(":", 1)[-1] in LIVE_HANDLERS:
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
        or tr_diff["removed"]
        or tr_diff["changed"]
        or im_diff["removed"]
        or cexp_diff["removed"]
        or cexp_diff["changed"]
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
        "pub_traits": tr_diff,
        "pub_impls": im_diff,
        "c_exports": cexp_diff,
        "pub_fns": {"added": fn_added, "removed": fn_removed, "changed": fn_changed},
        "effect_deltas": effect_deltas,
        "handler_deltas": handler_deltas,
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
            f"  effect {d['fn']} (pub={d['pub']}): "
            f"+{d['added_effects']} -{d['removed_effects']}"
        )
    for hd in report.get("handler_deltas", []):
        lines.append(
            f"  handler {hd['owner']}: +{hd['added_handlers']} -{hd['removed_handlers']}"
        )
    if report["ffi_externs"]["added"] or report["ffi_externs"]["removed"]:
        lines.append(
            f"  ffi_externs: +{report['ffi_externs']['added']} "
            f"-{report['ffi_externs']['removed']}"
        )
    pf = report["pub_fns"]
    if pf["added"] or pf["removed"] or pf["changed"]:
        chg = [c["name"] for c in pf["changed"]]
        lines.append(f"  pub_fns: +{pf['added']} -{pf['removed']} ~{chg}")
    for key in (
        "c_exports", "pub_structs", "pub_enums", "pub_consts", "pub_traits", "pub_impls"
    ):
        sec = report[key]
        if sec["added"] or sec["removed"] or sec["changed"]:
            lines.append(f"  {key}: +{sec['added']} -{sec['removed']} ~{sec['changed']}")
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
