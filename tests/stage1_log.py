import itertools
import json
import os
import runpy
import subprocess

from pr9_contracts import CLI, ROOT
from stage1_codecs import UTF8, check_error
from stage1_fmt import compare_execution, compile_sanitized


LOG = ROOT / "std/log.rain"
CLIENT = ROOT / "tests/v09/log_client.rain"
DEPS = ("--dep", LOG, "--dep", UTF8)
HOOK = """
static int writes, fail_write;
static int64_t record_write(const Rain_Bytes *text) {
    ++writes;
    if (fail_write) return fail_write == 1 ? -1 : 1;
    return rain_stdio_write(text);
}
"""
DRIVER = r"""
int main(int argc, char **argv) {
    assert(argc == 3);
    char data[8192];
    size_t n = fread(data, 1, sizeof(data), stdin);
    size_t split = (size_t)atoi(argv[1]);
    assert(split <= n && n < sizeof(data));
    Rain_Bytes level = rain_bytes_lit(data, (uint32_t)split);
    Rain_Bytes msg = rain_bytes_lit(data + split, (uint32_t)(n - split));
    int mode = atoi(argv[2]);
    if (!mode) {
        RainRes_ByteBuf_Int dest = rain_buf_new(1);
        assert(dest.is_ok && rain_buf_push_byte(&dest.ok, '!').is_ok);
        RainRes_Unit_LogError r = rain_fn_write_event(&level, &msg, INT64_MIN, INT64_MAX, &dest.ok);
        if (!r.is_ok) {
            assert(dest.ok.len == 1 && dest.ok.data[0] == '!');
            assert(r.err.tag == 0 || r.err.tag == 2);
            printf("error %d\n", (int)r.err.tag);
        }
        fwrite(dest.ok.data, 1, dest.ok.len, stdout);
        rain_buf_free(dest.ok);
    } else {
        g_rain_caps.clock_h = RAIN_CAP_MOCK;
        g_rain_mock_clock_ms = 4321;
        g_rain_caps.stdio_h = RAIN_CAP_OS;
        fail_write = mode - 1;
        RainRes_Int_LogError r = rain_fn_emit_stdio(&level, &msg, INT64_MIN, INT64_MAX);
        if (r.is_ok) {
            assert(writes == 1 && !fail_write);
            printf("sent %lld\n", (long long)r.ok);
        } else {
            assert(writes == (r.err.tag == 1));
            if (writes) assert(fail_write && rain_fn_log_err_code(r.err) == 1);
            printf("error %d\n", (int)r.err.tag);
        }
    }
    rain_drop_Bytes(&level);
    rain_drop_Bytes(&msg);
    return 0;
}
"""


def quoted(data):
    parts = (f"\\u{ord(c):04x}" if ord(c) < 32 else json.dumps(c, ensure_ascii=False)[1:-1]
             for c in data.decode("utf-8"))
    return '"' + "".join(parts) + '"'


def expected(level, msg, mode):
    try:
        event = ('{"level":' + quoted(level) + ',"msg":' + quoted(msg) +
                 ',"req_id":-9223372036854775808,"latency_ms":9223372036854775807')
    except UnicodeDecodeError:
        return b"error 0\n" + (b"" if mode else b"!")
    if not mode:
        return b"!" + event.encode() + b"}\n"
    if mode > 1:
        return b"error 1\n"
    line = event.encode() + b',"timestamp_ms":1700000004321}'
    return line + f"\nsent {len(line)}\n".encode()


