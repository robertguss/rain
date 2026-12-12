import itertools
import runpy
import subprocess

from pr9_contracts import ROOT, run_json
from stage1_fmt import compare_execution


LEAF = """module Leaf
pub const ANSWER: Int = 40
pub fn seed() -> Int { return ANSWER }
fn hidden() -> Int { return 7 }
test "dependency tests are separate" { expect(false) }
value struct Item { n: Int }
"""
LEFT = """module Left
import Leaf
fn local() -> Int { let v = Local { n: 1 } return v.n }
pub fn answer() -> Int { return Leaf.seed() +% local() }
value struct Local { n: Int }
"""
RIGHT = """module Right
import Leaf
fn local() -> Int { let v = Local { n: 2 } return v.n }
pub fn answer() -> Int { return ANSWER +% local() }
value struct Local { n: Int }
"""
ENTRY = """module Root
import Left
import Right
test "diamond" {
    expect(Left.answer() == 41)
    expect(Right.answer() == 42)
}
"""


def dependencies(paths):
    return [arg for path in paths for arg in ("--dep", path)]


def check_deep_chain(folder, stages, compiler):
    paths = [folder / f"unit{i}.rain" for i in range(128)]
    root = folder / "chain.rain"
    root.write_text("module Chain\nimport Unit0\nfn main() -> Int { return Unit0.run() }\n")
    for i, path in enumerate(paths[:-1]):
        path.write_text(f"module Unit{i}\nimport Unit{i+1}\npub fn run() -> Int {{ return Unit{i+1}.run() }}\n")
    paths[-1].write_text("module Unit127\npub fn run() -> Int { return 0 }\n")
    c = folder / "chain.c"
    binary = c.with_suffix("")
    generated = []
    for stage, order in zip(stages, (paths, reversed(paths))):
        subprocess.run([stage, "emit", *dependencies(order), root, c], check=True, timeout=30)
        generated.append(c.read_bytes())
    assert generated[0] == generated[1]
    subprocess.run([compiler, "-std=c17", "-O1", "-fsanitize=address,undefined", c, "-o", binary],
                   check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=10)
    paths[-1].write_text("module Unit127\nimport Unit1\n")
    for stage in stages:
        result = run_json(stage, "check", *dependencies(paths), root)
        assert result == dict(ok=False, code="R401", line=2, module="Unit127"), result
    print("PASS Stage-1/2 import chain with 128 dependencies and a cycle at the last edge")


def check_modules(td, cache, compiler, stages):
    folder = td / "modules"
    folder.mkdir()
    check_deep_chain(folder, stages, compiler)
    root, left, right, leaf = [folder / f"{name}.rain" for name in ("root", "left", "right", "leaf")]
    files = {root: ENTRY, left: LEFT, right: RIGHT, leaf: LEAF}
    for path, text in files.items():
        path.write_text(text)
    runtime = runpy.run_path(str(ROOT / "tools/rain.py"))["runtime_compile_args"](cache, sanitize=True)
    deps = [left, right, leaf]
    generated = compare_execution(folder, stages, compiler, runtime, root, dependencies(deps), [0])
    out = folder / "reordered.c"
    for stage in stages:
        for order in itertools.permutations(deps):
            subprocess.run([stage, "emit-tests", *dependencies(order), root, out], check=True, timeout=20)
            assert out.read_bytes() == generated, order
    cases = [
        (root, ENTRY, deps[:2], "Left", "R401", 2),
        (root, ENTRY, deps + [leaf], "Leaf", "R401", 1),
        (root, ENTRY.replace("import Right", "import Left"), deps, "Root", "R401", 3),
        (root, ENTRY.replace("import Right", ""), deps, "Right", "R401", 1),
        (leaf, "module Leaf\nimport Left\n", deps, "Leaf", "R401", 2),
        (leaf, "module Leaf\nimport Leaf\n", deps, "Leaf", "R401", 2),
        (leaf, "module Leaf\nimport Root\n", deps, "Leaf", "R401", 2),
        (left, LEFT.replace("Leaf.seed()", "Leaf.hidden()"), deps, "Left", "R402", 4),
        (root, ENTRY.replace("Left.answer()", "Leaf.seed()"), deps, "Root", "R401", 5),
        (root, ENTRY.replace("Left.answer()", "ANSWER"), deps, "Root", "R301", 5),
        (left, LEFT.replace("Leaf.seed()", "false"), deps, "Left", "R303", 4),
        (leaf, LEAF.replace("40", "@"), deps, "Leaf", "R001", 2),
        (leaf, LEAF.replace("pub const", "const"), deps, "Right", "R301", 4),
        (left, LEFT + "fn read_item(item: Item) -> Int { return item.n }\n", deps, "Left", "R307", 6),
    ]
    for path, text, paths, module, code, line in cases:
        path.write_text(text)
        for stage in stages:
            result = run_json(stage, "check", *dependencies(paths), root)
            assert result == dict(ok=False, module=module, code=code, line=line), (text, result)
        path.write_text(files[path])
    print("PASS Stage-1/2 diamond imports, all dependency orders and", len(cases), "module diagnostics")
