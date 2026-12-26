import os
from pathlib import Path
import re
import runpy
import subprocess
import sys
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
SPECIALIZED = re.compile(
    r"^static inline [^\n]+ rain_closure__clos_\d+\([^;\n]*\) \{\n(.*?)^}",
    re.MULTILINE | re.DOTALL,
)
DIRECT = re.compile(r" = rain_clos_\d+\(rk_closure_env_")
INDIRECT = re.compile(r"\)\.fn\(")


PROGRAM = """
module Specialize
import std.Sort

fn measure[T](x: read T, observe: fn(read T) -> Int) -> Int {
    return observe(read x)
}

fn select(observe: fn(read Int) -> Int) -> Int {
    let n = 7
    return observe(read n)
}

fn named(n: read Int) -> Int {
    return n *% 3
}

fn pair(first: fn(read Int) -> Int, second: fn(read Int) -> Int, n: read Int) -> Int {
    return first(read n) +% second(read n)
}

fn fallback(observe: fn(read Int) -> Int) -> Int {
    let n = 7
    return pair(|x| { return x +% 1 }, observe, read n)
}

fn borrowed(observe: read fn(Int) -> Int, x: Int) -> Int {
    return observe(x)
}

fn capture_frame_name(observe: fn(Int) -> Int, _rk_closure_env_0: Int) -> Int {
    let rk_closure_env_0 = 5
    return observe(_rk_closure_env_0 +% rk_closure_env_0)
}

fn capture() -> Int {
    return select(|x| {
        return select(|inner| { return inner +% x })
    })
}

fn sort_pattern(shape: Int) -> Result(Unit, Int) {
    with var xs = try list_new(Int, 64) {
        for i in 0 .. 64 {
            var item = (i *% 29) & 63
            if shape == 1 { item = i }
            if shape == 2 { item = 63 -% i }
            if shape == 3 { item = i & 3 }
            if shape == 4 { item = 7 }
            _ = try list_push(inout xs, item)
        }
        var comparisons = 0
        Sort.sort_by(inout xs, |a, b| {
            comparisons +%= 1
            return b -% a
        })
        if (shape == 1 or shape == 2 or shape == 4) and comparisons != 63 { return err(1) }
        if not Sort.is_sorted_by(read xs, |a, b| { return b -% a }) { return err(1) }
        let first = try list_get(read xs, 0)
        let hit = Sort.binary_search_by(read xs, read first, |a, b| { return b -% a })
        let miss = 999999
        let no_hit = Sort.binary_search_by(read xs, read miss, |a, b| { return b -% a })
        if hit < 0 or no_hit != -1 { return err(1) }
        for i, item in read xs {
            var expected = 63 -% i
            if shape == 3 { expected = 3 -% (i >> 4) }
            if shape == 4 { expected = 7 }
            if item != expected { return err(1) }
        }
    } close list_free(take xs)
    return ok(())
}

struct OwnedRow { key: Int, source: Int, payload: Bytes }

fn sort_owned() -> Result(Unit, Int) {
    let content = "heap-backed payload survives partition swaps"
    with var rows = try list_new(OwnedRow, 256) {
        for i in 0 .. 256 {
            let row = OwnedRow { key: (i *% 17) & 255, source: i, payload: "heap-backed payload survives partition swaps" }
            _ = try list_push(inout rows, take row)
        }
        let by_key = |a: read OwnedRow, b: read OwnedRow| -> Int { return a.key -% b.key }
        Sort.sort_by(inout rows, by_key)
        for i, row in read rows {
            if row.key != i or ((row.source *% 17) & 255) != i or not bytes_eq(read row.payload, read content) {
                return err(1)
            }
        }
    } close list_free(take rows)
    return ok(())
}

fn main() -> Int {
    var tally = 0
    let n = 9
    let measured = measure(read n, |x| {
        tally +%= 2
        return x +% tally
    })
    let selected = select(named)
    let mixed = fallback(named)
    let both = pair(named, |x| { return x +% 1 }, read n)
    let offset = 3
    let result = capture_frame_name(|x| { return x +% offset }, 7)
    for shape in 0 .. 5 {
        if not is_ok(sort_pattern(shape)) { return 1 }
    }
    if measured == 11 and selected == 21 and mixed == 29 and tally == 2
        and both == 37 and result == 15 and capture() == 14 and is_ok(sort_owned())
        and borrowed(read |x| { return x -% 7 }, 7) == 0 {
        return 0
    }
    return 1
}
"""


