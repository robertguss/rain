import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]
CLI = [sys.executable, "-B", str(ROOT / "tools" / "rain.py")]


def run_json(*args):
    r = subprocess.run(args, cwd=ROOT, text=True, capture_output=True, timeout=180)
    assert r.stdout, (args, r.stderr)
    data = json.loads(r.stdout)
    assert (r.returncode == 0) == data["ok"], (args, data, r.stderr)
    return data


def recovery(td):
    source = (ROOT / "examples/workloads/resp_db.rain").read_text()
    marker = "            var user = false"
    assert source.count(marker) == 1
    path = td / "resp_db.rain"
    for mutation, field in [
        ("", None),
        ("_ = try map_remove(inout kv, read k1)", "user"),
        ('_ = try map_put(inout kv, read k1, "wrong")', "user"),
        ('_ = try map_put(inout kv, read k2, "bob")', "deleted"),
        ('_ = try map_put(inout kv, read kbig, "BIG:1536:wrong")', "big"),
    ]:
        line = "            " + mutation + "\n" if mutation else ""
        path.write_text(source.replace(marker, line + marker))
        data = run_json(*CLI, "sim", "--seeds", "3", "--faults", "net,files,clock,oom,sched,crash",
                        "--rate", "0", "--json", "--sanitize", path)
        assert data["faults_injected"] == 0
        if not mutation:
            assert data["ok"] and data["passed"] == 3, data
        else:
            failure = data["first_failure"]
            assert not data["ok"] and not failure["deadlock"], data
            result = json.loads(failure["stdout"])
            check = f"expect(not acks.{field} or state.{field})"
            lines = [ln.strip() for ln in path.read_text().splitlines()]
            assert result["failed"] == 1 and result["tests"][0]["line"] == lines.index(check) + 1, result
    print("PASS RESP recovery controls for missing, incorrect, resurrected and corrupted values")


def repair_intent(td):
    path = td / "conversion.rain"
    broken = """module Conversion
value struct Packet { tag: u8 }
fn convert(v: Int) -> Result(Int, Int) {
    let packet = Packet { tag: v }
    return ok(packet.tag)
}
"""
    path.write_text(broken)
    errors = run_json(*CLI, "check", "--json", path)["diagnostics"]
    hint = next(d["fix_hint"] for d in errors if d["code"] == "R505")
    guard, mask = re.findall(r"'([^']+)'", hint)
    assert "reject" in hint and "truncation" in hint, hint
    policies = [
        broken.replace("    let packet", f"    {guard} {{ return err(1) }}\n    let packet"),
        broken.replace("tag: v", f"tag: {mask}"),
    ]
    for i, policy in enumerate(policies):
        for truncate in (False, True):
            checks = ['test "conversion contract" {']
            for v in (-1, 0, 1, 255, 256, 511):
                want = v & 255 if truncate or 0 <= v <= 255 else -1
                checks.append(f"    expect_eq(unwrap_or(convert({v}), -1), {want})")
            path.write_text(policy + "\n".join(checks) + "\n}\n")
            result = run_json(*CLI, "test", "--sanitize", "--json", path)
            assert result["ok"] == (i == int(truncate)) and len(result["tests"]) == 1, result
    print("PASS R505 hint-driven reject and truncate repairs, including swapped contracts")


