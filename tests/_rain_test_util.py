from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
from typing import Any, Dict, List, Optional, Tuple

sys.dont_write_bytecode = True

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
RAIN_BIN = REPO_ROOT / "bin" / "rain"
SRC_DIR = REPO_ROOT / "src"
RUNTIME_DIR = REPO_ROOT / "runtime"
STD_DIR = REPO_ROOT / "std"
FORMAL_DIR = REPO_ROOT / "formal"
VALID_TARGETS = ("native", "wasm32-wasip1", "wasm32-unknown-unknown")


def _parse_version_lists() -> Tuple[str, Tuple[str, ...], Tuple[str, ...], Tuple[str, ...]]:
    src = (REPO_ROOT / "cli" / "cli_version.rain").read_text(encoding="utf-8")
    vm = re.search(r'^pub const RAIN_VERSION: Bytes = "([^"]+)"', src, re.MULTILINE)
    version = vm.group(1) if vm else "0.0.0"

    def extract_fn(name: str) -> List[str]:
        m = re.search(rf"pub fn {name}\(\).*?\n(.*?)\n\}}", src, re.DOTALL)
        if not m:
            return []
        return re.findall(r'list_push\(inout [a-z_]+, "([^"]+)"\)', m.group(1))

    src_names = tuple(extract_fn("src_names"))
    core_srcs = tuple(extract_fn("core_runtime_srcs"))
    all_rt: List[str] = []
    for fn_name in (
        "core_runtime_headers",
        "core_runtime_srcs",
        "os_runtime_headers",
        "os_runtime_srcs",
        "wasm_runtime_headers",
        "wasm_runtime_srcs",
    ):
        for item in extract_fn(fn_name):
            if item not in all_rt:
                all_rt.append(item)
    return version, src_names, core_srcs, tuple(all_rt)


RAIN_VERSION, SRC_NAMES, CORE_RUNTIME_SRCS, ALL_RUNTIME_NAMES = _parse_version_lists()
OS_RUNTIME_SRCS = tuple(
    n for n in ALL_RUNTIME_NAMES
    if n.endswith(".c") and n not in CORE_RUNTIME_SRCS and "wasm" not in n
)


def cache_root() -> pathlib.Path:
    raw = os.environ.get("RAIN_CACHE_DIR")
    if raw:
        return pathlib.Path(raw)
    return pathlib.Path.home() / ".cache" / "rain"


def find_cc() -> str:
    env_cc = os.environ.get("RAIN_CC")
    if env_cc:
        return env_cc
    if sys.platform == "darwin" and pathlib.Path("/usr/bin/clang").is_file():
        return "/usr/bin/clang"
    return shutil.which("clang") or "clang"


def cc_freestanding_inc_flags(cc: str) -> List[str]:
    r = subprocess.run([cc, "-print-resource-dir"], text=True, capture_output=True)
    if r.returncode == 0 and r.stdout.strip():
        inc = pathlib.Path(r.stdout.strip()) / "include"
        if inc.is_dir():
            return ["-nostdinc", "-isystem", str(inc)]
    return []


def _hash_files(base: pathlib.Path, names: Tuple[str, ...], extra: str = "") -> str:
    h = hashlib.sha256()
    if extra:
        h.update(extra.encode("utf-8"))
        h.update(b"\0")
    for n in sorted(names):
        p = base / n
        if p.is_file():
            h.update(n.encode("utf-8"))
            h.update(b"\0")
            h.update(p.read_bytes())
    return h.hexdigest()[:16]


def compile_jobs(units: int) -> int:
    if os.environ.get("RAIN_TEST_WORKER") == "1":
        return 1
    return min(units, os.cpu_count() or 4)


