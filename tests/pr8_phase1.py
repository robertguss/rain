import asyncio
import contextlib
import hashlib
import json
import os
from pathlib import Path
import resource
import shutil
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
RAIN = ROOT / "tools" / "rain.py"
SAN_ENV = {
    "RAIN_CHECK_LEAKS": "1",
    "UBSAN_OPTIONS": "halt_on_error=1",
    "ASAN_OPTIONS": "detect_stack_use_after_return=1",
}


def run_cli(env, *args, timeout=180):
    return subprocess.run(
        [sys.executable, "-B", str(RAIN), *[str(a) for a in args]],
        cwd=ROOT,
        env=env,
        capture_output=True,
        text=True,
        timeout=timeout,
    )


def tsan_env(directory, base_env):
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
    return {**base_env, "RAIN_CC": str(wrapper), "TSAN_OPTIONS": "halt_on_error=1"}


def measure_bss_bytes(binary):
    res = subprocess.run(["size", str(binary)], capture_output=True, text=True)
    if res.returncode != 0:
        return None
    lines = [ln.strip() for ln in res.stdout.splitlines() if ln.strip()]
    if len(lines) < 2:
        return None
    parts = lines[1].split()
    if len(parts) >= 3 and parts[2].isdigit():
        return int(parts[2])
    return None


def check_ten_thousand_fibers(root, env, t_env):
    src = root / "fibers_10k.rain"
    template = """module FibersTenK

const COUNT: Int = __COUNT__

value struct Gate {
    arrived: Int,
    released: Bool,
    finished: Int
}

fn worker(id: Int, gate: Cown(Gate)) -> Unit with Clock {
    if (id & 31) == 0 {
        clock_sleep_ms(1)
    }
    when (inout gate) {
        gate.arrived +%= 1
    }
    when (read gate) {
        if not gate.released {
            retry
        }
    }
    when (inout gate) {
        gate.finished +%= 1
    }
}

fn main() -> Int {
    handle Net with IoUring {
        handle Clock with OsClock {
            with cown gate = (Gate { arrived: 0, released: false, finished: 0 }) {
                scope {
                    for i in 0 .. COUNT {
                        spawn [i, gate] {
                            worker(i, gate)
                        }
                    }
                    when (read gate) {
                        if gate.arrived < COUNT {
                            retry
                        }
                    }
                    when (inout gate) {
                        gate.released = true
                    }
                }
                let final = when (read gate) {
                    yield gate
                }
                print_int(final.arrived)
                print_int(final.finished)
                if final.arrived != COUNT or final.finished != COUNT {
                    return 1
                }
            }
        }
    }
    return 0
}
"""
    src.write_text(template.replace("__COUNT__", "10000"))
    res = run_cli(env, "run", "--sanitize", src)
    assert res.returncode == 0 and res.stdout.strip().splitlines() == ["10000", "10000"], (
        res.returncode,
        res.stdout,
        res.stderr,
    )
    rel_bin = root / "fibers_10k_rel"
    built = run_cli(env, "build", "--release", src, "-o", rel_bin)
    assert built.returncode == 0, (built.stdout, built.stderr)
    bss = measure_bss_bytes(rel_bin)
    if bss is not None:
        assert bss < 262144, f"expected fiber binary BSS < 256 KiB, got {bss}"
    tsan_src = root / "fibers_2k_tsan.rain"
    tsan_src.write_text(template.replace("__COUNT__", "2000"))
    tres = run_cli(t_env, "run", tsan_src)
    assert tres.returncode == 0 and tres.stdout.strip().splitlines() == ["2000", "2000"], (
        tres.returncode,
        tres.stdout,
        tres.stderr,
    )
    return bss


def raise_nofile():
    soft, hard = resource.getrlimit(resource.RLIMIT_NOFILE)
    for target in (16384, 10240, 8192, 6144):
        if hard != resource.RLIM_INFINITY and target > hard:
            continue
        if soft != resource.RLIM_INFINITY and soft >= target:
            return soft
        try:
            resource.setrlimit(resource.RLIMIT_NOFILE, (target, hard))
            return target
        except (OSError, ValueError):
            continue
    return soft


