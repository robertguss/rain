from concurrent.futures import ThreadPoolExecutor
import os
import pathlib
import re
import subprocess
import sys
import tempfile


ROOT = pathlib.Path(__file__).resolve().parent


def resolve_jar() -> pathlib.Path:
    env_jar = os.environ.get("TLA2TOOLS_JAR")
    if env_jar:
        return pathlib.Path(env_jar)
    cache_jar = pathlib.Path.home() / ".cache" / "rain" / "tla2tools.jar"
    if cache_jar.is_file():
        return cache_jar
    return pathlib.Path("/tmp/tla2tools.jar")


def run_tlc(
    jar: pathlib.Path, cfg_text: str, spec_text: str, model: str
) -> subprocess.CompletedProcess:
    cfg = f"{model}.cfg"
    spec = f"{model}.tla"
    cmd = [
        "java",
        "-Xmx256m",
        "-XX:+UseParallelGC",
        "-cp",
        str(jar),
        "tlc2.TLC",
        "-workers",
        "1",
        "-metadir",
        "states",
        "-config",
        cfg,
        spec,
    ]
    with tempfile.TemporaryDirectory(prefix="rain-tla-") as scratch:
        (pathlib.Path(scratch) / cfg).write_text(cfg_text)
        (pathlib.Path(scratch) / spec).write_text(spec_text)
        return subprocess.run(cmd, cwd=scratch, text=True, capture_output=True)


def check_model(jar: pathlib.Path, model: str, properties: str, min_states: int) -> int:
    cfg_text = (ROOT / f"{model}.cfg").read_text()
    spec_text = (ROOT / f"{model}.tla").read_text()
    res = run_tlc(jar, cfg_text, spec_text, model)
    combined = res.stdout + "\n" + res.stderr
    if res.returncode != 0 or "No error has been found." not in res.stdout:
        sys.stderr.write(combined)
        return 1
    if "Warning:" in combined:
        sys.stderr.write(f"FAIL [TLA+ TLC] {model} emitted warnings:\n{combined}")
        return 1
    distinct = ""
    found_n = 0
    for line in res.stdout.splitlines():
        if "distinct states found" in line:
            distinct = line.strip()
            m = re.search(r"(\d+)\s+distinct states found", line)
            if m:
                found_n = int(m.group(1))
    if found_n < min_states:
        sys.stderr.write(
            f"FAIL [TLA+ TLC] {model} explored only {found_n} < {min_states} states\n"
        )
        return 1
    print(f"PASS [TLA+ TLC] {model} verified ({properties}, liveness)\n{distinct}")
    return 0


def check_ablation_case(
    jar: pathlib.Path,
    model: str,
    replacements: list[tuple[str, str]],
    label: str,
    expect_token: str,
    cfg_drop: str | None = None,
) -> int:
    cfg_text = (ROOT / f"{model}.cfg").read_text()
    if cfg_drop is not None:
        cfg_text = cfg_text.replace(cfg_drop, "")
    spec_text = (ROOT / f"{model}.tla").read_text()
    broken = spec_text
    for needle, replacement in replacements:
        if broken.count(needle) != 1:
            sys.stderr.write(
                f"FAIL [TLA+ TLC] missing ablation site ({label}) in {model}.tla\n"
            )
            return 1
        broken = broken.replace(needle, replacement)
    res = run_tlc(jar, cfg_text, broken, model)
    if res.returncode == 0 or "No error has been found." in res.stdout:
        sys.stderr.write(
            f"FAIL [TLA+ TLC] ablated {model} ({label}) was NOT caught!\n"
        )
        return 1
    if expect_token not in (res.stdout + res.stderr):
        sys.stderr.write(
            f"FAIL [TLA+ TLC] ablated {model} ({label}) did not report {expect_token!r}\n"
            + res.stdout
            + res.stderr
        )
        return 1
    print(f"PASS [TLA+ TLC] negative ablation caught {label}")
    return 0


def main() -> int:
    jar = resolve_jar().resolve()
    if not jar.is_file():
        print(f"FAIL [TLA+ TLC] missing {jar}", file=sys.stderr)
        return 1
    tasks = [
        lambda: check_model(
            jar,
            "RainCownRuntime",
            "ABBA canonical lock sort, version waits, balance conservation",
            1000,
        ),
        lambda: check_ablation_case(
            jar,
            "RainCownRuntime",
            [
                (
                    "First(t) ==\n    IF Req1(t) <= Req2(t) THEN Req1(t)\n    ELSE Req2(t)",
                    "First(t) ==\n    Req1(t)",
                ),
                (
                    "Second(t) ==\n    IF Req1(t) <= Req2(t) THEN Req2(t)\n    ELSE Req1(t)",
                    "Second(t) ==\n    Req2(t)",
                ),
            ],
            "unsorted ABBA lock acquisition deadlock",
            cfg_drop="    CanonicalOrder\n",
            expect_token="Deadlock reached.",
        ),
        lambda: check_ablation_case(
            jar,
            "RainCownRuntime",
            [
                (
                    "version' = [version EXCEPT ![First(t)] = @ + 1, ![Second(t)] = @ + 1]",
                    "version' = version",
                ),
            ],
            "dropped cown version bump lost wakeup",
            expect_token="Deadlock reached.",
        ),
        lambda: check_model(
            jar,
            "RainFiberScheduler",
            "targeted wakeups, work-stealing, split drain/recheck, scope join",
            1000,
        ),
        lambda: check_ablation_case(
            jar,
            "RainFiberScheduler",
            [('THEN IF version # snapshot[f] THEN "ready" ELSE state[f]', "THEN state[f]")],
            "dropped post-drain recheck",
            expect_token="Invariant NoLostWake is violated.",
        ),
        lambda: check_ablation_case(
            jar,
            "RainFiberScheduler",
            [("IF TotalQueued > 0 \\/ cownDirty[w] THEN", "IF cownDirty[w] THEN")],
            "missed steal / lost submit wakeup",
            expect_token="Invariant NoLostWake is violated.",
        ),
    ]
    with ThreadPoolExecutor(max_workers=3) as pool:
        results = list(pool.map(lambda fn: fn(), tasks))
    rc = 0
    for code in results:
        rc |= code
    return rc


if __name__ == "__main__":
    sys.exit(main())
