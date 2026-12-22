import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]


def cases():
    prefix = "value struct Octet { n: u8 }\nfn opaque() -> Int { return 7 }\n"
    for name, header in [
        ("while", "while flag"),
        ("range", "for i in 0 .. 4"),
        ("each", "for i in read xs"),
    ]:
        for value, code in [("opaque()", "R505"), ("7", None)]:
            yield f"{name}-break-{value}", prefix + f"""
fn inspect(flag: Bool, xs: read Bytes) -> Int {{
    var x = 0
    {header} {{
        if flag {{
            let local = {value}
            x = local
            break
        }}
        x = 11
        break
    }}
    return i64(Octet {{ n: u8(x) }}.n)
}}
""", code
        for value, code in [("opaque()", "R505"), ("7", None)]:
            yield f"{name}-continue-{value}", prefix + f"""
fn inspect(flag: Bool, xs: read Bytes) -> Int {{
    var x = opaque() & 255
    {header} {{
        if flag {{
            x = {value}
            continue
        }}
        break
    }}
    return i64(Octet {{ n: u8(x) }}.n)
}}
""", code
    yield "nested-exits", prefix + """
fn inspect(flag: Bool) -> Int {
    var x = 0
    for i in 0 .. 3 {
        for j in 0 .. 2 {
            if flag { x = opaque()
                      return x }
            break
        }
        x = 9
        break
    }
    return i64(Octet { n: u8(x) }.n)
}
""", None
    mutate = "fn unchanged(xs: inout List(Int)) -> Unit { _ = list_len(read xs) }\n"
    yield "mixed-match-exits", prefix + """
fn inspect(r: Result(Int, Int)) -> Int {
    var x = 0
    for i in 0 .. 3 {
        match r {
            ok(k) => { x = k & 255
                       break }
            err(_) => { return opaque() }
        }
    }
    return i64(Octet { n: u8(x) }.n)
}
""", None
    yield "inner-break-feeds-outer-exit", prefix + """
fn inspect() -> Int {
    var x = 0
    for i in 0 .. 3 {
        for j in 0 .. 2 {
            x = opaque()
            break
        }
        break
    }
    return i64(Octet { n: u8(x) }.n)
}
""", "R505"
    for direct in (True, False):
        upper = "list_len(read xs)" if direct else "n"
        for effect, code in [("", None), ("unchanged(inout xs)", "R504")]:
            yield f"range-bound-{direct}-{code}", mutate + f"""
fn visit(xs: inout List(Int)) -> Unit {{
    let n = list_len(read xs)
    for i in 0 .. {upper} {{
        _ = xs[i]
        {effect}
    }}
}}
""", code
    yield "new-guard", mutate + """
fn visit(xs: inout List(Int)) -> Unit {
    for i in 0 .. list_len(read xs) {
        unchanged(inout xs)
        if i < list_len(read xs) { _ = xs[i] }
    }
}
""", None
    yield "captured-length-independent-of-end-variable", """
fn visit(xs: read List(Int)) -> Unit {
    var n = list_len(read xs)
    for i in 0 .. n {
        n = 0
        _ = xs[i]
    }
}
""", None
    for jump in ["continue", "break"]:
        for consume, code in [("", "R201"), ("pool_free(take b)", None)]:
            yield f"outer-linear-{jump}-{code}", f"""
fn visit(flag: Bool) -> Result(Unit, Int) {{
    var b = try pool_new(Int, 1)
    pool_free(take b)
    for i in 0 .. 2 {{
        if flag {{
            b = try pool_new(Int, 1)
            {consume}
            {jump}
        }}
    }}
    return ok(())
}}
""", code
    yield "free-item-capture", """
fn visit(xs: read List(Int)) -> Unit {
    with cown c = 0 {
        for index, item in read xs {
            when (inout c) { c = item +% index }
        }
    }
}
""", None
    yield "iterator-still-borrowed", mutate + """
fn visit(xs: inout List(Int)) -> Unit {
    for item in read xs { unchanged(inout xs) }
}
""", "R104"
    yield "distinct-binders", """
fn visit(xs: read List(Int)) -> Unit {
    for item, item in read xs { _ = item }
}
""", "R305"
    for action, code in [("", None), ("sim_yield()", "R606")]:
        yield f"closer-{code}", f"""
fn file_release(b: take ByteBuf) -> Unit {{
    buf_free(take b)
    {action}
}}
fn local() -> Result(Unit, Int) {{
    with var b = try buf_new(1) {{ _ = buf_len(read b) }} close file_release(take b)
    return ok(())
}}
fn visit() -> Unit {{
    with cown c = 0 {{ when (inout c) {{ _ = local() }} }}
}}
""", code
    for operation, code in [("", None), ("scope { spawn [x] { _ = x } }", "R608")]:
        yield f"derived-{code}", f"""
value struct Base {{ a: Int }}
impl Eq for Base {{
    fn eq(a: read Base, b: read Base) -> Bool {{
        let x = a.a
        {operation}
        return x == b.a
    }}
}}
derive(Eq)
enum Wrapped {{ Empty, Item(Base) }}
derive(Eq)
struct Outer {{ wrapped: Wrapped }}
fn same(a: read Outer, b: read Outer) -> Bool {{ return Eq.eq(read a, read b) }}
fn visit(a: read Outer, b: read Outer) -> Bool {{
    let r = isolate {{ yield same(read a, read b) }}
    return unwrap_or(r, false)
}}
""", code


def main():
    with TemporaryDirectory(prefix="rain-pr4-loops-", dir="/tmp") as tmp:
        env = dict(os.environ, RAIN_CACHE_DIR=os.environ.get("RAIN_CACHE_DIR", tmp),
                   PYTHONDONTWRITEBYTECODE="1", UBSAN_OPTIONS="halt_on_error=1")
        checker = sys.argv[1:] or [sys.executable, str(ROOT / "tools" / "rain.py")]
        source = Path(tmp) / "checks.rain"
        count = 0
        for name, body, expected in cases():
            source.write_text("module Checks\n" + body)
            proc = subprocess.run([*checker, "check", "--json", str(source)], cwd=ROOT, env=env,
                                  text=True, capture_output=True, timeout=90)
            if proc.returncode not in (0, 1) or proc.stderr.strip():
                raise AssertionError(f"{name}: exit {proc.returncode}: {proc.stderr}")
            result = json.loads(proc.stdout)
            codes = {item["code"] for item in result["diagnostics"]}
            if codes != ({expected} if expected else set()) or bool(proc.returncode) != bool(codes):
                raise AssertionError(f"{name}: expected {expected}, got {result}")
            count += 1
        print(f"Passed {count} static checker regressions.")


if __name__ == "__main__":
    main()