async def run_tcp_echo_clients(port, count):
    async def open_one():
        return await asyncio.wait_for(asyncio.open_connection("127.0.0.1", port), 20)

    clients = []
    for start in range(0, count, 128):
        batch = range(start, min(start + 128, count))
        clients.extend(await asyncio.gather(*(open_one() for _ in batch)))

    async def ping(reader, writer):
        try:
            writer.write(b"z")
            await writer.drain()
            got = await asyncio.wait_for(reader.readexactly(1), 20)
            assert got == b"z", got
        finally:
            writer.close()
            with contextlib.suppress(ConnectionError):
                await writer.wait_closed()

    for start in range(0, count, 128):
        await asyncio.gather(*(ping(r, w) for r, w in clients[start:start + 128]))


def check_concurrent_tcp_fibers(root, env):
    nofile = raise_nofile()
    count = 5000 if (nofile == resource.RLIM_INFINITY or nofile >= 5600) else max(1500, nofile - 600)
    src = root / "tcp_many.rain"
    src.write_text(f"""module TcpMany

const TARGET: Int = {count}

value struct State {{
    accepted: Int,
    echoed: Int
}}

fn handle_conn(conn: take TcpStream, st: Cown(State)) -> Unit with Net {{
    with live = conn {{
        when (inout st) {{
            st.accepted +%= 1
        }}
        match tcp_recv(read live) {{
            ok(msg) => {{
                if bytes_len(read msg) == 1 and is_ok(tcp_send(read live, read msg)) {{
                    when (inout st) {{
                        st.echoed +%= 1
                    }}
                }}
            }}
            err(_) => {{
            }}
        }}
    }} close tcp_close_stream(take live)
}}

fn serve() -> Result(Int, Int) with Net, Stdio {{
    with lst = try tcp_listen(0) {{
        var p = ""
        try bytes_append_int(inout p, tcp_local_port(read lst))
        _ = stdio_write(read p)
        with cown st = (State {{ accepted: 0, echoed: 0 }}) {{
            scope {{
                for i in 0 .. TARGET {{
                    let conn = try tcp_accept(read lst)
                    spawn [take conn, st] {{
                        handle_conn(take conn, st)
                    }}
                }}
            }}
            let done = when (read st) {{
                yield st
            }}
            if done.accepted != TARGET or done.echoed != TARGET {{
                return err(1)
            }}
            return ok(done.echoed)
        }}
    }} close tcp_close_listener(take lst)
}}

fn main() -> Int {{
    handle Net with IoUring {{
        handle Stdio with OsStdio {{
            match serve() {{
                ok(n) => {{
                    print_int(n)
                    return 0
                }}
                err(c) => {{
                    return c
                }}
            }}
        }}
    }}
}}
""")
    binary = root / "tcp_many_bin"
    built = run_cli(env, "build", "--release", src, "-o", binary)
    assert built.returncode == 0, (built.stdout, built.stderr)
    proc = subprocess.Popen(
        [str(binary)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
        env=env,
    )
    try:
        port = int(proc.stdout.readline().strip())
        asyncio.run(run_tcp_echo_clients(port, count))
        out, err = proc.communicate(timeout=30)
        assert proc.returncode == 0 and out.strip() == str(count), (proc.returncode, out, err)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait()
    return count


def check_async_dns(root, env, t_env):
    src = root / "async_dns.rain"
    src.write_text("""module AsyncDns

fn serve_tcp(listener: take TcpListener, served: Cown(Int), count: Int) -> Unit with Net {
    with lst = listener {
        scope {
            for i in 0 .. count {
                match tcp_accept(read lst) {
                    ok(st) => {
                        spawn [take st, served] {
                            with live = st {
                                match tcp_recv(read live) {
                                    ok(msg) => {
                                        if bytes_eq(read msg, "ping") {
                                            if is_ok(tcp_send(read live, "pong")) {
                                                when (inout served) {
                                                    served +%= 1
                                                }
                                            }
                                        }
                                    }
                                    err(_) => {
                                    }
                                }
                            } close tcp_close_stream(take live)
                        }
                    }
                    err(_) => {
                    }
                }
            }
        }
    } close tcp_close_listener(take lst)
}

fn client_ping(port: Int, ok_cnt: Cown(Int)) -> Unit with Net {
    match tcp_connect_local(port) {
        ok(st) => {
            with live = st {
                if is_ok(tcp_send(read live, "ping")) {
                    match tcp_recv(read live) {
                        ok(rep) => {
                            if bytes_eq(read rep, "pong") {
                                when (inout ok_cnt) {
                                    ok_cnt +%= 1
                                }
                            }
                        }
                        err(_) => {
                        }
                    }
                }
            } close tcp_close_stream(take live)
        }
        err(_) => {
        }
    }
}

fn resolve_worker(host: read Bytes, ok_cnt: Cown(Int), fail_cnt: Cown(Int)) -> Unit with Net {
    match dns_resolve(read host) {
        ok(ips) => {
            let n = list_len(read ips)
            list_free(take ips)
            if n > 0 {
                when (inout ok_cnt) {
                    ok_cnt +%= 1
                }
            }
        }
        err(_) => {
            when (inout fail_cnt) {
                fail_cnt +%= 1
            }
        }
    }
}

fn run_native() -> Result(Int, Int) with Net {
    let direct = try dns_resolve("localhost")
    let direct_n = list_len(read direct)
    list_free(take direct)
    if direct_n <= 0 {
        return err(1)
    }
    let lst = try tcp_listen(0)
    let port = tcp_local_port(read lst)
    with cown served = 0 {
        with cown echoed = 0 {
            with cown dns_ok = 0 {
                with cown dns_fail = 0 {
                    scope {
                        spawn [take lst, served] {
                            serve_tcp(take lst, served, 32)
                        }
                        for i in 0 .. 24 {
                            spawn [dns_ok, dns_fail] {
                                resolve_worker("localhost", dns_ok, dns_fail)
                            }
                        }
                        for i in 0 .. 8 {
                            spawn [dns_ok, dns_fail] {
                                resolve_worker("nonexistent.rain.invalid", dns_ok, dns_fail)
                            }
                        }
                        for i in 0 .. 32 {
                            spawn [port, echoed] {
                                client_ping(port, echoed)
                            }
                        }
                    }
                    let s = when (read served) { yield served }
                    let e = when (read echoed) { yield echoed }
                    let dok = when (read dns_ok) { yield dns_ok }
                    let dfail = when (read dns_fail) { yield dns_fail }
                    if s != 32 or e != 32 or dok != 24 or dfail != 8 {
                        return err(2)
                    }
                    return ok(s +% e +% dok +% dfail)
                }
            }
        }
    }
}

fn main() -> Int {
    if sim_is_active() {
        sim_dns_register("svc.rain.local", "10.0.0.7")
        handle Net with IoUring {
            match dns_resolve("svc.rain.local") {
                ok(ips) => {
                    var good = false
                    if list_len(read ips) == 1 {
                        match list_get(read ips, 0) {
                            ok(ip) => { good = bytes_eq(read ip, "10.0.0.7") }
                            err(_) => {}
                        }
                    }
                    list_free(take ips)
                    if not good {
                        return 1
                    }
                }
                err(code) => {
                    if not (code == 11 and sim_fault_fired(11)) and
                       not (code == 2 and sim_fault_fired(2)) {
                        return 2
                    }
                }
            }
        }
        return 0
    }
    handle Net with IoUring {
        match run_native() {
            ok(total) => {
                print_int(total)
                return 0
            }
            err(c) => {
                print_int(0 -% c)
                return 1
            }
        }
    }
}
""")
    san = run_cli(env, "run", "--sanitize", src)
    assert san.returncode == 0 and san.stdout.strip() == "96", (san.returncode, san.stdout, san.stderr)
    tsan = run_cli(t_env, "run", src)
    assert tsan.returncode == 0 and tsan.stdout.strip() == "96", (
        tsan.returncode,
        tsan.stdout,
        tsan.stderr,
    )
    sim = run_cli(env, "sim", "--seeds", "20", "--rate", "15", "--sanitize", "--json", src)
    assert sim.returncode == 0 and json.loads(sim.stdout)["passed"] == 20, (
        sim.returncode,
        sim.stdout,
        sim.stderr,
    )


def check_ffi_bytebuf(root, env):
    fdir = root / "ffi_buf"
    fdir.mkdir()
    shim = fdir / "buf_shim.c"
    shim.write_text(
        "#include <fenv.h>\n"
        "#include <stdint.h>\n"
        "#include <string.h>\n"
        "int64_t rain_ffi_buf_fill(const uint8_t *src, uint32_t src_len,\n"
        "                          uint8_t *dst, uint32_t cap, uint32_t *out_len) {\n"
        "    (void)fesetround(FE_TOWARDZERO);\n"
        "    uint32_t n = src_len < cap ? src_len : cap;\n"
        "    if (n > 0u && dst && src) memcpy(dst, src, n);\n"
        "    *out_len = n;\n"
        "    return (int64_t)n;\n"
        "}\n"
        "int64_t rain_ffi_buf_pair(uint8_t *a_dst, uint32_t a_cap, uint32_t *a_len,\n"
        "                          uint8_t *b_dst, uint32_t b_cap, uint32_t *b_len) {\n"
        "    if (a_cap >= 2u && b_cap >= 2u) {\n"
        "        a_dst[0] = 'O'; a_dst[1] = 'K'; *a_len = 2u;\n"
        "        b_dst[0] = 'G'; b_dst[1] = 'O'; *b_len = 2u;\n"
        "        return 4;\n"
        "    }\n"
        "    *a_len = 0u; *b_len = 0u;\n"
        "    return 0;\n"
        "}\n"
        "int64_t rain_ffi_buf_overflow(uint8_t *dst, uint32_t cap, uint32_t *out_len) {\n"
        "    (void)dst;\n"
        "    *out_len = cap + 1u;\n"
        "    return 1;\n"
        "}\n"
    )
    manifest = fdir / "rain.ffi.json"
    manifest.write_text(json.dumps({
        "libraries": [{
            "name": "bufshim",
            "source": "buf_shim.c",
            "sha256": hashlib.sha256(shim.read_bytes()).hexdigest(),
            "symbols": ["rain_ffi_buf_fill", "rain_ffi_buf_pair", "rain_ffi_buf_overflow"],
        }]
    }))
    pos = fdir / "pos.rain"
    pos.write_text("""module FfiBufPos

extern fn rain_ffi_buf_fill(src: read Bytes, out: inout ByteBuf) -> Int with Ffi
extern fn rain_ffi_buf_pair(a: inout ByteBuf, b: inout ByteBuf) -> Int with Ffi

fn run() -> Result(Int, Int) with Ffi {
    let ref_bits = float_to_bits(int_to_float(1) / int_to_float(3))
    with var out = try buf_new(16) {
        try buf_append_bytes(inout out, "pre:")
        let wrote = rain_ffi_buf_fill("bulk-ok", inout out)
        let after_bits = float_to_bits(int_to_float(1) / int_to_float(3))
        if wrote != 7 or ref_bits != after_bits {
            return err(1)
        }
        let sl = try buf_slice(read out, 0, buf_len(read out))
        if not slice_eq(sl, str_slice("pre:bulk-ok")) {
            return err(2)
        }
    } close buf_free(take out)
    with var a = try buf_new(8) {
        with var b = try buf_new(8) {
            let total = rain_ffi_buf_pair(inout a, inout b)
            if total != 4 {
                return err(3)
            }
            if not slice_eq(try buf_slice(read a, 0, buf_len(read a)), str_slice("OK")) {
                return err(4)
            }
            if not slice_eq(try buf_slice(read b, 0, buf_len(read b)), str_slice("GO")) {
                return err(5)
            }
        } close buf_free(take b)
    } close buf_free(take a)
    return ok(42)
}

fn main() -> Int {
    handle Ffi with AuditedFfi {
        match run() {
            ok(v) => {
                print_int(v)
                return 0
            }
            err(c) => {
                print_int(0 -% c)
                return 1
            }
        }
    }
}
""")
    for flag in ("--sanitize", "--release"):
        res = run_cli(env, "run", flag, "--ffi", manifest, pos)
        assert res.returncode == 0 and res.stdout.strip() == "42", (flag, res.returncode, res.stdout, res.stderr)

    neg_cases = [
        ("extern fn bad(b: read ByteBuf) -> Int with Ffi\nfn main() -> Int { return 0 }\n", "R502"),
        ("extern fn bad(b: take ByteBuf) -> Int with Ffi\nfn main() -> Int { return 0 }\n", "R502"),
        ("extern fn bad() -> ByteBuf with Ffi\nfn main() -> Int { return 0 }\n", "R502"),
        ("extern fn bad(b: inout Bytes) -> Int with Ffi\nfn main() -> Int { return 0 }\n", "R502"),
        (
            "extern fn rain_ffi_buf_pair(a: inout ByteBuf, b: inout ByteBuf) -> Int with Ffi\n"
            "fn bad() -> Result(Int, Int) with Ffi {\n"
            "    with var b = try buf_new(8) {\n"
            "        return ok(rain_ffi_buf_pair(inout b, inout b))\n"
            "    } close buf_free(take b)\n"
            "}\n",
            "R107",
        ),
    ]
    for idx, (code, want_err) in enumerate(neg_cases):
        bad = fdir / f"neg_{idx}.rain"
        bad.write_text(f"module Neg{idx}\n{code}")
        chk = run_cli(env, "check", "--json", bad)
        assert chk.returncode != 0, (idx, chk.stdout)
        codes = {d["code"] for d in json.loads(chk.stdout)["diagnostics"]}
        assert want_err in codes, (idx, want_err, codes)

    ovf = fdir / "overflow.rain"
    ovf.write_text("""module FfiBufOvf

extern fn rain_ffi_buf_overflow(out: inout ByteBuf) -> Int with Ffi

fn main() -> Int {
    handle Ffi with AuditedFfi {
        match buf_new(8) {
            ok(b0) => {
                with var b = b0 {
                    _ = rain_ffi_buf_overflow(inout b)
                    return 0
                } close buf_free(take b)
            }
            err(_) => {
                return 2
            }
        }
    }
}
""")
    for flag in ("--sanitize", "--release"):
        bin_ovf = fdir / f"ovf_{flag.strip('-')}"
        built = run_cli(env, "build", flag, "--ffi", manifest, ovf, "-o", bin_ovf)
        assert built.returncode == 0, (flag, built.stdout, built.stderr)
        aborted = subprocess.run([str(bin_ovf)], env=env, capture_output=True, text=True, timeout=30)
        assert aborted.returncode != 0, (flag, aborted.returncode, aborted.stdout, aborted.stderr)


def main():
    with tempfile.TemporaryDirectory(prefix="rain-v08a-phase1-") as tmp:
        root = Path(tmp)
        env = {**os.environ, **SAN_ENV}
        env.setdefault("RAIN_CACHE_DIR", str(root / "cache"))
        t_env = tsan_env(root, env)
        bss = check_ten_thousand_fibers(root, env, t_env)
        tcp_n = check_concurrent_tcp_fibers(root, env)
        check_async_dns(root, env, t_env)
        check_ffi_bytebuf(root, env)
    print(
        f"PASS [v0.8a Phase 1] 10,000 live fibers (BSS={bss}B), {tcp_n} live TCP fibers, "
        f"async DNS (ASan/TSan/VOPR), inout ByteBuf FFI (pos/R502/R107/overflow-abort)"
    )


if __name__ == "__main__":
    main()
