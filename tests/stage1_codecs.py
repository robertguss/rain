import base64
import os
import random
import runpy
import struct
import subprocess
import tempfile

from pr9_contracts import CLI, ROOT, run_json
from stage1_fmt import compare_execution, compile_sanitized


UTF8 = ROOT / "std/utf8.rain"
BASE64 = ROOT / "std/base64.rain"


UTF8_DRIVER = """
int main(void) {
    uint8_t bytes[4];
    for (uint32_t scalar = 0; scalar <= 0x10ffff; ++scalar) {
        if (scalar >= 0xd800 && scalar < 0xe000) continue;
        int width = getchar();
        assert(width >= 1 && width <= 4);
        size_t size = (size_t)width;
        assert(fread(bytes, 1, size, stdin) == size);
        Rain_Slice s = { bytes, (uint32_t)width };
        RainRes_Utf8Step_Utf8Error step = rain_fn_next_rune(s, 0);
        assert(step.is_ok);
        assert(step.ok.rune == scalar);
        assert(step.ok.next_offset == width);
        for (uint32_t shorter = 1; shorter < (uint32_t)width; ++shorter) {
            Rain_Slice prefix = { bytes, shorter };
            assert(!rain_fn_is_valid(prefix));
        }
    }
    for (uint32_t width = 1; width <= 2; ++width) {
        for (uint32_t i = 0; i < (1u << (width * 8)); ++i) {
            bytes[0] = (uint8_t)i;
            bytes[1] = (uint8_t)(i >> 8);
            int expected = getchar();
            assert(expected >= 0);
            Rain_Slice s = { bytes, width };
            RainRes_Int_Utf8Error count = rain_fn_count(s);
            assert(count.is_ok == (expected != 255));
            assert(rain_fn_is_valid(s) == count.is_ok);
            if (count.is_ok) assert(count.ok == expected);
        }
    }
    assert(getchar() == EOF);
    return 0;
}
"""


BASE64_DRIVER = """
int main(void) {
    uint8_t raw[4096], encoded[5464];
    RainRes_ByteBuf_Int init = rain_buf_new(1);
    assert(init.is_ok);
    Rain_ByteBuf out = init.ok;
    for (uint32_t size = 0; size <= sizeof(raw); ++size) {
        assert(fread(raw, 1, size, stdin) == size);
        Rain_Slice input = { raw, size };
        for (int url = 0; url < 2; ++url) {
            int lo = getchar();
            int hi = getchar();
            assert(lo >= 0 && hi >= 0);
            uint32_t n = (uint32_t)(lo + hi * 256);
            assert(n <= sizeof(encoded));
            assert(fread(encoded, 1, n, stdin) == n);
            rain_buf_clear(&out);
            RainRes_Int_Base64Error enc = url ? rain_fn_encode_url(input, &out)
                                               : rain_fn_encode(input, &out);
            assert(enc.is_ok && enc.ok == n);
            assert(out.len == n && memcmp(out.data, encoded, n) == 0);
            rain_buf_clear(&out);
            Rain_Slice text = { encoded, n };
            RainRes_Int_Base64Error dec = url ? rain_fn_decode_url(text, &out)
                                               : rain_fn_decode(text, &out);
            assert(dec.is_ok && dec.ok == size);
            assert(out.len == size && memcmp(out.data, raw, size) == 0);
        }
    }
    rain_buf_free(out);
    assert(getchar() == EOF);
    return 0;
}
"""


def unicode_vectors(stream):
    for scalar in range(0x110000):
        if not 0xD800 <= scalar < 0xE000:
            encoded = chr(scalar).encode()
            stream.write(bytes([len(encoded)]) + encoded)
    for width in (1, 2):
        for n in range(1 << (8 * width)):
            try:
                count = len(n.to_bytes(width, "little").decode())
            except UnicodeDecodeError:
                count = 255
            stream.write(bytes([count]))


def base64_vectors(stream):
    rng = random.Random(291)
    for n in range(4097):
        raw = rng.randbytes(n)
        stream.write(raw)
        for encoded in (base64.b64encode(raw), base64.urlsafe_b64encode(raw).rstrip(b"=")):
            stream.write(struct.pack("<H", len(encoded)) + encoded)


