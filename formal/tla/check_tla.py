import os
import pathlib
import shutil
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


def check_model(jar: pathlib.Path, model: str, properties: str) -> int:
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
        for file in (cfg, spec):
            shutil.copyfile(ROOT / file, pathlib.Path(scratch) / file)
        res = subprocess.run(cmd, cwd=scratch, text=True, capture_output=True)
    if res.returncode != 0 or "No error has been found." not in res.stdout:
        sys.stderr.write(res.stdout + "\n" + res.stderr)
        return 1
    distinct = ""
    for line in res.stdout.splitlines():
        if "distinct states found" in line:
            distinct = line.strip()
    print(f"PASS [TLA+ TLC] {model} verified ({properties}, liveness)\n{distinct}")
    return 0


def main() -> int:
    jar = resolve_jar().resolve()
    if not jar.is_file():
        print(f"FAIL [TLA+ TLC] missing {jar}", file=sys.stderr)
        return 1
    cown = check_model(jar, "RainCownRuntime", "lock order, version waits, balance conservation")
    fiber = check_model(jar, "RainFiberScheduler", "worker dispatch, wakeups, scope join")
    return cown | fiber


if __name__ == "__main__":
    sys.exit(main())
