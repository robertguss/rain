import json
import os
from pathlib import Path
from tempfile import TemporaryDirectory

from _rain_test_util import run_rain


def check_imports(root, env):
    (root / "values.rain").write_text("module Values\npub fn n() -> Float64 { return 4.0 }\n")
    entry = root / "consumer.rain"
    source = (
        "module Consumer\n"
        "// import DoesNotExist\n"
        "import\nstd.Math\n"
        "import // local module\nValues\n"
        "fn main() -> Int {\n"
        '    _ = "import NeitherDoesThis"\n'
        "    _ = Math.clamp(Values.n(), 1.0, 3.0)\n"
        "    return 0\n"
        "}\n"
    )
    entry.write_text(source)
    disk = run_rain("check", "--json", entry, cwd=root, env=env)
    assert disk.returncode == 0 and json.loads(disk.stdout)["ok"], disk
    overlay = source.replace("std.Math", "std // package\n.\nMath")
    virtual = run_rain("check", "--json", "--stdin", "--virtual-path", entry,
                       cwd=root, env=env, input_text=overlay)
    assert virtual.returncode == 0 and json.loads(virtual.stdout)["ok"], virtual


def check_tests(root, env):
    src = root / "src"
    src.mkdir()
    (root / "rain.toml").write_text('[package]\nname = "discovery"\nsrc_dir = "src"\n')
    (src / "main.rain").write_text('module Main\ntest "passing" { expect(true) }\n')
    (src / "other.rain").write_text(
        "module Other\nfn main() -> Int { return 0 }\n"
        'test\n"spanning lines" { expect(false) }\n'
    )
    (src / "another.rain").write_text(
        'module Another\ntest // name follows\n\t"after comment" { expect(true) }\n'
    )
    (src / "literal.rain").write_text(
        'module Literal\n// test "ignored" { expect(false) }\n'
        'fn main() -> Int {\n    _ = "test \\"quoted\\" { expect(false) }"\n'
        '    _ = "test"\n    _ = \'"\'\n    return 0\n}\n'
    )
    for args in ([], ["src"]):
        result = run_rain("test", "--json", *args, cwd=root, env=env)
        assert result.returncode == 1, result
        data = json.loads(result.stdout)
        assert not data["ok"] and data["passed"] == 2 and data["failed"] == 1, data
        assert {m["module"] for m in data["modules"]} == {"Main", "Other", "Another"}, data
        assert [t["name"] for t in data["tests"] if not t["ok"]] == ["spanning lines"], data

    for name, mode, rc in (("other", "test", 1), ("another", "test", 0), ("literal", "bin", 0)):
        sim = run_rain("sim", "--json", "--seeds", "1", "--faults", "none",
                       src / f"{name}.rain", cwd=root, env=env)
        assert sim.returncode == rc, sim
        data = json.loads(sim.stdout)
        assert data["mode"] == mode and data["seeds_run"] == 1 and data["failed"] == rc, data


def main():
    with TemporaryDirectory(prefix="rain-pr39-discovery-") as tmp:
        root = Path(tmp).resolve()
        env = dict(os.environ, RAIN_CACHE_DIR=os.getenv("RAIN_CACHE_DIR", str(root / "cache")))
        check_imports(root, env)
        check_tests(root, env)
    print("PASS [PR39 multiline imports, project and directory tests, simulation entry mode]")


if __name__ == "__main__":
    main()
