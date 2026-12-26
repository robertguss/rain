import hashlib
import json
import os
import pathlib
import shutil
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
SHLIB_EXT = ".dylib" if sys.platform == "darwin" else ".so"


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


def find_cxx(cc: str) -> str:
    cand = cc + "++"
    if pathlib.Path(cand).is_file() or shutil.which(cand):
        return cand
    return shutil.which("clang++") or shutil.which("c++") or "clang++"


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


def defined_global_symbols(lib_path: pathlib.Path, shared: bool) -> set[str]:
    if sys.platform == "darwin":
        cmd = ["nm", "-gU", str(lib_path)]
    elif shared:
        cmd = ["nm", "-D", "--defined-only", str(lib_path)]
    else:
        cmd = ["nm", "-g", "--defined-only", str(lib_path)]
    res = subprocess.run(cmd, text=True, capture_output=True, check=True)
    syms: set[str] = set()
    for line in res.stdout.splitlines():
        parts = line.split()
        if len(parts) >= 2 and len(parts[-2]) == 1 and parts[-2].isupper():
            sym = parts[-1].split("@")[0]
            if sys.platform == "darwin" and sym.startswith("_"):
                sym = sym[1:]
            syms.add(sym)
    return syms


def write_embed_package(pkg: pathlib.Path, env: dict) -> None:
    (pkg / "src").mkdir(parents=True)
    (pkg / "rain.toml").write_text(
        '[package]\nname = "embed_pkg"\nversion = "0.1.0"\nsrc_dir = "src"\n',
        encoding="utf-8",
    )
    (pkg / "helper_shim.c").write_text(
        "#include <stdint.h>\n"
        "#include <stdlib.h>\n"
        "typedef struct { int64_t acc; int32_t tag; } C_Box;\n"
        "void *c_box_new(int64_t init_acc, int32_t tag) {\n"
        "    C_Box *b = (C_Box *)malloc(sizeof(C_Box));\n"
        "    if (b != NULL) { b->acc = init_acc; b->tag = tag; }\n"
        "    return b;\n"
        "}\n"
        "int64_t c_box_add(void *p, int64_t delta) {\n"
        "    C_Box *b = (C_Box *)p;\n"
        "    b->acc += delta;\n"
        "    return b->acc + (int64_t)b->tag;\n"
        "}\n"
        "void c_box_free(void *p) {\n"
        "    free(p);\n"
        "}\n",
        encoding="utf-8",
    )
    (pkg / "rain.ffi.json").write_text(
        json.dumps(
            {
                "libraries": [
                    {
                        "name": "helper_shim",
                        "source": "helper_shim.c",
                        "sha256": "0" * 64,
                        "symbols": ["c_box_new", "c_box_add", "c_box_free"],
                    }
                ]
            },
            indent=2,
        )
        + "\n",
        encoding="utf-8",
    )
    pin = run_rain(env, pkg, "ffi", "pin")
    assert pin.returncode == 0, pin.stderr

    (pkg / "src" / "types.rain").write_text(
        "module Types\n\n"
        "pub extern struct BoxTag {}\n\n"
        "derive(Eq, Clone)\n"
        "pub extern struct MatRow {\n"
        "    vals: [f32; 4],\n"
        "    tag: u16,\n"
        "    ok_flag: Bool,\n"
        "}\n\n"
        "pub extern struct Hex64 {\n"
        "    bytes: [u8; 64],\n"
        "}\n\n"
        "pub fn scale_sum(row: read MatRow, factor: f32) -> f32 {\n"
        "    return (row.vals[0] + row.vals[1] + row.vals[2] + row.vals[3]) * factor\n"
        "}\n",
        encoding="utf-8",
    )

    (pkg / "src" / "lib.rain").write_text(
        "module EmbedLib\n"
        "import Types\n"
        "import std.Crypto\n"
        "import std.Json\n\n"
        "extern fn c_box_new(init_acc: i64, tag: i32) -> ExternPtr(BoxTag) with Ffi\n"
        "extern fn c_box_add(p: ExternPtr(BoxTag), delta: i64) -> i64 with Ffi\n"
        "extern fn c_box_free(p: ExternPtr(BoxTag)) -> Unit with Ffi\n\n"
        "fn must_bytes_list() -> List(Bytes) with Panic {\n"
        "    match list_new(Bytes, 4) {\n"
        "        ok(xs) => { return xs }\n"
        "        err(_) => { panic(99) }\n"
        "    }\n"
        "}\n\n"
        "fn deep_unwind(depth: Int) -> Int with Panic {\n"
        "    var a = must_bytes_list()\n"
        "    var b = must_bytes_list()\n"
        "    var c = must_bytes_list()\n"
        "    var d = must_bytes_list()\n"
        "    var e = must_bytes_list()\n"
        "    var f = must_bytes_list()\n"
        "    var g = must_bytes_list()\n"
        "    var h = must_bytes_list()\n"
        "    _ = list_push(inout a, \"deep_frame_heap_allocation_payload_A_012345\")\n"
        "    _ = list_push(inout b, \"deep_frame_heap_allocation_payload_B_012345\")\n"
        "    _ = list_push(inout c, \"deep_frame_heap_allocation_payload_C_012345\")\n"
        "    _ = list_push(inout d, \"deep_frame_heap_allocation_payload_D_012345\")\n"
        "    _ = list_push(inout e, \"deep_frame_heap_allocation_payload_E_012345\")\n"
        "    _ = list_push(inout f, \"deep_frame_heap_allocation_payload_F_012345\")\n"
        "    _ = list_push(inout g, \"deep_frame_heap_allocation_payload_G_012345\")\n"
        "    _ = list_push(inout h, \"deep_frame_heap_allocation_payload_H_012345\")\n"
        "    let keep = list_len(read a) +% list_len(read b) +% list_len(read c) +%\n"
        "               list_len(read d) +% list_len(read e) +% list_len(read f) +%\n"
        "               list_len(read g) +% list_len(read h)\n"
        "    if depth <= 0 {\n"
        "        panic(77)\n"
        "    }\n"
        "    return keep +% deep_unwind(depth -% 1)\n"
        "}\n\n"
        "export fn embed_ping_void(slot: inout i64, delta: i32) -> Unit {\n"
        "    slot = slot +% i64(delta)\n"
        "}\n\n"
        "export fn embed_mix_scalars(\n"
        "    a: u8,\n"
        "    b: u16,\n"
        "    c: u32,\n"
        "    d: u64,\n"
        "    e: i8,\n"
        "    f: i16,\n"
        "    g: i32,\n"
        "    h: f32,\n"
        "    flag: Bool\n"
        ") -> u64 {\n"
        "    if not flag {\n"
        "        return 0\n"
        "    }\n"
        "    let f_part = match float_to_int(f64(h * 4.0)) {\n"
        "        ok(v) => { yield v }\n"
        "        err(_) => { yield 0 }\n"
        "    }\n"
        "    let signed_sum = i64(e) +% i64(f) +% i64(g) +% f_part\n"
        "    return u64(a) +% u64(b) +% u64(c) +% d +% truncate(u64, signed_sum)\n"
        "}\n\n"
        "export fn embed_box_open(init_acc: i64, tag: i32) -> ExternPtr(BoxTag) {\n"
        "    handle Ffi with AuditedFfi {\n"
        "        return c_box_new(init_acc, tag)\n"
        "    }\n"
        "}\n\n"
        "export fn embed_box_step(box_ref: read ExternPtr(BoxTag), delta: i64) -> i64 {\n"
        "    if extern_ptr_is_null(box_ref) {\n"
        "        return -1\n"
        "    }\n"
        "    handle Ffi with AuditedFfi {\n"
        "        return c_box_add(box_ref, delta)\n"
        "    }\n"
        "}\n\n"
        "export fn embed_box_close(slot: inout ExternPtr(BoxTag)) -> Bool {\n"
        "    if extern_ptr_is_null(slot) {\n"
        "        return false\n"
        "    }\n"
        "    let cur = slot\n"
        "    slot = extern_ptr_null(BoxTag)\n"
        "    handle Ffi with AuditedFfi {\n"
        "        c_box_free(cur)\n"
        "    }\n"
        "    return true\n"
        "}\n\n"
        "export fn embed_transform_row(\n"
        "    base: MatRow,\n"
        "    extra: read MatRow,\n"
        "    acc_io: inout MatRow,\n"
        "    cb: extern \"C\" fn(i32, f32) -> f64\n"
        ") -> MatRow {\n"
        "    let s = Types.scale_sum(read extra, 0.5)\n"
        "    acc_io.vals[0] = acc_io.vals[0] + base.vals[0] + s\n"
        "    acc_io.tag = acc_io.tag +% base.tag +% extra.tag\n"
        "    acc_io.ok_flag = base.ok_flag and extra.ok_flag\n"
        "    var bonus: f32 = 0.0\n"
        "    handle Ffi with AuditedFfi {\n"
        "        bonus = f32(cb(truncate(i32, i64(acc_io.tag)), acc_io.vals[0]))\n"
        "    }\n"
        "    return MatRow {\n"
        "        vals: [base.vals[0] + bonus, base.vals[1], base.vals[2], base.vals[3]],\n"
        "        tag: acc_io.tag,\n"
        "        ok_flag: acc_io.ok_flag,\n"
        "    }\n"
        "}\n\n"
        "export fn embed_sha256_and_json[r](\n"
        "    payload: Slice(r),\n"
        "    digest_out: inout Hex64\n"
        ") -> i64 {\n"
        "    let hx_res = Crypto.sha256_hex(payload)\n"
        "    match hx_res {\n"
        "        ok(hx) => {\n"
        "            if bytes_len(read hx) == 64 {\n"
        "                let hs = hx[0..64]\n"
        "                for i in 0..64 {\n"
        "                    digest_out.bytes[i] = truncate(u8, hs[i])\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "        err(_) => { return -10 }\n"
        "    }\n"
        "    if slice_len(payload) == 0 {\n"
        "        return 0\n"
        "    }\n"
        "    let parsed = Json.parse(payload)\n"
        "    match parsed {\n"
        "        ok(doc) => {\n"
        "            var d = doc\n"
        "            let root = Json.root_idx(read d)\n"
        "            let count_res = Json.obj_len(read d, root)\n"
        "            Json.free_doc(take d)\n"
        "            match count_res {\n"
        "                ok(n) => { return n }\n"
        "                err(_) => { return -2 }\n"
        "            }\n"
        "        }\n"
        "        err(_) => { return -1 }\n"
        "    }\n"
        "}\n\n"
        "export fn embed_runtime_stress(seed: i64, recover_deep: Bool) -> i64 {\n"
        "    var total: i64 = 0\n"
        "    if recover_deep {\n"
        "        let r = isolate { yield deep_unwind(72) }\n"
        "        match r {\n"
        "            ok(v) => { total = total +% v }\n"
        "            err(code) => { total = total +% code }\n"
        "        }\n"
        "    }\n"
        "    with cown counter = (seed) {\n"
        "        scope {\n"
        "            spawn [counter] {\n"
        "                _ = when (counter) {\n"
        "                    counter = counter +% 10\n"
        "                    yield counter\n"
        "                }\n"
        "            }\n"
        "            spawn [counter] {\n"
        "                _ = when (counter) {\n"
        "                    counter = counter +% 25\n"
        "                    yield counter\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "        let final_v = when (read counter) { yield counter }\n"
        "        total = total +% final_v\n"
        "    }\n"
        "    var m = match map_new(Int, Bytes, 8) {\n"
        "        ok(v) => { yield v }\n"
        "        err(_) => { return total }\n"
        "    }\n"
        "    _ = map_put(inout m, seed, take \"val_ok\")\n"
        "    let blen = match map_with(read m, seed, |b: read Bytes| -> Int {\n"
        "        return bytes_len(read b)\n"
        "    }) {\n"
        "        ok(n) => { yield n }\n"
        "        err(_) => { yield 0 }\n"
        "    }\n"
        "    total = total +% blen\n"
        "    return total\n"
        "}\n\n"
        "export fn embed_fp_probe(\n"
        "    f64_val: f64,\n"
        "    f64_rd: read f64,\n"
        "    f64_io: inout f64,\n"
        "    f32_val: f32,\n"
        "    f32_rd: read f32,\n"
        "    f32_io: inout f32,\n"
        "    make_nan: Bool\n"
        ") -> f64 {\n"
        "    if make_nan {\n"
        "        let z64: f64 = 0.0\n"
        "        let z32: f32 = 0.0\n"
        "        f64_io = z64 / z64\n"
        "        f32_io = z32 / z32\n"
        "        return (f64_val + f64_rd) + f64(f32_val + f32_rd)\n"
        "    }\n"
        "    let tiny: f64 = 2.2250738585072014e-308\n"
        "    f64_io = tiny * 0.5\n"
        "    f32_io = f32(2.0) / f32(3.0)\n"
        "    return (2.0 / 3.0) + (f64_val * 0.0) + (f64_rd * 0.0) + f64(f32_val * 0.0 + f32_rd * 0.0)\n"
        "}\n\n"
        "export fn embed_uncaught_panic(trigger: Bool) -> i32 with Panic {\n"
        "    if trigger {\n"
        "        panic(88)\n"
        "    }\n"
        "    return 42\n"
        "}\n\n"
        "test \"inline lib test still runs\" {\n"
        "    expect_eq(embed_runtime_stress(5, true), 77 +% 40 +% 6)\n"
        "}\n",
        encoding="utf-8",
    )


