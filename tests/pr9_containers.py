import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

from pr9_contracts import CLI, ROOT, run_json


FIXTURES = ROOT / "tests/v09"


def run_values(path, mode):
    cmd = [*CLI, "run", mode, FIXTURES / path]
    result = subprocess.run(cmd, text=True, capture_output=True, timeout=120, cwd=ROOT)
    assert result.returncode == 0, (cmd, result.stderr, result.stdout[-300:])
    return iter(map(int, result.stdout.splitlines()))


def check_map(mode):
    values = run_values("map_probe.rain", mode)
    seed = 291
    expected = {}
    for i in range(30000):
        seed = (seed * 1664525 + 1013904223) & 0xffffffff
        key, op = (seed >> 8) & 255, (seed >> 16) & 3
        if op < 2:
            item = int(key not in expected)
            expected[key] = i
        elif op == 2:
            item = expected.pop(key, -1)
        else:
            item = expected.get(key, -1)
        assert (item, len(expected)) == (next(values), next(values)), (mode, i, key, op)
    assert [expected.get(k, -1) for k in range(256)] == list(values)


def check_decimal(td):
    sys.path.insert(0, str(ROOT / "tests")); import _rain_test_util as _rtu; driver = vars(_rtu)
    cache = Path(os.environ["RAIN_CACHE_DIR"])
    binary = td / "decimal"
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True)
    subprocess.run([driver["find_cc"](), "-std=c17", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", "-O1", "-fsanitize=address,undefined",
                    "-pthread", *includes, FIXTURES / "decimal.c", archive,
                    "-lm", "-o", binary], check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=30)
    print("PASS Bytes and ByteBuf decimal formatting, signed limits and full buffers")


def check_hash_count(td):
    sys.path.insert(0, str(ROOT / "tests")); import _rain_test_util as _rtu; driver = vars(_rtu)
    cache = Path(os.environ["RAIN_CACHE_DIR"])
    compiler = driver["ensure_rainc"](cache)
    c = td / "count.c"
    binary = td / "count"
    subprocess.run([compiler, "emit-c", FIXTURES / "map_probe.rain", "-o", c],
                   cwd=ROOT, check=True, timeout=60)
    source = c.read_text()
    body = "int64_t rain_MapProbe___impl_Hash__Key__hash(const Rain_Key *x) {"
    assert source.count(body) == 1
    source = source.replace(body, "static unsigned hash_calls;\n" + body + "\n    hash_calls++;")
    assert source.count("int main(") == 1
    source = source.replace("int main(", "int probe_main(")
    c.write_text(source + """
int main(int argc, char **argv) {
    int rc = probe_main(argc, argv);
    fprintf(stderr, "%u\\n", hash_calls);
    return rc;
}
""")
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True)
    subprocess.run([driver["find_cc"](), "-std=c17", "-O1", "-fsanitize=address,undefined",
                    "-pthread", *includes, c, archive, "-lm", "-o", binary], check=True, timeout=60)
    run = subprocess.run([binary], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE,
                         check=True, text=True, timeout=30)
    expected = 256
    seed = 291
    for _ in range(30000):
        seed = (seed * 1664525 + 1013904223) & 0xffffffff
        expected += 3 if (seed >> 16) & 3 == 3 else 4
    assert int(run.stderr) == expected, (run.stderr, expected)
    print("PASS one hash per operation across growth,", expected, "calls")


