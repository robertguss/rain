import json
import os
import pathlib
import socket
import ssl
import subprocess
import sys
import tempfile
import threading


ROOT = pathlib.Path(__file__).resolve().parents[1]
RAIN = ROOT / "tools" / "rain.py"
EXAMPLE = ROOT / "examples" / "v07c_signal_tls.rain"


def run(argv, env=None):
    return subprocess.run(argv, cwd=ROOT, env=env, text=True, capture_output=True, timeout=120)


def certificate(directory, name):
    cert = directory / f"{name}.pem"
    key = directory / f"{name}.key"
    config = directory / f"{name}.cnf"
    config.write_text(
        "[req]\n"
        "prompt = no\n"
        "distinguished_name = subject\n"
        "x509_extensions = extensions\n"
        "[subject]\n"
        f"CN = {name}\n"
        "[extensions]\n"
        "subjectAltName = DNS:localhost,IP:127.0.0.1\n"
        "basicConstraints = critical,CA:TRUE\n"
        "keyUsage = critical,digitalSignature,keyCertSign\n"
    )
    result = run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2",
                  "-config", str(config), "-out", str(cert), "-keyout", str(key)])
    assert result.returncode == 0, result.stderr
    return cert, key


def native_tls(directory, env):
    cert, key = certificate(directory, "rain")
    other_ca, other_key = certificate(directory, "other")
    example = directory / "tls-example"
    built = run([sys.executable, str(RAIN), "build", "--sanitize", str(EXAMPLE),
                 "-o", str(example)], env)
    assert built.returncode == 0, (built.stdout, built.stderr)
    material = {**env, "RAIN_TLS_CERT": str(cert), "RAIN_TLS_KEY": str(key),
                "RAIN_TLS_CA": str(cert)}
    positive = run([str(example)], material)
    assert positive.returncode == 0 and positive.stdout.strip() == "2", (
        positive.returncode, positive.stdout, positive.stderr
    )
    ip = run([str(example)], {**material, "RAIN_TLS_SERVER_NAME": "127.0.0.1"})
    assert ip.returncode == 0 and ip.stdout.strip() == "2", (ip.returncode, ip.stdout, ip.stderr)
    for wrong in ({"RAIN_TLS_SERVER_NAME": "wrong.invalid"}, {"RAIN_TLS_CA": str(other_ca)},
                  {"RAIN_TLS_KEY": str(other_key)}):
        result = run([str(example)], {**material, **wrong})
        assert result.returncode == 90 and not result.stdout.strip(), (
            wrong, result.returncode, result.stdout, result.stderr
        )
    tamper = directory / "tamper.rain"
    tamper.write_text(
        "module TlsTamper\nimport tls_kit.Tls\n"
        "fn bad(c: inout TlsConn) -> Int { c.token = 0\n return c.token }\n"
        "fn main() -> Int { return 0 }\n"
    )
    (directory / "rain.toml").write_text(
        f'[package]\nname = "tamper"\n[dependencies]\ntls_kit = {{ path = "{ROOT / "examples" / "tls_kit"}" }}\n'
    )
    chk = run([sys.executable, "-B", str(RAIN), "check", str(tamper)], env)
    assert chk.returncode != 0 and "R403" in chk.stderr, (chk.stdout, chk.stderr)
    echo_src = directory / "echo.rain"
    echo_src.write_text(
        "module TlsEcho\nimport tls_kit.Tls\n"
        "fn tls_code(e: TlsError) -> Int {\n"
        "    match e { TlsError.Io(c) => { return c }\n TlsError.Oom => { return 2 }\n _ => { return 90 } }\n"
        "}\n"
        "fn serve_one(ctx: read TlsCtx, lst: read TcpListener) -> Int with Net, Ffi {\n"
        "    match tcp_accept(read lst) {\n"
        "        err(_) => { return 1 }\n"
        "        ok(st) => {\n"
        "            match Tls.tls_accept(read ctx, take st) {\n"
        "                err(c) => { return tls_code(c) }\n"
        "                ok(c0) => {\n"
        "                    with var conn = c0 {\n"
        "                        match buf_new(32768) {\n"
        "                            err(_) => { return 2 }\n"
        "                            ok(b0) => {\n"
        "                                with var buf = b0 {\n"
        "                                    var got = 0\n"
        "                                    while got < 24576 {\n"
        "                                        match Tls.tls_read_buf(inout conn, inout buf, 4096) {\n"
        "                                            ok(n) => { if n == 0 { break }\n got +%= n }\n"
        "                                            err(e) => { return tls_code(e) }\n"
        "                                        }\n"
        "                                    }\n"
        "                                    _ = Tls.tls_write_buf(inout conn, read buf)\n"
        "                                    _ = Tls.tls_shutdown(inout conn)\n"
        "                                    return 0\n"
        "                                } close buf_free(take buf)\n"
        "                            }\n"
        "                        }\n"
        "                    } close Tls.tls_close(take conn)\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n"
        "fn main() -> Int {\n"
        "    handle Net with IoUring {\n"
        "        handle Ffi with AuditedFfi {\n"
        "            handle Files with OsFiles {\n"
        "                handle Env with OsEnv {\n"
        "                    handle Stdio with OsStdio {\n"
        "                        let cert = unwrap_or(file_read(read unwrap_or(env_get(\"RAIN_TLS_CERT\"), \"\")), \"\")\n"
        "                        let key = unwrap_or(file_read(read unwrap_or(env_get(\"RAIN_TLS_KEY\"), \"\")), \"\")\n"
        "                        match Tls.tls_server_ctx(read cert, read key) {\n"
        "                            err(_) => { return 90 }\n"
        "                            ok(c0) => {\n"
        "                                with ctx = c0 {\n"
        "                                    match tcp_listen(0) {\n"
        "                                        err(_) => { return 1 }\n"
        "                                        ok(l0) => {\n"
        "                                            with lst = l0 {\n"
        "                                                var s = \"\"\n"
        "                                                _ = bytes_append_int(inout s, tcp_local_port(read lst))\n"
        "                                                _ = stdio_write(read s)\n"
        "                                                return serve_one(read ctx, read lst)\n"
        "                                            } close tcp_close_listener(take lst)\n"
        "                                        }\n"
        "                                    }\n"
        "                                } close Tls.tls_close_ctx(take ctx)\n"
        "                            }\n"
        "                        }\n"
        "                    }\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )
    echo_bin = directory / "tls-echo"
    eb = run([sys.executable, "-B", str(RAIN), "build", "--sanitize", "--ffi",
              str(ROOT / "examples" / "tls_kit" / "rain.ffi.json"),
              str(echo_src), "-o", str(echo_bin)], env)
    assert eb.returncode == 0, (eb.stdout, eb.stderr)
    proc = subprocess.Popen([str(echo_bin)], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True, env=material)
    port = int(proc.stdout.readline().strip())
    ctx12 = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx12.maximum_version = ssl.TLSVersion.TLSv1_2
    ctx12.load_verify_locations(str(cert))
    rejected = False
    try:
        with socket.create_connection(("127.0.0.1", port), timeout=10) as raw:
            with ctx12.wrap_socket(raw, server_hostname="localhost"):
                pass
    except ssl.SSLError:
        rejected = True
    assert rejected and proc.wait(timeout=10) == 90, rejected

    proc2 = subprocess.Popen([str(echo_bin)], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                             text=True, env=material)
    port2 = int(proc2.stdout.readline().strip())
    relay = socket.create_server(("127.0.0.1", 0))
    relay_port = relay.getsockname()[1]

    def dribble():
        cli_s, _ = relay.accept()
        up_s = socket.create_connection(("127.0.0.1", port2))

        def pump(src, dst, single_limit):
            sent = 0
            try:
                while True:
                    chunk = src.recv(4096)
                    if not chunk:
                        break
                    if sent < single_limit:
                        for byte in chunk:
                            dst.sendall(bytes([byte]))
                            sent += 1
                    else:
                        dst.sendall(chunk)
                        sent += len(chunk)
            except OSError:
                pass
            finally:
                try:
                    dst.shutdown(socket.SHUT_WR)
                except OSError:
                    pass

        t1 = threading.Thread(target=pump, args=(cli_s, up_s, 1500))
        t2 = threading.Thread(target=pump, args=(up_s, cli_s, 0))
        t1.start()
        t2.start()
        t1.join()
        t2.join()
        cli_s.close()
        up_s.close()
        relay.close()

    rt = threading.Thread(target=dribble)
    rt.start()
    ctx13 = ssl.SSLContext(ssl.PROTOCOL_TLS_CLIENT)
    ctx13.minimum_version = ssl.TLSVersion.TLSv1_3
    ctx13.load_verify_locations(str(cert))
    payload = b"R" * 24576
    with socket.create_connection(("127.0.0.1", relay_port), timeout=20) as raw:
        with ctx13.wrap_socket(raw, server_hostname="localhost") as ss:
            ss.sendall(payload)
            got = b""
            while len(got) < len(payload):
                part = ss.recv(4096)
                if not part:
                    break
                got += part
    rt.join(timeout=15)
    assert proc2.wait(timeout=15) == 0 and got == payload, (len(got), proc2.stderr.read())


def simulate_tls(env):
    simulated = run([sys.executable, str(RAIN), "sim", "--sanitize", "--json",
                     "--jobs", "4", "--seeds", "50", "--rate", "15",
                     "--faults", "net,files,clock,oom,sched,crash", str(EXAMPLE)], env)
    assert simulated.returncode == 0, (simulated.stdout, simulated.stderr)
    result = json.loads(simulated.stdout)
    assert result["passed"] == 50 and result["faults_injected"] > 0, result
    return result["faults_injected"]


def main():
    env = {**os.environ, "RAIN_CHECK_LEAKS": "1", "ASAN_OPTIONS": "detect_stack_use_after_return=1",
           "UBSAN_OPTIONS": "halt_on_error=1"}
    with tempfile.TemporaryDirectory(prefix="rain-v07c-tls-") as tmp:
        native_tls(pathlib.Path(tmp), env)
        faults = simulate_tls(env)
    print(
        f"PASS TLS 1.3 HTTPS (native), SIGINT/SIGTERM drain, peer checks and "
        f"50 plaintext-transport VOPR seeds ({faults} faults)"
    )


if __name__ == "__main__":
    main()
