import json
import os
import pathlib
import subprocess
import sys
import tempfile
import time

sys.dont_write_bytecode = True

ROOT = pathlib.Path(__file__).resolve().parents[1]
CLI = [str(ROOT / "bin" / "rain")]


def make_env(cache_dir: pathlib.Path) -> dict:
    env = dict(os.environ)
    env["RAIN_CACHE_DIR"] = str(cache_dir)
    env["RAIN_CHECK_LEAKS"] = "1"
    env["UBSAN_OPTIONS"] = "halt_on_error=1"
    if sys.platform == "linux":
        env["ASAN_OPTIONS"] = "detect_leaks=1"
    else:
        env.pop("ASAN_OPTIONS", None)
    return env


def run_rain(
    env: dict, cwd: pathlib.Path, *args: object, timeout: int = 180
) -> subprocess.CompletedProcess:
    return subprocess.run(
        [*CLI, *(str(a) for a in args)],
        cwd=cwd,
        env=env,
        text=True,
        capture_output=True,
        timeout=timeout,
    )


HTTP_SERVER_UPGRADE_RAIN = r"""module Phase2cHttpUpgradeTest

import std.Http

fn ssub[r](s: Slice(r), lo: Int, hi: Int) -> Slice(r) {
    if lo >= 0 and lo <= hi and hi <= slice_len(s) {
        return s[lo .. hi]
    }
    return s[0 .. 0]
}

value struct SrvStats {
    hits: Int,
    active: Int,
    peak: Int,
    slow_running: Int,
    fast_during_slow: Int,
    bad_req: Int
}

fn app_handler(
    st: Cown(SrvStats),
    req: read HttpReq,
    res: inout HttpResp
) -> Unit with Net, Clock {
    var was_slow = false
    if bytes_eq(read req.target, "/slow") {
        was_slow = true
    }
    when (inout st) {
        var cur = st
        cur.hits = cur.hits +% 1
        cur.active = cur.active +% 1
        if cur.active > cur.peak {
            cur.peak = cur.active
        }
        if was_slow {
            cur.slow_running = cur.slow_running +% 1
        } else if cur.slow_running > 0 {
            cur.fast_during_slow = cur.fast_during_slow +% 1
        }
        st = cur
    }
    var tok_bytes: Bytes = "missing"
    match Http.req_header(read req, str_slice("x-client-token")) {
        ok(tsl) => {
            tok_bytes = unwrap_or(bytes_from_slice(tsl), "oom")
        }
        err(_) => {
            when (inout st) {
                var cur = st
                cur.bad_req = cur.bad_req +% 1
                st = cur
            }
        }
    }
    _ = Http.resp_add_header(inout res, "X-Echo-Token", tok_bytes)
    _ = Http.resp_add_header(inout res, "X-Server-Mode", "concurrent")
    Http.resp_set_content_type(inout res, "application/json")
    if was_slow {
        clock_sleep_ms(90)
        Http.resp_set_status(inout res, 200)
        _ = Http.resp_write_bytes(inout res, "{\"route\":\"slow\"}")
    } else if bytes_eq(read req.target, "/fast") {
        Http.resp_set_status(inout res, 200)
        _ = Http.resp_write_bytes(inout res, "{\"route\":\"fast\"}")
    } else if bytes_eq(read req.target, "/echo") {
        Http.resp_set_status(inout res, 201)
        match Http.req_body_slice(read req) {
            ok(bsl) => {
                _ = Http.resp_write_slice(inout res, bsl)
            }
            err(_) => {
                Http.resp_set_status(inout res, 500)
            }
        }
    } else {
        Http.resp_set_status(inout res, 404)
        _ = Http.resp_write_bytes(inout res, "{\"err\":\"not_found\"}")
    }
    when (inout st) {
        var cur = st
        cur.active = cur.active -% 1
        if was_slow {
            cur.slow_running = cur.slow_running -% 1
        }
        st = cur
    }
}

fn recv_two_responses(
    s: read TcpStream,
    expected_tok: read Bytes,
    expected_first_body: read Bytes,
    expected_second_body: read Bytes
) -> Result(Unit, Int) with Net {
    var rx = try buf_new(1024)
    var idx = 0
    while idx < 2 {
        var total = -1
        var status = 0
        var body_off = 0
        var body_end = 0
        while buf_len(read rx) < 8192 {
            let sl = try buf_slice(read rx, 0, buf_len(read rx))
            match Http.parse_response(sl) {
                ok(r) => {
                    status = r.status
                    body_off = r.body_offset
                    body_end = r.total_len
                    total = r.total_len
                    match Http.header_get(r.headers_block, str_slice("x-echo-token")) {
                        ok(hv) => {
                            if not slice_eq_bytes(hv, read expected_tok) {
                                return err(21)
                            }
                        }
                        err(_) => {
                            return err(22)
                        }
                    }
                    match Http.header_get(r.headers_block, str_slice("x-server-mode")) {
                        ok(mv) => {
                            if not slice_eq(mv, str_slice("concurrent")) {
                                return err(23)
                            }
                        }
                        err(_) => {
                            return err(24)
                        }
                    }
                    break
                }
                err(e) => {
                    if not Eq.eq(read e, read HttpError.Incomplete) {
                        return err(25)
                    }
                }
            }
            if try tcp_recv_buf(read s, inout rx, 512) == 0 {
                return err(26)
            }
        }
        if total < 0 {
            return err(27)
        }
        let full_sl = try buf_slice(read rx, 0, buf_len(read rx))
        let bsl = ssub(full_sl, body_off, body_end)
        if idx == 0 {
            if status != 200 or not slice_eq_bytes(bsl, read expected_first_body) {
                return err(28)
            }
        } else {
            if status != 201 or not slice_eq_bytes(bsl, read expected_second_body) {
                return err(29)
            }
        }
        try buf_consume_front(inout rx, total)
        idx = idx +% 1
    }
    return ok(())
}

fn run_client_pair(port: Int, cid: Int) -> Result(Unit, Int) with Net, Clock {
    if cid > 0 {
        clock_sleep_ms(10)
    }
    var tok_b = try buf_new(16)
    try buf_append_bytes(inout tok_b, "tok-")
    try buf_append_int(inout tok_b, cid)
    let tok = try bytes_from_slice(try buf_slice(read tok_b, 0, buf_len(read tok_b)))
    var msg_b = try buf_new(16)
    try buf_append_bytes(inout msg_b, "msg-")
    try buf_append_int(inout msg_b, cid)
    let msg = try bytes_from_slice(try buf_slice(read msg_b, 0, buf_len(read msg_b)))
    let first_target: Bytes = if cid == 0 {
        yield "/slow"
    } else {
        yield "/fast"
    }
    let first_expected: Bytes = if cid == 0 {
        yield "{\"route\":\"slow\"}"
    } else {
        yield "{\"route\":\"fast\"}"
    }
    with s = try tcp_connect("127.0.0.1", port) {
        _ = tcp_set_timeout(read s, 3000)
        var tx = try buf_new(512)
        try buf_append_bytes(inout tx, "GET ")
        try buf_append_bytes(inout tx, read first_target)
        try buf_append_bytes(inout tx, " HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Client-Token: ")
        try buf_append_bytes(inout tx, read tok)
        try buf_append_bytes(inout tx, "\r\nConnection: keep-alive\r\n\r\n")
        try buf_append_bytes(inout tx, "POST /echo HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Client-Token: ")
        try buf_append_bytes(inout tx, read tok)
        try buf_append_bytes(inout tx, "\r\nContent-Length: ")
        try buf_append_int(inout tx, bytes_len(read msg))
        try buf_append_bytes(inout tx, "\r\nConnection: close\r\n\r\n")
        try buf_append_bytes(inout tx, read msg)
        _ = try tcp_send_buf(read s, read tx)
        try recv_two_responses(read s, read tok, read first_expected, read msg)
    } close tcp_close_stream(take s)
    return ok(())
}

test "http_serve_concurrent_backpressure_and_pipelined_keepalive" {
    handle Clock with OsClock {
        handle Net with Evented {
            let lst = try tcp_listen(0)
            let port = tcp_local_port(read lst)
            with cown st = (SrvStats { hits: 0, active: 0, peak: 0, slow_running: 0, fast_during_slow: 0, bad_req: 0 }) {
                with cown cli_ok = 0 {
                    with cown next_cid = 0 {
                        var srv_served = 0
                        scope {
                            spawn [take lst, st, var srv_served] {
                                with l = lst {
                                    var cfg = Http.default_server_config()
                                    cfg.max_conns = 8
                                    cfg.max_active_conns = 4
                                    cfg.max_reqs_per_conn = 4
                                    cfg.max_body_bytes = 2048
                                    cfg.accept_timeout_ms = 3000
                                    cfg.idle_timeout_ms = 1000
                                    cfg.read_timeout_ms = 1500
                                    cfg.write_timeout_ms = 1500
                                    srv_served = unwrap_or(Http.serve_concurrent(read l, cfg, st, app_handler), -1)
                                } close tcp_close_listener(take l)
                            }
                            var k = 0
                            while k < 8 {
                                spawn [port, next_cid, cli_ok] {
                                    let my_id = when (inout next_cid) {
                                        let v = next_cid
                                        next_cid = v +% 1
                                        yield v
                                    }
                                    if is_ok(run_client_pair(port, my_id)) {
                                        when (inout cli_ok) {
                                            cli_ok = cli_ok +% 1
                                        }
                                    }
                                }
                                k = k +% 1
                            }
                        }
                        expect_eq(srv_served, 16)
                        let passed_clients = when (read cli_ok) {
                            yield cli_ok
                        }
                        expect_eq(passed_clients, 8)
                        let snap = when (read st) {
                            yield st
                        }
                        expect_eq(snap.hits, 16)
                        expect_eq(snap.active, 0)
                        expect_eq(snap.bad_req, 0)
                        expect(snap.peak >= 2 and snap.peak <= 4)
                        expect(snap.fast_during_slow >= 1)
                    }
                }
            }
        }
    }
}

fn read_single_status(s: read TcpStream) -> Result(Int, Int) with Net {
    var rx = try buf_new(512)
    while buf_len(read rx) < 4096 {
        let n = try tcp_recv_buf(read s, inout rx, 256)
        let sl = try buf_slice(read rx, 0, buf_len(read rx))
        match Http.parse_response_for(sl, false, n == 0) {
            ok(r) => {
                return ok(r.status)
            }
            err(e) => {
                if not Eq.eq(read e, read HttpError.Incomplete) or n == 0 {
                    return err(31)
                }
            }
        }
    }
    return err(32)
}

test "http_idle_timeout_slowloris_deadline_and_413_caps" {
    handle Clock with OsClock {
        handle Net with Evented {
            let lst1 = try tcp_listen(0)
            let p1 = tcp_local_port(read lst1)
            var idle_served = -1
            var idle_cli_st = 0
            scope {
                spawn [take lst1, var idle_served] {
                    with l = lst1 {
                        match tcp_accept(read l) {
                            ok(s0) => {
                                with s = s0 {
                                    var cfg = Http.default_server_config()
                                    cfg.max_reqs_per_conn = 4
                                    cfg.idle_timeout_ms = 100
                                    cfg.read_timeout_ms = 1000
                                    cfg.write_timeout_ms = 1000
                                    idle_served = unwrap_or(Http.serve_conn_with_config(read s, cfg, |req: read HttpReq, res: inout HttpResp| {
                                        if req.version_minor >= 0 {
                                            Http.resp_set_status(inout res, 200)
                                        }
                                        _ = Http.resp_write_bytes(inout res, "ok")
                                    }), -9)
                                } close tcp_close_stream(take s)
                            }
                            err(_) => {}
                        }
                    } close tcp_close_listener(take l)
                }
                spawn [p1, var idle_cli_st] {
                    match tcp_connect("127.0.0.1", p1) {
                        ok(c0) => {
                            with c = c0 {
                                _ = tcp_set_timeout(read c, 2000)
                                _ = tcp_send(read c, "GET /one HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: keep-alive\r\n\r\n")
                                idle_cli_st = unwrap_or(read_single_status(read c), -1)
                                clock_sleep_ms(220)
                            } close tcp_close_stream(take c)
                        }
                        err(_) => {}
                    }
                }
            }
            expect_eq(idle_cli_st, 200)
            expect_eq(idle_served, 1)

            let lst2 = try tcp_listen(0)
            let p2 = tcp_local_port(read lst2)
            var slowloris_timed_out = false
            let t0 = clock_now_ms()
            scope {
                spawn [take lst2, var slowloris_timed_out] {
                    with l = lst2 {
                        match tcp_accept(read l) {
                            ok(s0) => {
                                with s = s0 {
                                    var cfg = Http.default_server_config()
                                    cfg.idle_timeout_ms = 1500
                                    cfg.read_timeout_ms = 120
                                    cfg.write_timeout_ms = 500
                                    match Http.serve_conn_with_config(read s, cfg, |req: read HttpReq, res: inout HttpResp| {
                                        if req.version_minor >= 0 {
                                            Http.resp_set_status(inout res, 200)
                                        }
                                    }) {
                                        ok(_) => {}
                                        err(e) => {
                                            slowloris_timed_out = Http.is_timeout(read e)
                                        }
                                    }
                                } close tcp_close_stream(take s)
                            }
                            err(_) => {}
                        }
                    } close tcp_close_listener(take l)
                }
                spawn [p2] {
                    match tcp_connect("127.0.0.1", p2) {
                        ok(c0) => {
                            with c = c0 {
                                _ = tcp_send(read c, "GET /drip ")
                                clock_sleep_ms(75)
                                _ = tcp_send(read c, "HTTP/1.1\r\n")
                                clock_sleep_ms(75)
                                _ = tcp_send(read c, "Host: slow\r\n")
                                clock_sleep_ms(75)
                            } close tcp_close_stream(take c)
                        }
                        err(_) => {}
                    }
                }
            }
            let elapsed = clock_now_ms() -% t0
            expect(slowloris_timed_out)
            expect(elapsed < 1000)

            let lst3 = try tcp_listen(0)
            let p3 = tcp_local_port(read lst3)
            var cl_413 = 0
            var te_413 = 0
            scope {
                spawn [take lst3] {
                    with l = lst3 {
                        var k = 0
                        while k < 2 {
                            match tcp_accept(read l) {
                                ok(s0) => {
                                    with s = s0 {
                                        var cfg = Http.default_server_config()
                                        cfg.max_body_bytes = 64
                                        cfg.read_timeout_ms = 1000
                                        _ = Http.serve_conn_with_config(read s, cfg, |req: read HttpReq, res: inout HttpResp| {
                                            if req.version_minor >= 0 {
                                                Http.resp_set_status(inout res, 200)
                                            }
                                        })
                                    } close tcp_close_stream(take s)
                                }
                                err(_) => {}
                            }
                            k = k +% 1
                        }
                    } close tcp_close_listener(take l)
                }
                spawn [p3, var cl_413, var te_413] {
                    match tcp_connect("127.0.0.1", p3) {
                        ok(c1) => {
                            with c = c1 {
                                _ = tcp_set_timeout(read c, 1500)
                                _ = tcp_send(read c, "POST /big HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 100\r\n\r\n0123456789012345678901234567890123456789012345678901234567890123456789012345678901234567890123456789")
                                cl_413 = unwrap_or(read_single_status(read c), -1)
                            } close tcp_close_stream(take c)
                        }
                        err(_) => {}
                    }
                    match tcp_connect("127.0.0.1", p3) {
                        ok(c2) => {
                            with c = c2 {
                                _ = tcp_set_timeout(read c, 1500)
                                _ = tcp_send(read c, "POST /bigch HTTP/1.1\r\nHost: 127.0.0.1\r\nTransfer-Encoding: chunked\r\n\r\n28\r\n0123456789012345678901234567890123456789\r\n28\r\n0123456789012345678901234567890123456789\r\n0\r\n\r\n")
                                te_413 = unwrap_or(read_single_status(read c), -1)
                            } close tcp_close_stream(take c)
                        }
                        err(_) => {}
                    }
                }
            }
            expect_eq(cl_413, 413)
            expect_eq(te_413, 413)
        }
    }
}

fn serve_streaming_conn(s0: take TcpStream) -> Result(Int, Int) with Net, Clock {
    var cfg = Http.default_server_config()
    cfg.max_reqs_per_conn = 4
    cfg.max_body_bytes = 4096
    cfg.idle_timeout_ms = 1000
    cfg.read_timeout_ms = 1500
    cfg.write_timeout_ms = 1500
    var handled = 0
    with var conn = try map_err(Http.conn_wrap(take s0, cfg), |_| => 40) {
        while true {
            let head = try map_err(Http.conn_next_head(inout conn), |_| => 41)
            if head.eof {
                break
            }
            if bytes_eq(read head.target, "/stream") {
                let sid = try map_err(Http.head_header(read head, str_slice("x-stream-id")), |_| => 42)
                if not slice_eq(sid, str_slice("st-77")) {
                    return err(43)
                }
                var chunk_buf = try buf_new(64)
                var total_bytes = 0
                var checksum = 0
                while true {
                    buf_clear(inout chunk_buf)
                    let got = try map_err(Http.conn_read_body_chunk(inout conn, inout chunk_buf, 37), |_| => 44)
                    if got == 0 {
                        break
                    }
                    if got > 37 {
                        return err(45)
                    }
                    total_bytes = total_bytes +% got
                    let csl = try buf_slice(read chunk_buf, 0, got)
                    var i = 0
                    while i < slice_len(csl) {
                        checksum = (checksum +% csl[i]) & 65535
                        i = i +% 1
                    }
                }
                var hdrs = try list_new(HttpHeader, 2)
                _ = try list_push(inout hdrs, HttpHeader { name: "X-Stream-Ack", val: "ok" })
                try map_err(Http.conn_begin_chunked_response(inout conn, 200, "text/plain", read hdrs, false), |_| => 46)
                var part1 = try buf_new(32)
                try buf_append_bytes(inout part1, "len=")
                try buf_append_int(inout part1, total_bytes)
                try map_err(Http.conn_write_chunk(inout conn, try buf_slice(read part1, 0, buf_len(read part1))), |_| => 47)
                var part2 = try buf_new(32)
                try buf_append_bytes(inout part2, ";sum=")
                try buf_append_int(inout part2, checksum)
                try map_err(Http.conn_write_chunk(inout conn, try buf_slice(read part2, 0, buf_len(read part2))), |_| => 48)
                try map_err(Http.conn_write_chunk(inout conn, str_slice(";done")), |_| => 49)
                try map_err(Http.conn_end_chunked_response(inout conn), |_| => 50)
                handled = handled +% 1
            } else if bytes_eq(read head.target, "/followup") {
                var empty = try list_new(HttpHeader, 1)
                try map_err(Http.conn_write_response(inout conn, 200, "text/plain", read empty, "reused-ok", true), |_| => 51)
                handled = handled +% 1
            } else {
                return err(52)
            }
        }
    } close Http.conn_close(take conn)
    return ok(handled)
}

fn run_streaming_client(port: Int) -> Result(Unit, Int) with Net {
    with s = try tcp_connect("127.0.0.1", port) {
        _ = tcp_set_timeout(read s, 2000)
        _ = try tcp_send(read s, "POST /stream HTTP/1.1\r\nHost: 127.0.0.1\r\nX-Stream-Id: st-77\r\nTransfer-Encoding: chunked\r\nConnection: keep-alive\r\n\r\n")
        var k = 0
        var exp_sum = 0
        while k < 10 {
            let chunk: Bytes = "0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMN"
            let csl = try bytes_slice(read chunk, 0, bytes_len(read chunk))
            var ci = 0
            while ci < slice_len(csl) {
                exp_sum = (exp_sum +% csl[ci]) & 65535
                ci = ci +% 1
            }
            _ = try tcp_send(read s, "32\r\n")
            _ = try tcp_send(read s, read chunk)
            _ = try tcp_send(read s, "\r\n")
            k = k +% 1
        }
        _ = try tcp_send(read s, "0\r\n\r\n")
        var rx = try buf_new(1024)
        var r1_total = -1
        var r1_off = 0
        while buf_len(read rx) < 8192 {
            let sl = try buf_slice(read rx, 0, buf_len(read rx))
            match Http.parse_response(sl) {
                ok(r) => {
                    if r.status != 200 or not r.is_chunked {
                        return err(61)
                    }
                    let ack = try map_err(Http.header_get(r.headers_block, str_slice("x-stream-ack")), |_| => 62)
                    if not slice_eq(ack, str_slice("ok")) {
                        return err(63)
                    }
                    r1_off = r.body_offset
                    r1_total = r.total_len
                    break
                }
                err(e) => {
                    if not Eq.eq(read e, read HttpError.Incomplete) {
                        return err(64)
                    }
                }
            }
            if try tcp_recv_buf(read s, inout rx, 256) == 0 {
                return err(65)
            }
        }
        if r1_total < 0 {
            return err(66)
        }
        var decoded = try buf_new(128)
        let full1 = try buf_slice(read rx, 0, buf_len(read rx))
        _ = try map_err(Http.decode_chunked(ssub(full1, r1_off, r1_total), inout decoded), |_| => 67)
        var want_b = try buf_new(64)
        try buf_append_bytes(inout want_b, "len=500;sum=")
        try buf_append_int(inout want_b, exp_sum)
        try buf_append_bytes(inout want_b, ";done")
        let dsl = try buf_slice(read decoded, 0, buf_len(read decoded))
        let wsl = try buf_slice(read want_b, 0, buf_len(read want_b))
        if not slice_eq(dsl, wsl) {
            return err(68)
        }
        try buf_consume_front(inout rx, r1_total)
        _ = try tcp_send(read s, "GET /followup HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n")
        var r2_ok = false
        while buf_len(read rx) < 8192 {
            let sl = try buf_slice(read rx, 0, buf_len(read rx))
            match Http.parse_response(sl) {
                ok(r2) => {
                    if r2.status != 200 {
                        return err(69)
                    }
                    let b2 = ssub(sl, r2.body_offset, r2.total_len)
                    if not slice_eq(b2, str_slice("reused-ok")) {
                        return err(70)
                    }
                    r2_ok = true
                    break
                }
                err(e) => {
                    if not Eq.eq(read e, read HttpError.Incomplete) {
                        return err(71)
                    }
                }
            }
            if try tcp_recv_buf(read s, inout rx, 256) == 0 {
                return err(72)
            }
        }
        if not r2_ok {
            return err(73)
        }
    } close tcp_close_stream(take s)
    return ok(())
}

test "http_conn_bounded_streaming_request_and_chunked_response_keepalive" {
    handle Clock with OsClock {
        handle Net with Evented {
            let lst = try tcp_listen(0)
            let port = tcp_local_port(read lst)
            var srv_count = -1
            var cli_done = false
            scope {
                spawn [take lst, var srv_count] {
                    with l = lst {
                        match tcp_accept(read l) {
                            ok(s0) => {
                                srv_count = unwrap_or(serve_streaming_conn(take s0), -1)
                            }
                            err(_) => {}
                        }
                    } close tcp_close_listener(take l)
                }
                spawn [port, var cli_done] {
                    cli_done = is_ok(run_streaming_client(port))
                }
            }
            expect_eq(srv_count, 2)
            expect(cli_done)
        }
    }
}
"""


