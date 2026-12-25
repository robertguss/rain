import argparse
import json
import os
import pathlib
import platform
import shutil
import signal
import statistics
import subprocess
import sys
import tempfile
import time
from typing import Any, Dict, List, Optional, Tuple

sys.dont_write_bytecode = True

BENCH_DIR = pathlib.Path(__file__).resolve().parent
REPO = BENCH_DIR.parent
RAIN_PY = REPO / "tools" / "rain.py"
RAIN_BIN = REPO / "bin" / "rain"

sys.path.insert(0, str(BENCH_DIR))
import compare_langs_blood as blood_src
import compare_langs_core as core
import compare_langs_dx as dx_mod
import compare_langs_io as io_src
import compare_langs_sync as sync_src

LANG_ORDER = (
    "rain",
    "rain_pthread",
    "c17",
    "cpp20",
    "rust",
    "rust_serde",
    "rust_tokio",
    "zig",
    "zig_safe",
    "go",
    "blood",
    "blood_poll",
    "blood_pool",
)


def find_bin(name: str, extra_globs: Tuple[str, ...] = ()) -> Optional[str]:
    direct = shutil.which(name)
    if direct:
        return direct
    for pattern in extra_globs:
        expanded = pathlib.Path(pattern).expanduser()
        if "*" in pattern:
            matches = sorted(expanded.parent.parent.glob(f"*/bin/{name}"))
        else:
            matches = [expanded]
        for m in reversed(matches):
            if m.is_file() and os.access(m, os.X_OK):
                return str(m)
    return None


def run_checked(
    cmd: List[str],
    env: Dict[str, str],
    cwd: Optional[pathlib.Path] = None,
    timeout: int = 240,
) -> str:
    proc = subprocess.Popen(
        cmd,
        cwd=cwd or REPO,
        env=env,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        start_new_session=True,
    )
    try:
        out, err = proc.communicate(timeout=timeout)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except OSError:
            proc.kill()
        proc.communicate()
        raise
    if proc.returncode != 0:
        raise RuntimeError(f"command failed ({proc.returncode}): {cmd}\n{out}\n{err}")
    return out


def tool_version(cmd: List[str], env: Dict[str, str]) -> str:
    res = subprocess.run(cmd, env=env, text=True, capture_output=True, timeout=15)
    out = (res.stdout or res.stderr).strip().splitlines()
    return out[0] if out else "unknown"


def strip_binary(exe: pathlib.Path, strip_bin: Optional[str], env: Dict[str, str]) -> None:
    if not strip_bin:
        return
    flag = "-x" if platform.system() == "Darwin" else "-s"
    subprocess.run([strip_bin, flag, str(exe)], env=env, capture_output=True, timeout=30)


def measure_rss(
    helper: pathlib.Path, cmd: List[str], env: Dict[str, str], timeout: int = 60
) -> Tuple[float, int, int]:
    out = run_checked([str(helper), *cmd], env, timeout=timeout).strip()
    dt_s, rss_s, flt_s = out.split()
    return float(dt_s), int(rss_s), int(flt_s)


def rain_cli() -> List[str]:
    if RAIN_BIN.is_file() and os.access(RAIN_BIN, os.X_OK):
        return [str(RAIN_BIN)]
    return [sys.executable, "-B", str(RAIN_PY)]


def isa_flags_summary(isa: str) -> Dict[str, str]:
    if isa == "v3":
        return {
            "rain": "rain build --release --cpu v3 (clang -O3 -march=x86-64-v3)",
            "c17": "clang -std=c17 -O3 -march=x86-64-v3",
            "cpp20": "clang++ -std=c++20 -O3 -march=x86-64-v3",
            "rust": "rustc -C opt-level=3 -C target-cpu=x86-64-v3",
            "rust_cargo": "RUSTFLAGS='-C target-cpu=x86-64-v3' cargo build --release --offline",
            "zig": "zig build-exe -OReleaseFast -mcpu=x86_64_v3",
            "zig_safe": "zig build-exe -OReleaseSafe -mcpu=x86_64_v3",
            "go": "GOAMD64=v3 go build -ldflags='-s -w'",
            "blood": "BLOOD_CC=clang blood build (default x86-64-v3)",
        }
    return {
        "rain": "rain build --release --cpu generic (clang -O3)",
        "c17": "clang -std=c17 -O3",
        "cpp20": "clang++ -std=c++20 -O3",
        "rust": "rustc -C opt-level=3",
        "rust_cargo": "cargo build --release --offline",
        "zig": "zig build-exe -OReleaseFast -mcpu=x86_64",
        "zig_safe": "zig build-exe -OReleaseSafe -mcpu=x86_64",
        "go": "GOAMD64=v1 go build -ldflags='-s -w'",
        "blood": "BLOOD_CC=clang BLOOD_CPU=generic blood build",
    }


