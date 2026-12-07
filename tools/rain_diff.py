import json
import pathlib
import sys
from typing import Any, Dict, List, Set, Tuple

from rain_format import render_inline, tokenize_rain


def read_balanced(
    toks: List[Tuple[str, str]], i: int, open_ch: str, close_ch: str
) -> Tuple[List[Tuple[str, str]], int]:
    inner: List[Tuple[str, str]] = []
    if i >= len(toks) or toks[i][1] != open_ch:
        return inner, i
    depth = 1
    i += 1
    while i < len(toks) and depth > 0:
        val = toks[i][1]
        if val == open_ch:
            depth += 1
            inner.append(toks[i])
        elif val == close_ch:
            depth -= 1
            if depth > 0:
                inner.append(toks[i])
        else:
            inner.append(toks[i])
        i += 1
    return inner, i


def read_type_toks(
    toks: List[Tuple[str, str]], i: int
) -> Tuple[List[Tuple[str, str]], int]:
    out: List[Tuple[str, str]] = []
    if i >= len(toks):
        return out, i
    if toks[i][1] == "fn":
        out.append(toks[i])
        i += 1
        if i < len(toks) and toks[i][1] == "(":
            args, i = read_balanced(toks, i, "(", ")")
            out.append(("PUNCT", "("))
            out.extend(args)
            out.append(("PUNCT", ")"))
        if i < len(toks) and toks[i][1] == "->":
            out.append(toks[i])
            i += 1
            rt, i = read_type_toks(toks, i)
            out.extend(rt)
        return out, i
    out.append(toks[i])
    i += 1
    if i < len(toks) and toks[i][1] == "(":
        args, i = read_balanced(toks, i, "(", ")")
        out.append(("PUNCT", "("))
        out.extend(args)
        out.append(("PUNCT", ")"))
    return out, i


def scan_block_fns(
    body: List[Tuple[str, str]],
    prefix: str,
    is_pub_block: bool,
    fns: Dict[str, Dict[str, Any]],
) -> None:
    i = 0
    n = len(body)
    while i < n:
        is_ext = False
        if body[i][1] == "extern" and i + 1 < n and body[i + 1][1] == "fn":
            is_ext = True
            i += 1
        if body[i][1] == "fn" and i + 1 < n:
            fname = body[i + 1][1]
            i += 2
            gstr = ""
            if i < n and body[i][1] == "[":
                gp, i = read_balanced(body, i, "[", "]")
                gstr = f"[{render_inline(gp)}]"
            params, i = read_balanced(body, i, "(", ")")
            ret_str = "Unit"
            if i < n and body[i][1] == "->":
                i += 1
                rt, i = read_type_toks(body, i)
                ret_str = render_inline(rt)
            effs: List[str] = []
            if i < n and body[i][1] == "with":
                i += 1
                while i < n and body[i][0] == "UPPER":
                    effs.append(body[i][1])
                    i += 1
                    if i < n and body[i][1] == ",":
                        i += 1
                    else:
                        break
            effs_sorted = sorted(set(effs))
            if not is_ext and i < n and body[i][1] == "{":
                _, i = read_balanced(body, i, "{", "}")
            sig = f"fn {fname}{gstr}({render_inline(params)}) -> {ret_str}"
            if effs_sorted:
                sig += " with " + ", ".join(effs_sorted)
            fns[f"{prefix}.{fname}"] = {
                "pub": is_pub_block,
                "extern": is_ext,
                "in_block": True,
                "sig": sig,
                "effects": effs_sorted,
            }
            continue
        i += 1