VOPR_PHASE2C_RAIN = r"""module Phase2cVoprWorkload

import std.Http
import std.Time
import std.Rand
import std.Regex

fn map_time_fault(e: TimeError) -> Int {
    match e {
        TimeError.Oom => { return 2 }
        _ => { return 99 }
    }
}

fn map_rand_fault(e: RandError) -> Int {
    match e {
        RandError.Oom => { return 2 }
        _ => { return 99 }
    }
}

fn map_regex_fault(e: RegexError) -> Int {
    match e {
        RegexError.Oom => { return 2 }
        _ => { return 99 }
    }
}

fn map_http_fault(e: HttpError) -> Int {
    match e {
        HttpError.Oom => { return 2 }
        HttpError.Io(_) => { return 11 }
        HttpError.Incomplete => { return 11 }
        HttpError.Malformed => { return 11 }
        _ => { return 99 }
    }
}

fn vopr_handler(
    hits_c: Cown(Int),
    req: read HttpReq,
    res: inout HttpResp
) -> Unit with Net, Clock {
    let ts_ms = Time.now_utc_ms()
    let ts_str = unwrap_or(Time.format_rfc3339_ms(ts_ms), "1970-01-01T00:00:00.000Z")
    _ = Http.resp_add_header(inout res, "X-Server-Time", ts_str)
    match bytes_slice(read req.target, 0, bytes_len(read req.target)) {
        ok(tsl) => {
            match Regex.compile(str_slice("^/items/([a-z0-9_-]+)$")) {
                ok(re) => {
                    match Regex.captures(read re, tsl) {
                        ok(caps) => {
                            if caps.matched {
                                match Regex.capture_slice(read caps, tsl, 1) {
                                    ok(slug) => {
                                        match Http.req_body_slice(read req) {
                                            ok(bsl) => {
                                                match Regex.compile(str_slice("secret=[0-9]+")) {
                                                    ok(red_re) => {
                                                        match Regex.replace_all(read red_re, bsl, str_slice("secret=[REDACTED]")) {
                                                            ok(clean_b) => {
                                                                Http.resp_set_status(inout res, 200)
                                                                Http.resp_set_content_type(inout res, "text/plain")
                                                                _ = Http.resp_write_slice(inout res, slug)
                                                                _ = Http.resp_write_bytes(inout res, ":")
                                                                _ = Http.resp_write_bytes(inout res, read clean_b)
                                                                when (inout hits_c) {
                                                                    hits_c = hits_c +% 1
                                                                }
                                                                return ()
                                                            }
                                                            err(_) => {}
                                                        }
                                                    }
                                                    err(_) => {}
                                                }
                                            }
                                            err(_) => {}
                                        }
                                    }
                                    err(_) => {}
                                }
                            } else {
                                Http.resp_set_status(inout res, 404)
                                return ()
                            }
                        }
                        err(_) => {}
                    }
                }
                err(_) => {}
            }
        }
        err(_) => {}
    }
    Http.resp_set_status(inout res, 503)
}

fn run_vopr_once() -> Result(Int, Int) {
    var score = 0
    handle Entropy with OsEntropy {
        var erng = Rand.from_entropy()
        let pick = try map_err(Rand.range_int(inout erng, 10, 20), map_rand_fault)
        if pick < 10 or pick >= 20 {
            return err(99)
        }
        var items = try map_err(list_new(Bytes, 4), |_| => 2)
        _ = try map_err(list_push(inout items, "alpha-1"), |_| => 2)
        _ = try map_err(list_push(inout items, "beta_2"), |_| => 2)
        _ = try map_err(list_push(inout items, "gamma-3"), |_| => 2)
        _ = try map_err(list_push(inout items, "delta_4"), |_| => 2)
        Rand.shuffle(inout erng, inout items)
        if list_len(read items) != 4 {
            return err(99)
        }
        score = score +% 10
    }
    handle Clock with OsClock {
        let t_mono0 = Time.now_mono_ms()
        let wall = Time.now_utc_ms()
        let rfc = try map_err(Time.format_rfc3339_ms(wall), map_time_fault)
        let rsl = try map_err(bytes_slice(read rfc, 0, bytes_len(read rfc)), |_| => 2)
        let parsed = try map_err(Time.parse_rfc3339(rsl), map_time_fault)
        if parsed.unix_ms != wall {
            return err(99)
        }
        let odt = try map_err(Time.from_unix_ms_offset(wall, 330), map_time_fault)
        var obuf = try map_err(buf_new(32), |_| => 2)
        try map_err(Time.append_rfc3339_offset(odt, true, inout obuf), map_time_fault)
        let osl = try map_err(buf_slice(read obuf, 0, buf_len(read obuf)), |_| => 2)
        let parsed2 = try map_err(Time.parse_rfc3339(osl), map_time_fault)
        if parsed2.unix_ms != wall or parsed2.offset_min != 330 {
            return err(99)
        }
        let sp_re = try map_err(Regex.compile(str_slice("[,;]+")), map_regex_fault)
        let parts = try map_err(Regex.split(read sp_re, str_slice("a,b;;c")), map_regex_fault)
        if list_len(read parts) != 3 {
            return err(99)
        }
        if Time.elapsed_ms(t_mono0) < 0 {
            return err(99)
        }
        score = score +% 20

        handle Net with Evented {
            let lst = try map_err(tcp_listen_addr("127.0.0.1", 0), |_| => 11)
            let port = tcp_local_port(read lst)
            with cown hits = 0 {
                with cown ok_clients = 0 {
                    with cown bad_invariant = false {
                        with cown next_cid = 0 {
                            scope {
                                spawn [take lst, hits] {
                                    with l = lst {
                                        var cfg = Http.default_server_config()
                                        cfg.max_conns = 2
                                        cfg.max_active_conns = 2
                                        cfg.max_reqs_per_conn = 2
                                        cfg.max_body_bytes = 2048
                                        cfg.accept_timeout_ms = 500
                                        cfg.idle_timeout_ms = 300
                                        cfg.read_timeout_ms = 500
                                        cfg.write_timeout_ms = 500
                                        _ = Http.serve_concurrent(read l, cfg, hits, vopr_handler)
                                    } close tcp_close_listener(take l)
                                }
                                var ci = 0
                                while ci < 2 {
                                    spawn [port, next_cid, ok_clients, bad_invariant] {
                                        let cid = when (inout next_cid) {
                                            let v = next_cid
                                            next_cid = v +% 1
                                            yield v
                                        }
                                        let target: Bytes = if cid == 0 {
                                            yield "/items/alpha-1"
                                        } else {
                                            yield "/items/beta_2"
                                        }
                                        let expected: Bytes = if cid == 0 {
                                            yield "alpha-1:user=alice&secret=[REDACTED]"
                                        } else {
                                            yield "beta_2:user=alice&secret=[REDACTED]"
                                        }
                                        match buf_new(128) {
                                            ok(rb0) => {
                                                with var rb = rb0 {
                                                    match Http.request("127.0.0.1", port, "POST", read target, "user=alice&secret=98765", inout rb) {
                                                        ok(st) => {
                                                            if st == 200 {
                                                                match buf_slice(read rb, 0, buf_len(read rb)) {
                                                                    ok(bsl) => {
                                                                        if slice_eq_bytes(bsl, read expected) {
                                                                            when (inout ok_clients) {
                                                                                ok_clients = ok_clients +% 1
                                                                            }
                                                                        } else {
                                                                            when (inout bad_invariant) {
                                                                                bad_invariant = true
                                                                            }
                                                                        }
                                                                    }
                                                                    err(_) => {}
                                                                }
                                                            } else if st != 503 {
                                                                when (inout bad_invariant) {
                                                                    bad_invariant = true
                                                                }
                                                            }
                                                        }
                                                        err(_) => {}
                                                    }
                                                } close buf_free(take rb)
                                            }
                                            err(_) => {}
                                        }
                                    }
                                    ci = ci +% 1
                                }
                            }
                            let inv_broken = when (read bad_invariant) {
                                yield bad_invariant
                            }
                            if inv_broken {
                                return err(99)
                            }
                            let got_ok = when (read ok_clients) {
                                yield ok_clients
                            }
                            let srv_hits = when (read hits) {
                                yield hits
                            }
                            if srv_hits < got_ok {
                                return err(99)
                            }
                            score = score +% (got_ok *% 35)
                        }
                    }
                }
            }
        }
    }
    return ok(score)
}

fn main() -> Int {
    _ = run_vopr_once()
    return 0
}

test "phase2c_stdlib_and_http_vopr_invariants" {
    match run_vopr_once() {
        ok(score) => {
            if not sim_fault_fired(2) and not sim_fault_fired(11) {
                expect_eq(score, 100)
            } else {
                expect(score >= 30 and score <= 100)
            }
        }
        err(code) => {
            expect(sim_fault_fired(code))
        }
    }
}
"""


