import argparse
import json
import os
import pathlib
import platform
import statistics
import subprocess
import sys
import tempfile
import time
from typing import Any, Dict, List, Tuple

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"

WUFFS_RAIN_TMPL = """module BenchWuffs

fn sum_bytes(n: Int) -> Int {
    let data = str_slice("0123456789abcdef0123456789abcdef")
    let len = slice_len(data)
    var acc = 0
    var i = 0
    while i < n {
        let idx = i & 31
        if idx >= 0 and idx < len {
            acc = acc +% data[idx] *% ((i & 7) +% 1)
        }
        i = i +% 1
    }
    return acc
}

fn main() -> Int {
    print_int(sum_bytes(__ITERS__))
    return 0
}
"""

WUFFS_C_TMPL = """#include <stdint.h>
#include <stdio.h>

static int64_t sum_bytes(int64_t n) {
    const unsigned char data[32] = "0123456789abcdef0123456789abcdef";
    uint64_t acc = 0;
    for (int64_t i = 0; i < n; i++) {
        int64_t idx = i & 31;
        acc += (uint64_t)data[idx] * (uint64_t)((i & 7) + 1);
    }
    return (int64_t)acc;
}

int main(void) {
    printf("%lld\\n", (long long)sum_bytes(__ITERS__LL));
    return 0;
}
"""


def run_checked(cmd: List[str], env: Dict[str, str]) -> str:
    res = subprocess.run(cmd, cwd=REPO, env=env, text=True, capture_output=True, timeout=180)
    if res.returncode != 0:
        raise RuntimeError(f"command failed ({res.returncode}): {cmd}\n{res.stdout}\n{res.stderr}")
    return res.stdout


def spawn_measure(cmd: List[str], env: Dict[str, str]) -> Tuple[float, int, int]:
    devnull = os.open(os.devnull, os.O_RDWR)
    try:
        t0 = time.monotonic()
        pid = os.posix_spawn(
            cmd[0],
            cmd,
            env,
            file_actions=[
                (os.POSIX_SPAWN_DUP2, devnull, 1),
                (os.POSIX_SPAWN_DUP2, devnull, 2),
            ],
        )
        _, status, ru = os.wait4(pid, 0)
        dt_ms = (time.monotonic() - t0) * 1000.0
    finally:
        os.close(devnull)
    if not os.WIFEXITED(status) or os.WEXITSTATUS(status) != 0:
        raise RuntimeError(f"measured command failed ({status}): {cmd}")
    rss_kib = ru.ru_maxrss // 1024 if sys.platform == "darwin" else ru.ru_maxrss
    return dt_ms, int(rss_kib), int(ru.ru_minflt)


def bench_compiler(
    rainc: pathlib.Path,
    cache_dir: pathlib.Path,
    env: Dict[str, str],
    runs: int,
) -> List[Dict[str, Any]]:
    sys.path.insert(0, str(REPO / "tools"))
    import rain

    results: List[Dict[str, Any]] = []
    for label, rel in [
        ("compiler_check_fibonacci", "examples/fibonacci.rain"),
        ("compiler_check_edge_proxy", "examples/workloads/edge_proxy.rain"),
    ]:
        src = (REPO / rel).resolve()
        order, deps_map = rain.collect_module_order(src)
        pinned: set[str] = set()
        ifaces: Dict[pathlib.Path, pathlib.Path] = {}
        for mod in order:
            if mod != src:
                dep_list = [(ifaces[d], "") for d in deps_map[mod]]
                ipath, _ = rain.ensure_iface(rainc, cache_dir, mod, dep_list, pinned)
                ifaces[mod] = ipath
        cmd = [str(rainc), "check", "--json"]
        for d in deps_map[src]:
            cmd += ["-I", str(ifaces[d])]
        cmd.append(str(src))
        times: List[float] = []
        rss_vals: List[int] = []
        flt_vals: List[int] = []
        for _ in range(runs):
            dt_ms, rss_kib, minflt = spawn_measure(cmd, env)
            times.append(dt_ms)
            rss_vals.append(rss_kib)
            flt_vals.append(minflt)
        results.append({
            "name": label,
            "source": rel,
            "runs": runs,
            "median_ms": round(statistics.median(times), 2),
            "max_rss_kib": max(rss_vals),
            "median_minflt": int(statistics.median(flt_vals)),
        })
    return results


def bench_wuffs_vs_c(
    tmp: pathlib.Path, env: Dict[str, str], iters: int, runs: int
) -> Dict[str, Any]:
    rain_src = tmp / "wuffs_bench.rain"
    c_src = tmp / "wuffs_bench.c"
    rain_bin = tmp / "wuffs_rain"
    c_bin = tmp / "wuffs_c"
    rain_src.write_text(WUFFS_RAIN_TMPL.replace("__ITERS__", str(iters)), encoding="utf-8")
    c_src.write_text(WUFFS_C_TMPL.replace("__ITERS__", str(iters)), encoding="utf-8")
    run_checked(
        [sys.executable, "-B", str(RAIN), "build", "--release", str(rain_src), "-o", str(rain_bin)],
        env,
    )
    cc = os.environ.get("RAIN_CC", "clang")
    run_checked([cc, "-std=c17", "-O3", str(c_src), "-o", str(c_bin)], env)
    rain_times: List[float] = []
    c_times: List[float] = []
    rain_sum = ""
    c_sum = ""
    for idx in range(runs):
        pair = [("rain", rain_bin), ("c17", c_bin)]
        if idx % 2 == 1:
            pair.reverse()
        for tag, exe in pair:
            t0 = time.monotonic()
            out = run_checked([str(exe)], env).strip()
            dt = (time.monotonic() - t0) * 1000.0
            if tag == "rain":
                rain_times.append(dt)
                rain_sum = out
            else:
                c_times.append(dt)
                c_sum = out
    if rain_sum != c_sum or not rain_sum:
        raise AssertionError(f"checksum mismatch: rain={rain_sum!r} c17={c_sum!r}")
    r_med = statistics.median(rain_times)
    c_med = statistics.median(c_times)
    return {
        "name": "wuffs_bounds_checksum",
        "iters": iters,
        "runs": runs,
        "checksum": int(rain_sum),
        "rain_median_ms": round(r_med, 2),
        "c17_median_ms": round(c_med, 2),
        "ratio_vs_c17": round(r_med / max(c_med, 0.01), 2),
    }


