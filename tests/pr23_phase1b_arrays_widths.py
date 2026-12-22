import json
import os
import pathlib
import subprocess
import sys
import tempfile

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


def expect_test_ok(td: pathlib.Path, env: dict, name: str, src: str) -> pathlib.Path:
    p = td / f"pos_{name}.rain"
    p.write_text(src, encoding="utf-8")
    res = subprocess.run(
        [*CLI, "test", "--sanitize", str(p)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=150,
    )
    assert res.returncode == 0, f"{name} failed:\nstdout={res.stdout}\nstderr={res.stderr}"
    return p


def verify_lean_certs(
    td: pathlib.Path,
    env: dict,
    src_path: pathlib.Path,
    label: str,
    cwd: pathlib.Path = ROOT,
) -> dict:
    cert_path = td / f"{label}.certs.json"
    c_res = subprocess.run(
        [*CLI, "check", "--emit-certs", str(cert_path), str(src_path)],
        cwd=cwd,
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


def test_arrays_const_nested_slices_traits_wire(td: pathlib.Path, env: dict) -> None:
    src = """module Phase1BArrays

import std.Sort

const DIM: Int = 4
const LUT: [u32; DIM] = [0x10, 0x20, 0x30, 0x40]

derive(Eq, Hash, Ord)
wire(be) struct PacketHdr {
    magic: [u8; 4],
    seq: u64,
    samples: [i16; 2],
    gain: f32,
    bias: f64
}

fn bump_slot(x: inout u32, d: u32) -> Unit {
    x +%= d
}

fn read_slot(x: read u32) -> u32 {
    return x
}

test "fixed arrays rodata stack nested slices traits wire" {
    expect_eq(array_len(read LUT), 4)
    expect_eq(LUT[0], 0x10)
    expect_eq(LUT[3], 0x40)

    var v: [u32; 4] = [7; 4]
    bump_slot(inout v[2], 5)
    expect_eq(read_slot(read v[2]), 12)
    var total: u32 = 0
    for idx, item in v {
        total +%= item +% truncate(u32, idx)
    }
    expect_eq(total, 7 +% 8 +% 14 +% 10)

    var mat: [[u32; 4]; 4] = [[1, 0, 0, 0], [0, 2, 0, 0], [0, 0, 3, 0], [0, 0, 0, 4]]
    var trace: u32 = 0
    for d in 0 .. 4 {
        let row = mat[d]
        trace +%= row[d]
    }
    expect_eq(trace, 10)

    let raw: [u8; 8] = [0x52, 0x41, 0x49, 0x4e, 1, 2, 3, 4]
    let head = raw[0 .. 4]
    expect_eq(slice_len(head), 4)
    expect(slice_eq(head, str_slice("RAIN")))
    let mid = try array_slice(read raw, 4, 3)
    expect_eq(slice_len(mid), 3)
    if slice_len(mid) == 3 {
        expect_eq(mid[0], 1)
        expect_eq(mid[2], 3)
    }
    expect(not is_ok(array_slice(read raw, 6, 4)))

    with var mp = try map_new([u8; 2], u32, 8) {
        let k1: [u8; 2] = [1, 2]
        let k2: [u8; 2] = [1, 3]
        _ = try map_put(inout mp, k1, 100)
        _ = try map_put(inout mp, k2, 200)
        expect_eq(try map_get(read mp, read k1), 100)
        expect_eq(try map_get(read mp, read k2), 200)
    } close map_free(take mp)

    with var pairs = try list_new([i16; 2], 4) {
        _ = try list_push(inout pairs, [5, -1])
        _ = try list_push(inout pairs, [2, 9])
        _ = try list_push(inout pairs, [2, -3])
        Sort.sort_list(inout pairs)
        expect_eq(list_len(read pairs), 3)
        if list_len(read pairs) == 3 {
            let p0 = pairs[0]
            let p1 = pairs[1]
            let p2 = pairs[2]
            expect_eq(p0[0], 2)
            expect_eq(p0[1], -3)
            expect_eq(p1[1], 9)
            expect_eq(p2[0], 5)
        }
    } close list_free(take pairs)

    let hdr = PacketHdr {
        magic: [0x52, 0x4e, 0x31, 0x42],
        seq: 0xfedcba9876543210,
        samples: [-32000, 32000],
        gain: 1.5,
        bias: -2.25
    }
    expect_eq(wire_size(PacketHdr), 28)
    let enc = try wire_to_bytes(hdr)
    let sl = try bytes_slice(read enc, 0, bytes_len(read enc))
    let dec = try wire_decode(PacketHdr, sl)
    expect(Eq.eq(read hdr, read dec))
    expect_eq(dec.seq, 0xfedcba9876543210)
    expect_eq(dec.samples[0], -32000)
    expect_eq(dec.samples[1], 32000)
    return ok(())
}
"""
    p = expect_test_ok(td, env, "arrays_core", src)
    counts = verify_lean_certs(td, env, p, "arrays_core")
    assert counts.get("index_bounds", 0) >= 6, counts
    assert counts.get("subslice_bounds", 0) >= 1, counts


def test_owned_arrays_lifo_and_unwind(td: pathlib.Path, env: dict) -> None:
    src = """module Phase1BOwnedArrays

fn make_heap_bytes(tag: Int) -> Result(Bytes, Int) {
    with var b = try buf_new(40) {
        try buf_append_slice(inout b, str_slice("long-heap-payload-avoiding-23b-sso-"))
        for i in 0 .. 4 {
            _ = i
            try buf_push_byte(inout b, 65 +% (tag & 15))
        }
        let sl = try buf_slice(read b, 0, buf_len(read b))
        return bytes_from_slice(sl)
    } close buf_free(take b)
}

fn append_suffix(s: inout Bytes) -> Result(Unit, Int) {
    return bytes_append_int(inout s, 9)
}

fn panic_elem() -> Bytes with Panic {
    panic(72)
    return ""
}

test "owned arrays lifo drop overwrite and isolate panic unwind" {
    var names: [Bytes; 4] = [
        try make_heap_bytes(0),
        try make_heap_bytes(1),
        try make_heap_bytes(2),
        try make_heap_bytes(3)
    ]
    names[1] = try make_heap_bytes(7)
    try append_suffix(inout names[2])
    var total_len = 0
    for idx, item in read names {
        total_len +%= bytes_len(read item) +% idx
    }
    expect(total_len > 150)

    var buckets: [List(Bytes); 2] = [try list_new(Bytes, 2), try list_new(Bytes, 2)]
    _ = try list_push(inout buckets[0], try make_heap_bytes(4))
    _ = try list_push(inout buckets[1], try make_heap_bytes(5))
    expect_eq(list_len(read buckets[0]), 1)
    expect_eq(list_len(read buckets[1]), 1)

    let r1 = isolate {
        let a = unwrap_or(make_heap_bytes(1), "")
        let b = unwrap_or(make_heap_bytes(2), "")
        var local_arr: [Bytes; 2] = [a, b]
        _ = bytes_len(read local_arr[0])
        panic(71)
    }
    expect_eq(unwrap_err_or(r1, 0), 71)

    let r2 = isolate {
        let partial: [Bytes; 3] = [
            unwrap_or(make_heap_bytes(3), ""),
            panic_elem(),
            unwrap_or(make_heap_bytes(4), "")
        ]
        yield bytes_len(read partial[0])
    }
    expect_eq(unwrap_err_or(r2, 0), 72)
    return ok(())
}
"""
    expect_test_ok(td, env, "owned_arrays", src)


def test_widths_aliases_u64_f32_and_cross_module(td: pathlib.Path, env: dict) -> None:
    pkg = td / "pkg_widths"
    (pkg / "src").mkdir(parents=True, exist_ok=True)
    (pkg / "rain.toml").write_text(
        '[package]\nname = "pkg_widths"\nversion = "0.1.0"\n',
        encoding="utf-8",
    )
    (pkg / "src" / "defs.rain").write_text(
        """module Defs

pub const MAGIC_U64: u64 = 0xffffffffffffffff
pub const TABLE_I16: [i16; 3] = [-32768, 0, 32767]

pub fn sum_i64_list(xs: read List(i64)) -> Int {
    var acc: i64 = 0
    for x in read xs {
        acc +%= x
    }
    return acc
}

pub fn scale_f64(v: f64) -> Float64 {
    return v * 2.0
}
""",
        encoding="utf-8",
    )
    main_src = pkg / "src" / "main.rain"
    main_src.write_text(
        """module Main

import Defs
import std.Sort

fn diff_u64_checked(a: u64, b: u64) -> u64 {
    if a >= b {
        return a - b
    }
    return b - a
}

fn narrow_u64_to_u8(u: u64) -> u8 {
    if u <= 255 {
        return u8(u)
    }
    return 255
}

fn add_u64_bounded(a: u64, b: u64) -> u64 {
    if a <= 1000000000000 and b <= 1000000000000 {
        return a + b
    }
    return 0
}

test "scalar widths i64 f64 unification u64 bounds and f32 determinism" {
    expect_eq(MAGIC_U64, 0xffffffffffffffff)
    expect_eq(TABLE_I16[0], -32768)
    expect_eq(TABLE_I16[2], 32767)

    with var xs = try list_new(Int, 4) {
        let a: i64 = 19
        _ = try list_push(inout xs, a)
        _ = try list_push(inout xs, 23)
        expect_eq(Defs.sum_i64_list(read xs), 42)
    } close list_free(take xs)

    let dbl: Float64 = 3.25
    let scaled: f64 = Defs.scale_f64(dbl)
    expect(scaled == 6.5)

    let u_max: u64 = 0xffffffffffffffff
    expect_eq(u_max +% 1, 0)
    expect_eq(diff_u64_checked(u_max, 0xfffffffffffffff0), 15)
    expect_eq(narrow_u64_to_u8(200), 200)
    expect_eq(add_u64_bounded(500000000000, 700000000000), 1200000000000)

    let i8_min: i8 = -128
    let i16_min: i16 = -32768
    let i32_min: i32 = -2147483648
    expect_eq(i8_min -% 1, 127)
    expect_eq(i16_min -% 1, 32767)
    expect_eq(i32_min -% 1, 2147483647)
    expect_eq(truncate(u8, 0x1234), 0x34)
    expect_eq(truncate(i8, 255), -1)

    expect_eq(try cast_checked(u8, 255), 255)
    expect(not is_ok(cast_checked(u8, 256)))
    expect(not is_ok(cast_checked(u8, -1)))
    expect(not is_ok(cast_checked(i64, u_max)))
    expect_eq(try cast_checked(u64, 1024), 1024)
    expect(not is_ok(cast_checked(u64, -1)))
    let cf: f32 = 42.75
    expect_eq(try cast_checked(i16, cf), 42)
    expect(not is_ok(cast_checked(u8, f32(-2.0))))

    let nan1 = f32_from_bits(0x7f800001)
    let nan2 = f32_from_bits(0xffc00123)
    let nan3: f32 = 0.0 / 0.0
    expect(f32_is_nan(nan1))
    expect_eq(f32_to_bits(nan1), 0x7fc00000)
    expect_eq(f32_to_bits(nan2), 0x7fc00000)
    expect_eq(f32_to_bits(nan3), 0x7fc00000)
    let z_neg: f32 = -0.0
    let z_pos: f32 = 0.0
    expect(Eq.eq(read z_neg, read z_pos))
    expect_eq(Hash.hash(read z_neg), Hash.hash(read z_pos))
    expect(Eq.eq(read nan1, read nan2))
    expect_eq(Hash.hash(read nan1), Hash.hash(read nan2))

    with var fm = try map_new(f32, Int, 8) {
        _ = try map_put(inout fm, z_neg, 11)
        _ = try map_put(inout fm, z_pos, 22)
        _ = try map_put(inout fm, nan1, 99)
        expect_eq(map_len(read fm), 2)
        expect_eq(try map_get(read fm, read z_pos), 22)
        expect_eq(try map_get(read fm, read nan2), 99)
    } close map_free(take fm)

    with var fs = try list_new(f32, 6) {
        _ = try list_push(inout fs, nan2)
        _ = try list_push(inout fs, 1.0 / 0.0)
        _ = try list_push(inout fs, -3.5)
        _ = try list_push(inout fs, z_neg)
        _ = try list_push(inout fs, -1.0 / 0.0)
        Sort.sort_list(inout fs)
        expect_eq(list_len(read fs), 5)
        if list_len(read fs) == 5 {
            expect(fs[0] == (-1.0 / 0.0))
            expect(fs[1] == -3.5)
            expect(fs[2] == 0.0)
            expect(fs[3] == (1.0 / 0.0))
            expect(f32_is_nan(fs[4]))
        }
    } close list_free(take fs)
    return ok(())
}
""",
        encoding="utf-8",
    )
    res = subprocess.run(
        [*CLI, "test", "--sanitize", str(main_src)],
        cwd=pkg,
        env=env,
        text=True,
        capture_output=True,
        timeout=150,
    )
    assert res.returncode == 0, f"pkg_widths failed:\n{res.stdout}\n{res.stderr}"
    counts = verify_lean_certs(td, env, main_src, "pkg_widths_main", cwd=pkg)
    assert counts.get("bounded_arith_safe", 0) >= 2, counts
    assert counts.get("width_fits", 0) >= 1, counts


def test_crypto_zero_heap_sha1_oom_and_certs(td: pathlib.Path, env: dict) -> None:
    counts = verify_lean_certs(td, env, ROOT / "std" / "crypto.rain", "std_crypto")
    assert counts.get("index_bounds", 0) >= 20, counts
    assert counts.get("subslice_bounds", 0) >= 4, counts
    assert counts.get("width_fits", 0) >= 6, counts

    sim_src = td / "crypto_zero_heap_sim.rain"
    sim_src.write_text(
        """module CryptoZeroHeapSim

import std.Crypto

test "sha1 zero heap succeeds under 100 percent oom injection" {
    var raw = ""
    match Crypto.sha1(str_slice("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")) {
        ok(b) => {
            raw = b
        }
        err(_) => {
            return err(91)
        }
    }
    expect_eq(bytes_len(read raw), 20)
    if bytes_len(read raw) == 20 {
        expect_eq(raw[0], 0x84)
        expect_eq(raw[1], 0x98)
        expect_eq(raw[19], 0xf1)
    }
    return ok(())
}
""",
        encoding="utf-8",
    )
    s_res = subprocess.run(
        [
            *CLI,
            "sim",
            "--seeds",
            "8",
            "--faults",
            "oom",
            "--rate",
            "100",
            "--json",
            "--sanitize",
            str(sim_src),
        ],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=150,
    )
    assert s_res.returncode == 0, f"crypto zero-heap sim failed:\n{s_res.stdout}\n{s_res.stderr}"
    rep = json.loads(s_res.stdout)
    assert rep["ok"] and rep["passed"] == 8 and rep["faults_injected"] == 0, rep


def test_negative_diagnostics(td: pathlib.Path, env: dict) -> None:
    cases = [
        (
            "silent_narrow_rejected",
            "R303",
            "module T\nfn f(x: Int) -> u8 { return x }\n",
        ),
        (
            "mixed_widths_rejected",
            "R303",
            "module T\nfn f(a: u16, b: u32) -> u32 { return a +% b }\n",
        ),
        (
            "literal_u8_out_of_range",
            "R303",
            "module T\nfn f() -> u8 { let b: u8 = 256\n return b }\n",
        ),
        (
            "literal_unsigned_negative",
            "R303",
            "module T\nfn f() -> u32 { let u: u32 = -1\n return u }\n",
        ),
        (
            "literal_u64_in_i64_rejected",
            "R303",
            "module T\nfn f() -> Int { return 0x8000000000000000 }\n",
        ),
        (
            "literal_gt_u64_max_lex_rejected",
            "R001",
            "module T\nfn f() -> u64 { return 0x10000000000000000 }\n",
        ),
        (
            "unsigned_unary_neg_rejected",
            "R303",
            "module T\nfn f(u: u32) -> u32 { return -u }\n",
        ),
        (
            "unproved_u8_cast_r505",
            "R505",
            "module T\nfn f(x: Int) -> u8 { return u8(x) }\n",
        ),
        (
            "unproved_u64_to_i64_cast_r505",
            "R505",
            "module T\nfn f(u: u64) -> Int { return i64(u) }\n",
        ),
        (
            "unproved_u32_checked_add_r503",
            "R503",
            "module T\nfn f(a: u32, b: u32) -> u32 { return a + b }\n",
        ),
        (
            "unproved_u64_checked_mul_r503",
            "R503",
            "module T\nfn f(a: u64, b: u64) -> u64 { return a * b }\n",
        ),
        (
            "unproved_array_index_r504",
            "R504",
            "module T\nfn f(a: [u32; 4], i: Int) -> u32 { return a[i] }\n",
        ),
        (
            "unproved_array_subslice_r504",
            "R504",
            "module T\nfn f(a: [u8; 4], e: Int) -> Int { let s = a[0 .. e]\n return slice_len(s) }\n",
        ),
        (
            "array_slice_escape_local_r101",
            "R101",
            "module T\nfn f() -> Slice(static) { let a: [u8; 4] = [1, 2, 3, 4]\n return a[0 .. 2] }\n",
        ),
        (
            "array_mutate_while_sliced_r104",
            "R104",
            "module T\nfn f() -> Int { var a: [u8; 4] = [1, 2, 3, 4]\n let s = a[0 .. 2]\n a[0] = 9\n return s[0] }\n",
        ),
        (
            "owned_repeat_gt_one_r202",
            "R202",
            "module T\nfn f(b: Bytes) -> Int { let a: [Bytes; 4] = [b; 4]\n return array_len(read a) }\n",
        ),
        (
            "owned_array_index_copy_r106",
            "R106",
            "module T\nfn f(a: read [Bytes; 2]) -> Bytes { return a[0] }\n",
        ),
        (
            "owned_array_for_without_read_r310",
            "R310",
            "module T\nfn f(a: [Bytes; 2]) -> Int { var n = 0\n for x in a { n +%= bytes_len(read x) }\n return n }\n",
        ),
        (
            "linear_file_in_array_r303",
            "R303",
            "module T\nfn f(x: [File; 2]) -> Int { _ = x\n return 0 }\n",
        ),
        (
            "arena_in_array_r303",
            "R303",
            "module T\nfn f(x: [Arena(Int); 2]) -> Int { _ = x\n return 0 }\n",
        ),
        (
            "zero_length_array_r303",
            "R303",
            "module T\nfn f(x: [u8; 0]) -> Int { _ = x\n return 0 }\n",
        ),
        (
            "oversized_array_r311",
            "R311",
            "module T\nfn f() -> Int { let x: [[u8; 1024]; 2048] = [[0; 1024]; 2048]\n _ = x\n return 0 }\n",
        ),
    ]
    for name, code, src in cases:
        expect_reject(td, env, name, code, src)


def main() -> int:
    cache_env = os.environ.get("RAIN_CACHE_DIR")
    with tempfile.TemporaryDirectory(prefix="rain-pr23-p1b-") as td_raw:
        td = pathlib.Path(td_raw)
        cache_dir = pathlib.Path(cache_env) if cache_env else (td / "cache")
        cache_dir.mkdir(parents=True, exist_ok=True)
        env = base_env(cache_dir)
        test_arrays_const_nested_slices_traits_wire(td, env)
        test_owned_arrays_lifo_and_unwind(td, env)
        test_widths_aliases_u64_f32_and_cross_module(td, env)
        test_crypto_zero_heap_sha1_oom_and_certs(td, env)
        test_negative_diagnostics(td, env)
    print(
        "PASS [Phase 1B arrays & widths] [T; N] .rodata/stack/nested/slices/Owned LIFO, "
        "i64=Int & f64=Float64, u8..u64/i8..i32/f32, __int128 Lean certs, zero-heap SHA-1 OOM, "
        "22 negative gates"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