def c_and_cpp_host_source(hdr_name: str, is_cpp: bool) -> str:
    body = f"""#include "{hdr_name}"
#include <assert.h>
#include <fenv.h>
#include <float.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static double step_cb(int32_t tag, float v0) {{
    return (double)tag * 0.25 + (double)v0 * 0.5;
}}

static uint64_t f64_bits(double x) {{
    uint64_t b = 0;
    memcpy(&b, &x, 8);
    return b;
}}

static uint32_t f32_bits(float x) {{
    uint32_t b = 0;
    memcpy(&b, &x, 4);
    return b;
}}

static void *worker_fn(void *arg) {{
    int64_t tid = (int64_t)(intptr_t)arg;
    for (int64_t i = 0; i < 40; i++) {{
        int64_t seed = tid * 1000 + i;
        int64_t got = embed_runtime_stress(seed, (i % 5) == 0);
        int64_t want = ((i % 5) == 0 ? 77 : 0) + (seed + 35) + 6;
        assert(got == want);
    }}
    return NULL;
}}

int main(int argc, char **argv) {{
    if (argc == 2) {{
        if (strcmp(argv[1], "trap_panic") == 0) {{
            (void)embed_uncaught_panic(true);
            return 0;
        }}
        if (strcmp(argv[1], "trap_null_read") == 0) {{
            (void)embed_box_step(NULL, 1);
            return 0;
        }}
        if (strcmp(argv[1], "trap_null_slice") == 0) {{
            Hex64 hx;
            memset(&hx, 0, sizeof(hx));
            (void)embed_sha256_and_json(NULL, 4u, &hx);
            return 0;
        }}
        if (strcmp(argv[1], "trap_huge_slice") == 0) {{
            Hex64 hx;
            uint8_t b = 1;
            memset(&hx, 0, sizeof(hx));
            (void)embed_sha256_and_json(&b, 0x80000000u, &hx);
            return 0;
        }}
    }}

    assert(embed_uncaught_panic(false) == 42);
    int64_t ping_acc = 0;
    embed_ping_void(&ping_acc, 7);
    embed_ping_void(&ping_acc, 12);
    assert(ping_acc == 19);

    uint64_t mix = embed_mix_scalars(3u, 400u, 100000u, 5000000000ULL, -5, -20, 100, 2.5f, true);
    assert(mix == 3ULL + 400ULL + 100000ULL + 5000000000ULL + 85ULL);
    assert(embed_mix_scalars(1u, 1u, 1u, 1ULL, 1, 1, 1, 1.0f, false) == 0ULL);

    BoxTag *box = embed_box_open(100, 7);
    assert(box != NULL);
    BoxTag *const *box_crefs = &box;
    assert(embed_box_step(box_crefs, 25) == 132);
    assert(embed_box_step(&box, 10) == 142);
    assert(embed_box_close(&box) == true);
    assert(box == NULL);
    assert(embed_box_close(&box) == false);
    assert(embed_box_step(&box, 5) == -1);

    MatRow base = {{ {{ 1.0f, 2.0f, 3.0f, 4.0f }}, 10u, true }};
    MatRow extra = {{ {{ 2.0f, 2.0f, 2.0f, 2.0f }}, 6u, true }};
    MatRow acc = {{ {{ 5.0f, 0.0f, 0.0f, 0.0f }}, 4u, false }};
    MatRow out = embed_transform_row(base, &extra, &acc, step_cb);
    assert(acc.tag == 20u);
    assert(acc.ok_flag == true);
    assert(fabsf(acc.vals[0] - 10.0f) < 1e-6f);
    assert(fabsf(out.vals[0] - 11.0f) < 1e-6f);
    assert(out.tag == 20u && out.ok_flag == true);

    Hex64 digest;
    memset(&digest, 0, sizeof(digest));
    int64_t empty_rc = embed_sha256_and_json(NULL, 0u, &digest);
    assert(empty_rc == 0);
    assert(memcmp(
        digest.bytes,
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855",
        64
    ) == 0);

    const char *js = "{{\\"a\\":1,\\"b\\":2,\\"c\\":3}}";
    int64_t kcnt = embed_sha256_and_json((const uint8_t *)js, (uint32_t)strlen(js), &digest);
    assert(kcnt == 3);

    uint64_t snan64_bits = 0x7ff0000000000123ULL;
    uint32_t snan32_bits = 0x7f800045u;
    double snan64 = 0.0, io64 = 0.0;
    float snan32 = 0.0f, io32 = 0.0f;
    memcpy(&snan64, &snan64_bits, 8);
    memcpy(&io64, &snan64_bits, 8);
    memcpy(&snan32, &snan32_bits, 4);
    memcpy(&io32, &snan32_bits, 4);
    double nan_ret = embed_fp_probe(snan64, &snan64, &io64, snan32, &snan32, &io32, true);
    assert(f64_bits(nan_ret) == 0x7ff8000000000000ULL);
    assert(f64_bits(io64) == 0x7ff8000000000000ULL);
    assert(f32_bits(io32) == 0x7fc00000u);

#if defined(__x86_64__) || defined(_M_X64)
    uint32_t orig_mxcsr = 0u, custom_mxcsr = 0u, after_mxcsr = 0u;
    __asm__ volatile("stmxcsr %0" : "=m"(orig_mxcsr));
    custom_mxcsr = (orig_mxcsr & ~0x6000u) | 0x6000u | 0x8040u;
    __asm__ volatile("ldmxcsr %0" : : "m"(custom_mxcsr));
    double one = 1.0, zero = 0.0;
    double sub_io = 0.0;
    float third_io = 0.0f;
    double two_thirds = embed_fp_probe(one, &zero, &sub_io, 1.0f, (const float *)&zero, &third_io, false);
    __asm__ volatile("stmxcsr %0" : "=m"(after_mxcsr));
    __asm__ volatile("ldmxcsr %0" : : "m"(orig_mxcsr));
    assert((after_mxcsr & 0xffc0u) == (custom_mxcsr & 0xffc0u));
    assert(two_thirds == (2.0 / 3.0));
    assert(sub_io > 0.0 && sub_io < DBL_MIN);
    assert(third_io == (2.0f / 3.0f));
#elif defined(__aarch64__)
    uint64_t orig_fpcr = 0ULL, custom_fpcr = 0ULL, after_fpcr = 0ULL;
    __asm__ volatile("mrs %0, fpcr" : "=r"(orig_fpcr));
    custom_fpcr = (orig_fpcr & ~(3ULL << 22)) | (3ULL << 22) | (1ULL << 24);
    __asm__ volatile("msr fpcr, %0" : : "r"(custom_fpcr));
    double one = 1.0, zero = 0.0;
    double sub_io = 0.0;
    float third_io = 0.0f;
    double two_thirds = embed_fp_probe(one, &zero, &sub_io, 1.0f, (const float *)&zero, &third_io, false);
    __asm__ volatile("mrs %0, fpcr" : "=r"(after_fpcr));
    __asm__ volatile("msr fpcr, %0" : : "r"(orig_fpcr));
    assert(after_fpcr == custom_fpcr);
    assert(two_thirds == (2.0 / 3.0));
    assert(sub_io > 0.0 && sub_io < DBL_MIN);
    assert(third_io == (2.0f / 3.0f));
#endif

    pthread_t th[4];
    for (intptr_t t = 0; t < 4; t++) {{
        int rc = pthread_create(&th[t], NULL, worker_fn, (void *)(t + 1));
        assert(rc == 0);
    }}
    for (int t = 0; t < 4; t++) {{
        pthread_join(th[t], NULL);
    }}
    printf("{('CPP20_OK' if is_cpp else 'C17_OK')}\\n");
    return 0;
}}
"""
    return body


