import os
import runpy
import subprocess

from pr9_contracts import CLI, ROOT
from stage1_codecs import check_error
from stage1_fmt import compare_execution


PROGRAM = r'''module IsolationTests

fn always() -> Int with Panic {
    panic(8)
}

fn fail(n: Int) -> Int with Panic {
    match buf_new(32) {
        ok(buf) => {
            defer buf_free(take buf)
            if n == 0 {
                panic(71)
            }
            return 128 / n
        }
        err(_) => { return -1 }
    }
}

fn trapped(n: Int) -> Int {
    let result = isolate {
        var count = 0
        for i in 0 .. 3 {
            if i == 0 { continue }
            if i > 1 { break }
            count +%= 1
        }
        let inner = isolate { yield fail(n) }
        yield unwrap_err_or(inner, 0) +% count
    }
    return unwrap_or(result, -1)
}

fn arithmetic(n: Int, op: Int) -> Int {
    let result = isolate {
        if op == 0 { yield 1 / n }
        if op == 1 { yield 1 % n }
        if op == 2 { yield n + 1 }
        if op == 3 { yield n - 1 }
        if op == 4 { yield n * 2 }
        if op == 5 { yield -n }
        if op == 6 { yield div_unchecked(1, n) }
        var k = n
        k += 1
        yield k
    }
    return unwrap_err_or(result, 0)
}

fn check() -> Int {
    let failure = isolate { yield always() }
    if unwrap_err_or(failure, -1) != 8 { return 9 }
    let maximum = 9223372036854775807
    let minimum = -9223372036854775807 - 1
    if trapped(0) != 72 or trapped(2) != 1 { return 1 }
    if arithmetic(0, 0) != 90 or arithmetic(0, 1) != 90 { return 2 }
    if arithmetic(maximum, 2) != 91 or arithmetic(minimum, 3) != 91 { return 3 }
    if arithmetic(maximum, 4) != 91 or arithmetic(minimum, 5) != 91 { return 4 }
    if arithmetic(0, 6) != 90 or arithmetic(maximum, 7) != 91 { return 5 }
    if arithmetic(1, 7) != 0 { return 6 }
    return 0
}
'''


EXTRA = r'''
fn cleanup(buf: take ByteBuf) -> Unit {
    buf_free(take buf)
}

fn use_owned(input: take Bytes) -> Int with Panic {
    if bytes_len(read input) > 0 {
        panic(87)
    }
    return 0
}

fn copy_text() -> Result(Bytes, Int) {
    return bytes_from_slice(str_slice("a heap allocation held across the trapping call"))
}

test "caught faults leave no active resources or handlers" {
    expect_eq(check(), 0)
    for i in 0 .. 100 {
        let code = isolate {
            match buf_new(32) {
                ok(buf) => {
                    defer cleanup(take buf)
                    let text = unwrap_or(copy_text(), "")
                    let other = unwrap_or(copy_text(), "")
                    if i == 0 { yield bytes_len(read text) }
                    yield use_owned(take other)
                }
                err(_) => { yield -1 }
            }
        }
        if i > 0 { expect_eq(unwrap_err_or(code, 0), 87) }
    }
    handle Clock with MockClock {
        let before = clock_wall_ms()
        let failure = isolate {
            handle Clock with OsClock {
                panic(99)
            }
        }
        expect_eq(unwrap_err_or(failure, -1), 99)
        expect_eq(clock_wall_ms(), before)
    }
}

test "owned yields outlive inner cleanups" {
    let result = isolate {
        let item = unwrap_or(copy_text(), "")
        yield item
    }
    let text = unwrap_or(result, "")
    expect_eq(bytes_len(read text), 47)
    let outer = isolate { yield copy_text() }
    let inner = try outer
    let word = try inner
    expect_eq(bytes_len(read word), 47)
    let boxed = isolate { yield str_slice("static") }
    let view = try boxed
    expect_eq(slice_len(view), 6)
}
'''


STANDALONE = '''
fn report(buf: take ByteBuf) -> Unit {
    print_int(buf_len(read buf))
    buf_free(take buf)
}

fn nested(n: Int) -> Result(Int, Int) with Panic {
    with var first = try buf_new(8) {
        try buf_push_byte(inout first, 1)
        var second = try buf_new(8)
        defer report(take second)
        try buf_push_byte(inout second, 1)
        try buf_push_byte(inout second, 2)
        return ok(fail(n))
    } close report(take first)
}

fn main() -> Int {
    let failed = isolate { yield nested(0) }
    print_int(unwrap_err_or(failed, -1))
    let passed = isolate { yield nested(2) }
    match passed {
        ok(r) => { print_int(unwrap_or(r, -2)) }
        err(_) => { return 8 }
    }
    return check()
}
'''


