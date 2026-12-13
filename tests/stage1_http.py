import os
import runpy
import socket
import subprocess

from pr9_contracts import CLI, ROOT
from stage1_codecs import check_error
from stage1_fmt import compare_execution, compile_sanitized, driver_binaries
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


def check_http(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    compare_execution(td, stages, compiler, runtime, HTTP, (), [0])
    extended = td / "http_extended.rain"
    extended.write_text(HTTP.read_text() + OWNED)
    generated = compare_execution(td, stages, compiler, runtime, extended, (), [0, 0, 0])
    check_allocations(driver, cache, compiler, extended, generated)
    deps = ("--dep", HTTP)
    client = td / "http_client.rain"
    client.write_text(CLIENT)
    compare_execution(td, stages, compiler, runtime, client, deps, [0])
    for use in ("let content =", "expect(slice_eq(content", "expect(slice_eq(payload"):
        client.write_text(CLIENT.replace(use, "buf_clear(inout out)\n        " + use))
        check_error(stages, client, "R104", deps)
    loop = td / "http_loop.rain"
    loop.write_text(LOOP)
    compare_execution(td, stages, compiler, runtime, loop, deps, [0, 0, 0, 0])
    print("PASS unmodified Http, borrowed views, TCP handlers and panic cleanup")
    check_request(td, stages, compiler, runtime)
    check_network_errors(td, stages)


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


def check_allocations(driver, cache, compiler, extended, generated):
    rainc = driver["ensure_rainc"](cache)
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    runtime = ([*includes, "-DRAIN_SIM_MODE"], archive)
    env = dict(os.environ, RAIN_SIM_FAULTS="oom", RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    binaries = driver_binaries("Http", extended, generated, DRIVER, compiler, runtime, rainc)
    for binary, prefix in binaries:
        output, trace = simulate(binary, env, b"", 0)
        assert output == [b"42"] and trace["events"] == 3, (prefix, output, trace)
        for mask in (1, 2, 4):
            output, trace = simulate(binary, env, b"", mask)
            assert output == [b"-8"], (prefix, mask, output, trace)
    print("PASS isolated Http request prefixes, buffer and both string allocation failures")


LOOP = r'''module HttpLoop
import std.Http

fn failed(e: HttpError) -> Int { return 1 }

fn respond(method: read Bytes, path: read Bytes, body: read ByteBuf, response: inout ByteBuf) -> Int {
    if Ord.cmp(read method, read "POST") != 0 or Ord.cmp(read path, read "/echo") != 0 {
        return 404
    }
    if buf_len(read body) != 3 or unwrap_or(buf_byte_at(read body, 1), 1) != 0 {
        return 400
    }
    _ = buf_append_bytes(inout response, "received")
    return 200
}

fn exchange(handler: fn(read Bytes, read Bytes, read ByteBuf, inout ByteBuf) -> Int) -> Result(Int, Int) with Net {
    let listener = try tcp_listen(0)
    defer tcp_close_listener(take listener)
    let client = try tcp_connect_local(tcp_local_port(read listener))
    defer tcp_close_stream(take client)
    try tcp_set_timeout(read client, 2000)
    _ = try tcp_send(read client, "POST /echo HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\nContent-Length: 3\r\n\r\na\0b")
    let served = try map_err(Http.serve(read listener, 1, 1, handler), failed)
    with var wire = try buf_new(8) {
        while try tcp_recv_buf(read client, inout wire, 17) > 0 {
            if buf_len(read wire) > 4096 { return err(2) }
        }
        let raw = try buf_slice(read wire, 0, buf_len(read wire))
        let res = try map_err(Http.parse_response(raw), failed)
        let payload = try buf_slice(read wire, res.body_offset, res.content_length)
        if served != 1 or not slice_eq(payload, str_slice("received")) { return err(3) }
        return ok(res.status)
    } close buf_free(take wire)
}

test "named and captured HTTP handlers" {
    handle Net with Blocking {
        expect_eq(try exchange(respond), 200)
        var calls = 0
        let result = try exchange(|method, path, body, response| {
            calls +%= 1
            return respond(read method, read path, read body, inout response)
        })
        expect_eq(result, 200)
        expect_eq(calls, 1)
    }
}

fn trap_listener() -> Int with Panic, Net {
    match tcp_listen_addr("127.0.0.1", 0) {
        ok(listener) => {
            defer tcp_close_listener(take listener)
            panic(tcp_local_port(read listener))
        }
        err(_) => { return 0 }
    }
}

fn update(cb: fn(read Int, inout Int) -> Int) -> Int {
    var x = 1
    let y = cb(5, x)
    return x +% y
}

test "mutation through an inferred mode" {
    expect_eq(update(|i: read Int, out: inout Int| { out +%= i return out }), 12)
}

test "recover listener after panic and restore outer handler" {
    handle Net with MockNet {
        let data = "a message long enough to allocate on the heap"
        let echo = try net_loopback_roundtrip(read data)
        expect_eq(Ord.cmp(read echo, read data), 0)
        let trapped = isolate {
            handle Net with Blocking {
                yield trap_listener()
            }
        }
        expect_eq(net_handler_kind(), 3)
        let port = unwrap_err_or(trapped, 0)
        expect(port > 0)
        handle Net with IoUring {
            expect_eq(net_handler_kind(), 2)
            let again = try tcp_listen(port)
            tcp_close_listener(take again)
        }
        expect_eq(net_handler_kind(), 3)
    }
}

fn trap_stream(listener: read TcpListener) -> Int with Panic, Net {
    match tcp_accept_for(read listener, 2000) {
        ok(stream) => {
            defer tcp_close_stream(take stream)
            panic(17)
        }
        err(_) => { return 0 }
    }
}

test "panic closes the accepted stream" {
    handle Net with Blocking {
        with listener = try tcp_listen(0) {
            let client = try tcp_connect_local(tcp_local_port(read listener))
            defer tcp_close_stream(take client)
            try tcp_set_timeout(read client, 2000)
            let trapped = isolate { yield trap_stream(read listener) }
            expect_eq(unwrap_err_or(trapped, 0), 17)
            let eof = try tcp_recv(read client)
            expect_eq(bytes_len(read eof), 0)
        } close tcp_close_listener(take listener)
    }
}
'''


REQUEST = r'''module HttpRequest
import std.Http

fn failed(e: HttpError) -> Int { return 1 }

fn check_response(port: Int) -> Result(Int, Int) with Net {
    with var body = try buf_new(1) {
        let status = try map_err(Http.request("127.0.0.1", port, "POST", "/test", "hello", inout body), failed)
        let payload = try buf_slice(read body, 0, buf_len(read body))
        if status != 200 or not slice_eq(payload, str_slice("a\0bcd")) { return err(2) }
        buf_clear(inout body)
        let capped = Http.request_capped("127.0.0.1", port, "GET", "/cap", "", 4, inout body)
        let reason = unwrap_err_or(capped, HttpError.Malformed)
        if not Eq.eq(read reason, read HttpError.PayloadTooLarge) or buf_len(read body) != 0 {
            return err(3)
        }
        return ok(0)
    } close buf_free(take body)
}

fn main() -> Int {
    handle Net with Blocking {
        return unwrap_or(check_response(PORT), 1)
    }
}
'''


def check_wire(listener, binary):
    replies = [
        (b"POST /test", b"hello",
         b"HTTP/1.1 100 Continue\r\n\r\nHTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
         b"3\r\na\0b\r\n2\r\ncd\r\n0\r\n\r\n"),
        (b"GET /cap", b"", b"HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nabcde"),
    ]
    env = dict(os.environ, RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    with subprocess.Popen([binary], env=env) as process:
        try:
            for request, payload, reply in replies:
                expected = (request + b" HTTP/1.1\r\nHost: 127.0.0.1:%d\r\n" % listener.getsockname()[1] +
                            b"Content-Length: %d\r\nConnection: close\r\n\r\n" % len(payload) + payload)
                conn, _ = listener.accept()
                with conn:
                    conn.settimeout(5)
                    data = b""
                    while len(data) < len(expected):
                        part = conn.recv(4096)
                        assert part, (binary, data)
                        data += part
                    assert data == expected, (binary, data)
                    conn.sendall(reply)
            assert process.wait(timeout=5) == 0, binary
        finally:
            if process.poll() is None:
                process.kill()


def check_request(td, stages, compiler, runtime):
    source = td / "http_request.rain"
    binary = source.with_suffix("")
    with socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(5)
        source.write_text(REQUEST.replace("PORT", str(listener.getsockname()[1])))
        subprocess.run([*CLI, "build", "--sanitize", source, "-o", binary], check=True, timeout=60)
        check_wire(listener, binary)
        generated = []
        for stage in stages:
            c = source.with_suffix(".c")
            subprocess.run([stage, "emit", "--dep", HTTP, source, c], check=True, timeout=30)
            generated.append(c.read_bytes())
            compile_sanitized(compiler, runtime, c, binary)
            check_wire(listener, binary)
        assert generated[0] == generated[1]
    print("PASS Http.request wire bytes, interim response, binary chunk decoding and response cap")


def check_network_errors(td, stages):
    bad = td / "bad_network.rain"
    borrowed = "fn bad(s: read TcpStream, l: read TcpListener, b: inout ByteBuf) -> Unit"
    owned = "fn bad(s: take TcpStream) -> Unit with Net"
    callback = ("fn bad(a: inout Int, b: inout Int, c: read Int, "
                "cb: fn(read Int, inout Int) -> Int) -> Int")
    cases = [
        ("R501", borrowed, "_ = tcp_recv(read s)"),
        ("R501", borrowed, "_ = net_handler_kind()"),
        ("R310", owned, "tcp_close_stream(read s)"),
        ("R206", owned, "tcp_close_stream(take s)\n    _ = tcp_recv(read s)"),
        ("R204", "fn bad() -> Result(Unit, Int) with Net",
         "let s = try tcp_connect_local(1)\n    defer tcp_close_listener(take s)\n    return ok(())"),
        ("R104", "fn bad(s: read TcpStream, b: inout ByteBuf) -> Result(Unit, Int) with Net",
         "let v = try buf_slice(read b, 0, 0)\n    _ = tcp_recv_buf(read s, inout b, 2)\n"
         "    _ = slice_len(v)\n    return ok(())"),
        ("R107", callback, "return cb(read a, inout a)"),
        ("R310", callback, "return cb(read a, read b)"),
        ("R302", callback, "return cb(read a, inout c)"),
        ("R302", callback, "return cb(read a, inout 1)"),
        ("R309", callback, "return cb(read a)"),
        ("R503", "fn bad(cb: fn(inout Int) -> Int) -> Int",
         "var n = 1\n    _ = cb(n)\n    return n + 1"),
        ("R104", "fn bad(cb: fn(inout ByteBuf) -> Int, b: inout ByteBuf) -> Result(Int, Int)",
         "let sl = try buf_slice(read b, 0, 0)\n    _ = cb(b)\n    return ok(slice_len(sl))"),
        ("R107", "fn bad(cb: fn(read ByteBuf, inout ByteBuf) -> Int, b: inout ByteBuf) -> Int",
         "return cb(read b, inout b)"),
    ]
    for code, call in [
        ("R106", "tcp_close_stream(take s)"),
        ("R201", "let pending = tcp_connect_local(1)"),
        ("R201", "_ = tcp_accept_for(read l, 1)"),
        ("R303", "_ = tcp_local_port(read s)"),
        ("R303", "_ = tcp_send_buf(read l, read b)"),
        ("R309", "_ = tcp_send(read s)"),
        ("R310", "_ = tcp_recv(take s)"),
        ("R310", "_ = tcp_recv_buf(read s, b, 1)"),
        ("R310", "_ = tcp_send_buf(read s, inout b)"),
    ]:
        cases.append((code, borrowed + " with Net", call))
    for code, header, body in cases:
        bad.write_text("module BadNetwork\n" + header + " {\n    " + body + "\n}\n")
        check_error(stages, bad, code)
    for old, new, code in [
        ("response: inout ByteBuf", "response: read ByteBuf", "R303"),
        ("|method, path, body, response|", "|method, path, body|", "R309"),
        ("|method, path, body, response|", "|method, path, body, response: read ByteBuf|", "R303"),
    ]:
        program = LOOP.replace(old, new)
        if old == "response: inout ByteBuf":
            program = program.replace('_ = buf_append_bytes(inout response, "received")', '')
        bad.write_text(program)
        check_error(stages, bad, code, ("--dep", HTTP))
    print("PASS TCP ownership, Net effects and callback diagnostics")
