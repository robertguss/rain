import os
import runpy

from pr9_contracts import ROOT
from stage1_codecs import check_error
from stage1_fmt import compare_execution, driver_binaries
from stage1_json import simulate


HTTP = ROOT / "std/http.rain"
CLIENT = r'''module HttpClient
import std.Http

fn failed(e: HttpError) -> Int { return 1 }

test "round trip a binary body through a growing buffer" {
    let body = "this body contains a zero\0and has a heap allocation"
    with var out = try buf_new(1) {
        try map_err(Http.write_response(inout out, 200, "application/octet-stream", read body, true), failed)
        let raw = try buf_slice(read out, 0, buf_len(read out))
        let res = try map_err(Http.parse_response(raw), failed)
        expect_eq(res.status, 200)
        expect_eq(res.total_len, slice_len(raw))
        expect_eq(res.content_length, bytes_len(read body))
        let content = try map_err(Http.header_get(res.headers_block, str_slice("CONTENT-TYPE")), failed)
        expect(slice_eq(content, str_slice("application/octet-stream")))
        let payload = try buf_slice(read out, res.body_offset, res.content_length)
        expect(slice_eq(payload, try bytes_slice(read body, 0, bytes_len(read body))))
        buf_clear(inout out)
        expect_eq(buf_len(read out), 0)
    } close buf_free(take out)
}
'''


def check_http_parser(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    source = HTTP.read_text()
    parser = td / "http_parser.rain"
    parser.write_text(source[:source.index("fn recv_more(")] +
                      source[source.index("fn http_err_code("):] + OWNED)
    generated = compare_execution(td, stages, compiler, runtime, parser, (), [0, 0, 0])
    check_allocations(driver, cache, compiler, parser, generated)
    deps = ("--dep", parser)
    client = td / "http_client.rain"
    client.write_text(CLIENT)
    compare_execution(td, stages, compiler, runtime, client, deps, [0])
    for use in ("let content =", "expect(slice_eq(content", "expect(slice_eq(payload"):
        client.write_text(CLIENT.replace(use, "buf_clear(inout out)\n        " + use))
        check_error(stages, client, "R104", deps)
    print("PASS Http parser subset, binary response round trip and three borrowed-view diagnostics")


OWNED = r'''
fn copy_from_buffer[r](wire: Slice(r)) -> Result(ParsedReqOwned, HttpError) {
    with var rx = try map_err(buf_new(slice_len(wire)), http_oom) {
        try map_err(buf_append_slice(inout rx, wire), http_oom)
        return parse_req_isolated(read rx)
    } close buf_free(take rx)
}

pub fn copy_head() -> Result(Int, Int) {
    let wire = str_slice("METHODLONGENOUGHTOGROWONTHEHEAP /a/target/long/enough/to/require/a/heap/allocation HTTP/1.1\r\nHost: localhost\r\nContent-Length: 3\r\n\r\nabc")
    for i in 0 .. slice_len(wire) {
        let part = ssub(wire, 0, i)
        if http_err_code(unwrap_err_or(parse_request(part), HttpError.Oom)) != 1 {
            return err(11)
        }
    }
    let req = try map_err(copy_from_buffer(wire), http_err_code)
    if req.total_len != slice_len(wire) or req.is_chunked or not req.keep_alive {
        return err(12)
    }
    if Ord.cmp(read req.method, read "METHODLONGENOUGHTOGROWONTHEHEAP") != 0 {
        return err(13)
    }
    if Ord.cmp(read req.target, read "/a/target/long/enough/to/require/a/heap/allocation") != 0 {
        return err(14)
    }
    return ok(42)
}

test "isolation preserves request errors" {
    let partial = str_slice("GET / HTTP/1.1\r\n")
    let malformed = str_slice("GET / HTTP/1.1\r\n\r\n")
    expect_eq(http_err_code(unwrap_err_or(copy_from_buffer(partial), HttpError.Oom)), 1)
    expect_eq(http_err_code(unwrap_err_or(copy_from_buffer(malformed), HttpError.Oom)), 2)
}

test "incremental parsing and owned method and target" {
    expect_eq(try copy_head(), 42)
}
'''

DRIVER = r"""
int main(void) {
    RainRes_Int_Int r = rain_fn_copy_head();
    printf("%lld\n", (long long)(r.is_ok ? r.ok : -r.err));
    return 0;
}
"""


def check_allocations(driver, cache, compiler, parser, generated):
    rainc = driver["ensure_rainc"](cache)
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    runtime = ([*includes, "-DRAIN_SIM_MODE"], archive)
    env = dict(os.environ, RAIN_SIM_FAULTS="oom", RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    binaries = driver_binaries("Http", parser, generated, DRIVER, compiler, runtime, rainc)
    for binary, prefix in binaries:
        output, trace = simulate(binary, env, b"", 0)
        assert output == [b"42"] and trace["events"] == 3, (prefix, output, trace)
        for mask in (1, 2, 4):
            output, trace = simulate(binary, env, b"", mask)
            assert output == [b"-8"], (prefix, mask, output, trace)
    print("PASS isolated Http request prefixes, buffer and both string allocation failures")
