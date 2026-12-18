import argparse
import json
import os
import pathlib
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from typing import Any, Dict, List, Optional, Tuple

sys.dont_write_bytecode = True

BENCH_DIR = pathlib.Path(__file__).resolve().parent
REPO = BENCH_DIR.parent
RAIN = REPO / "tools" / "rain.py"

sys.path.insert(0, str(BENCH_DIR))
import compare_langs_core as core
import compare_langs_io as io_src

LANG_ORDER = (
    "rain",
    "c17",
    "cpp20",
    "rust",
    "rust_serde",
    "rust_tokio",
    "zig",
    "zig_safe",
    "go",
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
    res = subprocess.run(
        cmd, cwd=cwd or REPO, env=env, text=True, capture_output=True, timeout=timeout
    )
    if res.returncode != 0:
        raise RuntimeError(f"command failed ({res.returncode}): {cmd}\n{res.stdout}\n{res.stderr}")
    return res.stdout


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
    helper: pathlib.Path, cmd: List[str], env: Dict[str, str]
) -> Tuple[float, int, int]:
    out = run_checked([str(helper), *cmd], env).strip()
    dt_s, rss_s, flt_s = out.split()
    return float(dt_s), int(rss_s), int(flt_s)


def build_cargo_target(
    name: str,
    lang: str,
    toml_text: str,
    rs_text: str,
    tmp: pathlib.Path,
    env: Dict[str, str],
    cargo_bin: str,
    strip_bin: Optional[str],
) -> Tuple[pathlib.Path, float, float]:
    cdir = tmp / f"{name}_{lang}"
    src_dir = cdir / "src"
    src_dir.mkdir(parents=True, exist_ok=True)
    (cdir / "Cargo.toml").write_text(toml_text, encoding="utf-8")
    (src_dir / "main.rs").write_text(rs_text, encoding="utf-8")
    run_checked([cargo_bin, "fetch"], env, cwd=cdir, timeout=300)
    t0 = time.monotonic()
    run_checked([cargo_bin, "build", "--release", "--offline"], env, cwd=cdir, timeout=300)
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
) -> Tuple[pathlib.Path, float, float]:
    strip_bin = tools.get("strip")
    if lang in ("rust_serde", "rust_tokio"):
        cargo_bin = tools["cargo"]
        assert cargo_bin is not None
        return build_cargo_target(
            name, lang, spec["toml"], spec["src"], tmp, env, cargo_bin, strip_bin
        )
    bdir = tmp / f"{name}_{lang}"
    bdir.mkdir(parents=True, exist_ok=True)
    exe = bdir / f"{name}_{lang}_bin"
    src_text = spec.get("src")
    src_path = spec.get("path")
    t0 = time.monotonic()
    if lang == "rain":
        sp = src_path if src_path is not None else bdir / f"{name}.rain"
        if src_path is None:
            assert src_text is not None
            sp.write_text(src_text, encoding="utf-8")
        run_checked(
            [sys.executable, "-B", str(RAIN), "build", "--release", str(sp), "-o", str(exe)], env
        )
    elif lang == "c17":
        sp = bdir / f"{name}.c"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        cc = tools["c17"]
        assert cc is not None
        run_checked([cc, "-std=c17", "-O3", str(sp), "-o", str(exe)], env)
    elif lang == "cpp20":
        sp = bdir / f"{name}.cpp"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        cxx = tools["cpp20"]
        assert cxx is not None
        run_checked([cxx, "-std=c++20", "-O3", str(sp), "-o", str(exe)], env)
    elif lang == "rust":
        sp = bdir / f"{name}.rs"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        rustc = tools["rust"]
        assert rustc is not None
        run_checked([rustc, "-C", "opt-level=3", str(sp), "-o", str(exe)], env)
    elif lang in ("zig", "zig_safe"):
        sp = bdir / f"{name}.zig"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        zig = tools["zig"]
        assert zig is not None
        opt = "-OReleaseSafe" if lang == "zig_safe" else "-OReleaseFast"
        run_checked([zig, "build-exe", opt, str(sp), f"-femit-bin={exe}"], env, cwd=bdir)
    elif lang == "go":
        sp = bdir / "main.go"
        assert src_text is not None
        sp.write_text(src_text, encoding="utf-8")
        (bdir / "go.mod").write_text("module bench\n\ngo 1.22\n", encoding="utf-8")
        gobin = tools["go"]
        assert gobin is not None
        run_checked([gobin, "build", "-ldflags=-s -w", "-o", str(exe), "."], env, cwd=bdir)
    else:
        raise ValueError(lang)
    build_ms = round((time.monotonic() - t0) * 1000.0, 1)
    if lang != "go":
        strip_binary(exe, strip_bin, env)
    size_kib = round(exe.stat().st_size / 1024.0, 1)
    return exe, build_ms, size_kib


