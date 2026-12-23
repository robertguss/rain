import hashlib
import json
import os
import pathlib
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import tomllib
import urllib.parse
from typing import Dict, List, Optional, Tuple

sys.dont_write_bytecode = True

REV_RE = re.compile(r"^[0-9a-fA-F]{40}$")
HASH_RE = re.compile(r"[0-9a-f]{64}")


def fail(message: str) -> None:
    print(message, file=sys.stderr)
    raise SystemExit(1)


def walk_error(exc: OSError) -> None:
    raise exc


def toml_quote(text: str) -> str:
    return json.dumps(text, ensure_ascii=False).replace("\x7f", "\\u007f")


BUILD_INPUT_NAMES = {"rain.toml", "rain.lock", "rain.ffi.json"}
BUILD_INPUT_EXTS = {".rain", ".c", ".m", ".h", ".a"}


def ffi_referenced_files(root: pathlib.Path, manifest_path: pathlib.Path) -> set[pathlib.Path]:
    refs: set[pathlib.Path] = set()
    try:
        spec = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return refs
    if not isinstance(spec, dict):
        return refs
    base = manifest_path.parent
    libs = spec.get("libraries", [])
    if not isinstance(libs, list):
        return refs
    for lib in libs:
        if not isinstance(lib, dict):
            continue
        for key in ("source", "archive"):
            rel = lib.get(key)
            if isinstance(rel, str) and rel and "\x00" not in rel:
                cand = pathlib.Path(os.path.normpath(base / rel))
                if cand.is_relative_to(root):
                    refs.add(cand)
        hdrs = lib.get("headers")
        if isinstance(hdrs, dict):
            for rel in hdrs:
                if isinstance(rel, str) and rel and "\x00" not in rel:
                    cand = pathlib.Path(os.path.normpath(base / rel))
                    if cand.is_relative_to(root):
                        refs.add(cand)
    return refs


def is_build_input(path: pathlib.Path, extra_refs: set[pathlib.Path]) -> bool:
    return (
        path.name in BUILD_INPUT_NAMES
        or path.suffix in BUILD_INPUT_EXTS
        or pathlib.Path(os.path.normpath(path)) in extra_refs
    )


def hash_pkg_tree(pkg_dir: pathlib.Path) -> str:
    root = pkg_dir.resolve()
    raw_files: List[pathlib.Path] = []
    extra_refs: set[pathlib.Path] = set()
    if not root.is_dir():
        fail(f"package directory not found: {root}")
    for dirpath, dirnames, filenames in os.walk(root, onerror=walk_error):
        dirnames[:] = sorted(d for d in dirnames if d != ".git")
        for dirname in dirnames:
            if (pathlib.Path(dirpath) / dirname).is_symlink():
                fail(f"package tree contains a directory symlink: {dirname}")
        for fname in sorted(filenames):
            if fname == ".git":
                continue
            full = pathlib.Path(dirpath) / fname
            if fname == "rain.ffi.json" and stat.S_ISREG(full.lstat().st_mode):
                extra_refs.update(ffi_referenced_files(root, full))
            raw_files.append(full)
    files: List[Tuple[str, pathlib.Path]] = []
    for full in raw_files:
        if not is_build_input(full, extra_refs):
            continue
        if not stat.S_ISREG(full.lstat().st_mode):
            fail(f"package tree contains a non-regular file: {full.relative_to(root)}")
        files.append((full.relative_to(root).as_posix(), full))
    files.sort(key=lambda pair: pair[0])
    h = hashlib.sha256()
    for rel, full in files:
        rb = rel.encode("utf-8")
        h.update(len(rb).to_bytes(8, "little"))
        h.update(rb)
        with full.open("rb") as stream:
            h.update(os.fstat(stream.fileno()).st_size.to_bytes(8, "little"))
            while block := stream.read(65536):
                h.update(block)
    return h.hexdigest()


