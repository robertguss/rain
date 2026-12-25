import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
from typing import Dict, List, Tuple

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN_PY = REPO / "tools" / "rain.py"
INSTALL_PY = REPO / "tools" / "install_prefix.py"

sys.path.insert(0, str(REPO / "tools"))
import rain as rain_cli


def run_cmd(
    cmd: List[str],
    cwd: pathlib.Path | None = None,
    env: Dict[str, str] | None = None,
) -> subprocess.CompletedProcess[str]:
    merged = os.environ.copy()
    merged["PYTHONDONTWRITEBYTECODE"] = "1"
    if env:
        merged.update(env)
    return subprocess.run(
        cmd,
        cwd=cwd or REPO,
        text=True,
        capture_output=True,
        env=merged,
    )


def read_uleb128(data: bytes, pos: int) -> Tuple[int, int]:
    val = 0
    shift = 0
    while True:
        b = data[pos]
        pos += 1
        val |= (b & 0x7F) << shift
        if (b & 0x80) == 0:
            return val, pos
        shift += 7


def parse_wasm_imports_and_exports(data: bytes) -> Tuple[List[Tuple[str, str, int]], Dict[str, int]]:
    assert data[:8] == b"\x00asm\x01\x00\x00\x00", f"invalid wasm header: {data[:8]!r}"
    pos = 8
    imports: List[Tuple[str, str, int]] = []
    exports: Dict[str, int] = {}
    while pos < len(data):
        sec_id = data[pos]
        pos += 1
        sec_len, pos = read_uleb128(data, pos)
        sec_end = pos + sec_len
        if sec_id == 2:
            cnt, cpos = read_uleb128(data, pos)
            for _ in range(cnt):
                mlen, cpos = read_uleb128(data, cpos)
                mod = data[cpos : cpos + mlen].decode("utf-8", "replace")
                cpos += mlen
                nlen, cpos = read_uleb128(data, cpos)
                name = data[cpos : cpos + nlen].decode("utf-8", "replace")
                cpos += nlen
                kind = data[cpos]
                cpos += 1
                imports.append((mod, name, kind))
                if kind == 0:
                    _, cpos = read_uleb128(data, cpos)
                elif kind == 1:
                    cpos += 1
                    flags, cpos = read_uleb128(data, cpos)
                    _, cpos = read_uleb128(data, cpos)
                    if flags & 1:
                        _, cpos = read_uleb128(data, cpos)
                elif kind == 2:
                    flags, cpos = read_uleb128(data, cpos)
                    _, cpos = read_uleb128(data, cpos)
                    if flags & 1:
                        _, cpos = read_uleb128(data, cpos)
                elif kind == 3:
                    cpos += 2
        elif sec_id == 7:
            cnt, cpos = read_uleb128(data, pos)
            for _ in range(cnt):
                nlen, cpos = read_uleb128(data, cpos)
                name = data[cpos : cpos + nlen].decode("utf-8", "replace")
                cpos += nlen
                kind = data[cpos]
                cpos += 1
                _, cpos = read_uleb128(data, cpos)
                exports[name] = kind
        pos = sec_end
    return imports, exports


def test_stdlib_suites_in_wasmtime(cache_dir: pathlib.Path) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}
    exit_gate_mods = [
        "std/json.rain",
        "std/http.rain",
        "std/crypto.rain",
        "std/rand.rain",
        "std/regex.rain",
    ]
    extra_mods = [
        "std/time.rain",
        "std/sort.rain",
        "std/base64.rain",
        "std/url.rain",
        "std/utf8.rain",
        "std/str.rain",
        "std/math.rain",
        "std/log.rain",
        "std/cli.rain",
        "std/fmt.rain",
        "std/path.rain",
    ]
    all_mods = exit_gate_mods + extra_mods
    r_dev = run_cmd(
        [sys.executable, "-B", str(RAIN_PY), "test", "--json", "--target", "wasm32-wasip1"]
        + all_mods,
        env=env,
    )
    assert r_dev.returncode == 0, f"wasm32-wasip1 stdlib dev tests failed:\n{r_dev.stderr}\n{r_dev.stdout}"
    p_dev = json.loads(r_dev.stdout)
    assert p_dev["ok"] is True and p_dev["failed"] == 0 and p_dev["passed"] >= 22

    r_rel = run_cmd(
        [
            sys.executable,
            "-B",
            str(RAIN_PY),
            "test",
            "--release",
            "--json",
            "--target",
            "wasm32-wasip1",
        ]
        + exit_gate_mods,
        env=env,
    )
    assert r_rel.returncode == 0, (
        f"wasm32-wasip1 exit-gate release tests failed:\n{r_rel.stderr}\n{r_rel.stdout}"
    )
    p_rel = json.loads(r_rel.stdout)
    assert p_rel["ok"] is True and p_rel["failed"] == 0 and p_rel["passed"] >= 7

    r_flt = run_cmd(
        [
            sys.executable,
            "-B",
            str(RAIN_PY),
            "test",
            "--json",
            "--target",
            "wasm32-wasip1",
            "--filter",
            "rfc9112",
            "std/http.rain",
        ],
        env=env,
    )
    assert r_flt.returncode == 0, f"wasm32-wasip1 --filter failed:\n{r_flt.stderr}\n{r_flt.stdout}"
    p_flt = json.loads(r_flt.stdout)
    assert p_flt["ok"] is True and p_flt["passed"] == 1 and p_flt["skipped"] >= 1
    print("PASS [Phase 3B stdlib test suites in wasmtime (dev + release + filter + leak check)]")