def tool_available(lang: str, tools: Dict[str, Optional[str]], allow_cargo: bool) -> bool:
    if lang == "zig_safe":
        return tools.get("zig") is not None
    if lang in ("rust_serde", "rust_tokio"):
        return allow_cargo and tools.get("cargo") is not None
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
    allow_cargo: bool,
    want_checksum: Optional[int] = None,
) -> Dict[str, Any]:
    active = [lg for lg in LANG_ORDER if lg in specs and tool_available(lg, tools, allow_cargo)]
    built: Dict[str, Tuple[pathlib.Path, float, float]] = {}
    for lg in active:
        built[lg] = build_target(lg, name, specs[lg], tmp, env, tools)

    times: Dict[str, List[float]] = {lg: [] for lg in active}
    p50s: Dict[str, List[float]] = {lg: [] for lg in active}
    p99s: Dict[str, List[float]] = {lg: [] for lg in active}
    checksums: Dict[str, int] = {}
    rss_map: Dict[str, int] = {}
    for lg in active:
        exe = built[lg][0]
        _, rss_kib, _ = measure_rss(helper, [str(exe), *args], env)
        rss_map[lg] = rss_kib

    for r in range(runs):
        order = active[r % len(active) :] + active[: r % len(active)]
        for lg in order:
            exe = built[lg][0]
            raw = run_checked([str(exe), *args], env)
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
        med = round(statistics.median(times[lg]), 2)
        row: Dict[str, Any] = {
            "median_ms": med,
            "min_ms": round(min(times[lg]), 2),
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


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--only", type=str, default="")
    parser.add_argument("--no-cargo", action="store_true")
    args = parser.parse_args()

    env = os.environ.copy()
    cc = env.get("RAIN_CC", "clang")
    cxx = env.get("RAIN_CXX", "clang++")
    tools: Dict[str, Optional[str]] = {
        "rain": str(RAIN),
        "c17": find_bin(cc),
        "cpp20": find_bin(cxx),
        "rust": find_bin("rustc", ("~/.cargo/bin/rustc",)),
        "cargo": find_bin("cargo", ("~/.cargo/bin/cargo",)),
        "zig": find_bin("zig", ("/usr/local/bin/zig", "/usr/local/zig/zig")),
        "go": find_bin("go", ("~/.local/share/mise/installs/go/*/bin/go", "/usr/local/go/bin/go")),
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
            },
            ["100000000"],
            -5298199156239214167,
        ),
        (
            "sort_500k",
            {
                "rain": {"path": REPO / "examples/v07b_closure_spec.rain"},
                "c17": {"src": core.SORT_C},
                "cpp20": {"src": core.SORT_CPP},
                "rust": {"src": core.SORT_RS},
                "zig": {"src": core.SORT_ZIG},
                "go": {"src": core.SORT_GO},
            },
            ["500000"],
            93217112692345238,
        ),
        (
            "hashmap_churn_100k",
            {
                "rain": {"path": REPO / "tests/v09/hashmap.rain"},
                "c17": {"src": core.HASHMAP_C},
                "cpp20": {"src": core.HASHMAP_CPP},
                "rust": {"src": core.HASHMAP_RS},
                "zig": {"src": core.HASHMAP_ZIG},
                "go": {"src": core.HASHMAP_GO},
            },
            [],
            1777780,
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
            },
            ["200000"],
            None,
        ),
        (
            "json_roundtrip_20k",
            {
                "rain": {"src": io_src.JSON_RAIN},
                "rust_serde": {"src": io_src.JSON_RS_SERDE, "toml": io_src.JSON_RS_SERDE_TOML},
                "zig": {"src": io_src.JSON_ZIG},
                "go": {"src": io_src.JSON_GO},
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
            },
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
            run_checked(
                [tools["zig"], "build-exe", "-OReleaseFast", str(zw), f"-femit-bin={zbin}"],
                env,
                cwd=tmp,
            )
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
                    allow_cargo=not args.no_cargo,
                    want_checksum=want_cs,
                )
            )

    loadavg = ""
    la_path = pathlib.Path("/proc/loadavg")
    if la_path.exists():
        loadavg = " ".join(la_path.read_text(encoding="utf-8").split()[:3])

    payload = {
        "platform": f"{platform.system().lower()}-{platform.machine().lower()}",
        "cpu": detect_cpu(),
        "cpus": os.cpu_count() or 1,
        "loadavg": loadavg,
        "versions": versions,
        "runs": args.runs,
        "benchmarks": results,
    }
    if args.json:
        print(json.dumps(payload, indent=2))
    else:
        print(
            f"Rain vs C17 vs C++20 vs Rust vs Zig vs Go "
            f"({payload['platform']}, {payload['cpu']}, {payload['cpus']} vCPU, {args.runs}-run median)"
        )
        for b in results:
            print(f"\n[{b['name']}] checksum={b['checksum']}")
            for lg, row in b["languages"].items():
                tail = ""
                if "p50_ms" in row:
                    tail = f" | p50={row['p50_ms']:5.1f}ms p99={row['p99_ms']:5.1f}ms"
                print(
                    f"  {lg:10s}: {row['median_ms']:7.2f} ms | "
                    f"RSS={row['peak_rss_kib']:6d} KiB | "
                    f"bin={row['binary_kib']:6.1f} KiB | "
                    f"build={row['build_ms']:7.1f} ms{tail}"
                )
    return 0


if __name__ == "__main__":
    sys.exit(main())