def fetch_git_pkg(git_url: str, rev: str, root_cache: pathlib.Path) -> Tuple[pathlib.Path, str]:
    try:
        parts = urllib.parse.urlsplit(git_url)
    except ValueError:
        fail("invalid git dependency URL")
    if parts.password is not None or parts.query or parts.fragment or (
        parts.scheme in ("http", "https") and parts.username is not None
    ):
        fail("use a Git credential helper, not credentials in the dependency URL")
    if not REV_RE.fullmatch(rev):
        print(f"git dependency rev must be a full 40-hex commit SHA, got '{rev}'", file=sys.stderr)
        raise SystemExit(1)
    pkgs_dir = root_cache / "pkgs"
    pkgs_dir.mkdir(parents=True, exist_ok=True)
    idx_file = pkgs_dir / f"rev-{rev.lower()}.txt"
    if idx_file.is_symlink():
        fail("invalid package cache revision index")
    if idx_file.is_file():
        cached_sha = idx_file.read_text().strip()
        if not HASH_RE.fullmatch(cached_sha):
            fail("invalid package cache tree digest")
        cand = pkgs_dir / cached_sha
        if cand.is_symlink():
            fail("invalid package cache tree")
        if cand.is_dir():
            if hash_pkg_tree(cand) != cached_sha:
                fail(f"lockfile integrity mismatch for cached revision {rev}")
            os.utime(cand, None)
            os.utime(idx_file, None)
            return cand, cached_sha
    if os.environ.get("RAIN_PKG_OFFLINE") == "1":
        fail("git dependency is not cached; run rain lock in a trusted workspace")
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="rain-git-", dir=str(pkgs_dir)))
    try:
        git = ["git", "-c", "protocol.allow=never", "-c", "core.hooksPath=/dev/null"]
        for proto in ("https", "http", "ssh", "git", "file"):
            git.extend(["-c", f"protocol.{proto}.allow=always"])
        subprocess.run([*git, "init", "-q"], cwd=tmp, check=True)
        r2 = subprocess.run(
            [*git, "fetch", "--depth=1", "--", git_url, rev],
            cwd=tmp,
            text=True,
            capture_output=True,
        )
        if r2.returncode != 0:
            fail(f"failed to fetch pinned git dependency at {rev}")
        rco = subprocess.run([*git, "checkout", "--detach", "-q", rev], cwd=tmp)
        if rco.returncode != 0:
            fail(f"failed to check out pinned git dependency at {rev}")
        shutil.rmtree(tmp / ".git")
        tree_sha = hash_pkg_tree(tmp)
        dest = pkgs_dir / tree_sha
        try:
            tmp.rename(dest)
        except OSError:
            if dest.is_symlink() or not dest.is_dir() or hash_pkg_tree(dest) != tree_sha:
                fail(f"lockfile integrity mismatch for cached revision {rev}")
        idx_tmp = idx_file.with_suffix(f".{os.getpid()}.tmp")
        idx_tmp.write_text(tree_sha + "\n")
        idx_tmp.replace(idx_file)
        return dest, tree_sha
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def find_manifest_dir(start_dir: pathlib.Path, repo_root: pathlib.Path) -> Optional[pathlib.Path]:
    cur = start_dir.resolve()
    tmp_roots = {pathlib.Path("/tmp").resolve(), pathlib.Path("/").resolve()}
    while True:
        if (cur / "rain.toml").is_file():
            return cur
        if cur == repo_root or (cur / ".git").exists() or cur in tmp_roots or cur.parent == cur:
            return None
        cur = cur.parent


def load_lock_hashes(lock_path: pathlib.Path) -> Dict[str, Tuple[str, str]]:
    try:
        data = tomllib.loads(lock_path.read_text())
    except tomllib.TOMLDecodeError as exc:
        print(f"invalid rain.lock at {lock_path}: {exc}", file=sys.stderr)
        raise SystemExit(1)
    if type(data.get("version")) is not int or data["version"] != 1:
        fail("unsupported rain.lock version")
    out: Dict[str, Tuple[str, str]] = {}
    if not isinstance(data.get("package", []), list):
        fail("invalid rain.lock package list")
    for entry in data.get("package", []):
        if not isinstance(entry, dict):
            fail("invalid rain.lock package")
        name, source, sha = (entry.get(key) for key in ("name", "source", "sha256"))
        if not isinstance(name, str) or name in out or not isinstance(source, str):
            fail("invalid or duplicate rain.lock package")
        if not isinstance(sha, str) or not HASH_RE.fullmatch(sha):
            fail("lockfile integrity mismatch: invalid package digest")
        out[name] = (source, sha)
    return out


def validate_pkg_subdir(pkg: str, raw: object) -> str:
    if not isinstance(raw, str) or not raw or "\x00" in raw or "\\" in raw:
        fail(f"git dependency '{pkg}' has invalid subdir")
    if raw.startswith("/"):
        fail(f"git dependency '{pkg}' subdir must be relative")
    cleaned = raw[:-1] if raw.endswith("/") and len(raw) > 1 else raw
    parts = cleaned.split("/")
    if not parts or any(p in ("", ".", "..") for p in parts):
        fail(f"git dependency '{pkg}' subdir contains invalid path segment")
    return "/".join(parts)