def check_isolation(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    path = td / "isolation_tests.rain"
    nested = (ROOT / "examples/v03c_isolate.rain").read_text()
    nested = nested[nested.index("fn run_nested_isolate("):nested.index("fn run_isolate_suite(")]
    path.write_text(PROGRAM + nested + EXTRA +
                    '\ntest "nested lists and buffers" { expect_eq(run_nested_isolate(), 78) }\n')
    compare_execution(td, stages, compiler, runtime, path, (), [0, 0, 0])
    print("PASS isolates, owned yields, nested cleanup, handler restoration and repeated faults")
    path.write_text(PROGRAM + STANDALONE)
    reference = td / "iso_ref"
    subprocess.run([*CLI, "build", "--sanitize", path, "-o", reference], check=True, timeout=60)
    outputs = []
    c = td / "iso.c"
    for stage in stages:
        subprocess.run([stage, "emit", path, c], check=True, timeout=30)
        outputs.append(c.read_bytes())
    assert outputs[0] == outputs[1]
    binary = td / "iso"
    subprocess.run([compiler, "-std=c17", "-O1", "-fsanitize=address,undefined", c, "-lm",
                    "-o", binary], check=True, timeout=60)
    for program in (reference, binary):
        result = subprocess.run([program], check=True, timeout=10, text=True, capture_output=True,
                                env=dict(os.environ, UBSAN_OPTIONS="halt_on_error=1", RAIN_CHECK_LEAKS="1"))
        assert result.stdout.splitlines() == ["2", "1", "71", "2", "1", "64"], result
    print("PASS standalone isolate LIFO cleanup on panic and success, eight arithmetic faults")
    check_rejections(path, stages)


def check_rejections(path, stages):
    prelude = """module InvalidIsolation
value struct Point { n: Int }
fn later(buf: take ByteBuf) -> Unit with Panic { buf_free(take buf) }
fn pair(f: fn(read Int, read Int) -> Int) -> Int { return f(1,2) }
fn update(x: inout Int) -> Unit { x = 0 }
fn consume(b: take Bytes) -> Int { return bytes_len(read b) }
fn f(flag: Bool, mapper: fn(read Int, read Int) -> Int) -> Result(Int, Int) {
    var x = 1
    var p = Point { n: 0 }
    let b = "outer"
"""
    cases = [
        ("R605", "yield 1"),
        ("R002", "let y = try isolate { yield 0 }"),
        ("R002", "let y = unwrap_or(isolate { yield 1 }, 0)"),
        ("R303", "let y = isolate { }"),
        ("R303", "let y = isolate { if flag { yield 0 } }"),
        ("R303", "let y = isolate { if flag { yield 0 } yield false }"),
        ("R608", "let y = isolate { x = 7 yield x }"),
        ("R608", "let y = isolate { p.n = 1 yield x }"),
        ("R608", "let y = isolate { update(inout x) yield x }"),
        ("R608", "let y = isolate { update(inout p.n) yield x }"),
        ("R608", "let y = isolate { yield b }"),
        ("R608", "let y = isolate { yield consume(take b) }"),
        ("R608", "let y = isolate { let tmp = b yield 1 }"),
        ("R608", "let y = isolate { return ok(x) }"),
        ("R608", "let y = isolate { yield try add_checked(1, x) }"),
        ("R608", "while flag { let y = isolate { break } }"),
        ("R608", "while flag { let y = isolate { continue } }"),
        ("R608", "let y = isolate { yield mapper(1,2) }"),
        ("R608", "let y = isolate { yield pair(mapper) }"),
        ("R608", "let y = isolate { yield pair(|a,b| { x = a return b }) }"),
        ("R608", "let y = isolate { yield pair(|a,b| { return mapper(a,b) }) }"),
        ("R201", "let y = isolate { let pending = buf_new(1) let z = 1 / x yield 0 }"),
        ("R204", "let y = isolate { match buf_new(4) { ok(tmp) => { defer later(take tmp) "
                 "yield 1 } err(_) => { yield 0 } } }"),
        ("R608", "let y = isolate { yield buf_new(1) }"),
        ("R608", "let y = isolate { match buf_new(8) { ok(tmp) => { yield tmp } "
                 "err(_) => { panic(1) } } }"),
        ("R201", "let y = isolate { match buf_new(8) { ok(tmp) => { panic(9) } "
                 "err(_) => { yield 0 } } }"),
        ("R101", 'let y = isolate { let v = "hi" let sl = v[0 .. 2] yield sl }'),
        ("R101", "let y = isolate { match buf_new(8) { ok(tmp) => { defer buf_free(take tmp) "
                 "match buf_slice(read tmp,0,0) { ok(v) => { yield v } err(_) => { panic(9) } } } "
                 "err(_) => { panic(7) } } }"),
        ("R501", "panic(7)"),
        ("R303", "let y = isolate { panic(false) }"),
        ("R309", "let y = isolate { panic() }"),
        ("R501", "let y = isolate { yield 5 }\n    panic(7)"),
    ]
    for code, body in cases:
        path.write_text(prelude + "    " + body + "\n    return ok(1)\n}\n")
        check_error(stages, path, code)
    print("PASS isolation boundaries, yields, effects and cleanup on", len(cases), "invalid programs")