def test_c_cpp_and_rust_embed_hosts(td: pathlib.Path, env: dict) -> None:
    pkg = td / "embed_pkg"
    write_embed_package(pkg, env)

    t_res = run_rain(env, pkg, "test")
    assert t_res.returncode == 0, t_res.stdout + t_res.stderr
    assert "1 passed, 0 failed" in t_res.stdout, t_res.stdout

    expected_exports = {
        "embed_ping_void",
        "embed_mix_scalars",
        "embed_box_open",
        "embed_box_step",
        "embed_box_close",
        "embed_transform_row",
        "embed_sha256_and_json",
        "embed_runtime_stress",
        "embed_fp_probe",
        "embed_uncaught_panic",
    }

    cc = rain_cli.find_cc()
    cxx = find_cxx(cc)
    out_dir = td / "artifacts"
    out_dir.mkdir(parents=True)

    for mode_tag, extra_flags in (("san", ["--sanitize"]), ("rel", ["--release"])):
        static_lib = out_dir / mode_tag / "libembed.a"
        shared_lib = out_dir / mode_tag / f"libembed{SHLIB_EXT}"
        r_st = run_rain(env, pkg, "build", "--lib", *extra_flags, "-o", static_lib)
        assert r_st.returncode == 0, r_st.stdout + r_st.stderr
        r_sh = run_rain(env, pkg, "build", "--lib", "--shared", *extra_flags, "-o", shared_lib)
        assert r_sh.returncode == 0, r_sh.stdout + r_sh.stderr

        hdr_path = out_dir / mode_tag / "libembed.h"
        assert static_lib.is_file() and shared_lib.is_file() and hdr_path.is_file()
        hdr_txt = hdr_path.read_text(encoding="utf-8")
        assert "//" not in hdr_txt and "/*" not in hdr_txt, hdr_txt
        assert "typedef struct BoxTag BoxTag;" in hdr_txt, hdr_txt
        assert "struct MatRow {" in hdr_txt and "float vals[4u];" in hdr_txt, hdr_txt
        assert 'extern "C" {' in hdr_txt, hdr_txt

        st_syms = defined_global_symbols(static_lib, shared=False)
        sh_syms = defined_global_symbols(shared_lib, shared=True)
        if mode_tag == "rel":
            assert st_syms == expected_exports, st_syms
            assert sh_syms == expected_exports, sh_syms
        else:
            leaked_st = {s for s in st_syms if s.startswith(("rain_", "g_rain_", "c_box_"))}
            leaked_sh = {s for s in sh_syms if s.startswith(("rain_", "g_rain_", "c_box_"))}
            assert not leaked_st and expected_exports.issubset(st_syms), (st_syms, leaked_st)
            assert not leaked_sh and expected_exports.issubset(sh_syms), (sh_syms, leaked_sh)

        c_src = out_dir / mode_tag / "host.c"
        cpp_src = out_dir / mode_tag / "host.cpp"
        c_src.write_text(c_and_cpp_host_source("libembed.h", False), encoding="utf-8")
        cpp_src.write_text(c_and_cpp_host_source("libembed.h", True), encoding="utf-8")

        san_flags = ["-fsanitize=address,undefined", "-g"] if mode_tag == "san" else ["-O2"]
        for link_kind, lib_file, rpath_flags in (
            ("static", static_lib, []),
            ("shared", shared_lib, [f"-Wl,-rpath,{shared_lib.parent}"]),
        ):
            c_bin = out_dir / mode_tag / f"host_c_{link_kind}"
            subprocess.run(
                [
                    cc,
                    "-std=c17",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-pthread",
                    *san_flags,
                    "-I",
                    str(hdr_path.parent),
                    str(c_src),
                    str(lib_file),
                    *rpath_flags,
                    "-lm",
                    "-o",
                    str(c_bin),
                ],
                check=True,
            )
            rc = subprocess.run([str(c_bin)], env=env, text=True, capture_output=True, check=True)
            assert rc.stdout.strip() == "C17_OK", (mode_tag, link_kind, rc.stdout, rc.stderr)

            cpp_bin = out_dir / mode_tag / f"host_cpp_{link_kind}"
            subprocess.run(
                [
                    cxx,
                    "-std=c++20",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-pthread",
                    *san_flags,
                    "-I",
                    str(hdr_path.parent),
                    str(cpp_src),
                    str(lib_file),
                    *rpath_flags,
                    "-lm",
                    "-o",
                    str(cpp_bin),
                ],
                check=True,
            )
            rcp = subprocess.run(
                [str(cpp_bin)], env=env, text=True, capture_output=True, check=True
            )
            assert rcp.stdout.strip() == "CPP20_OK", (mode_tag, link_kind, rcp.stdout, rcp.stderr)

            if mode_tag == "rel" and link_kind == "static":
                for trap_case, want_code in (
                    ("trap_panic", "RAIN_PANIC: code=88"),
                    ("trap_null_read", "RAIN_PANIC: code=93"),
                    ("trap_null_slice", "RAIN_PANIC: code=93"),
                    ("trap_huge_slice", "RAIN_PANIC: code=92"),
                ):
                    tr = subprocess.run([str(c_bin), trap_case], text=True, capture_output=True)
                    assert tr.returncode != 0, trap_case
                    assert want_code in tr.stderr, (trap_case, tr.stderr)

    rustc = shutil.which("rustc")
    assert rustc is not None, "rustc is required on host to verify Rust FFI embedding"
    rel_dir = out_dir / "rel"
    rs_src = rel_dir / "host.rs"
    want_sha = hashlib.sha256(b'{"k1":10,"k2":20}').hexdigest()
    rs_src.write_text(
        f"""use std::ffi::c_void;
use std::thread;

#[repr(C)]
#[derive(Clone, Copy)]
struct MatRow {{
    vals: [f32; 4],
    tag: u16,
    ok_flag: bool,
}}

#[repr(C)]
struct Hex64 {{
    bytes: [u8; 64],
}}

unsafe extern "C" {{
    fn embed_box_open(init_acc: i64, tag: i32) -> *mut c_void;
    fn embed_box_step(box_ref: *const *mut c_void, delta: i64) -> i64;
    fn embed_box_close(slot: *mut *mut c_void) -> bool;
    fn embed_transform_row(
        base: MatRow,
        extra: *const MatRow,
        acc_io: *mut MatRow,
        cb: extern "C" fn(i32, f32) -> f64,
    ) -> MatRow;
    fn embed_sha256_and_json(ptr: *const u8, len: u32, digest_out: *mut Hex64) -> i64;
    fn embed_runtime_stress(seed: i64, recover_deep: bool) -> i64;
}}

extern "C" fn rust_cb(tag: i32, v0: f32) -> f64 {{
    (tag as f64) * 0.5 + (v0 as f64) * 0.25
}}

fn main() {{
    unsafe {{
        let mut h = embed_box_open(50, 3);
        assert!(!h.is_null());
        assert_eq!(embed_box_step(&h as *const *mut c_void, 20), 73);
        assert!(embed_box_close(&mut h as *mut *mut c_void));
        assert!(h.is_null());

        let base = MatRow {{ vals: [2.0, 1.0, 1.0, 1.0], tag: 5, ok_flag: true }};
        let extra = MatRow {{ vals: [4.0, 4.0, 0.0, 0.0], tag: 3, ok_flag: true }};
        let mut acc = MatRow {{ vals: [2.0, 0.0, 0.0, 0.0], tag: 4, ok_flag: false }};
        let out = embed_transform_row(base, &extra, &mut acc, rust_cb);
        assert_eq!(acc.tag, 12);
        assert!(acc.ok_flag);
        assert!((acc.vals[0] - 8.0).abs() < 1e-6);
        assert!((out.vals[0] - 10.0).abs() < 1e-6);

        let payload = br#"{{"k1":10,"k2":20}}"#;
        let mut hx = Hex64 {{ bytes: [0u8; 64] }};
        let n = embed_sha256_and_json(payload.as_ptr(), payload.len() as u32, &mut hx);
        assert_eq!(n, 2);
        let exp = b"{want_sha}";
        assert_eq!(&hx.bytes[..], &exp[..]);
    }}

    let mut handles = Vec::new();
    for t in 0..4i64 {{
        handles.push(thread::spawn(move || {{
            for i in 0..50i64 {{
                let seed = t * 1000 + i;
                let recover = (i % 4) == 0;
                let got = unsafe {{ embed_runtime_stress(seed, recover) }};
                let want = (if recover {{ 77 }} else {{ 0 }}) + (seed + 35) + 6;
                assert_eq!(got, want);
            }}
        }}));
    }}
    for h in handles {{
        h.join().unwrap();
    }}
    println!("RUST_OK");
}}
""",
        encoding="utf-8",
    )

    rs_static_bin = rel_dir / "host_rs_static"
    subprocess.run(
        [
            rustc,
            "--edition=2024",
            str(rs_src),
            "-L",
            f"native={rel_dir}",
            "-l",
            "static=embed",
            "-o",
            str(rs_static_bin),
        ],
        check=True,
    )
    rr_s = subprocess.run([str(rs_static_bin)], env=env, text=True, capture_output=True, check=True)
    assert rr_s.stdout.strip() == "RUST_OK", (rr_s.stdout, rr_s.stderr)

    rs_dyn_bin = rel_dir / "host_rs_dyn"
    subprocess.run(
        [
            rustc,
            "--edition=2024",
            str(rs_src),
            "-L",
            f"native={rel_dir}",
            "-l",
            "dylib=embed",
            "-C",
            f"link-arg=-Wl,-rpath,{rel_dir}",
            "-o",
            str(rs_dyn_bin),
        ],
        check=True,
    )
    rr_d = subprocess.run([str(rs_dyn_bin)], env=env, text=True, capture_output=True, check=True)
    assert rr_d.stdout.strip() == "RUST_OK", (rr_d.stdout, rr_d.stderr)


