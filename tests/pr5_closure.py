import json
import os
import runpy
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
RUN = "fn run(f: fn() -> Int) -> Int { return f() }\n"


def cases():
    mutate = "let f = || -> Int { x = x +% 1\n return x }\n"
    for last, code in [
        ("let v = g()\n return v +% x", None),
        ("let snap = x\n return snap +% g()", "R107"),
    ]:
        yield "copy-" + str(code), "fn test_copy() -> Int { var x = 1\n" + mutate + (
            "let g = f\n" + last + "}\n"
        ), code
    yield "nested-loans", RUN + "fn visit() -> Int { return run(|| { var x = 1\n" + mutate + (
        "let snap = x\n return snap +% f() }) }"
    ), "R107"
    yield "closure-capturing-closure", "fn layered() -> Int { var x = 0\n" + mutate + (
        "let relay = || -> Int { return f() }\n let snap = x\n return snap +% relay() }"
    ), "R107"
    yield "view-owner", """
fn visit() -> Result(Int, Int) {
    with var b = try buf_new(16) {
        let s = try buf_slice(read b, 0, 0)
        let count = || -> Int { return slice_len(s) }
        buf_clear(inout b)
        return ok(count())
    } close buf_free(take b)
}
""", "R104"
    names = [f"v{i}" for i in range(12)]
    bindings = "\n".join(f"var {v} = 1" for v in names)
    reads = "\n".join("_ = " + v for v in names)
    yield "all-captures", f"""
fn many() -> Int {{
{bindings}
let f = || -> Int {{ {reads}
return 1 }}
v11 = 2
return f()
}}
""", "R104"
    defs = "fn consume(a: fn() -> Int, b: fn() -> Int, c: fn() -> Int, x: inout Int) -> Int"
    vars_ = "\n".join(f"var v{i} = 1" for i in range(33))
    args = ", ".join("|| { return " + " +% ".join(f"v{i}" for i in range(k, k+11)) + " }"
                     for k in [0, 11, 22])
    for tail, code in [("extra", None), ("v32", "R107")]:
        yield f"many-args-{tail}", f"""
{defs} {{ return a() +% b() +% c() +% x }}
fn many() -> Int {{ {vars_}
var extra = 2
return consume({args}, inout {tail}) }}
""", code
    yield "isolate-forward", RUN + """
fn visit(f: fn() -> Int) -> Result(Int, Int) {
    let out = isolate { yield run(f) }
    return out
}
""", "R608"
    yield "isolate-reference", RUN + """
fn launch() -> Int { let x = 0
    scope { spawn [x] { _ = x } }
    return 1 }
fn visit() -> Result(Int, Int) { let out = isolate { yield run(launch) }
    return out }
""", "R608"
    yield "spawn-call-boundary", """
fn visit(f: fn() -> Int) -> Unit {
    let n = 1
    scope { spawn [n] { _ = n
                       _ = f() } }
}
""", "R604"
    yield "spawn-capture-forward", RUN + """
fn visit() -> Int { var x = 2
    return run(|| { scope { spawn [var x] { x = x +% 1 } }
                    return 3 }) }
""", None
    yield "disjoint-fields", """
value struct Pair { left: Int, right: Int }
fn visit(f: fn(inout Int, inout Int) -> Unit, p: inout Pair) -> Unit {
    f(inout p.left, inout p.right)
}
""", None
    yield "compact-field", """
wire(be) struct Small { n: u8 }
fn visit[r](f: fn(inout u8) -> Unit, v: WireView(Small, r)) -> Unit { f(inout v.n) }
""", "R302"
    yield "nested-calls", """
fn visit(f: fn(read Int, Int) -> Unit, bump: fn(inout Int) -> Int) -> Unit {
    var x = 0
    f(read x, bump(x))
}
""", "R107"
    yield "scoped-cown", """
fn visit(f: fn(Cown(Int)) -> Cown(Int)) -> Unit {
    with cown x = 1 { _ = f(x) }
}
""", "R101"
    yield "cown-payload", "fn visit() -> Unit { let k = 1\n let f = || => k\n with cown x = f { _ = cown_id(x) } }", "R105"
    yield "closure-retry", """
fn visit() -> Unit { with cown x = 0 { when (read x) { let f = || { retry } } } }
""", "R607"
    yield "closure-try", """
fn visit() -> Result(Int, Int) {
    let out = isolate {
        let f = || -> Result(Int, Int) { let x = try add_checked(1, 2)
                                        return ok(x) }
        yield unwrap_or(f(), 0)
    }
    return out
}
""", None
    yield "arena-monotonicity", """
fn visit() -> Result(Int, Int) {
    with var a = try arena_new(Int, 3) {
        let h = try arena_push(inout a, 1)
        let remove = || { _ = arena_remove(inout a, h) }
        remove()
        return ok(0)
    } close arena_free(take a)
}
""", "R109"
    yield "hidden-scoped-output", """
fn visit(dst: inout Cown(Int)) -> Unit {
    let save = |x: Cown(Int)| { dst = x }
    with cown x = 0 { save(x) }
}
""", "R101"
    yield "local-scoped-read", """
fn visit() -> Unit {
    let identify = |x: Cown(Int)| -> Int { return cown_id(x) }
    with cown x = 1 { _ = identify(x) }
}
""", None
    yield "outer-callback-in-when", """
fn ignore(f: fn() -> Int) -> Unit { let copy = f }
fn visit(f: fn() -> Int) -> Unit { with cown x = 1 { when (read x) { ignore(f) } } }
""", "R601"
    for name, operation in [("inout", "change(a)"), ("capture", "let touch = || { a = b }\n touch()")]:
        yield "invalidate-" + name, f"""
fn visit(change: fn(inout Cown(Int)) -> Unit, a: inout Cown(Int), b: Cown(Int)) -> Unit {{
    if cown_id(a) != cown_id(b) {{
        {operation}
        when (inout a, read b) {{ a = b }}
    }}
}}
""", "R603"
    yield "arena-index-in-callback", """
fn visit() -> Result(Int, Int) {
    with var a = try arena_new(Int, 3) {
        let h = try arena_push(inout a, 1)
        let first = || -> Int { return a[h] }
        let n = first()
        _ = arena_remove(inout a, h)
        return ok(n)
    } close arena_free(take a)
}
""", "R109"
    yield "shadowed-owner", """
fn visit() -> Result(Int, Int) {
    with var b = try buf_new(8) {
        let s = try buf_slice(read b, 0, 0)
        with var b = try buf_new(4) {
            let copy = s
            let length = || -> Int { return slice_len(copy) }
            buf_clear(inout b)
            return ok(length())
        } close buf_free(take b)
    } close buf_free(take b)
}
""", None
    yield "scratch-reuse", RUN + "fn many() -> Unit {\n" + (
        "_ = run(|| { return 1 })\n" * 400 + "}"
    ), None