CROSS_TARGET_WORKLOAD = """module WasmParity
import std.Json
import std.Http
import std.Crypto
import std.Rand
import std.Regex
import std.Cli

derive(Clone, Json)
struct SampleRecord {
    id: u64,
    score: f64,
    ratio: f32,
    tags: List(Bytes),
    counts: Map(Bytes, Int),
}

fn check_json_and_derive(out: inout ByteBuf) -> Result(Unit, Int) {
    var tags = try list_new(Bytes, 4)
    _ = try list_push(inout tags, "edge")
    _ = try list_push(inout tags, "wasi")
    var counts = try map_new(Bytes, Int, 8)
    _ = try map_put(inout counts, "zeta", 9)
    _ = try map_put(inout counts, "alpha", 3)
    _ = try map_put(inout counts, "mid", -42)
    let rec = SampleRecord {
        id: 18446744073709551600,
        score: 3.141592653589793,
        ratio: f32(0.375),
        tags: tags,
        counts: counts,
    }
    let jbytes = try map_err(Json.to_json(read rec), |_| => 10)
    let jsl = try bytes_slice(read jbytes, 0, bytes_len(read jbytes))
    try buf_append_slice(inout out, jsl)
    try buf_append_slice(inout out, str_slice("\\n"))
    let back = try map_err(Json.from_json(SampleRecord, jsl), |_| => 12)
    let jbytes2 = try map_err(Json.to_json(read back), |_| => 11)
    if not bytes_eq(read jbytes, read jbytes2) {
        return err(11)
    }
    return ok(())
}

fn check_http_crypto_rand_regex(out: inout ByteBuf) -> Result(Unit, Int) {
    let raw_req = str_slice("POST /v1/items?limit=5 HTTP/1.1\\r\\nHost: wasm.rain\\r\\nX-Tag: one\\r\\nX-Tag: two\\r\\nTransfer-Encoding: chunked\\r\\n\\r\\n5;ext=1\\r\\nhello\\r\\n6\\r\\n_world\\r\\n0\\r\\n\\r\\n")
    match Http.parse_request(raw_req) {
        ok(rv) => {
            try buf_append_slice(inout out, rv.method)
            try buf_append_slice(inout out, str_slice("|"))
            try buf_append_slice(inout out, rv.target)
            try buf_append_slice(inout out, str_slice("|"))
            match Http.header_get_from(rv.headers_block, str_slice("x-tag"), 0) {
                ok(h1) => {
                    try buf_append_slice(inout out, h1.val)
                    match Http.header_get_from(rv.headers_block, str_slice("x-tag"), h1.next_pos) {
                        ok(h2) => {
                            try buf_append_slice(inout out, str_slice(","))
                            try buf_append_slice(inout out, h2.val)
                        }
                        err(_) => { return err(21) }
                    }
                }
                err(_) => { return err(20) }
            }
            with var body = try buf_new(32) {
                let lo = rv.body_offset
                let hi = rv.total_len
                if not (lo >= 0 and lo <= hi and hi <= slice_len(raw_req)) {
                    return err(22)
                }
                let bpart = raw_req[lo .. hi]
                let used = unwrap_or(
                    Http.decode_chunked(bpart, inout body),
                    -1
                )
                if used <= 0 { return err(22) }
                let bsl = try buf_slice(read body, 0, buf_len(read body))
                try buf_append_slice(inout out, str_slice("|"))
                try buf_append_slice(inout out, bsl)
                try buf_append_slice(inout out, str_slice("\\n"))
            } close buf_free(take body)
        }
        err(_) => { return err(19) }
    }

    var rng = Rand.from_seed(0xCAFEBABE12345678)
    let r0 = Rand.next_u64(inout rng)
    let z64: u64 = 0
    let r1 = unwrap_or(Rand.below_u64(inout rng, 1000000), z64)
    let r2 = unwrap_or(Rand.range_int(inout rng, -50000, 50000), 0)
    let rf = float_to_bits(Rand.next_f64(inout rng))
    try buf_append_u64(inout out, r0)
    try buf_append_slice(inout out, str_slice(","))
    try buf_append_u64(inout out, r1)
    try buf_append_slice(inout out, str_slice(","))
    try buf_append_int(inout out, r2)
    try buf_append_slice(inout out, str_slice(","))
    try buf_append_int(inout out, rf)
    try buf_append_slice(inout out, str_slice("\\n"))

    var words = try list_new(Bytes, 5)
    _ = try list_push(inout words, "north")
    _ = try list_push(inout words, "south")
    _ = try list_push(inout words, "east")
    _ = try list_push(inout words, "west")
    Rand.shuffle(inout rng, inout words)
    for idx in 0 .. list_len(read words) {
        let w = try list_get(read words, idx)
        try buf_append_bytes(inout out, read w)
        try buf_append_slice(inout out, str_slice(";"))
    }
    try buf_append_slice(inout out, str_slice("\\n"))

    match Regex.compile(str_slice("([a-z]+)=([0-9]+)")) {
        ok(re) => {
            match Regex.replace_all(
                read re,
                str_slice("a=10, bb=205, ccc=3"),
                str_slice("[$2:$1]")
            ) {
                ok(rep) => {
                    try buf_append_bytes(inout out, read rep)
                    try buf_append_slice(inout out, str_slice("\\n"))
                }
                err(_) => { return err(31) }
            }
        }
        err(_) => { return err(30) }
    }

    let osl = try buf_slice(read out, 0, buf_len(read out))
    match Crypto.hmac_sha256_hex(str_slice("phase3b-key"), osl) {
        ok(mac) => {
            try buf_append_bytes(inout out, read mac)
            try buf_append_slice(inout out, str_slice("\\n"))
        }
        err(_) => { return err(40) }
    }
    return ok(())
}

fn check_nan_casts_and_scheduler(out: inout ByteBuf) -> Result(Unit, Int) {
    let z = 0.0
    let qnan64 = float_to_bits(z / z)
    let snan64 = float_to_bits(float_from_bits(0x7ff0000000000001))
    let nnan64 = float_to_bits(float_from_bits(-4503599627370495))
    let fz = f32(0.0)
    let qnan32 = fz / fz
    if not (qnan64 == 0x7ff8000000000000 and snan64 == 0x7ff8000000000000 and nnan64 == 0x7ff8000000000000) {
        return err(50)
    }
    if qnan32 == qnan32 {
        return err(51)
    }
    let big_u64: u64 = 9223372036854775808
    let max_i64_u64: u64 = 9223372036854775807
    let c_hi = not is_ok(cast_checked(Int, big_u64))
    let c_ok = unwrap_or(cast_checked(Int, max_i64_u64), 0)
    let c_neg = not is_ok(cast_checked(u64, -1))
    let c_i8 = not is_ok(cast_checked(i8, i32(200)))
    let m_ovf = not is_ok(mul_checked(4294967296, 2147483648))
    let m_ok = unwrap_or(mul_checked(-2147483648, 4294967296), 0)
    if not (c_hi and c_neg and c_i8 and m_ovf) {
        return err(52)
    }
    try buf_append_int(inout out, qnan64)
    try buf_append_slice(inout out, str_slice("|"))
    try buf_append_int(inout out, c_ok)
    try buf_append_slice(inout out, str_slice("|"))
    try buf_append_int(inout out, m_ok)
    try buf_append_slice(inout out, str_slice("|"))

    with cown gate = 0 {
        with cown acc = 10 {
            scope {
                when (inout gate) {
                    gate = gate +% 1
                }
                spawn [gate, acc] {
                    when (inout gate, inout acc) {
                        acc = acc +% 100
                        gate = gate +% 1
                    }
                }
                spawn [gate, acc] {
                    when (inout gate, inout acc) {
                        acc = acc +% 1000
                        gate = gate +% 1
                    }
                }
            }
            let final_acc = when (read gate, read acc) {
                yield acc +% (gate *% 10)
            }
            try buf_append_int(inout out, final_acc)
            try buf_append_slice(inout out, str_slice("\\n"))
        }
    }
    return ok(())
}

fn run_all_checks(out: inout ByteBuf) -> Result(Unit, Int) with Env, Files {
    try check_json_and_derive(inout out)
    try check_http_crypto_rand_regex(inout out)
    try check_nan_casts_and_scheduler(inout out)
    match Cli.collect_args() {
        ok(args) => {
            let n = list_len(read args)
            if n >= 2 {
                let a1 = try list_get(read args, n -% 2)
                let a2 = try list_get(read args, n -% 1)
                try buf_append_bytes(inout out, read a1)
                try buf_append_slice(inout out, str_slice(":"))
                try buf_append_bytes(inout out, read a2)
                try buf_append_slice(inout out, str_slice("\\n"))
            }
        }
        err(_) => { return err(60) }
    }
    _ = try file_write("/virtual/check.txt", "mock_fs_ok")
    if not file_exists("/virtual/check.txt") {
        return err(61)
    }
    let fb = try file_read("/virtual/check.txt")
    try buf_append_bytes(inout out, read fb)
    try buf_append_slice(inout out, str_slice("\\n"))
    return ok(())
}

fn main() -> Int {
    handle Stdio with OsStdio {
        handle Env with OsEnv {
            handle Files with MockFiles {
                match buf_new(512) {
                    ok(b0) => {
                        with var out = b0 {
                            match run_all_checks(inout out) {
                                ok(_) => {
                                    match buf_slice(read out, 0, buf_len(read out)) {
                                        ok(sl) => {
                                            match Crypto.sha256_hex(sl) {
                                                ok(dig) => {
                                                    _ = slice_print(sl)
                                                    _ = bytes_print(read dig)
                                                    _ = slice_print(str_slice("\\n"))
                                                    return 0
                                                }
                                                err(_) => { return 4 }
                                            }
                                        }
                                        err(_) => { return 3 }
                                    }
                                }
                                err(code) => { return code }
                            }
                        } close buf_free(take out)
                    }
                    err(_) => { return 2 }
                }
            }
        }
    }
    return 1
}
"""


