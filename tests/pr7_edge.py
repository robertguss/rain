import argparse
import asyncio
import base64
import contextlib
import errno
import json
import os
from pathlib import Path
import pty
import resource
import shutil
import signal
import ssl
import subprocess
import sys
import tempfile
from time import perf_counter

from pr7_tls import certificate


ROOT = Path(__file__).resolve().parents[1]
RAIN = ROOT / "tools" / "rain.py"
SOURCE = ROOT / "examples" / "workloads" / "edge_proxy.rain"
CLIENTS = 1050
TOKEN = b"rain-test-token-012345"
BEARER = b"Bearer " + base64.b64encode(TOKEN)
SAN_ENV = {
    "ASAN_OPTIONS": "detect_stack_use_after_return=1",
    "UBSAN_OPTIONS": "halt_on_error=1",
    "TSAN_OPTIONS": "halt_on_error=1",
    "RAIN_CHECK_LEAKS": "1",
}


def run(*args, env=None, timeout=600):
    completed = subprocess.run(args, cwd=ROOT, env=env, capture_output=True, text=True,
                               timeout=timeout)
    assert completed.returncode == 0, (args, completed.stdout[-4000:], completed.stderr[-4000:])
    return completed.stdout


def build(target, flags=(), env=None):
    run(sys.executable, "-B", str(RAIN), "build", *flags, str(SOURCE), "-o", str(target),
        env=env if env is not None else os.environ)


@contextlib.contextmanager
def available_descriptors():
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    need = 2 * CLIENTS + 384
    if soft != resource.RLIM_INFINITY and soft < need:
        assert hard == resource.RLIM_INFINITY or hard >= need, (hard, need)
        resource.setrlimit(resource.RLIMIT_NOFILE, (need, hard))
    try:
        yield
    finally:
        resource.setrlimit(resource.RLIMIT_NOFILE, (soft, hard))


async def upstream_request(reader, writer):
    try:
        raw = await reader.readuntil(b"\r\n\r\n")
        first, *headers = raw.split(b"\r\n")
        method, target, _ = first.split()
        payload = b""
        for hdr in headers:
            if hdr.lower().startswith(b"content-length:"):
                payload = await reader.readexactly(int(hdr.split(b":", 1)[1]))
        if target == b"/huge":
            writer.write(b"HTTP/1.1 200 OK\r\nContent-Length: 2097152\r\nConnection: close\r\n\r\n"
                         + b"X" * 4096)
            await writer.drain()
            return
        response = method + b" " + target + b"|" + payload
        writer.write(b"HTTP/1.1 200 OK\r\nContent-Length: " + str(len(response)).encode() +
                     b"\r\nConnection: close\r\n\r\n" + response)
        await writer.drain()
    except (asyncio.IncompleteReadError, ConnectionError):
        pass
    finally:
        writer.close()
        with contextlib.suppress(ConnectionError):
            await writer.wait_closed()


class ProxyLog:
    def __init__(self, master):
        self.master = master
        self.queue = asyncio.Queue()
        self.events = []
        self.rest = b""
        self.error = None
        self.loop = asyncio.get_running_loop()
        self.loop.add_reader(self.master, self.read)

    def read(self):
        try:
            block = os.read(self.master, 65536)
        except OSError as error:
            if error.errno != errno.EIO:
                self.error = error
            block = b""
        if not block:
            self.loop.remove_reader(self.master)
            self.queue.put_nowait(None)
            return
        *lines, self.rest = (self.rest + block).split(b"\n")
        for line in lines:
            try:
                event = json.loads(line)
            except json.JSONDecodeError:
                self.error = line
                self.queue.put_nowait(None)
            else:
                self.events.append(event)
                self.queue.put_nowait(event)

    async def ready(self):
        event = await asyncio.wait_for(self.queue.get(), 30)
        assert event and event["msg"].startswith("listening-"), (event, self.error)
        return event["req_id"]

    async def summary(self):
        while True:
            event = await asyncio.wait_for(self.queue.get(), 30)
            assert event is not None, (self.events[-3:], self.error)
            if event.get("event") == "drained":
                return event

    def close(self):
        self.loop.remove_reader(self.master)
        os.close(self.master)


