import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
from typing import Dict, List, Set


REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC_FILES = [
    REPO_ROOT / "src" / "rainc.h",
    REPO_ROOT / "src" / "base.c",
    REPO_ROOT / "src" / "region.c",
    REPO_ROOT / "src" / "lex.c",
    REPO_ROOT / "src" / "parse.c",
    REPO_ROOT / "src" / "check.c",
    REPO_ROOT / "src" / "emit_rt.c",
    REPO_ROOT / "src" / "emit_c.c",
    REPO_ROOT / "src" / "main.c",
]


def cache_root() -> pathlib.Path:
    env = os.environ.get("RAIN_CACHE_DIR")
    if env:
        return pathlib.Path(env)
    return pathlib.Path.home() / ".cache" / "rain"


def max_cache_bytes() -> int:
    env = os.environ.get("RAIN_CACHE_MAX_BYTES")
    if env:
        return int(env)
    return 256 * 1024 * 1024


def hash_parts(parts: List[bytes]) -> str:
    h = hashlib.sha256()
    for p in parts:
        h.update(len(p).to_bytes(8, "little"))
        h.update(p)
    return h.hexdigest()


def enforce_lru(root: pathlib.Path, pinned: Set[str]) -> None:
    meta_path = root / "lru.json"
    meta: Dict[str, Dict[str, int]] = json.loads(meta_path.read_text()) if meta_path.is_file() else {}
    tick = max((v["tick"] for v in meta.values()), default=0)
    for rel in pinned:
        p = root / rel
        if p.is_file():
            tick += 1
            meta[rel] = {"tick": tick, "size": p.stat().st_size}
    cap = max_cache_bytes()
    while sum(v["size"] for v in meta.values()) > cap:
        cands = [(v["tick"], k) for k, v in meta.items() if k not in pinned]
        if not cands:
            break
        cands.sort()
        _, victim = cands[0]
        vp = root / victim
        if vp.exists():
            vp.unlink()
        del meta[victim]
    tmp = meta_path.with_suffix(".tmp")
    tmp.write_text(json.dumps(meta))
    tmp.replace(meta_path)


def find_cc() -> str:
    env_cc = os.environ.get("RAIN_CC")
    if env_cc:
        return env_cc
    if sys.platform == "darwin" and pathlib.Path("/usr/bin/clang").is_file():
        return "/usr/bin/clang"
    return shutil.which("clang") or "clang"


def ensure_rainc(root: pathlib.Path, sanitize: bool = False) -> pathlib.Path:
    tc_dir = root / "toolchain"
    tc_dir.mkdir(parents=True, exist_ok=True)
    cc = find_cc()
    key = hash_parts([cc.encode(), b"san" if sanitize else b"std"] + [p.read_bytes() for p in SRC_FILES])
    bin_path = tc_dir / f"rainc-{key[:16]}"
    if not bin_path.is_file():
        tmp = bin_path.with_suffix(f".{os.getpid()}.tmp")
        flags = ["-std=c17", "-O2", "-Wall", "-Wextra", "-Werror"]
        if sanitize:
            flags = ["-std=c17", "-O1", "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-Wall", "-Wextra", "-Werror"]
        c_srcs = [str(p) for p in SRC_FILES if p.suffix == ".c"]
        cmd = [cc] + flags + c_srcs + ["-o", str(tmp)]
        res = subprocess.run(cmd, text=True, capture_output=True)
        if res.returncode != 0:
            sys.stderr.write(res.stderr)
            raise SystemExit(1)
        tmp.replace(bin_path)
    enforce_lru(root, {f"toolchain/{bin_path.name}"})
    return bin_path


def build_rain_file(
    rainc: pathlib.Path,
    root: pathlib.Path,
    src_path: pathlib.Path,
    release: bool,
    sanitize: bool = False,
) -> pathlib.Path:
    bins_dir = root / "bins"
    bins_dir.mkdir(parents=True, exist_ok=True)
    opt = "-O3" if release else ("-O1" if sanitize else "-O0")
    src_bytes = src_path.read_bytes()
    key = hash_parts([rainc.name.encode(), opt.encode(), b"san" if sanitize else b"std", src_bytes])
    bin_path = bins_dir / key[:24]
    if not bin_path.is_file():
        c_tmp = bins_dir / f"{key[:24]}.{os.getpid()}.c"
        b_tmp = bins_dir / f"{key[:24]}.{os.getpid()}.bin"
        eres = subprocess.run([str(rainc), "emit-c", str(src_path), "-o", str(c_tmp)], text=True, capture_output=True)
        if eres.returncode != 0:
            if c_tmp.exists():
                c_tmp.unlink()
            sys.stderr.write(eres.stderr)
            sys.stdout.write(eres.stdout)
            raise SystemExit(eres.returncode)
        extra = ["-flto=thin"] if release else (["-fsanitize=address,undefined", "-fno-omit-frame-pointer"] if sanitize else [])
        cres = subprocess.run(
            [find_cc(), "-std=c17", "-Wall", "-Wextra", "-Wno-unused-function", "-Wno-unused-variable", "-Werror", opt]
            + extra
            + [str(c_tmp), "-o", str(b_tmp)],
            text=True,
            capture_output=True,
        )
        c_tmp.unlink(missing_ok=True)
        if cres.returncode != 0:
            sys.stderr.write(cres.stderr)
            raise SystemExit(1)
        b_tmp.replace(bin_path)
    enforce_lru(root, {f"toolchain/{rainc.name}", f"bins/{bin_path.name}"})
    return bin_path


def main() -> int:
    args = sys.argv[1:]
    if not args:
        print("usage: rain check [--json] FILE | rain build [--release] FILE [-o OUT] | rain run [--release] FILE", file=sys.stderr)
        return 2
    cmd = args[0]
    rest = args[1:]
    sanitize = "--sanitize" in rest
    release = "--release" in rest
    as_json = "--json" in rest
    out_path = None
    files: List[str] = []
    i = 0
    while i < len(rest):
        if rest[i] in ("--sanitize", "--release", "--json"):
            i += 1
        elif rest[i] == "-o" and i + 1 < len(rest):
            out_path = pathlib.Path(rest[i + 1])
            i += 2
        else:
            files.append(rest[i])
            i += 1
    root = cache_root()
    rainc = ensure_rainc(root, sanitize=sanitize)
    if cmd == "check":
        if not files:
            return 2
        c_args = [str(rainc), "check"] + (["--json"] if as_json else []) + [files[0]]
        return subprocess.run(c_args).returncode
    if cmd == "build":
        if not files:
            return 2
        b = build_rain_file(rainc, root, pathlib.Path(files[0]), release=release, sanitize=sanitize)
        if out_path:
            shutil.copy2(b, out_path)
            print(f"BUILT {out_path}")
        else:
            print(f"BUILT {b}")
        return 0
    if cmd == "run":
        if not files:
            return 2
        b = build_rain_file(rainc, root, pathlib.Path(files[0]), release=release, sanitize=sanitize)
        return subprocess.run([str(b)]).returncode
    print(f"unknown subcommand '{cmd}'", file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main())