def bench_runtime_cases(
    tmp: pathlib.Path, env: Dict[str, str], smoke: bool, runs: int
) -> List[Dict[str, Any]]:
    sort_n = "50000" if smoke else "500000"
    sort_want = None if smoke else 93217112692345238
    cases = [
        ("hashmap_churn", "tests/v09/hashmap.rain", [], 1777780),
        ("sort_by_closure", "examples/v07b_closure_spec.rain", [sort_n], sort_want),
    ]
    built: List[Tuple[str, str, pathlib.Path, List[str], int | None]] = []
    for name, rel, args, want in cases:
        exe = tmp / name
        run_checked(
            [sys.executable, "-B", str(RAIN), "build", "--release", rel, "-o", str(exe)],
            env,
        )
        built.append((name, rel, exe, args, want))
    timings: Dict[str, List[float]] = {name: [] for name, _, _, _, _ in built}
    checks: Dict[str, int] = {}
    for idx in range(runs):
        order = built if idx % 2 == 0 else list(reversed(built))
        for name, _, exe, args, want in order:
            out = run_checked([str(exe), *args], env).strip()
            elapsed_ms, checksum = map(int, out.split())
            if want is not None and checksum != want:
                raise AssertionError(f"{name}: checksum {checksum} != {want}")
            if name in checks and checks[name] != checksum:
                raise AssertionError(f"{name}: non-deterministic checksum {checksum}")
            checks[name] = checksum
            timings[name].append(float(elapsed_ms))
    return [
        {
            "name": name,
            "source": rel,
            "runs": runs,
            "median_ms": round(statistics.median(timings[name]), 2),
            "checksum": checks[name],
        }
        for name, rel, _, _, _ in built
    ]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--smoke", action="store_true")
    parser.add_argument("--include-edge", action="store_true")
    args = parser.parse_args()

    runs = 2 if args.smoke else 5
    wuffs_iters = 500_000 if args.smoke else 10_000_000
    env = os.environ.copy()
    with tempfile.TemporaryDirectory(prefix="rain-bench-") as td:
        tmp = pathlib.Path(td)
        cache_dir = pathlib.Path(env["RAIN_CACHE_DIR"]) if "RAIN_CACHE_DIR" in env else tmp / "c"
        env["RAIN_CACHE_DIR"] = str(cache_dir)
        sys.path.insert(0, str(REPO / "tools"))
        import rain

        rainc = rain.ensure_rainc(cache_dir, sanitize=False)
        compiler = bench_compiler(rainc, cache_dir, env, runs)
        wuffs = bench_wuffs_vs_c(tmp, env, wuffs_iters, runs)
        runtime = bench_runtime_cases(tmp, env, args.smoke, runs)
        edge: Dict[str, Any] | None = None
        if args.include_edge:
            out = run_checked(
                [sys.executable, "-B", "tests/pr7_edge.py", "--mode", "bench"], env
            )
            edge = json.loads(out.strip().splitlines()[-1])

    payload: Dict[str, Any] = {
        "rain_version": rain.RAIN_VERSION,
        "platform": f"{platform.system().lower()}-{platform.machine().lower()}",
        "cc": env.get("RAIN_CC", "clang"),
        "mode": "smoke" if args.smoke else "full",
        "compiler": compiler,
        "wuffs_vs_c17": wuffs,
        "runtime": runtime,
        "edge_proxy_tls": edge,
    }
    if args.json:
        print(json.dumps(payload, indent=2))
    else:
        print(f"Rain Benchmarks ({payload['rain_version']} on {payload['platform']})")
        print("| Benchmark | Median (ms) | Extra |")
        print("| --- | ---: | --- |")
        for row in compiler:
            print(
                f"| {row['name']} | {row['median_ms']} | "
                f"RSS={row['max_rss_kib']} KiB, minflt={row['median_minflt']} |"
            )
        print(
            f"| {wuffs['name']} (Rain) | {wuffs['rain_median_ms']} | "
            f"C17={wuffs['c17_median_ms']} ms ({wuffs['ratio_vs_c17']}x), "
            f"checksum={wuffs['checksum']} |"
        )
        for row in runtime:
            print(f"| {row['name']} | {row['median_ms']} | checksum={row['checksum']} |")
        if edge is not None:
            print(
                f"| edge_proxy_tls ({edge['connections']} conns) | "
                f"p50={edge['p50_ms']} / p99={edge['p99_ms']} | "
                f"{edge['connections_per_s']} conn/s, RSS={edge['sampled_peak_rss_kib']} KiB |"
            )
    return 0


if __name__ == "__main__":
    sys.exit(main())