def build_cargo_target(
    name: str,
    lang: str,
    toml_text: str,
    rs_text: str,
    tmp: pathlib.Path,
    env: Dict[str, str],
    cargo_bin: str,
    strip_bin: Optional[str],
    isa: str,
) -> Tuple[pathlib.Path, float, float]:
    cdir = tmp / f"{name}_{lang}"
    src_dir = cdir / "src"
    src_dir.mkdir(parents=True, exist_ok=True)
    (cdir / "Cargo.toml").write_text(toml_text, encoding="utf-8")
    (src_dir / "main.rs").write_text(rs_text, encoding="utf-8")
    run_checked([cargo_bin, "fetch"], env, cwd=cdir, timeout=300)
    cenv = dict(env)
    if isa == "v3":
        cenv["RUSTFLAGS"] = "-C target-cpu=x86-64-v3"
    else:
        cenv.pop("RUSTFLAGS", None)
    t0 = time.monotonic()
    run_checked([cargo_bin, "build", "--release", "--offline"], cenv, cwd=cdir, timeout=300)
    build_ms = round((time.monotonic() - t0) * 1000.0, 1)
    pkg_name = "bench_json_serde" if lang == "rust_serde" else "bench_tcp_tokio"
    built_exe = cdir / "target" / "release" / pkg_name
    exe = cdir / f"{name}_{lang}_bin"
    shutil.copy2(built_exe, exe)
    strip_binary(exe, strip_bin, env)
    size_kib = round(exe.stat().st_size / 1024.0, 1)
    return exe, build_ms, size_kib


