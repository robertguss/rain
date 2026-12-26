import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
from typing import List, Set, Tuple

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tests"))
import _rain_test_util as rain_cli


def run_cmd(cmd: List[str], cwd: pathlib.Path = REPO, env: dict | None = None,
            input_text: str | None = None) -> subprocess.CompletedProcess:
    merged = os.environ.copy()
    if env:
        merged.update(env)
    return subprocess.run(
        cmd,
        cwd=cwd,
        env=merged,
        input=input_text,
        text=True,
        capture_output=True,
        timeout=120,
    )


def parse_nm_archive(arc: pathlib.Path) -> Tuple[Set[str], Set[str]]:
    res = run_cmd(["nm", str(arc)])
    assert res.returncode == 0, f"nm failed on {arc}:\n{res.stderr}"
    defined: Set[str] = set()
    undef: Set[str] = set()
    for raw in res.stdout.splitlines():
        line = raw.strip()
        if not line or line.endswith(":"):
            continue
        parts = line.split()
        if len(parts) == 2 and parts[0] in ("U", "u"):
            undef.add(parts[1].lstrip("_"))
        elif len(parts) >= 3:
            kind = parts[1]
            sym = parts[2].lstrip("_")
            if kind in ("U", "u"):
                undef.add(sym)
            else:
                defined.add(sym)
    return defined, undef


def parse_wasm_func_imports(wasm_bytes: bytes) -> List[Tuple[str, str]]:
    assert wasm_bytes[:8] == b"\x00asm\x01\x00\x00\x00", "invalid wasm header"
    pos = 8
    n = len(wasm_bytes)

    def read_uleb() -> int:
        nonlocal pos
        val = 0
        shift = 0
        while True:
            b = wasm_bytes[pos]
            pos += 1
            val |= (b & 0x7F) << shift
            if (b & 0x80) == 0:
                return val
            shift += 7

    def read_str() -> str:
        nonlocal pos
        ln = read_uleb()
        s = wasm_bytes[pos : pos + ln].decode("utf-8", errors="replace")
        pos += ln
        return s

    func_imports: List[Tuple[str, str]] = []
    while pos < n:
        sec_id = wasm_bytes[pos]
        pos += 1
        sec_len = read_uleb()
        sec_end = pos + sec_len
        if sec_id == 2:
            cnt = read_uleb()
            for _ in range(cnt):
                mod = read_str()
                name = read_str()
                kind = wasm_bytes[pos]
                pos += 1
                if kind == 0:
                    _ = read_uleb()
                    func_imports.append((mod, name))
                elif kind == 1:
                    pos += 1
                    flags = read_uleb()
                    _ = read_uleb()
                    if flags & 1:
                        _ = read_uleb()
                elif kind == 2:
                    flags = read_uleb()
                    _ = read_uleb()
                    if flags & 1:
                        _ = read_uleb()
                elif kind == 3:
                    pos += 2
        pos = sec_end
    return func_imports


