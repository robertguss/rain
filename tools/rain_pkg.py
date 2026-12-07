import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import tomllib
from typing import Dict, List, Optional, Tuple

sys.dont_write_bytecode = True

REV_RE = re.compile(r"^[0-9a-fA-F]{40}$")


def hash_pkg_tree(pkg_dir: pathlib.Path) -> str:
    root = pkg_dir.resolve()
    files: List[Tuple[str, pathlib.Path]] = []
    for dirpath, dirnames, filenames in os.walk(root):
        dirnames[:] = sorted(d for d in dirnames if d != ".git")
        for fname in sorted(filenames):
            if fname.endswith(".rain") or fname == "rain.toml":
                full = pathlib.Path(dirpath) / fname
                rel = full.relative_to(root).as_posix()
                files.append((rel, full))
    files.sort(key=lambda pair: pair[0])
    h = hashlib.sha256()
    for rel, full in files:
        rb = rel.encode("utf-8")
        fb = full.read_bytes()
        h.update(len(rb).to_bytes(8, "little"))
        h.update(rb)
        h.update(len(fb).to_bytes(8, "little"))
        h.update(fb)
    return h.hexdigest()


def fetch_git_pkg(git_url: str, rev: str, root_cache: pathlib.Path) -> Tuple[pathlib.Path, str]:
    if not REV_RE.match(rev):
        print(f"git dependency rev must be a full 40-hex commit SHA, got '{rev}'", file=sys.stderr)
        raise SystemExit(1)
    pkgs_dir = root_cache / "pkgs"
    pkgs_dir.mkdir(parents=True, exist_ok=True)
    idx_file = pkgs_dir / f"rev-{rev.lower()}.txt"
    if idx_file.is_file():
        cached_sha = idx_file.read_text().strip()
        cand = pkgs_dir / cached_sha
        if cand.is_dir():
            return cand, cached_sha
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="rain-git-", dir=str(pkgs_dir)))
    try:
        r1 = subprocess.run(["git", "init", "-q"], cwd=tmp, text=True, capture_output=True)
        r2 = subprocess.run(
            ["git", "fetch", "--depth=1", git_url, rev],
            cwd=tmp,
            text=True,
            capture_output=True,
        )
        if r1.returncode != 0 or r2.returncode != 0:
            r_all = subprocess.run(
                ["git", "clone", "-q", git_url, str(tmp / "repo")],
                text=True,
                capture_output=True,
            )
            if r_all.returncode != 0:
                print(
                    f"failed to fetch git dependency {git_url}@{rev}: {r2.stderr}",
                    file=sys.stderr,
                )
                raise SystemExit(1)
            work = tmp / "repo"
            rco = subprocess.run(
                ["git", "checkout", "-q", rev], cwd=work, text=True, capture_output=True
            )
            if rco.returncode != 0:
                print(f"failed to checkout rev {rev} in {git_url}: {rco.stderr}", file=sys.stderr)
                raise SystemExit(1)
        else:
            rco = subprocess.run(
                ["git", "checkout", "-q", "FETCH_HEAD"], cwd=tmp, text=True, capture_output=True
            )
            if rco.returncode != 0:
                print(f"failed to checkout FETCH_HEAD for {git_url}: {rco.stderr}", file=sys.stderr)
                raise SystemExit(1)
            work = tmp
        git_meta = work / ".git"
        if git_meta.exists():
            shutil.rmtree(git_meta, ignore_errors=True)
        tree_sha = hash_pkg_tree(work)
        dest = pkgs_dir / tree_sha
        if not dest.is_dir():
            stage = pkgs_dir / f"{tree_sha}.{os.getpid()}.tmp"
            shutil.copytree(work, stage)
            try:
                stage.rename(dest)
            except OSError:
                shutil.rmtree(stage, ignore_errors=True)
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


def load_lock_hashes(lock_path: pathlib.Path) -> Dict[str, str]:
    try:
        data = tomllib.loads(lock_path.read_text())
    except tomllib.TOMLDecodeError as exc:
        print(f"invalid rain.lock at {lock_path}: {exc}", file=sys.stderr)
        raise SystemExit(1)
    out: Dict[str, str] = {}
    for entry in data.get("package", []):
        if isinstance(entry, dict) and isinstance(entry.get("name"), str):
            sha = entry.get("sha256", "")
            if isinstance(sha, str):
                out[entry["name"]] = sha
    return out


def resolve_manifest_deps(
    manifest_dir: pathlib.Path,
    root_cache: pathlib.Path,
    verify_lock: bool = True,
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
        return deps, records
    for pkg in sorted(raw_deps.keys()):
        val = raw_deps[pkg]
        if isinstance(val, str):
            dep_dir = (manifest_dir / val).resolve()
            source = f"path:{val}"
            sha = hash_pkg_tree(dep_dir)
        elif isinstance(val, dict) and isinstance(val.get("path"), str):
            rel = val["path"]
            dep_dir = (manifest_dir / rel).resolve()
            source = f"path:{rel}"
            sha = hash_pkg_tree(dep_dir)
        elif isinstance(val, dict) and isinstance(val.get("git"), str):
            url = val["git"]
            rev = val.get("rev", "")
            if not isinstance(rev, str):
                print(f"git dependency '{pkg}' missing string rev", file=sys.stderr)
                raise SystemExit(1)
            dep_dir, sha = fetch_git_pkg(url, rev, root_cache)
            source = f"git:{url}#{rev.lower()}"
        else:
            continue
        if locked is not None:
            want_sha = locked.get(pkg)
            if want_sha is None:
                print(
                    f"lockfile integrity error: dependency '{pkg}' missing from {lock_path}",
                    file=sys.stderr,
                )
                raise SystemExit(1)
            if sha != want_sha:
                print(
                    f"lockfile integrity mismatch for dependency '{pkg}': "
                    f"expected {want_sha}, got {sha}",
                    file=sys.stderr,
                )
                raise SystemExit(1)
        deps[pkg] = dep_dir
        records.append((pkg, source, sha))
    return deps, records


def write_lockfile(manifest_dir: pathlib.Path, root_cache: pathlib.Path) -> pathlib.Path:
    _, records = resolve_manifest_deps(manifest_dir, root_cache, verify_lock=False)
    lines = ["version = 1", ""]
    for name, source, sha in records:
        lines.append("[[package]]")
        lines.append(f'name = "{name}"')
        lines.append(f'source = "{source}"')
        lines.append(f'sha256 = "{sha}"')
        lines.append("")
    lock_path = manifest_dir / "rain.lock"
    lock_path.write_text("\n".join(lines))
    return lock_path