def build_target(
    lang: str,
    name: str,
    spec: Dict[str, Any],
    tmp: pathlib.Path,
    env: Dict[str, str],
    tools: Dict[str, Optional[str]],
    isa: str,
) -> Tuple[pathlib.Path, float, float]:
    strip_bin = tools.get("strip")
    if lang in ("rust_serde", "rust_tokio"):
        cargo_bin = tools["cargo"]
        assert cargo_bin is not None
        return build_cargo_target(
            name, lang, spec["toml"], spec["src"], tmp, env, cargo_bin, strip_bin, isa
        )
    bdir = tmp / f"{name}_{lang}"
    bdir.mkdir(parents=True, exist_ok=True)
    exe = bdir / f"{name}_{lang}_bin"
    src_text = spec.get("src")
    src_path = spec.get("path")
    extra_c_flags = ["-march=x86-64-v3"] if isa == "v3" else []
    extra_pthread = ["-pthread"] if spec.get("pthread") else []
    t0 = time.monotonic()
    if lang in ("rain", "rain_pthread"):
        sp = src_path if src_path is not None else bdir / f"{name}.rain"
        if src_path is None:
            assert src_text is not None
            sp.write_text(src_text, encoding="utf-8")
        run_checked(
            [*rain_cli(), "build", "--release", "--cpu", isa, str(sp), "-o", str(exe)], env
        )
    elif lang == "c17":
        sp = bdir / f"{name}.c"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        cc = tools["c17"]
        assert cc is not None
        run_checked([cc, "-std=c17", "-O3", *extra_c_flags, *extra_pthread, str(sp), "-o", str(exe)], env)
    elif lang == "cpp20":
        sp = bdir / f"{name}.cpp"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        cxx = tools["cpp20"]
        assert cxx is not None
        run_checked([cxx, "-std=c++20", "-O3", *extra_c_flags, *extra_pthread, str(sp), "-o", str(exe)], env)
    elif lang == "rust":
        sp = bdir / f"{name}.rs"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        rustc = tools["rust"]
        assert rustc is not None
        rflags = ["-C", "opt-level=3"]
        if isa == "v3":
            rflags.extend(["-C", "target-cpu=x86-64-v3"])
        run_checked([rustc, *rflags, str(sp), "-o", str(exe)], env)
    elif lang in ("zig", "zig_safe"):
        sp = bdir / f"{name}.zig"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        zig = tools["zig"]
        assert zig is not None
        opt = "-OReleaseSafe" if lang == "zig_safe" else "-OReleaseFast"
        mcpu = "-mcpu=x86_64_v3" if isa == "v3" else "-mcpu=x86_64"
        run_checked([zig, "build-exe", opt, mcpu, str(sp), f"-femit-bin={exe}"], env, cwd=bdir)
    elif lang == "go":
        sp = bdir / "main.go"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        (bdir / "go.mod").write_text("module bench\n\ngo 1.22\n", encoding="utf-8")
        gobin = tools["go"]
        assert gobin is not None
        genv = dict(env, GOAMD64="v3" if isa == "v3" else "v1")
        run_checked([gobin, "build", "-ldflags=-s -w", "-o", str(exe), "."], genv, cwd=bdir)
    elif lang in ("blood", "blood_poll", "blood_pool"):
        assert src_text is not None
        ns = spec["ns"]
        (bdir / "package.blood").write_text(
            f'Package {{ name: "{name}_{lang}", entry: "{ns}.main" }}\n', encoding="utf-8"
        )
        (bdir / "main.blood").write_text(src_text, encoding="utf-8")
        blood = tools["blood"]
        assert blood is not None
        benv = dict(env, BLOOD_CC=env.get("RAIN_CC", "clang"))
        if isa == "generic":
            benv["BLOOD_CPU"] = "generic"
        else:
            benv.pop("BLOOD_CPU", None)
        db_dir = bdir / f".blood_db_{isa}"
        run_checked([blood, "--db", str(db_dir), "build", "-o", str(exe)], benv, cwd=bdir)
    else:
        raise ValueError(lang)
    build_ms = round((time.monotonic() - t0) * 1000.0, 1)
    if lang != "go":
        strip_binary(exe, strip_bin, env)
    size_kib = round(exe.stat().st_size / 1024.0, 1)
    return exe, build_ms, size_kib


def tool_available(
    lang: str, tools: Dict[str, Optional[str]], allow_cargo: bool, allow_blood: bool
) -> bool:
    if lang == "rain_pthread":
        return tools.get("rain") is not None
    if lang == "zig_safe":
        return tools.get("zig") is not None
    if lang in ("rust_serde", "rust_tokio"):
        return allow_cargo and tools.get("cargo") is not None
    if lang in ("blood", "blood_poll", "blood_pool"):
        return allow_blood and tools.get("blood") is not None
    return tools.get(lang) is not None


