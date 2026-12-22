import concurrent.futures
import hashlib
import hmac
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import rain


def checked(args, timeout=120):
    result = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=timeout)
    if result.returncode:
        raise AssertionError(f"{args}: {result.returncode}\n{result.stdout}\n{result.stderr}")
    return result.stdout


def cli(*args):
    return checked([sys.executable, "-B", ROOT / "tools/rain.py", *args])


def crypto_bounds(td):
    data = bytes(range(256)) * 65536
    path = td / "message"
    path.write_bytes(data)
    lines = ["module Boundaries", "import std.Crypto",
             "fn ce(e: CryptoError) -> Int { match e { CryptoError.Oom => { return 2 }\n _ => { return 1 } } }",
             'test "crypto boundaries" {',
             "    handle Files with OsFiles {",
             f'        with raw = try file_read_buf("{path}", 16777216) {{']
    for n in (0, 55, 56, 63, 64, 65, 16777216):
        digest = hashlib.sha256(data[:n]).hexdigest()
        tag = hmac.new(b"key", data[:n], hashlib.sha256).hexdigest()
        lines += [f"            let s{n} = try buf_slice(read raw, 0, {n})",
                  f'            expect(bytes_eq(try map_err(Crypto.sha256_hex(s{n}), ce), "{digest}"))',
                  f'            expect(bytes_eq(try map_err(Crypto.hmac_sha256_hex(str_slice("key"), s{n}), ce), "{tag}"))']
    hex_digest = hashlib.sha256(data[:8388608].hex().encode()).hexdigest()
    lines += ["            let half = try buf_slice(read raw, 0, 8388608)",
              "            let hex = try map_err(Crypto.hex_encode(half), ce)",
              "            expect_eq(bytes_len(read hex), 16777216)",
              "            let all_hex = try bytes_slice(read hex, 0, 16777216)",
              f'            expect(bytes_eq(try map_err(Crypto.sha256_hex(all_hex), ce), "{hex_digest}"))',
              '            expect(bytes_eq(try map_err(Crypto.hex_encode(str_slice("")), ce), ""))',
              "            let over = try buf_slice(read raw, 0, 8388609)",
              "            let over_hex = try map_err(Crypto.hex_encode(over), ce)",
              "            expect_eq(bytes_len(read over_hex), 16777218)",
              "            let over_sl = try bytes_slice(read over_hex, 0, 16777218)",
              "            let over_dec = try map_err(Crypto.hex_decode(over_sl), ce)",
              "            expect(slice_eq(try bytes_slice(read over_dec, 0, 8388609), over))",
              "        } close buf_free(take raw)", "    }", "}"]
    src = td / "boundaries.rain"
    src.write_text("\n".join(lines) + "\n")
    cli("test", "--sanitize", src)


def wal_recovery(td):
    src = td / "wal.rain"
    body = (ROOT / "examples/workloads/resp_db.rain").read_text()
    cases = r'''
test "replay every acknowledged large record up to the first incomplete record" {
    handle Files with OsFiles {
        let path = "WAL_PATH"
        var key = ""
        with var data = try buf_new(65535) {
            for i in 0 .. 65535 {
                try buf_push_byte(inout data, 65 +% (i & 15))
            }
            key = try bytes_from_slice(try buf_slice(read data, 0, 65535))
        } close buf_free(take data)
        let a = try wal_append_rec(read path, OP_SET, read key, read key)
        expect_eq(a, 131070 +% wire_size(WalHdr))
        _ = try wal_append_rec(read path, OP_SET, "tail", "present")
        with var partial = try buf_new(16) {
            try buf_append_slice(inout partial, str_slice("abc"))
            _ = try file_append_buf(read path, read partial)
        } close buf_free(take partial)
        with var kv = try map_new(Bytes, Bytes, 8) {
            with var idx = try set_new(Bytes, 8) {
                expect_eq(try wal_replay(read path, inout kv, inout idx), 2)
                expect(bytes_eq(try map_get(read kv, read key), read key))
                expect(bytes_eq(try map_get(read kv, "tail"), "present"))
                expect_eq(set_len(read idx), 2)
            } close set_free(take idx)
        } close map_free(take kv)
    }
}
'''
    src.write_text(body[:body.index('test "resp_db')] + cases.replace("WAL_PATH", str(td / "wal")))
    cli("test", "--sanitize", src)


