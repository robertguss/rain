import hashlib
import json
import os
import pathlib
import platform
import re
import secrets
import shutil
import struct
import subprocess
import sys
import tomllib
from typing import Any, Dict, List, Optional, Set, Tuple

sys.dont_write_bytecode = True

RAIN_VERSION = "0.14.0"

SRC_NAMES = [
    "rainc.h",
    "check_int.h",
    "builtin_reg.h",
    "base.c",
    "region.c",
    "lex.c",
    "parse.c",
    "trait.c",
    "mono.c",
    "builtin_reg.c",
    "builtins.c",
    "builtins_containers.c",
    "interval.c",
    "check_stmt.c",
    "closure.c",
    "check.c",
    "emit_rt.c",
    "emit_iface.c",
    "emit_map.c",
    "emit_json.c",
    "emit_c.c",
    "emit_hdr.c",
    "inspect.c",
    "main.c",
]

CORE_RUNTIME_HEADERS = [
    "rain_rt_core.h",
]

CORE_RUNTIME_SRCS = [
    "rain_rt_core.c",
    "rain_rt_float.c",
    "rain_rt_json.c",
]

CORE_RUNTIME_NAMES = CORE_RUNTIME_HEADERS + CORE_RUNTIME_SRCS

OS_RUNTIME_HEADERS = [
    "rain_rt.h",
    "rain_rt_internal.h",
]

OS_RUNTIME_SRCS = [
    "rain_rt_cap.c",
    "rain_rt_cown.c",
    "rain_rt_fiber_ctx.c",
    "rain_rt_fiber.c",
    "rain_rt_sim.c",
    "rain_rt_sys.c",
    "rain_rt_os.c",
    "rain_rt_proc.c",
    "rain_rt_signal.c",
]

OS_RUNTIME_NAMES = OS_RUNTIME_HEADERS + OS_RUNTIME_SRCS

RUNTIME_NAMES = CORE_RUNTIME_HEADERS + OS_RUNTIME_HEADERS + OS_RUNTIME_SRCS + CORE_RUNTIME_SRCS

WASM_RUNTIME_HEADERS = [
    "rain_rt_wasm.h",
]

WASM_RUNTIME_SRCS = [
    "rain_rt_wasm.c",
    "rain_rt_wasm_cap.c",
]

WASM_RUNTIME_NAMES = WASM_RUNTIME_HEADERS + WASM_RUNTIME_SRCS

ALL_RUNTIME_NAMES = RUNTIME_NAMES + WASM_RUNTIME_NAMES

VALID_TARGETS = ("native", "wasm32-wasip1", "wasm32-unknown-unknown")
VALID_CPUS = ("generic", "native", "v3")


def cc_cpu_flags(cpu: str) -> List[str]:
    if cpu == "generic":
        return []
    mach = platform.machine().lower()
    if cpu == "native":
        if mach in ("arm64", "aarch64"):
            return ["-mcpu=native"]
        return ["-march=native"]
    if cpu == "v3":
        if mach not in ("x86_64", "amd64"):
            print(
                f"rain: --cpu v3 requires x86_64 host (detected '{mach}')",
                file=sys.stderr,
            )
            raise SystemExit(2)
        return ["-march=x86-64-v3"]
    print(
        f"rain: unsupported --cpu '{cpu}' (expected one of {', '.join(VALID_CPUS)})",
        file=sys.stderr,
    )
    raise SystemExit(2)


def resolve_layout() -> Tuple[
    pathlib.Path, pathlib.Path, pathlib.Path, pathlib.Path, pathlib.Path
]:
    env_home = os.environ.get("RAIN_HOME")
    if env_home:
        home = pathlib.Path(env_home).resolve()
        if (home / "share" / "rain" / "std").is_dir():
            prefix = home
            share = home / "share" / "rain"
        else:
            share = home
            is_share = home.name == "rain" and home.parent.name == "share"
            prefix = home.parent.parent if is_share else home
    else:
        parent = pathlib.Path(__file__).resolve().parent.parent
        if parent.name == "rain" and parent.parent.name == "share":
            share = parent
            prefix = parent.parent.parent
        else:
            share = parent
            prefix = parent
    return prefix, share, share / "std", share / "src", share / "runtime"


PREFIX_ROOT, REPO_ROOT, STD_DIR, SRC_DIR, RUNTIME_DIR = resolve_layout()
PREBUILT_RAINC = PREFIX_ROOT / "libexec" / "rain" / "rainc"
PREBUILT_RAIN_FAST = PREFIX_ROOT / "libexec" / "rain" / "rain-fast"
FAST_CLI_SRC = pathlib.Path(__file__).resolve().parent / "rain_fast.c"
PREBUILT_RT_DEV = PREFIX_ROOT / "libexec" / "rain" / "librain_rt_dev.a"
PREBUILT_RT_REL = PREFIX_ROOT / "libexec" / "rain" / "librain_rt_rel.a"
PREBUILT_RT_CORE_DEV = PREFIX_ROOT / "libexec" / "rain" / "librain_rt_core_dev.a"
PREBUILT_RT_CORE_REL = PREFIX_ROOT / "libexec" / "rain" / "librain_rt_core_rel.a"
SRC_FILES = [SRC_DIR / name for name in SRC_NAMES]
CORE_RUNTIME_FILES = [RUNTIME_DIR / name for name in CORE_RUNTIME_NAMES]
OS_RUNTIME_FILES = [RUNTIME_DIR / name for name in CORE_RUNTIME_HEADERS + OS_RUNTIME_NAMES]
RUNTIME_FILES = [RUNTIME_DIR / name for name in RUNTIME_NAMES]
WASM_RUNTIME_FILES = [
    RUNTIME_DIR / name for name in CORE_RUNTIME_HEADERS + ["rain_rt.h"] + WASM_RUNTIME_NAMES
]
_RAINC_TAG_CACHE: Dict[Tuple[str, int, int], bytes] = {}
_RT_HDR_TAG_CACHE: Dict[Tuple[Any, ...], bytes] = {}
_WASM_TC_CACHE: Tuple[str, str, str] | None = None
IMPORT_RE = re.compile(
    r"^\s*import\s+((?:[a-z][a-z0-9_]*\.)*[A-Z][A-Za-z0-9_]*)\s*$",
    re.MULTILINE,
)
FFI_NAME_RE = re.compile(r"[A-Za-z0-9_][A-Za-z0-9_.+\-]{0,127}")
FFI_FRAMEWORK_RE = re.compile(r"[A-Za-z][A-Za-z0-9_]{0,127}")
FFI_SYMBOL_RE = re.compile(r"[A-Za-z_][A-Za-z0-9_]*")
FFI_PROFILES = ("strict", "native_init")
SANITIZER_SYM_PFX = (
    "___asan", "__asan", "asan.", "__ubsan", "ubsan.", "__tsan", "tsan.",
    "__sancov", "sancov.", "__odr_asan", "___odr_asan", "lprof",
    "__llvm_profile", "_llvm_profile", "__start_asan", "__stop_asan",
    "___start_asan", "___stop_asan",
)
INIT_SEC_PFX = (".init_array", ".ctors", ".preinit_array", ".fini_array", ".dtors")
SANITIZER_CTOR_TAGS = ("asan.module_", "tsan.module_", "sancov.module_", "ubsan.module_")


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


def track_cache_files(
    root: pathlib.Path, meta: Dict[str, Dict[str, int]], tick: int
) -> int:
    updates = []
    for subdir, pattern in (
        ("lsp_ifaces", r".+"),
        ("ifaces", r"ffi_[0-9a-f]{24}\.json"),
        ("pch", r"rt_[0-9a-f]{24}\.pch"),
        ("probes", r"cc_[0-9a-f]{20}\.json"),
        ("thinlto", r"llvmcache-.+"),
    ):
        directory = root / subdir
        if not directory.is_dir() or directory.is_symlink():
            continue
        with os.scandir(directory) as entries:
            for entry in entries:
                if not re.fullmatch(pattern, entry.name) or entry.name.endswith(".tmp"):
                    continue
                rel = f"{subdir}/{entry.name}"
                if subdir in ("ifaces", "pch") and rel in meta:
                    continue
                try:
                    if not entry.is_file(follow_symlinks=False):
                        continue
                    st = entry.stat(follow_symlinks=False)
                except FileNotFoundError:
                    continue
                stamp = max(st.st_atime_ns, st.st_mtime_ns)
                if meta.get(rel, {}).get("stamp") != stamp:
                    updates.append((stamp, rel, st.st_size))
    for stamp, rel, size in sorted(updates):
        tick += 1
        meta[rel] = {"tick": tick, "size": size, "stamp": stamp}
    return tick


def enforce_lru(root: pathlib.Path, pinned: Set[str]) -> None:
    if not pinned and not root.exists():
        return
    root.mkdir(parents=True, exist_ok=True)
    meta_path = root / "lru.json"
    meta: Dict[str, Dict[str, int]] = (
        json.loads(meta_path.read_text()) if meta_path.is_file() else {}
    )
    tick = max((v["tick"] for v in meta.values()), default=0)
    pkgs = root / "pkgs"
    if pkgs.is_dir():
        for p in sorted(pkgs.iterdir(), key=lambda p: p.lstat().st_mtime_ns):
            if not re.fullmatch(r"[0-9a-f]{64}|rev-[0-9a-f]{40}\.txt", p.name):
                continue
            rel = f"pkgs/{p.name}"
            stamp = p.lstat().st_mtime_ns
            if meta.get(rel, {}).get("stamp") == stamp:
                continue
            size = p.lstat().st_size
            if not p.is_symlink() and p.is_dir():
                size = sum(f.lstat().st_size for f in p.rglob("*") if not f.is_dir())
            tick += 1
            meta[rel] = {"tick": tick, "size": size, "stamp": stamp}
    tick = track_cache_files(root, meta, tick)
    for rel in pinned:
        p = root / rel
        if p.is_file():
            tick += 1
            meta[rel] = {"tick": tick, "size": p.stat().st_size}
    cap = max_cache_bytes()
    total = sum(v["size"] for v in meta.values())
    if total > cap:
        candidates = sorted((v["tick"], k) for k, v in meta.items() if k not in pinned)
        for _, victim in candidates:
            vp = root / victim
            if vp.parent == pkgs and re.fullmatch(r"[0-9a-f]{64}", vp.name) and vp.is_dir():
                if not vp.is_symlink():
                    shutil.rmtree(vp)
            else:
                vp.unlink(missing_ok=True)
            total -= meta.pop(victim)["size"]
            if total <= cap:
                break
    tmp = meta_path.with_suffix(f".{os.getpid()}.tmp")
    tmp.write_text(json.dumps(meta))
    tmp.replace(meta_path)


_STACK_CLASH_FLAGS: Dict[str, List[str]] = {}
_CC_CAPS_CACHE: Dict[str, Dict[str, bool]] = {}
_FREESTANDING_INC_FLAGS: Dict[str, List[str]] = {}


def cc_identity_tag(cc: str) -> bytes:
    resolved = cc if os.path.isabs(cc) else (shutil.which(cc) or cc)
    p = pathlib.Path(resolved)
    try:
        st = p.stat()
        return f"{resolved}:{st.st_size}:{st.st_mtime_ns}".encode()
    except OSError:
        return resolved.encode()


def candidate_lld() -> str:
    if sys.platform != "linux" or os.environ.get("RAIN_NO_LLD") == "1":
        return ""
    return shutil.which("ld.lld") or ""


def lld_flags(path: str, cache_dir: pathlib.Path | None) -> List[str]:
    flags = ["-fuse-ld=lld", f"--ld-path={os.path.abspath(path)}"]
    if cache_dir is not None:
        cache_dir.mkdir(parents=True, exist_ok=True)
        flags.extend(["-Xlinker", f"--thinlto-cache-dir={cache_dir}"])
    return flags


def probe_lld(cc: str, path: str, thin: bool) -> bool:
    import tempfile

    try:
        with tempfile.TemporaryDirectory(prefix="rain-lld-") as td:
            root = pathlib.Path(td)
            flags = lld_flags(path, root / "thinlto" if thin else None)
            if thin:
                flags.append("-flto=thin")
            res = subprocess.run(
                [cc, *flags, "-x", "c", "-", "-o", str(root / "probe")],
                input="int main(void){return 0;}\n",
                text=True,
                capture_output=True,
            )
            return res.returncode == 0
    except OSError:
        return False


def cc_caps(cc: str) -> Dict[str, bool]:
    lld_path = candidate_lld()
    lld_tag = cc_identity_tag(lld_path) if lld_path else b"nolld"
    key = hash_parts([b"cc-caps-v2", sys.platform.encode(), cc_identity_tag(cc), lld_tag])[:20]
    cached = _CC_CAPS_CACHE.get(key)
    if cached is not None:
        return dict(cached)
    pdir = cache_root() / "probes"
    ppath = pdir / f"cc_{key}.json"
    if ppath.is_file():
        try:
            data = json.loads(ppath.read_text(encoding="utf-8"))
            if isinstance(data, dict) and all(
                isinstance(data.get(k), bool) for k in ("is_clang", "scp", "lld", "lld_thin")
            ):
                _CC_CAPS_CACHE[key] = data
                return dict(data)
        except (OSError, ValueError):
            pass
    try:
        vres = subprocess.run([cc, "--version"], text=True, capture_output=True)
        is_clang = vres.returncode == 0 and "clang" in (vres.stdout + vres.stderr).lower()
    except OSError:
        is_clang = False
    scp = False
    if sys.platform == "linux":
        try:
            sres = subprocess.run(
                [cc, "-fstack-clash-protection", "-x", "c", "-", "-fsyntax-only"],
                input="int main(void){return 0;}\n",
                text=True,
                capture_output=True,
            )
            scp = sres.returncode == 0
        except OSError:
            scp = False
    has_lld = is_clang and bool(lld_path) and probe_lld(cc, lld_path, thin=False)
    lld_thin = has_lld and probe_lld(cc, lld_path, thin=True)
    caps = {"is_clang": is_clang, "scp": scp, "lld": has_lld, "lld_thin": lld_thin}
    try:
        pdir.mkdir(parents=True, exist_ok=True)
        ptmp = ppath.with_suffix(f".{os.getpid()}.tmp")
        ptmp.write_text(json.dumps(caps), encoding="utf-8")
        ptmp.replace(ppath)
    except OSError:
        pass
    _CC_CAPS_CACHE[key] = caps
    return dict(caps)


def cc_freestanding_inc_flags(cc: str) -> List[str]:
    cached = _FREESTANDING_INC_FLAGS.get(cc)
    if cached is not None:
        return list(cached)
    res = subprocess.run(
        [cc, "-print-resource-dir"],
        text=True,
        capture_output=True,
    )
    val: List[str] = []
    if res.returncode == 0:
        inc = pathlib.Path(res.stdout.strip()) / "include"
        if (inc / "stdint.h").is_file():
            cand = ["-nostdinc", "-isystem", str(inc)]
            chk = subprocess.run(
                [
                    cc,
                    "-std=c17",
                    "-ffreestanding",
                    "-DRAIN_FREESTANDING",
                    *cand,
                    "-x",
                    "c",
                    "-",
                    "-fsyntax-only",
                ],
                input="#include <float.h>\n#include <limits.h>\n#include <stdint.h>\n",
                text=True,
                capture_output=True,
            )
            if chk.returncode == 0:
                val = cand
    _FREESTANDING_INC_FLAGS[cc] = val
    return list(val)


def stack_clash_flags(cc: str) -> List[str]:
    if sys.platform != "linux":
        return []
    cached = _STACK_CLASH_FLAGS.get(cc)
    if cached is not None:
        return list(cached)
    val = ["-fstack-clash-protection"] if cc_caps(cc)["scp"] else []
    _STACK_CLASH_FLAGS[cc] = val
    return list(val)


def link_flags_for_native(root: pathlib.Path, cc_bin: str, use_lto: bool) -> List[str]:
    tdir = root / "thinlto"
    lld_path = candidate_lld()
    if lld_path and cc_caps(cc_bin)["lld_thin" if use_lto else "lld"]:
        return lld_flags(lld_path, tdir if use_lto else None)
    if sys.platform == "darwin" and use_lto:
        tdir.mkdir(parents=True, exist_ok=True)
        return ["-Xlinker", "-cache_path_lto", "-Xlinker", str(tdir)]
    return []


def ensure_rt_pch(
    root: pathlib.Path,
    cc_bin: str,
    pch_base: List[str],
    pinned: Set[str],
) -> pathlib.Path | None:
    if os.environ.get("RAIN_NO_PCH") == "1" or not cc_caps(cc_bin)["is_clang"]:
        return None
    pch_dir = root / "pch"
    pch_dir.mkdir(parents=True, exist_ok=True)
    key = hash_parts(
        [b"rt-pch-v1", cc_identity_tag(cc_bin), runtime_header_tag()]
        + [f.encode() for f in pch_base]
    )[:24]
    pch_path = pch_dir / f"rt_{key}.pch"
    if not pch_path.is_file():
        pch_tmp = pch_dir / f"rt_{key}.{os.getpid()}.pch"
        res = subprocess.run(
            pch_base + ["-x", "c-header", str(RUNTIME_DIR / "rain_rt.h"), "-o", str(pch_tmp)],
            text=True,
            capture_output=True,
        )
        if res.returncode != 0:
            pch_tmp.unlink(missing_ok=True)
            return None
        pch_tmp.replace(pch_path)
    pinned.add(f"pch/{pch_path.name}")
    return pch_path


def find_cc() -> str:
    env_cc = os.environ.get("RAIN_CC")
    if env_cc:
        return env_cc
    if sys.platform == "darwin" and pathlib.Path("/usr/bin/clang").is_file():
        return "/usr/bin/clang"
    return shutil.which("clang") or "clang"


def is_wasm_target(target: str) -> bool:
    return target in ("wasm32-wasip1", "wasm32-unknown-unknown")


def _cc_supports_wasm32(cc_path: str) -> bool:
    try:
        res = subprocess.run(
            [
                cc_path,
                "--target=wasm32-unknown-unknown",
                "-x",
                "c",
                "-",
                "-c",
                "-o",
                os.devnull,
            ],
            input="int rk_wasm_probe(void) { return 0; }\n",
            text=True,
            capture_output=True,
        )
        return res.returncode == 0
    except OSError:
        return False


def find_wasm_toolchain() -> Tuple[str, str, str]:
    global _WASM_TC_CACHE
    if _WASM_TC_CACHE is not None and not os.environ.get("RAIN_WASM_CC"):
        return _WASM_TC_CACHE
    cc_cands: List[str] = []
    if os.environ.get("RAIN_WASM_CC"):
        cc_cands.append(os.environ["RAIN_WASM_CC"])
    cc_cands.extend(
        [
            find_cc(),
            "/opt/homebrew/opt/llvm/bin/clang",
            "/usr/local/opt/llvm/bin/clang",
            "clang-20",
            "clang-19",
            "clang-18",
            "clang",
        ]
    )
    wasm_cc = ""
    for cand in cc_cands:
        resolved = cand if os.path.isabs(cand) else (shutil.which(cand) or "")
        if resolved and pathlib.Path(resolved).is_file() and _cc_supports_wasm32(resolved):
            wasm_cc = resolved
            break
    if not wasm_cc:
        print(
            "WebAssembly target requires an LLVM clang with wasm32 support "
            "(install Homebrew llvm on macOS or clang on Linux, or set RAIN_WASM_CC)",
            file=sys.stderr,
        )
        raise SystemExit(1)
    cc_dir = pathlib.Path(wasm_cc).resolve().parent
    ld_cands: List[str] = []
    if os.environ.get("RAIN_WASM_LD"):
        ld_cands.append(os.environ["RAIN_WASM_LD"])
    ld_cands.extend(
        [
            str(cc_dir / "wasm-ld"),
            "wasm-ld",
            "wasm-ld-20",
            "wasm-ld-19",
            "wasm-ld-18",
            "/opt/homebrew/opt/lld/bin/wasm-ld",
            "/usr/local/opt/lld/bin/wasm-ld",
            "/opt/homebrew/opt/llvm/bin/wasm-ld",
            "/usr/local/opt/llvm/bin/wasm-ld",
        ]
    )
    wasm_ld = ""
    for cand in ld_cands:
        resolved = cand if os.path.isabs(cand) else (shutil.which(cand) or "")
        if resolved and pathlib.Path(resolved).is_file():
            wasm_ld = resolved
            break
    if not wasm_ld:
        print(
            "WebAssembly target requires wasm-ld on PATH "
            "(install lld / Homebrew llvm, or set RAIN_WASM_LD)",
            file=sys.stderr,
        )
        raise SystemExit(1)
    ar_cands: List[str] = []
    if os.environ.get("RAIN_WASM_AR"):
        ar_cands.append(os.environ["RAIN_WASM_AR"])
    ar_cands.extend(
        [
            str(cc_dir / "llvm-ar"),
            "llvm-ar",
            "llvm-ar-20",
            "llvm-ar-19",
            "llvm-ar-18",
            "/opt/homebrew/opt/llvm/bin/llvm-ar",
            "/usr/local/opt/llvm/bin/llvm-ar",
        ]
    )
    if sys.platform != "darwin":
        ar_cands.append("ar")
    wasm_ar = ""
    for cand in ar_cands:
        resolved = cand if os.path.isabs(cand) else (shutil.which(cand) or "")
        if resolved and pathlib.Path(resolved).is_file():
            wasm_ar = resolved
            break
    if not wasm_ar:
        print(
            "WebAssembly target requires llvm-ar (install llvm / Homebrew llvm, "
            "or set RAIN_WASM_AR)",
            file=sys.stderr,
        )
        raise SystemExit(1)
    _WASM_TC_CACHE = (wasm_cc, wasm_ld, wasm_ar)
    return _WASM_TC_CACHE


