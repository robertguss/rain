import hashlib
import json
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))
if str(ROOT / "tests") not in sys.path:
    sys.path.insert(0, str(ROOT / "tests"))

import _rain_test_util as rain_cli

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


def expect_reject(
    td: pathlib.Path, env: dict, name: str, code: str, src: str, cwd: pathlib.Path = ROOT
) -> None:
    p = td / f"neg_{name}.rain"
    p.write_text(src, encoding="utf-8")
    res = run_rain(env, cwd, "check", "--json", p)
    assert res.stdout.strip(), (name, res.returncode, res.stderr)
    data = json.loads(res.stdout)
    assert not data["ok"], f"expected {name} to fail with {code}, but check passed"
    got = [d["code"] for d in data["diagnostics"]]
    assert code in got, f"{name}: expected {code}, got {got}: {data['diagnostics']}"


def test_c_abi_structs_scalars_and_ptrs(td: pathlib.Path, env: dict) -> None:
    pkg = td / "abi_pkg"
    (pkg / "src").mkdir(parents=True)
    (pkg / "rain.toml").write_text('[package]\nname = "abi_pkg"\nsrc_dir = "src"\n')

    (pkg / "abi_shim.c").write_text(
        "#include <stdbool.h>\n"
        "#include <stdint.h>\n"
        "#include <stdlib.h>\n"
        "typedef struct { int32_t x; int32_t y; } C_Vec2i;\n"
        "typedef struct { float vals[4]; uint16_t tag; bool ok_flag; } C_MatRow;\n"
        "typedef double (*C_StepFn)(int32_t, float);\n"
        "typedef struct {\n"
        "    int64_t bias;\n"
        "    C_Vec2i origin;\n"
        "    C_MatRow row;\n"
        "    C_StepFn on_step;\n"
        "} C_HookSpec;\n"
        "typedef struct { int32_t magic; int64_t acc; } C_Handle;\n"
        "static int64_t g_void_counter = 0;\n"
        "void c_bump_void(int32_t delta) { g_void_counter += (int64_t)delta; }\n"
        "int64_t c_read_void(void) { return g_void_counter; }\n"
        "uint64_t c_mix_scalars(\n"
        "    uint8_t a, uint16_t b, uint32_t c, uint64_t d,\n"
        "    int8_t e, int16_t f, int32_t g, float h, bool flag\n"
        ") {\n"
        "    int64_t s = (int64_t)e + (int64_t)f + (int64_t)g + (int64_t)(h * 4.0f);\n"
        "    uint64_t u = (uint64_t)a + (uint64_t)b + (uint64_t)c + d;\n"
        "    return flag ? (u + (uint64_t)s) : 0ULL;\n"
        "}\n"
        "void c_bump_u16_inout(uint16_t *slot, uint8_t add, const int16_t *bias) {\n"
        "    *slot = (uint16_t)(*slot + (uint16_t)add + (uint16_t)(*bias));\n"
        "}\n"
        "C_Vec2i c_vec_add(C_Vec2i a, const C_Vec2i *b) {\n"
        "    C_Vec2i out = { a.x + b->x, a.y + b->y };\n"
        "    return out;\n"
        "}\n"
        "double c_eval_hook(const C_HookSpec *spec, C_MatRow *row_io) {\n"
        "    if (!spec->row.ok_flag) return -1.0;\n"
        "    float sum = 0.0f;\n"
        "    for (int i = 0; i < 4; i++) {\n"
        "        sum += spec->row.vals[i];\n"
        "        row_io->vals[i] *= 2.0f;\n"
        "    }\n"
        "    row_io->tag = (uint16_t)(spec->row.tag + 5u);\n"
        "    int32_t xy = spec->origin.x + spec->origin.y;\n"
        "    return (double)spec->bias + spec->on_step(xy, sum);\n"
        "}\n"
        "int32_t c_handle_open(int32_t seed, void **out_ptr) {\n"
        "    C_Handle *h = (C_Handle *)malloc(sizeof(C_Handle));\n"
        "    if (!h) return -1;\n"
        "    h->magic = 0x5241494E;\n"
        "    h->acc = (int64_t)seed * 10LL;\n"
        "    *out_ptr = (void *)h;\n"
        "    return 0;\n"
        "}\n"
        "int64_t c_handle_add(void *ptr, int32_t v) {\n"
        "    if (!ptr) return -999LL;\n"
        "    C_Handle *h = (C_Handle *)ptr;\n"
        "    if (h->magic != 0x5241494E) return -888LL;\n"
        "    h->acc += (int64_t)v;\n"
        "    return h->acc;\n"
        "}\n"
        "void c_handle_close(void **io_ptr) {\n"
        "    if (io_ptr && *io_ptr) {\n"
        "        free(*io_ptr);\n"
        "        *io_ptr = NULL;\n"
        "    }\n"
        "}\n"
    )

    (pkg / "src" / "abi_types.rain").write_text(
        "module AbiTypes\n\n"
        "pub extern struct HandleTag {}\n"
        "pub extern struct OtherTag {}\n\n"
        "derive(Eq, Hash, Ord, Clone, Json)\n"
        "pub extern struct Vec2i {\n"
        "    x: i32,\n"
        "    y: i32\n"
        "}\n\n"
        "derive(Eq, Clone, Json)\n"
        "pub extern struct MatRow {\n"
        "    vals: [f32; 4],\n"
        "    tag: u16,\n"
        "    ok_flag: Bool\n"
        "}\n\n"
        "pub extern struct HookSpec {\n"
        "    bias: i64,\n"
        "    origin: Vec2i,\n"
        "    row: MatRow,\n"
        '    on_step: extern "C" fn(i32, f32) -> f64\n'
        "}\n\n"
        "pub fn step_fn(xy: i32, s: f32) -> f64 {\n"
        "    return f64(xy) + f64(s)\n"
        "}\n"
    )

    (pkg / "src" / "app.rain").write_text(
        "module App\n\n"
        "import AbiTypes\n"
        "import std.Json\n\n"
        "extern fn c_bump_void(delta: i32) -> Unit with Ffi\n"
        "extern fn c_read_void() -> i64 with Ffi\n"
        "extern fn c_mix_scalars(\n"
        "    a: u8,\n"
        "    b: u16,\n"
        "    c: u32,\n"
        "    d: u64,\n"
        "    e: i8,\n"
        "    f: i16,\n"
        "    g: i32,\n"
        "    h: f32,\n"
        "    flag: Bool\n"
        ") -> u64 with Ffi\n"
        "extern fn c_bump_u16_inout(slot: inout u16, add: u8, bias: read i16) -> Unit with Ffi\n"
        "extern fn c_vec_add(a: Vec2i, b: read Vec2i) -> Vec2i with Ffi\n"
        "extern fn c_eval_hook(\n"
        "    spec: read HookSpec,\n"
        "    row_io: inout MatRow\n"
        ") -> f64 with Ffi\n"
        "extern fn c_handle_open(\n"
        "    seed: i32,\n"
        "    out_ptr: inout ExternPtr(HandleTag)\n"
        ") -> i32 with Ffi\n"
        "extern fn c_handle_add(ptr: ExternPtr(HandleTag), v: i32) -> i64 with Ffi\n"
        "extern fn c_handle_close(io_ptr: inout ExternPtr(HandleTag)) -> Unit with Ffi\n\n"
        "fn check_json_rt[T: Json + Eq](x: read T) -> Result(Bool, Int) {\n"
        "    let enc = try map_err(Json.to_json(read x), |_| => 91)\n"
        "    let sl = try bytes_slice(read enc, 0, bytes_len(read enc))\n"
        "    let dec = try map_err(Json.from_json(T, sl), |_| => 92)\n"
        "    return ok(Eq.eq(read x, read dec))\n"
        "}\n\n"
        'test "c_abi_roundtrip" {\n'
        "    handle Ffi with AuditedFfi {\n"
        "        c_bump_void(i32(7))\n"
        "        c_bump_void(i32(15))\n"
        "        expect_eq(c_read_void(), 22)\n"
        "        let mixed = c_mix_scalars(\n"
        "            u8(3), u16(100), u32(1000), u64(5000),\n"
        "            i8(-2), i16(12), i32(30), f32(2.5), true\n"
        "        )\n"
        "        expect_eq(mixed, u64(6153))\n"
        "        var slot: u16 = 40\n"
        "        let bias: i16 = 7\n"
        "        c_bump_u16_inout(inout slot, u8(5), read bias)\n"
        "        expect_eq(i64(slot), 52)\n"
        "        let v1 = Vec2i { x: 10, y: 25 }\n"
        "        let v2 = Vec2i { x: -3, y: 8 }\n"
        "        let v3 = c_vec_add(v1, read v2)\n"
        "        expect_eq(i64(v3.x), 7)\n"
        "        expect_eq(i64(v3.y), 33)\n"
        "        expect(try check_json_rt(read v3))\n"
        "        var row = MatRow {\n"
        "            vals: [f32(1.5), f32(2.5), f32(3.0), f32(5.0)],\n"
        "            tag: u16(11),\n"
        "            ok_flag: true\n"
        "        }\n"
        "        expect(try check_json_rt(read row))\n"
        "        let spec = HookSpec {\n"
        "            bias: 100,\n"
        "            origin: v3,\n"
        "            row: Clone.clone(read row),\n"
        "            on_step: AbiTypes.step_fn\n"
        "        }\n"
        "        let got_hook = c_eval_hook(read spec, inout row)\n"
        "        expect_eq(float_to_bits(got_hook), float_to_bits(152.0))\n"
        "        expect_eq(i64(row.tag), 16)\n"
        "        expect_eq(f32_to_bits(row.vals[0]), f32_to_bits(f32(3.0)))\n"
        "        expect_eq(f32_to_bits(row.vals[3]), f32_to_bits(f32(10.0)))\n"
        "        var h = extern_ptr_null(HandleTag)\n"
        "        expect(extern_ptr_is_null(h))\n"
        "        let rc = c_handle_open(i32(6), inout h)\n"
        "        expect_eq(i64(rc), 0)\n"
        "        expect(not extern_ptr_is_null(h))\n"
        "        let h_copy = Clone.clone(read h)\n"
        "        expect(Eq.eq(read h_copy, read h))\n"
        "        var mp = try map_new(ExternPtr(HandleTag), Int, 8)\n"
        "        _ = try map_put(inout mp, h, 99)\n"
        "        let looked = match map_get(read mp, h_copy) {\n"
        "            ok(v) => { yield v }\n"
        "            err(_) => { yield -1 }\n"
        "        }\n"
        "        expect_eq(looked, 99)\n"
        "        expect_eq(c_handle_add(h, i32(17)), 77)\n"
        "        c_handle_close(inout h)\n"
        "        expect(extern_ptr_is_null(h))\n"
        "    }\n"
        "    return ok(())\n"
        "}\n"
    )

    (pkg / "rain.ffi.json").write_text(
        json.dumps(
            {
                "libraries": [
                    {
                        "name": "abi_shim",
                        "source": "abi_shim.c",
                        "sha256": "0" * 64,
                        "symbols": [
                            "c_bump_void",
                            "c_read_void",
                            "c_mix_scalars",
                            "c_bump_u16_inout",
                            "c_vec_add",
                            "c_eval_hook",
                            "c_handle_open",
                            "c_handle_add",
                            "c_handle_close",
                        ],
                    }
                ]
            },
            indent=2,
        )
        + "\n"
    )

    pin = run_rain(env, pkg, "ffi", "pin")
    assert pin.returncode == 0, pin.stderr

    insp = run_rain(env, pkg, "inspect", pkg / "src" / "abi_types.rain")
    assert insp.returncode == 0, (insp.stdout, insp.stderr)
    insp_data = json.loads(insp.stdout)
    by_name = {s["name"]: s for s in insp_data["symbols"] if s["kind"] == "struct"}
    assert by_name["HandleTag"]["extern"] is True
    assert by_name["Vec2i"]["extern"] is True

    tres = run_rain(env, pkg, "test", "--sanitize")
    assert tres.returncode == 0 and "1 passed, 0 failed" in tres.stdout, (tres.stdout, tres.stderr)


