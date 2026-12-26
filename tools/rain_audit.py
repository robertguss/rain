import copy
import hashlib
import json
import pathlib
import subprocess
import sys
import tempfile
from typing import Any, Dict, List, Optional, Set, Tuple

sys.dont_write_bytecode = True

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import rain as rain_cli
import rain_diff
import rain_ffi

TCB_COMPONENTS: List[str] = [
    "rainc (C17 Stage-0 compiler: src/)",
    "runtime (C17 archive: runtime/)",
    "host C toolchain (clang, ar, linker)",
    "host libc, OS kernel, and hardware",
]


def file_sha256(path: pathlib.Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run_check_step(
    entry: pathlib.Path,
    emit_certs: bool,
    forbid_comments: bool,
    target: str = "native",
) -> Tuple[bool, int, List[str], Optional[pathlib.Path], Optional[tempfile.TemporaryDirectory]]:
    cert_dir: Optional[tempfile.TemporaryDirectory] = None
    cert_file: Optional[pathlib.Path] = None
    cmd = [sys.executable, "-B", str(TOOLS_DIR / "rain.py"), "check", "--json"]
    if target != "native":
        cmd += ["--target", target]
    if forbid_comments:
        cmd.append("--forbid-comments")
    if emit_certs:
        cert_dir = tempfile.TemporaryDirectory(prefix="rain-audit-certs-")
        cert_file = pathlib.Path(cert_dir.name) / "audit.certs.json"
        cmd += ["--emit-certs", str(cert_file)]
    cmd.append(str(entry))
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        err_txt = (res.stdout + "\n" + res.stderr).strip()
        return False, 0, [f"rain check failed: {err_txt[:400]}"], cert_file, cert_dir
    sites = 0
    if cert_file is not None and cert_file.is_file():
        data = json.loads(cert_file.read_text(encoding="utf-8"))
        sites = len(data) if isinstance(data, list) else 0
    return True, sites, [], cert_file, cert_dir


def verify_lean_certs(
    cert_file: pathlib.Path, source_path: Optional[pathlib.Path] = None
) -> Tuple[bool, Optional[str]]:
    checker = REPO_ROOT / "formal" / "check_certs.py"
    if not checker.is_file():
        return False, f"Lean certificate checker not found at {checker}"
    cmd = [sys.executable, "-B", str(checker)]
    if source_path is not None:
        cmd += ["--source", str(source_path)]
    cmd.append(str(cert_file))
    res = subprocess.run(cmd, capture_output=True, text=True)
    if res.returncode != 0:
        msg = (res.stderr or res.stdout).strip()
        return False, f"Lean certificate check failed: {msg[:400]}"
    return True, None


def audit_ffi_manifests(
    entry: pathlib.Path,
    externs_by_mod: Dict[pathlib.Path, List[str]],
    manifest_arg: Optional[pathlib.Path],
) -> Tuple[List[Dict[str, Any]], List[str]]:
    needed: List[str] = []
    for syms in externs_by_mod.values():
        for sym in syms:
            if sym not in needed:
                needed.append(sym)
    if not needed and manifest_arg is None:
        return [], []
    errors: List[str] = []
    try:
        resolved = rain_cli.resolve_ffi_manifests(entry, externs_by_mod, needed, manifest_arg)
    except SystemExit:
        return [], [f"missing or unpinned rain.ffi.json for FFI extern(s): {', '.join(needed)}"]
    out: List[Dict[str, Any]] = []
    for mpath, syms in resolved:
        is_root = rain_cli.is_root_ffi_manifest(entry, mpath, manifest_arg)
        try:
            raw_spec = json.loads(mpath.read_text(encoding="utf-8"))
        except (OSError, ValueError) as exc:
            errors.append(f"invalid FFI manifest {mpath}: {exc}")
            continue
        if not isinstance(raw_spec, dict):
            errors.append(f"invalid FFI manifest {mpath}: expected JSON object")
            continue
        raw_fws = raw_spec.get("frameworks", [])
        fws: List[str] = []
        if not isinstance(raw_fws, list):
            errors.append(f"invalid FFI frameworks in {mpath}: expected array")
        else:
            for fw in raw_fws:
                if not isinstance(fw, str) or not rain_cli.FFI_FRAMEWORK_RE.fullmatch(fw):
                    errors.append(f"invalid FFI framework {fw!r} in {mpath}")
                elif fw not in fws:
                    fws.append(fw)
        spec_copy = copy.deepcopy(raw_spec)
        try:
            _, mismatches = rain_ffi.pin_manifest_data(mpath.parent, spec_copy)
        except SystemExit:
            errors.append(f"FFI manifest pin check failed for {mpath}")
            continue
        libs_out: List[Dict[str, Any]] = []
        for lib in raw_spec.get("libraries", []):
            if not isinstance(lib, dict):
                continue
            lname = str(lib.get("name", ""))
            profile = lib.get("profile", "strict")
            if not isinstance(profile, str) or profile not in rain_cli.FFI_PROFILES:
                errors.append(f"invalid FFI profile {profile!r} for '{lname}' in {mpath}")
                profile = str(profile)
            elif profile == "native_init" and not is_root:
                errors.append(
                    f"FFI dependency manifest {mpath} uses forbidden profile"
                    f" 'native_init' on library '{lname}' (root-only)"
                )
            src_or_arc = lib.get("source") or lib.get("archive") or ""
            raw_hdrs = lib.get("headers")
            libs_out.append({
                "name": lname,
                "profile": profile,
                "artifact": str(src_or_arc),
                "sha256": str(lib.get("sha256", "")),
                "headers": dict(raw_hdrs) if isinstance(raw_hdrs, dict) else {},
            })
        pinned_ok = len(mismatches) == 0
        if not pinned_ok:
            errors.append(f"FFI SHA-256 mismatch in {mpath}: {', '.join(mismatches)}")
        out.append({
            "path": str(mpath),
            "sha256": file_sha256(mpath),
            "is_root": is_root,
            "symbols": sorted(syms),
            "frameworks": fws,
            "pinned_ok": pinned_ok,
            "mismatches": mismatches,
            "libraries": libs_out,
        })
    return out, errors


def runtime_sources_sha256(names: Tuple[str, ...]) -> str:
    h = hashlib.sha256()
    for name in sorted(names):
        p = rain_cli.RUNTIME_DIR / name
        if p.is_file():
            h.update(name.encode("utf-8"))
            h.update(b"\0")
            h.update(p.read_bytes())
    return h.hexdigest()


def compute_trust_receipt(
    entry_path: pathlib.Path,
    emit_certs: bool = False,
    verify_lean: bool = False,
    forbid_comments: bool = False,
    ffi_manifest: Optional[pathlib.Path] = None,
    binary_path: Optional[pathlib.Path] = None,
    target: str = "native",
) -> Dict[str, Any]:
    if target not in rain_cli.VALID_TARGETS:
        raise ValueError(f"unsupported target '{target}'")
    entry = entry_path.resolve()
    if not entry.is_file():
        raise ValueError(f"Rain source file not found: {entry}")
    bin_info: Optional[Dict[str, str]] = None
    if binary_path is not None:
        bres = binary_path.resolve()
        if not bres.is_file():
            raise ValueError(f"Binary artifact not found: {bres}")
        bin_info = {"path": str(bres), "sha256": file_sha256(bres)}
    need_certs = emit_certs or verify_lean
    root = rain_cli.cache_root()
    rainc = rain_cli.ensure_rainc(root, sanitize=False)
    pinned = rain_cli.pin_rainc(root, rainc)
    order, _ = rain_cli.collect_module_order(entry)
    check_ok, sites_emitted, errors, cert_file, cert_dir = run_check_step(
        entry, emit_certs=need_certs, forbid_comments=forbid_comments, target=target
    )
    lean_verified = False
    try:
        if check_ok and verify_lean and cert_file is not None:
            lean_ok, lean_err = verify_lean_certs(cert_file, source_path=entry)
            lean_verified = lean_ok
            if not lean_ok and lean_err:
                errors.append(lean_err)
    finally:
        if cert_dir is not None:
            cert_dir.cleanup()

    modules_out: List[Dict[str, Any]] = []
    os_handlers: List[Dict[str, str]] = []
    ffi_handlers: List[Dict[str, str]] = []
    mock_handlers: List[Dict[str, str]] = []
    test_handlers: List[Dict[str, str]] = []
    ambient_stdout: List[Dict[str, Any]] = []
    ambient_stdout_in_exports: List[Dict[str, Any]] = []
    panic_fns: List[str] = []
    c_exports: List[str] = []
    uncaught_in_exports: List[str] = []
    uncaught_in_main = False
    externs_by_mod: Dict[pathlib.Path, List[str]] = {}
    all_externs: List[str] = []

    for mod in order:
        surf = rain_diff.extract_module_surface(mod, strict=False)
        mname = surf.get("module") or mod.stem
        modules_out.append({
            "name": mname,
            "path": str(mod),
            "sha256": file_sha256(mod),
        })
        seen_h: Set[Tuple[str, str, str, bool]] = set()
        for h in surf.get("handler_records", []):
            owner = str(h.get("owner", ""))
            eff = str(h.get("effect", ""))
            hname = str(h.get("handler", ""))
            in_t = bool(h.get("in_test", False))
            key = (owner, eff, hname, in_t)
            if key in seen_h:
                continue
            seen_h.add(key)
            rec = {"module": mname, "owner": owner, "effect": eff, "handler": hname}
            if in_t:
                test_handlers.append(rec)
            elif hname in rain_diff.FFI_HANDLERS:
                ffi_handlers.append(rec)
            elif hname in rain_diff.LIVE_HANDLERS:
                os_handlers.append(rec)
            else:
                mock_handlers.append(rec)
        mod_exports: Set[str] = set()
        for fn_name, meta in sorted(surf.get("fns", {}).items()):
            is_cexp = mod == entry and bool(meta.get("c_export", False))
            if is_cexp:
                c_exports.append(fn_name)
                mod_exports.add(fn_name)
            effs = meta.get("effects", [])
            if "Panic" in effs:
                panic_fns.append(f"{mname}.{fn_name}")
                if mod == entry and fn_name == "main":
                    uncaught_in_main = True
                if is_cexp:
                    uncaught_in_exports.append(fn_name)
        for ao in surf.get("ambient_stdout", []):
            if ao.get("in_test", False):
                continue
            owner = str(ao.get("owner", ""))
            arec = {
                "module": mname,
                "owner": owner,
                "builtin": str(ao.get("builtin", "")),
                "line": int(ao.get("line", 0)),
            }
            ambient_stdout.append(arec)
            if owner in mod_exports:
                ambient_stdout_in_exports.append(arec)
        syms = rain_cli.scan_ffi_externs(rainc, mod, root, pinned)
        if syms:
            externs_by_mod[mod] = syms
            for s in syms:
                if s not in all_externs:
                    all_externs.append(s)

    rain_cli.enforce_lru(root, pinned)
    ffi_manifests, ffi_errors = audit_ffi_manifests(entry, externs_by_mod, ffi_manifest)
    errors.extend(ffi_errors)

    all_frameworks: List[str] = []
    native_init_libs: List[Dict[str, str]] = []
    for mf in ffi_manifests:
        for fw in mf.get("frameworks", []):
            if fw not in all_frameworks:
                all_frameworks.append(fw)
        for lib in mf.get("libraries", []):
            if lib.get("profile") == "native_init":
                native_init_libs.append({
                    "manifest": mf["path"],
                    "library": lib["name"],
                    "artifact": lib["artifact"],
                })

    tcb = list(TCB_COMPONENTS)
    if all_externs:
        tcb.append(f"linked foreign C code ({len(all_externs)} extern symbol(s))")
    if all_frameworks:
        tcb.append(f"macOS system frameworks ({', '.join(all_frameworks)})")
    if native_init_libs:
        names = ", ".join(item["library"] for item in native_init_libs)
        tcb.append(f"pre-main native_init constructors ({names})")
    if verify_lean:
        tcb.append(
            "Lean v4.36.0 evaluator (lean --run via formal/check_certs.py "
            "over kernel-verified RainCore.olean)"
        )

    ok = check_ok and len(errors) == 0
    return {
        "schema": "rain.trust_receipt.v1",
        "artifact_scope": "binary_audit" if bin_info is not None else "source_audit",
        "ok": ok,
        "rain_version": rain_cli.RAIN_VERSION,
        "entry": str(entry),
        "entry_sha256": file_sha256(entry),
        "binary": bin_info,
        "toolchain": {
            "target": target,
            "rainc_sha256": file_sha256(rainc),
            "runtime_core_sha256": runtime_sources_sha256(rain_cli.CORE_RUNTIME_NAMES),
            "runtime_os_sha256": runtime_sources_sha256(rain_cli.OS_RUNTIME_NAMES),
        },
        "c_exports": sorted(c_exports),
        "modules": modules_out,
        "os_handlers": sorted(os_handlers, key=lambda r: (r["module"], r["owner"], r["effect"])),
        "ffi_handlers": sorted(ffi_handlers, key=lambda r: (r["module"], r["owner"], r["effect"])),
        "mock_handlers": sorted(
            mock_handlers, key=lambda r: (r["module"], r["owner"], r["effect"])
        ),
        "test_handlers": sorted(
            test_handlers, key=lambda r: (r["module"], r["owner"], r["effect"])
        ),
        "ambient_stdout": ambient_stdout,
        "ambient_stdout_in_exports": ambient_stdout_in_exports,
        "panic_sites": {
            "functions_with_panic": sorted(panic_fns),
            "uncaught_in_main": uncaught_in_main,
            "uncaught_in_exports": sorted(uncaught_in_exports),
        },
        "ffi": {
            "extern_symbols": sorted(all_externs),
            "frameworks": all_frameworks,
            "native_init_libraries": native_init_libs,
            "manifests": ffi_manifests,
        },
        "wuffs_certs": {
            "checked": check_ok,
            "certs_emitted": need_certs and check_ok,
            "sites_emitted": sites_emitted,
            "lean_verified": lean_verified,
        },
        "tcb": tcb,
        "errors": errors,
    }


def print_receipt_text(receipt: Dict[str, Any]) -> None:
    status = "OK" if receipt["ok"] else "FAIL"
    print(f"AUDIT {status} {receipt['entry']} (rain {receipt['rain_version']})")
    print(f"  entry_sha256 : {receipt['entry_sha256'][:16]}...")
    print(f"  modules      : {len(receipt['modules'])}")
    if receipt.get("c_exports"):
        print(f"  c_exports    : {', '.join(receipt['c_exports'])}")
    handlers = receipt["os_handlers"]
    if handlers:
        hlist = ", ".join(f"{h['effect']}:{h['handler']}({h['owner']})" for h in handlers)
    else:
        hlist = "none"
    print(f"  os_handlers  : {hlist}")
    if receipt.get("ffi_handlers"):
        flist = ", ".join(
            f"{h['effect']}:{h['handler']}({h['owner']})" for h in receipt["ffi_handlers"]
        )
        print(f"  ffi_handlers : {flist}")
    if receipt.get("ambient_stdout"):
        print(
            f"  stdout_calls : {len(receipt['ambient_stdout'])} ambient print_* site(s)"
            f" (in_exports={len(receipt.get('ambient_stdout_in_exports', []))})"
        )
    pinfo = receipt["panic_sites"]
    pfns = pinfo["functions_with_panic"]
    print(
        f"  panic_sites  : {len(pfns)} function(s)"
        f" (uncaught_in_main={str(pinfo['uncaught_in_main']).lower()})"
    )
    ffi = receipt["ffi"]
    syms = ffi["extern_symbols"]
    if syms:
        all_pin = all(m["pinned_ok"] for m in ffi["manifests"]) and len(ffi["manifests"]) > 0
        print(f"  ffi_externs  : {', '.join(syms)} (pinned_ok={str(all_pin).lower()})")
    else:
        print("  ffi_externs  : none")
    if ffi.get("frameworks"):
        print(f"  frameworks   : {', '.join(ffi['frameworks'])}")
    if ffi.get("native_init_libraries"):
        names = ", ".join(item["library"] for item in ffi["native_init_libraries"])
        print(
            f"  WARNING      : pre-main native_init constructors enabled for root FFI"
            f" library: {names}"
        )
    wc = receipt["wuffs_certs"]
    print(
        f"  wuffs_certs  : checked={str(wc['checked']).lower()}"
        f" sites={wc['sites_emitted']} lean_verified={str(wc['lean_verified']).lower()}"
    )
    print(f"  tcb          : {'; '.join(receipt['tcb'])}")
    for err in receipt["errors"]:
        print(f"  error        : {err}", file=sys.stderr)


def audit_fail(as_json: bool, message: str, rc: int) -> int:
    if as_json:
        print(json.dumps({"ok": False, "error": message, "errors": [message]}))
    else:
        print(message, file=sys.stderr)
    return rc


def main(argv: Optional[List[str]] = None) -> int:
    raw = sys.argv[1:] if argv is None else argv
    want_json = "--json" in raw
    as_json = False
    emit_certs = False
    verify_lean = False
    forbid_comments = False
    ffi_manifest: Optional[pathlib.Path] = None
    binary_path: Optional[pathlib.Path] = None
    target = "native"
    files: List[str] = []
    i = 0
    while i < len(raw):
        tok = raw[i]
        if tok == "--json":
            as_json = True
            i += 1
        elif tok == "--certs":
            emit_certs = True
            i += 1
        elif tok == "--verify-lean":
            verify_lean = True
            i += 1
        elif tok == "--forbid-comments":
            forbid_comments = True
            i += 1
        elif tok == "--ffi" and i + 1 < len(raw):
            ffi_manifest = pathlib.Path(raw[i + 1])
            i += 2
        elif tok == "--binary" and i + 1 < len(raw):
            binary_path = pathlib.Path(raw[i + 1])
            i += 2
        elif tok == "--target" and i + 1 < len(raw):
            target = raw[i + 1]
            i += 2
        elif tok.startswith("--"):
            return audit_fail(want_json, f"rain audit: unknown option '{tok}'", 2)
        else:
            files.append(tok)
            i += 1
    if len(files) > 1:
        return audit_fail(
            as_json,
            "usage: rain audit [--json] [--certs] [--verify-lean] "
            "[--ffi FILE] [--binary PATH] [--target TARGET] [FILE]",
            2,
        )
    if files:
        entry = pathlib.Path(files[0])
    else:
        default_entry = rain_cli.default_project_entry()
        if default_entry is None:
            return audit_fail(as_json, "rain audit: expected a .rain file or rain.toml project", 2)
        entry = default_entry
    try:
        receipt = compute_trust_receipt(
            entry,
            emit_certs=emit_certs,
            verify_lean=verify_lean,
            forbid_comments=forbid_comments,
            ffi_manifest=ffi_manifest,
            binary_path=binary_path,
            target=target,
        )
    except (OSError, ValueError) as exc:
        return audit_fail(as_json, f"rain audit: {exc}", 1)
    if as_json:
        print(json.dumps(receipt, indent=2))
    else:
        print_receipt_text(receipt)
    return 0 if receipt["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