def find_wasmtime() -> str:
    cands: List[str] = []
    if os.environ.get("RAIN_WASMTIME"):
        cands.append(os.environ["RAIN_WASMTIME"])
    cands.extend(
        [
            "wasmtime",
            str(pathlib.Path.home() / ".wasmtime" / "bin" / "wasmtime"),
            "/usr/local/bin/wasmtime",
            "/opt/homebrew/bin/wasmtime",
        ]
    )
    for cand in cands:
        resolved = cand if os.path.isabs(cand) else (shutil.which(cand) or "")
        if resolved and pathlib.Path(resolved).is_file() and os.access(resolved, os.X_OK):
            return resolved
    print(
        "running WebAssembly targets requires wasmtime on PATH "
        "(https://wasmtime.dev or set RAIN_WASMTIME)",
        file=sys.stderr,
    )
    raise SystemExit(1)


def wasm_exec_cmd(
    wasm_path: pathlib.Path,
    prog_args: List[str],
    env_map: Dict[str, str] | None = None,
) -> List[str]:
    wt = find_wasmtime()
    cmd = [wt, "run"]
    src_env = env_map if env_map is not None else os.environ
    for key in ("RAIN_TEST_FILTER", "RAIN_CHECK_LEAKS", "RAIN_TEST_JSON_MARKER"):
        if key in src_env:
            cmd.extend(["--env", f"{key}={src_env[key]}"])
    cmd.append(str(wasm_path))
    if prog_args:
        cmd.append("--")
        cmd.extend(prog_args)
    return cmd


def rainc_cache_tag(rainc: pathlib.Path) -> bytes:
    if rainc.parent.name == "toolchain" and rainc.name.startswith("rainc-"):
        return rainc.name.encode()
    if rainc.parent.name == "runtime" and rainc.name.startswith(
        ("librain_rt-", "librain_rt_core-", "librain_rt_wasi-", "librain_rt_wasm-")
    ):
        return rainc.name.encode()
    st = rainc.stat()
    ckey = (str(rainc), st.st_size, st.st_mtime_ns)
    cached = _RAINC_TAG_CACHE.get(ckey)
    if cached is not None:
        return cached
    digest = hashlib.sha256(rainc.read_bytes()).hexdigest()[:16]
    tag = f"prebuilt-{digest}".encode()
    _RAINC_TAG_CACHE[ckey] = tag
    return tag


def pin_rainc(root: pathlib.Path, rainc: pathlib.Path) -> Set[str]:
    if rainc.parent == root / "toolchain":
        return {f"toolchain/{rainc.name}"}
    return set()


def runtime_header_tag() -> bytes:
    chdr = RUNTIME_DIR / "rain_rt_core.h"
    hdr = RUNTIME_DIR / "rain_rt.h"
    if not chdr.is_file() or not hdr.is_file():
        print(f"rain runtime header missing under {RUNTIME_DIR}", file=sys.stderr)
        raise SystemExit(1)
    cst = chdr.stat()
    st = hdr.stat()
    ckey = (str(chdr), cst.st_size, cst.st_mtime_ns, str(hdr), st.st_size, st.st_mtime_ns)
    cached = _RT_HDR_TAG_CACHE.get(ckey)
    if cached is not None:
        return cached
    digest = hash_parts([chdr.read_bytes(), hdr.read_bytes()])[:16].encode()
    _RT_HDR_TAG_CACHE[ckey] = digest
    return digest


def _archive_c_units(
    out_path: pathlib.Path,
    rt_dir: pathlib.Path,
    cc: str,
    c_names: List[str],
    flags: List[str],
    ar_bin: str = "ar",
) -> None:
    out_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_dir = out_path.parent / f".rt-{out_path.stem}.{os.getpid()}"
    a_tmp = out_path.with_suffix(f".{os.getpid()}.tmp.a")
    try:
        if tmp_dir.exists():
            shutil.rmtree(tmp_dir)
        tmp_dir.mkdir(parents=True, exist_ok=True)

        def compile_unit(name: str) -> str:
            src = rt_dir / name
            obj = tmp_dir / f"{pathlib.Path(name).stem}.o"
            res = subprocess.run(
                [cc] + flags + ["-c", str(src), "-o", str(obj)],
                text=True,
                capture_output=True,
            )
            if res.returncode != 0:
                sys.stderr.write(res.stderr)
                raise SystemExit(1)
            return str(obj)

        jobs = max(1, min(len(c_names), os.cpu_count() or 4))
        from concurrent.futures import ThreadPoolExecutor

        with ThreadPoolExecutor(max_workers=jobs) as pool:
            objs = list(pool.map(compile_unit, c_names))
        a_tmp.unlink(missing_ok=True)
        ares = subprocess.run(
            [ar_bin, "rcs", str(a_tmp)] + objs,
            text=True,
            capture_output=True,
        )
        if ares.returncode != 0:
            sys.stderr.write(ares.stderr)
            raise SystemExit(1)
        a_tmp.replace(out_path)
    finally:
        a_tmp.unlink(missing_ok=True)
        if tmp_dir.exists():
            shutil.rmtree(tmp_dir, ignore_errors=True)


def build_core_runtime_archive_to(
    out_path: pathlib.Path,
    rt_dir: pathlib.Path,
    cc: str,
    release: bool,
    sanitize: bool = False,
    tsan: bool = False,
    cpu: str = "generic",
) -> None:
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
    ] + stack_clash_flags(cc) + cc_cpu_flags(cpu)
    cc_is_san = sanitize or tsan or ("san" in pathlib.Path(cc).name.lower())
    if not cc_is_san:
        flags += cc_freestanding_inc_flags(cc)
        flags += ["-ffunction-sections", "-fdata-sections"]
    if release:
        flags.append("-DRAIN_RELEASE")
    else:
        flags.append("-g")
    if sanitize:
        flags += [
            "-fsanitize=address,undefined",
            "-fno-sanitize=function",
            "-fno-omit-frame-pointer",
        ]
    if tsan:
        flags += ["-fsanitize=thread", "-fno-omit-frame-pointer"]
    _archive_c_units(out_path, rt_dir, cc, list(CORE_RUNTIME_SRCS), flags)


def _hosted_rt_flags(
    rt_dir: pathlib.Path,
    cc: str,
    release: bool,
    sanitize: bool,
    sim: bool,
    tsan: bool,
    cpu: str = "generic",
) -> List[str]:
    opt = "-O3" if release else ("-O1" if (sanitize or tsan) else "-O0")
    flags = [
        "-std=c17",
        "-fPIC",
        "-fno-math-errno",
        "-ffp-contract=off",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-Wno-unused-function",
        opt,
        "-I",
        str(rt_dir),
    ] + stack_clash_flags(cc) + cc_cpu_flags(cpu)
    cc_is_san = sanitize or tsan or ("san" in pathlib.Path(cc).name.lower())
    if not cc_is_san:
        flags += ["-ffunction-sections", "-fdata-sections"]
    if release:
        flags.append("-DRAIN_RELEASE")
    else:
        flags.append("-g")
    if sanitize:
        flags += [
            "-fsanitize=address,undefined",
            "-fno-sanitize=function",
            "-fno-omit-frame-pointer",
        ]
    if tsan:
        flags += ["-fsanitize=thread", "-fno-omit-frame-pointer"]
    if sim:
        flags.append("-DRAIN_SIM_MODE")
    return flags


def build_os_runtime_archive_to(
    out_path: pathlib.Path,
    rt_dir: pathlib.Path,
    cc: str,
    release: bool,
    sanitize: bool = False,
    sim: bool = False,
    tsan: bool = False,
    cpu: str = "generic",
) -> None:
    flags = _hosted_rt_flags(rt_dir, cc, release, sanitize, sim, tsan, cpu=cpu)
    _archive_c_units(out_path, rt_dir, cc, list(OS_RUNTIME_SRCS), flags)


def build_runtime_archive_to(
    out_path: pathlib.Path,
    rt_dir: pathlib.Path,
    cc: str,
    release: bool,
    sanitize: bool = False,
    sim: bool = False,
    tsan: bool = False,
    cpu: str = "generic",
) -> None:
    flags = _hosted_rt_flags(rt_dir, cc, release, sanitize, sim, tsan, cpu=cpu)
    c_names = [name for name in RUNTIME_NAMES if name.endswith(".c")]
    _archive_c_units(out_path, rt_dir, cc, c_names, flags)


def ensure_core_runtime_archive(
    root: pathlib.Path,
    release: bool = False,
    sanitize: bool = False,
    tsan: bool = False,
    pinned: Set[str] | None = None,
    cpu: str = "generic",
) -> pathlib.Path:
    if cpu == "generic" and not sanitize and not tsan and not os.environ.get("RAIN_CC"):
        prebuilt = PREBUILT_RT_CORE_REL if release else PREBUILT_RT_CORE_DEV
        if prebuilt.is_file():
            return prebuilt
    missing = [str(p) for p in CORE_RUNTIME_FILES if not p.is_file()]
    if missing:
        print(f"rain core runtime files missing under {RUNTIME_DIR}: {missing[0]}", file=sys.stderr)
        raise SystemExit(1)
    rt_cache = root / "runtime"
    rt_cache.mkdir(parents=True, exist_ok=True)
    cc = find_cc()
    opt = "-O3" if release else ("-O1" if (sanitize or tsan) else "-O0")
    san_tag = b"tsan" if tsan else (b"san_nofn" if sanitize else b"std")
    scp_tag = b"scp" if stack_clash_flags(cc) else b"noscp"
    fs_tag = b"nostdinc" if cc_freestanding_inc_flags(cc) else b"stdinc"
    cpu_tag = b"" if cpu == "generic" else f"cpu:{cpu}".encode()
    key_parts = [cc.encode(), opt.encode(), b"core_pic", san_tag, scp_tag, fs_tag]
    if cpu_tag:
        key_parts.append(cpu_tag)
    key = hash_parts(key_parts + [p.read_bytes() for p in CORE_RUNTIME_FILES])
    arc_path = rt_cache / f"librain_rt_core-{key[:16]}.a"
    if not arc_path.is_file():
        build_core_runtime_archive_to(
            arc_path, RUNTIME_DIR, cc, release=release, sanitize=sanitize, tsan=tsan, cpu=cpu
        )
    rel_pin = f"runtime/{arc_path.name}"
    if pinned is not None:
        pinned.add(rel_pin)
    else:
        enforce_lru(root, {rel_pin})
    return arc_path


def ensure_os_runtime_archive(
    root: pathlib.Path,
    release: bool = False,
    sanitize: bool = False,
    sim: bool = False,
    tsan: bool = False,
    pinned: Set[str] | None = None,
    cpu: str = "generic",
) -> pathlib.Path:
    missing = [str(p) for p in OS_RUNTIME_FILES if not p.is_file()]
    if missing:
        print(f"rain os runtime files missing under {RUNTIME_DIR}: {missing[0]}", file=sys.stderr)
        raise SystemExit(1)
    rt_cache = root / "runtime"
    rt_cache.mkdir(parents=True, exist_ok=True)
    cc = find_cc()
    opt = "-O3" if release else ("-O1" if (sanitize or tsan) else "-O0")
    san_tag = b"tsan" if tsan else (b"san_nofn" if sanitize else b"std")
    scp_tag = b"scp" if stack_clash_flags(cc) else b"noscp"
    cpu_tag = b"" if cpu == "generic" else f"cpu:{cpu}".encode()
    key_parts = [cc.encode(), opt.encode(), b"os_pic", san_tag, scp_tag, b"sim" if sim else b"real"]
    if cpu_tag:
        key_parts.append(cpu_tag)
    key = hash_parts(key_parts + [p.read_bytes() for p in OS_RUNTIME_FILES])
    arc_path = rt_cache / f"librain_rt_os-{key[:16]}.a"
    if not arc_path.is_file():
        build_os_runtime_archive_to(
            arc_path, RUNTIME_DIR, cc, release=release, sanitize=sanitize,
            sim=sim, tsan=tsan, cpu=cpu,
        )
    rel_pin = f"runtime/{arc_path.name}"
    if pinned is not None:
        pinned.add(rel_pin)
    else:
        enforce_lru(root, {rel_pin})
    return arc_path


def ensure_runtime_archive(
    root: pathlib.Path,
    release: bool = False,
    sanitize: bool = False,
    sim: bool = False,
    tsan: bool = False,
    pinned: Set[str] | None = None,
    cpu: str = "generic",
) -> pathlib.Path:
    if cpu == "generic" and not sanitize and not sim and not tsan and not os.environ.get("RAIN_CC"):
        prebuilt = PREBUILT_RT_REL if release else PREBUILT_RT_DEV
        if prebuilt.is_file():
            return prebuilt
    missing = [str(p) for p in RUNTIME_FILES if not p.is_file()]
    if missing:
        print(f"rain runtime files missing under {RUNTIME_DIR}: {missing[0]}", file=sys.stderr)
        raise SystemExit(1)
    rt_cache = root / "runtime"
    rt_cache.mkdir(parents=True, exist_ok=True)
    cc = find_cc()
    opt = "-O3" if release else ("-O1" if (sanitize or tsan) else "-O0")
    san_tag = b"tsan" if tsan else (b"san_nofn" if sanitize else b"std")
    scp_tag = b"scp" if stack_clash_flags(cc) else b"noscp"
    cpu_tag = b"" if cpu == "generic" else f"cpu:{cpu}".encode()
    key_parts = [cc.encode(), opt.encode(), b"pic", san_tag, scp_tag, b"sim" if sim else b"real"]
    if cpu_tag:
        key_parts.append(cpu_tag)
    key = hash_parts(key_parts + [p.read_bytes() for p in RUNTIME_FILES])
    arc_path = rt_cache / f"librain_rt-{key[:16]}.a"
    if not arc_path.is_file():
        build_runtime_archive_to(
            arc_path, RUNTIME_DIR, cc, release=release, sanitize=sanitize,
            sim=sim, tsan=tsan, cpu=cpu,
        )
    rel_pin = f"runtime/{arc_path.name}"
    if pinned is not None:
        pinned.add(rel_pin)
    else:
        enforce_lru(root, {rel_pin})
    return arc_path


def ensure_wasm_runtime_archives(
    root: pathlib.Path,
    target: str,
    release: bool = False,
    pinned: Set[str] | None = None,
) -> Tuple[pathlib.Path, pathlib.Path]:
    missing = [str(p) for p in CORE_RUNTIME_FILES + WASM_RUNTIME_FILES if not p.is_file()]
    if missing:
        print(
            f"rain wasm runtime files missing under {RUNTIME_DIR}: {missing[0]}",
            file=sys.stderr,
        )
        raise SystemExit(1)
    rt_cache = root / "runtime"
    rt_cache.mkdir(parents=True, exist_ok=True)
    wasm_cc, _, wasm_ar = find_wasm_toolchain()
    opt = "-O3" if release else "-O0"
    fs_inc = cc_freestanding_inc_flags(wasm_cc)
    base_flags = [
        f"--target={target}",
        "-std=c17",
        "-ffreestanding",
        "-DRAIN_FREESTANDING",
        "-DRAIN_WASM_RT",
        "-fno-math-errno",
        "-ffp-contract=off",
        "-ffunction-sections",
        "-fdata-sections",
        *fs_inc,
        "-Wall",
        "-Wextra",
        "-Werror",
        opt,
        "-I",
        str(RUNTIME_DIR),
    ] + (["-DRAIN_RELEASE"] if release else ["-g"])
    core_key = hash_parts(
        [wasm_cc.encode(), wasm_ar.encode(), target.encode(), opt.encode(), b"wasm_core_v1"]
        + [p.read_bytes() for p in CORE_RUNTIME_FILES]
    )
    core_arc = rt_cache / f"librain_rt_core-wasm-{core_key[:16]}.a"
    if not core_arc.is_file():
        _archive_c_units(
            core_arc, RUNTIME_DIR, wasm_cc, list(CORE_RUNTIME_SRCS), base_flags, ar_bin=wasm_ar
        )
    wasi_val = "1" if target == "wasm32-wasip1" else "0"
    pfx = "librain_rt_wasi" if target == "wasm32-wasip1" else "librain_rt_wasm"
    wasm_key = hash_parts(
        [
            wasm_cc.encode(),
            wasm_ar.encode(),
            target.encode(),
            opt.encode(),
            wasi_val.encode(),
            b"wasm_shim_v1",
        ]
        + [p.read_bytes() for p in WASM_RUNTIME_FILES]
    )
    wasm_arc = rt_cache / f"{pfx}-{wasm_key[:16]}.a"
    if not wasm_arc.is_file():
        _archive_c_units(
            wasm_arc,
            RUNTIME_DIR,
            wasm_cc,
            list(WASM_RUNTIME_SRCS),
            base_flags + [f"-DRAIN_WASM_WASI={wasi_val}"],
            ar_bin=wasm_ar,
        )
    pins = {f"runtime/{core_arc.name}", f"runtime/{wasm_arc.name}"}
    if pinned is not None:
        pinned.update(pins)
    else:
        enforce_lru(root, pins)
    return core_arc, wasm_arc


def runtime_compile_args(
    root: pathlib.Path,
    release: bool = False,
    sanitize: bool = False,
    sim: bool = False,
    tsan: bool = False,
) -> Tuple[List[str], pathlib.Path]:
    arc = ensure_runtime_archive(
        root, release=release, sanitize=sanitize, sim=sim, tsan=tsan
    )
    return ["-I", str(RUNTIME_DIR)], arc


def version_string() -> str:
    os_name = platform.system().lower()
    arch = platform.machine().lower()
    return f"rain {RAIN_VERSION} ({os_name}-{arch})"


def find_project_root(start: pathlib.Path | None = None) -> pathlib.Path | None:
    cur = (start if start is not None else pathlib.Path.cwd()).resolve()
    if cur.is_file():
        cur = cur.parent
    for cand in (cur, *cur.parents):
        if (cand / "rain.toml").is_file():
            return cand
    return None


def project_src_dir(manifest_dir: pathlib.Path) -> pathlib.Path:
    base = manifest_dir.resolve()
    src_rel = "src"
    manifest = base / "rain.toml"
    try:
        meta = tomllib.loads(manifest.read_text(encoding="utf-8"))
        pkg = meta.get("package", {})
        if isinstance(pkg, dict) and isinstance(pkg.get("src_dir"), str) and pkg["src_dir"]:
            src_rel = pkg["src_dir"]
    except (OSError, tomllib.TOMLDecodeError):
        pass
    cand = (base / src_rel).resolve()
    return cand if cand.is_relative_to(base) else (base / "src").resolve()


