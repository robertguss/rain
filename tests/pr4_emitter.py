import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import _rain_test_util as rain


SOURCE = r'''module EmitterChecks
import Origin

const word: Bytes = "abcdefghijklmnopqrstuvwxyz"
const short: Bytes = "ab\0cd"

fn next_value(fail: Bool) -> Result(Int, Int) {
    if fail { return err(91) }
    return ok(4)
}

fn consume(first: take Bytes, second: read Bytes, n: Int) -> Int {
    return bytes_len(read first) +% bytes_len(read second) +% n
}

fn evaluate(fail: Bool) -> Result(Int, Int) {
    let owned = word
    return ok(consume(take owned, "ABCDEFGHIJKLMNOPQRSTUVWXYZ", try next_value(fail)))
}

fn interrupt() -> Int with Panic {
    panic(63)
    return 0
}

fn trapped() -> Int {
    let result = isolate {
        let owned = word
        yield consume(take owned, "ABCDEFGHIJKLMNOPQRSTUVWXYZ", interrupt())
    }
    return unwrap_err_or(result, 0)
}

struct Pair { payload: Bytes, n: Int }
enum Entry { Item(Bytes, Int) }

fn make_pair(fail: Bool) -> Result(Pair, Int) {
    return ok(Pair { payload: word, n: try next_value(fail) })
}

fn make_entry(fail: Bool) -> Result(Entry, Int) {
    return ok(Entry.Item(word, try next_value(fail)))
}

fn shadowed(payload: take Bytes, flag: Bool) -> Int {
    if flag {
        let payload = 7
        return payload
    }
    return bytes_len(read payload)
}

fn range_sum(n: read Int) -> Int {
    var total = 0
    for n in 0 .. n { total = total +% n }
    return n +% total
}

fn neighboring() -> Int {
    let n = 1 return n
}

test "owner transfer and lexical scopes" {
    expect_eq(try evaluate(false), 56)
    expect_eq(unwrap_err_or(evaluate(true), 0), 91)
    expect_eq(trapped(), 63)
    expect_eq(unwrap_err_or(make_pair(true), 0), 91)
    expect_eq(unwrap_err_or(make_entry(true), 0), 91)
    let pair = try make_pair(false)
    expect_eq(bytes_len(read pair.payload), 26)
    match try make_entry(false) {
        Entry.Item(payload, n) => { expect_eq(bytes_len(read payload) +% n, 30) }
    }
    expect_eq(shadowed(word, true), 7)
    expect_eq(shadowed(word, false), 26)
    let n = 4
    expect_eq(range_sum(read n), 10)
    let suffix = try bytes_slice(read word, 23, 3)
    let middle = try bytes_slice(read short, 1, 3)
    expect(slice_eq(suffix, str_slice("xyz")))
    expect(slice_eq(middle, str_slice("b\0c")))
    expect_eq(neighboring(), 1)
    expect_eq(Origin.identity(37), 37)
}
'''

ORIGIN = '''module Origin



pub fn identity[T](x: T) -> T {
    var marker = 0
    scope {
        spawn [var marker] {
            marker = 1
        }
    }
    return x
}
'''


def nested_loops():
    levels = 33
    starts = "".join(f"for item_{n} in read xs {{\n" for n in range(levels))
    return (
        '\ntest "nested iterator views" {\n'
        'with var xs = try list_new(Bytes, 1) {\n'
        '_ = try list_push(inout xs, "value")\n'
        + starts + 'expect_eq(bytes_len(read item_32), 5)\n' + '}\n' * levels
        + '} close list_free(take xs)\n}\n'
    )


def run(*args):
    env = dict(os.environ, RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    result = subprocess.run(args, capture_output=True, text=True, env=env, timeout=120)
    if result.returncode != 0:
        raise AssertionError(f"{args}: {result.returncode}\n{result.stdout}\n{result.stderr}")
    return result.stdout


def directive(path, source, statement):
    line = next(n for n, text in enumerate(source.splitlines(), 1) if statement in text)
    return f'#line {line} "{path}"\n'


def main():
    with tempfile.TemporaryDirectory(dir="/tmp", prefix="rain-emitter-") as tmp:
        root = Path(tmp)
        cache = Path(os.environ.get("RAIN_CACHE_DIR", str(root / "cache")))
        compiler = rain.ensure_rainc(cache)
        source, origin = root / "checks.rain", root / "origin.rain"
        iface, generated, binary = root / "origin.raini", root / "checks.c", root / "checks"
        origin.write_text(ORIGIN)
        source.write_text(SOURCE + nested_loops())
        run(compiler, "iface", "--emit-lines", origin, "-o", iface)
        run(compiler, "emit-c", "--emit-lines", "--mode", "test", "-I", iface,
            source, "-o", generated)
        code = generated.read_text()
        assert code.count(directive(source, SOURCE, "let n = 1 return n")) == 2
        for statement in ("pub fn identity", "spawn [var marker]", "marker = 1", "return x"):
            assert directive(origin, ORIGIN, statement) in code, statement
        assert directive(source, SOURCE, 'test "owner transfer') in code
        inc_flags, rt_arc = rain.runtime_compile_args(root / "cache", sanitize=True)
        run(rain.find_cc(), "-std=c17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function",
            "-Wno-unused-variable", "-Wno-unused-but-set-variable", "-g", "-O1", "-pthread",
            "-fsanitize=address,undefined", "-fno-sanitize-recover=all", *inc_flags, generated,
            rt_arc, "-lm", "-o", binary)
        result = json.loads(run(binary))
        assert result["ok"] and result["passed"] == 2, result
    print("PASS emitter ownership, scope, iterator and source-map regressions")


if __name__ == "__main__":
    main()