def compare_arithmetic(td, *stages):
    path = td / "arithmetic.rain"
    valid = [
        "return x +% 2", "return x -% 2", "return x *% 2",
        "return x * 0", "return x + 0", "return x - 0",
        "if x >= -10 and x <= 10 { return x * -3 } return 0",
        "if x <= 1 { return x } return x - 2",
        "if x < 9223372036854775807 { return x + 1 } return 0",
        "var y = 1 if x < 0 { y = 12 } return y + 2",
        "var i = 0 while i < x { i = i + 1 } return i",
        "var i = 0 i += 2 i -= 3 return -i",
    ]
    invalid = [
        "return x + 2", "return x - 2", "return x * 2", "return -x",
        "return 9223372036854775807 + 1", "return x * -1",
        "var y = x y += 1 return y", "var y = x y -= 1 return y",
        "if x >= -10 and x <= 9223372036854775807 { return x * -3 } return 0",
        "var y = 1 if x < 0 { y = x } return y - 1",
        "var y = 0 while y <= x { y = y + 1 } return y",
        "var y = 0 while y < 3 { if x >= 0 { return x } y = y + 1 } return x + 1",
        "var y = 0 change(inout y) return y + 1",
        "var y = x if y < 2 and change(inout y) { return y + 1 } return 0",
    ]
    for body in valid + invalid:
        path.write_text("module T\nfn change(y: inout Int) -> Bool { y = 9223372036854775807 return true }\n"
                        f"fn f(x: Int) -> Int {{ {body} }}\nfn main() -> Int {{ return 0 }}\n")
        zero = run_json(*CLI, "check", "--json", path)
        assert zero["ok"] == (body in valid), (body, zero)
        if not zero["ok"]:
            assert any(d["code"] == "R503" and d["line"] == 3 for d in zero["diagnostics"]), zero
        for stage in stages:
            result = run_json(stage, "check", path)
            assert result["ok"] == zero["ok"], (body, stage, result, zero)
            if not result["ok"]:
                assert result["code"] == "R503" and result["line"] == 3, (body, result)
    arithmetic_output(td, stages)
    print("PASS signed arithmetic across", len(stages) + 1, "stages,", len(valid), "positive and", len(invalid), "negative cases")


def arithmetic_output(td, stages):
    path = td / "arithmetic.rain"
    path.write_text("""module T
fn bounded(x: Int) -> Int {
    if x >= -10 and x <= 10 {
        var y = x * -3
        y += 2
        y -= 1
        return -y
    }
    return x +% 1
}
fn main() -> Int {
    print_int(bounded(-10))
    print_int(bounded(10))
    print_int(bounded(9223372036854775807))
    print_int(9223372036854775807 *% 2)
    return 0
}
""")
    expected = ["-31", "29", "-9223372036854775808", "-2"]
    commands = [[*CLI, "run", "--sanitize", path]]
    for i, stage in enumerate(stages):
        source = td / f"arith{i}.c"
        binary = source.with_suffix("")
        subprocess.run([stage, "emit", path, source], cwd=ROOT, check=True, timeout=30)
        subprocess.run([os.environ.get("RAIN_CC", "clang"), "-std=c17", "-O1",
                        "-fsanitize=address,undefined", source, "-o", binary],
                       cwd=ROOT, check=True, timeout=60)
        commands.append([binary])
    for command in commands:
        output = subprocess.check_output(command, cwd=ROOT, text=True, timeout=60)
        assert output.splitlines() == expected, (command, output)
    print("PASS generated arithmetic, guarded signed and wrapping boundary outputs")


def library_frontend(stages):
    paths = sorted((ROOT / "std").glob("*.rain"))
    assert len(paths) >= 12
    gaps = []
    for path in paths:
        assert run_json(*CLI, "check", "--json", path)["ok"], path
        deps = []
        for name in re.findall(r"^import std\.([A-Za-z0-9_]+)$", path.read_text(), re.MULTILINE):
            deps.extend(("--dep", path.with_name(name.lower() + ".rain")))
        results = [run_json(stage, "check", *deps, path) for stage in stages]
        assert all(r == results[0] for r in results), (path, results)
        if not results[0]["ok"]:
            r = results[0]
            gaps.append(f"{path.stem} {r['code']} at {r['line']}")
    print("Stage-1 std frontend acceptance", len(paths) - len(gaps), "of", len(paths))
    if gaps:
        print("OPEN", ", ".join(gaps))
    return not gaps


def main():
    if sys.argv[1:]:
        if sys.argv[1] != "--require-std-check" or len(sys.argv) < 3:
            raise SystemExit("usage: pr9_contracts.py [--require-std-check COMPILER ...]")
        raise SystemExit(int(not library_frontend(sys.argv[2:])))
    with tempfile.TemporaryDirectory(prefix="rain-contracts-") as td:
        root = Path(td)
        os.environ.setdefault("RAIN_CACHE_DIR", str(root / "cache"))
        os.environ["RAIN_CHECK_LEAKS"] = "1"
        recovery(root)
        repair_intent(root)


if __name__ == "__main__":
    main()
