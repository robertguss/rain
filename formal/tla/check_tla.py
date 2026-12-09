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
    jar: pathlib.Path, needle: str, replacement: str, label: str
) -> int:
    cfg_text = (ROOT / "RainFiberScheduler.cfg").read_text()
    spec_text = (ROOT / "RainFiberScheduler.tla").read_text()
    if spec_text.count(needle) != 1:
        sys.stderr.write(
            f"FAIL [TLA+ TLC] missing ablation site ({label}) in RainFiberScheduler.tla\n"
        )
        return 1
    broken = spec_text.replace(needle, replacement)
    res = run_tlc(jar, cfg_text, broken, "RainFiberScheduler")
    if res.returncode == 0 or "No error has been found." in res.stdout:
        sys.stderr.write(
            f"FAIL [TLA+ TLC] ablated RainFiberScheduler ({label}) was NOT caught!\n"
        )
        return 1
    print(f"PASS [TLA+ TLC] negative ablation caught {label}")
    return 0


def main() -> int:
    jar = resolve_jar().resolve()
    if not jar.is_file():
        print(f"FAIL [TLA+ TLC] missing {jar}", file=sys.stderr)
        return 1
    cown = check_model(
        jar, "RainCownRuntime", "lock order, version waits, balance conservation", 100
    )
    fiber = check_model(
        jar,
        "RainFiberScheduler",
        "targeted wakeups, work-stealing, split drain/recheck, scope join",
        1000,
    )
    ablate_recheck = check_ablation_case(
        jar,
        'THEN IF version # snapshot[f] THEN "ready" ELSE state[f]',
        "THEN state[f]",
        "dropped post-drain recheck",
    )
    ablate_steal = check_ablation_case(
        jar,
        "IF TotalQueued > 0 \\/ cownDirty[w] THEN",
        "IF cownDirty[w] THEN",
        "missed steal / lost submit wakeup",
    )
    return cown | fiber | ablate_recheck | ablate_steal


if __name__ == "__main__":
    sys.exit(main())