def default_project_entry(prefer_lib: bool = False) -> pathlib.Path | None:
    proj = find_project_root()
    if proj is None:
        return None
    base = proj.resolve()
    src_dir = project_src_dir(proj)
    try:
        meta = tomllib.loads((base / "rain.toml").read_text(encoding="utf-8"))
        pkg = meta.get("package", {})
        entry_rel = pkg.get("entry") if isinstance(pkg, dict) else None
        if isinstance(entry_rel, str) and entry_rel and "\x00" not in entry_rel:
            for root_dir in (base, src_dir):
                raw = root_dir / entry_rel
                if raw.is_symlink():
                    continue
                cand = raw.resolve()
                if cand.is_relative_to(base) and cand.is_file():
                    return cand
            return None
    except (OSError, tomllib.TOMLDecodeError):
        pass
    names = ("lib.rain", "main.rain") if prefer_lib else ("main.rain", "lib.rain")
    for name in names:
        cand = src_dir / name
        if cand.is_file():
            return cand
    return None


def discover_project_sources() -> List[pathlib.Path]:
    proj = find_project_root()
    if proj is None:
        return []
    src_dir = project_src_dir(proj)
    if not src_dir.is_dir():
        return []
    return [
        p for p in sorted(src_dir.rglob("*.rain"))
        if p.is_file() and not p.is_symlink()
    ]


TEST_DECL_RE = re.compile(r'^\s*test\s+"', re.MULTILINE)


def has_inline_tests(src_path: pathlib.Path) -> bool:
    try:
        cleaned = strip_line_comments(src_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError):
        return False
    return bool(TEST_DECL_RE.search(cleaned))


def discover_project_tests() -> List[pathlib.Path]:
    proj = find_project_root()
    if proj is None:
        return []
    src_dir = project_src_dir(proj)
    found: List[pathlib.Path] = []
    if src_dir.is_dir():
        for p in sorted(src_dir.rglob("*.rain")):
            if p.is_file() and not p.is_symlink() and has_inline_tests(p):
                found.append(p)
    if found:
        return found
    for name in ("main.rain", "lib.rain"):
        entry = src_dir / name
        if entry.is_file():
            return [entry]
    return []


def ensure_rainc(root: pathlib.Path, sanitize: bool = False) -> pathlib.Path:
    if not sanitize and PREBUILT_RAINC.is_file() and os.access(PREBUILT_RAINC, os.X_OK):
        return PREBUILT_RAINC
    missing = [str(p) for p in SRC_FILES if not p.is_file()]
    if missing:
        print(f"rainc source files missing under {SRC_DIR}: {missing[0]}", file=sys.stderr)
        raise SystemExit(1)
    tc_dir = root / "toolchain"
    tc_dir.mkdir(parents=True, exist_ok=True)
    cc = find_cc()
    key = hash_parts(
        [cc.encode(), b"san" if sanitize else b"std"]
        + [p.read_bytes() for p in SRC_FILES]
    )
    bin_path = tc_dir / f"rainc-{key[:16]}"
    if not bin_path.is_file():
        tmp = bin_path.with_suffix(f".{os.getpid()}.tmp")
        flags = ["-std=c17", "-O2", "-Wall", "-Wextra", "-Werror"]
        if sanitize:
            flags = [
                "-std=c17",
                "-O1",
                "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer",
                "-Wall",
                "-Wextra",
                "-Werror",
            ]
        c_srcs = [p for p in SRC_FILES if p.suffix == ".c"]
        obj_dir = tc_dir / f".rainc-objs-{key[:12]}.{os.getpid()}"
        try:
            if obj_dir.exists():
                shutil.rmtree(obj_dir)
            obj_dir.mkdir(parents=True, exist_ok=True)

            def compile_src(src_p: pathlib.Path) -> str:
                obj = obj_dir / f"{src_p.stem}.o"
                cres = subprocess.run(
                    [cc] + flags + ["-c", str(src_p), "-o", str(obj)],
                    text=True,
                    capture_output=True,
                )
                if cres.returncode != 0:
                    sys.stderr.write(cres.stderr)
                    raise SystemExit(1)
                return str(obj)

            jobs = max(1, min(len(c_srcs), os.cpu_count() or 4))
            from concurrent.futures import ThreadPoolExecutor

            with ThreadPoolExecutor(max_workers=jobs) as pool:
                objs = list(pool.map(compile_src, c_srcs))
            res = subprocess.run(
                [cc] + flags + objs + ["-lm", "-o", str(tmp)],
                text=True,
                capture_output=True,
            )
            if res.returncode != 0:
                sys.stderr.write(res.stderr)
                raise SystemExit(1)
            tmp.replace(bin_path)
        finally:
            tmp.unlink(missing_ok=True)
            shutil.rmtree(obj_dir, ignore_errors=True)
    if not sanitize:
        ensure_rain_fast(root)
    enforce_lru(root, {f"toolchain/{bin_path.name}"})
    return bin_path


def fast_fnv128_hex(data: bytes) -> str:
    h1 = 14695981039346656037
    h2 = 7809847782465536322
    mask = (1 << 64) - 1
    for b in data:
        h1 = ((h1 ^ b) * 1099511628211) & mask
        h2 = ((h2 ^ (b ^ 0x5A)) * 1099511628211) & mask
    return f"{h1:016x}{h2:016x}"


def fast_imports_hash(path: pathlib.Path) -> str:
    raw = path.read_bytes()
    h1 = 14695981039346656037
    h2 = 7809847782465536322
    mask = (1 << 64) - 1
    for line in raw.splitlines():
        s = line.lstrip(b" \t")
        if len(s) >= 7 and s[:6] == b"import" and s[6:7] in (b" ", b"\t"):
            trimmed = s.rstrip(b" \t\r\n") + b"\n"
            for b in trimmed:
                h1 = ((h1 ^ b) * 1099511628211) & mask
                h2 = ((h2 ^ (b ^ 0x5A)) * 1099511628211) & mask
    return f"{h1:016x}{h2:016x}"


def ensure_rain_fast(root: pathlib.Path) -> None:
    if PREBUILT_RAIN_FAST.is_file() and os.access(PREBUILT_RAIN_FAST, os.X_OK):
        return
    if not FAST_CLI_SRC.is_file():
        return
    tc_dir = root / "toolchain"
    tc_dir.mkdir(parents=True, exist_ok=True)
    out = tc_dir / "rain-fast"
    self_py = pathlib.Path(__file__).resolve()
    try:
        if out.is_file() and os.access(out, os.X_OK):
            om = out.stat().st_mtime_ns
            if om >= FAST_CLI_SRC.stat().st_mtime_ns and om >= self_py.stat().st_mtime_ns:
                return
    except OSError:
        pass
    cc = find_cc()
    tmp = tc_dir / f".rain-fast.{os.getpid()}.tmp"
    vstr = version_string()
    res = subprocess.run(
        [
            cc,
            "-std=c17",
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            f'-DRAIN_FAST_VERSION_STR="{vstr}"',
            str(FAST_CLI_SRC),
            "-o",
            str(tmp),
        ],
        text=True,
        capture_output=True,
    )
    if res.returncode == 0:
        tmp.replace(out)
    else:
        tmp.unlink(missing_ok=True)


def _fast_watch_line(p: pathlib.Path) -> str | None:
    try:
        st = p.stat()
    except OSError:
        return None
    sec = st.st_mtime_ns // 1_000_000_000
    nsec = st.st_mtime_ns % 1_000_000_000
    return f"WATCH {sec} {nsec} {st.st_size} {p}"


def _fast_manifest_lines(entry_resolved: pathlib.Path) -> List[str]:
    lines: List[str] = []
    seen_dirs: Set[pathlib.Path] = set()
    for base in (entry_resolved.parent, pathlib.Path.cwd().resolve()):
        cur = base
        while True:
            if cur in seen_dirs:
                break
            seen_dirs.add(cur)
            for name in ("rain.toml", "rain.lock", "rain.ffi.json"):
                cand = cur / name
                wl = _fast_watch_line(cand)
                lines.append(wl if wl is not None else f"ABSENT {cand}")
            if cur.parent == cur:
                break
            cur = cur.parent
    return lines