def test_two_static_rain_libs_in_one_host(td: pathlib.Path, env: dict) -> None:
    cc = rain_cli.find_cc()
    for name, mult, bias in (("alpha", 3, 10), ("beta", 5, 100)):
        p = td / f"pkg_{name}"
        (p / "src").mkdir(parents=True)
        (p / "rain.toml").write_text(
            f'[package]\nname = "{name}"\nsrc_dir = "src"\n', encoding="utf-8"
        )
        (p / "src" / "util.rain").write_text(
            "module Util\n\n"
            f"pub fn compute(x: Int) -> Int {{\n    return x *% {mult} +% {bias}\n}}\n",
            encoding="utf-8",
        )
        (p / "src" / "lib.rain").write_text(
            f"module Lib{name.capitalize()}\n"
            "import Util\n\n"
            f"export fn {name}_eval(x: i64) -> i64 {{\n"
            "    var m = match map_new(Int, Int, 8) {\n"
            "        ok(v) => { yield v }\n"
            "        err(_) => { return -2 }\n"
            "    }\n"
            "    _ = map_put(inout m, x, Util.compute(x))\n"
            "    match map_get(read m, x) {\n"
            "        ok(v) => { return v }\n"
            "        err(_) => { return -1 }\n"
            "    }\n"
            "}\n",
            encoding="utf-8",
        )

    for mode_tag, flags, cflags in (
        ("rel", ["--release"], ["-O2"]),
        ("san", ["--sanitize"], ["-fsanitize=address,undefined", "-g"]),
    ):
        d = td / f"dual_{mode_tag}"
        d.mkdir(parents=True)
        lib_a = d / "libalpha.a"
        lib_b = d / "libbeta.a"
        assert run_rain(env, td / "pkg_alpha", "build", "--lib", *flags, "-o", lib_a).returncode == 0
        assert run_rain(env, td / "pkg_beta", "build", "--lib", *flags, "-o", lib_b).returncode == 0

        host_c = d / "dual_host.c"
        host_c.write_text(
            '#include "libalpha.h"\n'
            '#include "libbeta.h"\n'
            "#include <assert.h>\n"
            "#include <stdio.h>\n"
            "int main(void) {\n"
            "    assert(alpha_eval(7) == 31);\n"
            "    assert(beta_eval(7) == 135);\n"
            '    printf("DUAL_OK\\n");\n'
            "    return 0;\n"
            "}\n",
            encoding="utf-8",
        )
        dual_bin = d / "dual_host"
        subprocess.run(
            [
                cc,
                "-std=c17",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-pthread",
                *cflags,
                "-I",
                str(d),
                str(host_c),
                str(lib_a),
                str(lib_b),
                "-lm",
                "-o",
                str(dual_bin),
            ],
            check=True,
        )
        res = subprocess.run([str(dual_bin)], env=env, text=True, capture_output=True, check=True)
        assert res.stdout.strip() == "DUAL_OK", (mode_tag, res.stdout, res.stderr)