def compile_case(directory, compiler, cc, env, program, interfaces=()):
    source = directory / "specialize.rain"
    generated = source.with_suffix(".c")
    binary = source.with_suffix("")
    source.write_text(program)
    subprocess.run([compiler, "emit-c", "--emit-lines", *interfaces, source, "-o", generated],
                   check=True, env=env, timeout=90)
    compiled = generated.read_text()
    sys.path.insert(0, str(ROOT / "tests")); import _rain_test_util as _rtu; driver = vars(_rtu)
    inc_flags, rt_arc = driver["runtime_compile_args"](Path(env["RAIN_CACHE_DIR"]), sanitize=True)
    subprocess.run([cc, "-std=c17", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-but-set-variable",
                    "-fsanitize=address,undefined", "-pthread", *inc_flags, generated, rt_arc,
                    "-lm", "-o", binary],
                   check=True, env=env, timeout=90)
    subprocess.run([binary], check=True, env=env, timeout=30)
    return compiled


def check_specializations(directory, compiler, cc, env):
    interface = directory / "sort.ri"
    subprocess.run([compiler, "iface", ROOT / "std" / "sort.rain", "-o", interface],
                   check=True, env=env, timeout=90)
    compiled = compile_case(directory, compiler, cc, env, PROGRAM, ("-I", interface))
    bodies = SPECIALIZED.findall(compiled)
    assert bodies and any(DIRECT.search(body) for body in bodies)
    assert any(" = rain_Specialize_named(" in body for body in bodies)
    assert any(DIRECT.search(body) and INDIRECT.search(body) for body in bodies)
    sorters = [body for body in bodies if "rain_list_swap_Int(" in body]
    assert len(sorters) == 1 and DIRECT.search(sorters[0]) and not INDIRECT.search(sorters[0])
    assert f'"{interface}"' in sorters[0]
    assert INDIRECT.search(compiled)


def check_budget(directory, compiler, cc, env):
    program = (
        "module Budget\n"
        "fn once(callback: fn() -> Int) -> Int { return callback() }\n"
        "fn main() -> Int { var count = 0\n" +
        "count +%= once(|| { return 1 })\n" * 72 +
        "return count -% 72 }\n"
    )
    compiled = compile_case(directory, compiler, cc, env, program)
    assert len(SPECIALIZED.findall(compiled)) == 64
    assert len(re.findall(r" = rain_Budget_once\(", compiled)) == 8


def main():
    with TemporaryDirectory(prefix="rain-pr7-closure-", dir="/tmp") as tmp:
        directory = Path(tmp)
        cache = Path(os.environ.get("RAIN_CACHE_DIR", tmp))
        env = dict(os.environ, RAIN_CACHE_DIR=str(cache), RAIN_CHECK_LEAKS="1",
                   UBSAN_OPTIONS="halt_on_error=1",
                   ASAN_OPTIONS="detect_stack_use_after_return=1")
        sys.path.insert(0, str(ROOT / "tests")); import _rain_test_util as _rtu; driver = vars(_rtu)
        compiler = sys.argv[1] if len(sys.argv) == 2 else str(driver["ensure_rainc"](cache))
        cc = driver["find_cc"]()
        check_specializations(directory, compiler, cc, env)
        check_budget(directory, compiler, cc, env)
        ex = subprocess.run([str(ROOT / "bin" / "rain"),
                             "run", "--sanitize", str(ROOT / "examples" / "v07b_closure_spec.rain")],
                            env=env, capture_output=True, text=True, timeout=90)
        assert ex.returncode == 0 and "8555713254214323752" in ex.stdout, (ex.stdout, ex.stderr)
        print("Passed direct local and generic callback calls, cross-module Sort, and fallback.")


if __name__ == "__main__":
    main()
