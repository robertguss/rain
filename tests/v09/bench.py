from pathlib import Path
import statistics
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
CASES = [
    ("hashmap", "tests/v09/hashmap.rain", [], 1777780, 36),
    ("sort_by", "examples/v07b_closure_spec.rain", ["500000"], 93217112692345238, 12),
]


def main():
    with tempfile.TemporaryDirectory(prefix="rain-v09-bench-") as tmp:
        results = {}
        for name, path, _, _, _ in CASES:
            subprocess.run([str(pathlib.Path(__file__).resolve().parents[2] / "bin" / "rain"), "build", "--release",
                            path, "-o", Path(tmp) / name], cwd=ROOT, check=True, timeout=180)
            results[name] = []
        for i in range(5):
            for name, _, args, checksum, _ in CASES[::1 if i % 2 == 0 else -1]:
                out = subprocess.check_output([Path(tmp) / name, *args], text=True, timeout=30)
                elapsed, actual = map(int, out.split())
                if actual != checksum or elapsed < 0:
                    raise ValueError((name, elapsed, actual, checksum))
                results[name].append(elapsed)
        failed = False
        for name, _, _, checksum, target in CASES:
            median = statistics.median(results[name])
            print(name, results[name], "median", median, "ms, target <=", target,
                  "ms, checksum", checksum)
            failed |= median > target
        return int(failed)


if __name__ == "__main__":
    sys.exit(main())
