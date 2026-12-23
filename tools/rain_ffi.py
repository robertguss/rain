import hashlib
import json
import os
import pathlib
import re
import sys
import tempfile
from typing import Any, List, Tuple

sys.dont_write_bytecode = True

FFI_FRAMEWORK_RE = re.compile(r"[A-Za-z][A-Za-z0-9_]{0,127}")
FFI_PROFILES = ("strict", "native_init")


def fail(message: str, code: int = 1) -> None:
    print(message, file=sys.stderr)
    raise SystemExit(code)


def locate_ffi_manifest(target: pathlib.Path | None, repo_root: pathlib.Path) -> pathlib.Path:
    import rain_pkg

    if target is None:
        cwd = pathlib.Path.cwd()
        direct = cwd / "rain.ffi.json"
        if direct.is_file():
            return direct.resolve()
        mdir = rain_pkg.find_manifest_dir(cwd, repo_root)
        if mdir is not None and (mdir / "rain.ffi.json").is_file():
            return (mdir / "rain.ffi.json").resolve()
        fail(f"no rain.ffi.json found near {cwd}")
    if target.is_dir():
        cand = target / "rain.ffi.json"
        if cand.is_file():
            return cand.resolve()
        fail(f"no rain.ffi.json found in {target}")
    if target.is_file():
        return target.resolve()
    fail(f"FFI manifest not found: {target}")
    return target


def safe_rel_file(base_dir: pathlib.Path, rel: Any, label: str) -> pathlib.Path:
    if not isinstance(rel, str) or not rel or "\x00" in rel:
        fail(f"invalid FFI {label} path {rel!r}")
    try:
        resolved = (base_dir / rel).resolve()
    except (OSError, RuntimeError) as exc:
        fail(f"invalid FFI {label} path {rel!r}: {exc}")
    if not resolved.is_relative_to(base_dir):
        fail(f"FFI {label} path escapes manifest directory: {rel}")
    if not resolved.is_file():
        fail(f"FFI {label} file not found: {resolved}")
    return resolved


def pin_manifest_data(base_dir: pathlib.Path, spec: dict) -> Tuple[int, List[str]]:
    raw_fws = spec.get("frameworks", [])
    if not isinstance(raw_fws, list):
        fail("FFI frameworks must be an array of framework names")
    for fw in raw_fws:
        if not isinstance(fw, str) or not FFI_FRAMEWORK_RE.fullmatch(fw):
            fail(f"invalid FFI framework name {fw!r}")
    libs = spec.get("libraries", [])
    if not isinstance(libs, list):
        fail("FFI libraries must be an array")
    mismatches: List[str] = []
    for lib in libs:
        if not isinstance(lib, dict):
            fail("FFI libraries entries must be objects")
        name = lib.get("name", "<unnamed>")
        profile = lib.get("profile", "strict")
        if not isinstance(profile, str) or profile not in FFI_PROFILES:
            fail(f"FFI library '{name}' has invalid profile {profile!r}")
        choices = [k for k in ("source", "archive") if lib.get(k) not in (None, "")]
        if len(choices) != 1:
            fail(f"FFI library '{name}' must specify one 'source' or 'archive' path")
        kind = choices[0]
        target = safe_rel_file(base_dir, lib[kind], f"library '{name}' {kind}")
        if kind == "source" and target.suffix not in (".c", ".m"):
            fail(f"FFI library '{name}' source must end in .c or .m: {lib[kind]}")
        got = hashlib.sha256(target.read_bytes()).hexdigest()
        old = lib.get("sha256")
        if not isinstance(old, str) or old.lower() != got:
            mismatches.append(f"{name} ({lib[kind]})")
            lib["sha256"] = got
        raw_hdrs = lib.get("headers")
        if raw_hdrs is not None:
            if not isinstance(raw_hdrs, dict):
                fail(f"FFI library '{name}' headers must be an object of path: sha256")
            for rel in list(raw_hdrs.keys()):
                hp = safe_rel_file(base_dir, rel, f"library '{name}' header")
                hgot = hashlib.sha256(hp.read_bytes()).hexdigest()
                hold = raw_hdrs.get(rel)
                if not isinstance(hold, str) or hold.lower() != hgot:
                    mismatches.append(f"{name} header {rel}")
                    raw_hdrs[rel] = hgot
    return len(libs), mismatches


def write_manifest_atomic(manifest_path: pathlib.Path, spec: dict) -> None:
    text = json.dumps(spec, indent=2) + "\n"
    stream = tempfile.NamedTemporaryFile(
        "w", dir=manifest_path.parent, delete=False, encoding="utf-8"
    )
    try:
        with stream:
            stream.write(text)
        os.chmod(stream.name, 0o644)
        os.replace(stream.name, manifest_path)
    finally:
        pathlib.Path(stream.name).unlink(missing_ok=True)


def main(args: List[str], repo_root: pathlib.Path) -> int:
    if not args or args[0] != "pin":
        print("usage: rain ffi pin [--check] [MANIFEST_OR_DIR]", file=sys.stderr)
        return 2
    check_only = False
    targets: List[str] = []
    for tok in args[1:]:
        if tok == "--check":
            check_only = True
        elif tok.startswith("--"):
            print(f"rain ffi pin: unknown option '{tok}'", file=sys.stderr)
            return 2
        else:
            targets.append(tok)
    if len(targets) > 1:
        print("rain ffi pin: expected at most one MANIFEST_OR_DIR", file=sys.stderr)
        return 2
    target = pathlib.Path(targets[0]) if targets else None
    manifest_path = locate_ffi_manifest(target, repo_root)
    try:
        spec = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as exc:
        fail(f"invalid FFI manifest {manifest_path}: {exc}")
    if not isinstance(spec, dict):
        fail(f"FFI manifest {manifest_path} must be a JSON object")
    count, mismatches = pin_manifest_data(manifest_path.parent, spec)
    if check_only:
        if mismatches:
            print(
                f"FFI SHA-256 out of date in {manifest_path}: {', '.join(mismatches)}",
                file=sys.stderr,
            )
            return 1
        print(f"OK {manifest_path} ({count} libraries)")
        return 0
    write_manifest_atomic(manifest_path, spec)
    print(f"PINNED {manifest_path} ({count} libraries)")
    return 0