def test_tsan_foreign_pthreads(td: pathlib.Path, env: dict) -> None:
    root = pathlib.Path(env["RAIN_CACHE_DIR"])
    rainc = rain_cli.ensure_rainc(root, sanitize=False)
    rt_tsan = rain_cli.ensure_runtime_archive(root, release=False, sanitize=False, tsan=True)
    cc = rain_cli.find_cc()

    tsan_dir = td / "tsan_check"
    tsan_dir.mkdir(parents=True)
    src = tsan_dir / "tsan_lib.rain"
    src.write_text(
        "module TsanLib\n\n"
        "export fn tsan_step(seed: i64) -> i64 {\n"
        "    let rec = isolate {\n"
        "        let xs = match list_new(Bytes, 4) {\n"
        "            ok(v) => { yield v }\n"
        "            err(_) => { panic(99) }\n"
        "        }\n"
        "        var ys = xs\n"
        "        _ = list_push(inout ys, \"tsan_probe_heap_allocation_payload_0123\")\n"
        "        if seed < 0 {\n"
        "            panic(5)\n"
        "        }\n"
        "        yield (list_len(read ys) *% 10) +% seed\n"
        "    }\n"
        "    var acc: i64 = 0\n"
        "    match rec {\n"
        "        ok(v) => { acc = v }\n"
        "        err(e) => { acc = e }\n"
        "    }\n"
        "    with cown c = (acc) {\n"
        "        scope {\n"
        "            spawn [c] {\n"
        "                _ = when (c) {\n"
        "                    c = c +% 4\n"
        "                    yield c\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "        return when (read c) { yield c }\n"
        "    }\n"
        "}\n",
        encoding="utf-8",
    )
    c_out = tsan_dir / "tsan_lib.c"
    h_out = tsan_dir / "tsan_lib.h"
    subprocess.run(
        [
            str(rainc),
            "emit-c",
            "--mode",
            "lib",
            "--emit-header",
            str(h_out),
            str(src),
            "-o",
            str(c_out),
        ],
        check=True,
    )
    host_c = tsan_dir / "tsan_host.c"
    host_c.write_text(
        '#include "tsan_lib.h"\n'
        "#include <assert.h>\n"
        "#include <pthread.h>\n"
        "#include <stdint.h>\n"
        "#include <stdio.h>\n"
        "static void *run_t(void *arg) {\n"
        "    int64_t base = (int64_t)(intptr_t)arg * 100;\n"
        "    for (int64_t i = 0; i < 60; i++) {\n"
        "        assert(tsan_step(base + i) == (base + i + 14));\n"
        "    }\n"
        "    assert(tsan_step(-1) == 9);\n"
        "    return NULL;\n"
        "}\n"
        "int main(void) {\n"
        "    pthread_t th[4];\n"
        "    for (intptr_t i = 0; i < 4; i++) {\n"
        "        assert(pthread_create(&th[i], NULL, run_t, (void *)(i + 1)) == 0);\n"
        "    }\n"
        "    for (int i = 0; i < 4; i++) { pthread_join(th[i], NULL); }\n"
        '    printf("TSAN_OK\\n");\n'
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )
    tsan_bin = tsan_dir / "tsan_host"
    subprocess.run(
        [
            cc,
            "-std=c17",
            "-O1",
            "-fsanitize=thread",
            "-fno-omit-frame-pointer",
            "-pthread",
            "-I",
            str(ROOT / "runtime"),
            "-I",
            str(tsan_dir),
            str(c_out),
            str(host_c),
            str(rt_tsan),
            "-lm",
            "-o",
            str(tsan_bin),
        ],
        check=True,
    )
    tsan_env = dict(os.environ)
    tsan_env["RAIN_CHECK_LEAKS"] = "1"
    tsan_env["TSAN_OPTIONS"] = "halt_on_error=1"
    res = subprocess.run([str(tsan_bin)], env=tsan_env, text=True, capture_output=True, check=True)
    assert res.stdout.strip() == "TSAN_OK", (res.stdout, res.stderr)


