import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from time import monotonic


ROOT = Path(__file__).resolve().parents[1]
WIRE_LIMIT = 16 * 1024 * 1024


def upstream(listener, cases):
    port = listener.getsockname()[1]
    for method, path, _, _, parts in cases:
        conn, _ = listener.accept()
        if path == "final":
            started = monotonic()
        with conn:
            conn.settimeout(8)
            request = bytearray()
            while b"\r\n\r\n" not in request:
                data = conn.recv(4096)
                assert data and len(request) < 65536
                request.extend(data)
            head = request.split(b"\r\n\r\n")[0].decode("ascii").split("\r\n")
            assert head[0] == f"{method} /{path} HTTP/1.1", head
            assert f"Host: 127.0.0.1:{port}" in head, head
            for part in parts:
                conn.sendall(part)
    conn, _ = listener.accept()
    with conn, conn.makefile("rb") as reader:
        method, target, version = reader.readline().split()
        assert method == b"GET" and version == b"HTTP/1.1"
        assert target.startswith(b"/ready/")
        server_port = int(target[len(b"/ready/"):])
        while True:
            line = reader.readline()
            assert line
            if line == b"\r\n":
                break
        conn.sendall(b"HTTP/1.1 204 No Content\r\n\r\n")
    elapsed = monotonic() - started
    with socket.create_connection(("127.0.0.1", server_port), timeout=8) as client:
        with client.makefile("rb") as reader:
            client.sendall(b"HEAD /index HTTP/1.1\r\nHost: localhost\r\n\r\n")
            assert reader.readline() == b"HTTP/1.1 200 OK\r\n"
            fields = []
            while True:
                line = reader.readline()
                assert line
                if line == b"\r\n":
                    break
                fields.append(line)
            assert b"Content-Length: 5\r\n" in fields
            client.sendall(b"POST /upload HTTP/1.1\r\nHost: localhost\r\nContent-Length: 1048576\r\n\r\n")
            client.sendall(b"x" * (1024 * 1024))
            assert reader.readline() == b"HTTP/1.1 204 No Content\r\n"
            while True:
                line = reader.readline()
                assert line and not line.lower().startswith(b"content-length:")
                if line == b"\r\n":
                    break
            assert reader.read(1) == b""
    return elapsed


def program(port, cases):
    calls = "\n".join(
        f'        try check_case({port}, "{method}", "/{path}", {status}, {size})'
        for method, path, status, size, _ in cases
    )
    return '''
module ReviewHttp
import std.Http

fn http_err_code(e: HttpError) -> Int {
    match e {
        HttpError.Io(c) => {
            return c
        }
        HttpError.Oom => {
            return 2
        }
        _ => {
            return 89
        }
    }
}

fn check_case(port: Int, method: read Bytes, target: read Bytes, status: Int, size: Int) -> Result(Unit, Int) with Net {
    with var out = try buf_new(128) {
        let st = try map_err(Http.request("127.0.0.1", port, read method, read target, "", inout out), http_err_code)
        if st != status or buf_len(read out) != size {
            return err(90)
        }
        if size > 0 {
            let first = try buf_slice(read out, 0, 1)
            let last = try buf_slice(read out, size -% 1, 1)
            if not slice_eq(first, str_slice("x")) or not slice_eq(last, str_slice("x")) {
                return err(91)
            }
        }
    } close buf_free(take out)
    return ok(())
}

fn run() -> Result(Int, Int) {
    handle Net with Blocking {
CALLS
        with var listener = try tcp_listen_addr("127.0.0.1", 0) {
            var ready = "/ready/"
            try bytes_append_int(inout ready, tcp_local_port(read listener))
            try check_case(PYPORT, "GET", read ready, 204, 0)
            let served = try map_err(Http.serve(read listener, 1, 3, |method, target, body, out| {
                if bytes_eq(read method, "HEAD") {
                    _ = buf_append_bytes(inout out, "index")
                    return 200
                }
                if buf_len(read body) == 1048576 {
                    return 204
                }
                return 500
            }), http_err_code)
            if served != 2 {
                return err(93)
            }
        } close tcp_close_listener(take listener)
    }
    return ok(0)
}

fn main() -> Int {
    let res = run()
    if is_ok(res) {
        return 0
    }
    return unwrap_err_or(res, 92)
}
'''.replace("CALLS", calls).replace("PYPORT", str(port))


def main():
    head = b"HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n"
    interim = b"HTTP/1.1 103 Early Hints\r\nLink: </a>\r\n\r\n"
    chunk = b"HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n"
    mb = 1024 * 1024
    cases = [
        ("GET", "final", 200, 3,
         [interim * 2 + b"HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nxxx"]),
        ("GET", "unchanged", 304, 0,
         [b"HTTP/1.1 304 Not Modified\r\nContent-Length: 20000000\r\n\r\n"]),
        ("HEAD", "index", 200, 0, [b"HTTP/1.1 200 OK\r\nContent-Length: 500\r\n\r\n"]),
        ("GET", "chunks", 200, mb,
         [chunk, b'100000;note="one chunk"\r\n', b"x" * mb, b"\r\n0\r\nX-Sum: yes\r\n\r\n"]),
        ("GET", "large", 200, mb, [b"HTTP/1.1 200 OK\r\nContent-Length: 1048576\r\n\r\n", b"x" * mb]),
        ("GET", "boundary", 200, WIRE_LIMIT - len(head), [head, b"x" * (WIRE_LIMIT - len(head))]),
    ]
    with tempfile.TemporaryDirectory(prefix="rain-http-interop-") as tmp, socket.socket() as listener:
        listener.bind(("127.0.0.1", 0))
        listener.listen()
        listener.settimeout(8)
        entry = Path(tmp) / "interop.rain"
        entry.write_text(program(listener.getsockname()[1], cases))
        env = {**os.environ, "RAIN_CHECK_LEAKS": "1"}
        binary = Path(tmp) / "interop"
        cmd = [sys.executable, "-B", str(ROOT / "tools/rain.py"), "build", "--sanitize",
               "-o", str(binary), str(entry)]
        subprocess.run(cmd, cwd=ROOT, env=env, timeout=120, check=True)
        with ThreadPoolExecutor(max_workers=1) as pool:
            worker = pool.submit(upstream, listener, cases)
            try:
                subprocess.run([binary], cwd=ROOT, env=env, timeout=30, check=True)
                elapsed = worker.result(timeout=10)
            finally:
                listener.close()
    print(f"PASS HTTP interop: six client responses in {elapsed:.3f}s; "
          "HEAD, 1 MiB upload, idle keep-alive accounting and 16 MiB wire limit")


if __name__ == "__main__":
    main()