def test_freestanding_core_compile_and_zero_undefined_symbols(td: pathlib.Path) -> None:
    cc = rain_cli.find_cc()
    fs_inc = rain_cli.cc_freestanding_inc_flags(cc)
    assert fs_inc[:1] == ["-nostdinc"], (
        f"expected strict -nostdinc freestanding flags for {cc}, got {fs_inc}"
    )

    for forbidden_hdr in ("<unistd.h>", "<stdlib.h>", "<pthread.h>", "<stdio.h>"):
        probe = run_cmd(
            [
                cc,
                "-std=c17",
                "-ffreestanding",
                "-DRAIN_FREESTANDING",
                *fs_inc,
                "-Wall",
                "-Wextra",
                "-Werror",
                "-x",
                "c",
                "-",
                "-fsyntax-only",
            ],
            input_text=f"#include {forbidden_hdr}\nint x;\n",
        )
        assert probe.returncode != 0, (
            f"freestanding flags failed to reject hosted/POSIX header {forbidden_hdr}"
        )

    for label, rel in (("dev", False), ("rel", True)):
        arc = td / f"librain_rt_core_{label}.a"
        rain_cli.build_core_runtime_archive_to(arc, REPO / "runtime", cc, release=rel)
        assert arc.is_file() and arc.stat().st_size > 0
        defined, undef = parse_nm_archive(arc)
        external_undef = undef - defined
        assert not external_undef, (
            f"librain_rt_core ({label}) has external undefined symbols: {sorted(external_undef)}"
        )
        assert "rain_core_set_hooks" in defined
        assert "rain_core_init_bump_arena" in defined
        assert "rain_slice_parse_float" in defined
        assert "rain_core_fma" in defined

    wasm_probe = run_cmd(
        [cc, "--target=wasm32-unknown-unknown", "-x", "c", "-", "-c", "-o", str(td / "wp.o")],
        input_text="int f(void) { return 1; }\n",
    )
    if wasm_probe.returncode == 0:
        wasm_objs: List[pathlib.Path] = []
        for sname in rain_cli.CORE_RUNTIME_SRCS:
            out_o = td / f"wasm_{pathlib.Path(sname).stem}.o"
            wres = run_cmd(
                [
                    cc,
                    "--target=wasm32-unknown-unknown",
                    "-std=c17",
                    "-ffreestanding",
                    "-DRAIN_FREESTANDING",
                    "-fno-math-errno",
                    "-ffp-contract=off",
                    "-O2",
                    "-Wall",
                    "-Wextra",
                    "-Werror",
                    "-I",
                    str(REPO / "runtime"),
                    "-c",
                    str(REPO / "runtime" / sname),
                    "-o",
                    str(out_o),
                ]
            )
            assert wres.returncode == 0, f"wasm32 compile failed for {sname}:\n{wres.stderr}"
            wasm_objs.append(out_o)
        core_imports = parse_wasm_func_imports(wasm_objs[0].read_bytes())
        float_imports = parse_wasm_func_imports(wasm_objs[1].read_bytes())
        allowed_internal = {"memcpy", "memmove", "memset", "memcmp", "rain_backend_print", "rain_buf_grow"}
        assert not core_imports, f"wasm32 rain_rt_core.o imported external functions: {core_imports}"
        bad_float = [imp for imp in float_imports if imp[1] not in allowed_internal]
        assert not bad_float, f"wasm32 rain_rt_float.o imported non-core functions: {bad_float}"
    print("PASS [Phase 3A freestanding compile & 0 external undefined symbols]")


def compile_std_dep_freestanding(
    rainc: pathlib.Path,
    cc: str,
    fs_inc: List[str],
    mod_file: str,
    mod_name: str,
    iface_dir: pathlib.Path,
    obj_dir: pathlib.Path,
    dep_ifaces: List[str],
) -> Tuple[pathlib.Path, pathlib.Path]:
    src_rain = REPO / "std" / mod_file
    raini = iface_dir / f"{mod_name}.raini"
    c_out = obj_dir / f"{mod_name}.c"
    o_out = obj_dir / f"{mod_name}.o"
    iface_flags: List[str] = []
    for d in dep_ifaces:
        iface_flags += ["-I", str(iface_dir / f"{d}.raini")]
    r1 = run_cmd([str(rainc), "iface", *iface_flags, str(src_rain), "-o", str(raini)])
    assert r1.returncode == 0, f"iface failed for {mod_file}:\n{r1.stderr}"
    r2 = run_cmd(
        [str(rainc), "emit-c", "--mode", "obj", *iface_flags, str(src_rain), "-o", str(c_out)]
    )
    assert r2.returncode == 0, f"emit-c failed for {mod_file}:\n{r2.stderr}"
    r3 = run_cmd(
        [
            cc,
            "-std=c17",
            "-ffreestanding",
            "-DRAIN_FREESTANDING",
            "-fno-math-errno",
            "-ffp-contract=off",
            "-ffunction-sections",
            "-fdata-sections",
            *fs_inc,
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-function",
            "-I",
            str(REPO / "runtime"),
            "-c",
            str(c_out),
            "-o",
            str(o_out),
        ]
    )
    assert r3.returncode == 0, (
        f"freestanding C17 compile failed for emitted std/{mod_file}:\n{r3.stderr}"
    )
    return raini, o_out


