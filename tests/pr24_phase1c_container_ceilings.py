import hashlib
import http.server
import json
import os
import pathlib
import socketserver
import subprocess
import sys
import tempfile
import threading

sys.dont_write_bytecode = True

ROOT = pathlib.Path(__file__).resolve().parents[1]
CLI = [sys.executable, "-B", str(ROOT / "tools" / "rain.py")]
CHECK_CERTS = [sys.executable, "-B", str(ROOT / "formal" / "check_certs.py")]


def base_env(cache_dir: pathlib.Path) -> dict:
    env = os.environ.copy()
    env["RAIN_CACHE_DIR"] = str(cache_dir)
    env["RAIN_CHECK_LEAKS"] = "1"
    env["UBSAN_OPTIONS"] = "halt_on_error=1"
    return env


def run_check_json(src_path: pathlib.Path, env: dict) -> dict:
    res = subprocess.run(
        [*CLI, "check", "--json", str(src_path)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=90,
    )
    assert res.stdout.strip(), (res.returncode, res.stderr)
    return json.loads(res.stdout)


def expect_reject(td: pathlib.Path, env: dict, name: str, code: str, src: str) -> None:
    p = td / f"neg_{name}.rain"
    p.write_text(src, encoding="utf-8")
    data = run_check_json(p, env)
    assert not data["ok"], f"expected {name} to fail with {code}, but check passed"
    got = [d["code"] for d in data["diagnostics"]]
    assert code in got, f"{name}: expected {code}, got {got}: {data['diagnostics']}"


def expect_test_ok(td: pathlib.Path, env: dict, name: str, src: str, timeout: int = 180) -> pathlib.Path:
    p = td / f"pos_{name}.rain"
    p.write_text(src, encoding="utf-8")
    res = subprocess.run(
        [*CLI, "test", "--sanitize", str(p)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=timeout,
    )
    assert res.returncode == 0, f"{name} failed:\nstdout={res.stdout}\nstderr={res.stderr}"
    return p


def verify_lean_certs(td: pathlib.Path, env: dict, src_path: pathlib.Path, label: str) -> dict:
    cert_path = td / f"{label}.certs.json"
    c_res = subprocess.run(
        [*CLI, "check", "--emit-certs", str(cert_path), str(src_path)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=90,
    )
    assert c_res.returncode == 0, f"emit-certs {label} failed:\n{c_res.stdout}\n{c_res.stderr}"
    v_res = subprocess.run(
        [*CHECK_CERTS, "--source", str(src_path), str(cert_path)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=120,
    )
    assert v_res.returncode == 0, f"Lean check_certs {label} failed:\n{v_res.stdout}\n{v_res.stderr}"
    certs = json.loads(cert_path.read_text(encoding="utf-8"))
    counts: dict[str, int] = {}
    for c in certs:
        k = c.get("kind", "")
        counts[k] = counts.get(k, 0) + 1
    return counts


def make_pattern(n_bytes: int) -> bytes:
    block = bytes((i * 73 + 19) & 0xFF for i in range(65536))
    full, rem = divmod(n_bytes, len(block))
    return block * full + block[:rem]


def check_large_bytes_and_codecs(td: pathlib.Path, env: dict) -> None:
    size_68m = 68 * 1024 * 1024
    size_18m = 18 * 1024 * 1024
    size_9m = 9 * 1024 * 1024
    payload_68m = make_pattern(size_68m)
    sha_68m = hashlib.sha256(payload_68m).hexdigest()
    sha_18m = hashlib.sha256(payload_68m[:size_18m]).hexdigest()
    sha_9m = hashlib.sha256(payload_68m[:size_9m]).hexdigest()
    blob_path = td / "blob_68m.bin"
    out_path = td / "blob_68m_out.bin"

    src = f"""module LargeBytesPhase1C

import std.Base64
import std.Crypto
import std.Url

fn ce(e: CryptoError) -> Int {{
    match e {{
        CryptoError.Oom => {{ return 2 }}
        _ => {{ return 1 }}
    }}
}}

fn be(e: Base64Error) -> Int {{
    match e {{
        Base64Error.Oom => {{ return 2 }}
        _ => {{ return 1 }}
    }}
}}

fn ue(e: UrlError) -> Int {{
    match e {{
        UrlError.Oom => {{ return 2 }}
        _ => {{ return 1 }}
    }}
}}

test "68 MiB buffers slices codecs and file roundtrip" {{
    handle Files with OsFiles {{
        var block = try buf_new(65536)
        for i in 0 .. 65536 {{
            let b = ((i * 73) + 19) & 255
            try buf_push_byte(inout block, b)
        }}
        let bsl = try buf_slice(read block, 0, 65536)
        var big = try buf_new(1024)
        for k in 0 .. 1088 {{
            _ = k
            try buf_append_slice(inout big, bsl)
        }}
        expect_eq(buf_len(read big), {size_68m})
        expect(buf_cap(read big) >= {size_68m})

        let sl68 = try buf_slice(read big, 0, {size_68m})
        let dig68 = try map_err(Crypto.sha256_hex(sl68), ce)
        expect(bytes_eq(read dig68, "{sha_68m}"))

        var owned68 = try bytes_from_slice(sl68)
        expect_eq(bytes_len(read owned68), {size_68m})
        let cloned68 = try bytes_clone(read owned68)
        expect(Eq.eq(read owned68, read cloned68))
        expect_eq(Hash.hash(read owned68), Hash.hash(read cloned68))
        expect_eq(Ord.cmp(read owned68, read cloned68), 0)

        let wr = try file_write_buf("{blob_path.as_posix()}", read big)
        expect_eq(wr, {size_68m})
        var rd = try file_read_buf("{blob_path.as_posix()}", 72000000)
        expect_eq(buf_len(read rd), {size_68m})
        expect(slice_eq(try buf_slice(read rd, 0, {size_68m}), sl68))

        let wr2 = try file_write("{out_path.as_posix()}", read owned68)
        expect_eq(wr2, {size_68m})
        let rd_bytes = try file_read("{out_path.as_posix()}")
        expect_eq(bytes_len(read rd_bytes), {size_68m})
        expect(bytes_eq(read rd_bytes, read owned68))

        if slice_len(sl68) < {size_68m} {{
            expect(false)
            return ok(())
        }}
        let sl18 = sl68[0 .. {size_18m}]
        var b64_enc = try buf_new(1024)
        let enc_n = try map_err(Base64.encode(sl18, inout b64_enc), be)
        expect_eq(enc_n, 25165824)
        var b64_dec = try buf_new(1024)
        let dec_n = try map_err(Base64.decode(try buf_slice(read b64_enc, 0, enc_n), inout b64_dec), be)
        expect_eq(dec_n, {size_18m})
        let dec18_dig = try map_err(Crypto.sha256_hex(try buf_slice(read b64_dec, 0, dec_n)), ce)
        expect(bytes_eq(read dec18_dig, "{sha_18m}"))

        let sl9 = sl68[0 .. {size_9m}]
        let hex18 = try map_err(Crypto.hex_encode(sl9), ce)
        expect_eq(bytes_len(read hex18), {size_18m})
        let hex_dec9 = try map_err(Crypto.hex_decode(try bytes_slice(read hex18, 0, {size_18m})), ce)
        expect_eq(bytes_len(read hex_dec9), {size_9m})
        let dec9_dig = try map_err(Crypto.sha256_hex(try bytes_slice(read hex_dec9, 0, {size_9m})), ce)
        expect(bytes_eq(read dec9_dig, "{sha_9m}"))

        var url_in = try buf_new(20971520)
        for j in 0 .. 5242880 {{
            _ = j
            try buf_append_slice(inout url_in, str_slice("a%20"))
        }}
        var url_out = try buf_new(1024)
        let udec = try map_err(Url.percent_decode(try buf_slice(read url_in, 0, 20971520), inout url_out), ue)
        expect_eq(udec, 10485760)
        expect_eq(try buf_byte_at(read url_out, 0), 97)
        expect_eq(try buf_byte_at(read url_out, 1), 32)
        expect_eq(try buf_byte_at(read url_out, 10485759), 32)
    }}
}}
"""
    p = expect_test_ok(td, env, "large_bytes_codecs", src, timeout=240)
    counts = verify_lean_certs(td, env, p, "large_bytes_codecs")
    assert sum(counts.values()) > 0
    blob_path.unlink(missing_ok=True)
    out_path.unlink(missing_ok=True)
    print(f"PASS [Phase 1C >64 MiB buffers/codecs/files + Lean certs] {counts}")


def check_large_list_map_set(td: pathlib.Path, env: dict) -> None:
    src = """module LargeCollectionsPhase1C

import std.Sort

test "2.5M list and 2.2M map and set under sanitize and leak check" {
    var xs = try list_new(i32, 8)
    for i in 0 .. 2500000 {
        let v = truncate(i32, (i * 1103515245 + 12345) >> 1)
        _ = try list_push(inout xs, v)
    }
    expect_eq(list_len(read xs), 2500000)
    expect(list_cap(read xs) >= 2500000)
    if list_len(read xs) == 2500000 {
        xs[0] = -2147483648
        xs[2499999] = 2147483647
    }
    let popped = try list_pop(inout xs)
    expect_eq(i64(popped), 2147483647)
    _ = try list_push(inout xs, 2147483647)
    Sort.sort_list(inout xs)
    expect(Sort.is_sorted(read xs))
    if list_len(read xs) == 2500000 {
        expect_eq(i64(xs[0]), -2147483648)
        expect_eq(i64(xs[2499999]), 2147483647)
    }

    var m = try map_new(u64, u32, 16)
    var s = try set_new(u64, 16)
    for i in 0 .. 2200000 {
        let k = u64(i) *% 2654435761
        let v = truncate(u32, i + 7)
        let added_m = try map_put(inout m, k, v)
        let added_s = try set_add(inout s, k)
        expect(added_m and added_s)
    }
    expect_eq(map_len(read m), 2200000)
    expect_eq(map_cap(read m), 4194304)
    expect_eq(set_len(read s), 2200000)
    expect_eq(set_cap(read s), 4194304)

    for probe in 0 .. 1000 {
        let idx = probe * 2199
        let k = u64(idx) *% 2654435761
        expect(map_has(read m, k))
        expect(set_has(read s, k))
        expect_eq(i64(try map_get(read m, k)), idx + 7)
    }

    let keys = try map_keys(read m)
    expect_eq(list_len(read keys), 2200000)

    let k0 = u64(0)
    let k1 = u64(1048577) *% 2654435761
    expect_eq(i64(try map_remove(inout m, k0)), 7)
    expect_eq(i64(try map_remove(inout m, k1)), 1048584)
    expect(set_remove(inout s, k0))
    expect(set_remove(inout s, k1))
    expect_eq(map_len(read m), 2199998)
    expect_eq(set_len(read s), 2199998)

    var pre = try map_new(Int, Int, 3000000)
    expect_eq(map_cap(read pre), 4194304)
    _ = try map_put(inout pre, 42, 99)
    expect_eq(try map_get(read pre, 42), 99)
}
"""
    p = expect_test_ok(td, env, "large_collections", src, timeout=240)
    counts = verify_lean_certs(td, env, p, "large_collections")
    assert sum(counts.values()) > 0
    print(f"PASS [Phase 1C >2M List/Map/Set + Lean certs] {counts}")


class ReusableTCPServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def check_large_http_and_wire_caps(td: pathlib.Path, env: dict) -> None:
    size_66m = 66 * 1024 * 1024
    size_20m = 20 * 1024 * 1024
    blob_66m = make_pattern(size_66m)
    sha_66m = hashlib.sha256(blob_66m).hexdigest()
    post_20m = make_pattern(size_20m)
    sha_20m = hashlib.sha256(post_20m).hexdigest()

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, fmt, *args):
            return

        def do_GET(self):
            if self.path == "/blob66m":
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Content-Length", str(size_66m))
                self.send_header("Connection", "close")
                self.end_headers()
                mv = memoryview(blob_66m)
                step = 262144
                try:
                    for off in range(0, size_66m, step):
                        self.wfile.write(mv[off : off + step])
                except (BrokenPipeError, ConnectionResetError):
                    return
                return
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()

        def do_POST(self):
            if self.path == "/hash20m":
                cl = int(self.headers.get("Content-Length", "0"))
                h = hashlib.sha256()
                rem = cl
                while rem > 0:
                    chunk = self.rfile.read(min(rem, 262144))
                    if not chunk:
                        break
                    h.update(chunk)
                    rem -= len(chunk)
                body = h.hexdigest().encode("ascii")
                self.send_response(200)
                self.send_header("Content-Type", "text/plain")
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Connection", "close")
                self.end_headers()
                self.wfile.write(body)
                return
            self.send_response(404)
            self.send_header("Content-Length", "0")
            self.end_headers()

    srv = ReusableTCPServer(("127.0.0.1", 0), Handler)
    port = srv.server_address[1]
    th = threading.Thread(target=srv.serve_forever, daemon=True)
    th.start()
    try:
        src = f"""module LargeHttpPhase1C

import std.Crypto
import std.Http

fn ce(e: CryptoError) -> Int {{
    match e {{
        CryptoError.Oom => {{ return 2 }}
        _ => {{ return 1 }}
    }}
}}

fn he(e: HttpError) -> Int {{
    match e {{
        HttpError.PayloadTooLarge => {{ return 4 }}
        HttpError.Oom => {{ return 2 }}
        _ => {{ return 1 }}
    }}
}}

test "std.Http uncapped 16 MiB default vs caller-capped 66 MiB GET, 20 MiB POST, and 18 MiB chunked" {{
    handle Net with Blocking {{
        var bad_default = try buf_new(64)
        let r_def = Http.request("127.0.0.1", {port}, "GET", "/blob66m", "", inout bad_default)
        expect(Eq.eq(read unwrap_err_or(r_def, HttpError.Oom), read HttpError.PayloadTooLarge))

        var bad_32m = try buf_new(64)
        let r_small = Http.request_capped("127.0.0.1", {port}, "GET", "/blob66m", "", 33554432, inout bad_32m)
        expect(Eq.eq(read unwrap_err_or(r_small, HttpError.Oom), read HttpError.PayloadTooLarge))

        var ok_66m = try buf_new(1024)
        let st = try map_err(Http.request_capped("127.0.0.1", {port}, "GET", "/blob66m", "", 72000000, inout ok_66m), he)
        expect_eq(st, 200)
        expect_eq(buf_len(read ok_66m), {size_66m})
        let got_sha = try map_err(Crypto.sha256_hex(try buf_slice(read ok_66m, 0, {size_66m})), ce)
        expect(bytes_eq(read got_sha, "{sha_66m}"))

        let post_sl = try buf_slice(read ok_66m, 0, {size_20m})
        let post_body = try bytes_from_slice(post_sl)
        var post_res = try buf_new(128)
        let pst = try map_err(Http.request_capped("127.0.0.1", {port}, "POST", "/hash20m", read post_body, 1024, inout post_res), he)
        expect_eq(pst, 200)
        expect(slice_eq(try buf_slice(read post_res, 0, buf_len(read post_res)), str_slice("{sha_20m}")))

        var ch_wire = try buf_new(18874432)
        try buf_append_bytes(inout ch_wire, "1200000\\r\\n")
        try buf_append_slice(inout ch_wire, try buf_slice(read ok_66m, 0, 18874368))
        try buf_append_bytes(inout ch_wire, "\\r\\n0\\r\\n\\r\\n")
        var ch_out = try buf_new(1024)
        let used = try map_err(Http.decode_chunked(try buf_slice(read ch_wire, 0, buf_len(read ch_wire)), inout ch_out), he)
        expect_eq(used, buf_len(read ch_wire))
        expect_eq(buf_len(read ch_out), 18874368)
    }}
}}
"""
        expect_test_ok(td, env, "large_http", src, timeout=240)
    finally:
        srv.shutdown()
        srv.server_close()
    print("PASS [Phase 1C std.Http 66 MiB caller-capped GET, 20 MiB POST, 18 MiB chunked & 16 MiB default DoS cap]")


def check_wuffs_and_negative_ceilings_and_sim(td: pathlib.Path, env: dict) -> None:
    wuffs_ok = """module WuffsContainerMathOk

fn safe_math[r, s](a: Slice(r), b: Slice(s), xs: read List(Int), m: read Map(Int, Int)) -> Int {
    let na = slice_len(a)
    let nb = slice_len(b)
    let nl = list_len(read xs)
    let nm = map_len(read m)
    let mc = map_cap(read m)
    let sum = na + nb + nl + nm + mc
    let bits = na * 8 + nl * 4
    let quad = na * nb
    if quad >= 0 {
        return (sum + bits) & 1023
    }
    return 0
}

test "wuffs linear and quadratic container length math" {
    var xs = try list_new(Int, 4)
    _ = try list_push(inout xs, 1)
    var m = try map_new(Int, Int, 4)
    _ = try map_put(inout m, 1, 2)
    let r = safe_math(str_slice("abc"), str_slice("de"), read xs, read m)
    expect(r >= 0)
}
"""
    p_wuffs = expect_test_ok(td, env, "wuffs_math_ok", wuffs_ok)
    verify_lean_certs(td, env, p_wuffs, "wuffs_math_ok")

    wuffs_bad = """module WuffsContainerMathOverflow

fn unsafe_cubic[r, s](a: Slice(r), b: Slice(s)) -> Int {
    let na = slice_len(a)
    let nb = slice_len(b)
    return na * nb * 4
}
"""
    expect_reject(td, env, "wuffs_cubic_r503", "R503", wuffs_bad)

    neg_rt = """module RuntimeCeilingGuards

test "invalid and over-ceiling capacities fail deterministically" {
    match buf_new(0) {
        ok(_) => { expect(false) }
        err(c) => { expect_eq(c, 1) }
    }
    match buf_new(2147483648) {
        ok(_) => { expect(false) }
        err(c) => { expect_eq(c, 1) }
    }
    match list_new(Int, 0) {
        ok(_) => { expect(false) }
        err(c) => { expect_eq(c, 1) }
    }
    match list_new(Int, 2147483648) {
        ok(_) => { expect(false) }
        err(c) => { expect_eq(c, 1) }
    }
    match list_new(Bytes, 2147483648) {
        ok(_) => { expect(false) }
        err(c) => { expect_eq(c, 1) }
    }
    match map_new(Int, Int, -1) {
        ok(_) => { expect(false) }
        err(c) => { expect_eq(c, 1) }
    }
    match map_new(Int, Int, 939524097) {
        ok(_) => { expect(false) }
        err(c) => { expect_eq(c, 1) }
    }
    match set_new(Int, 939524097) {
        ok(_) => { expect(false) }
        err(c) => { expect_eq(c, 1) }
    }
}
"""
    expect_test_ok(td, env, "runtime_ceiling_guards", neg_rt)

    sim_oom_src = """module SimContainerOom

fn exercise() -> Result(Int, Int) {
    var b = try buf_new(16)
    for i in 0 .. 256 {
        try buf_push_byte(inout b, i & 255)
    }
    var xs = try list_new(Bytes, 4)
    for j in 0 .. 64 {
        let sl = try buf_slice(read b, 0, (j & 31) + 1)
        let s = try bytes_from_slice(sl)
        _ = try list_push(inout xs, take s)
    }
    var m = try map_new(Int, Bytes, 8)
    for k in 0 .. 64 {
        let sl = try buf_slice(read b, 0, (k & 31) + 1)
        let v = try bytes_from_slice(sl)
        _ = try map_put(inout m, k, take v)
    }
    return ok(map_len(read m))
}

test "vopr container oom leak safety" {
    match exercise() {
        ok(n) => { expect_eq(n, 64) }
        err(c) => { expect_eq(c, 2) }
    }
}
"""
    sim_oom_p = td / "sim_oom.rain"
    sim_oom_p.write_text(sim_oom_src, encoding="utf-8")
    r_oom = subprocess.run(
        [*CLI, "sim", "--seeds", "12", "--faults", "oom", "--rate", "20", "--sanitize", "--json", str(sim_oom_p)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=180,
    )
    assert r_oom.returncode == 0, f"sim oom failed:\n{r_oom.stdout}\n{r_oom.stderr}"
    j_oom = json.loads(r_oom.stdout)
    assert j_oom["ok"] and j_oom["passed"] == 12

    sim_fs_src = """module SimLargeFileCap

test "vopr 18 MiB file succeeds under 20 MiB cap and 22 MiB write fails cleanly" {
    handle Files with OsFiles {
        var blk = try buf_new(65536)
        for i in 0 .. 65536 {
            try buf_push_byte(inout blk, i & 255)
        }
        let bsl = try buf_slice(read blk, 0, 65536)
        var f18 = try buf_new(1024)
        for k in 0 .. 288 {
            _ = k
            try buf_append_slice(inout f18, bsl)
        }
        expect_eq(try file_write_buf("/tmp/sim_18m.bin", read f18), 18874368)
        let got = try file_read("/tmp/sim_18m.bin")
        expect_eq(bytes_len(read got), 18874368)

        for k in 0 .. 64 {
            _ = k
            try buf_append_slice(inout f18, bsl)
        }
        match file_write_buf("/tmp/sim_22m.bin", read f18) {
            ok(_) => { expect(false) }
            err(c) => { expect_eq(c, 2) }
        }
    }
}
"""
    sim_fs_p = td / "sim_fs.rain"
    sim_fs_p.write_text(sim_fs_src, encoding="utf-8")
    r_fs = subprocess.run(
        [
            *CLI,
            "sim",
            "--seeds",
            "2",
            "--faults",
            "clock",
            "--rate",
            "0",
            "--max-file-bytes",
            "20971520",
            "--sanitize",
            "--json",
            str(sim_fs_p),
        ],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=180,
    )
    assert r_fs.returncode == 0, f"sim max-file-bytes 20 MiB failed:\n{r_fs.stdout}\n{r_fs.stderr}"
    j_fs = json.loads(r_fs.stdout)
    assert j_fs["ok"] and j_fs["max_file_bytes"] == 20971520
    print("PASS [Phase 1C Wuffs R503 precision, runtime boundary guards, VOPR OOM & 20 MiB --max-file-bytes]")


def main() -> None:
    ext_cache = os.environ.get("RAIN_CACHE_DIR")
    with tempfile.TemporaryDirectory(prefix="rain_p1c_") as tmp:
        td = pathlib.Path(tmp)
        cache_dir = pathlib.Path(ext_cache) if ext_cache else (td / "cache")
        cache_dir.mkdir(parents=True, exist_ok=True)
        env = base_env(cache_dir)
        check_large_bytes_and_codecs(td, env)
        check_large_list_map_set(td, env)
        check_large_http_and_wire_caps(td, env)
        check_wuffs_and_negative_ceilings_and_sim(td, env)
    print("ALL PHASE 1C CONTAINER CEILING CHECKS PASSED")


if __name__ == "__main__":
    main()