def no_sort_allocations(td, cache):
    compiler = rain.ensure_rainc(cache)
    emitted = td / "sort.c"
    checked([compiler, "emit-c", "--mode", "test", ROOT / "std/sort.rain", "-o", emitted])
    source = emitted.read_text()
    sort = re.search(r"static int (\w+sortZulist\w*Bytes)\(Rain_List_Bytes \*xs\) \{", source)
    assert sort, "no heap Bytes sort specialization emitted"
    harness = r'''
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
static int sorting;
static void *watch_malloc(size_t n) { assert(!sorting); return malloc(n); }
static void *watch_calloc(size_t n, size_t s) { assert(!sorting); return calloc(n, s); }
static void *watch_realloc(void *p, size_t n) { assert(!sorting); return realloc(p, n); }
#define malloc watch_malloc
#define calloc watch_calloc
#define realloc watch_realloc
#define main rain_example_main
#include "sort.c"
#undef main
int main(void) {
    Rain_Bytes items[127];
    const uint8_t *owners[127];
    Rain_List_Bytes xs = { .len = 127u, .cap = 127u, .items = items };
    for (int i = 0; i < 127; i++) {
        char value[80];
        int key = (i * 47) % 127;
        int n = snprintf(value, sizeof(value), "%03d-owned-payload-longer-than-inline", key);
        assert(rain_bytes_from_raw((const uint8_t *)value, (uint32_t)n, &items[i]));
        owners[key] = rain_bytes_ptr(&items[i]);
    }
    sorting = 1;
    SORT_BYTES(&xs);
    sorting = 0;
    for (int i = 0; i < 127; i++) {
        assert(rain_bytes_ptr(&items[i]) == owners[i]);
        rain_drop_Bytes(&items[i]);
    }
    return 0;
}
'''
    wrapper = td / "sort_test.c"
    wrapper.write_text(harness.replace("SORT_BYTES", sort.group(1)))
    exe = td / "sort_test"
    inc_flags, rt_arc = rain.runtime_compile_args(cache, sanitize=True)
    checked([rain.find_cc(), "-D_GNU_SOURCE", "-std=c17", "-fsanitize=address,undefined",
             "-O1", "-pthread", *inc_flags, wrapper, rt_arc, "-lm", "-o", exe])
    checked([exe])


def workloads(td):
    path = ROOT / "examples/workloads/telemetry_node.rain"
    helper = (path.parent / "sim_expect.rain").read_text()
    (td / "sim_expect.rain").write_text(helper)
    src = td / "server.rain"
    src.write_text(path.read_text().split('test "telemetry_node')[0] + r'''
test "failed connection never enters accept" {
    handle Files with OsFiles {
        handle Net with Evented {
            let done_ok = SenderState { ready: true, succeeded: true, code: 0 }
            let done_err = SenderState { ready: true, succeeded: false, code: 77 }
            with cown udp_p = 0 {
                with cown tcp_p = 0 {
                    with cown completed = done_ok {
                        with cown failed = done_err {
                            let r = run_node_server(udp_p, tcp_p, completed, failed, "")
                            expect_eq(unwrap_err_or(r, -1), 77)
                        }
                    }
                }
            }
        }
    }
}
''')
    cli("test", "--sanitize", src)
    provenance = td / "provenance.rain"
    provenance.write_text(path.read_text().split('test "telemetry_node')[0] + '''
test "faults must belong to the operation" {
    expect(not expected_fault(11))
    expect(not expected_fault(LOG_ERROR_BASE +% 10))
    handle Net with Blocking {
        match udp_bind(0) {
            ok(sock) => {
                udp_close(take sock)
                return err(201)
            }
            err(e) => {
                expect_eq(e, 11)
            }
        }
    }
    handle Files with OsFiles {
        match file_open("unused", 0) {
            ok(f) => {
                file_close(take f)
                return err(202)
            }
            err(e) => {
                expect_eq(e, 10)
            }
        }
    }
    expect(expected_fault(11))
    expect(expected_fault(LOG_ERROR_BASE +% 10))
    expect(not expected_fault(10))
    expect(not expected_fault(LOG_ERROR_BASE +% 11))
    expect(not expected_fault(LOG_ERROR_BASE +% 1))
    expect(not expected_fault(2))
}
''')
    data = json.loads(cli("sim", "--seeds", "1", "--json", "--rate", "100",
                          "--faults", "net,files", provenance))
    assert data["ok"] and data["passed"] == 1, data
    for entry, expected in ((path, "2225"), (ROOT / "examples/v05c_io_std.rain", "29\n13\n47")):
        exe = td / entry.stem
        cli("build", "--sanitize", entry, "-o", exe)
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            outputs = list(pool.map(lambda _: checked([exe], 10).strip(), range(12)))
        assert outputs == [expected] * len(outputs), outputs
    strict = td / "strict.rain"
    strict.write_text('module Strict\nimport SimExpect\ntest "disabled faults never pass" {\n'
                      '    expect(not SimExpect.oom(2))\n    expect(not SimExpect.files(10))\n'
                      '    expect(not SimExpect.net(11))\n    expect(not SimExpect.oom(1))\n}\n')
    for options in (["--rate", "0"], ["--rate", "100", "--mask", "0x0"],
                    ["--rate", "100", "--faults", "crash"]):
        data = json.loads(cli("sim", "--seeds", "1", "--json", *options, strict))
        assert data["ok"] and data["passed"] == 1, data


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="rain-library-regression-", dir="/tmp") as tmp:
        td = Path(tmp)
        cache = Path(os.environ.setdefault("RAIN_CACHE_DIR", str(td / "cache")))
        os.environ["UBSAN_OPTIONS"] = "halt_on_error=1"
        os.environ["RAIN_CHECK_LEAKS"] = "1"
        cli("test", "--sanitize", ROOT / "std/json.rain")
        crypto_bounds(td)
        wal_recovery(td)
        no_sort_allocations(td, cache)
        workloads(td)
    print("PASS [JSON UTF-8, SHA/HMAC/hex limits, WAL, heap sort, telemetry and scratch files]")
