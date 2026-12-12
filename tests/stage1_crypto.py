import hashlib
import hmac
import json
import os
import runpy
import struct
import subprocess

from pr9_contracts import CLI, ROOT
from stage1_codecs import check_error
from stage1_fmt import compare_execution, compile_sanitized


CRYPTO = ROOT / "std/crypto.rain"
CLIENT = ROOT / "tests/v09/crypto_client.rain"
DEP = ("--dep", CRYPTO)


def check_crypto(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    generated = compare_execution(td, stages, compiler, runtime, CRYPTO, (), [0])
    compare_execution(td, stages, compiler, runtime, CLIENT, DEP, [0, 0, 0])
    broken = td / "broken_crypto.rain"
    source = CLIENT.read_text()
    marker = "expect_eq(c, 2)"
    assert source.count(marker) == 1
    line = source.split(marker)[0].count("\n") + 1
    broken.write_text(source.replace(marker, "expect_eq(c, 1)"))
    compare_execution(td, stages, compiler, runtime, broken, DEP, [0, line, 0])
    print("PASS Crypto, importing client, indexed stores, evaluation order and failing assertion")
    check_rejections(td, stages)
    check_driver(td, cache, compiler, driver, generated)
    check_standalone(td, compiler, stages)


def check_rejections(td, stages):
    bad = td / "invalid_crypto.rain"
    base = """module Bad
fn shrink(xs: inout List(Int)) -> Int {
    _ = list_pop(inout xs)
    return 1
}
fn bad(xs: inout List(Int), ys: read List(Int), b: inout ByteBuf, i: Int) -> Unit {
"""
    cases = [
        ("R504", "xs[i] = 3"),
        ("R504", "if i < list_len(read xs) { xs[i] = 3 }"),
        ("R504", "if i >= 0 and i <= list_len(read xs) { xs[i] = 3 }"),
        ("R504", "if i >= 0 and i < list_len(read ys) { xs[i] = 3 }"),
        ("R303", "if list_len(read xs)>0 { xs[true] = 1 }"),
        ("R303", "if list_len(read xs)>0 { xs[0] = false }"),
        ("R302", "if list_len(read ys)>0 { ys[0] = 3 }"),
        ("R503", "if list_len(read xs)>0 { xs[0] += 1 }"),
        ("R504", "let a = xs[i]"),
        ("R504", "if list_len(read xs)>0 { let x = xs[-1] }"),
        ("R504", "if list_len(read xs)>1 { xs[~(-1)] = 7 }"),
        ("R504", "let n = list_len(read xs) if n >= 64 { xs[64] = 0 }"),
        ("R504", "if list_len(read xs)>0 { xs[0] = 0 } else { xs[0] = 0 }"),
        ("R504", "if list_len(read xs)>0 { let j = xs[0] } let j = xs[0]"),
        ("R504", "for j in 0 .. list_len(read xs) { xs[j] = 0 _ = list_pop(inout xs) }"),
        ("R504", "if list_len(read xs)>0 { for j in 0 .. 2 { for k in 0 .. 2 { "
                 "let a = xs[0] } _ = list_pop(inout xs) } }"),
        ("R504", "if list_len(read xs)>0 { for j in 0 .. 2 { _ = list_pop(inout xs) } "
                 "let a = xs[0] }"),
        ("R504", "if i >= 0 and i < list_len(read xs) and i < list_len(read ys) { "
                 "_ = list_pop(inout xs) let a = xs[i] }"),
        ("R504", "let n = buf_len(read b) buf_clear(inout b) let s = b[0..n]"),
        ("R303", "let a = ~true"),
        ("R303", "let a = ~1.0"),
        ("R504", "let n = list_len(read xs) _ = list_pop(inout xs) if n>0 { xs[0] = 0 }"),
        ("R504", "if list_len(read xs)>0 { _ = list_pop(inout xs) xs[0] = 0 }"),
        ("R504", "if list_len(read xs)>0 { for j in 0 .. 5 { xs[0] = 0 _ = list_pop(inout xs) } }"),
        ("R504", "if list_len(read xs)>0 { xs[0] = shrink(inout xs) }"),
        ("R504", "if list_len(read xs)>0 { if i>0 { _ = list_pop(inout xs) } xs[0] = 0 }"),
        ("R104", "for j, a in read xs { xs[j] = a }"),
        ("R504", "if list_len(read xs)>0 { xs[0] = xs[i] }"),
        ("R504", "let a = b[i]"),
        ("R504", "if buf_len(read b)>0 { buf_clear(inout b) let a = b[0] }"),
        ("R504", "let n = buf_len(read b) buf_clear(inout b) if n > 0 { let a = b[0] }"),
        ("R504", "if i >= 0 and i < list_len(read xs) { _ = shrink(inout xs) let a = xs[i] }"),
        ("R504", "if list_len(read xs)>0 { let j = xs[shrink(inout xs) & 0] }"),
    ]
    for code, body in cases:
        bad.write_text(base + body + "\n}\n")
        check_error(stages, bad, code)
    imported = [
        ("R303", 'let a = Crypto.sha256("abc")'),
        ("R309", 'let a = Crypto.hmac_sha256(str_slice("abc"))'),
        ("R303", 'let a = Crypto.ct_eq(str_slice("abc"), 1)'),
    ]
    for code, body in imported:
        bad.write_text("module Bad\nimport std.Crypto\nfn bad() -> Unit {\n" + body + "\n}\n")
        check_error(stages, bad, code, DEP)
    print("PASS Crypto and indexing diagnostics on", len(cases) + len(imported), "invalid programs")


DRIVER = r"""
static uint32_t length(void) {
    uint32_t size = 0;
    for (int i = 0; i < 4; i++) {
        int c = getchar();
        assert(c >= 0);
        size = (size << 8) | (unsigned)c;
    }
    return size;
}

static RainRes_Bytes_CryptoError digest(int op, Rain_Slice key, Rain_Slice msg) {
    switch (op) {
        case 's': return rain_fn_sha256(msg);
        case 'S': return rain_fn_sha256_hex(msg);
        case 'h': return rain_fn_hmac_sha256(key, msg);
        case 'H': return rain_fn_hmac_sha256_hex(key, msg);
        default: assert(op == 'x'); return rain_fn_hex_encode(msg);
    }
}

int main(void) {
    static uint8_t key[1024], msg[8388609];
    int op;
    while ((op = getchar()) != EOF) {
        uint32_t k = length(), m = length();
        assert(k <= sizeof(key) && m <= sizeof(msg));
        assert(fread(key, 1, k, stdin) == k && fread(msg, 1, m, stdin) == m);
        Rain_Slice a = {key, k}, b = {msg, m};
        if (op == '=') {
            puts(rain_fn_ct_eq(a, b) ? "yes" : "no");
            continue;
        }
        RainRes_Bytes_CryptoError r = digest(op, a, b);
        if (!r.is_ok) {
            printf("err %lld\n", (long long)rain_fn_crypto_err_code(r.err));
            continue;
        }
        const uint8_t *p = rain_bytes_ptr(&r.ok);
        for (uint32_t i = 0; i < rain_bytes_raw_len(&r.ok); ++i) printf("%02x", (unsigned)p[i]);
        putchar('\n');
        rain_drop_Bytes(&r.ok);
    }
    return 0;
}
"""


def packet(op, key, msg):
    return struct.pack(">cII", op, len(key), len(msg)) + key + msg


def vectors():
    keys = [bytes(range(n)) for n in (0, 1, 20, 63, 64, 65, 131, 255)]
    for size in [*range(257), 511, 512, 513, 1023, 1024, 1025]:
        msg = bytes((i * 73 + size) % 256 for i in range(size))
        key = keys[size % len(keys)]
        sha = hashlib.sha256(msg).digest()
        mac = hmac.digest(key, msg, "sha256")
        for op, raw in [(b"s", sha), (b"h", mac)]:
            yield packet(op, key, msg), raw.hex()
            yield packet(op.upper(), key, msg), raw.hex().encode().hex()
        yield packet(b"x", key, msg), msg.hex().encode().hex()
        if size <= 1024:
            yield packet(b"=", msg, msg), "yes"
            yield packet(b"=", msg, msg + b"\0"), "no"
            for pos in sorted({0, size // 2, size - 1}) if size else ():
                changed = bytearray(msg)
                changed[pos] ^= 128
                yield packet(b"=", msg, changed), "no"
    yield packet(b"h", b"", b""), hmac.digest(b"", b"", "sha256").hex()
    yield packet(b"x", b"", bytes(8388609)), "err 1"


def check_driver(td, cache, compiler, driver, generated):
    ref = td / "crypto_reference.c"
    subprocess.run([driver["ensure_rainc"](cache), "emit-c", "--mode", "test", CRYPTO, "-o", ref],
                   check=True, timeout=30)
    inputs = list(vectors())
    data = b"".join(raw for raw, _ in inputs)
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    env = dict(os.environ, RAIN_SIM_FAULTS="oom", RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    fault_sites = []
    for code, prefix in [(ref.read_text(), "rain_Crypto_"), (generated.decode(), "rain_fn_")]:
        source = td / "crypto_driver.c"
        binary = source.with_suffix("")
        assert code.count("int main(void)") == 1
        source.write_text(code.replace("int main(void)", "int inline_suite(void)") +
                          DRIVER.replace("rain_fn_", prefix))
        compile_sanitized(compiler, ([*includes, "-DRAIN_SIM_MODE"], archive), source, binary)

        sites = []

        def invoke(body, mask=0):
            result = subprocess.run([binary], input=body, capture_output=True, timeout=30,
                                    env=dict(env, RAIN_SIM_FAULT_MASK=hex(mask)))
            assert result.returncode == 0, result.stderr[:2000]
            trace = json.loads(result.stderr.split(b"RAIN_SIM_TRACE:")[1])
            assert trace["faults"] == int(bool(mask)), trace
            if mask:
                sites.append((body[:1], trace["fired"][0]))
            return result.stdout.decode().splitlines(), trace["events"]

        actual, _ = invoke(data)
        assert len(actual) == len(inputs), (len(actual), len(inputs))
        for line, (raw, want) in zip(actual, inputs):
            assert line == want, (prefix, raw[:40], line[:150], want[:150])
        for op in (b"s", b"S", b"x", b"h", b"H"):
            body = packet(op, bytes(range(131)), bytes(range(120)))
            success, count = invoke(body)
            assert len(success) == 1 and not success[0].startswith("err") and 0 < count <= 64
            for i in range(count):
                output, _ = invoke(body, 1 << i)
                assert output == ["err 2"], (op, i, output)
        fault_sites.append(sites)
        print("PASS", prefix, len(inputs), "Crypto vectors and", len(sites), "allocation failures")
    assert fault_sites[0] == fault_sites[1], fault_sites


SCRIPT = """module CryptoScript
import std.Crypto

fn code(e: CryptoError) -> Int {
    return 1
}

fn run() -> Result(Int, Int) {
    let hex = try map_err(Crypto.hmac_sha256_hex(str_slice("key"), str_slice("abc")), code)
    if not bytes_eq(read hex, "9c196e32dc0175f86f4b1cb89289d6619de6bee699e4c378e68309ed97a1a6ab") {
        return err(2)
    }
    return ok(0)
}

fn main() -> Int {
    return unwrap_or(run(), 1)
}
"""


def check_standalone(td, compiler, stages):
    script = td / "crypto_main.rain"
    script.write_text(SCRIPT)
    reference = td / "crypto_main_ref"
    subprocess.run([*CLI, "build", "--sanitize", script, "-o", reference], cwd=ROOT,
                   check=True, timeout=60)
    outputs = []
    c = script.with_suffix(".c")
    for stage in stages:
        subprocess.run([stage, "emit", *DEP, script, c], check=True, timeout=30)
        outputs.append(c.read_bytes())
    assert outputs[0] == outputs[1]
    binary = script.with_suffix("")
    subprocess.run([compiler, "-std=c17", "-O1", "-fsanitize=address,undefined", c, "-o", binary],
                   check=True, timeout=60)
    for program in (reference, binary):
        subprocess.run([program], timeout=10, check=True)
    print("PASS standalone Crypto HMAC client")
