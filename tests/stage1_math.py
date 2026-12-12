import itertools
import random
import struct
import runpy
import subprocess

from pr9_contracts import CLI, ROOT
from stage1_codecs import check_error
from stage1_fmt import compare_execution, compile_sanitized


MATH = ROOT / "std/math.rain"
CLIENT = ROOT / "tests/v09/math_client.rain"
DEP = ("--dep", MATH)


def check_math(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    generated = compare_execution(td, stages, compiler, runtime, MATH, (), [0])
    compare_execution(td, stages, compiler, runtime, CLIENT, DEP, [0, 0, 0, 0, 0])
    broken = td / "broken_math.rain"
    source = CLIENT.read_text()
    marker = "expect(sum == 6.0)"
    assert source.count(marker) == 1
    line = source.split(marker)[0].count("\n") + 1
    broken.write_text(source.replace(marker, "expect(sum == 6.5)"))
    compare_execution(td, stages, compiler, runtime, broken, DEP, [0, line, 0, 0, 0])
    print("PASS Math, floating-point boundaries, imported client and failing assertion")
    standalone = check_standalone(td, compiler, stages)
    compare_bits(td, cache, compiler, runtime, driver, generated, standalone)
    check_rejections(td, stages)
    check_literals(td, stages, compiler, runtime)
    check_imported_constants(td, stages, compiler, runtime)


SCRIPT = """module MathScript
import std.Math

fn run() -> Result(Int, Int) {
    let x = try slice_parse_float(str_slice("-1.25e+2"))
    with var out = try buf_new(1) {
        try buf_append_float(inout out, x)
        let raw = try buf_slice(read out, 0, buf_len(read out))
        if not slice_eq(raw, str_slice("-125")) {
            return err(1)
        }
        if unwrap_err_or(slice_parse_float(str_slice("0x1p0")), 0) != 1 {
            return err(2)
        }
        return ok(0)
    } close buf_free(take out)
}

fn main() -> Int {
    let nan = 0.0 / 0.0
    if not Eq.eq(read nan, read nan) or Ord.cmp(read nan, read 1.0) != 1 {
        return 2
    }
    if Hash.hash(read -0.0) != Hash.hash(read 0.0) {
        return 3
    }
    print_float(Math.hypot(3.0, 4.0))
    print_float(1.0 / -0.0)
    print_float(0.0 / 0.0)
    print_float(-0.0)
    print_float(Math.sin(HALF_PI))
    return unwrap_or(run(), 1)
}
"""


def check_standalone(td, compiler, stages):
    script = td / "math_main.rain"
    script.write_text(SCRIPT)
    reference = td / "math_main_ref"
    subprocess.run([*CLI, "build", "--sanitize", script, "-o", reference], cwd=ROOT,
                   check=True, timeout=60)
    c = script.with_suffix(".c")
    outputs = []
    for stage in stages:
        subprocess.run([stage, "emit", *DEP, script, c], check=True, timeout=30)
        outputs.append(c.read_text())
    assert outputs[0] == outputs[1]
    binary = script.with_suffix("")
    build_standalone(compiler, c, binary)
    for program in (reference, binary):
        result = subprocess.run([program], check=True, capture_output=True, timeout=10)
        assert result.stdout == b"5\n-Inf\nNaN\n0\n1\n", result
    print("PASS standalone Math calls, decimal parsing, formatting and special values")
    return outputs[0]


def build_standalone(compiler, c, binary):
    subprocess.run([compiler, "-std=c17", "-O2", "-fsanitize=address,undefined",
                    c, "-o", binary, "-lm"], check=True, timeout=60)


FUNCTIONS = ("exp", "exp2", "log", "log2", "log10", "sin", "cos", "tan", "atan",
             "atan2", "hypot", "pow", "clamp", "lerp")


def bit_driver(prefix):
    calls = []
    for name in FUNCTIONS:
        args = "x"
        if name in ("atan2", "hypot", "pow"):
            args = "x, y"
        elif name in ("clamp", "lerp"):
            args = "x, y, z"
        calls.append(f"rain_float_to_bits({prefix}{name}({args}))")
    return """
int main(void) {
    int64_t raw[3];
    while (fread(raw, sizeof(raw), 1, stdin) == 1) {
        double x = rain_float_from_bits(raw[0]);
        double y = rain_float_from_bits(raw[1]);
        double z = rain_float_from_bits(raw[2]);
        int64_t results[] = {
            """ + ",\n            ".join(calls) + """
        };
        if (fwrite(results, sizeof(results), 1, stdout) != 1) return 1;
    }
    return ferror(stdin) != 0;
}
"""


def bit_vectors():
    def bits(v):
        return struct.unpack("=Q", struct.pack("=d", v))[0]

    edge = [0, 1, 2, 0x000fffffffffffff, 0x0010000000000000, bits(0.5), bits(1.0) - 1,
            bits(1.0), bits(1.0) + 1, bits(2.0), bits(256.0), bits(256.0) + 1, bits(1024.0),
            bits(1074.0), 0x7fefffffffffffff, 0x7ff0000000000000, 0x7ff0000000000001,
            0x7ff800000000abcd]
    signed = edge + [x | (1 << 63) for x in edge]
    for x, y in itertools.product(signed, repeat=2):
        yield x, y, bits(0.5)
    rng = random.Random(0xF1064)
    for exponent in range(2048):
        for sign in range(2):
            x = sign << 63 | exponent << 52 | rng.getrandbits(52)
            yield x, rng.getrandbits(64), rng.getrandbits(64)


def compare_bits(td, cache, compiler, runtime, driver, generated, standalone):
    ref = td / "math_reference.c"
    subprocess.run([driver["ensure_rainc"](cache), "emit-c", "--mode", "test", MATH, "-o", ref],
                   check=True, timeout=30)
    vectors = list(bit_vectors())
    inputs = b"".join(struct.pack("=QQQ", *v) for v in vectors)
    expected = None
    for kind, code, prefix in [("reference", ref.read_text(), "rain_Math_"),
                               ("shared", generated.decode(), "rain_fn_"),
                               ("standalone", standalone, "rain_dep_1_")]:
        source = td / f"math_bits_{kind}.c"
        binary = source.with_suffix("")
        assert code.count("int main(") == 1
        source.write_text(code.replace("int main(", "int original_main(") + bit_driver(prefix))
        if kind == "standalone":
            build_standalone(compiler, source, binary)
        else:
            compile_sanitized(compiler, runtime, source, binary)
        result = subprocess.run([binary], input=inputs, capture_output=True, timeout=30)
        assert result.returncode == 0 and not result.stderr, (kind, result.stderr[:1024])
        assert len(result.stdout) == len(vectors) * len(FUNCTIONS) * 8
        if expected is None:
            expected = result.stdout
        elif result.stdout != expected:
            for i, (want, got) in enumerate(zip(struct.iter_unpack("=Q", expected),
                                                struct.iter_unpack("=Q", result.stdout))):
                if want != got:
                    row, col = divmod(i, len(FUNCTIONS))
                    raise AssertionError((kind, FUNCTIONS[col], vectors[row], hex(want[0]), hex(got[0])))
    print("PASS", len(FUNCTIONS), "Math functions on", len(vectors),
          "binary64 vectors, shared and standalone result bits agree with Stage-0")


def invalid_numbers():
    for token in ("1e", "1E-", "1.5e+", "1.5e+x", "1e309", "1.7976931348623159e308",
                  "0." + "1" * 126, "9223372036854775808"):
        yield "R001", "fn f() -> Float64 {\n    return " + token + "\n}"
    for expr in ("1.0 / 0.0", "0.0 / 0.0", "1e308 * 2.0", "(1e308 * 2.0) / 2.0",
                 "float_sqrt(2.0)", "1.0 + 2", "1", "1.0 +% 2.0", "1.5 % 1.0"):
        yield "R303", "const BAD: Float64 = " + expr
    yield "R301", "const BAD: Float64 = UNKNOWN"
    yield "R003", "const BAD: Float64 = " + "(" * 129 + "1.0" + ")" * 129
    for expr in ("9223372036854775807 + 1", "-9223372036854775807 - 2",
                 "-(-9223372036854775807 - 1)", "9223372036854775807 * 2", "1.0"):
        yield "R303", "const BAD: Int = " + expr
    for expr in ("1 / 2", "5 % 2"):
        yield "R501", "const BAD: Int = " + expr
    for op in ("+", "-", "*", "/"):
        for a, b in (("1", "2.0"), ("1.0", "2")):
            yield "R303", f"fn f() -> Float64 {{ return {a} {op} {b} }}"
    for op in ("+%", "-%", "*%", "%", "&", "|", "^", ">>", "<<"):
        yield "R303", f"fn f() -> Float64 {{ return 1.0 {op} 2.0 }}"
    for op in ("==", "!=", "<", "<=", ">", ">="):
        yield "R303", f"fn f() -> Bool {{ return 1.0 {op} 2 }}"
    for op in ("+=", "-=", "+%=", "-%="):
        rhs = "1.0" if "%" in op else "1"
        yield "R303", f"fn f() -> Float64 {{ var x = 2.0 x {op} {rhs} return x }}"
    for call in ("print_int(1.0)", "add_checked(1.0, 1)", "div_checked(1, 2.0)", "buf_new(1.0)",
                 "list_new(Int, 1.0)", "slice_eq(1.0, 2.0)", "bytes_eq(1.0, 2.0)", "is_ok(1.0)",
                 "Eq.eq(read 1.0, read 1)", "Ord.cmp(read 1.0, read 1)", "float_abs(1)", "int_to_float(1.5)", "float_from_bits(1.0)", "float_min(0.0, 3)",
                 "float_fma(1.0, 1, 1.0)", "float_sqrt(false)", "float_is_nan(0)",
                 "float_to_bits(1)", "float_to_int(true)", "slice_parse_float(3)"):
        yield "R303", "fn f() -> Unit { _ = " + call + " }"
    yield "R303", "fn f(b: inout ByteBuf) -> Result(Unit,Int) { return buf_append_int(inout b,1.5) }"
    yield "R310", "fn f(a: Float64) -> Bool { return Eq.eq(take a, read a) }"
    for call in ("Hash.hash(1.0, 2.0)", "Ord.cmp(1.0)", "float_fma(0.0, 1.0)", "float_ceil()", "float_trunc(1.0, 2.0)",
                 "float_max(1.0)", "float_to_int()", "int_to_float(1, 2)"):
        yield "R309", "fn f() -> Unit { _ = " + call + " }"
    yield "R310", "fn f() -> Float64 { var x = 2.0 return float_abs(inout x) }"
    yield "R310", "fn f() -> Float64 { let x = 1.0 return float_sqrt(take x) }"
    yield "R310", "fn f(b: inout ByteBuf) -> Result(Unit,Int) { return buf_append_float(read b,0.0) }"
    yield "R303", "fn f(b: inout ByteBuf) -> Result(Unit,Int) { return buf_append_float(inout b,1) }"
    yield "R501", "fn f(a: Int, b: Int) -> Int { return a / b }"
    yield "R503", "fn f(a: Int, b: Int) -> Int { return a + b }"


def check_rejections(td, stages):
    bad = td / "bad_math.rain"
    count = 0
    for code, body in invalid_numbers():
        bad.write_text("module Bad\n" + body + "\n")
        check_error(stages, bad, code)
        count += 1
    for code, expr in (("R307", "Math.PI"), ("R301", "LN2_HI"), ("R303", "Math.sin(1)"),
                       ("R309", "Math.pow(1.0)"), ("R402", "Math.quiet_nan()")):
        bad.write_text("module Bad\nimport std.Math\nfn f() -> Float64 { return " + expr + " }\n")
        check_error(stages, bad, code, DEP)
        count += 1
    print("PASS Stage-0/1/2 agree on", count, "Math diagnostic codes and lines")


def check_literals(td, stages, compiler, runtime):
    literals = ["0.0", "-0.0", "1e+0", "1E-309", "1e-9999", "5e-324", "2.4703282292062327e-324",
                "2.4703282292062328e-324", "2.2250738585072014e-308", "1.7976931348623157e308",
                "9007199254740993.0", "9007199254740995.0", "1." + "9" * 125,
                "1.00000000000000011102230246251565404236316680908203125",
                "1.00000000000000011102230246251565404236316680908203126"]
    rng = random.Random(0xDEC1)
    for _ in range(128):
        digits = str(rng.randrange(10**21, 10**22))
        literals.append(f"{digits[0]}.{digits[1:]}E{rng.randint(-330, 307):+d}")
    lines = ["module Literals"]
    for i, literal in enumerate(literals):
        if i % 32 == 0:
            if i:
                lines.append("}")
            lines.append(f'test "decimal group {i // 32}" {{')
        bits = struct.unpack("=q", struct.pack("=d", float(literal)))[0]
        expected = "(-9223372036854775807 - 1)" if bits == -(1 << 63) else str(bits)
        lines.append(f"    expect_eq(float_to_bits({literal}), {expected})")
    lines.append("}")
    source = td / "literals.rain"
    source.write_text("\n".join(lines) + "\n")
    compare_execution(td, stages, compiler, runtime, source, (), [0] * ((len(literals) + 31) // 32))
    print("PASS binary64 rounding against Python for", len(literals), "decimal literals")


def check_imported_constants(td, stages, compiler, runtime):
    folder = td / "numeric_constants"
    folder.mkdir()
    base = folder / "base.rain"
    scale = folder / "scale.rain"
    client = folder / "client.rain"
    base.write_text("""module Base
pub const MINIMUM: Int = -9223372036854775807 - 1
pub const RATE: Float64 = 1.5
pub const NEG: Float64 = -0.0
""")
    scale.write_text("""module Scale
import Base
pub const TOTAL: Float64 = RATE * (1.0 + 2.0)
pub const LAST: Int = MINIMUM -% 1
pub const ZERO: Float64 = NEG * 2.0
""")
    client.write_text("""module Client
import Scale
const PRICE: Float64 = TOTAL + 0.25
const LIMIT: Int = LAST - 1
test "constants survive two interface boundaries" {
    expect(PRICE == 4.75)
    expect_eq(LIMIT, 9223372036854775806)
    expect_eq(float_to_bits(ZERO), -9223372036854775807 - 1)
}
""")
    deps = ("--dep", scale, "--dep", base)
    compare_execution(td, stages, compiler, runtime, client, deps, [0])
    for code, expr in [("R303", "LAST + 1"), ("R303", "TOTAL * 1e308"),
                       ("R303", "TOTAL + LAST")]:
        ty = "Int" if expr == "LAST + 1" else "Float64"
        client.write_text(f"module Client\nimport Scale\nconst BAD: {ty} = {expr}\n")
        check_error(stages, client, code, deps)
    print("PASS imported numeric constants across two interfaces and three invalid initializers")
