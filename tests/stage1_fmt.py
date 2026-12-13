import os
import runpy
import subprocess

from pr9_contracts import CLI, ROOT, run_json


FMT = ROOT / "std/fmt.rain"
CLIENT = ROOT / "tests/v09/fmt_client.rain"
DEPENDENCY = ("--dep", FMT)
EXTRA = """
fn propagate(x: Int) -> Result(Int, FmtError) {
    let sum = try map_err(add_checked(x, 1), map_buf_err)
    return ok(sum)
}

test "map_err changes only the error and preserves the success" {
    let success = map_err(add_checked(3, 4), map_buf_err)
    expect(unwrap_or(success, 0) == 7)
    let overflow = map_err(add_checked(9223372036854775807, 1), map_buf_err)
    let first = unwrap_err_or(overflow, FmtError.Oom)
    expect(fmt_err_code(first) == 1)
    let zero = map_err(div_checked(1, 0), map_buf_err)
    let second = unwrap_err_or(zero, FmtError.BufferFull)
    expect(fmt_err_code(second) == 2)
    expect(Eq.eq(read first, read FmtError.BufferFull))
    expect(not Eq.eq(read first, read second))
    expect(unwrap_or(propagate(6), 0) == 7)
    let failure = unwrap_err_or(propagate(9223372036854775807), FmtError.Oom)
    expect(Eq.eq(read failure, read FmtError.BufferFull))
}
"""


def compile_sanitized(compiler, runtime, c, binary):
    includes, archive = runtime
    subprocess.run([compiler, "-std=c17", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-function", "-Wno-unused-variable", "-pthread",
                    "-O1", "-fsanitize=address,undefined", *includes, c, archive,
                    "-lm", "-o", binary], cwd=ROOT, check=True, timeout=60)


def driver_binaries(module, source, generated, driver, compiler, runtime, rainc):
    c = source.with_suffix(".c")
    binary = c.with_suffix("")
    subprocess.run([rainc, "emit-c", "--mode", "test", source, "-o", c], check=True, timeout=30)
    for code, prefix in [(c.read_text(), f"rain_{module}_"), (generated.decode(), "rain_fn_")]:
        assert code.count("int main(void)") == 1
        c.write_text(code.replace("int main(void)", "int inline_suite(void)") +
                     driver.replace("rain_fn_", prefix))
        compile_sanitized(compiler, runtime, c, binary)
        yield binary, prefix


