import itertools
import json
import os
import posixpath
import runpy
import subprocess

from pr9_contracts import CLI, ROOT, run_json
from stage1_fmt import compare_execution, compile_sanitized


PATH = ROOT / "std/path.rain"
LONG = "abcdefghijklmnopqrstuvwxyz0123456789"
CLIENT = f"""module Client
import std.Path

fn transfer(input: take Bytes) -> Result(Bytes, Int) {{
    return ok(input)
}}

test "heap paths survive transfers, growth and continue" {{
    var path = "{LONG}"
    let original = "{LONG}"
    let copy = try transfer(take original)
    path = unwrap_or(Path.join(read path, "dir/../index.html"), "")
    if bytes_eq(read copy, "") {{
        expect(false)
    }} else if bytes_eq(read copy, "{LONG}") {{
        expect(true)
    }} else {{
        expect(false)
    }}
    expect(bytes_eq(read path, "{LONG}/index.html"))
    for i in 0 .. 12 {{
        with var parts = try list_new(Bytes, 1) {{
            let seg = try bytes_from_slice(str_slice("{LONG}"))
            _ = try list_push(inout parts, take seg)
            _ = try list_push(inout parts, "{LONG}")
            let first = try list_get(read parts, 0)
            expect(bytes_eq(read first, read copy))
            if i < 10 {{
                continue
            }}
            _ = try list_pop(inout parts)
            _ = try list_set(inout parts, 0, "{LONG}/index.html")
            let last = try list_pop(inout parts)
            expect(bytes_eq(read last, read path))
        }} close list_free(take parts)
    }}
}}
"""
SCRIPT = """module Script
import std.Path
fn main() -> Int {
    let p = unwrap_or(Path.join("a/b/c/d/e/f/g/h/i/j/k/l/m/n/o/p/q/r/../lib", "file.ext"), "")
    if bytes_eq(read p, "a/b/c/d/e/f/g/h/i/j/k/l/m/n/o/p/q/lib/file.ext") {
        return 0
    }
    return 1
}
"""
DRIVER = r"""
int main(int argc, char **argv) {
    Rain_Bytes prefix = rain_bytes_lit("src/lib", 7);
    if (argc == 3) {
        Rain_Bytes input = rain_bytes_lit(argv[1], (uint32_t)strlen(argv[1]));
        RainRes_Bytes_PathError result;
        switch (argv[2][0]) {
            case '0': result = rain_fn_clean(&input); break;
            case '1': result = rain_fn_basename(&input); break;
            case '2': result = rain_fn_dirname(&input); break;
            case '3': result = rain_fn_extension(&input); break;
            case '4': result = rain_fn_safe_rel(&input); break;
            case '5': result = rain_fn_join(&prefix, &input); break;
            default: abort();
        }
        if (result.is_ok) {
            rain_bytes_print(&result.ok);
            rain_drop_Bytes(&result.ok);
        } else {
            assert(rain_fn_path_err_code(result.err) == 3);
            puts("OOM");
        }
        rain_drop_Bytes(&input);
        return 0;
    }
    char line[4096];
    while (fgets(line, sizeof(line), stdin)) {
        size_t n = strlen(line);
        assert(n && line[n - 1] == '\n');
        Rain_Bytes input = rain_bytes_lit(line, (uint32_t)(n - 1));
        RainRes_Bytes_PathError results[] = {
            rain_fn_clean(&input), rain_fn_basename(&input), rain_fn_dirname(&input),
            rain_fn_extension(&input), rain_fn_safe_rel(&input), rain_fn_join(&prefix, &input)
        };
        rain_drop_Bytes(&input);
        for (int i = 0; i < 6; ++i) {
            if (results[i].is_ok) {
                rain_bytes_print(&results[i].ok);
                rain_drop_Bytes(&results[i].ok);
            } else {
                assert(i == 4);
                printf("error %lld\n", (long long)rain_fn_path_err_code(results[i].err));
            }
        }
    }
    return 0;
}
"""


def path_vectors():
    parts = ["", ".", "..", "d", "f.txt", ".env", LONG]
    for count in range(1, 5):
        for path in itertools.product(parts, repeat=count):
            yield "/".join(path)
    for width in (23, 24, 255, 256, 512, 513):
        yield "a" * width
    yield "a" * 255 + "/" + "b" * 254 + "/c"
    yield "a" * 255 + "/" + "b" * 255 + "/c"
    yield "/".join([LONG] * 30 + [".."] * 24 + ["x.y.z"])
    yield "back\\slash"


def expected(path):
    clean = posixpath.normpath(("/" if path.startswith("/") else "") + path.lstrip("/"))
    base = posixpath.basename(clean) or "/"
    yield clean
    yield base
    yield posixpath.dirname(clean) or "."
    yield posixpath.splitext(base)[1][1:]
    if not path or len(path) > 512 or "\\" in path or any(len(p) > 255 for p in path.split("/")):
        yield "error 2"
    elif path.startswith("/") or ".." in path.split("/") or clean == ".":
        yield "error 1"
    else:
        yield clean
    yield clean if path.startswith("/") else posixpath.normpath(posixpath.join("src/lib", path))