WARM_CHECK_RAIN = r"""module Phase2cWarmCheck

import std.Http
import std.Time
import std.Rand
import std.Regex

fn main() -> Int {
    var rng = Rand.from_seed(42)
    let x = Rand.next_u32(inout rng)
    let ok_dt = is_ok(Time.from_unix_ms(i64(x)))
    let ok_re = is_ok(Regex.compile(str_slice("^a+$")))
    let cfg = Http.default_server_config()
    if ok_dt and ok_re and cfg.max_conns > 0 {
        return 0
    }
    return 1
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="rain-pr28-phase2c-") as td_s:
        td = pathlib.Path(td_s)
        cache = pathlib.Path(os.getenv("RAIN_CACHE_DIR") or td / "cache").absolute()
        env = make_env(cache)

        http_test = td / "http_upgrade_test.rain"
        http_test.write_text(HTTP_SERVER_UPGRADE_RAIN, encoding="utf-8")
        r_http = run_rain(env, ROOT, "test", "--sanitize", http_test)
        assert r_http.returncode == 0, f"http upgrade test failed:\n{r_http.stdout}\n{r_http.stderr}"
        assert "3 passed, 0 failed" in r_http.stdout, r_http.stdout

        vopr_src = td / "phase2c_vopr.rain"
        vopr_src.write_text(VOPR_PHASE2C_RAIN, encoding="utf-8")
        r_zero = run_rain(
            env,
            ROOT,
            "sim",
            "--mode",
            "test",
            "--seeds",
            "16",
            "--jobs",
            "4",
            "--rate",
            "0",
            "--sanitize",
            "--json",
            vopr_src,
        )
        assert r_zero.returncode == 0, f"zero-fault sim failed:\n{r_zero.stdout}\n{r_zero.stderr}"
        zp = json.loads(r_zero.stdout)
        assert zp["ok"] and zp["passed"] == 16 and zp["faults_injected"] == 0, zp

        r_soak = run_rain(
            env,
            ROOT,
            "sim",
            "--mode",
            "test",
            "--seeds",
            "60",
            "--jobs",
            "4",
            "--faults",
            "net,clock,oom,sched",
            "--rate",
            "15",
            "--sanitize",
            "--json",
            vopr_src,
        )
        assert r_soak.returncode == 0, f"60-seed VOPR failed:\n{r_soak.stdout}\n{r_soak.stderr}"
        sp = json.loads(r_soak.stdout)
        assert sp["ok"] and sp["passed"] == 60 and sp["faults_injected"] > 0, sp

        for mod, needle in [
            ("std.Time", "parse_rfc3339"),
            ("std.Rand", "from_seed"),
            ("std.Regex", "replace_all"),
            ("std.Http", "serve_concurrent"),
        ]:
            rdoc = run_rain(env, ROOT, "doc", mod)
            assert rdoc.returncode == 0 and needle in rdoc.stdout, (mod, rdoc.stdout, rdoc.stderr)

        warm_src = td / "warm_check.rain"
        warm_src.write_text(WARM_CHECK_RAIN, encoding="utf-8")
        cold = run_rain(env, ROOT, "check", warm_src)
        assert cold.returncode == 0, (cold.stdout, cold.stderr)
        best_ms = 999999.0
        for _ in range(3):
            t0 = time.monotonic()
            warm = run_rain(env, ROOT, "check", warm_src)
            dt_ms = (time.monotonic() - t0) * 1000.0
            assert warm.returncode == 0, (warm.stdout, warm.stderr)
            if dt_ms < best_ms:
                best_ms = dt_ms
        assert best_ms <= 300.0, f"warm rain check exceeded 300 ms budget: {best_ms:.1f} ms"

    print(
        f"PASS [pr28_phase2c_stdlib_and_http] concurrent Evented Http.serve_concurrent + "
        f"Slowloris/idle/413 guards + HttpConn chunked streaming keep-alive + "
        f"60/60 sanitized VOPR ({sp['events_observed']} events, {sp['faults_injected']} faults) + "
        f"rain doc + warm check {best_ms:.1f} ms"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