def ensure_rainc(cache_dir: Optional[pathlib.Path] = None, sanitize: bool = False) -> pathlib.Path:
    root = cache_dir if cache_dir is not None else cache_root()
    cc = find_cc()
    tag = _hash_files(SRC_DIR, SRC_NAMES, f"{cc}|san={int(sanitize)}")
    tdir = root / "toolchain"
    tdir.mkdir(parents=True, exist_ok=True)
    name = f"rainc-san-{tag}" if sanitize else f"rainc-{tag}"
    out_bin = tdir / name
    if out_bin.is_file() and os.access(out_bin, os.X_OK):
        return out_bin
    flags = ["-std=c17", "-Wall", "-Wextra", "-Werror"]
    if sanitize:
        flags += ["-O1", "-g", "-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    else:
        flags += ["-O2"]
    c_names = [n for n in SRC_NAMES if n.endswith(".c")]
    with tempfile.TemporaryDirectory(prefix="rain-test-rainc-") as td:
        tpath = pathlib.Path(td)

        def comp(cname: str) -> str:
            obj = tpath / f"{pathlib.Path(cname).stem}.o"
            res = subprocess.run(
                [cc, *flags, "-c", str(SRC_DIR / cname), "-o", str(obj)],
                text=True,
                capture_output=True,
            )
            if res.returncode != 0:
                raise RuntimeError(f"rainc compile failed for {cname}:\n{res.stderr}")
            return str(obj)

        with ThreadPoolExecutor(max_workers=compile_jobs(len(c_names))) as pool:
            objs = list(pool.map(comp, c_names))
        tmp_bin = tdir / f".{name}.{os.getpid()}.tmp"
        lres = subprocess.run(
            [cc, *flags, *objs, "-lm", "-o", str(tmp_bin)],
            text=True,
            capture_output=True,
        )
        if lres.returncode != 0:
            tmp_bin.unlink(missing_ok=True)
            raise RuntimeError(f"rainc link failed:\n{lres.stderr}")
        tmp_bin.chmod(0o755)
        tmp_bin.replace(out_bin)
    return out_bin


def _archive_units(
    out_path: pathlib.Path,
    rt_dir: pathlib.Path,
    cc: str,
    c_names: Tuple[str, ...],
    flags: List[str],
) -> pathlib.Path:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="rain-test-rt-") as td:
        tpath = pathlib.Path(td)

        def comp(cname: str) -> str:
            obj = tpath / f"{pathlib.Path(cname).stem}.o"
            res = subprocess.run(
                [cc, *flags, f"-I{rt_dir}", "-c", str(rt_dir / cname), "-o", str(obj)],
                text=True,
                capture_output=True,
            )
            if res.returncode != 0:
                raise RuntimeError(f"runtime compile failed for {cname}:\n{res.stderr}")
            return str(obj)

        with ThreadPoolExecutor(max_workers=compile_jobs(len(c_names))) as pool:
            objs = list(pool.map(comp, c_names))
        tmp_arc = out_path.with_name(f".{out_path.name}.{os.getpid()}.tmp")
        ares = subprocess.run(["ar", "rcs", str(tmp_arc), *objs], text=True, capture_output=True)
        if ares.returncode != 0:
            tmp_arc.unlink(missing_ok=True)
            raise RuntimeError(f"ar failed:\n{ares.stderr}")
        tmp_arc.replace(out_path)
    return out_path


def _rt_flags(release: bool, sanitize: bool, sim: bool, tsan: bool) -> List[str]:
    flags = [
        "-std=c17", "-fPIC", "-fno-math-errno", "-ffp-contract=off",
        "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
    ]
    if release:
        flags += ["-O3", "-DRAIN_RELEASE"]
    elif sanitize or tsan:
        flags += ["-O1", "-g", "-fno-omit-frame-pointer"]
    else:
        flags += ["-O0", "-g"]
    if sanitize:
        flags += ["-fsanitize=address,undefined"]
    if tsan:
        flags += ["-fsanitize=thread"]
    if sim:
        flags += ["-DRAIN_SIM_MODE"]
    return flags