def test_negative_diagnostics(td: pathlib.Path, env: dict) -> None:
    cases = [
        (
            "nominal_extern_ptr_mismatch",
            "R303",
            "module T\n"
            "extern struct TagA {}\n"
            "extern struct TagB {}\n"
            "fn f(p: ExternPtr(TagA)) -> ExternPtr(TagB) { return p }\n",
        ),
        (
            "extern_ptr_non_extern_tag",
            "R502",
            "module T\n"
            "struct Plain { x: Int }\n"
            "fn f() -> Int {\n"
            "    let p = extern_ptr_null(Plain)\n"
            "    if extern_ptr_is_null(p) { return 1 }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "empty_extern_struct_lit",
            "R502",
            "module T\n"
            "extern struct Tag {}\n"
            "fn main() -> Int { let t = Tag {}\n return 0 }\n",
        ),
        (
            "empty_extern_struct_by_value_fn",
            "R502",
            "module T\n"
            "extern struct Tag {}\n"
            "fn bad(t: Tag) -> Int { return 0 }\n",
        ),
        (
            "empty_extern_struct_by_value_ffi",
            "R502",
            "module T\n"
            "extern struct Tag {}\n"
            "extern fn bad(t: Tag) -> Int with Ffi\n",
        ),
        (
            "empty_extern_struct_nested_field",
            "R502",
            "module T\n"
            "extern struct Tag {}\n"
            "extern struct Outer { t: Tag, x: i32 }\n",
        ),
        (
            "generic_extern_struct",
            "R502",
            "module T\n"
            "extern struct Bad[T] { x: T }\n",
        ),
        (
            "non_c_bytes_in_extern_struct",
            "R502",
            "module T\n"
            "extern struct Bad { s: Bytes }\n",
        ),
        (
            "rain_fn_in_extern_struct",
            "R502",
            "module T\n"
            "extern struct Bad { f: fn(i32) -> i32 }\n",
        ),
        (
            "unit_param_in_extern_fn",
            "R502",
            "module T\n"
            "extern fn bad(u: Unit) -> i32 with Ffi\n",
        ),
        (
            "unit_param_in_extern_c_fn",
            "R502",
            "module T\n"
            'fn bad(cb: extern "C" fn(Unit) -> i32) -> Int {\n'
            "    if extern_fn_is_null(cb) { return 1 }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "array_param_in_extern_fn",
            "R502",
            "module T\n"
            "extern fn bad(a: [i32; 4]) -> i32 with Ffi\n",
        ),
        (
            "derive_on_empty_extern_struct",
            "R315",
            "module T\n"
            "derive(Eq)\n"
            "extern struct Tag {}\n",
        ),
        (
            "ord_on_extern_ptr",
            "R315",
            "module T\n"
            "extern struct Tag {}\n"
            "fn lt[A: Ord](x: A, y: A) -> Bool { return Ord.cmp(read x, read y) < 0 }\n"
            "fn main() -> Int {\n"
            "    let p = extern_ptr_null(Tag)\n"
            "    if lt(p, p) { return 1 }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "json_on_extern_ptr",
            "R315",
            "module T\n"
            "import std.Json\n"
            "extern struct Tag {}\n"
            "fn main() -> Int {\n"
            "    let p = extern_ptr_null(Tag)\n"
            "    _ = Json.to_json(read p)\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "json_on_extern_c_fn",
            "R315",
            "module T\n"
            "import std.Json\n"
            'fn main() -> Int {\n'
            '    let cb = extern_fn_null(extern "C" fn(i32) -> i32)\n'
            "    _ = Json.to_json(read cb)\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "unsupported_abi_string",
            "R002",
            "module T\n"
            'fn bad(cb: extern "system" fn(i32) -> i32) -> Int { return 0 }\n',
        ),
        (
            "capturing_closure_to_extern_c_fn",
            "R105",
            "module T\n"
            "fn main() -> Int {\n"
            "    let k: i32 = 9\n"
            '    let cb: extern "C" fn(i32) -> i32 = |x: i32| -> i32 { return x +% k }\n'
            "    if extern_fn_is_null(cb) { return 1 }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "os_effect_fn_to_extern_c_fn",
            "R501",
            "module T\n"
            "fn bad_cb(x: i32) -> i32 with Stdio {\n"
            '    _ = stdio_write("x")\n'
            "    return x\n"
            "}\n"
            "fn main() -> Int {\n"
            '    let cb: extern "C" fn(i32) -> i32 = bad_cb\n'
            "    if extern_fn_is_null(cb) { return 1 }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "ffi_effect_fn_to_extern_c_fn",
            "R502",
            "module T\n"
            "extern fn c_id(x: i32) -> i32 with Ffi\n"
            "fn wrap(x: i32) -> i32 with Ffi { return c_id(x) }\n"
            "fn main() -> Int {\n"
            '    let cb: extern "C" fn(i32) -> i32 = wrap\n'
            "    if extern_fn_is_null(cb) { return 1 }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "raw_extern_fn_to_extern_c_fn",
            "R502",
            "module T\n"
            "extern fn c_id(x: i32) -> i32 with Ffi\n"
            "fn main() -> Int {\n"
            '    let cb: extern "C" fn(i32) -> i32 = c_id\n'
            "    if extern_fn_is_null(cb) { return 1 }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "when_in_extern_c_fn",
            "R606",
            "module T\n"
            "struct Cell { v: Int }\n"
            "fn bad_cb(x: i32) -> i32 {\n"
            "    with cown c = (Cell { v: 1 }) {\n"
            "        let v = when (read c) { yield c.v }\n"
            "        _ = v\n"
            "    }\n"
            "    return x\n"
            "}\n"
            "fn main() -> Int {\n"
            '    let cb: extern "C" fn(i32) -> i32 = bad_cb\n'
            "    if extern_fn_is_null(cb) { return 1 }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "scope_in_extern_c_fn",
            "R608",
            "module T\n"
            "fn bad_cb(x: i32) -> i32 {\n"
            "    scope {\n"
            "        spawn [] { _ = 1 }\n"
            "    }\n"
            "    return x\n"
            "}\n"
            "fn main() -> Int {\n"
            '    let cb: extern "C" fn(i32) -> i32 = bad_cb\n'
            "    if extern_fn_is_null(cb) { return 1 }\n"
            "    return 0\n"
            "}\n",
        ),
        (
            "call_extern_c_fn_without_ffi",
            "R501",
            "module T\n"
            "fn pure_add(x: i32) -> i32 { return x +% 1 }\n"
            "fn main() -> Int {\n"
            '    let cb: extern "C" fn(i32) -> i32 = pure_add\n'
            "    return i64(cb(i32(4)))\n"
            "}\n",
        ),
        (
            "call_extern_c_fn_inside_when",
            "R606",
            "module T\n"
            "struct Cell { v: Int }\n"
            "fn pure_add(x: i32) -> i32 { return x +% 1 }\n"
            "fn main() -> Int {\n"
            '    let cb: extern "C" fn(i32) -> i32 = pure_add\n'
            "    handle Ffi with AuditedFfi {\n"
            "        with cown c = (Cell { v: 1 }) {\n"
            "            let v = when (read c) {\n"
            "                yield i64(cb(i32(2))) +% c.v\n"
            "            }\n"
            "            _ = v\n"
            "        }\n"
            "    }\n"
            "    return 0\n"
            "}\n",
        ),
    ]
    for name, code, src in cases:
        expect_reject(td, env, name, code, src)