def resolve_pkg_subdir(repo_dir: pathlib.Path, pkg: str, subdir: str) -> pathlib.Path:
    root = repo_dir.resolve()
    cur = root
    for part in subdir.split("/"):
        cur = cur / part
        if cur.is_symlink():
            fail(f"git dependency '{pkg}' subdir traverses symlink: {part}")
    dep_dir = cur.resolve()
    if not dep_dir.is_relative_to(root) or not dep_dir.is_dir():
        fail(f"git dependency '{pkg}' subdir not found: {subdir}")
    return dep_dir


def resolve_manifest_deps(
    manifest_dir: pathlib.Path,
    root_cache: pathlib.Path,
    verify_lock: bool = True,
    require_lock: bool = False,
) -> Tuple[Dict[str, pathlib.Path], List[Tuple[str, str, str]]]:
    manifest = manifest_dir / "rain.toml"
    try:
        data = tomllib.loads(manifest.read_text())
    except tomllib.TOMLDecodeError as exc:
        print(f"invalid rain.toml at {manifest}: {exc}", file=sys.stderr)
        raise SystemExit(1)
    lock_path = manifest_dir / "rain.lock"
    locked = load_lock_hashes(lock_path) if (verify_lock and lock_path.is_file()) else None
    deps: Dict[str, pathlib.Path] = {}
    records: List[Tuple[str, str, str]] = []
    raw_deps = data.get("dependencies", {})
    if not isinstance(raw_deps, dict):
        fail("invalid rain.toml dependencies table")
    if raw_deps and require_lock and locked is None:
        fail(f"transitive dependencies must be locked: run rain lock in {manifest_dir}")
    if locked is not None and set(locked) != set(raw_deps):
        fail("lockfile integrity mismatch: dependencies changed; run rain lock")
    for pkg in sorted(raw_deps.keys()):
        val = raw_deps[pkg]
        if isinstance(val, dict) and set(val) == {"path"} and isinstance(val["path"], str):
            val = val["path"]
        if isinstance(val, str) and val:
            source = f"path:{val}"
        elif (
            isinstance(val, dict)
            and set(val) in ({"git", "rev"}, {"git", "rev", "subdir"})
            and isinstance(val["git"], str)
        ):
            url = val["git"]
            rev = val["rev"]
            if not isinstance(rev, str):
                fail(f"git dependency '{pkg}' missing string rev")
            subdir = validate_pkg_subdir(pkg, val["subdir"]) if "subdir" in val else None
            source = (
                f"git:{url}#{rev.lower()}:{subdir}"
                if subdir is not None
                else f"git:{url}#{rev.lower()}"
            )
        else:
            fail(f"invalid dependency specification for '{pkg}'")
        if locked is not None and source != locked[pkg][0]:
            fail(f"lockfile integrity mismatch for dependency '{pkg}'")
        if isinstance(val, str):
            dep_dir = (manifest_dir / val).resolve()
            if manifest_dir.resolve().is_relative_to(dep_dir):
                fail(f"dependency '{pkg}' cannot contain its own consumer")
            sha = hash_pkg_tree(dep_dir)
        else:
            repo_dir, repo_sha = fetch_git_pkg(val["git"], val["rev"], root_cache)
            if "subdir" in val:
                sub = validate_pkg_subdir(pkg, val["subdir"])
                dep_dir = resolve_pkg_subdir(repo_dir, pkg, sub)
                sha = hash_pkg_tree(dep_dir)
            else:
                dep_dir, sha = repo_dir, repo_sha
        if locked is not None and sha != locked[pkg][1]:
            fail(f"lockfile integrity mismatch for dependency '{pkg}'")
        deps[pkg] = dep_dir
        records.append((pkg, source, sha))
    return deps, records


def write_lockfile(manifest_dir: pathlib.Path, root_cache: pathlib.Path) -> pathlib.Path:
    deps, records = resolve_manifest_deps(manifest_dir, root_cache, verify_lock=False)
    pending = list(deps.values())
    seen = {manifest_dir.resolve()}
    while pending:
        dep = pending.pop()
        if dep not in seen and (dep / "rain.toml").is_file():
            seen.add(dep)
            children, _ = resolve_manifest_deps(dep, root_cache, require_lock=True)
            pending.extend(children.values())
    lines = ["version = 1", ""]
    for name, source, sha in records:
        lines.append("[[package]]")
        lines.append(f"name = {toml_quote(name)}")
        lines.append(f"source = {toml_quote(source)}")
        lines.append(f'sha256 = "{sha}"')
        lines.append("")
    lock_path = manifest_dir / "rain.lock"
    stream = tempfile.NamedTemporaryFile("w", dir=manifest_dir, delete=False, encoding="utf-8")
    try:
        with stream:
            stream.write("\n".join(lines))
        os.chmod(stream.name, 0o644)
        os.replace(stream.name, lock_path)
    finally:
        pathlib.Path(stream.name).unlink(missing_ok=True)
    return lock_path