def build_core_runtime_archive_to(
    out_path: pathlib.Path,
    rt_dir: pathlib.Path,
    cc: str,
    release: bool = False,
    sanitize: bool = False,
    tsan: bool = False,
) -> pathlib.Path:
    opt = "-O3" if release else ("-O1" if (sanitize or tsan) else "-O0")
    flags = [
        "-std=c17",
        "-ffreestanding",
        "-DRAIN_FREESTANDING",
        "-fno-stack-protector",
        "-fno-math-errno",
        "-fPIC",
        "-ffp-contract=off",
        "-Wall",
        "-Wextra",
        "-Werror",
        opt,
        "-I",
        str(rt_dir),
    ]
    if not (sanitize or tsan or "san" in pathlib.Path(cc).name.lower()):
        flags += cc_freestanding_inc_flags(cc)
        flags += ["-ffunction-sections", "-fdata-sections"]
    if release:
        flags.append("-DRAIN_RELEASE")
    else:
        flags.append("-g")
    if sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
    if tsan:
        flags += ["-fsanitize=thread", "-fno-omit-frame-pointer"]
    return _archive_units(out_path, rt_dir, cc, CORE_RUNTIME_SRCS, flags)


def ensure_core_runtime_archive(
    cache_dir: pathlib.Path, release: bool = False, sanitize: bool = False
) -> pathlib.Path:
    cc = find_cc()
    tag = _hash_files(RUNTIME_DIR, ALL_RUNTIME_NAMES, f"core|{cc}|{release}|{sanitize}")
    out = cache_dir / "runtime" / f"librain_rt_core_{tag}.a"
    if out.is_file():
        return out
    return build_core_runtime_archive_to(out, RUNTIME_DIR, cc, release=release, sanitize=sanitize)


def ensure_os_runtime_archive(
    cache_dir: pathlib.Path, release: bool = False, sanitize: bool = False
) -> pathlib.Path:
    cc = find_cc()
    tag = _hash_files(RUNTIME_DIR, ALL_RUNTIME_NAMES, f"os|{cc}|{release}|{sanitize}")
    out = cache_dir / "runtime" / f"librain_rt_os_{tag}.a"
    if out.is_file():
        return out
    return _archive_units(out, RUNTIME_DIR, cc, OS_RUNTIME_SRCS, _rt_flags(release, sanitize, False, False))


def ensure_runtime_archive(
    cache_dir: pathlib.Path,
    release: bool = False,
    sanitize: bool = False,
    sim: bool = False,
    tsan: bool = False,
) -> pathlib.Path:
    cc = find_cc()
    tag = _hash_files(RUNTIME_DIR, ALL_RUNTIME_NAMES, f"full|{cc}|{release}|{sanitize}|{sim}|{tsan}")
    out = cache_dir / "runtime" / f"librain_rt_{tag}.a"
    if out.is_file():
        return out
    srcs = CORE_RUNTIME_SRCS + OS_RUNTIME_SRCS
    return _archive_units(out, RUNTIME_DIR, cc, srcs, _rt_flags(release, sanitize, sim, tsan))


def runtime_compile_args(
    cache_dir: pathlib.Path,
    release: bool = False,
    sanitize: bool = False,
    sim: bool = False,
    tsan: bool = False,
) -> Tuple[List[str], pathlib.Path]:
    arc = ensure_runtime_archive(
        cache_dir, release=release, sanitize=sanitize, sim=sim, tsan=tsan
    )
    return [f"-I{RUNTIME_DIR}"], arc


def run_rain(
    *args: Any,
    input_text: Optional[str] = None,
    env: Optional[Dict[str, str]] = None,
    cwd: Optional[pathlib.Path] = None,
    check: bool = False,
) -> subprocess.CompletedProcess:
    cmd = [str(RAIN_BIN), *(str(a) for a in args)]
    return subprocess.run(
        cmd,
        input=input_text,
        text=True,
        capture_output=True,
        env=env,
        cwd=str(cwd) if cwd is not None else None,
        check=check,
    )