@contextlib.asynccontextmanager
async def proxy_process(binary, backend, material, tls, rate):
    config = {
        **os.environ,
        **SAN_ENV,
        **material,
        "RAIN_EDGE_PROTOCOL": "https" if tls else "http",
        "RAIN_EDGE_BIND": "127.0.0.1",
        "RAIN_EDGE_PORT": "0",
        "RAIN_EDGE_UPSTREAM": "127.0.0.1",
        "RAIN_EDGE_UPSTREAM_PORT": str(backend.sockets[0].getsockname()[1]),
        "RAIN_EDGE_TOKEN": TOKEN.decode(),
        "RAIN_EDGE_RATE": str(rate),
    }
    master, slave = pty.openpty()
    try:
        process = await asyncio.create_subprocess_exec(str(binary), stdout=slave,
                                                        stderr=asyncio.subprocess.PIPE, env=config)
    except BaseException:
        os.close(master)
        raise
    finally:
        os.close(slave)
    events = ProxyLog(master)
    errors = asyncio.create_task(process.stderr.read())
    try:
        yield process, events, await events.ready()
        assert await asyncio.wait_for(process.wait(), 30) == 0, (await errors).decode()
        assert not await errors, (await errors).decode()
        assert events.error is None, events.error
    finally:
        if process.returncode is None:
            process.kill()
            await process.wait()
        events.close()


def ssl_context(cert):
    context = ssl.create_default_context(cafile=str(cert))
    context.minimum_version = ssl.TLSVersion.TLSv1_3
    context.maximum_version = ssl.TLSVersion.TLSv1_3
    return context


async def connect(port, context):
    params = {} if context is None else {
        "ssl": context, "server_hostname": "localhost", "ssl_handshake_timeout": 25,
        "ssl_shutdown_timeout": 3,
    }
    reader, writer = await asyncio.wait_for(
        asyncio.open_connection("127.0.0.1", port, **params), 25)
    if context is not None:
        assert writer.get_extra_info("ssl_object").version() == "TLSv1.3"
    return reader, writer


def request(method=b"GET", target=b"/api", payload=b"", auth=BEARER, extra=b""):
    auth_line = b"" if auth is None else b"Authorization: " + auth + b"\r\n"
    return (method + b" " + target + b" HTTP/1.1\r\nHost: localhost\r\n" +
            auth_line + extra + b"Content-Length: " + str(len(payload)).encode() +
            b"\r\n\r\n" + payload)


async def exchange(reader, writer, payload):
    try:
        writer.write(payload)
        await writer.drain()
        header = await asyncio.wait_for(reader.readuntil(b"\r\n\r\n"), 25)
        status = int(header.split(b"\r\n", 1)[0].split()[1])
        fields = dict(line.lower().split(b":", 1) for line in header.split(b"\r\n")[1:-2])
        assert fields[b"connection"].strip() == b"close", fields
        size = int(fields.get(b"content-length", b"0"))
        body = await asyncio.wait_for(reader.readexactly(size), 25)
        return status, fields, body
    finally:
        writer.close()
        with contextlib.suppress(ConnectionError):
            await writer.wait_closed()


async def assert_exchange(port, ssl_ctx, payload, status, expected_body=b"", required=None):
    reader, writer = await connect(port, ssl_ctx)
    got, fields, body = await exchange(reader, writer, payload)
    assert got == status and body == expected_body, (got, status, body)
    if required is not None:
        key, value = required
        assert fields.get(key, b"").strip() == value, fields