def exercise(binary):
    env = dict(os.environ, RAIN_SIM_FAULTS="oom", RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")

    def invoke(level, msg, mode, mask=0):
        result = subprocess.run([binary, str(len(level)), str(mode)], input=level + msg,
                                capture_output=True, timeout=10, env=dict(env, RAIN_SIM_FAULT_MASK=hex(mask)))
        assert result.returncode == 0, (level, msg, mode, mask, result)
        trace = json.loads(result.stderr.split(b"RAIN_SIM_TRACE:")[1])
        assert trace["faults"] == int(bool(mask)) and int(trace["mask"], 16) == mask, trace
        want = expected(level, msg, mode)
        if mask:
            want = b"error 2\n" + (b"" if mode else b"!")
        assert result.stdout == want, (mode, mask, result.stdout, want)
        return trace["events"]

    messages = [b"", bytes(range(128)), b'"\\\n', "é雪🌧".encode(), b"\\n\\u0000",
                b"\x80", b"\xc0\x80", b"\xe2\x82", b"\xed\xa0\x80", b"\xf4\x90\x80\x80"]
    messages += [b"x" * n for n in (22, 23, 24, 127, 128, 129, 1023, 1024, 1025, 4096)]
    failures = 0
    for mode in (0, 1):
        for data in messages:
            invoke(b"info", data, mode)
            invoke(data, b"event", mode)
        args = (b"trace", b"\x01" * 200, mode)
        count = invoke(*args)
        first = 0 if mode else 1
        assert first + 2 < count < 64, count
        for bit in range(first, count):
            invoke(*args, 1 << bit)
            failures += 1
    for mode in (2, 3):
        invoke(b"info", b"event", mode)
    return failures


def check_records(td, cache, compiler, driver, generated):
    rainc = driver["ensure_rainc"](cache)
    iface, _ = driver["ensure_iface"](rainc, td, UTF8, [], set())
    reference = td / "reference.c"
    utf8 = td / "utf8_lib.c"
    subprocess.run([rainc, "emit-c", "--mode", "lib", UTF8, "-o", utf8], check=True, timeout=30)
    subprocess.run([rainc, "emit-c", "--mode", "test", "-I", iface, LOG, "-o", reference],
                   check=True, timeout=30)
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    failures = []
    for code, prefix, extra in [(reference.read_text(), "rain_Log_", [utf8]),
                                (generated.decode(), "rain_fn_", [])]:
        header = '#include "rain_rt.h"'
        assert code.count(header) == code.count("int main(void)") == 1
        source = td / "log_driver.c"
        binary = source.with_suffix("")
        code = code.replace("int main(void)", "int inline_suite(void)")
        code = code.replace("rain_stdio_write(", "record_write(").replace(header, header + HOOK)
        source.write_text(code + DRIVER.replace("rain_fn_", prefix))
        compile_sanitized(compiler, ([*includes, "-DRAIN_SIM_MODE", *extra], archive), source, binary)
        failures.append(exercise(binary))
    assert failures[0] == failures[1], failures
    print("PASS Log records, invalid UTF-8, short and failed writes and", failures[0], "allocation failures")


SCRIPT = """module LogScript
import std.Log

fn emit() -> Result(Int, LogError) with Clock, Stdio {
    return Log.emit_stdio("info", "rain", 7, 0)
}

fn main() -> Int {
    handle Clock with MockClock {
        handle Clock with OsClock {
            if clock_wall_ms() <= 0 {
                return 3
            }
        }
        handle Stdio with OsStdio {
            handle Stdio with MockStdio {
                let sent = unwrap_or(emit(), -1)
                if sent <= 0 or sent != stdio_mock_len() {
                    return 1
                }
            }
            if unwrap_or(emit(), -1) <= 0 {
                return 2
            }
        }
    }
    return 0
}
"""


def check_standalone(td, compiler, stages):
    script = td / "log_main.rain"
    script.write_text(SCRIPT)
    reference = td / "log_main_ref"
    subprocess.run([*CLI, "build", "--sanitize", script, "-o", reference], cwd=ROOT,
                   check=True, timeout=60)
    outputs = []
    for stage in stages:
        c = script.with_suffix(".c")
        subprocess.run([stage, "emit", *DEPS, script, c], check=True, timeout=30)
        outputs.append(c.read_bytes())
    assert outputs[0] == outputs[1]
    binary = script.with_suffix("")
    subprocess.run([compiler, "-std=c17", "-O1", "-fsanitize=address,undefined", c, "-o", binary],
                   check=True, timeout=60)
    for program in (reference, binary):
        result = subprocess.run([program], capture_output=True, timeout=10, check=True)
        assert result.stdout == (b'{"level":"info","msg":"rain","req_id":7,"latency_ms":0,'
                                 b'"timestamp_ms":1700000001000}\n'), result
    print("PASS standalone Log restores MockClock and OsStdio after nested handlers")


def check_layouts(td, stages, compiler, runtime):
    def arguments(xs):
        return "(" + ", ".join(xs) + ")" if xs else ""

    variants = []
    arms = []
    cases = []
    for width in range(5):
        for types in itertools.product(("Int", "Bool", "Float64"), repeat=width):
            name = f"V{len(variants)}"
            fields = [f"x{i}" for i in range(width)]
            values = [{"Int": str(i + 7), "Bool": "true", "Float64": str(i + 1.25)}[ty]
                      for i, ty in enumerate(types)]
            alternative = values.copy()
            if width:
                alternative[-1] = {"Int": "-3", "Bool": "false", "Float64": "-3.5"}[types[-1]]
            variants.append(name + arguments(types))
            fields_ok = [x if ty == "Bool" else f"{x} == {v}" for ty, x, v in zip(types, fields, values)]
            arms.append(f"        Shape.{name}{arguments(fields)} => {{ return {' and '.join(fields_ok) or 'true'} }}")
            v = f"Shape.{name}{arguments(values)}"
            if width == 1:
                v = v[:-1] + ",)"
            checks = [f"    expect(valid({v}))"]
            checks.append(f"    expect(Eq.eq(read {v}, read {v}))")
            if width:
                alt = f"Shape.{name}{arguments(alternative)}"
                checks.append(f"    expect(not Eq.eq(read {v}, read {alt}))")
                checks.append(f"    expect(not valid({alt}))")
            cases.append("\n".join(checks))
    path = td / "scalar_shapes.rain"
    for start in range(0, len(variants), 32):
        group = slice(start, start + 32)
        source = ("module ScalarShapes\n\nderive(Eq)\nenum Shape {\n    " +
                  ",\n    ".join(variants[group]) + "\n}\n\nfn valid(s: Shape) -> Bool {\n    match s {\n" +
                  "\n".join(arms[group]) + '\n    }\n}\n\ntest "all scalar payload shapes" {\n' +
                  "\n".join(cases[group]) + "\n}\n")
        path.write_text(source)
        compare_execution(td, stages, compiler, runtime, path, (), [0])
    print("PASS construction, matching and equality for", len(variants), "scalar payload layouts")

    path.write_text("""module NumericVariants
derive(Eq)
enum Number {
    None,
    I(Int),
    Real(Float64),
    Pair(Float64, Bool, Int, Float64)
}

fn bits(n: Number) -> Int {
    match n {
        Number.None => { return 0 }
        Number.I(x) => { return x }
        Number.Real(x) => { return float_to_bits(x) }
        Number.Pair(x, b, i, y) => {
            if b { return float_to_bits(x) }
            return float_to_bits(y)
        }
    }
}

enum Color {
    Red,
    Blue
}

fn real_or(n: Number, other: Float64) -> Float64 {
    match n {
        Number.Real(x) => { return x }
        _ => { return other }
    }
}

fn next(c: inout Int) -> Color {
    c +%= 1
    return Color.Blue
}

test "wildcards respect source order and evaluate the scrutinee once" {
    expect(real_or(Number.Real(1.25), 0.0) == 1.25)
    expect(real_or(Number.None, -2.0) == -2.0)
    expect(real_or(Number.Pair(1.0, true, 3, 4.5), 7.0) == 7.0)
    var c = 0
    match next(inout c) {
        Color.Red => { c +%= 100 }
        _ => { c +%= 2 }
    }
    expect_eq(c, 3)
    match next(inout c) {
        _ => { c +%= 4 }
        Color.Blue => { c +%= 100 }
    }
    expect_eq(c, 8)
    match next(inout c) {
        _ => { c +%= 1 }
    }
    expect_eq(c, 10)
}

test "match preserves bits and derived equality uses Rain float equality" {
    let nan = 0.0 / 0.0
    let inf = 1.0 / 0.0
    let min = -9223372036854775807 - 1
    expect_eq(bits(Number.Real(-0.0)), min)
    expect_eq(bits(Number.Pair(-0.0, true, 2, inf)), min)
    expect_eq(bits(Number.Pair(nan, false, 1, inf)), float_to_bits(inf))
    expect_eq(bits(Number.Real(float_from_bits(1))), 1)
    expect_eq(bits(Number.I(min)), min)
    expect(Eq.eq(read Number.Real(-0.0), read Number.Real(0.0)))
    expect(Eq.eq(read Number.Pair(nan, true, 5, -0.0), read Number.Pair(-nan, true, 5, 0.0)))
    expect(not Eq.eq(read Number.Real(nan), read Number.Real(inf)))
    expect(not Eq.eq(read Number.Real(inf), read Number.Real(-inf)))
    expect(not Eq.eq(read Number.I(min), read Number.I(0)))
    expect(not Eq.eq(read Number.I(0), read Number.Real(0.0)))
    expect(not Eq.eq(read Number.None, read Number.Real(0.0)))
}

test "numeric variants survive list growth and result extraction" {
    with var xs = try list_new(Number, 1) {
        _ = try list_push(inout xs, Number.Real(-0.0))
        _ = try list_push(inout xs, Number.Pair(3.5, false, 9, 7.125))
        expect_eq(bits(try list_get(read xs, 0)), -9223372036854775807 - 1)
        expect_eq(bits(try list_pop(inout xs)), float_to_bits(7.125))
    } close list_free(take xs)
}
""")
    compare_execution(td, stages, compiler, runtime, path, (), [0, 0, 0])
    print("PASS ordered wildcard arms, mixed numeric variants, signed zeros, subnormals, infinities and NaNs")


def check_rejections(td, stages):
    cases = [
        ("_ = E.B", "R309"),
        ("_ = E.B()", "R309"),
        ("_ = E.B(true)", "R303"),
        ("_ = E.B(1, 2)", "R309"),
        ("_ = E.A(1)", "R309"),
        ("_ = E.C", "R305"),
        ("_ = E {}", "R307"),
        ("_ = Missing.Foo(5)", "R307"),
        ("_ = E.B(\n        true)", "R303"),
        ("_ = E.B(false, 2)", "R309"),
        ("_ = E.B(1, 2, 3, 4, 5)", "R003"),
        ("_ = Number.Real(1)", "R303"),
        ("_ = Number.Real(false)", "R303"),
        ("_ = Number.Real(1.0, 2.0)", "R309"),
        ("_ = E.B(1.0)", "R303"),
        ("_ = Multi.Pair(1, 2)", "R303"),
        ("_ = Multi.Pair(1)", "R309"),
        ("match e {}", "R002"),
        ("match e { E.A => {} E.A => {} _ => {} }", "R312"),
        ("match e { _ => { let n = true +% 1 } }", "R303"),
        ("match e { E.B(x) => {} _ => { _ = x } }", "R301"),
        ("match e { E.A() => {} E.B(n) => {} }", "R002"),
        ("match e { E.A => {} E.B() => {} }", "R002"),
        ("match e { E.A => {} E.B(n,) => {} }", "R002"),
        ("match e { E.A => {} E.B(a, b, c, d, f) => {} }", "R003"),
        ("match m { Multi.Pair(_, b) => { b = true } }", "R302"),
        ("match m { Multi.Pair(_, b) => { _ = b +% 1 } }", "R303"),
        ("match e { E.B => {} E.A => {} }", "R309"),
        ("match e { E.A(x) => {} E.B(y) => {} }", "R309"),
        ("match e { E.B(x, y) => {} E.A => {} }", "R309"),
        ("match e { E.B(z) => {} E.A => {} } _ = z", "R301"),
        ("match e { E.B(z) => {} }", "R312"),
        ("match e { E.B(z) => {} E.B(c) => {} E.A => {} }", "R312"),
        ("match e { E.B(z) => {} E.A => { _ = z } }", "R301"),
        ("match e { E.B(z) => { if z {} } E.A => {} }", "R304"),
        ("_ = clock_wall_ms()", "R501"),
        ("_ = stdio_mock_len()", "R501"),
        ("_ = stdio_write(read s)", "R501"),
        ("_ = now()", "R501"),
        ("handle Stdio with MockStdio { _ = now() }", "R501"),
        ("handle Clock with MockClock { _ = now() }\n    _ = now()", "R501"),
        ("handle Clock with MockClock { _ = clock_wall_ms(1) }", "R309"),
        ("handle Stdio with MockStdio { _ = stdio_mock_len(1) }", "R309"),
        ("handle Stdio with MockStdio { _ = stdio_write(1) }", "R303"),
        ("handle Stdio with MockStdio { _ = stdio_write() }", "R309"),
        ("handle Stdio with MockStdio { _ = stdio_write(inout s) }", "R310"),
        ("handle Stdio with MockStdio { _ = stdio_write(take s) }", "R310"),
        ("handle Clock with MockEnv {}", "R501"),
        ("handle Stdio with MockClock {}", "R501"),
    ]
    bad = td / "bad_log.rain"
    for body, code in cases:
        bad.write_text("module BadLog\nderive(Eq) enum E { A, B(Int) }\n"
                       "fn now() -> Int with Clock { return clock_wall_ms() }\n"
                       "enum Number { Real(Float64) }\nenum Multi { Pair(Int, Bool) }\n"
                       "fn f(e: E, m: Multi, s: read Bytes) -> Int {\n    " + body + "\n    return 0\n}\n")
        check_error(stages, bad, code)
    declarations = [("A()", "R002"), ("A(Int,)", "R002"), ("A(Int, Int, Int, Int, Bool)", "R003")]
    declarations.append((",\n".join(f"V{i}(Float64)" for i in range(33)), "R003"))
    for variant, code in declarations:
        bad.write_text(f"module BadLog\nenum Many {{ {variant} }}\n")
        check_error(stages, bad, code)
    shadowed = [
        ("clock_wall_ms()", "clock_wall_ms()"),
        ("stdio_mock_len()", "stdio_mock_len()"),
        ("stdio_write(x: take Bytes)", "stdio_write(take s)"),
    ]
    for signature, call in shadowed:
        bad.write_text(f"module BadLog\nfn {signature} -> Int {{ return 0 }}\n"
                       f"fn check_it(s: take Bytes) -> Int {{\n    return {call}\n}}\n")
        check_error(stages, bad, "R501")
    total = len(cases) + len(declarations) + len(shadowed)
    print("PASS Stage-0/1/2 agree on", total, "Log diagnostic codes and lines")


def check_log(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    generated = compare_execution(td, stages, compiler, runtime, LOG, ("--dep", UTF8), [0, 0])
    check_records(td, cache, compiler, driver, generated)
    compare_execution(td, stages, compiler, runtime, CLIENT, DEPS, [0, 0, 0])
    broken = td / "broken_log.rain"
    source = CLIENT.read_text()
    marker = "expect_eq(unpack(x), low)"
    line = source.split(marker)[0].count("\n") + 1
    broken.write_text(source.replace(marker, "expect_eq(unpack(x), high)"))
    compare_execution(td, stages, compiler, runtime, broken, DEPS, [line, 0, 0])
    check_standalone(td, compiler, stages)
    check_layouts(td, stages, compiler, runtime)
    check_rejections(td, stages)
    check_capabilities(td, stages, compiler, runtime)


CAPABILITIES = r'''module CapabilityTests

fn shifted(msg: read Bytes) -> Int with Stdio {
    let written = stdio_write(read msg)
    return written - 9223372036854775807
}

test "mock file and environment own independent copies" {
    handle Files with MockFiles {
        handle Env with MockEnv {
            let path = "/virtual/capabilities"
            let key = "RAIN_CAPABILITIES"
            let original = "a message long enough to require heap storage"
            env_mock_set(read key, read original)
            let from_env = try env_get(read key)
            expect_eq(try file_write(read path, read from_env), bytes_len(read original))
            try file_sync(read path)
            env_mock_set(read key, "replacement")
            let from_disk = try file_read(read path)
            _ = try file_write(read path, "replacement")
            expect_eq(Ord.cmp(read from_disk, read original), 0)
            expect_eq(Ord.cmp(read from_env, read original), 0)
        }
    }
    handle Stdio with MockStdio {
        expect_eq(shifted(""), -9223372036854775807)
    }
}
'''


def check_capabilities(td, stages, compiler, runtime):
    example = ROOT / "examples/os_capabilities.rain"
    compare_execution(td, stages, compiler, runtime, example, (), [0])
    path = td / "capabilities.rain"
    path.write_text(CAPABILITIES)
    compare_execution(td, stages, compiler, runtime, path, (), [0])
    path.write_text(CAPABILITIES.replace("return written - 9223372036854775807",
                                         "return written - 9223372036854775807 - 1"))
    check_error(stages, path, "R503")
    for code, effects, call in [
        ("R501", "", 'env_get("x")'),
        ("R501", "", 'file_read("x")'),
        ("R309", " with Env", 'env_mock_set("x")'),
        ("R309", " with Files", "file_sync()"),
        ("R303", " with Env", 'env_mock_set("x", 1)'),
        ("R303", " with Files", 'file_write("x", true)'),
        ("R310", " with Files", "file_read(take x)"),
    ]:
        path.write_text("module BadCapabilities\nfn bad(x: Bytes) -> Unit" +
                        effects + " {\n    _ = " + call + "\n}\n")
        check_error(stages, path, code)
    print("PASS five OS capabilities, heap-backed mock copies and output failure bounds")