def _write_stamp_atomic(path: pathlib.Path, lines: List[str]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(f".{os.getpid()}.tmp")
    tmp.write_text("\n".join(lines) + "\n", encoding="utf-8")
    tmp.replace(path)


def write_fast_check_stamp(
    root: pathlib.Path,
    rainc: pathlib.Path,
    entry_resolved: pathlib.Path,
    dep_mods: List[pathlib.Path],
    iface_paths: List[pathlib.Path],
    forbid_comments: bool,
) -> None:
    cc_env = os.environ.get("RAIN_CC") or "default"
    fbit = "1" if forbid_comments else "0"
    key = fast_fnv128_hex(f"chk\n{entry_resolved}\n{fbit}\n{cc_env}".encode())
    lines = [
        "V1",
        "KIND chk",
        f"PREFIX {PREFIX_ROOT}",
        f"ENTRY {entry_resolved}",
        f"FORBID {fbit}",
        f"CC {cc_env}",
        f"RAINC {rainc}",
        f"IMPHASH {fast_imports_hash(entry_resolved)}",
    ]
    for ip in iface_paths:
        lines.append(f"IFACE {ip}")
    watch_paths: List[pathlib.Path] = [rainc] + dep_mods + iface_paths
    if SRC_DIR.is_dir():
        watch_paths.extend(p for p in SRC_FILES if p.is_file())
    for wp in watch_paths:
        wl = _fast_watch_line(wp)
        if wl is None:
            return
        lines.append(wl)
    lines.extend(_fast_manifest_lines(entry_resolved))
    _write_stamp_atomic(root / "fast_stamps" / f"chk-{key}.stamp", lines)


def write_fast_build_stamp(
    root: pathlib.Path,
    rainc: pathlib.Path,
    entry_resolved: pathlib.Path,
    order: List[pathlib.Path],
    bin_path: pathlib.Path,
    out_path: pathlib.Path | None,
    release: bool,
    cpu: str,
    forbid_comments: bool,
) -> None:
    cc_env = os.environ.get("RAIN_CC") or "default"
    cc_path = shutil.which(find_cc())
    ld_path = shutil.which("ld")
    lld_path = candidate_lld()
    lld_choice = "off" if os.environ.get("RAIN_NO_LLD") == "1" else (lld_path or "-")
    rbit = "1" if release else "0"
    fbit = "1" if forbid_comments else "0"
    out_real = str(out_path.resolve()) if out_path is not None else "-"
    key_s = f"bld\n{entry_resolved}\n{rbit}\n{cpu}\n{fbit}\n{out_real}\n{cc_env}"
    key = fast_fnv128_hex(key_s.encode())
    lines = [
        "V1",
        "KIND bld",
        f"PREFIX {PREFIX_ROOT}",
        f"ENTRY {entry_resolved}",
        f"REL {rbit}",
        f"CPU {cpu}",
        f"FORBID {fbit}",
        f"OUT {out_real}",
        f"CC {cc_env}",
        f"CC_PATH {cc_path or '-'}",
        f"LD_PATH {ld_path or '-'}",
        f"LLD {lld_choice}",
        f"BIN {bin_path}",
    ]
    watch_paths: List[pathlib.Path] = [rainc, bin_path] + order
    for path in (cc_path, lld_path, ld_path):
        if path:
            watch_paths.append(pathlib.Path(path))
    if out_path is not None:
        watch_paths.append(out_path.resolve())
    if SRC_DIR.is_dir():
        watch_paths.extend(p for p in SRC_FILES if p.is_file())
    if RUNTIME_DIR.is_dir():
        watch_paths.extend(p for p in RUNTIME_FILES if p.is_file())
    for wp in watch_paths:
        wl = _fast_watch_line(wp)
        if wl is None:
            return
        lines.append(wl)
    lines.extend(_fast_manifest_lines(entry_resolved))
    _write_stamp_atomic(root / "fast_stamps" / f"bld-{key}.stamp", lines)


def strip_line_comments(text: str) -> str:
    out: List[str] = []
    i = 0
    n = len(text)
    in_str = False
    in_chr = False
    while i < n:
        c = text[i]
        if c == "\n":
            in_str = False
            in_chr = False
            out.append(c)
            i += 1
            continue
        if in_str:
            if c == "\\" and i + 1 < n:
                out.append(text[i : i + 2])
                i += 2
                continue
            if c == '"':
                in_str = False
            out.append(c)
            i += 1
            continue
        if in_chr:
            if c == "\\" and i + 1 < n:
                out.append(text[i : i + 2])
                i += 2
                continue
            if c == "'":
                in_chr = False
            out.append(c)
            i += 1
            continue
        if c == '"':
            in_str = True
            out.append(c)
            i += 1
            continue
        if c == "'":
            in_chr = True
            out.append(c)
            i += 1
            continue
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                i += 1
            continue
        out.append(c)
        i += 1
    return "".join(out)


def scan_ffi_externs(
    rainc: pathlib.Path,
    mod_path: pathlib.Path,
    root: pathlib.Path,
    pinned: Set[str],
) -> List[str]:
    iface_dir = root / "ifaces"
    iface_dir.mkdir(parents=True, exist_ok=True)
    fkey = hash_parts([b"ffi-syms-v1", rainc_cache_tag(rainc), mod_path.read_bytes()])[:24]
    fpath = iface_dir / f"ffi_{fkey}.json"
    pinned.add(f"ifaces/{fpath.name}")
    if fpath.is_file():
        try:
            cached = json.loads(fpath.read_text(encoding="utf-8"))
            if isinstance(cached, list) and all(isinstance(s, str) for s in cached):
                return cached
        except (OSError, ValueError):
            pass
    res = subprocess.run(
        [str(rainc), "ffi-symbols", str(mod_path)], text=True, capture_output=True
    )
    if res.returncode != 0:
        sys.stderr.write(res.stderr)
        sys.stdout.write(res.stdout)
        raise SystemExit(res.returncode)
    try:
        syms = json.loads(res.stdout)
    except ValueError as exc:
        ffi_error(f"invalid rainc ffi-symbols output for {mod_path}: {exc}")
    if not isinstance(syms, list):
        ffi_error(f"invalid rainc ffi-symbols output for {mod_path}")
    out = [s for s in syms if isinstance(s, str)]
    ftmp = fpath.with_suffix(f".{os.getpid()}.tmp")
    ftmp.write_text(json.dumps(out), encoding="utf-8")
    ftmp.replace(fpath)
    return out


def scan_export_symbols(rainc: pathlib.Path, mod_path: pathlib.Path) -> List[str]:
    res = subprocess.run(
        [str(rainc), "export-symbols", str(mod_path)], text=True, capture_output=True
    )
    if res.returncode != 0:
        sys.stderr.write(res.stderr)
        sys.stdout.write(res.stdout)
        raise SystemExit(res.returncode)
    try:
        syms = json.loads(res.stdout)
    except ValueError as exc:
        ffi_error(f"invalid rainc export-symbols output for {mod_path}: {exc}")
    if not isinstance(syms, list):
        ffi_error(f"invalid rainc export-symbols output for {mod_path}")
    return [s for s in syms if isinstance(s, str)]


def parse_imports(src_path: pathlib.Path) -> List[str]:
    try:
        if not src_path.is_file():
            raise OSError(f"not a regular file: {src_path}")
        text = src_path.read_bytes().decode("utf-8")
    except (OSError, UnicodeDecodeError) as exc:
        print(f"rain: cannot read '{src_path}' as UTF-8 Rain source: {exc}", file=sys.stderr)
        raise SystemExit(1)
    return IMPORT_RE.findall(strip_line_comments(text))


def find_mod_in_dir(search_dir: pathlib.Path, mod_name: str) -> pathlib.Path:
    snake = re.sub(r"(?<!^)(?=[A-Z])", "_", mod_name).lower()
    for cand in (
        search_dir / f"{snake}.rain",
        search_dir / f"{mod_name.lower()}.rain",
        search_dir / f"{mod_name}.rain",
    ):
        if cand.is_file():
            return cand
    return search_dir / f"{snake}.rain"


def resolve_module_path(
    base_dir: pathlib.Path,
    raw_imp: str,
    deps: Dict[str, pathlib.Path],
    project_src: pathlib.Path | None = None,
) -> pathlib.Path:
    if "." not in raw_imp:
        cand = find_mod_in_dir(base_dir, raw_imp)
        if cand.is_file() or project_src is None:
            return cand
        root_cand = find_mod_in_dir(project_src, raw_imp)
        return root_cand if root_cand.is_file() else cand
    parts = raw_imp.split(".")
    mod_name = parts[-1]
    pkg = parts[0]
    sub = parts[1:-1]
    if pkg == "std":
        root_dir = STD_DIR
        for s in sub:
            root_dir = root_dir / s
        return find_mod_in_dir(root_dir, mod_name)
    if pkg in deps:
        dep_root = deps[pkg]
        cand_roots = [dep_root]
        dep_toml = dep_root / "rain.toml"
        if dep_toml.is_file():
            try:
                dmeta = tomllib.loads(dep_toml.read_text())
                pkg_tbl = dmeta.get("package", {})
                if isinstance(pkg_tbl, dict) and isinstance(pkg_tbl.get("src_dir"), str):
                    src_dir = (dep_root / pkg_tbl["src_dir"]).resolve()
                    if not src_dir.is_relative_to(dep_root):
                        raise SystemExit("package src_dir must be inside the dependency")
                    cand_roots.append(src_dir)
            except tomllib.TOMLDecodeError as exc:
                print(f"invalid rain.toml at {dep_toml}: {exc}", file=sys.stderr)
                raise SystemExit(1)
        cand_roots.append(dep_root / "src")
        for base in cand_roots:
            cur_dir = base
            for s in sub:
                cur_dir = cur_dir / s
            hit = find_mod_in_dir(cur_dir, mod_name)
            if hit.is_file():
                return hit
        last_dir = cand_roots[-1]
        for s in sub:
            last_dir = last_dir / s
        return find_mod_in_dir(last_dir, mod_name)
    root_dir = base_dir
    for s in parts[:-1]:
        root_dir = root_dir / s
    cand = find_mod_in_dir(root_dir, mod_name)
    if cand.is_file() or project_src is None:
        return cand
    proj_dir = project_src
    for s in parts[:-1]:
        proj_dir = proj_dir / s
    root_cand = find_mod_in_dir(proj_dir, mod_name)
    return root_cand if root_cand.is_file() else cand


def module_project_src(
    mod_path: pathlib.Path, entry_dir: pathlib.Path
) -> pathlib.Path | None:
    import rain_pkg

    rp = mod_path.resolve()
    mdir = rain_pkg.find_manifest_dir(rp.parent, REPO_ROOT)
    if mdir is not None:
        ps = project_src_dir(mdir)
        if rp.is_relative_to(ps):
            return ps
        if rp.is_relative_to(mdir.resolve()):
            return mdir.resolve()
    ed = entry_dir.resolve()
    if rp.is_relative_to(ed):
        return ed
    return None


def collect_module_order(
    entry: pathlib.Path,
    allow_missing: bool = False,
) -> Tuple[List[pathlib.Path], Dict[pathlib.Path, List[pathlib.Path]]]:
    import rain_pkg

    base_dir = entry.resolve().parent
    root_manifest = rain_pkg.find_manifest_dir(base_dir, REPO_ROOT)
    locked = root_manifest is not None and (root_manifest / "rain.lock").is_file()
    manifests: Dict[pathlib.Path, Dict[str, pathlib.Path]] = {}

    def load(directory: pathlib.Path) -> Dict[str, pathlib.Path]:
        mdir = rain_pkg.find_manifest_dir(directory, REPO_ROOT)
        if mdir is None:
            return {}
        if mdir not in manifests:
            manifests[mdir], _ = rain_pkg.resolve_manifest_deps(
                mdir, cache_root(), require_lock=locked and mdir != root_manifest
            )
        return manifests[mdir]

    root_deps = load(base_dir)
    visited: Set[pathlib.Path] = set()
    active: Set[pathlib.Path] = set()
    order: List[pathlib.Path] = []
    deps_map: Dict[pathlib.Path, List[pathlib.Path]] = {}

    def visit(p: pathlib.Path) -> None:
        rp = p.resolve()
        if rp in active:
            print(f"cyclic module import involving {rp.name}", file=sys.stderr)
            raise SystemExit(1)
        if rp in visited:
            return
        active.add(rp)
        local_deps = dict(root_deps)
        local_deps.update(load(rp.parent))
        deps: List[pathlib.Path] = []
        mod_src = module_project_src(rp, base_dir)
        for mod in parse_imports(rp):
            dp = resolve_module_path(rp.parent, mod, local_deps, project_src=mod_src)
            if not dp.is_file():
                if allow_missing:
                    continue
                print(
                    f"{rp}: import error: module '{mod}' not found (expected {dp})",
                    file=sys.stderr,
                )
                raise SystemExit(1)
            deps.append(dp.resolve())
            visit(dp)
        active.remove(rp)
        visited.add(rp)
        deps_map[rp] = deps
        order.append(rp)

    visit(entry)
    return order, deps_map


def transitive_deps(
    mod: pathlib.Path,
    deps_map: Dict[pathlib.Path, List[pathlib.Path]],
) -> List[pathlib.Path]:
    seen: Set[pathlib.Path] = set()
    out: List[pathlib.Path] = []

    def walk(cur: pathlib.Path) -> None:
        for d in deps_map.get(cur, []):
            if d in seen:
                continue
            seen.add(d)
            walk(d)
            out.append(d)

    walk(mod)
    return out


def emit_json_error(
    message: str,
    *,
    code: str = "R901",
    file_path: str = "",
    diagnostics: Optional[List[Dict[str, Any]]] = None,
) -> None:
    diags = diagnostics
    if diags is None:
        diags = [
            {
                "code": code,
                "line": 1,
                "col": 1,
                "end_line": 1,
                "end_col": 1,
                "message": message,
                "fix_hint": "",
            }
        ]
    payload: Dict[str, Any] = {"ok": False, "error": message, "diagnostics": diags}
    if file_path:
        payload["file"] = file_path
    print(json.dumps(payload))


def cli_fail(
    as_json: bool,
    message: str,
    rc: int = 2,
    *,
    code: str = "R901",
    file_path: str = "",
) -> int:
    if as_json:
        emit_json_error(message, code=code, file_path=file_path)
    else:
        print(message, file=sys.stderr)
    return rc


def ensure_iface(
    rainc: pathlib.Path,
    root: pathlib.Path,
    mod_path: pathlib.Path,
    dep_ifaces: List[Tuple[pathlib.Path, str]],
    pinned: Set[str],
    forbid_comments: bool = False,
    debug_lines: bool = False,
    as_json: bool = False,
) -> Tuple[pathlib.Path, str]:
    iface_dir = root / "ifaces"
    iface_dir.mkdir(parents=True, exist_ok=True)
    mod_bytes = mod_path.read_bytes()
    rtag = rainc_cache_tag(rainc)
    skey_parts = [
        b"iface-map-v1",
        rtag,
        b"1" if debug_lines else b"0",
        b"1" if forbid_comments else b"0",
        mod_bytes,
    ]
    if debug_lines:
        skey_parts.append(os.fsencode(mod_path.resolve()))
    for _, dh in dep_ifaces:
        skey_parts.append(dh.encode())
    map_name = f"map_{hash_parts(skey_parts)[:24]}.txt"
    map_path = iface_dir / map_name
    if map_path.is_file():
        cached_hash = map_path.read_text(encoding="utf-8").strip()
        if len(cached_hash) >= 24:
            cached_iface = iface_dir / f"{cached_hash[:24]}.raini"
            if cached_iface.is_file():
                pinned.add(f"ifaces/{cached_iface.name}")
                pinned.add(f"ifaces/{map_name}")
                return cached_iface, cached_hash
    cmd = [str(rainc), "iface"]
    if debug_lines:
        cmd.append("--emit-lines")
    if forbid_comments:
        cmd.append("--forbid-comments")
    for ipath, _ in dep_ifaces:
        cmd += ["-I", str(ipath)]
    cmd.append(str(mod_path))
    res = subprocess.run(cmd, text=True, capture_output=True)
    if res.returncode != 0:
        if as_json:
            jcmd = [cmd[0], cmd[1], "--json", *cmd[2:]]
            jres = subprocess.run(jcmd, text=True, capture_output=True)
            if jres.stdout.strip().startswith("{"):
                sys.stdout.write(jres.stdout)
            else:
                emit_json_error(
                    res.stderr.strip() or f"interface check failed for {mod_path}",
                    file_path=str(mod_path),
                )
        else:
            sys.stderr.write(res.stderr)
            sys.stdout.write(res.stdout)
        raise SystemExit(res.returncode)
    data = res.stdout.encode()
    ihash = hash_parts([data])
    ipath = iface_dir / f"{ihash[:24]}.raini"
    if not ipath.is_file():
        tmp = ipath.with_suffix(f".{os.getpid()}.tmp")
        tmp.write_bytes(data)
        tmp.replace(ipath)
    mtmp = map_path.with_suffix(f".{os.getpid()}.tmp")
    mtmp.write_text(ihash + "\n", encoding="utf-8")
    mtmp.replace(map_path)
    pinned.add(f"ifaces/{ipath.name}")
    pinned.add(f"ifaces/{map_name}")
    return ipath, ihash


def dep_check_stamp(
    rainc: pathlib.Path,
    root: pathlib.Path,
    mod_path: pathlib.Path,
    dep_ifaces: List[Tuple[pathlib.Path, str]],
    target: str,
    forbid_comments: bool,
) -> Tuple[pathlib.Path, str]:
    cdir = root / "check_stamps"
    cdir.mkdir(parents=True, exist_ok=True)
    parts = [
        b"check-stamp-v1",
        rainc_cache_tag(rainc),
        target.encode(),
        b"1" if forbid_comments else b"0",
        mod_path.read_bytes(),
    ]
    for _, dh in dep_ifaces:
        parts.append(dh.encode())
    name = f"{hash_parts(parts)[:24]}.ok"
    return cdir / name, f"check_stamps/{name}"


def build_module_obj(
    rainc: pathlib.Path,
    root: pathlib.Path,
    mod_path: pathlib.Path,
    dep_ifaces: List[Tuple[pathlib.Path, str]],
    mode: str,
    release: bool,
    sanitize: bool,
    pinned: Set[str],
    sim: bool = False,
    forbid_comments: bool = False,
    lto: bool = False,
    target: str = "native",
    cpu: str = "generic",
) -> Tuple[pathlib.Path, bool]:
    objs_dir = root / "objs"
    objs_dir.mkdir(parents=True, exist_ok=True)
    opt = "-O3" if release else ("-O1" if sanitize else "-O0")
    src_bytes = mod_path.read_bytes()
    wasm_mode = is_wasm_target(target)
    if wasm_mode:
        cc_bin, _, _ = find_wasm_toolchain()
        scp: List[str] = []
        cpu_flags: List[str] = []
    else:
        cc_bin = find_cc()
        scp = stack_clash_flags(cc_bin)
        cpu_flags = cc_cpu_flags(cpu)
    key_parts = [
        rainc_cache_tag(rainc),
        runtime_header_tag(),
        opt.encode(),
        b"pic",
        b"lto" if lto else b"nolto",
        b"san_nofn" if sanitize else b"std",
        b"scp" if scp else b"noscp",
        b"sim" if sim else b"real",
        b"fc" if forbid_comments else b"c_ok",
        mode.encode(),
        src_bytes,
    ]
    if (not wasm_mode) and cpu != "generic":
        key_parts.append(f"cpu:{cpu}".encode())
    if wasm_mode:
        key_parts.extend([target.encode(), cc_bin.encode()])
    if not release:
        key_parts.append(os.fsencode(mod_path.resolve()))
    for _, h in dep_ifaces:
        key_parts.append(h.encode())
    key = hash_parts(key_parts)
    obj_path = objs_dir / f"{key[:24]}.o"
    hdr_path = objs_dir / f"{key[:24]}.h"
    want_hdr = mode == "lib"
    hit = obj_path.is_file() and (not want_hdr or hdr_path.is_file())
    if not hit:
        c_tmp = objs_dir / f"{key[:24]}.{os.getpid()}.c"
        o_tmp = objs_dir / f"{key[:24]}.{os.getpid()}.o"
        h_tmp = objs_dir / f"{key[:24]}.{os.getpid()}.h"
        cmd = [str(rainc), "emit-c", "--mode", mode]
        if target != "native":
            cmd += ["--target", target]
        if want_hdr:
            cmd += ["--emit-header", str(h_tmp)]
        if not release:
            cmd.append("--emit-lines")
        if forbid_comments:
            cmd.append("--forbid-comments")
        for ipath, _ in dep_ifaces:
            cmd += ["-I", str(ipath)]
        cmd += [str(mod_path), "-o", str(c_tmp)]
        eres = subprocess.run(cmd, text=True, capture_output=True)
        if eres.returncode != 0:
            c_tmp.unlink(missing_ok=True)
            h_tmp.unlink(missing_ok=True)
            sys.stderr.write(eres.stderr)
            sys.stdout.write(eres.stdout)
            raise SystemExit(eres.returncode)
        if wasm_mode:
            c_cmd = (
                [
                    cc_bin,
                    f"--target={target}",
                    "-std=c17",
                    "-ffreestanding",
                    "-DRAIN_FREESTANDING",
                    "-DRAIN_WASM_RT",
                    "-fno-math-errno",
                    "-ffp-contract=off",
                    "-ffunction-sections",
                    "-fdata-sections",
                    *cc_freestanding_inc_flags(cc_bin),
                    "-Wall",
                    "-Wextra",
                    "-Wno-unused-function",
                    "-Wno-unused-variable",
                    "-Wno-unused-but-set-variable",
                    "-Werror",
                    opt,
                ]
                + (["-DRAIN_RELEASE"] if release else ["-g"])
                + ["-I", str(RUNTIME_DIR), "-c", str(c_tmp), "-o", str(o_tmp)]
            )
            cres = subprocess.run(c_cmd, text=True, capture_output=True)
        else:
            extra = (
                (["-DRAIN_RELEASE"] + (["-flto=thin"] if lto else []))
                if release
                else (
                    [
                        "-g",
                        "-fsanitize=address,undefined",
                        "-fno-sanitize=function",
                        "-fno-omit-frame-pointer",
                    ]
                    if sanitize
                    else ["-g"]
                )
            )
            if sim:
                extra = extra + ["-DRAIN_SIM_MODE"]
            base_cmd = (
                [
                    cc_bin,
                    "-std=c17",
                    "-fPIC",
                    "-ffp-contract=off",
                    "-Wall",
                    "-Wextra",
                    "-Wno-unused-function",
                    "-Wno-unused-variable",
                    "-Wno-unused-but-set-variable",
                    "-Werror",
                    opt,
                ]
                + scp
                + cpu_flags
                + extra
                + ["-I", str(RUNTIME_DIR)]
            )
            pch_path = ensure_rt_pch(root, cc_bin, base_cmd, pinned)
            pch_flags = ["-include-pch", str(pch_path)] if pch_path is not None else []
            cres = subprocess.run(
                base_cmd + pch_flags + ["-c", str(c_tmp), "-o", str(o_tmp)],
                text=True,
                capture_output=True,
            )
            if cres.returncode != 0 and pch_path is not None and (
                "precompiled header" in cres.stderr.lower()
            ):
                pch_path.unlink(missing_ok=True)
                cres = subprocess.run(
                    base_cmd + ["-c", str(c_tmp), "-o", str(o_tmp)],
                    text=True,
                    capture_output=True,
                )
        c_tmp.unlink(missing_ok=True)
        if cres.returncode != 0:
            h_tmp.unlink(missing_ok=True)
            sys.stderr.write(cres.stderr)
            raise SystemExit(1)
        if want_hdr:
            h_tmp.replace(hdr_path)
        o_tmp.replace(obj_path)
    pinned.add(f"objs/{obj_path.name}")
    if want_hdr:
        pinned.add(f"objs/{hdr_path.name}")
    return obj_path, hit


def ffi_error(message: str) -> None:
    print(message, file=sys.stderr)
    raise SystemExit(1)


def collect_locked_pkg_roots(entry_pkg_root: pathlib.Path | None) -> List[pathlib.Path]:
    if entry_pkg_root is None or not (entry_pkg_root / "rain.lock").is_file():
        return []
    import rain_pkg

    roots: List[pathlib.Path] = []
    seen: Set[pathlib.Path] = {entry_pkg_root.resolve()}
    queue: List[pathlib.Path] = [entry_pkg_root.resolve()]
    while queue:
        cur = queue.pop(0)
        dep_map, _ = rain_pkg.resolve_manifest_deps(cur, cache_root(), require_lock=True)
        for dep in dep_map.values():
            rd = dep.resolve()
            if rd not in seen:
                seen.add(rd)
                roots.append(rd)
                if (rd / "rain.toml").is_file():
                    queue.append(rd)
    return roots


def find_module_ffi_manifest(
    mod_path: pathlib.Path,
    entry_dir: pathlib.Path,
    local_root: pathlib.Path,
) -> pathlib.Path | None:
    import rain_pkg

    rp = mod_path.resolve()
    direct = rp.parent / "rain.ffi.json"
    if direct.is_file():
        return direct.resolve()
    mod_pkg = rain_pkg.find_manifest_dir(rp.parent, REPO_ROOT)
    if mod_pkg is not None:
        pkg_ffi = mod_pkg / "rain.ffi.json"
        if pkg_ffi.is_file():
            return pkg_ffi.resolve()
    if rp.is_relative_to(local_root):
        for cand in (local_root / "rain.ffi.json", entry_dir / "rain.ffi.json"):
            if cand.is_file():
                return cand.resolve()
    return None


def resolve_ffi_manifests(
    entry_path: pathlib.Path,
    externs: Dict[pathlib.Path, List[str]],
    needed: List[str],
    manifest_arg: pathlib.Path | None,
) -> List[Tuple[pathlib.Path, List[str]]]:
    if manifest_arg is not None:
        mp = manifest_arg.resolve()
        if not mp.is_file():
            ffi_error(f"FFI extern(s) {needed} require a SHA-256-pinned rain.ffi.json manifest")
        return [(mp, needed)]
    import rain_pkg

    entry_dir = entry_path.resolve().parent
    entry_pkg = rain_pkg.find_manifest_dir(entry_dir, REPO_ROOT)
    local_root = entry_pkg.resolve() if entry_pkg is not None else entry_dir
    locked_roots = collect_locked_pkg_roots(entry_pkg)
    grouped: Dict[pathlib.Path, List[str]] = {}
    for mod_path, syms in externs.items():
        cand = find_module_ffi_manifest(mod_path, entry_dir, local_root)
        if cand is None or not cand.is_file():
            ffi_error(f"FFI extern(s) {syms} require a SHA-256-pinned rain.ffi.json manifest")
        if not cand.is_relative_to(local_root) and not any(
            cand.is_relative_to(r) for r in locked_roots
        ):
            ffi_error(
                f"unpinned external FFI manifest {cand} requires rain.lock or explicit --ffi"
            )
        bucket = grouped.setdefault(cand, [])
        for sym in syms:
            if sym not in bucket:
                bucket.append(sym)
    return sorted(grouped.items(), key=lambda item: str(item[0]))


def is_root_ffi_manifest(
    entry_path: pathlib.Path,
    manifest: pathlib.Path,
    manifest_arg: pathlib.Path | None,
) -> bool:
    if manifest_arg is not None:
        return manifest.resolve() == manifest_arg.resolve()
    import rain_pkg

    entry_dir = entry_path.resolve().parent
    entry_pkg = rain_pkg.find_manifest_dir(entry_dir, REPO_ROOT)
    local_root = entry_pkg.resolve() if entry_pkg is not None else entry_dir
    locked_roots = collect_locked_pkg_roots(entry_pkg)
    mp = manifest.resolve()
    if any(mp.is_relative_to(r) for r in locked_roots if r != local_root):
        return False
    return mp.is_relative_to(local_root)


def has_framework_flag(link_flags: List[str], fw: str) -> bool:
    return any(
        link_flags[i] == "-framework" and link_flags[i + 1] == fw
        for i in range(len(link_flags) - 1)
    )


def ffi_names(spec: dict, key: str, pattern: re.Pattern[str]) -> List[str]:
    values = spec.get(key, [])
    if not isinstance(values, list):
        ffi_error(f"FFI {key} must be an array of names")
    for value in values:
        if not isinstance(value, str) or not pattern.fullmatch(value):
            ffi_error(f"invalid FFI {key} name {value!r}")
    return values


def query_pkg_config(options: List[str], packages: List[str]) -> str:
    tool = shutil.which("pkg-config")
    if tool is None:
        ffi_error("FFI pkg_config requires pkg-config on PATH")
    res = subprocess.run([tool, *options, *packages], capture_output=True, text=True)
    if res.returncode != 0:
        ffi_error(f"FFI pkg-config failed for {packages}: {res.stderr.strip()}")
    return res.stdout


def ffi_search_dir(flag: str, name: str) -> str:
    path = pathlib.Path(name)
    if path.is_absolute() and name.isprintable():
        try:
            if path.is_dir():
                return flag + str(path.resolve(strict=True))
        except (OSError, RuntimeError):
            pass
    ffi_error(f"FFI pkg-config {flag} requires an existing absolute directory: {name!r}")


def ffi_pkg_options(spec: dict) -> Tuple[List[str], List[str], str]:
    packages = ffi_names(spec, "pkg_config", FFI_NAME_RE)
    if any(p.endswith(".pc") for p in packages):
        ffi_error("FFI pkg_config requires package names without the .pc extension")
    system_libs = ffi_names(spec, "system_libs", FFI_NAME_RE)
    frameworks = ffi_names(spec, "frameworks", FFI_FRAMEWORK_RE)
    if frameworks and sys.platform != "darwin":
        ffi_error(f"FFI frameworks {frameworks} are only supported on macOS (darwin)")
    flags: List[str] = []
    versions: List[str] = []
    if packages:
        try:
            import shlex

            flags = shlex.split(query_pkg_config(["--cflags", "--libs"], packages))
        except ValueError as exc:
            ffi_error(f"invalid FFI pkg-config output: {exc}")
        versions = query_pkg_config(["--modversion"], packages).splitlines()
    compile_flags: List[str] = []
    link_flags: List[str] = []
    parts = iter(flags)
    for token in parts:
        flag = token[:2]
        if flag in ("-I", "-L") or (flag == "-F" and sys.platform == "darwin"):
            folder = ffi_search_dir(flag, token[2:] or next(parts, ""))
            if flag == "-I":
                compile_flags.append(folder)
            elif flag == "-L":
                link_flags.append(folder)
            else:
                compile_flags.append(folder)
                link_flags.append(folder)
        elif flag == "-l":
            name = token[2:] or next(parts, "")
            if name not in system_libs:
                ffi_error(f"pkg-config returned unlisted system library {name!r}")
            link_flags.append(f"-l{name}")
        elif token == "-framework" or token.startswith("-Wl,-framework,"):
            fw = next(parts, "") if token == "-framework" else token[len("-Wl,-framework,") :]
            if sys.platform != "darwin" or fw not in frameworks:
                ffi_error(f"pkg-config returned unlisted macOS framework {fw!r}")
            if not has_framework_flag(link_flags, fw):
                link_flags.extend(["-framework", fw])
        else:
            ffi_error(f"unsupported pkg-config flag {token!r} in FFI manifest")
    for name in system_libs:
        if f"-l{name}" not in link_flags:
            link_flags.append(f"-l{name}")
    for fw in frameworks:
        if not has_framework_flag(link_flags, fw):
            link_flags.extend(["-framework", fw])
    package_key = json.dumps([packages, versions, frameworks])
    return compile_flags, link_flags, package_key


def ffi_pinned_headers(base_dir: pathlib.Path, lib: dict, name: str) -> Dict[pathlib.Path, str]:
    raw_hdrs = lib.get("headers", {})
    if not isinstance(raw_hdrs, dict):
        ffi_error(f"FFI library '{name}' headers must be an object of path: sha256")
    pinned: Dict[pathlib.Path, str] = {}
    for rel, sha in raw_hdrs.items():
        if not isinstance(rel, str) or not rel or "\x00" in rel:
            ffi_error(f"FFI library '{name}' has an invalid header path {rel!r}")
        if not isinstance(sha, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", sha):
            ffi_error(f"FFI library '{name}' header '{rel}' requires a valid SHA-256")
        try:
            hp = (base_dir / rel).resolve()
        except (OSError, RuntimeError) as exc:
            ffi_error(f"FFI library '{name}' invalid header '{rel}': {exc}")
        if not hp.is_relative_to(base_dir) or not hp.is_file():
            ffi_error(f"FFI library '{name}' header not found inside manifest dir: {rel}")
        got = hashlib.sha256(hp.read_bytes()).hexdigest()
        if got != sha.lower():
            ffi_error(f"FFI header SHA-256 mismatch for '{rel}': expected {sha.lower()}, got {got}")
        pinned[hp] = got
    return pinned


def ffi_shim_inputs(
    base_dir: pathlib.Path, spec: dict, is_root_manifest: bool = True
) -> Tuple[
    List[
        Tuple[
            str, pathlib.Path, str, bool, bytes, List[str], Dict[pathlib.Path, str], str, str
        ]
    ],
    Set[str],
]:
    libs = spec.get("libraries", [])
    if not isinstance(libs, list):
        ffi_error("FFI libraries must be an array")
    shims: List[
        Tuple[
            str, pathlib.Path, str, bool, bytes, List[str], Dict[pathlib.Path, str], str, str
        ]
    ] = []
    allowed: Set[str] = set()
    for lib in libs:
        if not isinstance(lib, dict):
            ffi_error("FFI libraries entries must be objects")
        name = lib.get("name")
        if not isinstance(name, str) or not FFI_NAME_RE.fullmatch(name):
            ffi_error(f"invalid FFI library name {name!r}")
        profile = lib.get("profile", "strict")
        if not isinstance(profile, str) or profile not in FFI_PROFILES:
            ffi_error(
                f"FFI library '{name}' has invalid profile {profile!r}"
                " (expected 'strict' or 'native_init')"
            )
        if profile == "native_init" and not is_root_manifest:
            ffi_error(
                f"FFI library '{name}' uses profile 'native_init',"
                " which is forbidden in dependency manifests"
            )
        sha = lib.get("sha256")
        if not isinstance(sha, str) or not re.fullmatch(r"[0-9a-fA-F]{64}", sha):
            ffi_error(f"FFI library '{name}' requires a valid SHA-256")
        choices = [key for key in ("source", "archive") if lib.get(key) not in (None, "")]
        if len(choices) != 1:
            ffi_error(f"FFI library '{name}' must specify one 'source' or 'archive' path")
        kind = choices[0]
        rel_path = lib[kind]
        if not isinstance(rel_path, str) or not rel_path or "\x00" in rel_path:
            ffi_error(f"FFI library '{name}' has an invalid '{kind}' path")
        try:
            target = (base_dir / rel_path).resolve()
        except (OSError, RuntimeError) as exc:
            ffi_error(f"FFI library '{name}' has an invalid '{kind}' path: {exc}")
        if not target.is_relative_to(base_dir):
            ffi_error(f"FFI library '{name}' path escapes manifest directory: {rel_path}")
        if not target.is_file():
            ffi_error(f"FFI library '{name}' file not found: {target}")
        src_ext = target.suffix
        if kind == "source":
            if src_ext not in (".c", ".m"):
                ffi_error(f"FFI library '{name}' source must end in .c or .m: {rel_path}")
            if src_ext == ".m" and sys.platform != "darwin":
                ffi_error(
                    f"FFI library '{name}' Objective-C source '{rel_path}'"
                    " is only supported on macOS (darwin)"
                )
        try:
            raw_bytes = target.read_bytes()
        except OSError as exc:
            ffi_error(f"FFI library '{name}' could not be read: {exc}")
        got_sha = hashlib.sha256(raw_bytes).hexdigest()
        if got_sha != sha.lower():
            ffi_error(f"FFI SHA-256 mismatch for '{name}': expected {sha.lower()}, got {got_sha}")
        sym_list = ffi_names(lib, "symbols", FFI_SYMBOL_RE)
        pinned_hdrs = ffi_pinned_headers(base_dir, lib, name)
        allowed.update(sym_list)
        shims.append(
            (
                name, target, got_sha, kind == "archive", raw_bytes,
                sym_list, pinned_hdrs, src_ext, profile,
            )
        )
    return shims, allowed


def is_sanitizer_ctor_target(target: str) -> bool:
    cleaned = target[6:] if target.startswith(".text.") else target.lstrip("_")
    if "+" in cleaned or "-" in cleaned:
        return False
    return cleaned.startswith(SANITIZER_CTOR_TAGS)


def audit_ffi_constructors_elf(path: pathlib.Path, lib_name: str, allow_san: bool) -> None:
    tool = shutil.which("objdump") or shutil.which("llvm-objdump")
    if not tool:
        ffi_error("FFI audit requires objdump or llvm-objdump")
    rres = subprocess.run([tool, "-r", str(path)], text=True, capture_output=True)
    if rres.returncode != 0:
        ffi_error(f"FFI audit failed reading relocations for '{lib_name}': {rres.stderr.strip()}")
    cur_sec = ""
    seen_init_relocs: Set[str] = set()
    for line in rres.stdout.splitlines():
        m = re.match(r"^RELOCATION RECORDS FOR \[([^\]]+)\]:", line.strip())
        if m:
            cur_sec = m.group(1)
            continue
        if not cur_sec.startswith(INIT_SEC_PFX):
            continue
        parts = line.split()
        if len(parts) < 3 or parts[0] == "OFFSET":
            continue
        seen_init_relocs.add(cur_sec)
        target = parts[2]
        if not allow_san or not is_sanitizer_ctor_target(target):
            ffi_error(f"FFI library '{lib_name}' contains forbidden constructor in {cur_sec}")
    hres = subprocess.run([tool, "-h", str(path)], text=True, capture_output=True)
    if hres.returncode != 0:
        ffi_error(f"FFI audit failed reading sections for '{lib_name}': {hres.stderr.strip()}")
    for line in hres.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[1].startswith(INIT_SEC_PFX):
            try:
                sz = int(parts[2], 16)
            except ValueError:
                sz = 1
            if sz > 0 and parts[1] not in seen_init_relocs:
                ffi_error(f"FFI library '{lib_name}' has opaque constructor section {parts[1]}")


def parse_macho64(
    data: bytes, lib_name: str
) -> Tuple[List[Tuple[str, str, int, int, int, int]], List[Tuple[str, int, int, int]]]:
    if len(data) < 32:
        ffi_error(f"FFI library '{lib_name}' has truncated Mach-O header")
    _, _, _, _, ncmds, _, _, _ = struct.unpack_from("<IIIIIIII", data, 0)
    off = 32
    sections: List[Tuple[str, str, int, int, int, int]] = []
    symtab: Tuple[int, int, int, int] | None = None
    for _ in range(ncmds):
        if off + 8 > len(data):
            ffi_error(f"FFI library '{lib_name}' has truncated Mach-O load command")
        cmd, cmdsize = struct.unpack_from("<II", data, off)
        if cmdsize < 8 or off + cmdsize > len(data):
            ffi_error(f"FFI library '{lib_name}' has invalid Mach-O load command")
        if cmd == 0x19 and cmdsize >= 72:
            nsects = struct.unpack_from("<I", data, off + 64)[0]
            soff = off + 72
            for _ in range(nsects):
                if soff + 80 > off + cmdsize:
                    ffi_error(f"FFI library '{lib_name}' has truncated Mach-O section")
                sname = data[soff : soff + 16].split(b"\x00", 1)[0].decode("ascii", "replace")
                seg = data[soff + 16 : soff + 32].split(b"\x00", 1)[0].decode("ascii", "replace")
                _, size, _, _, reloff, nreloc, sflags = struct.unpack_from(
                    "<QQIIIII", data, soff + 32
                )
                sections.append((seg, sname, size, reloff, nreloc, sflags))
                soff += 80
        elif cmd == 0x02 and cmdsize >= 24:
            symtab = struct.unpack_from("<IIII", data, off + 8)
        off += cmdsize
    syms: List[Tuple[str, int, int, int]] = []
    if symtab is not None:
        symoff, nsyms, stroff, strsize = symtab
        if symoff + nsyms * 16 > len(data) or stroff + strsize > len(data):
            ffi_error(f"FFI library '{lib_name}' has truncated Mach-O symbol table")
        for i in range(nsyms):
            n_strx, n_type, n_sect, _, n_val = struct.unpack_from("<IBBHQ", data, symoff + i * 16)
            if n_strx >= strsize:
                ffi_error(f"FFI library '{lib_name}' has invalid Mach-O symbol string offset")
            end = data.find(b"\x00", stroff + n_strx, stroff + strsize)
            if end < 0:
                end = stroff + strsize
            name = data[stroff + n_strx : end].decode("ascii", "replace")
            syms.append((name, n_type, n_sect, n_val))
    return sections, syms


def audit_macho_object(
    data: bytes,
    lib_name: str,
    expected_set: Set[str],
    allow_san: bool,
    profile: str = "strict",
) -> Set[str]:
    sections, syms = parse_macho64(data, lib_name)
    if profile == "strict":
        for _, sname, size, reloff, nreloc, sflags in sections:
            stype = sflags & 0xFF
            is_ctor = stype in (0x09, 0x0A, 0x16) or sname in (
                "__mod_init_func", "__mod_term_func", "__init_offsets",
                "__objc_nlclslist", "__objc_nlcatlist",
            )
            if not is_ctor or size == 0:
                continue
            width = 4 if (stype == 0x16 or sname == "__init_offsets") else 8
            need = (size + width - 1) // width
            if nreloc < need or reloff + nreloc * 8 > len(data):
                ffi_error(f"FFI library '{lib_name}' has opaque Mach-O constructor section {sname}")
            covered: Set[int] = set()
            for j in range(nreloc):
                r_addr, r_word = struct.unpack_from("<Ii", data, reloff + j * 8)
                r_sym = r_word & 0xFFFFFF
                r_ext = (r_word >> 27) & 1
                if not allow_san or r_ext == 0 or r_sym >= len(syms):
                    ffi_error(f"FFI library '{lib_name}' contains forbidden Mach-O constructor")
                target = syms[r_sym][0]
                if not is_sanitizer_ctor_target(target):
                    ffi_error(f"FFI library '{lib_name}' contains forbidden Mach-O constructor")
                covered.add(r_addr)
            if len(covered) < need:
                ffi_error(f"FFI library '{lib_name}' has opaque Mach-O constructor section {sname}")
    defined_text: Set[str] = set()
    for raw_name, n_type, n_sect, n_val in syms:
        if (n_type & 0xE0) != 0 or (n_type & 0x01) == 0:
            continue
        kind = n_type & 0x0E
        if kind == 0x00 and n_val == 0:
            continue
        sym = raw_name[1:] if raw_name.startswith("_") else raw_name
        if allow_san and sym.startswith(SANITIZER_SYM_PFX):
            continue
        if profile == "strict" and sym not in expected_set:
            ffi_error(f"FFI library '{lib_name}' exports unlisted symbol '{sym}'")
        if kind == 0x0E and 1 <= n_sect <= len(sections):
            seg, _, _, _, _, sflags = sections[n_sect - 1]
            if seg == "__TEXT" and (sflags & 0x80000400) != 0:
                defined_text.add(sym)
    return defined_text


def audit_macho_bytes(
    data: bytes,
    lib_name: str,
    expected_set: Set[str],
    allow_san: bool,
    profile: str = "strict",
) -> Set[str]:
    if data.startswith(b"!<arch>\n"):
        pos = 8
        defined: Set[str] = set()
        seen_obj = False
        while pos < len(data):
            if pos + 60 > len(data):
                ffi_error(f"FFI library '{lib_name}' has truncated archive header")
            hdr = data[pos : pos + 60]
            if hdr[58:60] != b"`\n":
                ffi_error(f"FFI library '{lib_name}' has invalid archive member")
            raw_name = hdr[:16]
            try:
                size = int(hdr[48:58].strip())
            except ValueError:
                ffi_error(f"FFI library '{lib_name}' has invalid archive member size")
            body_start = pos + 60
            body_end = body_start + size
            if size < 0 or body_end > len(data):
                ffi_error(f"FFI library '{lib_name}' has truncated archive member")
            body = data[body_start:body_end]
            pos = body_end + (size & 1)
            if raw_name.startswith(b"#1/"):
                try:
                    nlen = int(raw_name[3:].strip())
                except ValueError:
                    ffi_error(f"FFI library '{lib_name}' has invalid BSD archive name")
                if nlen < 0 or nlen > len(body):
                    ffi_error(f"FFI library '{lib_name}' has truncated BSD archive name")
                mname = body[:nlen].split(b"\x00", 1)[0]
                body = body[nlen:]
            else:
                mname = raw_name.rstrip(b" /")
            if mname in (
                b"", b"/", b"//", b"__.SYMDEF", b"__.SYMDEF SORTED",
                b"__.SYMDEF_64", b"__.SYMDEF_64 SORTED",
            ):
                continue
            seen_obj = True
            defined.update(audit_macho_bytes(body, lib_name, expected_set, allow_san, profile))
        if not seen_obj:
            ffi_error(f"FFI library '{lib_name}' archive contains no object members")
        return defined
    if len(data) >= 8:
        be_magic = struct.unpack_from(">I", data, 0)[0]
        if be_magic in (0xCAFEBABE, 0xCAFEBABF):
            nfat = struct.unpack_from(">I", data, 4)[0]
            if nfat == 0:
                ffi_error(f"FFI library '{lib_name}' has empty universal Mach-O")
            entry_sz = 20 if be_magic == 0xCAFEBABE else 32
            if 8 + nfat * entry_sz > len(data):
                ffi_error(f"FFI library '{lib_name}' has truncated universal Mach-O")
            common: Set[str] | None = None
            for i in range(nfat):
                eoff = 8 + i * entry_sz
                if be_magic == 0xCAFEBABE:
                    _, _, sl_off, sl_sz, _ = struct.unpack_from(">IIIII", data, eoff)
                else:
                    _, _, sl_off, sl_sz, _, _ = struct.unpack_from(">IIQQII", data, eoff)
                if sl_off + sl_sz > len(data):
                    ffi_error(f"FFI library '{lib_name}' has truncated universal slice")
                sl_defs = audit_macho_bytes(
                    data[sl_off : sl_off + sl_sz], lib_name, expected_set, allow_san, profile
                )
                common = sl_defs if common is None else (common & sl_defs)
            return common or set()
    if len(data) >= 4 and struct.unpack_from("<I", data, 0)[0] == 0xFEEDFACF:
        return audit_macho_object(data, lib_name, expected_set, allow_san, profile)
    ffi_error(f"FFI library '{lib_name}' has unsupported Mach-O object format")


def audit_ffi_artifact(
    path: pathlib.Path,
    expected_syms: List[str],
    lib_name: str,
    allow_san: bool = False,
    profile: str = "strict",
) -> Set[str]:
    expected_set = set(expected_syms)
    if sys.platform == "darwin":
        return audit_macho_bytes(path.read_bytes(), lib_name, expected_set, allow_san, profile)
    if profile == "strict":
        audit_ffi_constructors_elf(path, lib_name, allow_san)
    nm = shutil.which("nm")
    if not nm:
        ffi_error("FFI audit requires nm on PATH")
    res = subprocess.run([nm, "-P", "-g", str(path)], text=True, capture_output=True)
    if res.returncode != 0:
        ffi_error(f"FFI symbol audit failed for '{lib_name}': {res.stderr.strip()}")
    defined_text: Set[str] = set()
    for line in res.stdout.splitlines():
        s = line.strip()
        if not s or s.endswith(":"):
            continue
        parts = s.split()
        if len(parts) < 2:
            continue
        sym, stype = parts[0], parts[1]
        if stype == "U":
            continue
        if allow_san and sym.startswith(SANITIZER_SYM_PFX):
            continue
        if profile == "strict" and sym not in expected_set:
            ffi_error(f"FFI library '{lib_name}' exports unlisted symbol '{sym}'")
        if stype in ("T", "W"):
            defined_text.add(sym)
    return defined_text


def parse_depfile_headers(dep_text: str, staged_src: pathlib.Path) -> List[pathlib.Path]:
    joined = dep_text.replace("\\\n", " ")
    colon = joined.find(": ")
    if colon < 0:
        return []
    rhs = joined[colon + 2 :]
    tokens: List[str] = []
    cur: List[str] = []
    i = 0
    while i < len(rhs):
        if rhs[i] == "\\" and i + 1 < len(rhs) and rhs[i + 1] == " ":
            cur.append(" ")
            i += 2
        elif rhs[i].isspace():
            if cur:
                tokens.append("".join(cur))
                cur = []
            i += 1
        else:
            cur.append(rhs[i])
            i += 1
    if cur:
        tokens.append("".join(cur))
    src_res = staged_src.resolve()
    out: List[pathlib.Path] = []
    seen: Set[pathlib.Path] = set()
    for tok in tokens:
        p = pathlib.Path(tok).resolve()
        if p == src_res or p in seen:
            continue
        seen.add(p)
        out.append(p)
    return out


def verify_dep_cache(
    deps_path: pathlib.Path,
    base_dir: pathlib.Path,
    pinned_hdrs: Dict[pathlib.Path, str],
) -> Tuple[bool, Set[str], str]:
    if not deps_path.is_file():
        return False, set(), ""
    try:
        meta = json.loads(deps_path.read_text())
        hdrs = meta["headers"]
        defined = set(meta["defined"])
    except (OSError, ValueError, KeyError, TypeError):
        return False, set(), ""
    parts: List[bytes] = []
    for hp_str, want_sha in hdrs:
        hp = pathlib.Path(hp_str)
        if not hp.is_file():
            return False, set(), ""
        got = hashlib.sha256(hp.read_bytes()).hexdigest()
        if got != want_sha:
            return False, set(), ""
        if hp.is_relative_to(base_dir) and pinned_hdrs.get(hp) != got:
            return False, set(), ""
        parts.append(f"{hp_str}:{got}".encode())
    return True, defined, hash_parts(parts)


def build_ffi_archive(
    name: str,
    raw_bytes: bytes,
    base_dir: pathlib.Path,
    pinned_hdrs: Dict[pathlib.Path, str],
    sym_list: List[str],
    arc_path: pathlib.Path,
    deps_path: pathlib.Path,
    cc: str,
    opt: str,
    compile_flags: List[str],
    sanitize: bool,
    src_ext: str = ".c",
    profile: str = "strict",
) -> Tuple[Set[str], str]:
    scratch_name = f"{arc_path.stem}.{os.getpid()}"
    c_tmp = arc_path.with_name(scratch_name + src_ext)
    o_tmp = arc_path.with_name(scratch_name + ".o")
    d_tmp = arc_path.with_name(scratch_name + ".d")
    a_tmp = arc_path.with_name(scratch_name + ".a")
    m_tmp = arc_path.with_name(scratch_name + ".deps.tmp")
    objc = ["-ObjC", "-fobjc-arc"] if src_ext == ".m" else []
    extra = (
        ["-fsanitize=address,undefined", "-fno-sanitize=function", "-fno-omit-frame-pointer"]
        if sanitize
        else []
    )
    scp = stack_clash_flags(cc)
    allow_san = sanitize or ("san" in pathlib.Path(cc).name.lower())
    try:
        c_tmp.write_bytes(raw_bytes)
        cres = subprocess.run(
            [cc]
            + objc
            + ["-std=c17", "-fPIC", "-Wall", "-Wextra", "-Werror", opt]
            + scp
            + extra
            + ["-iquote", str(base_dir), "-MMD", "-MF", str(d_tmp)]
            + compile_flags
            + ["-c", str(c_tmp), "-o", str(o_tmp)],
            text=True,
            capture_output=True,
        )
        if cres.returncode != 0:
            ffi_error(cres.stderr.rstrip())
        hdrs = parse_depfile_headers(d_tmp.read_text(), c_tmp) if d_tmp.is_file() else []
        hdr_entries: List[List[str]] = []
        hdr_parts: List[bytes] = []
        for hp in hdrs:
            got = hashlib.sha256(hp.read_bytes()).hexdigest()
            if hp.is_relative_to(base_dir):
                want = pinned_hdrs.get(hp)
                if want is None:
                    rel = hp.relative_to(base_dir)
                    ffi_error(f"FFI library '{name}' includes unpinned local header '{rel}'")
                if want != got:
                    ffi_error(f"FFI header SHA-256 mismatch for '{hp.name}'")
            hdr_entries.append([str(hp), got])
            hdr_parts.append(f"{hp}:{got}".encode())
        defined_text = audit_ffi_artifact(
            o_tmp, sym_list, name, allow_san=allow_san, profile=profile
        )
        ares = subprocess.run(
            ["ar", "rcs", str(a_tmp), str(o_tmp)], text=True, capture_output=True
        )
        if ares.returncode != 0:
            ffi_error(ares.stderr.rstrip())
        m_tmp.write_text(json.dumps({"headers": hdr_entries, "defined": sorted(defined_text)}))
        a_tmp.replace(arc_path)
        m_tmp.replace(deps_path)
        return defined_text, hash_parts(hdr_parts)
    finally:
        for tmp in (c_tmp, o_tmp, d_tmp, a_tmp, m_tmp):
            tmp.unlink(missing_ok=True)


def ffi_link_lib_hashes(link_flags: List[str]) -> List[str]:
    search_dirs = [pathlib.Path(f[2:]) for f in link_flags if f.startswith("-L")]
    lib_names = [f[2:] for f in link_flags if f.startswith("-l")]
    out: List[str] = []
    exts = (".a", ".dylib", ".so") if sys.platform == "darwin" else (".a", ".so", ".dylib")
    for name in lib_names:
        for d in search_dirs:
            found = None
            for ext in exts:
                cand = d / f"lib{name}{ext}"
                if cand.is_file():
                    found = cand
                    break
            if found is not None:
                digest = hashlib.sha256(found.read_bytes()).hexdigest()
                out.append(f"lib:{found}:{digest}")
                break
    return out


def build_manifest_ffi_archives(
    manifest: pathlib.Path,
    mod_needed: List[str],
    ffi_dir: pathlib.Path,
    cc: str,
    opt: str,
    sanitize: bool,
    pinned: Set[str],
    global_allowed: Dict[str, pathlib.Path],
    is_root_manifest: bool = True,
) -> Tuple[List[pathlib.Path], List[str], List[str], str]:
    try:
        spec = json.loads(manifest.read_text())
    except (OSError, ValueError) as exc:
        ffi_error(f"invalid FFI manifest {manifest}: {exc}")
    if not isinstance(spec, dict):
        ffi_error(f"FFI manifest {manifest} must be a JSON object")
    shims, allowed = ffi_shim_inputs(manifest.parent, spec, is_root_manifest=is_root_manifest)
    missing = [sym for sym in mod_needed if sym not in allowed]
    if missing:
        ffi_error(f"FFI symbol(s) {missing} not audited/pinned in {manifest}")
    dups = sorted(sym for sym in allowed if sym in global_allowed)
    if dups:
        ffi_error(f"duplicate FFI symbol(s) {dups} across FFI manifests")
    for sym in allowed:
        global_allowed[sym] = manifest
    cflags, link_flags, package_key = ffi_pkg_options(spec)
    archives: List[pathlib.Path] = []
    hashes: List[str] = []
    defined_here: Set[str] = set()
    for name, _, digest, archived, raw_bytes, sym_list, pinned_hdrs, src_ext, profile in shims:
        if archived:
            staged = ffi_dir / f"{name}-{digest[:16]}.a"
            if not staged.is_file():
                tmp = staged.with_suffix(f".{os.getpid()}.tmp")
                tmp.write_bytes(raw_bytes)
                tmp.replace(staged)
            lib_defs = audit_ffi_artifact(staged, sym_list, name, profile=profile)
            if profile == "native_init":
                missing_defs = [s for s in sym_list if s not in lib_defs]
                if missing_defs:
                    ffi_error(
                        f"FFI library '{name}' does not define declared symbol(s) {missing_defs}"
                    )
            defined_here.update(lib_defs)
            pinned.add(f"ffi/{staged.name}")
            archives.append(staged)
            hashes.append(digest)
            continue
        key_parts = [
            cc, opt, "pic_nofn", str(sanitize), digest, package_key, src_ext, profile, *cflags
        ]
        akey = hash_parts([part.encode() for part in key_parts])
        arc_path = ffi_dir / f"{name}-{akey[:16]}.a"
        deps_path = arc_path.with_suffix(".deps.json")
        ok_cache, defined, hdr_hash = (
            verify_dep_cache(deps_path, manifest.parent, pinned_hdrs)
            if arc_path.is_file()
            else (False, set(), "")
        )
        if not ok_cache:
            defined, hdr_hash = build_ffi_archive(
                name, raw_bytes, manifest.parent, pinned_hdrs, sym_list,
                arc_path, deps_path, cc, opt, cflags, sanitize,
                src_ext=src_ext, profile=profile,
            )
        if profile == "native_init":
            missing_defs = [s for s in sym_list if s not in defined]
            if missing_defs:
                ffi_error(f"FFI library '{name}' does not define declared symbol(s) {missing_defs}")
        defined_here.update(defined)
        pinned.add(f"ffi/{arc_path.name}")
        pinned.add(f"ffi/{deps_path.name}")
        archives.append(arc_path)
        hashes.append(akey)
        hashes.append(hdr_hash)
    unbacked = [sym for sym in mod_needed if sym not in defined_here]
    if unbacked:
        ffi_error(f"FFI symbol(s) {unbacked} not defined by any audited FFI library")
    return archives, hashes, link_flags, package_key


def resolve_ffi_archives(
    rainc: pathlib.Path,
    root: pathlib.Path,
    entry_path: pathlib.Path,
    mods: List[pathlib.Path],
    manifest_arg: pathlib.Path | None,
    release: bool,
    sanitize: bool,
    pinned: Set[str],
) -> Tuple[List[pathlib.Path], List[str], List[str]]:
    externs = {p: syms for p in mods if (syms := scan_ffi_externs(rainc, p, root, pinned))}
    needed = list(dict.fromkeys(s for syms in externs.values() for s in syms))
    if not needed and manifest_arg is None:
        return [], [], []
    try:
        manifest_groups = resolve_ffi_manifests(entry_path, externs, needed, manifest_arg)
    except (OSError, RuntimeError) as exc:
        ffi_error(f"invalid FFI manifest path: {exc}")
    ffi_dir = root / "ffi"
    ffi_dir.mkdir(parents=True, exist_ok=True)
    cc = find_cc()
    opt = "-O3" if release else ("-O1" if sanitize else "-O0")
    archives: List[pathlib.Path] = []
    hashes: List[str] = []
    pkg_keys: List[str] = []
    merged_links: List[str] = []
    global_allowed: Dict[str, pathlib.Path] = {}
    for manifest, mod_needed in manifest_groups:
        is_root = is_root_ffi_manifest(entry_path, manifest, manifest_arg)
        m_arcs, m_hashes, m_links, pkg_key = build_manifest_ffi_archives(
            manifest, mod_needed, ffi_dir, cc, opt, sanitize, pinned, global_allowed,
            is_root_manifest=is_root,
        )
        archives.extend(m_arcs)
        hashes.extend(m_hashes)
        pkg_keys.append(pkg_key)
        idx = 0
        while idx < len(m_links):
            if m_links[idx] == "-framework" and idx + 1 < len(m_links):
                fw = m_links[idx + 1]
                if not has_framework_flag(merged_links, fw):
                    merged_links.extend(["-framework", fw])
                idx += 2
            else:
                if m_links[idx] not in merged_links:
                    merged_links.append(m_links[idx])
                idx += 1
    return archives, hashes + pkg_keys + ffi_link_lib_hashes(merged_links), merged_links


def reject_wasm_ffi_if_present(
    rainc: pathlib.Path,
    root: pathlib.Path,
    pinned: Set[str],
    mods: List[pathlib.Path],
    manifest_arg: pathlib.Path | None,
    target: str,
) -> None:
    if manifest_arg is not None:
        ffi_error(f"C FFI manifests (--ffi) are not supported on WebAssembly target '{target}'")
    for p in mods:
        syms = scan_ffi_externs(rainc, p, root, pinned)
        if syms:
            ffi_error(
                f"C FFI extern(s) {syms} in {p.name} are not supported "
                f"on WebAssembly target '{target}'"
            )


def build_rain_target(
    rainc: pathlib.Path,
    root: pathlib.Path,
    entry_path: pathlib.Path,
    entry_mode: str,
    release: bool,
    sanitize: bool,
    ffi_manifest: pathlib.Path | None = None,
    sim: bool = False,
    forbid_comments: bool = False,
    target: str = "native",
    cpu: str = "generic",
) -> pathlib.Path:
    bins_dir = root / "bins"
    bins_dir.mkdir(parents=True, exist_ok=True)
    pinned: Set[str] = pin_rainc(root, rainc)
    order, deps_map = collect_module_order(entry_path)
    wasm_mode = is_wasm_target(target)
    if wasm_mode:
        reject_wasm_ffi_if_present(rainc, root, pinned, order, ffi_manifest, target)
        ffi_archives: List[pathlib.Path] = []
        ffi_hashes: List[str] = []
        ffi_flags: List[str] = []
    else:
        ffi_archives, ffi_hashes, ffi_flags = resolve_ffi_archives(
            rainc, root, entry_path, order, ffi_manifest, release, sanitize, pinned
        )
    iface_cache: Dict[pathlib.Path, Tuple[pathlib.Path, str]] = {}
    objs: List[pathlib.Path] = []
    hits = 0
    misses = 0
    entry_resolved = entry_path.resolve()
    use_lto = (not wasm_mode) and release and len(order) > 1
    for mod in order:
        dep_ifaces = [iface_cache[d] for d in transitive_deps(mod, deps_map)]
        if mod != entry_resolved:
            iface_cache[mod] = ensure_iface(
                rainc, root, mod, dep_ifaces, pinned, forbid_comments=forbid_comments,
                debug_lines=not release,
            )
        mode = entry_mode if mod == entry_resolved else "obj"
        obj_path, was_hit = build_module_obj(
            rainc,
            root,
            mod,
            dep_ifaces,
            mode,
            release,
            sanitize,
            pinned,
            sim=sim,
            forbid_comments=forbid_comments,
            lto=use_lto,
            target=target,
            cpu=cpu,
        )
        objs.append(obj_path)
        if was_hit:
            hits += 1
        else:
            misses += 1
    if wasm_mode:
        _, wasm_ld, _ = find_wasm_toolchain()
        rt_core_lib, rt_wasm_lib = ensure_wasm_runtime_archives(
            root, target, release=release, pinned=pinned
        )
        link_key = hash_parts(
            [
                rainc_cache_tag(rainc),
                rainc_cache_tag(rt_core_lib),
                rainc_cache_tag(rt_wasm_lib),
                target.encode(),
                entry_mode.encode(),
                b"rel" if release else b"dev",
            ]
            + [o.name.encode() for o in objs]
        )
        bin_path = bins_dir / f"{link_key[:24]}.wasm"
        if not bin_path.is_file():
            b_tmp = bins_dir / f"{link_key[:24]}.{os.getpid()}.wasm"
            lres = subprocess.run(
                [
                    wasm_ld,
                    "--gc-sections",
                    "--stack-first",
                    "-z",
                    "stack-size=1048576",
                    "--entry=_start",
                    "--export=_start",
                ]
                + [str(o) for o in objs]
                + [str(rt_wasm_lib), str(rt_core_lib), "-o", str(b_tmp)],
                text=True,
                capture_output=True,
            )
            if lres.returncode != 0:
                b_tmp.unlink(missing_ok=True)
                sys.stderr.write(lres.stderr)
                raise SystemExit(1)
            b_tmp.replace(bin_path)
        pinned.add(f"bins/{bin_path.name}")
        enforce_lru(root, pinned)
        if os.environ.get("RAIN_CACHE_STATS") == "1":
            stats = {"obj_hits": hits, "obj_misses": misses, "modules": len(order)}
            sys.stderr.write(json.dumps(stats) + "\n")
        return bin_path
    rt_lib = ensure_runtime_archive(
        root, release=release, sanitize=sanitize, sim=sim, pinned=pinned, cpu=cpu
    )
    use_rdyn = (not release) and (sys.platform == "linux")
    cpu_flags = cc_cpu_flags(cpu)
    cc_bin = find_cc()
    link_flags = link_flags_for_native(root, cc_bin, use_lto)
    linker = "ld.lld" if "-fuse-ld=lld" in link_flags else "ld"
    link_parts = [
        rainc_cache_tag(rainc),
        rainc_cache_tag(rt_lib),
        cc_identity_tag(cc_bin),
        cc_identity_tag(linker),
        entry_mode.encode(),
        b"rel" if release else b"dev",
        b"lto" if use_lto else b"nolto",
        b"san" if sanitize else b"std",
        b"rdyn" if use_rdyn else b"nordyn",
        b"sim" if sim else b"real",
    ]
    if cpu != "generic":
        link_parts.append(f"cpu:{cpu}".encode())
    link_key = hash_parts(
        link_parts
        + [o.name.encode() for o in objs]
        + [h.encode() for h in ffi_hashes + ffi_flags]
    )
    bin_path = bins_dir / link_key[:24]
    if not bin_path.is_file():
        b_tmp = bins_dir / f"{link_key[:24]}.{os.getpid()}.bin"
        extra = (
            (["-flto=thin"] + cpu_flags if use_lto else [])
            if release
            else (
                ["-fsanitize=address,undefined", "-fno-sanitize=function"] if sanitize else []
            )
        )
        if use_rdyn:
            extra = extra + ["-rdynamic"]
        extra = extra + link_flags
        if not sanitize and "san" not in pathlib.Path(cc_bin).name.lower():
            extra = extra + (
                ["-Wl,-dead_strip"] if sys.platform == "darwin" else ["-Wl,--gc-sections"]
            )
        lres = subprocess.run(
            [cc_bin, "-pthread"]
            + extra
            + [str(o) for o in objs]
            + [str(rt_lib)]
            + [str(a) for a in ffi_archives]
            + ffi_flags
            + ["-lm", "-o", str(b_tmp)],
            text=True,
            capture_output=True,
        )
        if lres.returncode != 0:
            sys.stderr.write(lres.stderr)
            raise SystemExit(1)
        b_tmp.replace(bin_path)
    pinned.add(f"bins/{bin_path.name}")
    enforce_lru(root, pinned)
    if os.environ.get("RAIN_CACHE_STATS") == "1":
        stats = {"obj_hits": hits, "obj_misses": misses, "modules": len(order)}
        sys.stderr.write(json.dumps(stats) + "\n")
    return bin_path


def link_static_rain_lib(
    objs: List[pathlib.Path],
    rt_lib: pathlib.Path,
    ffi_archives: List[pathlib.Path],
    export_syms: List[str],
    sanitize: bool,
    merged_o: pathlib.Path,
    exp_file: pathlib.Path,
    lib_tmp: pathlib.Path,
) -> None:
    if sys.platform == "darwin":
        lines = [f"_{s}\n" for s in export_syms]
        exp_file.write_text("".join(lines), encoding="utf-8")
        lres = subprocess.run(
            ["/usr/bin/ld", "-r", "-d", "-exported_symbols_list", str(exp_file)]
            + [str(o) for o in objs]
            + [str(rt_lib)]
            + [str(a) for a in ffi_archives]
            + ["-o", str(merged_o)],
            text=True,
            capture_output=True,
        )
        if lres.returncode != 0:
            sys.stderr.write(lres.stderr)
            raise SystemExit(1)
    else:
        ld_bin = shutil.which("ld") or "ld"
        objcopy_bin = shutil.which("objcopy") or shutil.which("llvm-objcopy") or "objcopy"
        step1_o = merged_o.with_suffix(".step1.o")
        try:
            lres = subprocess.run(
                [ld_bin, "-r", "-("]
                + [str(o) for o in objs]
                + [str(rt_lib)]
                + [str(a) for a in ffi_archives]
                + ["-)", "-o", str(step1_o)],
                text=True,
                capture_output=True,
            )
            if lres.returncode != 0:
                sys.stderr.write(lres.stderr)
                raise SystemExit(1)
            gres = subprocess.run(
                [ld_bin, "-r", "--force-group-allocation", str(step1_o), "-o", str(merged_o)],
                text=True,
                capture_output=True,
            )
            if gres.returncode != 0:
                sys.stderr.write(gres.stderr)
                raise SystemExit(1)
        finally:
            step1_o.unlink(missing_ok=True)
        keep_lines = [f"{s}\n" for s in export_syms]
        if sanitize:
            keep_lines += ["___asan_globals_registered\n", "__asan_globals_registered\n"]
        exp_file.write_text("".join(keep_lines), encoding="utf-8")
        ores = subprocess.run(
            [objcopy_bin, f"--keep-global-symbols={exp_file}", str(merged_o)],
            text=True,
            capture_output=True,
        )
        if ores.returncode != 0:
            sys.stderr.write(ores.stderr)
            raise SystemExit(1)
    ares = subprocess.run(
        ["ar", "rcs", str(lib_tmp), str(merged_o)], text=True, capture_output=True
    )
    if ares.returncode != 0:
        sys.stderr.write(ares.stderr)
        raise SystemExit(1)


def link_shared_rain_lib(
    objs: List[pathlib.Path],
    rt_lib: pathlib.Path,
    ffi_archives: List[pathlib.Path],
    ffi_flags: List[str],
    export_syms: List[str],
    soname: str,
    release: bool,
    sanitize: bool,
    exp_file: pathlib.Path,
    lib_tmp: pathlib.Path,
) -> None:
    cc_bin = find_cc()
    extra = (
        []
        if release
        else (["-fsanitize=address,undefined", "-fno-sanitize=function"] if sanitize else [])
    )
    if not sanitize and "san" not in pathlib.Path(cc_bin).name.lower():
        extra += ["-Wl,-dead_strip"] if sys.platform == "darwin" else ["-Wl,--gc-sections"]
    if sys.platform == "darwin":
        lines = [f"_{s}\n" for s in export_syms]
        exp_file.write_text("".join(lines), encoding="utf-8")
        cmd = (
            [
                cc_bin,
                "-dynamiclib",
                "-pthread",
                f"-Wl,-install_name,@rpath/{soname}",
                f"-Wl,-exported_symbols_list,{exp_file}",
            ]
            + extra
            + [str(o) for o in objs]
            + [str(rt_lib)]
            + [str(a) for a in ffi_archives]
            + ffi_flags
            + ["-lm", "-o", str(lib_tmp)]
        )
    else:
        globals_txt = "".join(f"    {s};\n" for s in export_syms)
        exp_file.write_text(
            f"{{\n  global:\n{globals_txt}  local:\n    *;\n}};\n", encoding="utf-8"
        )
        cmd = (
            [
                cc_bin,
                "-shared",
                "-pthread",
                "-fPIC",
                f"-Wl,--version-script={exp_file}",
                f"-Wl,-soname,{soname}",
            ]
            + extra
            + [str(o) for o in objs]
            + [str(rt_lib)]
            + [str(a) for a in ffi_archives]
            + ffi_flags
            + ["-lm", "-o", str(lib_tmp)]
        )
    lres = subprocess.run(cmd, text=True, capture_output=True)
    if lres.returncode != 0:
        sys.stderr.write(lres.stderr)
        raise SystemExit(1)


def build_rain_library(
    rainc: pathlib.Path,
    root: pathlib.Path,
    entry_path: pathlib.Path,
    shared: bool,
    release: bool,
    sanitize: bool,
    out_path: pathlib.Path | None = None,
    ffi_manifest: pathlib.Path | None = None,
    forbid_comments: bool = False,
    target: str = "native",
    cpu: str = "generic",
) -> Tuple[pathlib.Path, pathlib.Path]:
    libs_dir = root / "libs"
    libs_dir.mkdir(parents=True, exist_ok=True)
    pinned: Set[str] = pin_rainc(root, rainc)
    order, deps_map = collect_module_order(entry_path)
    wasm_mode = is_wasm_target(target)
    if wasm_mode:
        reject_wasm_ffi_if_present(rainc, root, pinned, order, ffi_manifest, target)
        ffi_archives: List[pathlib.Path] = []
        ffi_hashes: List[str] = []
        ffi_flags: List[str] = []
    else:
        ffi_archives, ffi_hashes, ffi_flags = resolve_ffi_archives(
            rainc, root, entry_path, order, ffi_manifest, release, sanitize, pinned
        )
    iface_cache: Dict[pathlib.Path, Tuple[pathlib.Path, str]] = {}
    objs: List[pathlib.Path] = []
    entry_resolved = entry_path.resolve()
    entry_hdr = libs_dir / "unused.h"
    for mod in order:
        dep_ifaces = [iface_cache[d] for d in transitive_deps(mod, deps_map)]
        if mod != entry_resolved:
            iface_cache[mod] = ensure_iface(
                rainc, root, mod, dep_ifaces, pinned, forbid_comments=forbid_comments,
                debug_lines=not release,
            )
        mode = "lib" if mod == entry_resolved else "obj"
        obj_path, _ = build_module_obj(
            rainc, root, mod, dep_ifaces, mode, release, sanitize, pinned,
            forbid_comments=forbid_comments, lto=False, target=target, cpu=cpu,
        )
        objs.append(obj_path)
        if mod == entry_resolved:
            entry_hdr = obj_path.with_suffix(".h")
    export_syms = scan_export_symbols(rainc, entry_resolved)
    if wasm_mode:
        _, wasm_ld, _ = find_wasm_toolchain()
        rt_core_lib, rt_wasm_lib = ensure_wasm_runtime_archives(
            root, target, release=release, pinned=pinned
        )
        link_key = hash_parts(
            [
                rainc_cache_tag(rainc),
                rainc_cache_tag(rt_core_lib),
                rainc_cache_tag(rt_wasm_lib),
                target.encode(),
                b"wasm_lib_v1",
                b"rel" if release else b"dev",
            ]
            + [o.name.encode() for o in objs]
            + [s.encode() for s in export_syms]
        )
        lib_path = libs_dir / f"librain_{link_key[:24]}.wasm"
        hdr_path = libs_dir / f"librain_{link_key[:24]}.h"
        if not lib_path.is_file() or not hdr_path.is_file():
            tag = f"{link_key[:16]}.{os.getpid()}"
            lib_tmp = libs_dir / f".lib-{tag}.wasm"
            hdr_tmp = libs_dir / f".hdr-{tag}.h"
            try:
                exp_flags = ["--export=rain_wasm_alloc", "--export=rain_wasm_free"] + [
                    f"--export={s}" for s in export_syms
                ]
                lres = subprocess.run(
                    [
                        wasm_ld,
                        "--gc-sections",
                        "--stack-first",
                        "-z",
                        "stack-size=1048576",
                        "--no-entry",
                        *exp_flags,
                    ]
                    + [str(o) for o in objs]
                    + [str(rt_wasm_lib), str(rt_core_lib), "-o", str(lib_tmp)],
                    text=True,
                    capture_output=True,
                )
                if lres.returncode != 0:
                    sys.stderr.write(lres.stderr)
                    raise SystemExit(1)
                shutil.copy2(entry_hdr, hdr_tmp)
                hdr_tmp.replace(hdr_path)
                lib_tmp.replace(lib_path)
            finally:
                lib_tmp.unlink(missing_ok=True)
                hdr_tmp.unlink(missing_ok=True)
        pinned.add(f"libs/{lib_path.name}")
        pinned.add(f"libs/{hdr_path.name}")
        enforce_lru(root, pinned)
        return lib_path, hdr_path
    rt_lib = ensure_runtime_archive(
        root, release=release, sanitize=sanitize, pinned=pinned, cpu=cpu
    )
    ext = (".dylib" if sys.platform == "darwin" else ".so") if shared else ".a"
    base_parts = (
        [
            rainc_cache_tag(rainc),
            rainc_cache_tag(rt_lib),
            b"shared" if shared else b"static_2pass_asan",
            b"rel" if release else b"dev",
            b"san_nofn" if sanitize else b"std",
        ]
        + [o.name.encode() for o in objs]
        + [h.encode() for h in ffi_hashes + ffi_flags + export_syms]
    )
    base_key = hash_parts(base_parts)
    soname = out_path.name if (shared and out_path is not None) else f"librain_{base_key[:16]}{ext}"
    link_key = hash_parts([base_key.encode(), soname.encode()]) if shared else base_key
    lib_path = libs_dir / f"librain_{link_key[:24]}{ext}"
    hdr_path = libs_dir / f"librain_{link_key[:24]}.h"
    if not lib_path.is_file() or not hdr_path.is_file():
        tag = f"{link_key[:16]}.{os.getpid()}"
        merged_o = libs_dir / f".merge-{tag}.o"
        exp_file = libs_dir / f".exp-{tag}.txt"
        lib_tmp = libs_dir / f".lib-{tag}{ext}"
        hdr_tmp = libs_dir / f".hdr-{tag}.h"
        try:
            if shared:
                link_shared_rain_lib(
                    objs, rt_lib, ffi_archives, ffi_flags, export_syms, soname,
                    release, sanitize, exp_file, lib_tmp,
                )
            else:
                link_static_rain_lib(
                    objs, rt_lib, ffi_archives, export_syms, sanitize,
                    merged_o, exp_file, lib_tmp,
                )
            shutil.copy2(entry_hdr, hdr_tmp)
            hdr_tmp.replace(hdr_path)
            lib_tmp.replace(lib_path)
        finally:
            for tmp in (merged_o, exp_file, lib_tmp, hdr_tmp):
                tmp.unlink(missing_ok=True)
    pinned.add(f"libs/{lib_path.name}")
    pinned.add(f"libs/{hdr_path.name}")
    enforce_lru(root, pinned)
    return lib_path, hdr_path


def run_check(
    rainc: pathlib.Path,
    root: pathlib.Path,
    src_path: pathlib.Path,
    as_json: bool,
    forbid_comments: bool = False,
    emit_certs: pathlib.Path | None = None,
    target: str = "native",
) -> int:
    if not src_path.is_file():
        return cli_fail(
            as_json,
            f"rain check: file not found: {src_path}",
            1,
            file_path=str(src_path),
        )
    pinned: Set[str] = pin_rainc(root, rainc)
    order, deps_map = collect_module_order(src_path)
    entry_resolved = src_path.resolve()
    iface_cache: Dict[pathlib.Path, Tuple[pathlib.Path, str]] = {}
    if emit_certs is not None:
        import tempfile

        cert_dir_ctx = tempfile.TemporaryDirectory(prefix="rain-certs-")
    else:
        cert_dir_ctx = None
    merged_certs: List[Dict[str, object]] = []
    try:
        cert_tmp = pathlib.Path(cert_dir_ctx.name) if cert_dir_ctx is not None else None
        for idx, mod in enumerate(order):
            if mod != entry_resolved:
                dep_ifaces = [iface_cache[d] for d in transitive_deps(mod, deps_map)]
                iface_cache[mod] = ensure_iface(
                    rainc,
                    root,
                    mod,
                    dep_ifaces,
                    pinned,
                    forbid_comments=forbid_comments,
                    debug_lines=(emit_certs is not None),
                    as_json=as_json,
                )
                stamp_p: Optional[pathlib.Path] = None
                stamp_rel = ""
                if emit_certs is None:
                    stamp_p, stamp_rel = dep_check_stamp(
                        rainc, root, mod, dep_ifaces, target, forbid_comments
                    )
                    if stamp_p.is_file():
                        pinned.add(stamp_rel)
                        continue
                m_args = [str(rainc), "check", "--mode", "obj"] + (["--json"] if as_json else [])
                if target != "native":
                    m_args += ["--target", target]
                if forbid_comments:
                    m_args.append("--forbid-comments")
                mod_cert = cert_tmp / f"mod_{idx}.certs.json" if cert_tmp is not None else None
                if mod_cert is not None:
                    m_args += ["--emit-certs", str(mod_cert)]
                for ipath, _ in dep_ifaces:
                    m_args += ["-I", str(ipath)]
                m_args.append(str(mod))
                m_res = subprocess.run(m_args, capture_output=True, text=True)
                if m_res.returncode != 0:
                    sys.stdout.write(m_res.stdout)
                    sys.stderr.write(m_res.stderr)
                    enforce_lru(root, pinned)
                    return m_res.returncode
                if stamp_p is not None:
                    stmp = stamp_p.with_suffix(f".{os.getpid()}.tmp")
                    stmp.write_bytes(b"ok\n")
                    stmp.replace(stamp_p)
                    pinned.add(stamp_rel)
                if mod_cert is not None:
                    merged_certs.extend(json.loads(mod_cert.read_text(encoding="utf-8")))
        c_args = [str(rainc), "check"] + (["--json"] if as_json else [])
        if target != "native":
            c_args += ["--target", target]
        if forbid_comments:
            c_args.append("--forbid-comments")
        entry_cert = cert_tmp / "entry.certs.json" if cert_tmp is not None else None
        if entry_cert is not None:
            c_args += ["--emit-certs", str(entry_cert)]
        entry_ifaces = [iface_cache[d][0] for d in transitive_deps(entry_resolved, deps_map)]
        for ip in entry_ifaces:
            c_args += ["-I", str(ip)]
        if emit_certs is None:
            dep_mods = [m for m in order if m != entry_resolved]
            write_fast_check_stamp(
                root, rainc, entry_resolved, dep_mods, entry_ifaces, forbid_comments
            )
        c_args.append(str(src_path))
        result = subprocess.run(c_args).returncode
        if result == 0 and emit_certs is not None and entry_cert is not None:
            merged_certs.extend(json.loads(entry_cert.read_text(encoding="utf-8")))
            emit_certs.parent.mkdir(parents=True, exist_ok=True)
            emit_certs.write_text(json.dumps(merged_certs, indent=2) + "\n", encoding="utf-8")
        enforce_lru(root, pinned)
        return result
    finally:
        if cert_dir_ctx is not None:
            cert_dir_ctx.cleanup()


def run_check_stdin(
    rainc: pathlib.Path,
    root: pathlib.Path,
    virtual_path: pathlib.Path,
    source_text: str,
    as_json: bool,
    forbid_comments: bool = False,
    target: str = "native",
) -> int:
    import tempfile
    from rain_inspect import inspection_order

    pinned: Set[str] = pin_rainc(root, rainc)
    entry_resolved = virtual_path.resolve()
    buffers = {entry_resolved: source_text}
    try:
        order, deps_map = inspection_order(sys.modules[__name__], entry_resolved, buffers, set())
    except (SystemExit, OSError, ValueError, RecursionError) as exc:
        return cli_fail(as_json, str(exc), 1, file_path=str(virtual_path))
    iface_cache: Dict[pathlib.Path, Tuple[pathlib.Path, str]] = {}
    for mod in order:
        if mod == entry_resolved:
            continue
        dep_ifaces = [iface_cache[d] for d in transitive_deps(mod, deps_map)]
        iface_cache[mod] = ensure_iface(
            rainc,
            root,
            mod,
            dep_ifaces,
            pinned,
            forbid_comments=forbid_comments,
            debug_lines=False,
            as_json=as_json,
        )
        stamp_p, stamp_rel = dep_check_stamp(
            rainc, root, mod, dep_ifaces, target, forbid_comments
        )
        if stamp_p.is_file():
            pinned.add(stamp_rel)
            continue
        m_args = [str(rainc), "check", "--mode", "obj"] + (["--json"] if as_json else [])
        if target != "native":
            m_args += ["--target", target]
        if forbid_comments:
            m_args.append("--forbid-comments")
        for ipath, _ in dep_ifaces:
            m_args += ["-I", str(ipath)]
        m_args.append(str(mod))
        m_res = subprocess.run(m_args, capture_output=True, text=True)
        if m_res.returncode != 0:
            sys.stdout.write(m_res.stdout)
            sys.stderr.write(m_res.stderr)
            enforce_lru(root, pinned)
            return m_res.returncode
        stmp = stamp_p.with_suffix(f".{os.getpid()}.tmp")
        stmp.write_bytes(b"ok\n")
        stmp.replace(stamp_p)
        pinned.add(stamp_rel)

    with tempfile.TemporaryDirectory(prefix="rain-stdin-") as td:
        tmp_name = virtual_path.name if virtual_path.name.endswith(".rain") else "stdin.rain"
        tmp_file = pathlib.Path(td) / tmp_name
        tmp_file.write_text(source_text, encoding="utf-8")
        c_args = [str(rainc), "check"] + (["--json"] if as_json else [])
        if target != "native":
            c_args += ["--target", target]
        if forbid_comments:
            c_args.append("--forbid-comments")
        for dep in transitive_deps(entry_resolved, deps_map):
            c_args += ["-I", str(iface_cache[dep][0])]
        c_args.append(str(tmp_file))
        res = subprocess.run(c_args, capture_output=True, text=True)
        if as_json:
            try:
                payload = json.loads(res.stdout)
                if isinstance(payload, dict):
                    payload["file"] = str(virtual_path)
                    print(json.dumps(payload))
                else:
                    sys.stdout.write(res.stdout)
            except ValueError:
                emit_json_error(
                    res.stderr.strip() or res.stdout.strip() or "compiler check failed",
                    file_path=str(virtual_path),
                )
        else:
            sys.stdout.write(res.stdout.replace(str(tmp_file), str(virtual_path)))
            sys.stderr.write(res.stderr.replace(str(tmp_file), str(virtual_path)))
    enforce_lru(root, pinned)
    return res.returncode


def run_check_targets(
    rainc: pathlib.Path,
    root: pathlib.Path,
    targets: List[pathlib.Path],
    as_json: bool,
    forbid_comments: bool = False,
    emit_certs: pathlib.Path | None = None,
    target: str = "native",
) -> int:
    if len(targets) == 1:
        return run_check(
            rainc,
            root,
            targets[0],
            as_json,
            forbid_comments=forbid_comments,
            emit_certs=emit_certs,
            target=target,
        )
    if emit_certs is not None:
        return cli_fail(as_json, "rain check: --emit-certs requires a single entry file", 2)
    pinned: Set[str] = pin_rainc(root, rainc)
    iface_cache: Dict[pathlib.Path, Tuple[pathlib.Path, str]] = {}
    checked: Set[pathlib.Path] = set()
    checked_files: List[str] = []
    for src_path in targets:
        order, deps_map = collect_module_order(src_path)
        for mod in order:
            if mod in checked:
                continue
            dep_ifaces = [iface_cache[d] for d in transitive_deps(mod, deps_map)]
            if mod not in iface_cache:
                iface_cache[mod] = ensure_iface(
                    rainc,
                    root,
                    mod,
                    dep_ifaces,
                    pinned,
                    forbid_comments=forbid_comments,
                    debug_lines=(emit_certs is not None),
                    as_json=as_json,
                )
            stamp_p, stamp_rel = dep_check_stamp(
                rainc, root, mod, dep_ifaces, target, forbid_comments
            )
            if stamp_p.is_file():
                pinned.add(stamp_rel)
                checked.add(mod)
                checked_files.append(str(mod))
                continue
            m_args = [str(rainc), "check", "--mode", "obj"] + (["--json"] if as_json else [])
            if target != "native":
                m_args += ["--target", target]
            if forbid_comments:
                m_args.append("--forbid-comments")
            for ipath, _ in dep_ifaces:
                m_args += ["-I", str(ipath)]
            m_args.append(str(mod))
            m_res = subprocess.run(m_args, capture_output=True, text=True)
            if m_res.returncode != 0:
                sys.stdout.write(m_res.stdout)
                sys.stderr.write(m_res.stderr)
                enforce_lru(root, pinned)
                return m_res.returncode
            stmp = stamp_p.with_suffix(f".{os.getpid()}.tmp")
            stmp.write_bytes(b"ok\n")
            stmp.replace(stamp_p)
            pinned.add(stamp_rel)
            checked.add(mod)
            checked_files.append(str(mod))
    if as_json:
        print(json.dumps({"ok": True, "files": checked_files, "diagnostics": []}))
    else:
        print(f"OK ({len(checked_files)} modules)")
    enforce_lru(root, pinned)
    return 0


def run_inspect(
    rainc: pathlib.Path,
    root: pathlib.Path,
    src_path: pathlib.Path,
    forbid_comments: bool = False,
    symbol: Optional[str] = None,
    code: Optional[str] = None,
) -> int:
    from rain_inspect import filter_inspection_symbol, inspect_project

    buffers = {src_path.resolve(): code} if code is not None else None
    result = inspect_project(
        sys.modules[__name__],
        rainc,
        src_path,
        buffers=buffers,
        forbid_comments=forbid_comments,
    )
    if symbol is not None and result.get("ok"):
        result = filter_inspection_symbol(result, symbol)
    print(json.dumps(result))
    return 0 if result["ok"] else 1


def format_test_failures(payload: Dict[str, Any], src_path: pathlib.Path) -> List[str]:
    lines: List[str] = []
    for item in payload.get("tests", []):
        if item.get("ok"):
            continue
        name = item.get("name", "<unnamed>")
        line = item.get("line")
        loc = f"{src_path}:{line}" if line else str(src_path)
        if "expected" in item and "actual" in item:
            detail = f"expected {item['expected']}, got {item['actual']}"
        else:
            detail = f"err({item.get('code', 1)})"
        lines.append(f'  FAIL "{name}" ({loc}): {detail}')
    return lines


def parse_framed_test_json(
    stdout: str, marker: str
) -> Tuple[Dict[str, Any] | None, str, str | None]:
    prefix = f"RAIN_TEST_JSON:{marker}:"
    lines = stdout.splitlines()
    hit_idx = -1
    for i, ln in enumerate(lines):
        if ln.startswith(prefix):
            hit_idx = i
    if hit_idx < 0:
        return None, stdout, "test runner protocol error: missing test JSON frame"
    raw_json = lines[hit_idx][len(prefix) :]
    user_lines = lines[:hit_idx] + lines[hit_idx + 1 :]
    user_out = "\n".join(user_lines).strip()
    try:
        payload = json.loads(raw_json)
    except json.JSONDecodeError as exc:
        return None, user_out, f"test runner protocol error: malformed test JSON ({exc})"
    if not isinstance(payload, dict):
        return None, user_out, "test runner protocol error: test JSON root must be an object"
    return payload, user_out, None


def run_test_targets(
    rainc: pathlib.Path,
    root: pathlib.Path,
    targets: List[pathlib.Path],
    release: bool,
    sanitize: bool,
    as_json: bool,
    ffi_manifest: pathlib.Path | None,
    forbid_comments: bool,
    test_filter: str | None = None,
    target: str = "native",
    cpu: str = "generic",
) -> int:
    run_env = os.environ.copy()
    if test_filter:
        run_env["RAIN_TEST_FILTER"] = test_filter
    else:
        run_env.pop("RAIN_TEST_FILTER", None)
    wasm_mode = is_wasm_target(target)
    if len(targets) == 1:
        src_path = targets[0]
        b = build_rain_target(
            rainc,
            root,
            src_path,
            "test",
            release=release,
            sanitize=sanitize,
            ffi_manifest=ffi_manifest,
            forbid_comments=forbid_comments,
            target=target,
            cpu=cpu,
        )
        marker = secrets.token_hex(16)
        run_env["RAIN_TEST_JSON_MARKER"] = marker
        exec_cmd = wasm_exec_cmd(b, [], run_env) if wasm_mode else [str(b)]
        res = subprocess.run(exec_cmd, text=True, capture_output=True, env=run_env)
        sys.stderr.write(res.stderr)
        payload, user_out, proto_err = parse_framed_test_json(res.stdout, marker)
        if payload is None:
            if as_json:
                print(
                    json.dumps({
                        "ok": False,
                        "error": proto_err,
                        "exit_code": res.returncode,
                        "stdout": user_out,
                    })
                )
            else:
                if user_out:
                    print(user_out)
                print(f"FAIL {src_path}: {proto_err}")
            return 1
        matched = int(payload.get("passed", 0)) + int(payload.get("failed", 0))
        no_match = bool(test_filter) and matched == 0
        if no_match:
            payload["ok"] = False
            payload["error"] = f"no tests matched --filter '{test_filter}'"
        if as_json:
            print(json.dumps(payload))
        else:
            status = "PASS" if payload["ok"] else "FAIL"
            skipped = int(payload.get("skipped", 0))
            skip_s = f" ({skipped} filtered)" if skipped > 0 else ""
            print(
                f"{status} {payload['module']}: "
                f"{payload['passed']} passed, {payload['failed']} failed{skip_s}"
            )
            if no_match:
                print(f"FAIL: no tests matched --filter '{test_filter}'")
            for line in format_test_failures(payload, src_path):
                print(line)
        return 0 if (payload.get("ok") and res.returncode == 0 and not no_match) else 1
    total_passed = 0
    total_failed = 0
    total_skipped = 0
    all_ok = True
    modules_out: List[Dict[str, Any]] = []
    flat_tests: List[Dict[str, Any]] = []
    for src_path in targets:
        b = build_rain_target(
            rainc,
            root,
            src_path,
            "test",
            release=release,
            sanitize=sanitize,
            ffi_manifest=ffi_manifest,
            forbid_comments=forbid_comments,
            target=target,
            cpu=cpu,
        )
        marker = secrets.token_hex(16)
        run_env["RAIN_TEST_JSON_MARKER"] = marker
        exec_cmd = wasm_exec_cmd(b, [], run_env) if wasm_mode else [str(b)]
        res = subprocess.run(exec_cmd, text=True, capture_output=True, env=run_env)
        sys.stderr.write(res.stderr)
        payload, user_out, proto_err = parse_framed_test_json(res.stdout, marker)
        if payload is None:
            all_ok = False
            modules_out.append({
                "file": str(src_path),
                "ok": False,
                "error": proto_err,
                "exit_code": res.returncode,
            })
            if not as_json:
                if user_out:
                    print(user_out)
                print(f"FAIL {src_path}: {proto_err}")
            continue
        payload["file"] = str(src_path)
        modules_out.append(payload)
        mod_passed = int(payload.get("passed", 0))
        mod_failed = int(payload.get("failed", 0))
        mod_skipped = int(payload.get("skipped", 0))
        total_passed += mod_passed
        total_failed += mod_failed
        total_skipped += mod_skipped
        if not payload.get("ok") or res.returncode != 0:
            all_ok = False
        for item in payload.get("tests", []):
            entry = dict(item)
            entry["module"] = payload.get("module", "")
            entry["file"] = str(src_path)
            flat_tests.append(entry)
        if not as_json and (not test_filter or mod_passed + mod_failed > 0):
            status = "PASS" if payload["ok"] else "FAIL"
            skip_s = f" ({mod_skipped} filtered)" if mod_skipped > 0 else ""
            print(
                f"{status} {payload['module']}: "
                f"{mod_passed} passed, {mod_failed} failed{skip_s}"
            )
            for line in format_test_failures(payload, src_path):
                print(line)
    no_match = bool(test_filter) and (total_passed + total_failed == 0)
    if no_match:
        all_ok = False
    if as_json:
        out_obj: Dict[str, Any] = {
            "ok": all_ok,
            "passed": total_passed,
            "failed": total_failed,
            "skipped": total_skipped,
            "modules": modules_out,
            "tests": flat_tests,
        }
        if no_match:
            out_obj["error"] = f"no tests matched --filter '{test_filter}'"
        print(json.dumps(out_obj))
    else:
        if no_match:
            print(f"FAIL: no tests matched --filter '{test_filter}'")
        total_status = "PASS" if all_ok else "FAIL"
        skip_s = f" ({total_skipped} filtered)" if total_skipped > 0 else ""
        print(
            f"{total_status} TOTAL: {total_passed} passed, {total_failed} failed{skip_s} "
            f"across {len(targets)} modules"
        )
    return 0 if all_ok else 1


def main() -> int:
    args = sys.argv[1:]
    if not args:
        print(
            "usage: rain version|init|new|doc|ffi|audit|check|inspect|build|run|test|sim|"
            "format|diff|lock|lsp|mcp [--json] [--release] [--sanitize] [--lib] [--shared] "
            "[--target TRIPLE] [--ffi MANIFEST] [FILE] [-o OUT] [-- ARGS...]",
            file=sys.stderr,
        )
        return 2
    cmd = args[0]
    rest = args[1:]
    if cmd in ("version", "--version", "-V"):
        print(version_string())
        return 0
    tools_dir = str(pathlib.Path(__file__).resolve().parent)
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    if cmd in ("init", "new"):
        from rain_init import main as init_main
        return init_main(cmd, rest)
    if cmd == "doc":
        from rain_doc import main as doc_main
        return doc_main(rest)
    if cmd == "ffi":
        from rain_ffi import main as ffi_main
        return ffi_main(rest, REPO_ROOT)
    if cmd == "mcp":
        from rain_mcp import serve_stdio
        return serve_stdio()
    if cmd == "lsp":
        from rain_lsp import serve_stdio as lsp_serve_stdio
        return lsp_serve_stdio()
    if cmd == "lock":
        import rain_pkg
        target = pathlib.Path(rest[0]) if rest else pathlib.Path.cwd()
        mdir = target if (target / "rain.toml").is_file() else rain_pkg.find_manifest_dir(
            target, REPO_ROOT
        )
        if mdir is None:
            print(f"no rain.toml found near {target}", file=sys.stderr)
            return 1
        lp = rain_pkg.write_lockfile(mdir, cache_root())
        cache_root().mkdir(parents=True, exist_ok=True)
        enforce_lru(cache_root(), set())
        print(f"LOCKED {lp}")
        return 0
    if cmd == "format":
        from rain_format import main as format_main
        sys.argv = ["rain format"] + rest
        return format_main()
    if cmd == "audit":
        from rain_audit import main as audit_main
        return audit_main(rest)
    if cmd == "diff":
        from rain_diff import main as diff_main
        sys.argv = ["rain diff"] + rest
        return diff_main()
    if cmd == "sim":
        from rain_sim import main as sim_main
        sys.argv = ["rain sim"] + rest
        return sim_main()
    prog_args: List[str] = []
    if "--" in rest:
        sep = rest.index("--")
        prog_args = rest[sep + 1 :]
        rest = rest[:sep]
    if prog_args and cmd != "run":
        print(
            f"rain {cmd}: arguments after '--' are only supported by 'rain run'",
            file=sys.stderr,
        )
        return 2
    sanitize = "--sanitize" in rest
    release = "--release" in rest
    as_json = "--json" in rest
    forbid_comments = "--forbid-comments" in rest
    build_lib = "--lib" in rest
    build_shared = "--shared" in rest
    from_stdin = "--stdin" in rest
    out_path = None
    ffi_manifest = None
    emit_certs = None
    test_filter = None
    virtual_path = None
    inspect_symbol = None
    target = "native"
    cpu = os.environ.get("RAIN_CPU", "generic") or "generic"
    cpu_explicit = False
    files: List[str] = []
    i = 0
    while i < len(rest):
        if rest[i] in (
            "--sanitize",
            "--release",
            "--json",
            "--forbid-comments",
            "--lib",
            "--shared",
            "--stdin",
        ):
            i += 1
        elif rest[i] == "-o" and i + 1 < len(rest):
            out_path = pathlib.Path(rest[i + 1])
            i += 2
        elif rest[i] == "--ffi" and i + 1 < len(rest):
            ffi_manifest = pathlib.Path(rest[i + 1])
            i += 2
        elif rest[i] == "--emit-certs" and i + 1 < len(rest):
            emit_certs = pathlib.Path(rest[i + 1])
            i += 2
        elif rest[i] == "--virtual-path":
            if i + 1 >= len(rest) or not rest[i + 1]:
                return cli_fail(as_json, f"rain {cmd}: --virtual-path requires a file path", 2)
            virtual_path = pathlib.Path(rest[i + 1])
            i += 2
        elif rest[i] == "--symbol":
            if i + 1 >= len(rest) or not rest[i + 1]:
                return cli_fail(as_json, f"rain {cmd}: --symbol requires a symbol name", 2)
            inspect_symbol = rest[i + 1]
            i += 2
        elif rest[i].startswith("--symbol="):
            inspect_symbol = rest[i].split("=", 1)[1]
            if not inspect_symbol:
                return cli_fail(as_json, f"rain {cmd}: --symbol requires a symbol name", 2)
            i += 1
        elif rest[i] == "--target":
            if i + 1 >= len(rest) or not rest[i + 1]:
                return cli_fail(
                    as_json,
                    f"rain {cmd}: --target requires one of {', '.join(VALID_TARGETS)}",
                    2,
                )
            target = rest[i + 1]
            i += 2
        elif rest[i] == "--cpu":
            if i + 1 >= len(rest) or not rest[i + 1]:
                return cli_fail(
                    as_json,
                    f"rain {cmd}: --cpu requires one of {', '.join(VALID_CPUS)}",
                    2,
                )
            cpu = rest[i + 1]
            cpu_explicit = True
            i += 2
        elif rest[i].startswith("--cpu="):
            cpu = rest[i].split("=", 1)[1]
            cpu_explicit = True
            i += 1
        elif rest[i] == "--filter":
            if i + 1 >= len(rest) or not rest[i + 1]:
                return cli_fail(as_json, "rain test: --filter requires a non-empty substring", 2)
            test_filter = rest[i + 1]
            i += 2
        elif rest[i].startswith("--"):
            return cli_fail(as_json, f"rain {cmd}: unknown option '{rest[i]}'", 2)
        else:
            files.append(rest[i])
            i += 1
    if inspect_symbol is not None and cmd != "inspect":
        return cli_fail(as_json, f"rain {cmd}: --symbol is only supported by 'rain inspect'", 2)
    if (from_stdin or virtual_path is not None) and cmd not in ("check", "inspect"):
        return cli_fail(
            as_json,
            f"rain {cmd}: --stdin/--virtual-path are only supported by 'rain check'/'rain inspect'",
            2,
        )
    if virtual_path is not None and not from_stdin:
        return cli_fail(as_json, f"rain {cmd}: --virtual-path requires --stdin", 2)
    if from_stdin and files:
        return cli_fail(
            as_json,
            f"rain {cmd}: pass --virtual-path PATH instead of positional files with --stdin",
            2,
        )
    if cpu not in VALID_CPUS:
        return cli_fail(
            as_json,
            f"rain {cmd}: unsupported --cpu '{cpu}' (expected one of {', '.join(VALID_CPUS)})",
            2,
        )
    if cpu_explicit and cmd not in ("build", "run", "test"):
        return cli_fail(
            as_json,
            f"rain {cmd}: --cpu is only supported by 'rain build', 'rain run', and 'rain test'",
            2,
        )
    if is_wasm_target(target) and cpu != "generic":
        if cpu_explicit:
            return cli_fail(
                as_json,
                f"rain {cmd}: --cpu '{cpu}' is not supported on WebAssembly target '{target}'",
                2,
            )
        cpu = "generic"
    if target not in VALID_TARGETS:
        return cli_fail(
            as_json,
            f"rain {cmd}: unsupported --target '{target}' "
            f"(expected one of {', '.join(VALID_TARGETS)})",
            2,
        )
    if target != "native" and cmd not in ("check", "build", "run", "test"):
        return cli_fail(
            as_json,
            f"rain {cmd}: --target is only supported by 'rain check', 'rain build', "
            "'rain run', and 'rain test'",
            2,
        )
    if (build_lib or build_shared) and cmd != "build":
        return cli_fail(
            as_json, f"rain {cmd}: --lib/--shared are only supported by 'rain build'", 2
        )
    if build_shared and not build_lib:
        return cli_fail(as_json, "rain build: --shared requires --lib", 2)
    if is_wasm_target(target):
        if sanitize:
            return cli_fail(
                as_json,
                f"rain {cmd}: --sanitize is not supported on WebAssembly target '{target}'",
                2,
            )
        if build_shared:
            return cli_fail(
                as_json,
                f"rain build: --shared does not apply to WebAssembly target '{target}'; "
                f"use 'rain build --lib --target {target}' to emit a standalone .wasm library",
                2,
            )
        if (
            target == "wasm32-unknown-unknown"
            and cmd != "check"
            and (cmd != "build" or not build_lib)
        ):
            return cli_fail(
                as_json,
                f"rain {cmd}: --target wasm32-unknown-unknown has no OS/WASI entrypoint; "
                "use 'rain build --lib --target wasm32-unknown-unknown' "
                "(or --target wasm32-wasip1)",
                2,
            )
    if test_filter is not None and cmd != "test":
        return cli_fail(as_json, f"rain {cmd}: --filter is only supported by 'rain test'", 2)
    if len(files) > 1 and cmd != "test":
        return cli_fail(
            as_json,
            f"rain {cmd}: expected at most one source file (pass program args after '--')",
            2,
        )
    stdin_text: Optional[str] = None
    if from_stdin:
        raw_in = sys.stdin.buffer.read(16 * 1024 * 1024 + 1)
        if len(raw_in) > 16 * 1024 * 1024:
            return cli_fail(
                as_json or cmd == "inspect",
                f"rain {cmd}: --stdin input exceeds 16 MiB limit",
                2,
            )
        try:
            stdin_text = raw_in.decode("utf-8")
        except UnicodeDecodeError as exc:
            return cli_fail(
                as_json or cmd == "inspect",
                f"rain {cmd}: --stdin input is not valid UTF-8: {exc}",
                1,
            )
        if virtual_path is None:
            virtual_path = pathlib.Path.cwd() / "stdin.rain"
    test_targets: List[pathlib.Path] = []
    check_targets: List[pathlib.Path] = []
    if from_stdin:
        check_targets = [virtual_path] if virtual_path is not None else []
    elif cmd == "test":
        if files:
            for item in files:
                p = pathlib.Path(item)
                if p.is_dir():
                    test_targets.extend(
                        f for f in sorted(p.rglob("*.rain"))
                        if f.is_file() and not f.is_symlink() and has_inline_tests(f)
                    )
                else:
                    test_targets.append(p)
        else:
            test_targets = discover_project_tests()
        if not test_targets:
            return cli_fail(
                as_json,
                "rain test: no Rain source file given and no rain.toml found "
                "in current or parent directories",
                2,
            )
    elif not files:
        entry = default_project_entry(prefer_lib=build_lib)
        if entry is not None:
            files = [str(entry)]
            check_targets = [entry]
        elif cmd == "check":
            check_targets = discover_project_sources()
            if not check_targets:
                return cli_fail(
                    as_json,
                    "rain check: no Rain source file given and no rain.toml found "
                    "in current or parent directories",
                    2,
                )
        else:
            return cli_fail(
                as_json or cmd == "inspect",
                f"rain {cmd}: no Rain source file given and no rain.toml found "
                "in current or parent directories",
                2,
            )
    else:
        check_targets = [pathlib.Path(files[0])]
    root = cache_root()
    rainc = ensure_rainc(root, sanitize=sanitize)
    want_json_err = as_json or cmd == "inspect"
    import contextlib
    import io

    err_buf = io.StringIO()
    out_buf = io.StringIO()
    try:
        if cmd == "test":
            with (
                contextlib.redirect_stderr(err_buf)
                if want_json_err
                else contextlib.nullcontext()
            ):
                return run_test_targets(
                    rainc,
                    root,
                    test_targets,
                    release=release,
                    sanitize=sanitize,
                    as_json=as_json,
                    ffi_manifest=ffi_manifest,
                    forbid_comments=forbid_comments,
                    test_filter=test_filter,
                    target=target,
                    cpu=cpu,
                )
        if cmd == "check":
            if from_stdin and virtual_path is not None and stdin_text is not None:
                return run_check_stdin(
                    rainc,
                    root,
                    virtual_path,
                    stdin_text,
                    as_json,
                    forbid_comments=forbid_comments,
                    target=target,
                )
            with (
                contextlib.redirect_stderr(err_buf)
                if want_json_err
                else contextlib.nullcontext()
            ):
                return run_check_targets(
                    rainc,
                    root,
                    check_targets,
                    as_json,
                    forbid_comments=forbid_comments,
                    emit_certs=emit_certs,
                    target=target,
                )
        src_path = (
            virtual_path if from_stdin and virtual_path is not None else pathlib.Path(files[0])
        )
        if cmd == "inspect":
            return run_inspect(
                rainc,
                root,
                src_path,
                forbid_comments=forbid_comments,
                symbol=inspect_symbol,
                code=stdin_text,
            )
        if cmd == "build":
            with (
                contextlib.redirect_stderr(err_buf)
                if want_json_err
                else contextlib.nullcontext()
            ):
                if build_lib:
                    lib_p, hdr_p = build_rain_library(
                        rainc,
                        root,
                        src_path,
                        shared=build_shared,
                        release=release,
                        sanitize=sanitize,
                        out_path=out_path,
                        ffi_manifest=ffi_manifest,
                        forbid_comments=forbid_comments,
                        target=target,
                        cpu=cpu,
                    )
                    if out_path is not None:
                        out_path.parent.mkdir(parents=True, exist_ok=True)
                        hdr_out = (
                            out_path.with_suffix(".h")
                            if out_path.suffix in (".a", ".so", ".dylib", ".wasm")
                            else pathlib.Path(f"{out_path}.h")
                        )
                        shutil.copy2(lib_p, out_path)
                        shutil.copy2(hdr_p, hdr_out)
                        if as_json:
                            print(
                                json.dumps(
                                    {"ok": True, "output": str(out_path), "header": str(hdr_out)}
                                )
                            )
                        else:
                            print(f"BUILT {out_path}")
                    else:
                        if as_json:
                            print(
                                json.dumps(
                                    {"ok": True, "output": str(lib_p), "header": str(hdr_p)}
                                )
                            )
                        else:
                            print(f"BUILT {lib_p}")
                    return 0
                b = build_rain_target(
                    rainc,
                    root,
                    src_path,
                    "bin",
                    release=release,
                    sanitize=sanitize,
                    ffi_manifest=ffi_manifest,
                    forbid_comments=forbid_comments,
                    target=target,
                    cpu=cpu,
                )
                if out_path:
                    out_path.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copy2(b, out_path)
                    if not sanitize and ffi_manifest is None and target == "native":
                        order, _ = collect_module_order(src_path)
                        write_fast_build_stamp(
                            root,
                            rainc,
                            src_path.resolve(),
                            order,
                            b,
                            out_path,
                            release,
                            cpu,
                            forbid_comments,
                        )
                    if as_json:
                        print(json.dumps({"ok": True, "output": str(out_path)}))
                    else:
                        print(f"BUILT {out_path}")
                else:
                    if not sanitize and ffi_manifest is None and target == "native":
                        order, _ = collect_module_order(src_path)
                        write_fast_build_stamp(
                            root,
                            rainc,
                            src_path.resolve(),
                            order,
                            b,
                            None,
                            release,
                            cpu,
                            forbid_comments,
                        )
                    if as_json:
                        print(json.dumps({"ok": True, "output": str(b)}))
                    else:
                        print(f"BUILT {b}")
                return 0
        if cmd == "run":
            b = build_rain_target(
                rainc,
                root,
                src_path,
                "bin",
                release=release,
                sanitize=sanitize,
                ffi_manifest=ffi_manifest,
                forbid_comments=forbid_comments,
                target=target,
                cpu=cpu,
            )
            if not sanitize and ffi_manifest is None and target == "native":
                order, _ = collect_module_order(src_path)
                write_fast_build_stamp(
                    root,
                    rainc,
                    src_path.resolve(),
                    order,
                    b,
                    None,
                    release,
                    cpu,
                    forbid_comments,
                )
            exec_cmd = (
                wasm_exec_cmd(b, prog_args) if is_wasm_target(target) else ([str(b)] + prog_args)
            )
            return subprocess.run(exec_cmd).returncode
    except SystemExit as exc:
        code_i = exc.code if isinstance(exc.code, int) else 1
        if want_json_err and code_i != 0:
            msg = err_buf.getvalue().strip() or out_buf.getvalue().strip() or f"rain {cmd} failed"
            if not msg.startswith("{"):
                emit_json_error(msg)
            else:
                print(msg)
            return code_i
        raise
    except (OSError, ValueError) as exc:
        return cli_fail(want_json_err, f"rain {cmd}: {exc}", 1)
    return cli_fail(as_json, f"unknown subcommand '{cmd}'", 2)


if __name__ == "__main__":
    sys.exit(main())
