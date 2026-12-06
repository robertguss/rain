import pathlib
import shutil
import subprocess
import sys


ROOT = pathlib.Path(__file__).resolve().parent
JAR = pathlib.Path("/tmp/tla2tools.jar")
META = pathlib.Path("/tmp/rain-tla-meta")


def main() -> int:
    if not JAR.is_file():
        print(f"FAIL [TLA+ TLC] missing {JAR}", file=sys.stderr)
        return 1
    if META.exists():
        shutil.rmtree(META)
    META.mkdir(parents=True, exist_ok=True)
    cmd = [
        "java",
        "-XX:+UseParallelGC",
        "-cp",
        str(JAR),
        "tlc2.TLC",
        "-workers",
        "1",
        "-metadir",
        str(META),
        "-config",
        str(ROOT / "RainCownRuntime.cfg"),
        str(ROOT / "RainCownRuntime.tla"),
    ]
    res = subprocess.run(cmd, text=True, capture_output=True)
    shutil.rmtree(META, ignore_errors=True)
    if res.returncode != 0 or "No error has been found." not in res.stdout:
        sys.stderr.write(res.stdout + "\n" + res.stderr)
        return 1
    distinct = ""
    for line in res.stdout.splitlines():
        if "distinct states found" in line:
            distinct = line.strip()
    print(f"PASS [v0.2b-2 TLA+ TLC] RainCownRuntime verified (0 deadlocks, 0 lost wakeups, version wait-ticket, lock hierarchy, balance conservation, liveness; {distinct})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
