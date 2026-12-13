import runpy

from pr9_contracts import ROOT
from stage1_codecs import check_error
from stage1_fmt import compare_execution


PROGRAM = """module LoopBounds

fn reset(i: inout Int) -> Unit {
    i = -9223372036854775807 - 1
}

fn walk(xs: read List(Int), early: Bool) -> Int {
    let n = list_len(read xs)
    var i = 0
    var count = 0
    while i < n {
        let v = xs[i]
        i +%= 1
        if v == 0 {
            continue
        }
        if early {
            reset(inout i)
            break
        }
        count +%= 1
    }
    return count
}

fn adjacent(xs: read List(Int), early: Bool) -> Int {
    let n = list_len(read xs)
    var i = 1
    while i < n {
        let prev = i - 1
        if early {
            reset(inout i)
            return prev
        }
        if prev >= 0 and prev < n and i < n {
            if xs[prev] == xs[i] {
                return i
            }
        }
        i = i + 1
    }
    return -1
}

fn countdown() -> Int {
    var i = 7
    var sum = 0
    while i > 0 {
        let next = i + 1
        sum +%= next
        i -= 1
    }
    return sum
}

test "bounds hold through ordinary and explicit back edges" {
    expect_eq(countdown(), 35)
    with var xs = try list_new(Int, 1) {
        expect_eq(walk(read xs, false), 0)
        expect_eq(adjacent(read xs, false), -1)
        _ = try list_push(inout xs, 0)
        _ = try list_push(inout xs, 7)
        _ = try list_push(inout xs, 0)
        _ = try list_push(inout xs, 8)
        expect_eq(adjacent(read xs, false), -1)
        _ = try list_push(inout xs, 8)
        expect_eq(adjacent(read xs, false), 4)
        expect_eq(adjacent(read xs, true), 0)
        expect_eq(walk(read xs, false), 3)
        expect_eq(walk(read xs, true), 0)
    } close list_free(take xs)
}
"""


def check_loops(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    source = td / "loop_bounds.rain"
    source.write_text(PROGRAM)
    compare_execution(td, stages, compiler, runtime, source, (), [0])
    print("PASS loop bounds across continue, break, return, wrapping increments and countdown")
    prelude = PROGRAM[:PROGRAM.index("fn walk")]
    cases = []
    for update in (
        "i = -9223372036854775807 - 1",
        "i = i - 1",
        "i -%= 1",
        "reset(inout i)",
        "if flag { reset(inout i) }",
        "if flag { reset(inout i) } i += 1",
        "if flag { reset(inout i) continue } i = 1",
        "if flag { reset(inout i) continue } return 0",
        "while flag { reset(inout i) break }",
        "for j in 0 .. 2 { reset(inout i) }",
    ):
        cases.append(("R503", f"while i < n {{\n        let prev = i - 1\n        {update}\n    }}"))
    for update in (
        "i = -1",
        "if flag { i = -1 continue } i = i + 1",
        "i = i -% 1",
        "if flag { reset(inout i) } i += 1",
        "reset(inout i)",
    ):
        cases.append(("R504", f"while i < n {{\n        let x = xs[i]\n        {update}\n    }}"))
    cases.extend([
        ("R503", "for j in 0 .. 2 { let k = i - 1 i = -1 }"),
        ("R504", "if i < n { for j in 0 .. 2 { let x = xs[i] i = -1 } }"),
        ("R504", "if i < n { for j in 0 .. 2 { reset(inout i) } return xs[i] }"),
        ("R504", "if i < n { for j in 0 .. 2 { let x = xs[i] reset(inout i) } }"),
        ("R504", "if i < n { for j in 0 .. 2 { let x = xs[i] if flag { i = -1 continue } } }"),
        ("R503", "while i < n { let prev = i - 1 reset(inout i) break }\n    return i - 1"),
        ("R503", "while i > 0 { let next = i + 1 i += 1 }"),
        ("R503", "while flag { let next = i + 1 i = 9223372036854775807 continue }"),
        ("R503", "while i < n { let prev = i - 1 i = 9223372036854775807 +% 1 }"),
        ("R504", "while i < n { let x = xs[i] i = 9223372036854775807 +% 1 }"),
    ])
    for code, body in cases:
        end = "" if body.endswith("return i - 1") else "\n    return 0"
        source.write_text(prelude + "fn f(xs: read List(Int), flag: Bool) -> Int {\n"
                          "    let n = list_len(read xs)\n    var i = 1\n    " + body + end + "\n}\n")
        check_error(stages, source, code)
    print("PASS loop arithmetic and indexing diagnostics on", len(cases), "invalid programs")
