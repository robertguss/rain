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

fn cross_module() -> Result(Int, Int) {
    with var xs = try list_new(Int, 4) {
        _ = try list_push(inout xs, 8)
        _ = try list_push(inout xs, 2)
        _ = try list_push(inout xs, 6)
        Sort.sort_by(inout xs, |a, b| { return b -% a })
        return list_get(read xs, 2)
    } close list_free(take xs)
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
    if measured == 11 and selected == 21 and mixed == 29 and tally == 2
        and both == 37 and result == 15 and capture() == 14 and unwrap_or(cross_module(), -1) == 2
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
    subprocess.run([cc, "-std=c17", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", "-Wno-unused-variable", "-Wno-unused-but-set-variable",
                    "-fsanitize=address,undefined", "-pthread", generated, "-lm", "-o", binary],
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
        env = dict(os.environ, RAIN_CACHE_DIR=tmp, RAIN_CHECK_LEAKS="1",
                   UBSAN_OPTIONS="halt_on_error=1",
                   ASAN_OPTIONS="detect_stack_use_after_return=1")
        driver = runpy.run_path(str(ROOT / "tools" / "rain.py"))
        compiler = sys.argv[1] if len(sys.argv) == 2 else str(driver["ensure_rainc"](directory))
        cc = driver["find_cc"]()
        check_specializations(directory, compiler, cc, env)
        check_budget(directory, compiler, cc, env)
        print("Passed direct local and generic callback calls, cross-module Sort, and fallback.")


if __name__ == "__main__":
    main()