def check_interface(checker, tmp, env):
    iface = Path(tmp) / "visit.ri"
    source = Path(tmp) / "lib.rain"
    source.write_text("module Visit\npub " + RUN + """
pub fn relay(f: fn() -> Int) -> Int { let copy = f
                                      return copy() }
pub fn quiet(f: fn() -> Int) -> Int { let copy = f
                                      return 4 }
""")
    subprocess.run([*checker, "iface", "-o", str(iface), str(source)], cwd=ROOT, env=env,
                   check=True, timeout=90)
    for name, effect in [("run", True), ("relay", True), ("quiet", False)]:
        sig, = [s for s in iface.read_text().splitlines() if f"fn {name}(" in s]
        if ("CownSync" in sig) != effect:
            raise AssertionError(sig)
    source.write_text("""
module Client
import Visit
fn client() -> Unit { with cown c = 1 { when (inout c) { c = Visit.relay(|| { return 2 }) } } }
""")
    proc = subprocess.run([*checker, "check", "--json", "-I", str(iface), str(source)], cwd=ROOT,
                          env=env, capture_output=True, text=True, timeout=90)
    if proc.returncode != 1 or {d["code"] for d in json.loads(proc.stdout)["diagnostics"]} != {"R606"}:
        raise AssertionError((proc.returncode, proc.stdout, proc.stderr))