def test_cross_target_checksum_parity(td: pathlib.Path, cache_dir: pathlib.Path) -> None:
    src = td / "wasm_parity.rain"
    src.write_text(CROSS_TARGET_WORKLOAD, encoding="utf-8")
    env = {"RAIN_CACHE_DIR": str(cache_dir), "RAIN_CHECK_LEAKS": "1"}

    outputs: Dict[str, str] = {}
    configs = [
        ("native-dev", ["run", str(src), "--", "alpha", "beta"]),
        ("native-rel", ["run", "--release", str(src), "--", "alpha", "beta"]),
        ("native-san", ["run", "--sanitize", str(src), "--", "alpha", "beta"]),
        ("wasi-dev", ["run", "--target", "wasm32-wasip1", str(src), "--", "alpha", "beta"]),
        (
            "wasi-rel",
            ["run", "--release", "--target", "wasm32-wasip1", str(src), "--", "alpha", "beta"],
        ),
    ]
    for label, args in configs:
        res = run_cmd([sys.executable, "-B", str(RAIN_PY)] + args, env=env)
        assert res.returncode == 0, f"{label} failed (rc={res.returncode}):\n{res.stderr}\n{res.stdout}"
        outputs[label] = res.stdout

    ref = outputs["native-rel"]
    assert "alpha:beta\nmock_fs_ok\n" in ref, f"unexpected workload transcript:\n{ref}"
    ref_sha = hashlib.sha256(ref.encode("utf-8")).hexdigest()
    for label, out in outputs.items():
        got_sha = hashlib.sha256(out.encode("utf-8")).hexdigest()
        assert out == ref, (
            f"cross-target output mismatch for {label} ({got_sha} != {ref_sha}):\n"
            f"--- expected ---\n{ref}\n--- got ---\n{out}"
        )

    wasi_out = td / "parity_cli.wasm"
    bres = run_cmd(
        [
            sys.executable,
            "-B",
            str(RAIN_PY),
            "build",
            "--release",
            "--target",
            "wasm32-wasip1",
            str(src),
            "-o",
            str(wasi_out),
        ],
        env=env,
    )
    assert bres.returncode == 0 and wasi_out.is_file(), f"build -o .wasm failed:\n{bres.stderr}"
    imports, exports = parse_wasm_imports_and_exports(wasi_out.read_bytes())
    assert all(mod == "wasi_snapshot_preview1" for mod, _, _ in imports), (
        f"unexpected non-WASI imports in wasm32-wasip1 binary: {imports}"
    )
    assert "_start" in exports and "memory" in exports
    print(f"PASS [Phase 3B cross-target checksum parity ({ref_sha[:16]}) across native & wasmtime]")


