import argparse
import json
import os
import pathlib
import platform
import statistics
import subprocess
import sys
import tempfile
from typing import Any, Dict, List, Tuple

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"

MEASURE_C_SRC = """#define _DARWIN_C_SOURCE
#define _DEFAULT_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc < 2) { return 2; }
    int devnull = open("/dev/null", O_RDWR);
    if (devnull < 0) { return 3; }
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    pid_t pid = fork();
    if (pid < 0) { close(devnull); return 4; }
    if (pid == 0) {
        dup2(devnull, 1);
        dup2(devnull, 2);
        close(devnull);
        execv(argv[1], &argv[1]);
        _exit(127);
    }
    close(devnull);
    int status = 0;
    struct rusage ru;
    if (wait4(pid, &status, 0, &ru) < 0) { return 5; }
    clock_gettime(CLOCK_MONOTONIC, &t1);
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) { return 6; }
    double dt_ms = (double)(t1.tv_sec - t0.tv_sec) * 1000.0 +
                   (double)(t1.tv_nsec - t0.tv_nsec) / 1000000.0;
#ifdef __APPLE__
    long rss_kib = ru.ru_maxrss / 1024L;
#else
    long rss_kib = ru.ru_maxrss;
#endif
    printf("%.3f %ld %ld\\n", dt_ms, rss_kib, ru.ru_minflt);
    return 0;
}
"""

WUFFS_RAIN_SRC = """module BenchWuffs

fn parse_iters() -> Int with Env {
    match args_get(1) {
        ok(arg) => {
            match bytes_slice(read arg, 0, bytes_len(read arg)) {
                ok(sl) => {
                    return unwrap_or(slice_parse_int(sl), 0)
                }
                err(_) => {
                    return 0
                }
            }
        }
        err(_) => {
            return 0
        }
    }
}

fn sum_bytes(n: Int) -> Result(Int, Int) with Clock {
    with var buf = try buf_new(4096) {
        var seed = 2463534242
        for k in 0 .. 4096 {
            _ = k
            seed = (seed *% 1103515245) +% 12345
            _ = try buf_push_byte(inout buf, (seed >> 16) & 255)
        }
        let data = try buf_slice(read buf, 0, 4096)
        let len = slice_len(data)
        let t0 = clock_now_ms()
        var acc = 1469598103934665603
        var i = 0
        while i < n {
            let idx = (acc ^ i) & 4095
            if idx >= 0 and idx < len {
                acc = (acc *% 131) +% data[idx] +% 1
            }
            i = i +% 1
        }
        let dt = clock_now_ms() -% t0
        print_int(dt)
        return ok(acc)
    } close buf_free(take buf)
}

fn main() -> Int {
    var iters = 0
    handle Env with OsEnv {
        iters = parse_iters()
    }
    var acc = 0
    handle Clock with OsClock {
        acc = unwrap_or(sum_bytes(iters), 0)
    }
    print_int(acc)
    return 0
}
"""

WUFFS_C_SRC = """#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000LL + (int64_t)(ts.tv_nsec / 1000000L);
}

static int64_t sum_bytes(int64_t n, int64_t *out_ms) {
    uint8_t data[4096];
    int64_t seed = 2463534242LL;
    for (int i = 0; i < 4096; i++) {
        seed = (int64_t)((uint64_t)seed * 1103515245ull + 12345ull);
        data[i] = (uint8_t)((seed >> 16) & 255LL);
    }
    int64_t t0 = now_ms();
    uint64_t acc = 1469598103934665603ull;
    for (int64_t i = 0; i < n; i++) {
        uint64_t idx = (acc ^ (uint64_t)i) & 4095ull;
        acc = acc * 131ull + (uint64_t)data[idx] + 1ull;
    }
    *out_ms = now_ms() - t0;
    return (int64_t)acc;
}

int main(int argc, char **argv) {
    int64_t n = argc > 1 ? strtoll(argv[1], NULL, 10) : 0;
    int64_t dt = 0;
    int64_t acc = sum_bytes(n, &dt);
    printf("%lld\\n%lld\\n", (long long)dt, (long long)acc);
    return 0;
}
"""


def run_checked(cmd: List[str], env: Dict[str, str]) -> str:
    res = subprocess.run(cmd, cwd=REPO, env=env, text=True, capture_output=True, timeout=180)
    if res.returncode != 0:
        raise RuntimeError(f"command failed ({res.returncode}): {cmd}\n{res.stdout}\n{res.stderr}")
    return res.stdout


def build_measure_helper(tmp: pathlib.Path, env: Dict[str, str]) -> pathlib.Path:
    src = tmp / "measure_exec.c"
    exe = tmp / "measure_exec"
    src.write_text(MEASURE_C_SRC, encoding="utf-8")
    cc = env.get("RAIN_CC", "clang")
    run_checked([cc, "-std=c17", "-O2", str(src), "-o", str(exe)], env)
    return exe


def spawn_measure(
    helper: pathlib.Path, cmd: List[str], env: Dict[str, str]
) -> Tuple[float, int, int]:
    out = run_checked([str(helper), *cmd], env).strip()
    dt_s, rss_s, flt_s = out.split()
    return float(dt_s), int(rss_s), int(flt_s)


def bench_compiler(
    helper: pathlib.Path,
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
            dt_ms, rss_kib, minflt = spawn_measure(helper, cmd, env)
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
    rain_src.write_text(WUFFS_RAIN_SRC, encoding="utf-8")
    c_src.write_text(WUFFS_C_SRC, encoding="utf-8")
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
    iters_arg = str(iters)
    for idx in range(runs):
        pair = [("rain", rain_bin), ("c17", c_bin)]
        if idx % 2 == 1:
            pair.reverse()
        for tag, exe in pair:
            raw = run_checked([str(exe), iters_arg], env)
            lines = [ln.strip() for ln in raw.splitlines() if ln.strip()]
            dt = float(lines[0])
            csum = lines[1]
            if tag == "rain":
                rain_times.append(dt)
                rain_sum = csum
            else:
                c_times.append(dt)
                c_sum = csum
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
    wuffs_iters = 2_000_000 if args.smoke else 100_000_000
    env = os.environ.copy()
    with tempfile.TemporaryDirectory(prefix="rain-bench-") as td:
        tmp = pathlib.Path(td)
        cache_dir = pathlib.Path(env["RAIN_CACHE_DIR"]) if "RAIN_CACHE_DIR" in env else tmp / "c"
        env["RAIN_CACHE_DIR"] = str(cache_dir)
        sys.path.insert(0, str(REPO / "tools"))
        import rain

        helper = build_measure_helper(tmp, env)
        rainc = rain.ensure_rainc(cache_dir, sanitize=False)
        compiler = bench_compiler(helper, rainc, cache_dir, env, runs)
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
