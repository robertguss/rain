import itertools
import json
import os
import runpy
import subprocess
from urllib.parse import quote_from_bytes

from pr9_contracts import CLI, ROOT
from stage1_codecs import check_error
from stage1_fmt import compare_execution, compile_sanitized


URL = ROOT / "std/url.rain"
CLIENT = ROOT / "tests/v09/url_client.rain"
DEP = ("--dep", URL)


def check_url(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    generated = compare_execution(td, stages, compiler, runtime, URL, (), [0, 0, 0])
    check_driver(td, cache, compiler, driver, generated)
    compare_execution(td, stages, compiler, runtime, CLIENT, DEP, [0, 0, 0, 0, 0])
    source = CLIENT.read_text()
    broken = td / "broken_url.rain"
    marker = "expect_eq(count, 3)"
    line = source.split(marker)[0].count("\n") + 1
    broken.write_text(source.replace(marker, "expect_eq(count, 12)"))
    compare_execution(td, stages, compiler, runtime, broken, DEP, [0, 0, line, 0, 0])
    print("PASS Url, importing client, borrowed queries, nested break and failing assertion")
    check_standalone(td, compiler, stages)
    check_rejections(td, stages)


DRIVER = r"""
static void component(Rain_Slice raw, Rain_Slice field) {
    uintptr_t base = (uintptr_t)raw.ptr;
    uintptr_t ptr = (uintptr_t)field.ptr;
    assert(ptr >= base && ptr - base <= raw.len);
    assert(field.len <= raw.len - (ptr - base));
    printf(" %u:%u", field.len ? (unsigned)(ptr - base) : 0u, field.len);
}

static void parse_url(Rain_Slice raw) {
    RainRes_UrlView_UrlError p = rain_fn_parse(raw);
    if (!p.is_ok) {
        printf("err %lld\n", (long long)rain_fn_url_err_code(p.err));
        return;
    }
    printf("ok %lld", (long long)p.ok.port);
    component(raw, p.ok.scheme);
    component(raw, p.ok.host);
    component(raw, p.ok.path);
    component(raw, p.ok.query);
    component(raw, p.ok.fragment);
    Rain_Slice key = {(const uint8_t *)"q", 1};
    RainRes_Slice_UrlError found = rain_fn_query_get(&p.ok, key);
    if (found.is_ok) component(raw, found.ok);
    else {
        assert(rain_fn_url_err_code(found.err) == 4);
        printf(" missing");
    }
    putchar('\n');
}

static void convert(Rain_Slice raw, int encode) {
    RainRes_ByteBuf_Int dest = rain_buf_new(1);
    assert(dest.is_ok && rain_buf_push_byte(&dest.ok, '!').is_ok);
    RainRes_Int_UrlError r = encode ? rain_fn_percent_encode(raw, &dest.ok)
                                   : rain_fn_percent_decode(raw, &dest.ok);
    assert(dest.ok.len && dest.ok.data[0] == '!');
    if (!r.is_ok) {
        assert(dest.ok.len == 1);
        printf("err %lld\n", (long long)rain_fn_url_err_code(r.err));
    } else {
        assert(r.ok == dest.ok.len - 1);
        for (uint32_t i = 1; i < dest.ok.len; ++i) printf("%02x", (unsigned)dest.ok.data[i]);
        putchar('\n');
    }
    rain_buf_free(dest.ok);
}

int main(void) {
    uint8_t bytes[16384];
    int op;
    while ((op = getchar()) != EOF) {
        int hi = getchar(), lo = getchar();
        assert(hi >= 0 && lo >= 0);
        size_t size = (size_t)(hi * 256 + lo);
        assert(size <= sizeof(bytes) && fread(bytes, 1, size, stdin) == size);
        Rain_Slice raw = {bytes, (uint32_t)size};
        if (op == 'p') parse_url(raw);
        else convert(raw, op == 'e');
    }
    return 0;
}
"""


def url_cases():
    hosts = ("example.org", "a-b.example.", "127.0.0.1", "[::1]", "[2001:db8::7]",
             "[::ffff:192.0.2.1]", "a" * 63 + ".test")
    authorities = [(scheme, host, port) for scheme, host, port in itertools.product(
        ("http", "HTTPS"), hosts, ("", ":00080", ":65535"))]
    authorities.append(("", "", ""))
    for scheme, host, port in authorities:
        prefix = scheme + "://" + host + port if scheme else ""
        for path, query, fragment in itertools.product(
                ("", "/", "/a%2Fb/c"), ("", "?", "?q", "?q=", "?q=a=b&q=c", "?z=&q=+%00", "?qq=x"),
                ("", "#", "#f?q=y")):
            if not prefix and not path:
                continue
            raw = prefix + path + query + fragment

            def span(offset, field):
                return f"{offset if field else 0}:{len(field)}"

            host_pos = len(scheme) + 3 + int(host.startswith("["))
            qpos = len(prefix) + len(path) + 1
            parts = [span(0, scheme), span(host_pos, host.strip("[]")), span(len(prefix), path),
                     span(qpos, query[1:]), span(qpos + len(query), fragment[1:])]
            found = "missing"
            for field in query[1:].split("&"):
                name, _, value = field.partition("=")
                if name == "q":
                    found = span(qpos + len(field) - len(value), value)
                    break
                qpos += len(field) + 1
            yield raw.encode(), " ".join(["ok", str(int(port[1:] or "0")), *parts, found])
    for code, urls in [
        (1, ["", "x", "//host", "ftp://x", "/a b", "/a\0b", "/x#y#z", "https://a@b",
             "http://[::1::2]/", "http://[::1", "http://256.1.1.1", "http://-x", "http://a..b",
             "http://" + "x" * 64 + ".org"]),
        (2, ["http://a:", "http://a:0", "http://a:65536", "https://[::1]:-1"]),
        (3, ["/bad%", "/bad%0", "/?q=%zz", "/#%2q"]),
    ]:
        for raw in urls:
            yield raw.encode(), f"err {code}"


def packet(op, raw):
    return op + len(raw).to_bytes(2, "big") + raw


def codec_cases():
    for length in [*range(257), 1023, 1024, 1025, 4096]:
        raw = bytes((i * 157 + length) % 256 for i in range(length))
        encoded = quote_from_bytes(raw, safe="").encode()
        yield packet(b"e", raw), encoded.hex()
        yield packet(b"d", encoded), raw.hex()
    for byte in range(256):
        yield packet(b"d", f"+%{byte:02x}".encode()), bytes([43, byte]).hex()
        if byte not in b"0123456789abcdefABCDEF":
            for bad in (bytes([byte, 65]), bytes([49, byte])):
                yield packet(b"d", b"ok%20prefix%" + bad), "err 3"
    for tail in (b"%", b"%a"):
        yield packet(b"d", b"good%00" + tail), "err 3"


def check_driver(td, cache, compiler, driver, generated):
    ref = td / "url_reference.c"
    subprocess.run([driver["ensure_rainc"](cache), "emit-c", "--mode", "test", URL, "-o", ref],
                   check=True, timeout=30)
    urls = [(packet(b"p", raw), want) for raw, want in url_cases()]
    codecs = list(codec_cases())
    inputs = urls + codecs
    data = b"".join(raw for raw, _ in inputs)
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    env = dict(os.environ, RAIN_SIM_FAULTS="oom", RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    for code, prefix in [(ref.read_text(), "rain_Url_"), (generated.decode(), "rain_fn_")]:
        source = td / "url_driver.c"
        binary = source.with_suffix("")
        assert code.count("int main(void)") == 1
        source.write_text(code.replace("int main(void)", "int inline_suite(void)") +
                          DRIVER.replace("rain_fn_", prefix))
        compile_sanitized(compiler, ([*includes, "-DRAIN_SIM_MODE"], archive), source, binary)

        def invoke(body, mask=0):
            result = subprocess.run([binary], input=body, capture_output=True, timeout=20,
                                    env=dict(env, RAIN_SIM_FAULT_MASK=hex(mask)))
            assert result.returncode == 0, result.stderr
            trace = json.loads(result.stderr.split(b"RAIN_SIM_TRACE:")[1])
            assert trace["faults"] == int(bool(mask)), trace
            return result.stdout.decode().splitlines(), trace["events"]

        actual, _ = invoke(data)
        assert len(actual) == len(inputs), (len(actual), len(inputs))
        for line, (raw, want) in zip(actual, inputs):
            assert line == want, (prefix, raw[:128], line[:150], want[:150])
        for op, raw, expected in [(b"e", b"\xff" * 300, b"%FF" * 300),
                                  (b"d", b"%00" * 300, bytes(300))]:
            body = packet(op, raw)
            success, count = invoke(body)
            assert success == [expected.hex()] and count == 3, (success, count)
            for i in range(1, count):
                output, _ = invoke(body, 1 << i)
                assert output == ["err 5"], (i, output)
    print("PASS Url offsets and errors on", len(urls), "URLs,", len(codecs),
          "percent codec cases and 4 allocation failures")


SCRIPT = """module UrlScript
import std.Url

fn code(e: UrlError) -> Int {
    return 1
}

fn run() -> Result(Int, Int) {
    let v = try map_err(Url.parse(str_slice("https://rain.test:443/?q=Rain%20Lang")), code)
    let q = try map_err(Url.query_get(read v, str_slice("q")), code)
    with var buf = try buf_new(1) {
        let n = try map_err(Url.percent_decode(q, inout buf), code)
        if v.port != 443 or not slice_eq(try buf_slice(read buf, 0, n), str_slice("Rain Lang")) {
            return err(2)
        }
        let m = try map_err(Url.percent_encode(str_slice("Rain Lang"), inout buf), code)
        if not slice_eq(try buf_slice(read buf, n, m), q) {
            return err(3)
        }
        return ok(0)
    } close buf_free(take buf)
}

fn main() -> Int {
    return unwrap_or(run(), 1)
}
"""


LIMIT = r"""
#include <assert.h>
int main(int argc, char **argv) {
    assert(!rain_buf_new(16777217).is_ok);
    RainRes_ByteBuf_Int b = rain_buf_new(1);
    assert(b.is_ok && rain_buf_push_byte(&b.ok, 42).is_ok);
    uint8_t *start = b.ok.data;
    assert(!rain_buf_grow(&b.ok, 16777216u));
    assert(b.ok.data == start && b.ok.cap == 1 && b.ok.len == 1 && b.ok.data[0] == 42);
    assert(rain_buf_grow(&b.ok, 16777215u));
    assert(b.ok.cap == 16777216u && b.ok.len == 1 && b.ok.data[0] == 42);
    rain_buf_free(b.ok);
    return script_main(argc, argv);
}
"""


def check_standalone(td, compiler, stages):
    script = td / "url_main.rain"
    script.write_text(SCRIPT)
    reference = td / "url_main_ref"
    subprocess.run([*CLI, "build", "--sanitize", script, "-o", reference], cwd=ROOT,
                   check=True, timeout=60)
    outputs = []
    c = script.with_suffix(".c")
    for stage in stages:
        subprocess.run([stage, "emit", *DEP, script, c], check=True, timeout=30)
        outputs.append(c.read_text())
    assert outputs[0] == outputs[1]
    assert outputs[0].count("int main(") == 1
    c.write_text(outputs[0].replace("int main(", "int script_main(") + LIMIT)
    binary = script.with_suffix("")
    subprocess.run([compiler, "-std=c17", "-O1", "-fsanitize=address,undefined", c, "-o", binary],
                   check=True, timeout=60)
    for program in (reference, binary):
        subprocess.run([program], timeout=10, check=True)
    print("PASS standalone Url query round trip and 16 MiB ByteBuf limit")


PRELUDE = """module Bad
value struct V[r] { x: Slice(r), y: Slice(r) }
value struct P[r] { x: Slice(static), y: Slice(r) }
value struct Fixed { x: Slice(static) }
fn same[r](a: Slice(r), b: Slice(r)) -> Slice(r) { return a }
fn req(a: Slice(static)) -> Int { return slice_len(a) }
"""


def invalid_views():
    yield "R303", 'fn f[r](a: Slice(r)) -> Slice(static) { let s: Slice(r) = str_slice("") return s }'
    for body in ('s = str_slice("")', 'while false { s = str_slice("") }',
                 'for i in 0 .. 0 { s = str_slice("") }'):
        yield "R303", "fn f[r](a: Slice(r)) -> Slice(static) { var s = a " + body + " return s }"
        yield "R104", ('fn f() -> Result(Int, Int) { var a = "abc" var s = try bytes_slice(read a,0,1) '
                       + body + ' a = "def" return ok(slice_len(s)) }')
    yield "R303", "fn f[r](a: Slice(r)) -> Fixed { return Fixed { x: a } }"
    yield "R303", "fn f[r](a: Slice(r)) -> P(r) { return P { x: a, y: a } }"
    yield "R303", "fn f[r](a: P(r), b: Slice(r)) -> P(r) { var p = a p.x = b return p }"
    yield "R303", "fn f[r,s](a: Slice(r), b: Slice(s)) -> Slice(r) { return b }"
    yield "R101", "fn f[r](a: Slice(r)) -> Slice(s) { return a }"
    yield "R303", "fn f[r](a: Slice(r)) -> Slice { return a }"
    yield "R303", "fn f[r,s](a: Slice(r), b: Slice(s)) -> V(r) { return V { x: b, y: b } }"
    yield "R108", "fn f[r,s](a: Slice(r), b: Slice(s)) -> V(r) { return V { x: a, y: b } }"
    yield "R108", "fn f[r,s](a: Slice(r), b: Slice(s)) -> Slice(r) { return same(a, b) }"
    yield "R303", "fn f[r](a: Slice(r)) -> Int { return req(a) }"
    yield "R303", "fn f[r](a: Slice(r)) -> Slice(static) { return a }"
    yield "R303", "fn f[r](a: Slice(r)) -> Int { let v: Slice(static) = a return slice_len(v) }"
    yield "R305", "fn f[r,r](a: Slice(r)) -> Int { return 1 }"
    yield "R303", "fn f[r](a: V) -> Int { return 1 }"
    yield "R101", "fn f[r](a: read Bytes) -> Result(Slice(r), Int) { return bytes_slice(read a,0,1) }"
    yield "R101", ('fn f() -> Result(Slice(static), Int) { let a = "test" '
                   'return bytes_slice(read a,0,1) }')
    yield "R101", 'fn f() -> Slice(static) { let s = "abc" return s[0 .. 0] }'
    yield "R303", "fn f[r,s](a: Slice(r), b: Slice(s)) -> Slice(r) { var x = a x = b return x }"
    yield "R303", ("fn f[r](a: Slice(r)) -> Slice(static) { let v = V { x: a, y: a } "
                   "let V { x: x, y: _ } = v return x }")
    yield "R306", "fn f() -> Int { break return 1 }"
    for fields in ("x: a", "x: a, x: a, y: a", "x: a, x: a"):
        yield "R305", "fn f[r](a: Slice(r)) -> V(r) { return V { " + fields + " } }"
    yield "R504", "fn f[r](a: Slice(r)) -> Int { let x = a[0 .. slice_len(a)] return x[slice_len(a)] }"
    yield "R303", ("fn f[r,s](b: read[r] Bytes, x: Slice(s)) -> Slice(r) { "
                   "return unwrap_or(bytes_slice(read b,0,1), x) }")
    yield "R303", "fn f[r](a: Slice(r)) -> Slice(r) { return a[false .. 0] }"
    yield "R303", "fn f[r](a: Slice(r)) -> Slice(r) { return a[0 .. true] }"
    yield "R504", ("fn f[r](a: Slice(r), hi: Int) -> Slice(r) { var lo = 0 "
                   "if lo <= hi and hi <= slice_len(a) { lo = 500 return a[lo .. hi] } return a }")
    yield "R504", ("fn f[r](a: Slice(r), lo: Int) -> Slice(r) { var hi = slice_len(a) "
                   "if lo >= 0 and lo <= hi { hi = 0 return a[lo .. hi] } return a }")
    for span in ("0 .. 1", "1 .. 0"):
        yield "R504", "fn f[r](a: Slice(r)) -> Slice(r) { return a[" + span + "] }"
    for guard in ("true", "lo <= hi and hi <= slice_len(a)", "lo >= 0 and hi <= slice_len(a)",
                  "lo >= 0 and lo <= hi", "lo >= 0 and lo <= hi and hi <= slice_len(b)",
                  "lo >= 0 and hi <= lo and hi <= slice_len(a)",
                  "lo >= 0 and lo <= hi and slice_len(a) <= hi"):
        yield "R504", ("fn f[r](a: Slice(r), b: Slice(r), lo: Int, hi: Int) -> Slice(r) { if "
                       + guard + " { return a[lo .. hi] } return a }")


def invalid_loans():
    start = 'var a = "abc" let sl = try bytes_slice(read a, 0, 1) '
    for mutation in ("try bytes_push_byte(inout a, 42)", 'a = "def"', "let b = a"):
        code = "R105" if mutation == "let b = a" else "R104"
        yield code, start + mutation + " return ok(slice_len(sl))"
    view = start + "let v = V { x: sl, y: sl } "
    yield "R104", view + 'a = "123" return ok(slice_len(v.x))'
    yield "R104", view + 'let V { x: x, y: _ } = v a = "123" return ok(slice_len(x))'
    yield "R104", start + 'let sub = sl[0 .. slice_len(sl)] a = "xyz" return ok(slice_len(sub))'
    yield "R104", start + ("for i in 0 .. 2 { _ = slice_len(sl) "
                           "try bytes_push_byte(inout a,42) } return ok(0)")
    yield "R104", start + "for c in sl { try bytes_push_byte(inout a,42) } return ok(0)"
    yield "R104", view + 'for c in v.x { a = "xyz" } return ok(1)'
    yield "R104", start + 'for c in sl[0 .. slice_len(sl)] { a = "xyz" } return ok(1)'
    temporary = 'var a = "abc" for c in try bytes_slice(read a,0,2) '
    yield "R104", temporary + '{ a = "xyz" } return ok(1)'
    yield "R105", temporary + "{ let z = a } return ok(1)"
    result = 'var a = "abc" let r = bytes_slice(read a, 0, 2) '
    yield "R104", result + "try bytes_push_byte(inout a,33) return ok(slice_len(try r))"
    yield "R104", result + ('match r { ok(s) => { a = "def" return ok(slice_len(s)) } '
                            'err(_) => { return err(1) } }')
    yield "R303", ('var a = "abc" let r = unwrap_or(bytes_slice(read a,0,2), str_slice("")) '
                   'return ok(slice_len(r))')
    yield "R101", ('var x = str_slice("") if true { let a = "test" '
                   'x = try bytes_slice(read a,0,2) } return ok(slice_len(x))')
    yield "R101", 'let x = try bytes_slice("foo",0,1) return ok(slice_len(x))'
    for code, action in (("R107", "try buf_append_slice(inout a, s) return ok(0)"),
                         ("R104", "buf_clear(inout a) return ok(slice_len(s))")):
        yield code, ("with var a = try buf_new(8) { let s = try buf_slice(read a,0,0) "
                     + action + " } close buf_free(take a)")
    yield "R201", "while true { let b = try buf_new(8) break } return ok(1)"
    yield "R208", ("let b = try buf_new(1) while true { buf_free(take b) break } "
                   "buf_free(take b) return ok(0)")


def invalid_clients():
    yield "R303", ("fn wrong[r,s](url: read UrlView(r), key: Slice(s)) -> Result(Slice(s), UrlError)"
                   " { return Url.query_get(read url, key) }")
    yield "R101", ('fn escape() -> Result(UrlView(static), UrlError) { let owner = "/" '
                   'return Url.parse(owner[0 .. 0]) }')
    parse = "let v = try map_err(Url.parse(try bytes_slice(read a,0,7)),code)\n"
    for code, body in [
        ("R104", "let sl = try buf_slice(read b,0,0)\n_ = try map_err(Url.percent_encode(sl, inout b), code)"),
        ("R107", "try buf_append_slice(inout b,try buf_slice(read b,0,0))"),
        ("R104", parse + "try bytes_push_byte(inout a, 33)\n_ = slice_len(v.host)"),
        ("R105", parse + 'let q = try map_err(Url.query_get(read v, str_slice("x")),code)\n'
                         'let c = a\n_ = slice_len(q)'),
    ]:
        yield code, ('fn code(e: UrlError) -> Int { return 1 }\nfn f() -> Result(Unit,Int) {\n'
                     'var a = "/?x=abc"\nwith var b = try buf_new(2) {\n' + body
                     + '\n} close buf_free(take b)\nreturn ok(())\n}')


def check_rejections(td, stages):
    bad = td / "bad_url.rain"
    count = 0
    for code, source in invalid_views():
        bad.write_text(PRELUDE + source + "\n")
        check_error(stages, bad, code)
        count += 1
    for code, body in invalid_loans():
        bad.write_text(PRELUDE + "fn f() -> Result(Int, Int) {\n" + body + "\n}\n")
        check_error(stages, bad, code)
        count += 1
    for code, source in invalid_clients():
        bad.write_text("module Bad\nimport std.Url\n" + source + "\n")
        check_error(stages, bad, code, DEP)
        count += 1
    print("PASS Stage-0/1/2 agree on", count, "Url diagnostic codes and lines")