def compare_execution(td, stages, compiler, runtime, source, dep, expected):
    reference = run_json(*CLI, "test", "--json", "--sanitize", source)
    assert [t["code"] for t in reference["tests"]] == expected, reference
    assert reference["ok"] == (not any(expected)), reference
    generated = []
    env = dict(os.environ, RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    for i, stage in enumerate(stages):
        assert run_json(stage, "check", *dep, source)["ok"]
        c = td / f"{source.stem}-{i}.c"
        binary = c.with_suffix("")
        subprocess.run([stage, "emit-tests", *dep, source, c], cwd=ROOT, env=env,
                       check=True, timeout=30)
        generated.append(c.read_bytes())
        assert b'#include "rain_rt.h"' in generated[-1]
        compile_sanitized(compiler, runtime, c, binary)
        result = subprocess.run([binary], text=True, capture_output=True, env=env, timeout=15)
        assert result.returncode == int(any(expected)), (source, result)
        assert list(map(int, result.stdout.splitlines())) == expected, (source, result)
    assert generated[0] == generated[1], source
    return generated[0]


def compare_rejections(td, stages, extended):
    bad = td / "bad.rain"
    call = "Fmt.resp_int(inout buf, -42)"
    cases = [
        (FMT, "return append_crlf(inout b)", "return ok(1)", "R303"),
        (FMT, "return append_crlf(inout b)", "return err(2)", "R303"),
        (FMT, "if code == 2", "if code == true", "R303"),
        (FMT, "if code == 2", "if code", "R304"),
        (FMT, "if code == 2", "if code +% true == 2", "R303"),
        (FMT, "if code == 2", "if not code", "R303"),
        (FMT, "if code == 2", "if true and code", "R303"),
        (FMT, "if code == 2", "if true or code", "R303"),
        (FMT, "if code == 2", "if code *% false == 2", "R303"),
        (FMT, "if code == 2", "if -true == 2", "R303"),
        (FMT, "if code == 2", "while code", "R304"),
        (extended, "derive(Eq)", "", "R315"),
        (extended, "read first, read FmtError.BufferFull", "read first, read 0", "R303"),
        (extended, "read first, read FmtError.BufferFull", "inout first, read FmtError.BufferFull", "R310"),
        (FMT, "FmtError.Oom => {\n            return 2\n        }", "", "R312"),
        (FMT, "FmtError.Oom =>", "FmtError.BufferFull =>", "R312"),
        (FMT, "return FmtError.Oom", "return FmtError.Wrong", "R305"),
        (FMT, "s), map_buf_err)", "s), fmt_err_code)", "R303"),
        (FMT, "try map_err(buf_push_byte(inout b, 43), map_buf_err)",
         "try buf_push_byte(inout b, 43)", "R306"),
        (FMT, "let v: Bytes", "let v: Int", "R303"),
        (FMT, 'expect(slice_eq(sl2, str_slice("pre:k=hello\\n")))', "expect(7)", "R303"),
        (CLIENT, call, "Other.resp_int(inout buf, -42)", "R401"),
        (CLIENT, call, "Fmt.map_buf_err(1)", "R402"),
        (CLIENT, call, "Fmt.unknown(inout buf, -42)", "R402"),
        (CLIENT, call, "resp_int(inout buf, -42)", "R308"),
        (CLIENT, call, "Fmt.resp_int(inout buf, true)", "R303"),
        (CLIENT, call, "Fmt.resp_int(inout buf)", "R309"),
        (CLIENT, call, "Fmt.resp_int(read buf, -42)", "R310"),
    ]
    for path, old, new, code in cases:
        text = path.read_text()
        assert old in text
        bad.write_text(text.replace(old, new, 1))
        ref = run_json(*CLI, "check", "--json", bad)["diagnostics"][0]
        assert ref["code"] == code, (old, ref)
        dep = DEPENDENCY if path == CLIENT else ()
        for stage in stages:
            result = run_json(stage, "check", *dep, bad)
            assert not result["ok"] and result["code"] == code, (new, result)
            assert result["line"] == ref["line"], (new, ref, result)
    print("PASS Stage-0/1/2 agree on", len(cases), "Fmt and client diagnostic codes and lines")


def check_fmt(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    extended = td / "extended.rain"
    extended.write_text(FMT.read_text() + EXTRA)
    damaged = td / "damaged.rain"
    text = FMT.read_text()
    line = next(i for i, ln in enumerate(text.splitlines(), 1) if 'str_slice("+PONG' in ln)
    damaged.write_text(text.replace('str_slice("+PONG', 'str_slice("+WRONG', 1))
    broken_client = td / "broken_client.rain"
    client = CLIENT.read_text()
    failed_line = next(i for i, ln in enumerate(client.splitlines(), 1) if 'str_slice("$24' in ln)
    broken_client.write_text(client.replace('str_slice("$24', 'str_slice("$25', 1))
    empty = td / "empty.rain"
    empty.write_text("module Empty\nimport std.Fmt\n")
    output = td / "empty.c"
    for stage in stages:
        result = subprocess.run([stage, "emit-tests", *DEPENDENCY, empty, output],
                                cwd=ROOT, timeout=30)
        assert result.returncode == 2 and not output.exists(), result
        missing = run_json(stage, "check", CLIENT)
        assert not missing["ok"] and missing["code"] == "R401" and missing["line"] == 3, missing
    for source, dep, codes in [
        (FMT, (), [0]),
        (CLIENT, DEPENDENCY, [0, 0]),
        (broken_client, DEPENDENCY, [0, failed_line]),
        (extended, (), [0, 0]),
        (damaged, (), [line]),
    ]:
        compare_execution(td, stages, compiler, runtime, source, dep, codes)
    print("PASS Stage-1/2 generated C matches for Fmt, client, typed errors and failing assertion")
    compare_rejections(td, stages, extended)