def test_freestanding_end_to_end_pure_rain_and_hooks(
    td: pathlib.Path, cache_dir: pathlib.Path
) -> None:
    cc = rain_cli.find_cc()
    fs_inc = rain_cli.cc_freestanding_inc_flags(cc)
    rainc = rain_cli.ensure_rainc(cache_dir)
    core_arc = td / "librain_rt_core_e2e.a"
    rain_cli.build_core_runtime_archive_to(core_arc, REPO / "runtime", cc, release=False)

    iface_dir = td / "ifaces"
    obj_dir = td / "objs"
    iface_dir.mkdir(parents=True, exist_ok=True)
    obj_dir.mkdir(parents=True, exist_ok=True)

    std_plan = [
        ("utf8.rain", "Utf8", []),
        ("str.rain", "Str", []),
        ("sort.rain", "Sort", []),
        ("fmt.rain", "Fmt", []),
        ("crypto.rain", "Crypto", []),
        ("json.rain", "Json", ["Utf8"]),
        ("rand.rain", "Rand", []),
        ("time.rain", "Time", []),
        ("regex.rain", "Regex", ["Utf8"]),
    ]
    std_objs: List[pathlib.Path] = []
    for mfile, mname, deps in std_plan:
        _, o_path = compile_std_dep_freestanding(
            rainc, cc, fs_inc, mfile, mname, iface_dir, obj_dir, deps
        )
        std_objs.append(o_path)

    pure_lib = td / "pure_core_mod.rain"
    pure_lib.write_text(
        "module PureCoreMod\n"
        "import std.Crypto\n"
        "import std.Json\n"
        "import std.Rand\n"
        "import std.Regex\n"
        "import std.Sort\n"
        "import std.Time\n"
        "\n"
        "wire(be) struct FrameHdr {\n"
        "    magic: u32,\n"
        "    seq: u16,\n"
        "    score: f32,\n"
        "}\n"
        "\n"
        "derive(Clone, Json)\n"
        "struct Telemetry {\n"
        "    id: u64,\n"
        "    ratio: Float64,\n"
        "    gain: f32,\n"
        "    tags: List(Bytes),\n"
        "    counts: Map(Bytes, Int),\n"
        "}\n"
        "\n"
        "struct Node {\n"
        "    val: Int,\n"
        "}\n"
        "\n"
        "fn exercise_inner() -> Result(Int, Int) {\n"
        "    let digest = try map_err(Crypto.sha256_hex(str_slice(\"rain-core-3a\")), |_| => 10)\n"
        "    if bytes_len(read digest) != 64 {\n"
        "        return err(11)\n"
        "    }\n"
        "    let hdr = FrameHdr { magic: u32(0x5241494e), seq: u16(7), score: f32(2.5) }\n"
        "    let wbytes = try wire_to_bytes(hdr)\n"
        "    let ws = try bytes_slice(read wbytes, 0, bytes_len(read wbytes))\n"
        "    let dec_hdr = try wire_decode(FrameHdr, ws)\n"
        "    if dec_hdr.magic != u32(0x5241494e) or dec_hdr.seq != u16(7) {\n"
        "        return err(12)\n"
        "    }\n"
        "    var tags = try list_new(Bytes, 4)\n"
        "    try list_push(inout tags, \"zeta-long-heap-tag-exceeding-23-bytes\")\n"
        "    try list_push(inout tags, \"alpha\")\n"
        "    Sort.sort_list(inout tags)\n"
        "    var counts = try map_new(Bytes, Int, 4)\n"
        "    _ = try map_put(inout counts, \"ok\", 42)\n"
        "    _ = try map_put(inout counts, \"warn\", 3)\n"
        "    var seen = try set_new(Int, 4)\n"
        "    _ = try set_add(inout seen, 42)\n"
        "    if not set_has(read seen, 42) {\n"
        "        return err(13)\n"
        "    }\n"
        "    let t0 = Telemetry {\n"
        "        id: 18446744073709551600,\n"
        "        ratio: float_fma(1.5, 2.0, 0.25),\n"
        "        gain: f32(1.25),\n"
        "        tags: tags,\n"
        "        counts: counts,\n"
        "    }\n"
        "    let t1 = try map_err(Clone.try_clone(read t0), |_| => 14)\n"
        "    let jbytes = try map_err(Json.to_json(read t1), |_| => 15)\n"
        "    let jslice = try bytes_slice(read jbytes, 0, bytes_len(read jbytes))\n"
        "    let t2 = try map_err(Json.from_json(Telemetry, jslice), |_| => 16)\n"
        "    let jbytes2 = try map_err(Json.to_json(read t2), |_| => 160)\n"
        "    if not bytes_eq(read jbytes, read jbytes2) {\n"
        "        return err(17)\n"
        "    }\n"
        "    let odt = try map_err(\n"
        "        Time.parse_rfc3339(str_slice(\"2026-12-23T18:30:00.250Z\")), |_| => 18\n"
        "    )\n"
        "    if odt.civil.year != 2026 or odt.civil.millisecond != 250 {\n"
        "        return err(19)\n"
        "    }\n"
        "    var rng = Rand.from_seed(u64(20261223))\n"
        "    let pick = try map_err(Rand.range_int(inout rng, 10, 20), |_| => 20)\n"
        "    if pick < 10 or pick >= 20 {\n"
        "        return err(21)\n"
        "    }\n"
        "    let rx = try map_err(Regex.compile(str_slice(\"([a-z]+)-([0-9]+[a-z])\")), |_| => 22)\n"
        "    let hit = try map_err(Regex.is_match(read rx, str_slice(\"phase-3a\")), |_| => 23)\n"
        "    if not hit {\n"
        "        return err(24)\n"
        "    }\n"
        "    var arena_sum = 0\n"
        "    with var ar = try arena_new(Node, 4) {\n"
        "        let h = try arena_push(inout ar, Node { val: 19 })\n"
        "        arena_sum = ar[h].val\n"
        "    } close arena_free(take ar)\n"
        "    var pool_sum = 0\n"
        "    with var pl = try pool_new(Int, 4) {\n"
        "        let ph = try pool_push(inout pl, 23)\n"
        "        pool_sum = try pool_get(read pl, ph)\n"
        "    } close pool_free(take pl)\n"
        "    let ci = try cast_checked(Int, t2.ratio * 4.0)\n"
        "    return ok(arena_sum +% pool_sum +% ci)\n"
        "}\n"
        "\n"
        "export fn pure_core_run() -> Int {\n"
        "    match exercise_inner() {\n"
        "        ok(v) => { return v }\n"
        "        err(code) => { return 0 -% code }\n"
        "    }\n"
        "}\n"
        "\n"
        "export fn pure_core_emit_prints() -> Unit {\n"
        "    print_int(-42)\n"
        "    print_float(3.25)\n"
        "    let msg = \"freestanding-ok\"\n"
        "    bytes_print(read msg)\n"
        "}\n"
        "\n"
        "export fn pure_core_div_trap(a: Int, b: Int) -> Int with Panic {\n"
        "    return a / b\n"
        "}\n"
        "\n"
        "export fn pure_core_add_trap(a: Int, b: Int) -> Int with Panic {\n"
        "    return a + b\n"
        "}\n",
        encoding="utf-8",
    )

    all_iface_flags: List[str] = []
    for _, mname, _ in std_plan:
        all_iface_flags += ["-I", str(iface_dir / f"{mname}.raini")]
    lib_c = obj_dir / "pure_core_mod.c"
    lib_h = obj_dir / "pure_core_mod.h"
    lib_o = obj_dir / "pure_core_mod.o"
    emit_res = run_cmd(
        [
            str(rainc),
            "emit-c",
            "--mode",
            "lib",
            "--emit-header",
            str(lib_h),
            *all_iface_flags,
            str(pure_lib),
            "-o",
            str(lib_c),
        ]
    )
    assert emit_res.returncode == 0, f"emit-c --mode lib failed:\n{emit_res.stderr}"

    comp_lib = run_cmd(
        [
            cc,
            "-std=c17",
            "-ffreestanding",
            "-DRAIN_FREESTANDING",
            "-fno-math-errno",
            "-ffp-contract=off",
            "-ffunction-sections",
            "-fdata-sections",
            *fs_inc,
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-function",
            "-I",
            str(REPO / "runtime"),
            "-c",
            str(lib_c),
            "-o",
            str(lib_o),
        ]
    )
    assert comp_lib.returncode == 0, (
        f"freestanding compile of emitted pure_core_mod.c failed:\n{comp_lib.stderr}"
    )

    driver_c = td / "driver_core_only.c"
    driver_bin = td / "driver_core_only"
    driver_c.write_text(
        "#include \"rain_rt_core.h\"\n"
        f"#include \"{lib_h.name}\"\n"
        "#include <assert.h>\n"
        "#include <setjmp.h>\n"
        "#include <stdio.h>\n"
        "#include <stdlib.h>\n"
        "#include <string.h>\n"
        "\n"
        "static size_t g_alloc_calls = 0;\n"
        "static size_t g_free_calls = 0;\n"
        "static int64_t g_live_blocks = 0;\n"
        "static char g_print_buf[256];\n"
        "static size_t g_print_len = 0;\n"
        "static jmp_buf g_trap_jb;\n"
        "static int64_t g_trap_code = 0;\n"
        "\n"
        "static void *hook_alloc(size_t sz) {\n"
        "    g_alloc_calls++;\n"
        "    g_live_blocks++;\n"
        "    void *p = malloc(sz == 0 ? 1 : sz);\n"
        "    assert(((uintptr_t)p & 7u) == 0u);\n"
        "    return p;\n"
        "}\n"
        "static void *hook_realloc(void *ptr, size_t nsz) {\n"
        "    if (ptr == NULL) return hook_alloc(nsz);\n"
        "    return realloc(ptr, nsz == 0 ? 1 : nsz);\n"
        "}\n"
        "static void hook_free(void *ptr) {\n"
        "    if (ptr != NULL) {\n"
        "        g_free_calls++;\n"
        "        g_live_blocks--;\n"
        "        free(ptr);\n"
        "    }\n"
        "}\n"
        "static uint64_t hook_seed(void) { return 0x0123456789abcdefULL; }\n"
        "static void hook_print(const uint8_t *data, uint32_t len) {\n"
        "    assert(g_print_len + len < sizeof(g_print_buf));\n"
        "    memcpy(g_print_buf + g_print_len, data, len);\n"
        "    g_print_len += len;\n"
        "    g_print_buf[g_print_len] = '\\0';\n"
        "}\n"
        "static void hook_trap(int64_t code) {\n"
        "    g_trap_code = code;\n"
        "    longjmp(g_trap_jb, 1);\n"
        "}\n"
        "\n"
        "int main(void) {\n"
        "    static uint8_t raw_arena[262144 + 32];\n"
        "    rain_core_init_bump_arena(raw_arena + 3, 262144);\n"
        "    void *p1 = rain_core_malloc(7);\n"
        "    void *p2 = rain_core_malloc(19);\n"
        "    assert(p1 != NULL && p2 != NULL);\n"
        "    assert(((uintptr_t)p1 & 15u) == 0u);\n"
        "    assert(((uintptr_t)p2 & 15u) == 0u);\n"
        "    rain_core_reset_bump_arena();\n"
        "    assert(rain_core_bump_used() == 0u);\n"
        "    int64_t res = pure_core_run();\n"
        "    assert(res == 55);\n"
        "    assert(rain_core_bump_used() > 0u);\n"
        "\n"
        "    static uint8_t tiny_arena[128];\n"
        "    rain_core_init_bump_arena(tiny_arena, sizeof(tiny_arena));\n"
        "    int64_t oom_res = pure_core_run();\n"
        "    assert(oom_res < 0);\n"
        "    rain_core_init_bump_arena(NULL, 0);\n"
        "\n"
        "    Rain_CoreHooks hooks = {\n"
        "        .alloc_fn = hook_alloc,\n"
        "        .realloc_fn = hook_realloc,\n"
        "        .free_fn = hook_free,\n"
        "        .trap_fn = hook_trap,\n"
        "        .seed_fn = hook_seed,\n"
        "        .print_fn = hook_print,\n"
        "    };\n"
        "    rain_core_set_hooks(&hooks);\n"
        "    assert(rain_core_get_hooks()->seed_fn == hook_seed);\n"
        "    int64_t hres = pure_core_run();\n"
        "    assert(hres == 55);\n"
        "    assert(g_alloc_calls > 5u);\n"
        "    assert(g_free_calls > 5u);\n"
        "    assert(g_live_blocks == 0);\n"
        "\n"
        "    pure_core_emit_prints();\n"
        "    assert(strcmp(g_print_buf, \"-42\\n3.25\\nfreestanding-ok\\n\") == 0);\n"
        "\n"
        "    g_trap_code = 0;\n"
        "    if (setjmp(g_trap_jb) == 0) {\n"
        "        (void)pure_core_div_trap(10, 0);\n"
        "        assert(0);\n"
        "    }\n"
        "    assert(g_trap_code == 90);\n"
        "\n"
        "    g_trap_code = 0;\n"
        "    if (setjmp(g_trap_jb) == 0) {\n"
        "        (void)pure_core_add_trap(INT64_MAX, 1);\n"
        "        assert(0);\n"
        "    }\n"
        "    assert(g_trap_code == 91);\n"
        "    rain_core_set_hooks(NULL);\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )

    gc_flag = "-Wl,-dead_strip" if sys.platform == "darwin" else "-Wl,--gc-sections"
    link_res = run_cmd(
        [
            cc,
            "-std=c17",
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            gc_flag,
            "-I",
            str(REPO / "runtime"),
            "-I",
            str(obj_dir),
            str(driver_c),
            str(lib_o),
            *[str(p) for p in std_objs],
            str(core_arc),
            "-o",
            str(driver_bin),
        ]
    )
    assert link_res.returncode == 0, (
        f"linking pure freestanding Rain objects solely with librain_rt_core.a failed:\n{link_res.stderr}"
    )
    exec_res = run_cmd([str(driver_bin)])
    assert exec_res.returncode == 0, (
        f"driver_core_only execution failed:\n{exec_res.stdout}\n{exec_res.stderr}"
    )
    print("PASS [Phase 3A end-to-end freestanding Rain + bump arena + Rain_CoreHooks]")


def test_pure_c17_ieee754_math_and_locale_independent_float_io(td: pathlib.Path) -> None:
    cc = rain_cli.find_cc()
    core_arc = td / "librain_rt_core_flt.a"
    rain_cli.build_core_runtime_archive_to(core_arc, REPO / "runtime", cc, release=True)

    c_src = td / "ieee_diff.c"
    c_bin = td / "ieee_diff"
    c_src.write_text(
        "#define RAIN_FREESTANDING 1\n"
        "#include \"rain_rt_core.h\"\n"
        "#include <assert.h>\n"
        "#include <locale.h>\n"
        "#include <math.h>\n"
        "#include <stdio.h>\n"
        "#include <stdlib.h>\n"
        "#include <string.h>\n"
        "\n"
        "static uint64_t dbits(double x) {\n"
        "    if (isnan(x)) return 0x7ff8000000000000ULL;\n"
        "    uint64_t u = 0; memcpy(&u, &x, 8); return u;\n"
        "}\n"
        "static double dfrom(uint64_t u) { double d = 0; memcpy(&d, &u, 8); return d; }\n"
        "static uint32_t fbits(float x) {\n"
        "    if (isnan(x)) return 0x7fc00000U;\n"
        "    uint32_t u = 0; memcpy(&u, &x, 4); return u;\n"
        "}\n"
        "static float ffrom(uint32_t u) { float f = 0; memcpy(&f, &u, 4); return f; }\n"
        "static uint64_t rng = 0x5241494e33414650ULL;\n"
        "static uint64_t next_u64(void) {\n"
        "    rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng;\n"
        "}\n"
        "static void *no_malloc_allowed(size_t sz) { (void)sz; abort(); }\n"
        "\n"
        "int main(void) {\n"
        "    static const double edge[] = {\n"
        "        0.0, -0.0, 1.0, -1.0, 0.5, -0.5, 1.5, -1.5, 2.5, -2.5,\n"
        "        5e-324, -5e-324, 2.2250738585072014e-308, 2.2250738585072009e-308,\n"
        "        1.7976931348623157e308, -1.7976931348623157e308, 0.1, 0.2, 0.3,\n"
        "        3.14159265358979323846, INFINITY, -INFINITY, NAN\n"
        "    };\n"
        "    size_t ne = sizeof(edge) / sizeof(edge[0]);\n"
        "    for (size_t i = 0; i < ne; i++) {\n"
        "        assert(dbits(rain_core_trunc(edge[i])) == dbits(trunc(edge[i])));\n"
        "        assert(dbits(rain_core_floor(edge[i])) == dbits(floor(edge[i])));\n"
        "        assert(dbits(rain_core_ceil(edge[i])) == dbits(ceil(edge[i])));\n"
        "        float fv = (float)edge[i];\n"
        "        assert(fbits(rain_core_truncf(fv)) == fbits(truncf(fv)));\n"
        "        assert(fbits(rain_core_floorf(fv)) == fbits(floorf(fv)));\n"
        "        assert(fbits(rain_core_ceilf(fv)) == fbits(ceilf(fv)));\n"
        "        for (size_t j = 0; j < ne; j++) {\n"
        "            for (size_t k = 0; k < ne; k++) {\n"
        "                assert(dbits(rain_core_fma(edge[i], edge[j], edge[k])) ==\n"
        "                       dbits(fma(edge[i], edge[j], edge[k])));\n"
        "                float fa = (float)edge[i], fb = (float)edge[j], fc = (float)edge[k];\n"
        "                assert(fbits(rain_core_fmaf(fa, fb, fc)) == fbits(fmaf(fa, fb, fc)));\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    for (int t = 0; t < 4000; t++) {\n"
        "        double a = dfrom(next_u64()), b = dfrom(next_u64()), c = dfrom(next_u64());\n"
        "        assert(dbits(rain_core_fma(a, b, c)) == dbits(fma(a, b, c)));\n"
        "        float fa = ffrom((uint32_t)next_u64());\n"
        "        float fb = ffrom((uint32_t)next_u64());\n"
        "        float fc = ffrom((uint32_t)next_u64());\n"
        "        assert(fbits(rain_core_fmaf(fa, fb, fc)) == fbits(fmaf(fa, fb, fc)));\n"
        "    }\n"
        "\n"
        "    Rain_CoreHooks zero_alloc = { .alloc_fn = no_malloc_allowed };\n"
        "    rain_core_set_hooks(&zero_alloc);\n"
        "    char long_dec[1205];\n"
        "    long_dec[0] = '0'; long_dec[1] = '.';\n"
        "    memset(long_dec + 2, '0', 300);\n"
        "    long_dec[302] = '1'; long_dec[303] = '2'; long_dec[304] = '5';\n"
        "    memset(long_dec + 305, '0', 895);\n"
        "    long_dec[1200] = '\\0';\n"
        "    Rain_Slice lsl = { .ptr = (const uint8_t *)long_dec, .len = 1200u };\n"
        "    RainRes_Float64_Int lpr = rain_slice_parse_float(lsl);\n"
        "    assert(lpr.is_ok && dbits(lpr.ok) == dbits(strtod(long_dec, NULL)));\n"
        "    rain_core_set_hooks(NULL);\n"
        "\n"
        "    static uint8_t bump[65536];\n"
        "    rain_core_init_bump_arena(bump, sizeof(bump));\n"
        "    for (int t = 0; t < 2000; t++) {\n"
        "        rain_core_reset_bump_arena();\n"
        "        double v = dfrom(next_u64());\n"
        "        if (isfinite(v)) {\n"
        "            Rain_ByteBuf b = {0};\n"
        "            assert(rain_buf_append_json_float(&b, v).is_ok);\n"
        "            Rain_Slice s = { .ptr = b.data, .len = b.len };\n"
        "            RainRes_Float64_Int pr = rain_slice_parse_float(s);\n"
        "            double exp = (v == 0.0) ? 0.0 : v;\n"
        "            assert(pr.is_ok && dbits(pr.ok) == dbits(exp));\n"
        "        }\n"
        "        float fv = ffrom((uint32_t)next_u64());\n"
        "        if (isfinite(fv)) {\n"
        "            Rain_ByteBuf b = {0};\n"
        "            assert(rain_buf_append_json_f32(&b, fv).is_ok);\n"
        "            Rain_Slice s = { .ptr = b.data, .len = b.len };\n"
        "            RainRes_f32_Int pf = rain_slice_parse_f32(s);\n"
        "            RainRes_Float64_Int pd = rain_slice_parse_float(s);\n"
        "            float fexp = (fv == 0.0f) ? 0.0f : fv;\n"
        "            assert(pf.is_ok && fbits(pf.ok) == fbits(fexp));\n"
        "            assert(pd.is_ok && fbits((float)pd.ok) == fbits(fexp));\n"
        "        }\n"
        "    }\n"
        "\n"
        "    static const char *locales[] = {\n"
        "        \"de_DE.UTF-8\", \"de_DE.utf8\", \"fr_FR.UTF-8\", \"fr_FR.utf8\", NULL\n"
        "    };\n"
        "    for (int i = 0; locales[i] != NULL; i++) {\n"
        "        if (setlocale(LC_NUMERIC, locales[i]) != NULL) break;\n"
        "    }\n"
        "    rain_core_reset_bump_arena();\n"
        "    Rain_Slice dot = { .ptr = (const uint8_t *)\"3.25\", .len = 4u };\n"
        "    Rain_Slice comma = { .ptr = (const uint8_t *)\"3,25\", .len = 4u };\n"
        "    RainRes_Float64_Int ok_dot = rain_slice_parse_float(dot);\n"
        "    RainRes_Float64_Int bad_comma = rain_slice_parse_float(comma);\n"
        "    assert(ok_dot.is_ok && ok_dot.ok == 3.25);\n"
        "    assert(!bad_comma.is_ok);\n"
        "    Rain_ByteBuf jb = {0};\n"
        "    assert(rain_buf_append_json_float(&jb, 3.25).is_ok);\n"
        "    assert(jb.len == 4u && memcmp(jb.data, \"3.25\", 4u) == 0);\n"
        "    setlocale(LC_NUMERIC, \"C\");\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )

    comp = run_cmd(
        [
            cc,
            "-std=c17",
            "-O2",
            "-fno-math-errno",
            "-ffp-contract=off",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-I",
            str(REPO / "runtime"),
            str(c_src),
            str(core_arc),
            "-lm",
            "-o",
            str(c_bin),
        ]
    )
    assert comp.returncode == 0, f"ieee_diff compile failed:\n{comp.stderr}"
    run_res = run_cmd([str(c_bin)])
    assert run_res.returncode == 0, f"ieee_diff failed:\n{run_res.stdout}\n{run_res.stderr}"
    print("PASS [Phase 3A pure-C17 IEEE-754 math & locale-independent float parse/format parity]")


def test_split_os_and_core_archives_hosted_parity(
    td: pathlib.Path, cache_dir: pathlib.Path
) -> None:
    cc = rain_cli.find_cc()
    rainc = rain_cli.ensure_rainc(cache_dir, sanitize=True)
    os_arc = rain_cli.ensure_os_runtime_archive(cache_dir, release=False, sanitize=True)
    core_arc = rain_cli.ensure_core_runtime_archive(cache_dir, release=False, sanitize=True)

    prog = td / "hosted_split.rain"
    prog.write_text(
        "module HostedSplit\n"
        "fn main() -> Int with Net, Stdio {\n"
        "    with cown total = 0 {\n"
        "        handle Net with Evented {\n"
        "            scope {\n"
        "                spawn [total] {\n"
        "                    match net_loopback_roundtrip(\"split-rt\") {\n"
        "                        ok(b) => {\n"
        "                            let n = bytes_len(read b)\n"
        "                            when (inout total) { total = total +% n }\n"
        "                        }\n"
        "                        err(_) => {}\n"
        "                    }\n"
        "                }\n"
        "                spawn [total] {\n"
        "                    let r = isolate { panic(77) }\n"
        "                    let code = unwrap_err_or(r, 0)\n"
        "                    when (inout total) { total = total +% code }\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "        when (read total) {\n"
        "            print_int(total)\n"
        "        }\n"
        "    }\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    out_c = td / "hosted_split.c"
    out_bin = td / "hosted_split"
    er = run_cmd([str(rainc), "emit-c", "--mode", "bin", str(prog), "-o", str(out_c)])
    assert er.returncode == 0, f"emit-c hosted_split failed:\n{er.stderr}"

    link_flags = [
        "-std=c17",
        "-O1",
        "-g",
        "-ffp-contract=off",
        "-fsanitize=address,undefined",
        "-fno-sanitize=function",
        "-fno-omit-frame-pointer",
        "-I",
        str(REPO / "runtime"),
        str(out_c),
        str(os_arc),
        str(core_arc),
        "-pthread",
        "-lm",
        "-o",
        str(out_bin),
    ]
    lr = run_cmd([cc, *link_flags])
    assert lr.returncode == 0, f"split archive link failed:\n{lr.stderr}"
    rr = run_cmd(
        [str(out_bin)],
        env={"RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1"},
    )
    assert rr.returncode == 0 and rr.stdout.strip() == "85", (
        f"hosted_split unexpected result rc={rr.returncode} out={rr.stdout!r} err={rr.stderr!r}"
    )
    print("PASS [Phase 3A split librain_rt_os.a + librain_rt_core.a sanitized hosted parity]")


def main() -> int:
    cache_env = os.environ.get("RAIN_CACHE_DIR")
    own_cache = cache_env is None
    cache_dir = (
        pathlib.Path(cache_env)
        if cache_env
        else pathlib.Path(tempfile.mkdtemp(prefix="rain-p3a-cache-"))
    )
    td = pathlib.Path(tempfile.mkdtemp(prefix="rain-p3a-work-"))
    try:
        test_freestanding_core_compile_and_zero_undefined_symbols(td)
        test_freestanding_end_to_end_pure_rain_and_hooks(td, cache_dir)
        test_pure_c17_ieee754_math_and_locale_independent_float_io(td)
        test_split_os_and_core_archives_hosted_parity(td, cache_dir)
        print("ALL PHASE 3A CORE RUNTIME SPLIT TESTS PASSED")
        return 0
    finally:
        shutil.rmtree(td, ignore_errors=True)
        if own_cache:
            shutil.rmtree(cache_dir, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