async def correctness(binary, backend, material, context):
    async with proxy_process(binary, backend, material, tls=True, rate=2) as (p, logs, port):
        await assert_exchange(port, context, request(auth=None), 401,
                              required=(b"www-authenticate", b"bearer"))
        await assert_exchange(port, context, request(auth=BEARER[:-1] + b"A"), 401)
        await assert_exchange(port, context, request(extra=b"Authorization: " + BEARER + b"\r\n"),
                              401)
        await assert_exchange(port, context, request(extra=b"Transfer-Encoding: chunked\r\n"), 400)
        standalone_chunked = (b"POST /chk HTTP/1.1\r\nHost: localhost\r\nAuthorization: "
                              + BEARER + b"\r\nTransfer-Encoding: chunked\r\n\r\n")
        await assert_exchange(port, context, standalone_chunked, 400)
        oversized_hdr = (b"POST /big HTTP/1.1\r\nHost: localhost\r\nAuthorization: "
                         + BEARER + b"\r\nContent-Length: 999999\r\n\r\n")
        await assert_exchange(port, context, oversized_hdr, 413)
        await assert_exchange(port, context, request(target=b"http://example.invalid/abc"), 400)
        await assert_exchange(port, context, request(method=b"PUT"), 405,
                              required=(b"allow", b"get, post"))
        await assert_exchange(port, context, request(target=b"/api?q=rain"), 200,
                              b"GET /api?q=rain|")
        await assert_exchange(port, context, request(b"POST", b"/echo", b"rain"), 200,
                              b"POST /echo|rain")
        await assert_exchange(port, context, request(), 429)
        p.send_signal(signal.SIGTERM)
        counts = await logs.summary()
        assert counts["denied"] == 3 and counts["bad"] == 5, counts
        assert counts["forwarded"] == 2 and counts["limited"] == 1, counts
        assert counts["started"] == counts["finished"] == 11, counts
        assert counts["p99_ms"] >= counts["p50_ms"] >= 0, counts
    async with proxy_process(binary, backend, {}, tls=False, rate=10) as (p, logs, port):
        await assert_exchange(port, None, request(), 200, b"GET /api|")
        await assert_exchange(port, None, request(target=b"/huge"), 502)
        await assert_exchange(port, None, request(target=b"/p1") + request(target=b"/p2"),
                              200, b"GET /p1|")
        r_f, w_f = await connect(port, None)
        frag_hdr = (b"POST /frag HTTP/1.1\r\nHost: localhost\r\nAuthorization: "
                    + BEARER + b"\r\nContent-Length: 600\r\n\r\n")
        w_f.write(frag_hdr)
        await w_f.drain()
        for _ in range(60):
            w_f.write(b"a" * 10)
            await w_f.drain()
            await asyncio.sleep(0.001)
        got_f, _, body_f = await exchange(r_f, w_f, b"")
        assert got_f == 200 and body_f == b"POST /frag|" + b"a" * 600, (got_f, len(body_f))
        p.send_signal(signal.SIGINT)
        counts = await logs.summary()
        assert counts["started"] == counts["finished"] == 4 and counts["forwarded"] == 3, counts


def peak_rss(pid):
    proc = Path(f"/proc/{pid}/status")
    if proc.is_file():
        try:
            lines = proc.read_text().splitlines()
        except OSError:
            return 0
        line = next((ln for ln in lines if ln.startswith("VmHWM:")), None)
        return int(line.split()[1]) if line is not None else 0
    result = subprocess.run(["ps", "-o", "rss=", "-p", str(pid)], capture_output=True, text=True)
    return int(result.stdout.strip()) if result.returncode == 0 and result.stdout.strip() else 0