PURE_PLUGIN_RAIN = """module PurePlugin
import std.Json
import std.Http
import std.Crypto
import std.Rand
import std.Regex

extern struct Digest32 {
    bytes: [u8; 32],
}

fn fill_digest_err(out: inout Digest32, code: i32) -> i32 {
    out.bytes = [u8(0); 32]
    return code
}

export fn process_event_wasm[r](raw_http: Slice(r), seed: u64, out: inout Digest32) -> i32 {
    let req = match Http.parse_request(raw_http) {
        ok(v) => { yield v }
        err(_) => { return fill_digest_err(inout out, i32(-1)) }
    }
    let blo = req.body_offset
    let bhi = req.total_len
    if not (blo >= 0 and blo <= bhi and bhi <= slice_len(raw_http)) {
        return fill_digest_err(inout out, i32(-1))
    }
    let body_sl = raw_http[blo .. bhi]
    var user_val: Bytes = ""
    match Json.parse(body_sl) {
        ok(doc0) => {
            with var doc = doc0 {
                let root = Json.root_idx(read doc)
                let uidx = match Json.obj_get_slice(read doc, root, str_slice("user")) {
                    ok(idx) => { yield idx }
                    err(_) => { return fill_digest_err(inout out, i32(-2)) }
                }
                match Json.get_node(read doc, uidx) {
                    ok(jv) => {
                        match jv {
                            JsonVal.JStr(s) => { user_val = s }
                            _ => { return fill_digest_err(inout out, i32(-3)) }
                        }
                    }
                    err(_) => { return fill_digest_err(inout out, i32(-4)) }
                }
            } close Json.free_doc(take doc)
        }
        err(_) => { return fill_digest_err(inout out, i32(-5)) }
    }
    let re = match Regex.compile(str_slice("^[a-z0-9_]+$")) {
        ok(compiled) => { yield compiled }
        err(_) => { return fill_digest_err(inout out, i32(-6)) }
    }
    let usl = match bytes_slice(read user_val, 0, bytes_len(read user_val)) {
        ok(s) => { yield s }
        err(_) => { return fill_digest_err(inout out, i32(-7)) }
    }
    if not unwrap_or(Regex.is_match(read re, usl), false) {
        return fill_digest_err(inout out, i32(-8))
    }
    var rng = Rand.from_seed(seed)
    let salt = Rand.next_u64(inout rng)
    let mix0 = match buf_new(128) {
        ok(b) => { yield b }
        err(_) => { return fill_digest_err(inout out, i32(-9)) }
    }
    with var mix = mix0 {
        if not is_ok(buf_append_slice(inout mix, req.target)) {
            return fill_digest_err(inout out, i32(-10))
        }
        if not is_ok(buf_append_slice(inout mix, str_slice("|"))) {
            return fill_digest_err(inout out, i32(-10))
        }
        if not is_ok(buf_append_bytes(inout mix, read user_val)) {
            return fill_digest_err(inout out, i32(-10))
        }
        if not is_ok(buf_append_slice(inout mix, str_slice("|"))) {
            return fill_digest_err(inout out, i32(-10))
        }
        if not is_ok(buf_append_u64(inout mix, salt)) {
            return fill_digest_err(inout out, i32(-10))
        }
        let msl = match buf_slice(read mix, 0, buf_len(read mix)) {
            ok(s) => { yield s }
            err(_) => { return fill_digest_err(inout out, i32(-11)) }
        }
        let digest = match Crypto.sha256(msl) {
            ok(d) => { yield d }
            err(_) => { return fill_digest_err(inout out, i32(-12)) }
        }
        let dsl = match bytes_slice(read digest, 0, bytes_len(read digest)) {
            ok(s) => { yield s }
            err(_) => { return fill_digest_err(inout out, i32(-13)) }
        }
        if slice_len(dsl) != 32 {
            return fill_digest_err(inout out, i32(-14))
        }
        var arr = [u8(0); 32]
        for k in 0 .. 32 {
            let b = unwrap_or(slice_byte_at(dsl, k), 0)
            arr[k] = truncate(u8, b)
        }
        out.bytes = arr
    } close buf_free(take mix)
    return i32(0)
}

export fn canon_f64_bits(x: f64) -> u64 {
    return truncate(u64, float_to_bits(x))
}

export fn canon_f32_check(x: f32) -> i32 {
    let y = x + f32(0.0)
    if y != y {
        return i32(1)
    }
    return i32(0)
}
"""