def check_oracle(td, compiler, runtime, module, generated):
    driver, vectors = {
        UTF8: (UTF8_DRIVER, unicode_vectors),
        BASE64: (BASE64_DRIVER, base64_vectors),
    }[module]
    source = td / f"{module.stem}_oracle.c"
    binary = source.with_suffix("")
    assert generated.count(b"int main(void)") == 1
    source.write_bytes(generated.replace(b"int main(void)", b"int inline_suite(void)") +
                       driver.encode())
    compile_sanitized(compiler, runtime, source, binary)
    env = dict(os.environ, RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    with tempfile.TemporaryFile() as stream:
        vectors(stream)
        stream.seek(0)
        subprocess.run([binary], stdin=stream, env=env, check=True, timeout=90)
    print("PASS Stage-1/2 generated", module.stem, "against Python")


def utf8_client(path):
    vectors = [chr(n).encode() for n in (
        0, 1, 127, 128, 2047, 2048, 0xD7FF, 0xE000, 0xFFFF, 0x10000, 0x10FFFF
    )]
    vectors += [b"", "aé€😀".encode(), bytes(range(16))]
    vectors += [bytes.fromhex(h) for h in (
        "80", "bf", "c080", "c1bf", "c2", "c27f", "e09fbf", "eda080", "edbfbf",
        "e282", "e282c0", "f08fbfbf", "f4908080", "f5808080", "f09f98", "ff", "61ff"
    )]
    lines = ["""module Utf8Client

import std.Utf8

fn count[r](s: Slice(r)) -> Int {
    return unwrap_or(Utf8.count(s), -1)
}

fn head[r](s: Slice(r), scalar: Int, width: Int) -> Bool {
    match Utf8.next_rune(s, 0) {
        ok(step) => {
            return step.rune == scalar and step.next_offset == width
        }
        err(_) => {
            return width == 0
        }
    }
}

test "strict Unicode scalar boundaries" {
    with var b = try buf_new(16) {"""]
    for i, raw in enumerate(vectors):
        lines.append("        buf_clear(inout b)")
        for byte in raw:
            lines.append(f"        try buf_push_byte(inout b, {byte})")
        lines.append(f"        let s{i} = try buf_slice(read b, 0, {len(raw)})")
        try:
            decoded = raw.decode("utf-8")
        except UnicodeDecodeError:
            lines.append(f"        expect(not Utf8.is_valid(s{i}))")
            lines.append(f"        expect_eq(count(s{i}), -1)")
        else:
            scalar = ord(decoded[0]) if decoded else 0
            width = len(decoded[:1].encode())
            lines.append(f"        expect(Utf8.is_valid(s{i}))")
            lines.append(f"        expect_eq(count(s{i}), {len(decoded)})")
            lines.append(f"        expect(head(s{i}, {scalar}, {width}))")
    lines += ["    } close buf_free(take b)", "}", ""]
    path.write_text("\n".join(lines))
    return len(vectors)


def base64_client(path):
    raw = bytes(range(256))
    standard = base64.b64encode(raw).decode()
    url = base64.urlsafe_b64encode(raw).decode().rstrip("=")
    path.write_text(f"""module Base64Client

import std.Base64

fn encode() -> Int {{
    return 256
}}

test "all byte values and both alphabets" {{
    with var raw = try buf_new(1) {{
        for i in 0 .. encode() {{
            try buf_push_byte(inout raw, i)
        }}
        let input = try buf_slice(read raw, 0, 256)
        with var out = try buf_new(1) {{
            let normal = str_slice("{standard}")
            let url = str_slice("{url}")
            expect_eq(unwrap_or(Base64.encode(input, inout out), -1), {len(standard)})
            expect(slice_eq(try buf_slice(read out, 0, buf_len(read out)), normal))
            buf_clear(inout out)
            expect_eq(unwrap_or(Base64.encode_url(input, inout out), -1), {len(url)})
            expect(slice_eq(try buf_slice(read out, 0, buf_len(read out)), url))
            buf_clear(inout out)
            expect_eq(unwrap_or(Base64.decode(normal, inout out), -1), 256)
            expect(slice_eq(try buf_slice(read out, 0, 256), input))
            buf_clear(inout out)
            expect_eq(unwrap_or(Base64.decode_url(url, inout out), -1), 256)
            expect(not is_ok(Base64.decode(str_slice("QUJDZh=="), inout out)))
            expect_eq(buf_len(read out), 256)
            expect(slice_eq(try buf_slice(read out, 0, 256), input))
        }} close buf_free(take out)
    }} close buf_free(take raw)
}}
""")


def check_rejections(td, stages):
    bad = td / "invalid_codec.rain"
    cases = [
        (UTF8, "s[offset]", "s[n]", "R504"),
        (UTF8, "s[offset]", "s[true]", "R303"),
        (UTF8, "offset < 0 or offset >= n", "offset >= n", "R504"),
        (UTF8, "i3 >= n", "i3 > n", "R504"),
        (UTF8, "s0.rune", "s0.missing", "R305"),
        (UTF8, "rune: b0,", "rune: true,", "R303"),
        (UTF8, "err(_) =>", "ok(_) =>", "R312"),
        (UTF8, "expect_eq(s0.rune, 65)", "expect_eq(s0.rune, true)", "R303"),
        (BASE64, "16777216", "true", "R303"),
        (BASE64, "MAX_BUFFER: Int", "MAX_BUFFER: Bool", "R303"),
        (BASE64, "n > MAX_BUFFER", "n > UNKNOWN", "R301"),
        (BASE64, "group >> 18", "group >> false", "R303"),
        (BASE64, "group & 255", "group & true", "R303"),
        (BASE64, "for c in input", "for c in 1", "R303"),
        (BASE64, "for i in 0 .. digits", "for i in true .. digits", "R303"),
        (BASE64, "for i in 0 .. digits", "for i in 0 .. digits +% 1", "R504"),
        (BASE64, "used = used +% 1", "used = true", "R303"),
    ]
    for module, old, new, code in cases:
        source = module.read_text()
        assert old in source
        bad.write_text(source.replace(old, new, 1))
        check_error(stages, bad, code)
    bad.write_text("""module Bad
fn wrong[r](s: Slice(r), t: Slice(r), i: Int) -> Int {
    if i >= 0 and i < slice_len(s) {
        return t[i]
    }
    return 0
}
""")
    check_error(stages, bad, "R504")
    ownership = [
        ("let b = try buf_new(1) for i in 0 .. 2 { buf_free(take b) }", "R208"),
        ("let b = try buf_new(1) while false { buf_free(take b) }", "R208"),
        ("let x = buf_new(1) _ = is_ok(x)", "R201"),
        ("_ = is_ok(buf_new(1))", "R201"),
        ("let x = buf_new(1) _ = unwrap_err_or(x, 0)", "R201"),
        ("let x = buf_new(1) let y = x let b = try x buf_free(take b)", "R206"),
        ("for i in 0 .. 2 { i = 1 }", "R302"),
    ]
    for body, code in ownership:
        bad.write_text("module Bad\nfn f() -> Result(Unit, Int) {\n" + body + "\nreturn ok(())\n}\n")
        check_error(stages, bad, code)
    bad.write_text("module Unsupported\nconst WIDTH: Int = 2 +% 1\n")
    assert run_json(*CLI, "check", "--json", bad)["ok"]
    for stage in stages:
        actual = run_json(stage, "check", bad)
        assert not actual["ok"] and actual["code"] == "R002" and actual["line"] == 2, actual
    print("PASS Stage-0/1/2 agree on", len(cases) + 1 + len(ownership),
          "codec and ownership diagnostic codes and lines")


def check_error(stages, bad, code, deps=()):
    ref = run_json(*CLI, "check", "--json", bad)
    assert not ref["ok"] and ref["diagnostics"][0]["code"] == code, (code, ref)
    line = ref["diagnostics"][0]["line"]
    for stage in stages:
        actual = run_json(stage, "check", *deps, bad)
        assert not actual["ok"] and (actual["code"], actual["line"]) == (code, line), (ref, actual)


def check_codecs(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    utf8 = td / "utf8_client.rain"
    base = td / "base64_client.rain"
    count = utf8_client(utf8)
    base64_client(base)
    broken = td / "bad_rune.rain"
    source = UTF8.read_text()
    line = next(i for i, s in enumerate(source.splitlines(), 1) if "expect_eq(s3.rune" in s)
    broken.write_text(source.replace("s3.rune, 128512", "s3.rune, 128513", 1))
    for source, dep, codes in [
        (ROOT / "tests/v09/stage1_flow.rain", (), [0, 0, 0, 0]),
        (UTF8, (), [0]),
        (BASE64, (), [0, 0]),
        (utf8, ("--dep", UTF8), [0]),
        (base, ("--dep", BASE64), [0]),
        (broken, (), [line]),
    ]:
        generated = compare_execution(td, stages, compiler, runtime, source, dep, codes)
        if source in (UTF8, BASE64):
            check_oracle(td, compiler, runtime, source, generated)
    print("PASS Utf8 and Base64, imported clients,", count, "UTF-8 vectors and both alphabets")
    check_rejections(td, stages)