def run_benchmark(
    name: str,
    specs: Dict[str, Dict[str, Any]],
    args: List[str],
    runs: int,
    tmp: pathlib.Path,
    env: Dict[str, str],
    tools: Dict[str, Optional[str]],
    helper: pathlib.Path,
    isa: str,
    allow_cargo: bool,
    allow_blood: bool,
    want_checksum: Optional[int] = None,
) -> Dict[str, Any]:
    active = [
        lg
        for lg in LANG_ORDER
        if lg in specs and tool_available(lg, tools, allow_cargo, allow_blood)
    ]
    built: Dict[str, Tuple[pathlib.Path, float, float]] = {}
    for lg in active:
        built[lg] = build_target(lg, name, specs[lg], tmp, env, tools, isa)

    times: Dict[str, List[float]] = {lg: [] for lg in active}
    p50s: Dict[str, List[float]] = {lg: [] for lg in active}
    p99s: Dict[str, List[float]] = {lg: [] for lg in active}
    checksums: Dict[str, int] = {}
    rss_map: Dict[str, int] = {}
    failed_status: Dict[str, str] = {}
    runnable: List[str] = []

    for lg in active:
        exe = built[lg][0]
        tout = int(specs[lg].get("timeout", 60))
        try:
            _, rss_kib, _ = measure_rss(helper, [str(exe), *args], env, timeout=tout)
            rss_map[lg] = rss_kib
            runnable.append(lg)
        except subprocess.TimeoutExpired:
            failed_status[lg] = f"timeout_{tout}s"

    for r in range(runs):
        order = runnable[r % len(runnable) :] + runnable[: r % len(runnable)]
        if r % 2 == 1:
            order = list(reversed(order))
        for lg in order:
            if lg in failed_status:
                continue
            exe = built[lg][0]
            tout = int(specs[lg].get("timeout", 60))
            try:
                raw = run_checked([str(exe), *args], env, timeout=tout)
            except subprocess.TimeoutExpired:
                failed_status[lg] = f"timeout_{tout}s"
                continue
            lines = [ln.strip() for ln in raw.splitlines() if ln.strip()]
            dt = float(lines[0])
            csum = int(lines[1])
            if want_checksum is not None and csum != want_checksum:
                raise AssertionError(f"{name}/{lg}: checksum {csum} != {want_checksum}")
            if lg in checksums and checksums[lg] != csum:
                raise AssertionError(f"{name}/{lg}: non-deterministic checksum {csum}")
            checksums[lg] = csum
            times[lg].append(dt)
            if len(lines) >= 4:
                p50s[lg].append(float(lines[2]))
                p99s[lg].append(float(lines[3]))

    uniq = set(checksums.values())
    if len(uniq) != 1:
        raise AssertionError(f"{name}: cross-language checksum mismatch: {checksums}")
    csum_val = next(iter(uniq))
    rain_med = statistics.median(times["rain"])
    langs_out: Dict[str, Any] = {}
    for lg in active:
        if lg in failed_status:
            langs_out[lg] = {
                "status": failed_status[lg],
                "build_ms": built[lg][1],
                "binary_kib": built[lg][2],
            }
            continue
        sorted_t = sorted(times[lg])
        med = round(statistics.median(sorted_t), 2)
        q_lo = sorted_t[len(sorted_t) // 4]
        q_hi = sorted_t[(len(sorted_t) * 3) // 4]
        row: Dict[str, Any] = {
            "status": "ok",
            "median_ms": med,
            "min_ms": round(sorted_t[0], 2),
            "iqr_ms": round(q_hi - q_lo, 2),
            "raw_ms": [round(x, 2) for x in times[lg]],
            "build_ms": built[lg][1],
            "binary_kib": built[lg][2],
            "peak_rss_kib": rss_map[lg],
            "ratio_rain_vs_lang": round(rain_med / max(med, 0.05), 2),
        }
        if p50s[lg]:
            row["p50_ms"] = round(statistics.median(p50s[lg]), 2)
            row["p99_ms"] = round(statistics.median(p99s[lg]), 2)
        langs_out[lg] = row
    return {"name": name, "runs": runs, "checksum": csum_val, "languages": langs_out}


def detect_cpu() -> str:
    cpuinfo = pathlib.Path("/proc/cpuinfo")
    if cpuinfo.exists():
        for ln in cpuinfo.read_text(encoding="utf-8", errors="ignore").splitlines():
            if ln.startswith("model name"):
                return ln.split(":", 1)[1].strip()
    return platform.processor() or platform.machine()


def detect_os_release() -> str:
    p = pathlib.Path("/etc/os-release")
    if p.exists():
        for ln in p.read_text(encoding="utf-8", errors="ignore").splitlines():
            if ln.startswith("PRETTY_NAME="):
                return ln.split("=", 1)[1].strip().strip('"')
    return platform.platform()


def read_loadavg() -> str:
    la_path = pathlib.Path("/proc/loadavg")
    if la_path.exists():
        return " ".join(la_path.read_text(encoding="utf-8").split()[:3])
    return ""


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--only", type=str, default="")
    parser.add_argument("--isa", choices=("generic", "v3"), default="generic")
    parser.add_argument("--dx", action="store_true")
    parser.add_argument("--no-cargo", action="store_true")
    parser.add_argument("--no-blood", action="store_true")
    args = parser.parse_args()

    env = os.environ.copy()
    cc = env.get("RAIN_CC", "clang")
    cxx = env.get("RAIN_CXX", "clang++")
    if "BLOOD_HOME" not in env:
        default_bh = pathlib.Path("~/.blood").expanduser()
        if default_bh.is_dir():
            env["BLOOD_HOME"] = str(default_bh)
    tools: Dict[str, Optional[str]] = {
        "rain": str(RAIN_BIN if RAIN_BIN.is_file() else RAIN_PY),
        "c17": find_bin(cc),
        "cpp20": find_bin(cxx),
        "rust": find_bin("rustc", ("~/.cargo/bin/rustc",)),
        "cargo": find_bin("cargo", ("~/.cargo/bin/cargo",)),
        "zig": find_bin("zig", ("/usr/local/bin/zig", "/usr/local/zig/zig")),
        "go": find_bin("go", ("~/.local/share/mise/installs/go/*/bin/go", "/usr/local/go/bin/go")),
        "blood": find_bin("blood", ("~/.blood/bin/blood", "/tmp/blood-home/bin/blood")),
        "strip": find_bin("strip"),
    }
    sys.path.insert(0, str(REPO / "tools"))
    import rain

    versions = {
        "rain": f"rain {rain.RAIN_VERSION}",
        "c17": tool_version([tools["c17"], "--version"], env) if tools["c17"] else "missing",
        "cpp20": tool_version([tools["cpp20"], "--version"], env) if tools["cpp20"] else "missing",
        "rust": tool_version([tools["rust"], "--version"], env) if tools["rust"] else "missing",
        "cargo": tool_version([tools["cargo"], "--version"], env) if tools["cargo"] else "missing",
        "zig": tool_version([tools["zig"], "version"], env) if tools["zig"] else "missing",
        "go": tool_version([tools["go"], "version"], env) if tools["go"] else "missing",
        "blood": tool_version([tools["blood"], "--version"], env) if tools["blood"] else "missing",
    }

    loadavg_before = read_loadavg()

    tcp_500_specs = sync_src.make_tcp_fanout_specs(io_src)
    tcp_500_specs["blood_poll"] = {
        "src": blood_src.make_tcp_blood_poll(500, 100),
        "ns": "bench_tcp_poll",
    }
    tcp_500_specs["blood_pool"] = {
        "src": blood_src.make_tcp_blood_pool(500, 100),
        "ns": "bench_tcp_pool",
        "timeout": 15,
    }

    suite: List[Tuple[str, Dict[str, Dict[str, Any]], List[str], Optional[int]]] = [
        (
            "wuffs_bounds_100m",
            {
                "rain": {"src": core.WUFFS_RAIN},
                "c17": {"src": core.WUFFS_C},
                "cpp20": {"src": core.WUFFS_CPP},
                "rust": {"src": core.WUFFS_RS},
                "zig": {"src": core.WUFFS_ZIG},
                "zig_safe": {"src": core.WUFFS_ZIG},
                "go": {"src": core.WUFFS_GO},
                "blood": {"src": blood_src.WUFFS_BLOOD, "ns": "bench_bounds"},
            },
            ["100000000"],
            -5298199156239214167,
        ),
        (
            "sort_2m",
            {
                "rain": {"path": REPO / "examples/v07b_closure_spec.rain"},
                "c17": {"src": core.SORT_C},
                "cpp20": {"src": core.SORT_CPP},
                "rust": {"src": core.SORT_RS},
                "zig": {"src": core.SORT_ZIG},
                "go": {"src": core.SORT_GO},
                "blood": {"src": blood_src.SORT_BLOOD, "ns": "bench_sort"},
            },
            ["2000000"],
            None,
        ),
        (
            "hashmap_churn_200k",
            {
                "rain": {"src": core.HASHMAP_RAIN},
                "c17": {"src": core.HASHMAP_C},
                "cpp20": {"src": core.HASHMAP_CPP},
                "rust": {"src": core.HASHMAP_RS},
                "zig": {"src": core.HASHMAP_ZIG},
                "go": {"src": core.HASHMAP_GO},
                "blood": {"src": blood_src.HASHMAP_BLOOD, "ns": "bench_hashmap"},
            },
            [],
            3777780,
        ),
        (
            "http_parse_200k",
            {
                "rain": {"src": io_src.HTTP_PARSE_RAIN},
                "c17": {"src": io_src.HTTP_PARSE_C},
                "cpp20": {"src": io_src.HTTP_PARSE_CPP},
                "rust": {"src": io_src.HTTP_PARSE_RS},
                "zig": {"src": io_src.HTTP_PARSE_ZIG},
                "go": {"src": io_src.HTTP_PARSE_GO},
                "blood": {"src": blood_src.HTTP_PARSE_BLOOD, "ns": "bench_http"},
            },
            ["200000"],
            -6231256208927589821,
        ),
        (
            "json_roundtrip_100k",
            {
                "rain": {"src": io_src.JSON_RAIN},
                "rust_serde": {"src": io_src.JSON_RS_SERDE, "toml": io_src.JSON_RS_SERDE_TOML},
                "zig": {"src": io_src.JSON_ZIG},
                "go": {"src": io_src.JSON_GO},
                "blood": {"src": blood_src.JSON_BLOOD, "ns": "bench_json"},
            },
            [],
            None,
        ),
        (
            "mutex_storm_64t",
            {
                "rain": {"src": sync_src.MUTEX_RAIN_EVENTED},
                "rain_pthread": {"src": sync_src.MUTEX_RAIN_PTHREAD},
                "c17": {"src": sync_src.MUTEX_C, "pthread": True},
                "cpp20": {"src": sync_src.MUTEX_CPP, "pthread": True},
                "rust": {"src": sync_src.MUTEX_RS},
                "zig": {"src": sync_src.MUTEX_ZIG},
                "go": {"src": sync_src.MUTEX_GO},
                "blood": {"src": blood_src.MUTEX_BLOOD, "ns": "bench_mutex"},
            },
            [],
            None,
        ),
        (
            "tcp_conc_echo_50k",
            {
                "rain": {"src": io_src.TCP_RAIN},
                "c17": {"src": io_src.TCP_C_EPOLL},
                "cpp20": {"src": io_src.TCP_CPP_EPOLL},
                "rust": {"src": io_src.TCP_RS_THREAD},
                "rust_tokio": {"src": io_src.TCP_RS_TOKIO, "toml": io_src.TCP_RS_TOKIO_TOML},
                "zig": {"src": io_src.TCP_ZIG_EPOLL},
                "go": {"src": io_src.TCP_GO},
                "blood_poll": {"src": blood_src.make_tcp_blood_poll(100, 500), "ns": "bench_tcp_poll"},
                "blood_pool": {
                    "src": blood_src.make_tcp_blood_pool(100, 500),
                    "ns": "bench_tcp_pool",
                    "timeout": 15,
                },
            },
            [],
            800000,
        ),
        (
            "tcp_fanout_500c",
            tcp_500_specs,
            [],
            800000,
        ),
    ]

    wanted = {s.strip() for s in args.only.split(",") if s.strip()}
    if wanted:
        suite = [item for item in suite if item[0] in wanted]

    with tempfile.TemporaryDirectory(prefix="rain-compare-") as td:
        tmp = pathlib.Path(td)
        if "RAIN_CACHE_DIR" not in env:
            env["RAIN_CACHE_DIR"] = str(tmp / "cache")
        rain.ensure_rainc(pathlib.Path(env["RAIN_CACHE_DIR"]), sanitize=False)
        if tools["zig"]:
            zw = tmp / "zig_warm.zig"
            zbin = tmp / "zig_warm_bin"
            zw.write_text(core.ZIG_WARM_SRC, encoding="utf-8")
            mcpu = "-mcpu=x86_64_v3" if args.isa == "v3" else "-mcpu=x86_64"
            run_checked(
                [tools["zig"], "build-exe", "-OReleaseFast", mcpu, str(zw), f"-femit-bin={zbin}"],
                env,
                cwd=tmp,
            )
        if not args.no_blood and tools["blood"]:
            bw = tmp / "blood_warm"
            bw.mkdir()
            (bw / "package.blood").write_text(
                'Package { name: "warm", entry: "bench_hello.main" }\n', encoding="utf-8"
            )
            (bw / "main.blood").write_text(blood_src.BLOOD_HELLO, encoding="utf-8")
            benv = dict(env, BLOOD_CC=cc)
            if args.isa == "generic":
                benv["BLOOD_CPU"] = "generic"
            else:
                benv.pop("BLOOD_CPU", None)
            run_checked(
                [tools["blood"], "--db", str(bw / ".db"), "build", "-o", str(bw / "out")],
                benv,
                cwd=bw,
            )

        if args.dx:
            dx_results = dx_mod.run_dx_suite(
                args.runs,
                tmp,
                env,
                tools,
                rain_cli(),
                io_src,
                blood_src,
                allow_cargo=not args.no_cargo,
                allow_blood=not args.no_blood,
            )
            payload = {
                "mode": "dx",
                "platform": f"{platform.system().lower()}-{platform.machine().lower()}",
                "os": detect_os_release(),
                "kernel": platform.release(),
                "cpu": detect_cpu(),
                "cpus": os.cpu_count() or 1,
                "loadavg_before": loadavg_before,
                "loadavg_after": read_loadavg(),
                "versions": versions,
                "runs": args.runs,
                "dx": dx_results,
            }
            if args.json:
                print(json.dumps(payload, indent=2))
            else:
                print(json.dumps(payload, indent=2))
            return 0

        m_src = tmp / "measure_exec.c"
        helper = tmp / "measure_exec"
        m_src.write_text(core.MEASURE_C_SRC, encoding="utf-8")
        assert tools["c17"] is not None
        run_checked([tools["c17"], "-std=c17", "-O2", str(m_src), "-o", str(helper)], env)

        results = []
        for name, specs, bargs, want_cs in suite:
            results.append(
                run_benchmark(
                    name,
                    specs,
                    bargs,
                    args.runs,
                    tmp,
                    env,
                    tools,
                    helper,
                    isa=args.isa,
                    allow_cargo=not args.no_cargo,
                    allow_blood=not args.no_blood,
                    want_checksum=want_cs,
                )
            )

    payload = {
        "mode": "runtime",
        "isa": args.isa,
        "flags": isa_flags_summary(args.isa),
        "platform": f"{platform.system().lower()}-{platform.machine().lower()}",
        "os": detect_os_release(),
        "kernel": platform.release(),
        "cpu": detect_cpu(),
        "cpus": os.cpu_count() or 1,
        "loadavg_before": loadavg_before,
        "loadavg_after": read_loadavg(),
        "versions": versions,
        "runs": args.runs,
        "benchmarks": results,
    }
    if args.json:
        print(json.dumps(payload, indent=2))
    else:
        print(
            f"Rain vs C17 vs C++20 vs Rust vs Zig vs Go vs Blood "
            f"[{args.isa}] ({payload['platform']}, {payload['cpu']}, {payload['cpus']} vCPU, "
            f"{args.runs}-run median)"
        )
        for b in results:
            print(f"\n[{b['name']}] checksum={b['checksum']}")
            for lg, row in b["languages"].items():
                if row.get("status") != "ok":
                    print(
                        f"  {lg:12s}: {row.get('status')} | "
                        f"bin={row['binary_kib']:6.1f} KiB | build={row['build_ms']:7.1f} ms"
                    )
                    continue
                tail = ""
                if "p50_ms" in row:
                    tail = f" | p50={row['p50_ms']:5.1f}ms p99={row['p99_ms']:5.1f}ms"
                print(
                    f"  {lg:12s}: {row['median_ms']:7.2f} ms (min={row['min_ms']:6.2f}, iqr={row['iqr_ms']:5.2f}) | "
                    f"RSS={row['peak_rss_kib']:6d} KiB | "
                    f"bin={row['binary_kib']:6.1f} KiB | "
                    f"build={row['build_ms']:7.1f} ms{tail}"
                )
    return 0


if __name__ == "__main__":
    sys.exit(main())
