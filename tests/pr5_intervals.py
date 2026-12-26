import json
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import _rain_test_util as rain


PRELUDE = """module Checks
fn invoke(cb: fn() -> Unit) -> Unit { cb() }
fn update(n: inout Int) -> Unit { n = 9 }
"""


def cases():
    for loop in (False, True):
        for name, bind, call in [
            ("local", "let cb = || { n = 9 }", "cb()"),
            ("argument", "let cb = || { n = 9 }", "invoke(cb)"),
            ("alias", "let cb = || { n = 9 }\nlet copy = cb", "invoke(copy)"),
            ("transitive", "let cb = || { n = 9 }\nlet outer = || { cb() }", "invoke(outer)"),
            ("fn-ref-inout", "let cb = update", "cb(n)"),
            ("literal-inout", "let cb = |v: inout Int| { v = 9 }", "cb(n)"),
            ("parameter-inout", "", "write(n)"),
        ]:
            action = f"for i in 0 .. 3 {{ {call} }}" if loop else call
            for result, diagnostic in [("n + 1", "R503"), ("(n & 15) + 1", None)]:
                yield f"{name}-{loop}-{result}", f"""
fn inspect(write: fn(inout Int) -> Unit) -> Int {{
    var n = 1
    {bind}
    {action}
    return {result}
}}
""", diagnostic
    for arg in ("", "read "):
        yield f"read-argument-{arg}", f"""
fn inspect(cb: fn(read Int) -> Unit) -> Int {{
    var n = 1
    for i in 0 .. 3 {{ cb({arg}n) }}
    return n + 1
}}
""", None
    for nested in (False, True):
        bind = "let cb = || { n = 9 }"
        for result, diagnostic in [("n + 1", "R503"), ("other + 1", None)]:
            yield f"loop-local-{nested}-{result}", f"""
fn inspect() -> Int {{
    var n = 1
    var other = 7
    {'' if nested else bind}
    for i in 0 .. 3 {{
        {bind if nested else ''}
        invoke(cb)
    }}
    return {result}
}}
""", diagnostic
    yield "shadowed-capture", """
fn inspect() -> Int {
    var n = 1
    let cb = || { n = 9 }
    if true {
        let n = 4
        invoke(cb)
        _ = n + 1
    }
    return n + 1
}
""", "R503"
    yield "unrelated-bounds", """
fn inspect(xs: read Bytes) -> Int {
    var n = 1
    let cb = || { n = 9 }
    for i in 0 .. bytes_len(read xs) {
        invoke(cb)
        _ = xs[i]
    }
    return n
}
""", None
    for guarded in (False, True):
        yield f"recheck-index-{guarded}", f"""
fn inspect(xs: read Bytes) -> Int {{
    var n = 0
    if n < bytes_len(read xs) {{
        let cb = || {{ n = 0 }}
        invoke(cb)
        {'if n >= 0 and n < bytes_len(read xs) { return xs[n] }' if guarded else 'return xs[n]'}
    }}
    return 0
}}
""", None if guarded else "R504"


def run(*args):
    return subprocess.run(args, text=True, capture_output=True, timeout=90,
                          env=dict(os.environ, UBSAN_OPTIONS="halt_on_error=1"))


def debug_lines(compiler, root):
    source, origin = root / "checks.rain", root / "origin.rain"
    iface, output = root / "origin.raini", root / "checks.c"
    origin.write_text("""module Origin
pub fn identity[T](x: T) -> T {
    let cb = || -> Int {
        return 37
    }
    _ = cb()
    return x
}
""")
    source.write_text("""module Checks
import Origin
test "imported generic" {
    let cb = || -> Int {
        return 12
    }
    expect_eq(Origin.identity(cb()), 12)
}
""")
    for args in [("iface", "--emit-lines", origin, "-o", iface),
                 ("emit-c", "--emit-lines", "--mode", "test", "-I", iface, source, "-o", output)]:
        proc = run(compiler, *args)
        assert proc.returncode == 0, (args, proc.stderr, proc.stdout)
    helpers = re.findall(r"static [^\n]+ rain_clos_\d+\([^\n]+\) \{.*?\n\}", output.read_text(),
                         re.DOTALL)
    for path, value in [(origin, 37), (source, 12)]:
        line = path.read_text().splitlines().index(f"        return {value}") + 1
        assert any(f'#line {line} "{path}"\n' in helper for helper in helpers), (path, helpers)


def nested_branch_yield_rewind(compiler, root):
    src = root / "nested_yield.rain"
    src.write_text("""module NestedYield

enum Tag { A(Int), B(Int), C }

fn pick(t: read Tag, flag: Bool, xs: read List(Int)) -> Int {
    var acc = 0
    var i = 0
    while i < list_len(read xs) {
        let v = if flag {
            let inner = match read t {
                Tag.A(n) => {
                    if n >= 0 and n < 100 {
                        yield n
                    } else {
                        yield 0
                    }
                }
                Tag.B(m) => {
                    if m >= 0 and m < 50 {
                        yield m
                    } else {
                        yield 1
                    }
                }
                Tag.C => {
                    yield 2
                }
            }
            yield inner
        } else {
            yield match read t {
                Tag.A(_) => { yield 3 }
                Tag.B(_) => { yield 4 }
                Tag.C => { yield 5 }
            }
        }
        acc +%= v +% xs[i]
        i += 1
    }
    return acc
}
""")
    proc = run(compiler, "check", "--json", src)
    assert proc.returncode == 0 and not proc.stderr, (proc.returncode, proc.stderr, proc.stdout)


def main():
    with TemporaryDirectory(prefix="rain-pr5-intervals-", dir="/tmp") as tmp:
        root = Path(tmp)
        cache = Path(os.environ.get("RAIN_CACHE_DIR", str(root)))
        compiler = sys.argv[1] if len(sys.argv) == 2 else rain.ensure_rainc(cache, sanitize=True)
        source = root / "checks.rain"
        count = 0
        for name, body, diagnostic in cases():
            source.write_text(PRELUDE + body)
            proc = run(compiler, "check", "--json", source)
            assert proc.returncode == int(diagnostic is not None) and not proc.stderr, (
                name, proc.returncode, proc.stderr, proc.stdout)
            diags = json.loads(proc.stdout)["diagnostics"]
            assert [d["code"] for d in diags] == ([diagnostic] if diagnostic else []), (name, diags)
            if diagnostic:
                statement = {"R503": "return n + 1", "R504": "return xs[n]"}[diagnostic]
                line = source.read_text().splitlines()[diags[0]["line"] - 1]
                assert line.strip() == statement, (name, diags, line)
            count += 1
        debug_lines(compiler, root)
        nested_branch_yield_rewind(compiler, root)
    print(f"Passed {count} callback interval checks, nested yield rewind, and closure source mapping.")


if __name__ == "__main__":
    main()
