import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from run_all import RAIN_CLI, run_cmd


WORKLOAD = "examples/v07a_mn_fibers.rain"


HEADER = """module Transfer

linear struct Ticket { id: Int }

fn redeem(ticket: take Ticket) -> Int {
    let Ticket { id: number } = ticket
    return number
}
"""


BLOCKING = """
module NestedBlocking

fn read_one(listener: take TcpListener, received: Cown(Int)) -> Result(Unit, Int) with Net {
    with live = listener {
        with stream = try tcp_accept(read live) {
            let body = try tcp_recv(read stream)
            if bytes_eq(read body, "x") {
                when (received) { received +%= 1 }
            }
            return ok(())
        } close tcp_close_stream(take stream)
    } close tcp_close_listener(take live)
}

fn send_one(port: Int) -> Result(Unit, Int) with Net {
    with stream = try tcp_connect_local(port) {
        _ = try tcp_send(read stream, "x")
        return ok(())
    } close tcp_close_stream(take stream)
}

test "Blocking Net in a fiber does not stall its worker" {
    handle Net with Blocking {
        with cown received = 0 {
            with cown ready = false {
                handle Net with IoUring {
                    handle Clock with OsClock {
                        scope {
                            for index in 0 .. 8 {
                                let listener = try tcp_listen(0)
                                let port = tcp_local_port(read listener)
                                spawn [take listener, received] {
                                    handle Net with Blocking {
                                        _ = read_one(take listener, received)
                                    }
                                }
                                spawn [port, ready] {
                                    when (read ready) {
                                        if not ready { retry }
                                    }
                                    _ = send_one(port)
                                }
                            }
                            clock_sleep_ms(30)
                            when (ready) { ready = true }
                        }
                    }
                }
            }
            let total = when (received) { yield received }
            expect_eq(total, 8)
        }
    }
}

fn send_delayed(port: Int) -> Result(Unit, Int) with Net, Clock {
    with stream = try tcp_connect_local(port) {
        clock_sleep_ms(40)
        _ = try tcp_send(read stream, "x")
        return ok(())
    } close tcp_close_stream(take stream)
}

test "A timed Blocking accept returns a Blocking stream" {
    handle Clock with OsClock {
        handle Net with Blocking {
            with listener = try tcp_listen(0) {
                let port = tcp_local_port(read listener)
                scope {
                    spawn [port] { _ = send_delayed(port) }
                    with stream = try tcp_accept_for(read listener, 1000) {
                        let body = try tcp_recv(read stream)
                        expect(bytes_eq(read body, "x"))
                    } close tcp_close_stream(take stream)
                }
            } close tcp_close_listener(take listener)
        }
    }
}
"""