def check_generated(checker, tmp, env):
    programs = {name: body for name, body, code in cases() if not code}
    source = Path(tmp) / "runtime.rain"
    cfile = source.with_suffix(".c")
    exe = source.with_suffix("")
    cc = env.get("RAIN_CC", "clang")
    sys.path.insert(0, str(ROOT / "tests")); import _rain_test_util as _rtu; driver = vars(_rtu)
    inc_flags, rt_arc = driver["runtime_compile_args"](Path(env["RAIN_CACHE_DIR"]), sanitize=True)
    for name, expr, expected in [
        ("spawn-capture-forward", "visit()", 3),
        ("copy-None", "test_copy()", 4),
        ("closure-try", "unwrap_or(visit(), 0)", 3),
    ]:
        source.write_text("module Runtime\n" + programs[name] +
                          f"\nfn main() -> Int {{ if {expr} == {expected} {{ return 0 }}\n"
                          "return 1 }\n")
        subprocess.run([*checker, "emit-c", "-o", cfile, source], check=True, env=env, timeout=90)
        subprocess.run([cc, "-std=c17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
                        "-Wno-unused-variable", "-Wno-unused-but-set-variable",
                        "-fsanitize=address,undefined", "-pthread", *inc_flags, cfile, rt_arc,
                        "-lm", "-o", exe],
                       check=True, env=env, timeout=90)
        subprocess.run([exe], check=True, env=env, timeout=30)


def check_type_budget(tmp, env):
    source = Path(tmp) / "budget.c"
    exe = source.with_suffix("")
    source.write_text("""
#include "rainc.h"

int main(void) {
    Program prog = {0};
    TypeRef element = {.name = "Int"};
    TypeRef list = {.name = "List", .arg0 = &element};
    assert(!type_has_fn(&prog, &list, 0u));
    assert(type_has_fn(&prog, &element, RAIN_AST_DEPTH_MAX));
    assert(type_has_fn(&prog, &list, RAIN_AST_DEPTH_MAX - 1u));
    return 0;
}
""")
    subprocess.run([env.get("RAIN_CC", "clang"), "-std=c17", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined", "-Isrc", "src/region.c", "src/base.c",
                    source, "-o", exe], cwd=ROOT, env=env, check=True, timeout=90)
    subprocess.run([exe], check=True, env=env, timeout=30)


def main():
    with TemporaryDirectory(prefix="rain-pr5-closure-", dir="/tmp") as tmp:
        cache = Path(os.environ.get("RAIN_CACHE_DIR", tmp))
        env = dict(os.environ, RAIN_CACHE_DIR=str(cache), PYTHONDONTWRITEBYTECODE="1",
                   UBSAN_OPTIONS="halt_on_error=1")
        source = Path(tmp) / "visit.rain"
        if len(sys.argv) == 2:
            checker = [sys.argv[1]]
        else:
            sys.path.insert(0, str(ROOT / "tests")); import _rain_test_util as _rtu; driver = vars(_rtu)
            checker = [str(driver["ensure_rainc"](cache))]
        count = 0
        for name, body, code in cases():
            source.write_text("module Visit\n" + body + "\n")
            proc = subprocess.run([*checker, "check", "--json", str(source)], env=env, cwd=ROOT,
                                  capture_output=True, text=True, timeout=90)
            if proc.returncode != int(code is not None) or proc.stderr.strip():
                raise AssertionError((name, proc.returncode, proc.stderr, proc.stdout))
            ds = json.loads(proc.stdout)["diagnostics"]
            if {d["code"] for d in ds} != ({code} if code else set()):
                raise AssertionError((name, code, ds))
            count += 1
        check_interface(checker, tmp, env)
        check_generated(checker, tmp, env)
        check_type_budget(tmp, env)
        print(f"Passed {count} checker cases, interface checks, 3 executables and the type budget.")


if __name__ == "__main__":
    main()