async def stress(binary, backend, material, context, count):
    async with proxy_process(binary, backend, material, tls=True, rate=10_000) as (p, logs, port):
        start = perf_counter()
        clients = []
        for first in range(0, count, 48):
            clients.extend(await asyncio.gather(
                *(connect(port, context) for _ in range(first, min(first + 48, count)))))
        opened = perf_counter()
        memory = peak_rss(p.pid)
        p.send_signal(signal.SIGTERM)
        tasks = [exchange(reader, writer, request()) for reader, writer in clients]
        for first in range(0, count, 64):
            outcomes = await asyncio.gather(*tasks[first:first + 64])
            assert all(s == 200 and body == b"GET /api|" for s, _, body in outcomes), outcomes[:5]
            memory = max(memory, peak_rss(p.pid)) if p.returncode is None else memory
        finished = perf_counter()
        summary = await logs.summary()
        assert summary["peak"] == count and summary["started"] == summary["finished"] == count, summary
        assert summary["forwarded"] == count, summary
        return {
            "connections": count,
            "handshakes_per_s": round(count / (opened - start), 1),
            "responses_per_s": round(count / (finished - opened), 1),
            "connections_per_s": round(count / (finished - start), 1),
            "sampled_peak_rss_kib": memory,
            "p50_ms": summary["p50_ms"],
            "p99_ms": summary["p99_ms"],
        }


async def native(binary, directory, check, count):
    cert, key = certificate(directory, "edge")
    material = {"RAIN_TLS_CERT": str(cert), "RAIN_TLS_KEY": str(key)}
    context = ssl_context(cert)
    async with await asyncio.start_server(upstream_request, "127.0.0.1", 0, backlog=128) as backend:
        if check:
            await correctness(binary, backend, material, context)
        if count:
            return await stress(binary, backend, material, context, count)
    return None


def threaded_compiler(directory):
    compiler = shutil.which(os.environ.get("RAIN_CC", "clang"))
    wrapper = directory / "clang-tsan"
    wrapper.write_text(
        f"#!{sys.executable}\n"
        "import os, sys\n"
        f"cc = {compiler!r}\n"
        "args = sys.argv[1:]\n"
        "if not any('/toolchain/' in arg for arg in args):\n"
        "    args += ['-O1', '-g', '-fsanitize=thread']\n"
        "os.execv(cc, [cc, *args])\n"
    )
    wrapper.chmod(0o700)
    return {**os.environ, "RAIN_CC": str(wrapper)}


def vopr(seeds):
    clean = json.loads(run(sys.executable, "-B", str(RAIN), "sim", "--jobs", "2", "--seeds", "5",
                           "--faults", "net,files,clock,oom,sched,crash", "--rate", "0",
                           "--sanitize", "--json", str(SOURCE), env={**os.environ, **SAN_ENV}))
    assert clean["passed"] == 5 and clean["failed"] == 0 and clean["faults_injected"] == 0, clean
    output = run(sys.executable, "-B", str(RAIN), "sim", "--jobs", "8", "--seeds", str(seeds),
                 "--faults", "net,files,clock,oom,sched,crash", "--rate", "15", "--sanitize",
                 "--json", str(SOURCE), env={**os.environ, **SAN_ENV})
    result = json.loads(output)
    assert result["passed"] == result["seeds_run"] == seeds and result["failed"] == 0, result
    assert result["events_observed"] > result["faults_injected"] > 0, result
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--mode", choices=("all", "native", "tsan", "vopr", "bench"), default="all")
    parser.add_argument("--seeds", type=int, default=5000)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="rain-edge-proxy-") as tmp:
        directory = Path(tmp)
        binary = directory / "edge"
        if args.mode in ("native", "bench", "all"):
            build(binary, ("--release",) if args.mode == "bench" else ("--sanitize",))
            with available_descriptors():
                report = asyncio.run(native(binary, directory, args.mode != "bench", CLIENTS))
            print(json.dumps(report), flush=True)
        if args.mode in ("tsan", "all"):
            build(binary, env=threaded_compiler(directory))
            with available_descriptors():
                report = asyncio.run(native(binary, directory, True, CLIENTS))
            print("PASS TSan " + json.dumps(report), flush=True)
        if args.mode in ("vopr", "all"):
            result = vopr(args.seeds)
            print(f"PASS edge proxy VOPR {result['passed']}/{args.seeds} "
                  f"({result['events_observed']} events, {result['faults_injected']} faults)", flush=True)


if __name__ == "__main__":
    main()