def test_callbacks_null_traps_and_barrier(td: pathlib.Path, env: dict) -> None:
    cb_dir = td / "cb_suite"
    cb_dir.mkdir(parents=True)
    (cb_dir / "cb_shim.c").write_text(
        "#include <stddef.h>\n"
        "#include <stdint.h>\n"
        "typedef int32_t (*CmpFn)(const int32_t *, const int32_t *);\n"
        "typedef int32_t (*BinFn)(int32_t, int32_t);\n"
        "typedef int32_t (*ReadPtrFn)(const int32_t *);\n"
        "static int32_t c_triple_impl(int32_t x) { return x * 3; }\n"
        "typedef int32_t (*UnFn)(int32_t);\n"
        "UnFn c_get_triple_fn(void) { return c_triple_impl; }\n"
        "int32_t c_sort4_and_pack(CmpFn cmp) {\n"
        "    int32_t a[4] = { 4, 1, 3, 2 };\n"
        "    for (int i = 0; i < 4; i++) {\n"
        "        for (int j = i + 1; j < 4; j++) {\n"
        "            if (cmp(&a[i], &a[j]) > 0) {\n"
        "                int32_t t = a[i]; a[i] = a[j]; a[j] = t;\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    return a[0] * 1000 + a[1] * 100 + a[2] * 10 + a[3];\n"
        "}\n"
        "int32_t c_apply_bin(BinFn fn, int32_t x, int32_t y) {\n"
        "    if (!fn) return -777;\n"
        "    return fn(x, y);\n"
        "}\n"
        "int32_t c_invoke_read(ReadPtrFn fn, int32_t v, int32_t pass_null) {\n"
        "    return pass_null ? fn(NULL) : fn(&v);\n"
        "}\n"
    )

    (cb_dir / "ok_app.rain").write_text(
        "module OkApp\n\n"
        'extern fn c_get_triple_fn() -> extern "C" fn(i32) -> i32 with Ffi\n'
        'extern fn c_sort4_and_pack(cmp: extern "C" fn(read i32, read i32) -> i32) -> i32 with Ffi\n'
        "extern fn c_apply_bin(\n"
        '    cb: extern "C" fn(i32, i32) -> i32,\n'
        "    x: i32,\n"
        "    y: i32\n"
        ") -> i32 with Ffi\n"
        "extern fn c_invoke_read(\n"
        '    cb: extern "C" fn(read i32) -> i32,\n'
        "    v: i32,\n"
        "    pass_null: i32\n"
        ") -> i32 with Ffi\n\n"
        "fn cmp_asc(a: read i32, b: read i32) -> i32 {\n"
        "    if a < b { return -1 }\n"
        "    if a > b { return 1 }\n"
        "    return 0\n"
        "}\n\n"
        "fn inner_iso_cb(p: read i32) -> i32 {\n"
        "    let r = isolate {\n"
        "        if p > 10 { panic(42) }\n"
        "        yield i64(p)\n"
        "    }\n"
        "    return match r {\n"
        "        ok(v) => { yield truncate(i32, v) }\n"
        "        err(code) => { yield truncate(i32, 0 -% code) }\n"
        "    }\n"
        "}\n\n"
        'test "callbacks_and_inner_isolate" {\n'
        "    handle Ffi with AuditedFfi {\n"
        "        expect_eq(i64(c_sort4_and_pack(cmp_asc)), 1234)\n"
        '        let lam: extern "C" fn(i32, i32) -> i32 =\n'
        "            |a: i32, b: i32| -> i32 { return a *% 10 +% b }\n"
        "        expect(not extern_fn_is_null(lam))\n"
        "        expect_eq(i64(c_apply_bin(lam, i32(6), i32(8))), 68)\n"
        '        let ncb = extern_fn_null(extern "C" fn(i32, i32) -> i32)\n'
        "        expect(extern_fn_is_null(ncb))\n"
        "        expect_eq(i64(c_apply_bin(ncb, i32(1), i32(2))), -777)\n"
        "        let triple = c_get_triple_fn()\n"
        "        expect(not extern_fn_is_null(triple))\n"
        "        expect_eq(i64(triple(i32(14))), 42)\n"
        '        let null_un = extern_fn_null(extern "C" fn(i32) -> i32)\n'
        "        let trapped = isolate {\n"
        "            yield i64(null_un(i32(5)))\n"
        "        }\n"
        "        let trap_code = match trapped {\n"
        "            ok(_) => { yield 0 }\n"
        "            err(c) => { yield c }\n"
        "        }\n"
        "        expect_eq(trap_code, 93)\n"
        "        let outer = isolate {\n"
        "            yield i64(c_invoke_read(inner_iso_cb, i32(99), i32(0)))\n"
        "        }\n"
        "        let got_inner = match outer {\n"
        "            ok(v) => { yield v }\n"
        "            err(_) => { yield 999 }\n"
        "        }\n"
        "        expect_eq(got_inner, -42)\n"
        "    }\n"
        "    return ok(())\n"
        "}\n"
    )

    (cb_dir / "barrier_panic.rain").write_text(
        "module BarrierPanic\n\n"
        "extern fn c_invoke_read(\n"
        '    cb: extern "C" fn(read i32) -> i32,\n'
        "    v: i32,\n"
        "    pass_null: i32\n"
        ") -> i32 with Ffi\n\n"
        "fn uncaught_cb(p: read i32) -> i32 with Panic {\n"
        "    if p > 0 { panic(77) }\n"
        "    return p\n"
        "}\n\n"
        "fn main() -> Int {\n"
        "    handle Ffi with AuditedFfi {\n"
        "        let r = isolate {\n"
        "            yield i64(c_invoke_read(uncaught_cb, i32(5), i32(0)))\n"
        "        }\n"
        "        if not is_ok(r) { return 0 }\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )

    (cb_dir / "barrier_null_arg.rain").write_text(
        "module BarrierNullArg\n\n"
        "extern fn c_invoke_read(\n"
        '    cb: extern "C" fn(read i32) -> i32,\n'
        "    v: i32,\n"
        "    pass_null: i32\n"
        ") -> i32 with Ffi\n\n"
        "fn read_cb(p: read i32) -> i32 { return p }\n\n"
        "fn main() -> Int {\n"
        "    handle Ffi with AuditedFfi {\n"
        "        let r = isolate {\n"
        "            yield i64(c_invoke_read(read_cb, i32(5), i32(1)))\n"
        "        }\n"
        "        if not is_ok(r) { return 0 }\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )

    (cb_dir / "rain.ffi.json").write_text(
        json.dumps(
            {
                "libraries": [
                    {
                        "name": "cb_shim",
                        "source": "cb_shim.c",
                        "sha256": "0" * 64,
                        "symbols": [
                            "c_get_triple_fn",
                            "c_sort4_and_pack",
                            "c_apply_bin",
                            "c_invoke_read",
                        ],
                    }
                ]
            },
            indent=2,
        )
        + "\n"
    )

    assert run_rain(env, cb_dir, "ffi", "pin").returncode == 0
    ok_res = run_rain(env, cb_dir, "test", "--sanitize", cb_dir / "ok_app.rain")
    assert ok_res.returncode == 0, (ok_res.stdout, ok_res.stderr)

    b_panic = run_rain(env, cb_dir, "run", "--sanitize", cb_dir / "barrier_panic.rain")
    assert b_panic.returncode != 0, "uncaught panic crossed foreign frame instead of aborting!"
    assert "RAIN_PANIC: code=77" in b_panic.stderr, b_panic.stderr

    b_null = run_rain(env, cb_dir, "run", "--sanitize", cb_dir / "barrier_null_arg.rain")
    assert b_null.returncode != 0, "NULL read param trap crossed foreign frame instead of aborting!"
    assert "RAIN_PANIC: code=93" in b_null.stderr, b_null.stderr


def test_foreign_entry_caps_fp_and_pthreads(
    td: pathlib.Path, env: dict, cache_dir: pathlib.Path
) -> None:
    fe_dir = td / "foreign_entry"
    fe_dir.mkdir(parents=True)

    (fe_dir / "fe_shim.c").write_text(
        "#include <fenv.h>\n"
        "#include <pthread.h>\n"
        "#include <stdint.h>\n"
        "#include <string.h>\n"
        "typedef double (*FpCb)(double, const double *, float *);\n"
        "typedef int64_t (*ThreadCb)(int32_t);\n"
        "static uint64_t f64_bits(double v) {\n"
        "    uint64_t b = 0;\n"
        "    memcpy(&b, &v, sizeof(b));\n"
        "    return b;\n"
        "}\n"
        "static double bits_f64(uint64_t b) {\n"
        "    double v = 0.0;\n"
        "    memcpy(&v, &b, sizeof(v));\n"
        "    return v;\n"
        "}\n"
        "static uint32_t f32_bits_c(float v) {\n"
        "    uint32_t b = 0;\n"
        "    memcpy(&b, &v, sizeof(b));\n"
        "    return b;\n"
        "}\n"
        "static float bits_f32_c(uint32_t b) {\n"
        "    float v = 0.0f;\n"
        "    memcpy(&v, &b, sizeof(v));\n"
        "    return v;\n"
        "}\n"
        "int64_t c_verify_fp_guard(FpCb cb) {\n"
        "#if defined(__x86_64__) || defined(_M_X64)\n"
        "    uint32_t orig_mx = 0;\n"
        "    __asm__ volatile(\"stmxcsr %0\" : \"=m\"(orig_mx));\n"
        "    uint32_t dirty_mx = (orig_mx & ~0x6000u) | 0x6000u | 0x8040u;\n"
        "    __asm__ volatile(\"ldmxcsr %0\" : : \"m\"(dirty_mx));\n"
        "#elif defined(__aarch64__)\n"
        "    uint64_t orig_fpcr = 0;\n"
        "    __asm__ volatile(\"mrs %0, fpcr\" : \"=r\"(orig_fpcr));\n"
        "    uint64_t dirty_fpcr = (orig_fpcr & ~(3ULL << 22)) | (3ULL << 22) | (1ULL << 24);\n"
        "    __asm__ volatile(\"msr fpcr, %0\" : : \"r\"(dirty_fpcr));\n"
        "#else\n"
        "    int orig_rd = fegetround();\n"
        "    fesetround(FE_TOWARDZERO);\n"
        "#endif\n"
        "    double snan_take = bits_f64(0x7ff0000000000001ULL);\n"
        "    double snan_read = bits_f64(0xfff0000000000007ULL);\n"
        "    float snan_io = bits_f32_c(0x7f800013u);\n"
        "    double ret = cb(snan_take, &snan_read, &snan_io);\n"
        "    int ok = 1;\n"
        "#if defined(__x86_64__) || defined(_M_X64)\n"
        "    uint32_t after_mx = 0;\n"
        "    __asm__ volatile(\"stmxcsr %0\" : \"=m\"(after_mx));\n"
        "    if ((after_mx & 0xFFE0u) != (dirty_mx & 0xFFE0u)) ok = 0;\n"
        "    __asm__ volatile(\"ldmxcsr %0\" : : \"m\"(orig_mx));\n"
        "#elif defined(__aarch64__)\n"
        "    uint64_t after_fpcr = 0;\n"
        "    __asm__ volatile(\"mrs %0, fpcr\" : \"=r\"(after_fpcr));\n"
        "    if ((after_fpcr & ((3ULL << 22) | (1ULL << 24))) !=\n"
        "        (dirty_fpcr & ((3ULL << 22) | (1ULL << 24)))) ok = 0;\n"
        "    __asm__ volatile(\"msr fpcr, %0\" : : \"r\"(orig_fpcr));\n"
        "#else\n"
        "    if (fegetround() != FE_TOWARDZERO) ok = 0;\n"
        "    fesetround(orig_rd);\n"
        "#endif\n"
        "    if (f64_bits(ret) != 0x7ff8000000000000ULL) ok = 0;\n"
        "    if (f32_bits_c(snan_io) != 0x7fc00000u) ok = 0;\n"
        "    return ok ? 1LL : 0LL;\n"
        "}\n"
        "typedef struct { ThreadCb cb; int32_t tid; int64_t sum; } WorkerArg;\n"
        "static void *c_worker_main(void *raw) {\n"
        "    WorkerArg *w = (WorkerArg *)raw;\n"
        "    int64_t acc = 0;\n"
        "    for (int32_t i = 0; i < 250; i++) {\n"
        "        acc += w->cb(w->tid * 1000 + i);\n"
        "    }\n"
        "    w->sum = acc;\n"
        "    return NULL;\n"
        "}\n"
        "int64_t c_run_foreign_pthreads(ThreadCb cb) {\n"
        "    pthread_t th[4];\n"
        "    WorkerArg args[4];\n"
        "    for (int i = 0; i < 4; i++) {\n"
        "        args[i].cb = cb;\n"
        "        args[i].tid = i;\n"
        "        args[i].sum = 0;\n"
        "        if (pthread_create(&th[i], NULL, c_worker_main, &args[i]) != 0) return -1;\n"
        "    }\n"
        "    int64_t total = 0;\n"
        "    for (int i = 0; i < 4; i++) {\n"
        "        pthread_join(th[i], NULL);\n"
        "        total += args[i].sum;\n"
        "    }\n"
        "    return total;\n"
        "}\n"
    )

    (fe_dir / "fe_app.rain").write_text(
        "module FeApp\n\n"
        'extern fn c_verify_fp_guard(cb: extern "C" fn(f64, read f64, inout f32) -> f64) -> i64 with Ffi\n'
        'extern fn c_run_foreign_pthreads(cb: extern "C" fn(i32) -> i64) -> i64 with Ffi\n\n'
        "fn fp_check_cb(a: f64, b: read f64, io_f: inout f32) -> f64 {\n"
        "    if float_to_bits(a) != 0x7ff8000000000000 { return 0.0 }\n"
        "    if float_to_bits(b) != 0x7ff8000000000000 { return 1.0 }\n"
        "    if f32_to_bits(io_f) != u32(0x7fc00000) { return 2.0 }\n"
        "    let two = float_from_bits(0x4000000000000000)\n"
        "    let three = float_from_bits(0x4008000000000000)\n"
        "    let ratio = two / three\n"
        "    if float_to_bits(ratio) != 0x3fe5555555555555 { return 3.0 }\n"
        "    let dmin = float_from_bits(0x0010000000000000)\n"
        "    let sub = dmin * 0.5\n"
        "    if float_to_bits(sub) != 0x0008000000000000 { return 4.0 }\n"
        "    io_f = f32_from_bits(u32(0x7f800099))\n"
        "    return float_from_bits(0x7ff0000000000042)\n"
        "}\n\n"
        "fn mk_owned_list(seed: Int) -> List(Int) with Panic {\n"
        "    var xs = match list_new(Int, 2) {\n"
        "        ok(l) => { yield l }\n"
        "        err(_) => { panic(98) }\n"
        "    }\n"
        "    match list_push(inout xs, seed) {\n"
        "        ok(_) => {}\n"
        "        err(_) => { panic(98) }\n"
        "    }\n"
        "    return xs\n"
        "}\n\n"
        "fn deep_unwind(d: i32) -> i64 with Panic {\n"
        "    var l0 = mk_owned_list(1)\n"
        "    var l1 = mk_owned_list(2)\n"
        "    var l2 = mk_owned_list(3)\n"
        "    var l3 = mk_owned_list(4)\n"
        "    var l4 = mk_owned_list(5)\n"
        "    var l5 = mk_owned_list(6)\n"
        "    var l6 = mk_owned_list(7)\n"
        "    var l7 = mk_owned_list(8)\n"
        "    if d <= 0 {\n"
        "        panic(19)\n"
        "    }\n"
        "    let acc = list_len(read l0) +% list_len(read l1) +% list_len(read l2) +%\n"
        "              list_len(read l3) +% list_len(read l4) +% list_len(read l5) +%\n"
        "              list_len(read l6) +% list_len(read l7)\n"
        "    return acc +% deep_unwind(d -% 1)\n"
        "}\n\n"
        "fn run_map_round(tag: i32) -> Result(Int, Int) {\n"
        "    var mp = try map_new(Bytes, Int, 8)\n"
        "    _ = try map_put(inout mp, \"k\", i64(tag))\n"
        "    let v = try map_get(read mp, \"k\")\n"
        "    if v == i64(tag) { return ok(1) }\n"
        "    return ok(0)\n"
        "}\n\n"
        "fn foreign_thread_cb(tag: i32) -> i64 {\n"
        "    if tag == 0 or tag == 1000 or tag == 2000 or tag == 3000 {\n"
        "        let r = isolate {\n"
        "            yield deep_unwind(i32(70))\n"
        "        }\n"
        "        return match r {\n"
        "            ok(_) => { yield -9999 }\n"
        "            err(c) => { yield c }\n"
        "        }\n"
        "    }\n"
        "    return match run_map_round(tag) {\n"
        "        ok(v) => { yield v }\n"
        "        err(_) => { yield -1 }\n"
        "    }\n"
        "}\n\n"
        "fn main() -> Int {\n"
        "    handle Files with OsFiles {\n"
        "        handle Env with OsEnv {\n"
        "            handle Stdio with OsStdio {\n"
        "                handle Ffi with AuditedFfi {\n"
        "                    let fp_ok = c_verify_fp_guard(fp_check_cb)\n"
        "                    if fp_ok != 1 { return 10 }\n"
        "                    let total = c_run_foreign_pthreads(foreign_thread_cb)\n"
        "                    if total != 1072 { return 20 }\n"
        "                    print_int(total)\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )

    (fe_dir / "rain.ffi.json").write_text(
        json.dumps(
            {
                "system_libs": ["pthread"],
                "libraries": [
                    {
                        "name": "fe_shim",
                        "source": "fe_shim.c",
                        "sha256": "0" * 64,
                        "symbols": ["c_verify_fp_guard", "c_run_foreign_pthreads"],
                    }
                ],
            },
            indent=2,
        )
        + "\n"
    )

    assert run_rain(env, fe_dir, "ffi", "pin").returncode == 0
    asan_res = run_rain(env, fe_dir, "run", "--sanitize", fe_dir / "fe_app.rain")
    assert asan_res.returncode == 0 and asan_res.stdout.strip() == "1072", (
        asan_res.returncode,
        asan_res.stdout,
        asan_res.stderr,
    )

    cc = rain_cli.find_cc()
    rainc = rain_cli.ensure_rainc(cache_dir, sanitize=False)
    emitted_c = fe_dir / "fe_emitted.c"
    eres = subprocess.run(
        [str(rainc), "emit-c", "--mode", "bin", str(fe_dir / "fe_app.rain"), "-o", str(emitted_c)],
        text=True,
        capture_output=True,
    )
    assert eres.returncode == 0, eres.stderr
    c_text = emitted_c.read_text(encoding="utf-8")
    assert "Rain_ForeignEntryGuard _fg = rain_foreign_enter();" in c_text
    assert "rain_foreign_exit(&_fg);" in c_text

    inc_flags, tsan_rt = rain_cli.runtime_compile_args(cache_dir, tsan=True)
    tsan_bin = fe_dir / "fe_tsan_bin"
    cres = subprocess.run(
        [
            cc,
            "-std=c17",
            "-ffp-contract=off",
            "-O1",
            "-fsanitize=thread",
            "-pthread",
            *inc_flags,
            str(emitted_c),
            str(fe_dir / "fe_shim.c"),
            str(tsan_rt),
            "-o",
            str(tsan_bin),
            "-lm",
        ],
        text=True,
        capture_output=True,
    )
    assert cres.returncode == 0, cres.stderr
    tsan_run = subprocess.run([str(tsan_bin)], text=True, capture_output=True, timeout=120)
    assert tsan_run.returncode == 0 and tsan_run.stdout.strip() == "1072", (
        tsan_run.returncode,
        tsan_run.stdout,
        tsan_run.stderr,
    )

    cap_test_c = fe_dir / "cap_guard_unit.c"
    cap_test_c.write_text(
        '#include "rain_rt.h"\n'
        "#include <assert.h>\n"
        "int main(void) {\n"
        "    Rain_SignalFrame dummy_sig = {0};\n"
        "    Rain_FiberLocals dummy_fib = {0};\n"
        "    g_rain_fiber_locals = &dummy_fib;\n"
        "    g_rain_thread_unwind.isolate_top = 3u;\n"
        "    g_rain_thread_unwind.foreign_floor = 0u;\n"
        "    g_rain_thread_caps = (Rain_CapCtx){\n"
        "        .net_h = RAIN_CAP_OS,\n"
        "        .files_h = RAIN_CAP_OS,\n"
        "        .clock_h = RAIN_CAP_OS,\n"
        "        .env_h = RAIN_CAP_OS,\n"
        "        .stdio_h = RAIN_CAP_OS,\n"
        "        .entropy_h = RAIN_CAP_OS,\n"
        "        .process_h = RAIN_CAP_OS,\n"
        "        .signal_h = RAIN_CAP_OS,\n"
        "        .sig_frame = &dummy_sig,\n"
        "    };\n"
        "    Rain_ForeignEntryGuard fg = rain_foreign_enter();\n"
        "    assert(g_rain_fiber_locals == NULL);\n"
        "    assert(g_rain_thread_unwind.foreign_floor == 3u);\n"
        "    assert(g_rain_thread_caps.net_h == RAIN_CAP_NONE);\n"
        "    assert(g_rain_thread_caps.files_h == RAIN_CAP_NONE);\n"
        "    assert(g_rain_thread_caps.clock_h == RAIN_CAP_NONE);\n"
        "    assert(g_rain_thread_caps.env_h == RAIN_CAP_NONE);\n"
        "    assert(g_rain_thread_caps.stdio_h == RAIN_CAP_NONE);\n"
        "    assert(g_rain_thread_caps.entropy_h == RAIN_CAP_NONE);\n"
        "    assert(g_rain_thread_caps.process_h == RAIN_CAP_NONE);\n"
        "    assert(g_rain_thread_caps.signal_h == RAIN_CAP_NONE);\n"
        "    assert(g_rain_thread_caps.sig_frame == NULL);\n"
        "    rain_foreign_exit(&fg);\n"
        "    assert(g_rain_fiber_locals == &dummy_fib);\n"
        "    assert(g_rain_thread_unwind.foreign_floor == 0u);\n"
        "    assert(g_rain_thread_caps.files_h == RAIN_CAP_OS);\n"
        "    assert(g_rain_thread_caps.env_h == RAIN_CAP_OS);\n"
        "    assert(g_rain_thread_caps.sig_frame == &dummy_sig);\n"
        "    g_rain_fiber_locals = NULL;\n"
        "    g_rain_thread_unwind.isolate_top = 0u;\n"
        "    return 0;\n"
        "}\n"
    )
    _, san_rt = rain_cli.runtime_compile_args(cache_dir, sanitize=True)
    cap_bin = fe_dir / "cap_guard_unit"
    cap_cc = subprocess.run(
        [
            cc,
            "-std=c17",
            "-fsanitize=address,undefined",
            "-pthread",
            *inc_flags,
            str(cap_test_c),
            str(san_rt),
            "-o",
            str(cap_bin),
            "-lm",
        ],
        text=True,
        capture_output=True,
    )
    assert cap_cc.returncode == 0, cap_cc.stderr
    assert subprocess.run([str(cap_bin)], env=env).returncode == 0


def build_synthetic_macho64_with_objc_load() -> bytes:
    sec_text = (
        b"__text".ljust(16, b"\x00")
        + b"__TEXT".ljust(16, b"\x00")
        + struct.pack("<QQIIIIIIII", 0, 4, 296, 2, 0, 0, 0x80000400, 0, 0, 0)
    )
    sec_load = (
        b"__objc_nlclslist"
        + b"__DATA".ljust(16, b"\x00")
        + struct.pack("<QQIIIIIIII", 4, 8, 300, 3, 0, 0, 0x00000000, 0, 0, 0)
    )
    seg_cmdsize = 72 + 80 * 2
    seg_cmd = (
        struct.pack("<II", 0x19, seg_cmdsize)
        + b"".ljust(16, b"\x00")
        + struct.pack("<QQQQiiII", 0, 12, 296, 12, 7, 7, 2, 0)
        + sec_text
        + sec_load
    )
    strtab = b"\x00_c_exported\x00_c_unlisted_helper\x00"
    symoff = 32 + seg_cmdsize + 24 + 12
    stroff = symoff + 32
    sym_cmd = struct.pack("<IIIIII", 0x02, 24, symoff, 2, stroff, len(strtab))
    hdr = struct.pack("<IIIIIIII", 0xFEEDFACF, 0x0100000C, 0, 1, 2, seg_cmdsize + 24, 0, 0)
    body = b"\xC0\x03\x5F\xD6" + (b"\x01" * 8)
    sym0 = struct.pack("<IBBHQ", 1, 0x0F, 1, 0, 0)
    sym1 = struct.pack("<IBBHQ", 13, 0x0F, 1, 0, 0)
    return hdr + seg_cmd + sym_cmd + body + sym0 + sym1 + strtab


def test_manifests_native_init_macho_and_platforms(td: pathlib.Path, env: dict) -> None:
    macho_bytes = build_synthetic_macho64_with_objc_load()
    macho_dir = td / "macho_probe"
    macho_dir.mkdir()
    ar_name = b"objc.o/".ljust(16, b" ")
    ar_hdr = (
        ar_name
        + b"0".ljust(12, b" ")
        + b"0".ljust(6, b" ")
        + b"0".ljust(6, b" ")
        + b"100644".ljust(8, b" ")
        + str(len(macho_bytes)).encode("ascii").ljust(10, b" ")
        + b"`\n"
    )
    ar_bytes = b"!<arch>\n" + ar_hdr + macho_bytes + (b"\n" if len(macho_bytes) % 2 else b"")
    (macho_dir / "libobjc.a").write_bytes(ar_bytes)
    (macho_dir / "probe.rain").write_text(
        "module MachOProbe\n"
        "extern fn c_exported() -> Int with Ffi\n"
        "fn main() -> Int { handle Ffi with AuditedFfi { return c_exported() } }\n"
    )
    m_spec = {
        "libraries": [
            {
                "name": "objc_shim",
                "profile": "strict",
                "archive": "libobjc.a",
                "sha256": hashlib.sha256(ar_bytes).hexdigest(),
                "symbols": ["c_exported"],
            }
        ]
    }
    (macho_dir / "rain.ffi.json").write_text(json.dumps(m_spec, indent=2) + "\n")
    r_m_strict = run_rain(env, macho_dir, "build", macho_dir / "probe.rain")
    assert r_m_strict.returncode != 0 and (
        "__objc_nlclslist" in r_m_strict.stderr or "forbidden" in r_m_strict.stderr
    ), f"strict profile failed to reject Mach-O __objc_nlclslist (+load): {r_m_strict.stderr}"
    m_spec["libraries"][0]["profile"] = "native_init"
    (macho_dir / "rain.ffi.json").write_text(json.dumps(m_spec, indent=2) + "\n")
    r_m_init = run_rain(env, macho_dir, "build", macho_dir / "probe.rain")
    assert "__objc_nlclslist" not in r_m_init.stderr, r_m_init.stderr

    root_app = td / "root_init_app"
    (root_app / "src").mkdir(parents=True)
    (root_app / "rain.toml").write_text('[package]\nname = "root_init_app"\nsrc_dir = "src"\n')
    (root_app / "ctor_shim.c").write_text(
        "#include <stdint.h>\n"
        "static int64_t g_ctor_state = 10;\n"
        "int64_t c_internal_unlisted_helper(int64_t x) { return x + 32; }\n"
        "__attribute__((constructor)) static void init_ctor_lib(void) {\n"
        "    g_ctor_state = c_internal_unlisted_helper(g_ctor_state);\n"
        "}\n"
        "int64_t c_get_ctor_state(void) { return g_ctor_state; }\n"
    )
    (root_app / "src" / "main.rain").write_text(
        "module Main\n\n"
        "extern fn c_get_ctor_state() -> Int with Ffi\n\n"
        "fn main() -> Int {\n"
        "    handle Ffi with AuditedFfi {\n"
        "        print_int(c_get_ctor_state())\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )

    strict_manifest = {
        "libraries": [
            {
                "name": "ctor_shim",
                "profile": "strict",
                "source": "ctor_shim.c",
                "sha256": "0" * 64,
                "symbols": ["c_get_ctor_state"],
            }
        ]
    }
    (root_app / "rain.ffi.json").write_text(json.dumps(strict_manifest, indent=2) + "\n")
    assert run_rain(env, root_app, "ffi", "pin").returncode == 0
    strict_run = run_rain(env, root_app, "run", root_app / "src" / "main.rain")
    assert strict_run.returncode != 0
    assert "constructor" in strict_run.stderr or "unlisted symbol" in strict_run.stderr

    strict_manifest["libraries"][0]["profile"] = "native_init"
    (root_app / "rain.ffi.json").write_text(json.dumps(strict_manifest, indent=2) + "\n")
    assert run_rain(env, root_app, "ffi", "pin").returncode == 0
    init_run = run_rain(env, root_app, "run", "--sanitize", root_app / "src" / "main.rain")
    assert init_run.returncode == 0 and init_run.stdout.strip() == "42", (
        init_run.stdout,
        init_run.stderr,
    )

    aud_json = run_rain(env, root_app, "audit", "--json", root_app / "src" / "main.rain")
    assert aud_json.returncode == 0, aud_json.stderr
    receipt = json.loads(aud_json.stdout)
    assert receipt["ok"] is True
    assert len(receipt["ffi"]["native_init_libraries"]) == 1
    assert receipt["ffi"]["native_init_libraries"][0]["library"] == "ctor_shim"
    assert any("pre-main native_init constructors" in item for item in receipt["tcb"])

    aud_txt = run_rain(env, root_app, "audit", root_app / "src" / "main.rain")
    assert aud_txt.returncode == 0
    assert "WARNING" in aud_txt.stdout and "native_init" in aud_txt.stdout

    dep_app = td / "dep_guard_app"
    vend_dep = dep_app / "vendor" / "subdep"
    (dep_app / "src").mkdir(parents=True)
    (vend_dep / "src").mkdir(parents=True)
    (vend_dep / "rain.toml").write_text('[package]\nname = "subdep"\nsrc_dir = "src"\n')
    (vend_dep / "dep_shim.c").write_text(
        "#include <stdint.h>\nint64_t dep_val(void) { return 7; }\n"
    )
    (vend_dep / "src" / "subdep.rain").write_text(
        "module Subdep\n"
        "extern fn dep_val() -> Int with Ffi\n"
        "pub fn get() -> Int with Ffi { return dep_val() }\n"
    )
    (vend_dep / "rain.ffi.json").write_text(
        json.dumps(
            {
                "libraries": [
                    {
                        "name": "dep_shim",
                        "profile": "native_init",
                        "source": "dep_shim.c",
                        "sha256": "0" * 64,
                        "symbols": ["dep_val"],
                    }
                ]
            },
            indent=2,
        )
        + "\n"
    )
    assert run_rain(env, vend_dep, "ffi", "pin").returncode == 0
    (dep_app / "rain.toml").write_text(
        '[package]\nname = "dep_guard_app"\nsrc_dir = "src"\n\n'
        '[dependencies]\nsubdep = { path = "vendor/subdep" }\n'
    )
    (dep_app / "src" / "main.rain").write_text(
        "module Main\n"
        "import subdep.Subdep\n"
        "fn main() -> Int {\n"
        "    handle Ffi with AuditedFfi { _ = Subdep.get() }\n"
        "    return 0\n"
        "}\n"
    )
    assert run_rain(env, dep_app, "lock").returncode == 0
    dep_build = run_rain(env, dep_app, "run", dep_app / "src" / "main.rain")
    assert dep_build.returncode != 0
    assert "forbidden in dependency manifests" in dep_build.stderr, dep_build.stderr

    dep_audit = run_rain(env, dep_app, "audit", "--json", dep_app / "src" / "main.rain")
    assert dep_audit.returncode != 0
    dep_rec = json.loads(dep_audit.stdout)
    assert dep_rec["ok"] is False
    assert any("native_init" in e for e in dep_rec["errors"]), dep_rec["errors"]

    objc_pkg = td / "objc_pkg"
    (objc_pkg / "src").mkdir(parents=True)
    (objc_pkg / "rain.toml").write_text('[package]\nname = "objc_pkg"\nsrc_dir = "src"\n')
    (objc_pkg / "mac_shim.m").write_text(
        "#include <CoreFoundation/CoreFoundation.h>\n"
        "#include <stdint.h>\n"
        "int64_t mac_cf_len(void) {\n"
        "    CFStringRef s = CFSTR(\"rain\");\n"
        "    return (int64_t)CFStringGetLength(s);\n"
        "}\n"
    )
    (objc_pkg / "src" / "app.rain").write_text(
        "module App\n"
        "extern fn mac_cf_len() -> Int with Ffi\n"
        "fn main() -> Int {\n"
        "    handle Ffi with AuditedFfi { print_int(mac_cf_len()) }\n"
        "    return 0\n"
        "}\n"
    )
    (objc_pkg / "rain.ffi.json").write_text(
        json.dumps(
            {
                "frameworks": ["CoreFoundation"],
                "libraries": [
                    {
                        "name": "mac_shim",
                        "source": "mac_shim.m",
                        "sha256": "0" * 64,
                        "symbols": ["mac_cf_len"],
                    }
                ],
            },
            indent=2,
        )
        + "\n"
    )
    assert run_rain(env, objc_pkg, "ffi", "pin").returncode == 0
    lock_wrap = td / "objc_lock_wrap"
    (lock_wrap / "src").mkdir(parents=True)
    (lock_wrap / "rain.toml").write_text(
        '[package]\nname = "objc_lock_wrap"\nsrc_dir = "src"\n\n'
        '[dependencies]\nobjc_pkg = { path = "../objc_pkg" }\n'
    )
    (lock_wrap / "src" / "main.rain").write_text("module Main\nfn main() -> Int { return 0 }\n")
    assert run_rain(env, lock_wrap, "lock").returncode == 0
    h1 = (lock_wrap / "rain.lock").read_text()
    (objc_pkg / "mac_shim.m").write_text(
        "#include <CoreFoundation/CoreFoundation.h>\n"
        "#include <stdint.h>\n"
        "int64_t mac_cf_len(void) {\n"
        "    CFStringRef s = CFSTR(\"rain2a\");\n"
        "    return (int64_t)CFStringGetLength(s);\n"
        "}\n"
    )
    assert run_rain(env, lock_wrap, "lock").returncode == 0
    h2 = (lock_wrap / "rain.lock").read_text()
    assert h1 != h2, "rain lock must track .m Objective-C build inputs"
    assert run_rain(env, objc_pkg, "ffi", "pin").returncode == 0

    mac_aud = run_rain(env, objc_pkg, "audit", "--json", objc_pkg / "src" / "app.rain")
    assert mac_aud.returncode == 0, mac_aud.stderr
    mac_rec = json.loads(mac_aud.stdout)
    assert mac_rec["ffi"]["frameworks"] == ["CoreFoundation"]
    assert any("CoreFoundation" in item for item in mac_rec["tcb"])

    mac_run = run_rain(env, objc_pkg, "run", objc_pkg / "src" / "app.rain")
    if sys.platform == "darwin":
        assert mac_run.returncode == 0 and mac_run.stdout.strip() == "6", (
            mac_run.stdout,
            mac_run.stderr,
        )
    else:
        assert mac_run.returncode != 0
        assert "only supported on macOS (darwin)" in mac_run.stderr, mac_run.stderr
        (objc_pkg / "c_shim.c").write_text(
            "#include <stdint.h>\nint64_t mac_cf_len(void) { return 6; }\n"
        )
        (objc_pkg / "rain.ffi.json").write_text(
            json.dumps(
                {
                    "frameworks": ["CoreFoundation"],
                    "libraries": [
                        {
                            "name": "c_shim",
                            "source": "c_shim.c",
                            "sha256": "0" * 64,
                            "symbols": ["mac_cf_len"],
                        }
                    ],
                },
                indent=2,
            )
            + "\n"
        )
        assert run_rain(env, objc_pkg, "ffi", "pin").returncode == 0
        fw_run = run_rain(env, objc_pkg, "run", objc_pkg / "src" / "app.rain")
        assert fw_run.returncode != 0
        assert "only supported on macOS (darwin)" in fw_run.stderr, fw_run.stderr


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="rain-pr26-phase2a-") as tmp:
        td = pathlib.Path(tmp)
        cache_dir = td / "cache"
        env = make_env(cache_dir)
        rain_cli.ensure_rainc(cache_dir, sanitize=False)
        test_c_abi_structs_scalars_and_ptrs(td, env)
        test_negative_diagnostics(td, env)
        test_callbacks_null_traps_and_barrier(td, env)
        test_foreign_entry_caps_fp_and_pthreads(td, env, cache_dir)
        test_manifests_native_init_macho_and_platforms(td, env)
        shutil.rmtree(cache_dir, ignore_errors=True)
    print("PASS [pr26_phase2a_generalized_ffi] all Phase 2A FFI checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