def mcp_call(
    name: str, arguments: Dict[str, Any], env: Optional[Dict[str, str]] = None
) -> Dict[str, Any]:
    req = {
        "jsonrpc": "2.0",
        "id": 1,
        "method": "tools/call",
        "params": {"name": name, "arguments": arguments},
    }
    res = run_rain("mcp", input_text=json.dumps(req) + "\n", env=env)
    if res.returncode != 0 or not res.stdout.strip():
        raise RuntimeError(f"rain mcp failed (rc={res.returncode}): {res.stderr}")
    return json.loads(res.stdout.splitlines()[0])["result"]


def lsp_session(
    messages: List[Dict[str, Any]],
    env: Optional[Dict[str, str]] = None,
    cwd: Optional[pathlib.Path] = None,
) -> Tuple[int, List[Dict[str, Any]], bytes]:
    wire = b"".join(
        f"Content-Length: {len(raw)}\r\n\r\n".encode("ascii") + raw
        for raw in (json.dumps(m, separators=(",", ":")).encode("utf-8") for m in messages)
    )
    res = subprocess.run(
        [str(RAIN_BIN), "lsp"],
        input=wire,
        capture_output=True,
        env=env,
        cwd=str(cwd) if cwd is not None else None,
    )
    out: List[Dict[str, Any]] = []
    data = res.stdout
    i = 0
    while i < len(data):
        sep = data.index(b"\r\n\r\n", i)
        hdr = data[i:sep].decode("ascii")
        cl = int(hdr.split(":", 1)[1].strip())
        body = data[sep + 4 : sep + 4 + cl]
        out.append(json.loads(body.decode("utf-8")))
        i = sep + 4 + cl
    return res.returncode, out, res.stderr


def diff_files(
    old_p: pathlib.Path, new_p: pathlib.Path, env: Optional[Dict[str, str]] = None
) -> Dict[str, Any]:
    res = run_rain("diff", "--json", old_p, new_p, env=env)
    return json.loads(res.stdout)


def format_text(
    src: str, forbid_comments: bool = False, env: Optional[Dict[str, str]] = None
) -> str:
    with tempfile.TemporaryDirectory(prefix="rain-fmt-util-") as td:
        p = pathlib.Path(td) / "input.rain"
        p.write_text(src, encoding="utf-8")
        args = ["format", "--write"]
        if forbid_comments:
            args.append("--forbid-comments")
        args.append(str(p))
        res = run_rain(*args, env=env)
        if res.returncode != 0:
            raise ValueError(res.stderr.strip() or res.stdout.strip())
        return p.read_text(encoding="utf-8")


def inspect_file(
    path: pathlib.Path,
    code: Optional[str] = None,
    forbid_comments: bool = False,
    env: Optional[Dict[str, str]] = None,
) -> Dict[str, Any]:
    args: List[str] = ["inspect"]
    if forbid_comments:
        args.append("--forbid-comments")
    if code is not None:
        args += ["--stdin", "--virtual-path", str(path)]
        res = run_rain(*args, input_text=code, env=env)
    else:
        args.append(str(path))
        res = run_rain(*args, env=env)
    return json.loads(res.stdout)