def check_sort(mode):
    values = run_values("sort_probe.rain", mode)
    for shape in range(8):
        for n in [*range(100), 127, 128, 129, 257, 4096]:
            seed = 291
            xs = []
            for i in range(n):
                seed = (seed * 1664525 + 1013904223) & 65535
                xs.append([seed, 5, i, n - i, seed & 7, min(i, n - i),
                           seed & 1, int(i == n // 2)][shape])
            assert sorted(xs, key=lambda x: x ^ 21) == [next(values) for _ in xs], (mode, shape, n)
    assert next(values, None) is None


def check_large_sort(td):
    source = (ROOT / "examples/v07b_closure_spec.rain").read_text()
    loop = "for n in read numbers {"
    assert source.count(loop) == 1
    probe = td / "large.rain"
    probe.write_text(source.replace(loop, loop + "\n            print_int(n)"))
    binaries = []
    for mode in ("--release", "--sanitize"):
        binary = td / mode[2:]
        subprocess.run([*CLI, "build", mode, probe, "-o", binary], cwd=ROOT,
                       check=True, timeout=120)
        binaries.append(binary)
    for count in (500000, 1048576):
        seed = 123456789
        expected = []
        for _ in range(count):
            seed = (seed * 6364136223846793005 + 1442695040888963407) & ((1 << 64) - 1)
            expected.append(seed if seed < 1 << 63 else seed - (1 << 64))
        expected.sort(key=lambda x: x ^ 1431655765)
        for binary in binaries:
            with tempfile.TemporaryFile() as output:
                subprocess.run([binary, str(count)], stdout=output, check=True, timeout=60)
                output.seek(0)
                for i, want in enumerate(expected):
                    assert int(output.readline()) == want, (binary, count, i)
                assert len(output.readlines()) == 2
        print("PASS release and sanitized XOR sort, all", count, "signed values")


def check_borrowing(td):
    path = td / "loans.rain"
    cases = []
    for op in ['map_clear(inout m)', '_ = map_remove(inout m, "a")',
               '_ = map_put(inout m, "a", "b")', 'map_free(take m)']:
        cases.append(("R105" if op.startswith("map_free") else "R104", f"""
fn bad() -> Result(Int, Int) {{
    var m = try map_new(Bytes, Bytes, 8)
    let r = map_get_view(read m, str_slice("a"))
    {op}
    let x = slice_len(try r)
    map_free(take m)
    return ok(x)
}}
"""))
    cases.extend([
        ("R303", """fn bad[r, s](m: read[r] Map(Bytes, Bytes), k: Slice(s)) -> Result(Slice(s), Int) {
    return map_get_view(read m, k)
}
"""),
        ("R303", """fn bad(m: read Map(Int, Int)) -> Bool {
    return map_has_slice(read m, str_slice("x"))
}
"""),
        ("R303", """fn bad(m: read Set(Int)) -> Bool {
    return set_has_slice(read m, str_slice("x"))
}
"""),
        ("R303", """fn bad(m: read Map(Bytes, Int)) -> Unit {
    _ = map_get_view(read m, str_slice("x"))
}
"""),
        ("R303", """fn bad(m: read Map(Bytes, Int)) -> Unit {
    _ = map_get_slice(read m, "x")
}
"""),
        ("R309", """fn bad(m: read Map(Bytes, Int)) -> Unit {
    _ = map_has_slice(read m)
}
"""),
    ])
    for code, text in cases:
        path.write_text(text)
        result = run_json(*CLI, "check", "--json", path)
        assert code in [e["code"] for e in result["diagnostics"]], (text, result)


def main():
    with tempfile.TemporaryDirectory(prefix="rain-containers-") as td:
        os.environ.setdefault("RAIN_CACHE_DIR", str(Path(td) / "cache"))
        os.environ["RAIN_CHECK_LEAKS"] = "1"
        check_borrowing(Path(td))
        check_decimal(Path(td))
        check_hash_count(Path(td))
        check_large_sort(Path(td))
        oom = FIXTURES / "oom.rain"
        assert run_json(*CLI, "test", "--sanitize", "--json", oom)["ok"]
        sim = run_json(*CLI, "sim", "--sanitize", "--json", "--faults", "oom",
                       "--seeds", "200", "--rate", "20", oom)
        assert sim["ok"] and sim["passed"] == 200 and sim["faults_injected"] > 0, sim
        print("PASS growth and update with", sim["faults_injected"], "injected OOM faults")
        for mode in ("--release", "--sanitize"):
            result = run_json(*CLI, "test", mode, "--json", FIXTURES / "borrow.rain")
            assert result["ok"] and result["passed"] == 2, result
            check_map(mode)
            check_sort(mode)
            print("PASS", mode, "borrowed Map/Set, 30k mixed operations and 840 comparator sorts")


if __name__ == "__main__":
    main()