def path_oracle(td, cache, compiler, driver, runtime, generated):
    source = td / "path_oracle.c"
    binary = source.with_suffix("")
    assert generated.count(b"int main(void)") == 1
    source.write_bytes(generated.replace(b"int main(void)", b"int inline_suite(void)") + DRIVER.encode())
    compile_sanitized(compiler, runtime, source, binary)
    env = dict(os.environ, RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    paths = list(path_vectors())
    result = subprocess.run([binary], input="".join(p + "\n" for p in paths), text=True, env=env,
                            stdout=subprocess.PIPE, check=True, timeout=30)
    actual = result.stdout.splitlines()
    assert len(actual) == 6 * len(paths)
    for i, p in enumerate(paths):
        row = actual[6 * i:6 * i + 6]
        assert row == list(expected(p)), (p, row, list(expected(p)))
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    compile_sanitized(compiler, ([*includes, "-DRAIN_SIM_MODE"], archive), source, binary)

    def run(path, index, answer, mask):
        sim = dict(env, RAIN_SIM_FAULTS="oom", RAIN_SIM_FAULT_MASK=hex(mask))
        r = subprocess.run([binary, path, str(index)], text=True, capture_output=True, env=sim, timeout=10)
        assert r.returncode == 0, (mask, r)
        trace = json.loads(r.stderr.split("RAIN_SIM_TRACE:")[1])
        assert trace["faults"] == int(bool(mask)) and int(trace["mask"], 16) == mask, trace
        assert r.stdout.strip() == ("OOM" if mask else answer), (r, trace)
        return trace

    count = 0
    for index in range(6):
        head = [] if index == 4 else [LONG, ".."]
        path = "/".join(head + ["x"] * 16 + [LONG, ".", "name." + LONG])
        answer = list(expected(path))[index]
        events = run(path, index, answer, 0)["events"]
        ops = {run(path, index, answer, 1 << i)["fired"][0]["op"] for i in range(events)}
        assert {"list_new", "list_grow", "bytes_grow"} <= ops, ops
        count += events
    print("PASS Path against Python on", len(paths), "paths and", count, "allocation failures")


def check_path(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    generated = compare_execution(td, stages, compiler, runtime, PATH, (), [0])
    path_oracle(td, cache, compiler, driver, runtime, generated)
    client = td / "path_client.rain"
    deps = ("--dep", PATH)
    script = td / "path_main.rain"
    script.write_text(SCRIPT)
    for stage in stages:
        c = script.with_suffix(".c")
        binary = script.with_suffix("")
        subprocess.run([stage, "emit", *deps, script, c], check=True, timeout=30)
        subprocess.run([compiler, "-std=c17", "-O1", "-fsanitize=address,undefined", c, "-o", binary],
                       check=True, timeout=60)
        subprocess.run([binary], check=True, timeout=10)
    client.write_text(CLIENT)
    compare_execution(td, stages, compiler, runtime, client, deps, [0])
    assertion = "expect(bytes_eq(read first, read copy))"
    line = CLIENT.split(assertion)[0].count("\n") + 1
    client.write_text(CLIENT.replace(assertion, "expect(false)"))
    compare_execution(td, stages, compiler, runtime, client, deps, [line])
    cases = [
        ("take seg)", "seg)\n            _ = bytes_len(read seg)", "R206"),
        ("take seg)", "take seg)\n            _ = bytes_len(read seg)", "R206"),
        ("take seg)", "read seg)", "R310"),
        ("take seg)", "42)", "R303"),
        ("inout parts, take seg", "read parts, take seg", "R310"),
        ("input: take Bytes", "input: read Bytes", "R106"),
        ("path = unwrap_or", "continue\n    path = unwrap_or", "R306"),
        ("path = unwrap_or", "try bytes_append(inout copy, read path)\n    path = unwrap_or", "R302"),
        ("path = unwrap_or", "try bytes_push_byte(inout path, true)\n    path = unwrap_or", "R303"),
        ("path = unwrap_or", "_ = bytes_byte_at(read path, false)\n    path = unwrap_or", "R303"),
    ]
    for old, new, code in cases:
        assert old in CLIENT
        client.write_text(CLIENT.replace(old, new, 1))
        ref = run_json(*CLI, "check", "--json", client)["diagnostics"][0]
        assert ref["code"] == code, (new, ref)
        for stage in stages:
            result = run_json(stage, "check", *deps, client)
            assert result == dict(ok=False, module="Client", code=code, line=ref["line"]), (new, result)
    print("PASS Stage-0/1/2 agree on Path, heap transfers, failed assertion and", len(cases), "diagnostics")