def build_rain_target(
    rainc: pathlib.Path,
    cache_dir: pathlib.Path,
    entry: pathlib.Path,
    entry_mode: str = "bin",
    release: bool = False,
    sanitize: bool = False,
    sim: bool = False,
) -> pathlib.Path:
    bins_dir = cache_dir / "test_bins"
    bins_dir.mkdir(parents=True, exist_ok=True)
    h = hashlib.sha256(entry.read_bytes())
    h.update(f"{entry.resolve()}|{entry_mode}|{release}|{sanitize}|{sim}".encode("utf-8"))
    out_bin = bins_dir / f"{entry.stem}_{h.hexdigest()[:12]}"
    if sim:
        inc_flags, rt_arc = runtime_compile_args(
            cache_dir, release=release, sanitize=sanitize, sim=True
        )
        cc = find_cc()
        order, deps = collect_module_order(entry)
        with tempfile.TemporaryDirectory(prefix="rain-test-sim-") as td:
            tpath = pathlib.Path(td)
            ifaces: Dict[pathlib.Path, pathlib.Path] = {}
            c_files: List[pathlib.Path] = []
            for idx, mod in enumerate(order):
                iargs = [a for d in deps[mod] for a in ("-I", str(ifaces[d]))]
                if mod != entry.resolve():
                    ip = tpath / f"m{idx}.raini"
                    subprocess.run(
                        [str(rainc), "iface", *iargs, str(mod), "-o", str(ip)],
                        check=True,
                    )
                    ifaces[mod] = ip
                cf = tpath / f"m{idx}.c"
                mode = entry_mode if mod == entry.resolve() else "obj"
                subprocess.run(
                    [str(rainc), "emit-c", "--mode", mode, *iargs, str(mod), "-o", str(cf)],
                    check=True,
                )
                c_files.append(cf)
            cflags = ["-std=c17", "-ffp-contract=off", "-DRAIN_SIM_MODE", "-pthread"]
            if sanitize:
                cflags += ["-O1", "-g", "-fsanitize=address,undefined"]
            elif release:
                cflags += ["-O3", "-DRAIN_RELEASE"]
            else:
                cflags += ["-O0", "-g"]
            subprocess.run(
                [
                    cc, *cflags, *inc_flags, *(str(c) for c in c_files),
                    str(rt_arc), "-lm", "-o", str(out_bin),
                ],
                check=True,
            )
        return out_bin
    env = dict(os.environ, RAIN_CACHE_DIR=str(cache_dir))
    args: List[str] = ["build"]
    if release:
        args.append("--release")
    if sanitize:
        args.append("--sanitize")
    if entry_mode == "test":
        args.append("--test")
    args += [str(entry), "-o", str(out_bin)]
    res = run_rain(*args, env=env)
    if res.returncode != 0:
        raise RuntimeError(f"rain build failed:\n{res.stdout}\n{res.stderr}")
    return out_bin


_IMPORT_RE = re.compile(r"^\s*import\s+([A-Za-z0-9_.]+)", re.MULTILINE)


def collect_module_order(
    entry: pathlib.Path,
) -> Tuple[List[pathlib.Path], Dict[pathlib.Path, List[pathlib.Path]]]:
    entry_res = entry.resolve()
    order: List[pathlib.Path] = []
    deps_map: Dict[pathlib.Path, List[pathlib.Path]] = {}
    visiting: set[pathlib.Path] = set()
    visited: set[pathlib.Path] = set()

    def _load_manifest_deps(start_dir: pathlib.Path) -> Dict[str, pathlib.Path]:
        import tomllib

        cur = start_dir.resolve()
        while True:
            mf = cur / "rain.toml"
            if mf.is_file():
                data = tomllib.loads(mf.read_text(encoding="utf-8"))
                out: Dict[str, pathlib.Path] = {}
                for dname, dspec in (data.get("dependencies") or {}).items():
                    if isinstance(dspec, str):
                        out[dname] = (cur / dspec).resolve()
                    elif isinstance(dspec, dict) and isinstance(dspec.get("path"), str):
                        out[dname] = (cur / dspec["path"]).resolve()
                return out
            if cur == cur.parent or cur == REPO:
                break
            cur = cur.parent
        return {}

    def resolve_imp(base_dir: pathlib.Path, raw: str) -> pathlib.Path:
        if raw.startswith("std."):
            mod = raw[4:]
            cand = STD_DIR / f"{mod.lower()}.rain"
            if cand.is_file():
                return cand.resolve()
            for p in STD_DIR.glob("*.rain"):
                if p.stem.lower() == mod.lower():
                    return p.resolve()
        if "." in raw:
            pkg, rest = raw.split(".", 1)
            deps = _load_manifest_deps(base_dir)
            if pkg in deps:
                proot = deps[pkg]
                parts = rest.split(".")
                mod_nm = parts[-1]
                sub = parts[:-1]
                for rbase in (proot, proot / "src"):
                    sdir = rbase.joinpath(*sub) if sub else rbase
                    for cand in (sdir / f"{mod_nm}.rain", sdir / f"{mod_nm.lower()}.rain"):
                        if cand.is_file():
                            return cand.resolve()
                    if sdir.is_dir():
                        for p in sorted(sdir.glob("*.rain")):
                            txt = p.read_text(encoding="utf-8")
                            m = re.search(r"^module\s+([A-Z][A-Za-z0-9_]*)", txt, re.MULTILINE)
                            if m and m.group(1) == mod_nm:
                                return p.resolve()
        for cand in (base_dir / f"{raw}.rain", base_dir / f"{raw.lower()}.rain"):
            if cand.is_file():
                return cand.resolve()
        for p in sorted(base_dir.glob("*.rain")):
            txt = p.read_text(encoding="utf-8")
            m = re.search(r"^module\s+([A-Z][A-Za-z0-9_]*)", txt, re.MULTILINE)
            if m and m.group(1) == raw:
                return p.resolve()
        raise FileNotFoundError(f"cannot resolve import {raw!r} from {base_dir}")

    def dfs(mod: pathlib.Path) -> None:
        if mod in visited or mod in visiting:
            return
        visiting.add(mod)
        dlist: List[pathlib.Path] = []
        for raw in _IMPORT_RE.findall(mod.read_text(encoding="utf-8")):
            dep = resolve_imp(mod.parent, raw)
            if dep not in dlist:
                dlist.append(dep)
            dfs(dep)
        visiting.remove(mod)
        visited.add(mod)
        deps_map[mod] = dlist
        order.append(mod)

    dfs(entry_res)
    return order, deps_map