def test_negative_diagnostics_and_tooling(td: pathlib.Path, env: dict) -> None:
    expect_reject(
        td,
        env,
        "pub_export_fn",
        "R002",
        "module Neg\npub export fn f(x: i32) -> i32 { return x }\n",
    )
    expect_reject(
        td,
        env,
        "export_extern_fn",
        "R002",
        "module Neg\nexport extern fn f(x: i32) -> i32 with Ffi\n",
    )
    expect_reject(
        td,
        env,
        "export_struct",
        "R002",
        "module Neg\nexport extern struct S { x: i32 }\n",
    )
    expect_reject(
        td,
        env,
        "export_name_main",
        "R502",
        "module Neg\nexport fn main() -> i32 { return 0 }\n",
    )
    expect_reject(
        td,
        env,
        "export_name_rain_prefix",
        "R502",
        "module Neg\nexport fn rain_helper(x: i32) -> i32 { return x }\n",
    )
    expect_reject(
        td,
        env,
        "export_name_underscore",
        "R502",
        "module Neg\nexport fn _hidden(x: i32) -> i32 { return x }\n",
    )
    expect_reject(
        td,
        env,
        "export_name_cpp_kw",
        "R502",
        "module Neg\nexport fn namespace(x: i32) -> i32 { return x }\n",
    )
    expect_reject(
        td,
        env,
        "export_generic",
        "R502",
        "module Neg\nexport fn id[T](x: T) -> T { return x }\n",
    )
    expect_reject(
        td,
        env,
        "export_unbound_region",
        "R502",
        "module Neg\nexport fn bad_reg[r](x: i32) -> i32 { return x }\n",
    )
    expect_reject(
        td,
        env,
        "export_bytes_param",
        "R502",
        "module Neg\nexport fn bad_bytes(b: read Bytes) -> i32 { return 0 }\n",
    )
    expect_reject(
        td,
        env,
        "export_slice_ret",
        "R502",
        "module Neg\nexport fn bad_ret[r](s: Slice(r)) -> Slice(r) { return s }\n",
    )
    expect_reject(
        td,
        env,
        "export_plain_struct",
        "R502",
        "module Neg\nvalue struct Plain { x: i32 }\n"
        "export fn bad_plain(p: Plain) -> i32 { return p.x }\n",
    )
    expect_reject(
        td,
        env,
        "export_result_ret",
        "R502",
        "module Neg\nexport fn bad_res(x: i32) -> Result(i32, i32) { return ok(x) }\n",
    )
    expect_reject(
        td,
        env,
        "export_unhandled_files",
        "R501",
        "module Neg\nexport fn bad_files(x: i32) -> i32 with Files { return x }\n",
    )
    expect_reject(
        td,
        env,
        "export_unhandled_ffi",
        "R502",
        "module Neg\nexport fn bad_ffi(x: i32) -> i32 with Ffi { return x }\n",
    )

    imp_dir = td / "neg_imported_export"
    imp_dir.mkdir(parents=True)
    (imp_dir / "helper.rain").write_text(
        "module Helper\nexport fn sneak() -> i32 { return 7 }\n", encoding="utf-8"
    )
    (imp_dir / "app.rain").write_text(
        "module App\nimport Helper\nexport fn top() -> i32 { return 1 }\n", encoding="utf-8"
    )
    r_imp = run_rain(env, imp_dir, "check", "--json", imp_dir / "app.rain")
    d_imp = json.loads(r_imp.stdout)
    assert not d_imp["ok"] and any(d["code"] == "R502" for d in d_imp["diagnostics"]), d_imp

    no_exp = td / "no_exports.rain"
    no_exp.write_text("module NoExp\npub fn helper(x: i32) -> i32 { return x }\n", encoding="utf-8")
    r_no = run_rain(env, td, "build", "--lib", no_exp, "-o", td / "libnone.a")
    assert r_no.returncode != 0 and "R502" in (r_no.stderr + r_no.stdout)

    r_sh_only = run_rain(env, td, "build", "--shared", no_exp)
    assert r_sh_only.returncode == 2
    r_run_lib = run_rain(env, td, "run", "--lib", no_exp)
    assert r_run_lib.returncode == 2

    tool_dir = td / "tool_pkg"
    tool_dir.mkdir(parents=True)
    v1 = tool_dir / "v1.rain"
    v2 = tool_dir / "v2.rain"
    v1.write_text(
        "module ToolLib\n\nexport fn calc_score(a: i32, b: i32) -> i64 {\n"
        "    return i64(a) +% i64(b)\n}\n",
        encoding="utf-8",
    )
    v2.write_text(
        "module ToolLib\n\nexport fn calc_score(a: i64, b: i64) -> i64 with Panic {\n"
        "    if a < 0 {\n        panic(1)\n    }\n    return a +% b\n}\n",
        encoding="utf-8",
    )

    r_fmt = run_rain(env, tool_dir, "format", "--check", v1)
    assert r_fmt.returncode == 0, r_fmt.stderr

    r_ins = run_rain(env, tool_dir, "inspect", v1)
    assert r_ins.returncode == 0, r_ins.stderr
    ins_j = json.loads(r_ins.stdout)
    fn_syms = [s for s in ins_j["symbols"] if s["name"] == "calc_score"]
    assert len(fn_syms) == 1 and fn_syms[0]["c_export"] is True, fn_syms

    r_doc = run_rain(env, tool_dir, "doc", "--json", v1)
    assert r_doc.returncode == 0, r_doc.stderr
    doc_j = json.loads(r_doc.stdout)
    doc_fn = doc_j["modules"][0]["functions"][0]
    assert doc_fn["c_export"] is True and doc_fn["signature"].startswith("export fn"), doc_fn

    r_diff = run_rain(env, tool_dir, "diff", "--json", v1, v2)
    assert r_diff.returncode == 0, r_diff.stderr
    diff_j = json.loads(r_diff.stdout)
    assert diff_j["breaking"] is True and "calc_score" in diff_j["c_exports"]["changed"], diff_j

    r_aud = run_rain(env, tool_dir, "audit", "--json", v2)
    assert r_aud.returncode == 0, r_aud.stderr
    aud_j = json.loads(r_aud.stdout)
    assert aud_j["ok"] is True and aud_j["c_exports"] == ["calc_score"], aud_j
    assert aud_j["panic_sites"]["uncaught_in_exports"] == ["calc_score"], aud_j

    r_cache_build = run_rain(env, tool_dir, "build", "--lib", v1)
    assert r_cache_build.returncode == 0, r_cache_build.stderr
    built_line = r_cache_build.stdout.strip().splitlines()[-1]
    assert built_line.startswith("BUILT ")
    cached_lib = pathlib.Path(built_line.split(" ", 1)[1])
    assert cached_lib.is_file() and cached_lib.with_suffix(".h").is_file()


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="rain-pr27-") as tmp:
        td = pathlib.Path(tmp)
        cache = pathlib.Path(os.getenv("RAIN_CACHE_DIR") or td / "cache").absolute()
        env = make_env(cache)
        test_c_cpp_and_rust_embed_hosts(td, env)
        print("PASS [C17 + C++20 + Rust 2024 static/shared embed hosts + FP/trap guards]")
        test_two_static_rain_libs_in_one_host(td, env)
        print("PASS [dual static Rain .a archives linked into single C host without collision]")
        test_tsan_foreign_pthreads(td, env)
        print("PASS [TSan 4-pthread foreign OS thread concurrency + isolate unwind]")
        test_negative_diagnostics_and_tooling(td, env)
        print("PASS [export fn negative R002/R501/R502 diagnostics + format/inspect/doc/diff/audit]")
    print("pr27_phase2b_embeddable_c_lib: ALL PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
