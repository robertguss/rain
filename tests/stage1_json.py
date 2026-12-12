import json
import os
import random
import runpy
import struct
import subprocess

from pr9_contracts import CLI, ROOT, run_json
from stage1_codecs import UTF8, check_error
from stage1_fmt import compare_execution, compile_sanitized


JSON = ROOT / "std/json.rain"
CLIENT = ROOT / "tests/v09/json_client.rain"
DEP = ("--dep", UTF8)
DEPS = ("--dep", JSON, *DEP)


def check_json(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    generated = compare_execution(td, stages, compiler, runtime, JSON, DEP, [0, 0])
    compare_execution(td, stages, compiler, runtime, CLIENT, DEPS, [0, 0, 0, 0, 0, 0])
    broken = td / "broken_json.rain"
    source = CLIENT.read_text()
    marker = "expect_eq(n, 123)"
    assert source.count(marker) == 1
    line = source.split(marker)[0].count("\n") + 1
    broken.write_text(source.replace(marker, "expect_eq(n, 124)"))
    compare_execution(td, stages, compiler, runtime, broken, DEPS, [0, 0, line, 0, 0, 0])
    print("PASS Json, imported client, owned records, loop exits and failing assertion")
    check_rejections(td, stages)
    check_driver(td, cache, compiler, driver, generated)
    check_owned_copies(td, cache, driver, runtime, compiler, stages)
    check_standalone(td, compiler, stages)


DRIVER = r"""
static void round_trip(Rain_Slice input) {
    RainRes_JsonDoc_JsonError doc = rain_fn_parse(input);
    if (!doc.is_ok) {
        printf("err %lld\n", (long long)rain_fn_json_err_code(doc.err));
        return;
    }
    RainRes_ByteBuf_Int out = rain_buf_new(1);
    if (!out.is_ok) {
        rain_fn_free_doc(doc.ok);
        puts("err 9");
        return;
    }
    RainRes_Unit_JsonError encoded = rain_fn_encode(&doc.ok, &out.ok);
    rain_fn_free_doc(doc.ok);
    if (!encoded.is_ok) {
        printf("err %lld\n", (long long)rain_fn_json_err_code(encoded.err));
    } else {
        fputs("ok ", stdout);
        assert(fwrite(out.ok.data, 1, out.ok.len, stdout) == out.ok.len);
        putchar('\n');
    }
    rain_buf_free(out.ok);
}

int main(void) {
    uint8_t input[65536];
    int first;
    while ((first = getchar()) != EOF) {
        int second = getchar();
        assert(second >= 0);
        uint32_t size = (unsigned)first * 256 + (unsigned)second;
        assert(fread(input, 1, size, stdin) == size);
        round_trip((Rain_Slice){ input, size });
    }
    return 0;
}
"""


def examples():
    rng = random.Random(0x5A17)
    alphabet = '\x00\f\b\n\r\t"\\ ~éह水😃'
    atoms = [None, True, False, 0, -0.0, 1.5, -7e-40, 1e200, 2**51,
             *("x" * n for n in (0, 1, 22, 23, 24, 25, 1023, 1024, 1025, 4096)),
             "".join(chr(n) for n in range(128)), alphabet]

    def generate(depth):
        if not depth or rng.randrange(3) == 0:
            if rng.randrange(2):
                return rng.choice(atoms)
            return "".join(rng.choices(alphabet, k=rng.randrange(40)))
        if rng.randrange(2):
            return [generate(depth - 1) for _ in range(rng.randrange(5))]
        return {str(i) + rng.choice(alphabet): generate(depth - 1) for i in range(rng.randrange(5))}

    for value in [*atoms, list(range(257)), {"key" * 14 + str(i): "a" * 64 for i in range(65)},
                  *(generate(4) for _ in range(350))]:
        raw = json.dumps(value, ensure_ascii=rng.choice([True, False])).encode()
        yield raw, True
    for n in (1, 16, 63, 64, 65, 66):
        yield b"[" * n + b"0" + b"]" * n, n <= 64
    for raw in (b"", b"{", b"[[", b"1.", b"-", b"01", b"-.2", b"1e", b"1e+", b"true 0",
                b"nullnull", b"[1,]", b"[1 0]", b'{"a":}', b'{"a":1,}', b'{"a" 1}',
                b'"\n"', b'"\\x20"', b'"\\u12xy"', b'"\\ud800"', b'"\\udc00"', b'"\\ud800\\u0041"'):
        yield raw, False
    for bad in (b"\x80", b"\xc0\x80", b"\xe0\x80\x80", b"\xf0\x90", b"\xed\xa0\x80", b"\xf4\x90\x80\x80"):
        yield b'"' + bad + b'"', False
        yield b'{"' + bad + b'":null}', False


def normalized(raw):
    def number(token):
        return float(token) or 0.0

    return json.dumps(json.loads(raw, parse_int=number, parse_float=number), allow_nan=False)


def packet(raw):
    return struct.pack(">H", len(raw)) + raw


def check_driver(td, cache, compiler, driver, generated):
    rainc = driver["ensure_rainc"](cache)
    iface, _ = driver["ensure_iface"](rainc, td, UTF8, [], set())
    reference = td / "json_reference.c"
    utf8 = td / "json_utf8.c"
    subprocess.run([rainc, "emit-c", "--mode", "lib", UTF8, "-o", utf8], check=True, timeout=30)
    subprocess.run([rainc, "emit-c", "--mode", "test", "-I", iface, JSON, "-o", reference],
                   check=True, timeout=30)
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    env = dict(os.environ, RAIN_SIM_FAULTS="oom", RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    cases = list(examples())
    data = b"".join(packet(raw) for raw, _ in cases)
    baseline = None
    fault_sites = []
    for code, prefix, extra in [(reference.read_text(), "rain_Json_", [utf8]),
                                (generated.decode(), "rain_fn_", [])]:
        source = td / "json_driver.c"
        binary = source.with_suffix("")
        assert code.count("int main(void)") == 1
        source.write_text(code.replace("int main(void)", "int inline_suite(void)") +
                          DRIVER.replace("rain_fn_", prefix))
        compile_sanitized(compiler, ([*includes, "-DRAIN_SIM_MODE", *extra], archive), source, binary)

        def invoke(body, mask=0):
            return simulate(binary, env, body, mask)

        lines, _ = invoke(data)
        assert len(lines) == len(cases), (len(lines), len(cases))
        for i, ((raw, valid), line) in enumerate(zip(cases, lines)):
            if baseline is not None:
                assert baseline[i] == line, (raw[:100], baseline[i][:100], line[:100])
            if valid:
                assert line.startswith(b"ok "), (raw[:120], line[:120])
                assert normalized(line[3:]) == normalized(raw), (raw[:120], line[:120])
            else:
                assert line in [b"err 1", b"err 2", b"err 3", b"err 4", b"err 5"], (raw, line)
        baseline = lines
        sites = []
        for value in [{"key" * 20: ["value" * 30, True, 0.5]}, list(range(18)),
                      {str(i): i for i in range(10)}]:
            body = packet(json.dumps(value).encode())
            result, trace = invoke(body)
            count = trace["events"]
            assert result[0].startswith(b"ok ") and 5 < count <= 64, (result, count)
            for i in range(count):
                output, failure = invoke(body, 1 << i)
                sites.append(failure["fired"][0])
                assert output == [b"err 9"], (prefix, value, i, output)
        fault_sites.append(sites)
        print("PASS", prefix, len(cases), "Json inputs and", len(sites), "allocation failures")
    assert fault_sites[0] == fault_sites[1], fault_sites
    assert {"list_new", "list_grow"} <= {site["op"] for site in fault_sites[0]}


SCRIPT = r"""module JsonScript
import std.Json

fn code(e: JsonError) -> Int {
    return 1
}

fn run() -> Result(Int, Int) {
    let input = str_slice("{\"k\":[1.25,true,\"a heap string with a long tail\"]}")
    with doc = try map_err(Json.parse(input), code) {
        let array = try map_err(Json.obj_get(read doc, Json.root_idx(read doc), "k"), code)
        let index = try map_err(Json.arr_get(read doc, array, 2), code)
        let value_at = try map_err(Json.get_node(read doc, index), code)
        match value_at {
            JsonVal.JStr(s) => {
                if not bytes_eq(read s, "a heap string with a long tail") {
                    return err(2)
                }
            }
            _ => { return err(3) }
        }
        with var out = try buf_new(1) {
            try map_err(Json.encode(read doc, inout out), code)
            if not slice_eq(input, try buf_slice(read out, 0, buf_len(read out))) {
                return err(4)
            }
        } close buf_free(take out)
    } close Json.free_doc(take doc)
    return ok(0)
}

fn main() -> Int {
    return unwrap_or(run(), 1)
}
"""


def check_standalone(td, compiler, stages):
    script = td / "json_main.rain"
    script.write_text(SCRIPT)
    reference = td / "json_main_ref"
    subprocess.run([*CLI, "build", "--sanitize", script, "-o", reference], cwd=ROOT,
                   check=True, timeout=60)
    outputs = []
    c = script.with_suffix(".c")
    for stage in stages:
        subprocess.run([stage, "emit", *DEPS, script, c], check=True, timeout=30)
        outputs.append(c.read_bytes())
    assert outputs[0] == outputs[1]
    binary = script.with_suffix("")
    subprocess.run([compiler, "-std=c17", "-O1", "-fsanitize=address,undefined", c, "-lm", "-o", binary],
                   check=True, timeout=60)
    for program in (reference, binary):
        subprocess.run([program], timeout=10, check=True)
    print("PASS standalone Json parse, lookup, encode and qualified cleanup")


TYPES = """module Invalid
derive(Eq)
enum E { Text(Bytes), Nil, Pair(Bytes, Int, Bytes) }
struct Entry { key: Bytes, index: Int }
"""


def rejections():
    for code, body in [
        ("R106", "fn f(e: read E) -> Int { match e { _ => { return 1 } } }"),
        ("R206", "fn f(e: take E) -> Unit { match e { _ => {} } _ = e }"),
        ("R106", "fn f(b: read Bytes) -> E { return E.Text(b) }"),
        ("R206", "fn f(b: take Bytes) -> E { let x = E.Text(b) _ = b return x }"),
        ("R206", "fn f(b: take Bytes) -> E { return E.Pair(b, 1, b) }"),
        ("R206", "fn f(xs: inout List(E), e: take E) -> Unit { _ = list_push(inout xs, e) _ = e }"),
        ("R206", "fn f(xs: inout List(E), e: take E) -> Unit { _ = list_set(inout xs, 0, e) _ = e }"),
        ("R106", "fn f(e: read E) -> E { return e }"),
        ("R206", 'fn f() -> Unit { let e = E.Text("x") let q = e _ = e }'),
        ("R206", "fn f(b: take Bytes) -> Entry { let x = Entry { key: b, index: 0 } _ = b return x }"),
        ("R106", "fn f(b: read Bytes) -> Entry { return Entry { key: b, index: 0 } }"),
        ("R106", "fn f(x: read Entry) -> Entry { return x }"),
        ("R206", "fn f(x: take Entry) -> Unit { let other = x _ = x }"),
        ("R206", "fn f(x: take E) -> Unit { match x { E.Text(b) => { _ = b _ = b } _ => {} } }"),
        ("R208", "fn f(e: take E) -> Unit { for i in 0 .. 2 { match e { _ => {} } } }"),
        ("R106", "fn f(xs: read List(E)) -> Unit { for x in read xs { match x { _ => {} } } }"),
        ("R305", "fn f(s: take Entry) -> Unit { let Entry {index: _} = s }"),
        ("R106", "fn f(s: read Entry) -> Unit { let Entry {key: a, index: _} = s }"),
        ("R305", 'fn f() -> Entry { return Entry { key: "abc" } }'),
        ("R305", 'fn f() -> Entry { return Entry { key: "abc", key: "abc", index: 1 } }'),
        ("R206", "fn f(e: take E, b: Bool) -> E { if b { _ = e } return e }"),
        ("R206", 'fn f() -> Result(E,Int) { let v = ok(E.Text("bee")) let x = try v return v }'),
        ("R303", "fn f() -> E { return E.Text(3) }"),
        ("R309", 'fn f() -> E { return E.Pair("a", 1) }'),
        ("R303", "fn f(e: take E) -> Unit { match e { E.Text(x) => { _ = x +% 2 } _ => {} } }"),
        ("R504", "fn f[r](s: Slice(r), i: Int, j: Int) -> Slice(r) { "
                 "if i < 0 or j > slice_len(s) { return s } return s[i .. j] }"),
        ("R504", "fn f[r](s: Slice(r), i: Int, j: inout Int) -> Slice(r) { "
                 "if i < 0 or j < i or j > slice_len(s) { return s } j = 0 return s[i .. j] }"),
        ("R504", "fn f[r](s: Slice(r), i: inout Int, j: Int) -> Slice(r) { "
                 "if i < 0 or j < i or j > slice_len(s) { return s } i = 5 return s[i .. j] }"),
        ("R504", "fn f[r](s: Slice(r), i: Int, j: Int) -> Slice(r) { "
                 "if i < 0 or j > i or j > slice_len(s) { return s } return s[i .. j] }"),
    ]:
        yield TYPES + body + "\n", code, ()
    for code, close in [
        ("R002", "Json.free_doc(doc)"),
        ("R204", "Json.free_doc(take wrong)"),
        ("R204", "Json.unknown(take doc)"),
        ("R204", "Json.json_oom(take doc)"),
        ("R204", "Missing.free_doc(take doc)"),
        ("R204", "Json.root_idx(take doc)"),
        ("R204", "list_free(take doc)"),
        ("R204", "buf_free(take doc)"),
    ]:
        yield ('module Bad\nimport std.Json\nfn f() -> Result(Unit, JsonError) {\n'
               '    with doc = try Json.parse(str_slice("1")) {\n        return ok(())\n'
               '    } close ' + close + '\n}\n'), code, DEPS
    for code, body in [
        ("R201", 'let doc = try Json.parse(str_slice("1")) return ok(())'),
        ("R206", 'let doc = try Json.parse(str_slice("1")) Json.free_doc(take doc) '
                 'Json.free_doc(take doc) return ok(())'),
        ("R205", 'with doc = try Json.parse(str_slice("1")) { Json.free_doc(take doc) '
                 'return ok(()) } close Json.free_doc(take doc)'),
        ("R303", 'let doc = try Json.parse("1") Json.free_doc(take doc) return ok(())'),
        ("R402", '_ = Json.json_oom(1) return ok(())'),
    ]:
        yield "module Bad\nimport std.Json\nfn f() -> Result(Unit, JsonError) {\n" + body + "\n}\n", code, DEPS


def check_rejections(td, stages):
    bad = td / "invalid_json.rain"
    programs = list(rejections())
    for source, code, deps in programs:
        bad.write_text(source)
        check_error(stages, bad, code, deps)
    bad.write_text(TYPES + "struct Box { inner: E }\n")
    assert run_json(*CLI, "check", "--json", bad)["ok"]
    for stage in stages:
        blocked = run_json(stage, "check", bad)
        assert (blocked.get("code"), blocked.get("line")) == ("R307", 5), blocked
    print("PASS Json, owned payload and subslice diagnostics for", len(programs), "invalid programs")


def simulate(binary, env, body, mask):
    result = subprocess.run([binary], input=body, capture_output=True, timeout=30,
                            env=dict(env, RAIN_SIM_FAULT_MASK=hex(mask)))
    assert result.returncode == 0, result.stderr[:2400]
    trace = json.loads(result.stderr.split(b"RAIN_SIM_TRACE:")[1])
    assert trace["faults"] == int(bool(mask)), trace
    return result.stdout.splitlines(), trace


COPIES = """module Copies
derive(Eq)
enum Item { Empty, Pair(Bytes, Int, Bytes) }

fn pair() -> Item {
    return Item.Pair("the first field occupies heap memory", 1, "the last field also occupies heap memory")
}

fn probe() -> Result(Int, Int) {
    with var xs = try list_new(Item, 1) {
        _ = try list_push(inout xs, pair())
        _ = try list_push(inout xs, pair())
        let item = try list_get(read xs, 0)
        _ = try list_set(inout xs, 0, Item.Empty)
        let other = try list_pop(inout xs)
        if not Eq.eq(read item, read other) {
            return err(3)
        }
        return ok(42)
    } close list_free(take xs)
}

test "copy stays valid after replacement" {
    expect_eq(try probe(), 42)
}
"""


def check_owned_copies(td, cache, driver, runtime, compiler, stages):
    path = td / "copies.rain"
    path.write_text(COPIES)
    generated = compare_execution(td, stages, compiler, runtime, path, (), [0])
    ref = td / "copies_reference.c"
    subprocess.run([driver["ensure_rainc"](cache), "emit-c", "--mode", "test", path, "-o", ref],
                   check=True, timeout=30)
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    env = dict(os.environ, RAIN_SIM_FAULTS="oom", RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    operations = []
    for code, prefix in [(ref.read_text(), "rain_Copies_"), (generated.decode(), "rain_fn_")]:
        c = td / "owned_driver.c"
        binary = c.with_suffix("")
        assert code.count("int main(void)") == 1
        c.write_text(code.replace("int main(void)", "int inline_suite(void)") + """
int main(void) {
    RainRes_Int_Int r = """ + prefix + """probe();
    printf("%lld\\n", (long long)(r.is_ok ? r.ok : -r.err));
    return 0;
}
""")
        compile_sanitized(compiler, ([*includes, "-DRAIN_SIM_MODE"], archive), c, binary)
        output, trace = simulate(binary, env, b"", 0)
        assert output == [b"42"] and trace["events"] == 4, (output, trace)
        sites = []
        for i in range(4):
            output, trace = simulate(binary, env, b"", 1 << i)
            assert output == [b"-2"], (prefix, i, output)
            sites.append(trace["fired"][0]["op"])
        operations.append(sites)
    assert operations[0] == operations[1], operations
    print("PASS owned list allocation, growth and rollback at both heap fields")