def main():
    with TemporaryDirectory(prefix="rain-spawn-") as scratch:
        path = Path(scratch) / "transfer.rain"
        path.write_text(HEADER + """
fn main() -> Int {
    let first = Ticket { id: 13 }
    let payload = "abcdefghijklmnopqrstuvwxyz0123456789"
    var result = 0
    scope {
        spawn [take first, take payload, var result] {
            result = redeem(take first) +% bytes_len(read payload)
        }
    }
    print_int(result)
    return 0
}
""")
        run = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(path)],
                      {"RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1"})
        assert run.returncode == 0 and run.stdout.strip() == "49", (run.stdout, run.stderr)
        path.write_text("""module ScopeNames

fn main() -> Int {
    scope {
        let _scope_5 = 7
        let _cm_5 = 3
        spawn [_scope_5, _cm_5] { print_int(_scope_5 +% _cm_5) }
    }
    return 0
}
""")
        run = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(path)],
                      {"RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1"})
        assert run.returncode == 0 and run.stdout.strip() == "10", (run.stdout, run.stderr)
        negatives = [
            ("let ticket = Ticket { id: 1 }", "_ = ticket.id", "", "R201"),
            ("let ticket = Ticket { id: 1 }", "_ = redeem(take ticket)",
             "_ = redeem(take ticket)", "R206"),
            ("let ticket = 0", "_ = ticket", "", "R604"),
            ("let bytes = \"loan\"\n let ticket = try bytes_slice(read bytes, 0, 1)",
             "_ = ticket", "", "R101"),
        ]
        for setup, child, after, code in negatives:
            path.write_text(HEADER + f"""
fn bad() -> Result(Int, Int) {{
    {setup}
    scope {{ spawn [take ticket] {{ {child} }} }}
    {after}
    return ok(0)
}}
""")
            chk = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(path)])
            assert chk.returncode != 0, chk.stdout
            assert code in {d["code"] for d in json.loads(chk.stdout)["diagnostics"]}, chk.stdout
        for statements, code in [
            ("var n = 0\n scope { for i in 0 .. 1 { spawn [var n] { n = 1 } } }", "R604"),
            ("scope { for i in 0 .. 1 { let b = \"owned\"\n spawn [b] { _ = b } } }", "R101"),
            ("var n = 0\n scope { spawn [var n] { n = 1 }\n _ = n }", "R604"),
            ("scope { while true { spawn [] { break } } }", "R605"),
            ("spawn [] { _ = 0 }", "R604"),
            ("with cown c = 0 { let erased: Cown(Int) = c\n _ = erased }", "R101"),
            ("scope { with cown c = 0 { spawn [c] { _ = c } } }", "R101"),
        ]:
            path.write_text(HEADER + f"\nfn bad() -> Unit {{\n    {statements}\n}}\n")
            chk = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(path)])
            assert chk.returncode != 0, chk.stdout
            assert code in {d["code"] for d in json.loads(chk.stdout)["diagnostics"]}, chk.stdout
        path.write_text(HEADER + """
fn sneaky_closer(t: take Ticket) -> Unit {
    let Ticket { id: _ } = t
    scope { spawn [] { _ = 1 } }
}
fn bad_iso() -> Int {
    let r = isolate {
        let t = Ticket { id: 1 }
        defer sneaky_closer(take t)
        yield 0
    }
    return unwrap_or(r, 1)
}
""")
        chk = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(path)])
        assert chk.returncode != 0 and "R608" in {
            d["code"] for d in json.loads(chk.stdout)["diagnostics"]
        }, chk.stdout
        path.write_text("""module HardenedRuntime
linear struct Guard { id: Int }
value struct Scope { v: Int }
fn closer_iso(g: take Guard) -> Unit {
    let Guard { id: _ } = g
    _ = isolate { yield 7 }
}
fn run_accepts(srv: read TcpListener, port: Int) -> Int with Net, Clock {
    with cown errs = 0 {
        scope {
            for i in 0 .. 8 {
                spawn [srv, errs] {
                    match tcp_accept_for(read srv, 400) {
                        ok(st) => { tcp_close_stream(take st) }
                        err(c) => { if c != 12 { when (errs) { errs +%= 1 } } }
                    }
                }
            }
            spawn [port] {
                clock_sleep_ms(30)
                for i in 0 .. 4 {
                    match tcp_connect("127.0.0.1", port) {
                        ok(c) => { tcp_close_stream(take c) }
                        err(_) => {}
                    }
                }
            }
        }
        return when (read errs) { yield errs }
    }
}
fn main() -> Int {
    let _caps = 1
    let _env = 2
    let _raw = 3
    let _ctx = Scope { v: _caps +% _env +% _raw }
    let tr = isolate {
        let g = Guard { id: _ctx.v }
        defer closer_iso(take g)
        let x = 1 / 0
        yield x
    }
    if unwrap_err_or(tr, 0) != 90 { return 1 }
    handle Net with IoUring {
        handle Files with MockFiles {
            handle Clock with OsClock {
                match tcp_listen(0) {
                    err(_) => { return 2 }
                    ok(s0) => {
                        with srv = s0 {
                            if run_accepts(read srv, tcp_local_port(read srv)) != 0 { return 3 }
                        } close tcp_close_listener(take srv)
                    }
                }
                with cown ok_cnt = 0 {
                    scope {
                        for i in 0 .. 4 {
                            spawn [ok_cnt] {
                                _ = file_write("f.txt", "hello")
                                match file_open("f.txt", 3) {
                                    ok(f) => {
                                        scope {
                                            spawn [take f, ok_cnt] {
                                                clock_sleep_ms(5)
                                                match buf_new(16) {
                                                    ok(b0) => {
                                                        with var b = b0 {
                                                            match file_read_chunk(read f, inout b, 16) {
                                                                ok(n) => {
                                                                    if n == 5 { when (ok_cnt) { ok_cnt +%= 1 } }
                                                                }
                                                                err(_) => {}
                                                            }
                                                        } close buf_free(take b)
                                                    }
                                                    err(_) => {}
                                                }
                                                file_close(take f)
                                            }
                                        }
                                    }
                                    err(_) => {}
                                }
                            }
                        }
                    }
                    let got_ok = when (read ok_cnt) { yield ok_cnt }
                    if got_ok != 4 { return 4 }
                }
            }
        }
    }
    return 0
}
""")
        run = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(path)],
                      {"RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1",
                       "ASAN_OPTIONS": "detect_stack_use_after_return=1"})
        assert run.returncode == 0, (run.stdout, run.stderr)
        path.write_text(HEADER + """
fn trapped(code: Int) -> Int {
    let outcome = isolate {
        let payload = "an owned value released by fiber-local isolate cleanup"
        if bytes_len(read payload) > 0 {
            panic(code)
        }
        yield -1
    }
    return unwrap_err_or(outcome, -1)
}

fn count() -> Int {
    with cown total = 0 {
        scope {
            for index in 0 .. 210 {
                let ticket = Ticket { id: index }
                spawn [total, take ticket] {
                    let redeemed = trapped(redeem(take ticket))
                    when (total) { total +%= redeemed }
                }
            }
        }
        let result = when (total) { yield total }
        return result
    }
}

fn main() -> Int {
    handle Net with IoUring {
        print_int(count())
    }
    return 0
}
""")
        run = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(path)],
                      {"RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1"})
        assert run.returncode == 0 and run.stdout.strip() == "21945", (run.stdout, run.stderr)
        path.write_text(BLOCKING)
        run = subprocess.run([sys.executable, str(RAIN_CLI), "test", "--sanitize", "--json",
                              str(path)], capture_output=True, text=True, timeout=45,
                             env={**os.environ, "RAIN_CHECK_LEAKS": "1",
                                  "UBSAN_OPTIONS": "halt_on_error=1"})
        assert run.returncode == 0 and json.loads(run.stdout)["passed"] == 2, run
    env = {"RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1",
           "ASAN_OPTIONS": "detect_stack_use_after_return=1"}
    run = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", WORKLOAD], env)
    assert run.returncode == 0 and run.stdout.strip() == "220", (run.stdout, run.stderr)
    replay = run_cmd([sys.executable, str(RAIN_CLI), "sim", "--seeds", "50", "--jobs", "4",
                      "--rate", "15", "--sanitize", "--json", WORKLOAD], env)
    assert replay.returncode == 0, (replay.stdout, replay.stderr)
    report = json.loads(replay.stdout)
    assert report["passed"] == 50 and report["faults_injected"] > 0, report
    print(f"PASS [v0.7 spawn] ownership, 220 native TCP fibers and 50 VOPR seeds "
          f"({report['faults_injected']} faults)")


if __name__ == "__main__":
    main()