def test_wasm32_unknown_unknown_zero_imports_and_node(
    td: pathlib.Path, cache_dir: pathlib.Path
) -> None:
    src = td / "pure_plugin.rain"
    src.write_text(PURE_PLUGIN_RAIN, encoding="utf-8")
    env = {"RAIN_CACHE_DIR": str(cache_dir)}

    wasm_lib = td / "pure_plugin.wasm"
    wasm_hdr = td / "pure_plugin.h"
    res = run_cmd(
        [
            sys.executable,
            "-B",
            str(RAIN_PY),
            "build",
            "--lib",
            "--release",
            "--target",
            "wasm32-unknown-unknown",
            str(src),
            "-o",
            str(wasm_lib),
        ],
        env=env,
    )
    assert res.returncode == 0, f"wasm32-unknown-unknown build failed:\n{res.stderr}\n{res.stdout}"
    assert wasm_lib.is_file() and wasm_hdr.is_file()

    imports, exports = parse_wasm_imports_and_exports(wasm_lib.read_bytes())
    assert imports == [], f"expected 0 imports on wasm32-unknown-unknown, got: {imports}"
    expected_exports = {
        "memory",
        "rain_wasm_alloc",
        "rain_wasm_free",
        "process_event_wasm",
        "canon_f64_bits",
        "canon_f32_check",
    }
    assert expected_exports.issubset(set(exports.keys())), (
        f"missing expected exports: {expected_exports - set(exports.keys())}"
    )
    leaked = [
        k
        for k in exports
        if k not in expected_exports and not k.startswith("__")
    ]
    assert not leaked, f"unexpected global Wasm exports: {leaked}"

    cc = rain_cli.find_cc()
    hchk = run_cmd(
        [cc, "-std=c17", "-Wall", "-Wextra", "-Werror", "-fsyntax-only", str(wasm_hdr)]
    )
    assert hchk.returncode == 0, f"generated header failed C17 check:\n{hchk.stderr}"

    nat_lib = td / "libpure_plugin.a"
    nres = run_cmd(
        [
            sys.executable,
            "-B",
            str(RAIN_PY),
            "build",
            "--lib",
            "--release",
            str(src),
            "-o",
            str(nat_lib),
        ],
        env=env,
    )
    assert nres.returncode == 0 and nat_lib.is_file(), f"native --lib failed:\n{nres.stderr}"
    c_drv = td / "host_drv.c"
    c_drv.write_text(
        "#include <stdio.h>\n"
        "#include <string.h>\n"
        '#include "libpure_plugin.h"\n'
        "int main(void) {\n"
        '    const char *req = "POST /ingest HTTP/1.1\\r\\nHost: edge\\r\\n'
        'Content-Length: 21\\r\\n\\r\\n{\\"user\\":\\"agent_2026\\"}";\n'
        "    struct Digest32 out;\n"
        "    memset(&out, 0, sizeof(out));\n"
        "    int32_t rc = process_event_wasm((const uint8_t *)req, (uint32_t)strlen(req),\n"
        "                                    0x123456789ABCDEF0ULL, &out);\n"
        "    if (rc != 0) return 1;\n"
        "    for (int i = 0; i < 32; i++) printf(\"%02x\", (unsigned)out.bytes[i]);\n"
        "    printf(\"\\n\");\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )
    nat_bin = td / "host_drv"
    lres = run_cmd(
        [cc, "-std=c17", "-O2", str(c_drv), str(nat_lib), "-pthread", "-lm", "-o", str(nat_bin)]
    )
    assert lres.returncode == 0, f"native host driver link failed:\n{lres.stderr}"
    dres = run_cmd([str(nat_bin)])
    assert dres.returncode == 0
    expected_hex = dres.stdout.strip()
    assert len(expected_hex) == 64

    node_bin = shutil.which("node")
    assert node_bin is not None, "expected node on PATH for V8 WebAssembly.instantiate check"
    js_driver = td / "run_wasm.mjs"
    js_driver.write_text(
        "import fs from 'node:fs';\n"
        "const wasmBytes = fs.readFileSync(process.argv[2]);\n"
        "const { instance } = await WebAssembly.instantiate(wasmBytes, {});\n"
        "const exp = instance.exports;\n"
        "const snanBuf = new ArrayBuffer(8);\n"
        "const dv = new DataView(snanBuf);\n"
        "dv.setBigUint64(0, 0xfff0000000000013n, true);\n"
        "const gotNan = exp.canon_f64_bits(dv.getFloat64(0, true));\n"
        "if (BigInt.asUintN(64, gotNan) !== 0x7ff8000000000000n) {\n"
        "  throw new Error('bad f64 NaN bits: ' + BigInt.asUintN(64, gotNan).toString(16));\n"
        "}\n"
        "dv.setUint32(0, 0xff800013, true);\n"
        "if (exp.canon_f32_check(dv.getFloat32(0, true)) !== 1) {\n"
        "  throw new Error('f32 NaN check failed');\n"
        "}\n"
        "const payload = Buffer.from(\n"
        "  'POST /ingest HTTP/1.1\\r\\nHost: edge\\r\\nContent-Length: 21\\r\\n\\r\\n' +\n"
        "  '{\"user\":\"agent_2026\"}',\n"
        "  'utf8'\n"
        ");\n"
        "let memAt50 = 0;\n"
        "let hexOut = '';\n"
        "for (let iter = 0; iter < 1500; iter++) {\n"
        "  const inPtr = exp.rain_wasm_alloc(payload.length);\n"
        "  const outPtr = exp.rain_wasm_alloc(32);\n"
        "  if (!inPtr || !outPtr) throw new Error('rain_wasm_alloc returned 0');\n"
        "  new Uint8Array(exp.memory.buffer, inPtr, payload.length).set(payload);\n"
        "  const rc = exp.process_event_wasm(inPtr, payload.length, 0x123456789ABCDEF0n, outPtr);\n"
        "  if (rc !== 0) throw new Error('process_event_wasm failed: ' + rc);\n"
        "  const digest = Buffer.from(exp.memory.buffer.slice(outPtr, outPtr + 32)).toString('hex');\n"
        "  exp.rain_wasm_free(outPtr);\n"
        "  exp.rain_wasm_free(inPtr);\n"
        "  if (iter === 0) hexOut = digest;\n"
        "  else if (digest !== hexOut) throw new Error('nondeterministic digest at ' + iter);\n"
        "  if (iter === 50) memAt50 = exp.memory.buffer.byteLength;\n"
        "}\n"
        "const memEnd = exp.memory.buffer.byteLength;\n"
        "if (memEnd !== memAt50) {\n"
        "  throw new Error(`linear memory grew from ${memAt50} to ${memEnd}`);\n"
        "}\n"
        "process.stdout.write(hexOut + '\\n');\n",
        encoding="utf-8",
    )
    jres = run_cmd([node_bin, str(js_driver), str(wasm_lib)])
    assert jres.returncode == 0, f"node WebAssembly.instantiate failed:\n{jres.stderr}\n{jres.stdout}"
    assert jres.stdout.strip() == expected_hex, (
        f"wasm32-unknown-unknown digest {jres.stdout.strip()} != native {expected_hex}"
    )

    wasi_lib = td / "wasi_reactor.wasm"
    wlres = run_cmd(
        [
            sys.executable,
            "-B",
            str(RAIN_PY),
            "build",
            "--lib",
            "--release",
            "--target",
            "wasm32-wasip1",
            str(src),
            "-o",
            str(wasi_lib),
        ],
        env=env,
    )
    assert wlres.returncode == 0 and wasi_lib.is_file(), f"wasi --lib failed:\n{wlres.stderr}"
    _, w_exports = parse_wasm_imports_and_exports(wasi_lib.read_bytes())
    assert "_start" not in w_exports and "process_event_wasm" in w_exports
    print(
        f"PASS [Phase 3B wasm32-unknown-unknown 0-import V8/Node parity ({expected_hex[:16]}) "
        "& 1,500-iter bounded linear memory]"
    )


def test_negative_cli_trap_cleanup_and_prefix(
    td: pathlib.Path, cache_dir: pathlib.Path
) -> None:
    env = {"RAIN_CACHE_DIR": str(cache_dir)}
    dummy = td / "dummy.rain"
    dummy.write_text("module Dummy\nfn main() -> Int {\n    return 0\n}\n", encoding="utf-8")

    bad_cases = [
        (["build", "--target", "wasm64-bogus", str(dummy)], "unsupported --target"),
        (["build", "--target", "wasm32-unknown-unknown", str(dummy)], "--lib"),
        (["run", "--target", "wasm32-unknown-unknown", str(dummy)], "wasm32-unknown-unknown"),
        (["test", "--target", "wasm32-unknown-unknown", str(dummy)], "wasm32-unknown-unknown"),
        (["test", "--sanitize", "--target", "wasm32-wasip1", str(dummy)], "--sanitize"),
        (["build", "--lib", "--shared", "--target", "wasm32-wasip1", str(dummy)], "--shared"),
        (["inspect", "--target", "wasm32-wasip1", str(dummy)], "--target is only supported"),
    ]
    for args, needle in bad_cases:
        r = run_cmd([sys.executable, "-B", str(RAIN_PY)] + args, env=env)
        assert r.returncode != 0 and needle in r.stderr, (
            f"expected {args} to fail containing {needle!r}, got rc={r.returncode}:\n{r.stderr}"
        )

    r_chk = run_cmd(
        [sys.executable, "-B", str(RAIN_PY), "check", "--target", "wasm32-wasip1", str(dummy)],
        env=env,
    )
    assert r_chk.returncode == 0, f"expected wasm32 check to pass:\n{r_chk.stderr}"

    iso_mod = td / "wasm_iso.rain"
    iso_mod.write_text(
        "module WasmIso\n"
        "fn main() -> Int {\n"
        "    let r = isolate { yield 1 }\n"
        "    return unwrap_or(r, 0)\n"
        "}\n",
        encoding="utf-8",
    )
    r_iso = run_cmd(
        [sys.executable, "-B", str(RAIN_PY), "check", "--target", "wasm32-wasip1", str(iso_mod)],
        env=env,
    )
    assert r_iso.returncode != 0 and "R502" in (r_iso.stdout + r_iso.stderr), (
        r_iso.stdout, r_iso.stderr
    )

    retry_mod = td / "wasm_retry.rain"
    retry_mod.write_text(
        "module WasmRetry\n"
        "fn main() -> Int {\n"
        "    with cown c = (0) {\n"
        "        when (c) { if c < 1 { retry } }\n"
        "    }\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    r_ret = run_cmd(
        [sys.executable, "-B", str(RAIN_PY), "check", "--target", "wasm32-wasip1", str(retry_mod)],
        env=env,
    )
    assert r_ret.returncode != 0 and "R607" in (r_ret.stdout + r_ret.stderr), (
        r_ret.stdout, r_ret.stderr
    )

    ffi_mod = td / "has_ffi.rain"
    ffi_mod.write_text(
        "module HasFfi\n"
        "extern fn foreign_op(x: i32) -> i32 with Ffi\n"
        "fn main() -> Int {\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    r_ffi = run_cmd(
        [sys.executable, "-B", str(RAIN_PY), "build", "--target", "wasm32-wasip1", str(ffi_mod)],
        env=env,
    )
    assert r_ffi.returncode != 0 and "not supported on WebAssembly target" in r_ffi.stderr

    trap_mod = td / "trap_cleanup.rain"
    trap_mod.write_text(
        "module TrapCleanup\n"
        "linear struct Guard {\n"
        "    tag: Int,\n"
        "}\n"
        "fn close_guard(g: take Guard) -> Unit {\n"
        "    let Guard { tag: t } = g\n"
        "    _ = print_int(t)\n"
        "}\n"
        "fn main() -> Int with Panic {\n"
        "    let g = Guard { tag: 9911 }\n"
        "    defer close_guard(take g)\n"
        "    _ = panic(77)\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    r_trap = run_cmd(
        [sys.executable, "-B", str(RAIN_PY), "run", "--target", "wasm32-wasip1", str(trap_mod)],
        env=env,
    )
    assert r_trap.returncode != 0
    assert "9911" in r_trap.stdout, f"expected defer cleanup before Wasm trap:\n{r_trap.stdout}"
    assert "RAIN_PANIC: code=77 (panic)" in r_trap.stderr, (
        f"expected RAIN_PANIC diagnostic on WASI stderr:\n{r_trap.stderr}"
    )

    prefix_dir = td / "installed_prefix"
    ires = run_cmd([sys.executable, "-B", str(INSTALL_PY), "--prefix", str(prefix_dir)])
    assert ires.returncode == 0, f"install_prefix failed:\n{ires.stderr}"
    for wname in ("rain_rt_wasm.h", "rain_rt_wasm.c", "rain_rt_wasm_cap.c"):
        assert (prefix_dir / "share" / "rain" / "runtime" / wname).is_file(), (
            f"installed prefix missing {wname}"
        )
    before_files = sorted(
        str(p.relative_to(prefix_dir)) for p in prefix_dir.rglob("*") if p.is_file()
    )
    pres = run_cmd(
        [
            str(prefix_dir / "bin" / "rain"),
            "run",
            "--target",
            "wasm32-wasip1",
            str(dummy),
        ],
        env={"RAIN_CACHE_DIR": str(td / "prefix_cache"), "RAIN_CHECK_LEAKS": "1"},
    )
    assert pres.returncode == 0, f"installed prefix wasm run failed:\n{pres.stderr}"
    after_files = sorted(
        str(p.relative_to(prefix_dir)) for p in prefix_dir.rglob("*") if p.is_file()
    )
    assert before_files == after_files, "installed prefix was mutated during Wasm build"
    print("PASS [Phase 3B negative CLI guards, LIFO trap cleanup, & installed-prefix Wasm run]")


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="rain-phase3b-") as tmp:
        td = pathlib.Path(tmp)
        cache_dir = td / "cache"
        test_stdlib_suites_in_wasmtime(cache_dir)
        test_cross_target_checksum_parity(td, cache_dir)
        test_wasm32_unknown_unknown_zero_imports_and_node(td, cache_dir)
        test_negative_cli_trap_cleanup_and_prefix(td, cache_dir)
    print("ALL PHASE 3B WEBASSEMBLY / WASI CHECKS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