def parse_module_surface(path: pathlib.Path) -> Dict[str, Any]:
    raw_toks = tokenize_rain(path.read_text(), forbid_comments=False)
    toks = [t for t in raw_toks if t[0] not in ("NL", "COMMENT")]
    n = len(toks)
    mod_name = ""
    pub_structs: Dict[str, str] = {}
    pub_enums: Dict[str, str] = {}
    pub_consts: Dict[str, str] = {}
    pub_traits: Dict[str, str] = {}
    pub_impls: Dict[str, str] = {}
    private_names: Set[str] = set()
    impls = []
    fns: Dict[str, Dict[str, Any]] = {}
    ffi_externs: Set[str] = set()
    top_stops = {
        "module", "import", "pub", "derive", "value", "linear", "arena",
        "wire", "struct", "enum", "const", "trait", "impl", "extern", "fn", "test",
    }

    i = 0
    while i < n:
        is_pub = False
        derives: List[str] = []
        if toks[i][1] == "derive" and i + 1 < n and toks[i + 1][1] == "(":
            dtoks, i = read_balanced(toks, i + 1, "(", ")")
            derives = [t[1] for t in dtoks if t[0] == "UPPER"]
            if i >= n:
                break
        if toks[i][1] == "pub":
            is_pub = True
            i += 1
            if i >= n:
                break
        if not derives and toks[i][1] == "derive" and i + 1 < n and toks[i + 1][1] == "(":
            dtoks, i = read_balanced(toks, i + 1, "(", ")")
            derives = [t[1] for t in dtoks if t[0] == "UPPER"]
            if i >= n:
                break
        v = toks[i][1]
        if v == "module" and i + 1 < n:
            mod_name = toks[i + 1][1]
            i += 2
            continue
        if v == "import" and i + 1 < n:
            i += 2
            while i + 1 < n and toks[i][1] == ".":
                i += 2
            continue
        if v == "trait" and i + 1 < n:
            tname = toks[i + 1][1]
            i += 2
            body, i = read_balanced(toks, i, "{", "}")
            scan_block_fns(body, f"trait {tname}", is_pub, fns)
            if is_pub:
                pub_traits[tname] = f"trait {tname} {{ {render_inline(body)} }}"
            else:
                private_names.add(tname)
            continue
        if v == "impl" and i + 3 < n:
            tname = toks[i + 1][1]
            i += 2
            if i < n and toks[i][1] == "for":
                i += 1
            ty_toks, i = read_type_toks(toks, i)
            body, i = read_balanced(toks, i, "{", "}")
            key = f"{tname} for {render_inline(ty_toks)}"
            impls.append((key, {tname, *(v for _, v in ty_toks)}, body))
            continue
        if v == "test" and i + 1 < n:
            i += 2
            if i < n and toks[i][1] == "{":
                _, i = read_balanced(toks, i, "{", "}")
            continue
        skind = ""
        if v in ("value", "linear", "arena") and i + 1 < n and toks[i + 1][1] == "struct":
            skind = v
            i += 1
            v = toks[i][1]
        elif (
            v == "wire"
            and i + 4 < n
            and toks[i + 1][1] == "("
            and toks[i + 3][1] == ")"
            and toks[i + 4][1] == "struct"
        ):
            skind = f"wire({toks[i + 2][1]})"
            i += 4
            v = toks[i][1]
        if v == "struct" and i + 1 < n:
            sname = toks[i + 1][1]
            i += 2
            gstr = ""
            if i < n and toks[i][1] == "[":
                gp, i = read_balanced(toks, i, "[", "]")
                gstr = f"[{render_inline(gp)}]"
            body, i = read_balanced(toks, i, "{", "}")
            if is_pub:
                pfx = f"{skind} " if skind else ""
                pub_structs[sname] = f"{pfx}struct {sname}{gstr} {{ {render_inline(body)} }}"
                for dtr in derives:
                    dkey = f"{dtr} for {sname}{gstr}"
                    pub_impls[dkey] = f"impl {dkey}"
            else:
                private_names.add(sname)
            continue
        if v == "enum" and i + 1 < n:
            ename = toks[i + 1][1]
            i += 2
            gstr = ""
            if i < n and toks[i][1] == "[":
                gp, i = read_balanced(toks, i, "[", "]")
                gstr = f"[{render_inline(gp)}]"
            body, i = read_balanced(toks, i, "{", "}")
            if is_pub:
                pub_enums[ename] = f"enum {ename}{gstr} {{ {render_inline(body)} }}"
                for dtr in derives:
                    dkey = f"{dtr} for {ename}{gstr}"
                    pub_impls[dkey] = f"impl {dkey}"
            else:
                private_names.add(ename)
            continue
        if v == "const" and i + 2 < n and toks[i + 2][1] == ":":
            cname = toks[i + 1][1]
            i += 3
            ty_toks, i = read_type_toks(toks, i)
            if i < n and toks[i][1] == "=":
                i += 1
            val_toks: List[Tuple[str, str]] = []
            pdepth = 0
            bdepth = 0
            while i < n:
                tv = toks[i][1]
                if pdepth == 0 and bdepth == 0 and tv in top_stops:
                    break
                if tv in ("(", "["):
                    pdepth += 1
                elif tv in (")", "]"):
                    pdepth = max(0, pdepth - 1)
                elif tv == "{":
                    bdepth += 1
                elif tv == "}":
                    bdepth = max(0, bdepth - 1)
                val_toks.append(toks[i])
                i += 1
            if is_pub:
                pub_consts[cname] = (
                    f"const {cname}: {render_inline(ty_toks)} = {render_inline(val_toks)}"
                )
            continue
        is_extern = False
        if v == "extern" and i + 1 < n and toks[i + 1][1] == "fn":
            is_extern = True
            i += 1
            v = "fn"
        if v == "fn" and i + 1 < n:
            fname = toks[i + 1][1]
            i += 2
            gstr = ""
            if i < n and toks[i][1] == "[":
                gp, i = read_balanced(toks, i, "[", "]")
                gstr = f"[{render_inline(gp)}]"
            params, i = read_balanced(toks, i, "(", ")")
            ret_str = "Unit"
            if i < n and toks[i][1] == "->":
                i += 1
                rt, i = read_type_toks(toks, i)
                ret_str = render_inline(rt)
            effs: List[str] = []
            if i < n and toks[i][1] == "with":
                i += 1
                while i < n and toks[i][0] == "UPPER":
                    effs.append(toks[i][1])
                    i += 1
                    if i < n and toks[i][1] == ",":
                        i += 1
                    else:
                        break
            effs_sorted = sorted(set(effs))
            if not is_extern and i < n and toks[i][1] == "{":
                _, i = read_balanced(toks, i, "{", "}")
            if is_extern and "Ffi" in effs_sorted:
                ffi_externs.add(fname)
            sig = f"fn {fname}{gstr}({render_inline(params)}) -> {ret_str}"
            if effs_sorted:
                sig += " with " + ", ".join(effs_sorted)
            fns[fname] = {
                "pub": is_pub,
                "extern": is_extern,
                "sig": sig,
                "effects": effs_sorted,
            }
            continue
        i += 1

    for key, names, body in impls:
        visible = not (names & private_names)
        scan_block_fns(body, f"impl {key}", visible, fns)
        if visible:
            pub_impls[key] = f"impl {key}"
    return {
        "module": mod_name,
        "pub_structs": pub_structs,
        "pub_enums": pub_enums,
        "pub_consts": pub_consts,
        "pub_traits": pub_traits,
        "pub_impls": pub_impls,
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
    tr_diff = diff_dict_surface(old_s["pub_traits"], new_s["pub_traits"])
    im_diff = diff_dict_surface(old_s["pub_impls"], new_s["pub_impls"])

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
    all_fn_names = sorted(set(old_s["fns"].keys()) | set(new_s["fns"].keys()))
    for name in all_fn_names:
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
            f"  effect {d['fn']} (pub={d['pub']}): "
            f"+{d['added_effects']} -{d['removed_effects']}"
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
    for key in ("pub_structs", "pub_enums", "pub_consts", "pub_traits", "pub_impls"):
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