def ensure_iface(
    rainc: pathlib.Path,
    cache_dir: pathlib.Path,
    mod: pathlib.Path,
    dep_ifaces: List[Tuple[pathlib.Path, str]],
    debug_lines: bool = False,
) -> pathlib.Path:
    idir = cache_dir / "ifaces"
    idir.mkdir(parents=True, exist_ok=True)
    h = hashlib.sha256(mod.read_bytes())
    h.update(str(mod.resolve()).encode("utf-8"))
    h.update(b"1" if debug_lines else b"0")
    for dp, _ in dep_ifaces:
        h.update(dp.read_bytes())
    out = idir / f"test_{h.hexdigest()[:16]}.raini"
    if out.is_file():
        return out
    cmd = [str(rainc), "iface"]
    if debug_lines:
        cmd.append("--emit-lines")
    for dp, _ in dep_ifaces:
        cmd += ["-I", str(dp)]
    cmd += [str(mod), "-o", str(out)]
    subprocess.run(cmd, check=True, capture_output=True)
    return out


def ensure_lean_olean(cache_dir: pathlib.Path) -> pathlib.Path:
    ver = subprocess.run(
        ["lean", "--version"], text=True, capture_output=True, check=True, cwd=FORMAL_DIR
    ).stdout
    core = FORMAL_DIR / "RainCore.lean"
    digest = hashlib.sha256(core.read_bytes() + ver.encode("utf-8")).hexdigest()[:16]
    cdir = cache_dir / "lean" / digest
    olean = cdir / "RainCore.olean"
    if olean.is_file():
        return cdir
    cdir.mkdir(parents=True, exist_ok=True)
    tmp = cdir / f"RainCore.{os.getpid()}.olean"
    res = subprocess.run(
        [
            "lean", "-DwarningAsError=true", "-DautoImplicit=false",
            "-Dwarn.sorry=true", "-o", str(tmp), str(core),
        ],
        text=True,
        capture_output=True,
        cwd=FORMAL_DIR,
    )
    if res.returncode != 0:
        tmp.unlink(missing_ok=True)
        raise RuntimeError(f"RainCore.lean compile failed:\n{res.stdout}\n{res.stderr}")
    os.replace(tmp, olean)
    return cdir
