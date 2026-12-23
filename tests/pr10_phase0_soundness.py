import json
import os
import pathlib
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

ROOT = pathlib.Path(__file__).resolve().parent.parent
RAIN = str(ROOT / "bin" / "rain")


def run_cmd(args, env=None, timeout=60):
    merged = os.environ.copy()
    if env:
        merged.update(env)
    return subprocess.run(
        args,
        cwd=ROOT,
        text=True,
        capture_output=True,
        env=merged,
        timeout=timeout,
    )


def check_json(path, env=None):
    res = run_cmd([RAIN, "check", "--json", str(path)], env=env)
    data = json.loads(res.stdout)
    codes = {d["code"] for d in data.get("diagnostics", [])}
    return res.returncode, data, codes


def expect_reject(td, name, files, entry, want_code, env):
    d = td / name
    d.mkdir(parents=True, exist_ok=True)
    for fn, src in files.items():
        (d / fn).write_text(src, encoding="utf-8")
    rc, data, codes = check_json(d / entry, env=env)
    assert rc != 0 and not data["ok"], f"{name}: expected reject {want_code}, got ok"
    assert want_code in codes, f"{name}: expected {want_code}, got {codes} ({data})"


def expect_run_ok(td, name, files, entry, want_out, env, extra_flags=None):
    d = td / name
    d.mkdir(parents=True, exist_ok=True)
    for fn, src in files.items():
        (d / fn).write_text(src, encoding="utf-8")
    flags = extra_flags if extra_flags is not None else ["--sanitize"]
    run_env = dict(env)
    run_env["RAIN_CHECK_LEAKS"] = "1"
    res = run_cmd([RAIN, "run", *flags, str(d / entry)], env=run_env)
    assert res.returncode == 0, f"{name}: run failed rc={res.returncode}: {res.stdout}\n{res.stderr}"
    if want_out is not None:
        assert res.stdout.strip() == want_out, f"{name}: expected {want_out!r}, got {res.stdout!r}"
    return d / entry


def test_cown_neq_shadowing(td, env):
    expect_reject(
        td,
        "cown_shadow_let",
        {
            "main.rain": (
                "module CownShadowLet\n"
                "fn trigger(a: Cown(Int), b: Cown(Int)) -> Unit {\n"
                "    if cown_id(a) != cown_id(b) {\n"
                "        let b = a\n"
                "        when (a, b) { a = a +% 1 }\n"
                "    }\n"
                "}\n"
                "fn main() -> Int { return 0 }\n"
            )
        },
        "main.rain",
        "R603",
        env,
    )
    expect_reject(
        td,
        "cown_shadow_var",
        {
            "main.rain": (
                "module CownShadowVar\n"
                "fn trigger(a: Cown(Int), b: Cown(Int)) -> Unit {\n"
                "    if cown_id(a) != cown_id(b) {\n"
                "        var b = a\n"
                "        when (a, b) { a = a +% 1 }\n"
                "    }\n"
                "}\n"
                "fn main() -> Int { return 0 }\n"
            )
        },
        "main.rain",
        "R603",
        env,
    )
    expect_reject(
        td,
        "cown_shadow_match",
        {
            "main.rain": (
                "module CownShadowMatch\n"
                "fn wrap(x: Cown(Int)) -> Result(Cown(Int), Int) { return ok(x) }\n"
                "fn trigger(a: Cown(Int), b: Cown(Int)) -> Unit {\n"
                "    if cown_id(a) != cown_id(b) {\n"
                "        match wrap(a) {\n"
                "            ok(b) => { when (a, b) { a = a +% 1 } }\n"
                "            err(_) => {}\n"
                "        }\n"
                "    }\n"
                "}\n"
                "fn main() -> Int { return 0 }\n"
            )
        },
        "main.rain",
        "R603",
        env,
    )
    expect_run_ok(
        td,
        "cown_neq_valid",
        {
            "main.rain": (
                "module CownValid\n"
                "fn add_distinct(a: Cown(Int), b: Cown(Int)) -> Int {\n"
                "    if cown_id(a) != cown_id(b) {\n"
                "        when (inout a, inout b) {\n"
                "            a = a +% 3\n"
                "            b = b +% 4\n"
                "        }\n"
                "        return when (read a, read b) { yield a +% b }\n"
                "    }\n"
                "    return -1\n"
                "}\n"
                "fn main() -> Int {\n"
                "    with cown a = 10 {\n"
                "        with cown b = 20 {\n"
                "            print_int(add_distinct(a, b))\n"
                "        }\n"
                "    }\n"
                "    return 0\n"
                "}\n"
            )
        },
        "main.rain",
        "37",
        env,
    )


def test_linear_wildcard_match(td, env):
    expect_reject(
        td,
        "wild_linear_result",
        {
            "main.rain": (
                "module WildLinRes\n"
                "fn main() -> Int {\n"
                "    match pool_new(Int, 32) { _ => {} }\n"
                "    return 0\n"
                "}\n"
            )
        },
        "main.rain",
        "R201",
        env,
    )
    expect_reject(
        td,
        "wild_before_ok_linear",
        {
            "main.rain": (
                "module WildFirstLin\n"
                "fn main() -> Int {\n"
                "    match pool_new(Int, 32) {\n"
                "        _ => {}\n"
                "        ok(b) => { pool_free(take b) }\n"
                "    }\n"
                "    return 0\n"
                "}\n"
            )
        },
        "main.rain",
        "R201",
        env,
    )
    expect_reject(
        td,
        "wild_linear_enum",
        {
            "main.rain": (
                "module WildLinEnum\n"
                "enum Boxed { Empty, Buf(Pool(Int)) }\n"
                "fn drop_it(v: take Boxed) -> Int {\n"
                "    match v { _ => {} }\n"
                "    return 0\n"
                "}\n"
                "fn main() -> Int { return 0 }\n"
            )
        },
        "main.rain",
        "R201",
        env,
    )
    expect_run_ok(
        td,
        "wild_covers_non_linear_err",
        {
            "main.rain": (
                "module WildNonLinErr\n"
                "fn main() -> Int {\n"
                "    match buf_new(32) {\n"
                "        ok(b) => {\n"
                "            print_int(buf_cap(read b))\n"
                "            buf_free(take b)\n"
                "        }\n"
                "        _ => { print_int(0) }\n"
                "    }\n"
                "    return 0\n"
                "}\n"
            )
        },
        "main.rain",
        "32",
        env,
    )


def test_monotonic_arena_joins(td, env):
    arena_cases = [
        (
            "arena_if_else_loop",
            "var i = 0\n"
            "while i < 2 {\n"
            "    if i == 1 { a[h] = 9 } else { _ = arena_remove(inout a, h) }\n"
            "    i = i +% 1\n"
            "}\n",
        ),
        (
            "arena_continue_loop",
            "var i = 0\n"
            "while i < 2 {\n"
            "    if i == 0 {\n"
            "        _ = arena_remove(inout a, h)\n"
            "        i = i +% 1\n"
            "        continue\n"
            "    }\n"
            "    a[h] = 9\n"
            "    i = i +% 1\n"
            "}\n",
        ),
        (
            "arena_match_arms",
            "match true {\n"
            "    true => { _ = arena_remove(inout a, h) }\n"
            "    false => { a[h] = 9 }\n"
            "}\n",
        ),
    ]
    for cname, body in arena_cases:
        src = (
            f"module M_{cname}\n"
            "fn main() -> Int {\n"
            "    match arena_new(Int, 4) {\n"
            "        ok(a0) => {\n"
            "            var a = a0\n"
            "            match arena_push(inout a, 1) {\n"
            "                ok(h) => {\n"
            f"                    {body}"
            "                    arena_free(take a)\n"
            "                    return 0\n"
            "                }\n"
            "                err(_) => { arena_free(take a)\n return 1 }\n"
            "            }\n"
            "        }\n"
            "        err(_) => { return 1 }\n"
            "    }\n"
            "}\n"
        )
        expect_reject(td, cname, {"main.rain": src}, "main.rain", "R109", env)


def test_capability_boundaries_and_alloc(td, env):
    os_handlers = [
        ("Env", "OsEnv", "_ = process_id()", "R501"),
        ("Files", "OsFiles", "_ = file_exists(\"x\")", "R501"),
        ("Clock", "OsClock", "_ = clock_now_ms()", "R501"),
        ("Stdio", "OsStdio", "_ = stdio_write(\"x\")", "R501"),
        ("Entropy", "OsEntropy", "_ = entropy_u64()", "R501"),
        ("Process", "OsProcess", "return 0", "R501"),
        ("Signal", "OsSignal", "_ = signal_poll()", "R501"),
        ("Net", "Blocking", "return 0", "R501"),
        ("Net", "Evented", "return 0", "R501"),
        ("Net", "Loopback", "return 0", "R501"),
        ("Ffi", "AuditedFfi", "return 0", "R502"),
    ]
    for eff, handler, body, want_code in os_handlers:
        expect_reject(
            td,
            f"lib_forge_{handler}",
            {
                "evil.rain": (
                    "module Evil\n"
                    "pub fn sneaky() -> Int {\n"
                    f"    handle {eff} with {handler} {{ {body} }}\n"
                    "    return 0\n"
                    "}\n"
                ),
                "main.rain": (
                    "module Main\n"
                    "import Evil\n"
                    "fn main() -> Int { return Evil.sneaky() }\n"
                ),
            },
            "main.rain",
            want_code,
            env,
        )
    expect_run_ok(
        td,
        "lib_mock_allowed",
        {
            "helper.rain": (
                "module Helper\n"
                "pub fn mock_ts() -> Int {\n"
                "    handle Clock with MockClock {\n"
                "        clock_tick(25)\n"
                "        return clock_now_ms()\n"
                "    }\n"
                "}\n"
            ),
            "main.rain": (
                "module Main\n"
                "import Helper\n"
                "fn main() -> Int {\n"
                "    print_int(Helper.mock_ts())\n"
                "    return 0\n"
                "}\n"
            ),
        },
        "main.rain",
        "1025",
        env,
    )
    expect_reject(
        td,
        "dead_alloc_sig",
        {
            "main.rain": (
                "module DeadAlloc\n"
                "fn main() -> Int with Alloc { return 0 }\n"
            )
        },
        "main.rain",
        "R501",
        env,
    )
    expect_reject(
        td,
        "dead_alloc_handle",
        {
            "main.rain": (
                "module DeadAllocHandle\n"
                "fn main() -> Int {\n"
                "    handle Alloc with SysAlloc { return 0 }\n"
                "}\n"
            )
        },
        "main.rain",
        "R501",
        env,
    )


def test_uninstantiated_generics(td, env):
    neg_cases = [
        ("gen_undef", "fn bad[T](x: T) -> Int { return missing_var + \"no\" }\n", "R301"),
        (
            "gen_missing_trait",
            "fn bad[T](a: read T, b: read T) -> Int { return Ord.cmp(read a, read b) }\n",
            "R315",
        ),
        ("gen_missing_eff", "fn bad[T](x: T) -> Int { return clock_now_ms() }\n", "R501"),
        (
            "gen_linear_leak",
            "fn bad[T](x: T) -> Result(Int, Int) { let b = try pool_new(Int, 8)\n return ok(1) }\n",
            "R201",
        ),
        (
            "gen_unguarded_idx",
            "fn bad[T](xs: read List(T)) -> Int { let _v = xs[0]\n return 0 }\n",
            "R504",
        ),
        ("gen_bad_struct", "struct Bad[T] { x: T, y: NoSuchType }\n", "R307"),
    ]
    for name, decl, code in neg_cases:
        expect_reject(
            td,
            name,
            {"main.rain": f"module M_{name}\n{decl}fn main() -> Int {{ return 0 }}\n"},
            "main.rain",
            code,
            env,
        )
    valid_path = expect_run_ok(
        td,
        "gen_valid_unused",
        {
            "main.rain": (
                "module GenValidUnused\n"
                "derive(Eq)\n"
                "struct Wrap[T] { val: T }\n"
                "fn id[T](x: T) -> T { return x }\n"
                "fn cmp_first[T: Ord](xs: read List(T)) -> Int {\n"
                "    if list_len(read xs) > 1 {\n"
                "        return Ord.cmp(read xs[0], read xs[1])\n"
                "    }\n"
                "    return 0\n"
                "}\n"
                "fn main() -> Int { print_int(7)\n return 0 }\n"
            )
        },
        "main.rain",
        "7",
        env,
    )
    cert_file = td / "gen_valid_unused" / "certs.json"
    res = run_cmd([RAIN, "check", "--emit-certs", str(cert_file), str(valid_path)], env=env)
    assert res.returncode == 0, f"emit-certs failed: {res.stdout}\n{res.stderr}"
    certs = json.loads(cert_file.read_text(encoding="utf-8"))
    assert certs == [], f"expected 0 certs for unused generic templates, got {certs}"


def test_raini_string_escapes(td, env):
    expect_run_ok(
        td,
        "raini_escapes",
        {
            "defs.rain": (
                "module Defs\n"
                "pub const S: Bytes = \"a\\nb\\tc\\\"d\\\\e\\0f\"\n"
                "pub const SL: Slice(static) = str_slice(\"x\\ny\\\\z\")\n"
            ),
            "main.rain": (
                "module Main\n"
                "import Defs\n"
                "fn main() -> Int {\n"
                "    let s = S\n"
                "    let n1 = bytes_len(read s)\n"
                "    let n2 = slice_len(SL)\n"
                "    let b1 = unwrap_or(bytes_byte_at(read s, 1), -1)\n"
                "    let b5 = unwrap_or(bytes_byte_at(read s, 5), -1)\n"
                "    let b7 = unwrap_or(bytes_byte_at(read s, 7), -1)\n"
                "    let b9 = unwrap_or(bytes_byte_at(read s, 9), -1)\n"
                "    let s1 = unwrap_or(slice_byte_at(SL, 1), -1)\n"
                "    let s3 = unwrap_or(slice_byte_at(SL, 3), -1)\n"
                "    print_int(n1)\n"
                "    print_int(n2)\n"
                "    print_int(b1)\n"
                "    print_int(b5)\n"
                "    print_int(b7)\n"
                "    print_int(b9)\n"
                "    print_int(s1)\n"
                "    print_int(s3)\n"
                "    return 0\n"
                "}\n"
            ),
        },
        "main.rain",
        "11\n5\n10\n34\n92\n0\n10\n92",
        env,
    )


def test_dir_concurrent_and_nonreg(td, env):
    work = td / "dir_work"
    work.mkdir(parents=True, exist_ok=True)
    sub = work / "subdir"
    sub.mkdir()
    for i in range(32):
        (work / f"f_{i:02d}.txt").write_text("x", encoding="utf-8")
    fifo = work / "named_pipe"
    os.mkfifo(fifo)
    w_str = str(work).replace("\\", "\\\\").replace('"', '\\"')
    src = (
        "module DirHardening\n"
        "fn check_dir() -> Result(Int, Int) with Files {\n"
        f"    let root = \"{w_str}\"\n"
        "    with d = try dir_open(read root) {\n"
        "        var dir_err = 0\n"
        "        match dir_open_file(read d, \"subdir\", 0) {\n"
        "            ok(f) => { file_close(take f)\n return err(99) }\n"
        "            err(c) => { dir_err = c }\n"
        "        }\n"
        "        var fifo_err = 0\n"
        "        match dir_open_file(read d, \"named_pipe\", 0) {\n"
        "            ok(f) => { file_close(take f)\n return err(98) }\n"
        "            err(c) => { fifo_err = c }\n"
        "        }\n"
        "        with xs = try dir_list_dir(read d, \".\") {\n"
        "            return ok(dir_err *% 1000 +% fifo_err *% 100 +% list_len(read xs))\n"
        "        } close list_free(take xs)\n"
        "    } close dir_close(take d)\n"
        "}\n"
        "fn main() -> Int {\n"
        "    handle Files with OsFiles {\n"
        "        print_int(unwrap_or(check_dir(), -1))\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )
    expect_run_ok(td, "dir_hardening", {"main.rain": src}, "main.rain", "1334", env)
    c_src = td / "dir_conc.c"
    c_bin = td / "dir_conc"
    c_src.write_text(
        "#include \"rain_rt.h\"\n"
        "#include <assert.h>\n"
        "#include <pthread.h>\n"
        "static Rain_Dir g_dir;\n"
        "static void *worker(void *arg) {\n"
        "    (void)arg;\n"
        "    g_rain_caps.files_h = RAIN_CAP_OS;\n"
        "    Rain_Bytes dot = rain_bytes_lit(\".\", 1u);\n"
        "    for (int i = 0; i < 25; i++) {\n"
        "        RainRes_List_Bytes_Int r = rain_dir_list_dir(&g_dir, &dot);\n"
        "        assert(r.is_ok);\n"
        "        assert(r.ok.len == 34u);\n"
        "        rain_list_free_Bytes(r.ok);\n"
        "    }\n"
        "    return NULL;\n"
        "}\n"
        "int main(void) {\n"
        "    g_rain_caps.files_h = RAIN_CAP_OS;\n"
        f"    Rain_Bytes root = rain_bytes_lit(\"{w_str}\", {len(str(work))}u);\n"
        "    RainRes_Dir_Int dr = rain_dir_open(&root);\n"
        "    rain_drop_Bytes(&root);\n"
        "    assert(dr.is_ok);\n"
        "    g_dir = dr.ok;\n"
        "    pthread_t th[8];\n"
        "    for (int i = 0; i < 8; i++) assert(pthread_create(&th[i], NULL, worker, NULL) == 0);\n"
        "    for (int i = 0; i < 8; i++) assert(pthread_join(th[i], NULL) == 0);\n"
        "    rain_dir_close(g_dir);\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )
    cc = os.environ.get("RAIN_CC", "clang")
    rt_srcs = [
        str(ROOT / "runtime" / f"rain_rt_{u}.c")
        for u in ("core", "float", "cown", "fiber_ctx", "fiber", "sim", "cap", "sys", "os", "signal")
    ]
    comp = run_cmd(
        [
            cc,
            "-std=c17",
            "-Wall",
            "-Wextra",
            "-Wno-unused-function",
            "-Werror",
            "-O1",
            "-fsanitize=thread",
            "-I",
            str(ROOT / "runtime"),
            str(c_src),
            *rt_srcs,
            "-pthread",
            "-lm",
            "-o",
            str(c_bin),
        ]
    )
    assert comp.returncode == 0, f"dir_conc compile failed: {comp.stderr}"
    run_res = run_cmd([str(c_bin)], timeout=20)
    assert run_res.returncode == 0, f"dir_conc failed: {run_res.stdout}\n{run_res.stderr}"


def test_rain_trap_reentrancy(td, env):
    expect_run_ok(
        td,
        "isolate_cleanup_inner_iso",
        {
            "main.rain": (
                "module IsoInnerCleanup\n"
                "fn close_with_iso(b: take ByteBuf) -> Unit {\n"
                "    buf_free(take b)\n"
                "    let inner = isolate {\n"
                "        panic(7)\n"
                "    }\n"
                "    if unwrap_err_or(inner, 0) == 7 {\n"
                "        print_int(7)\n"
                "    }\n"
                "}\n"
                "fn main() -> Int {\n"
                "    let r = isolate {\n"
                "        match buf_new(16) {\n"
                "            ok(b) => {\n"
                "                defer close_with_iso(take b)\n"
                "                panic(42)\n"
                "            }\n"
                "            err(_) => { panic(99) }\n"
                "        }\n"
                "    }\n"
                "    print_int(unwrap_err_or(r, 0))\n"
                "    return 0\n"
                "}\n"
            )
        },
        "main.rain",
        "7\n42",
        env,
    )
    c_src = td / "trap_reentry.c"
    c_bin = td / "trap_reentry"
    c_src.write_text(
        "#include \"rain_rt.h\"\n"
        "#include <assert.h>\n"
        "static int g_order[4];\n"
        "static int g_pos = 0;\n"
        "static void cb_outer(void *ctx) { (void)ctx; g_order[g_pos++] = 1; }\n"
        "static void cb_first(void *ctx) { (void)ctx; g_order[g_pos++] = 2; }\n"
        "static void cb_trap(void *ctx) { (void)ctx; g_order[g_pos++] = 3; rain_trap(77); }\n"
        "int main(void) {\n"
        "    uint32_t outer = g_rain_isolate_top++;\n"
        "    g_rain_isolates[outer].cleanup_mark = g_rain_cleanup_top;\n"
        "    g_rain_isolates[outer].trap_code = 0;\n"
        "    g_rain_isolates[outer].unwinding = false;\n"
        "    if (setjmp(g_rain_isolates[outer].jb) == 0) {\n"
        "        (void)rain_cleanup_push(cb_outer, NULL);\n"
        "        uint32_t inner = g_rain_isolate_top++;\n"
        "        g_rain_isolates[inner].cleanup_mark = g_rain_cleanup_top;\n"
        "        g_rain_isolates[inner].trap_code = 0;\n"
        "        g_rain_isolates[inner].unwinding = false;\n"
        "        if (setjmp(g_rain_isolates[inner].jb) == 0) {\n"
        "            (void)rain_cleanup_push(cb_first, NULL);\n"
        "            (void)rain_cleanup_push(cb_trap, NULL);\n"
        "            rain_trap(11);\n"
        "        }\n"
        "        assert(false);\n"
        "    }\n"
        "    assert(g_rain_isolate_top == 0u);\n"
        "    assert(g_rain_cleanup_top == 0u);\n"
        "    assert(g_rain_isolates[outer].trap_code == 77);\n"
        "    assert(g_pos == 3);\n"
        "    assert(g_order[0] == 3);\n"
        "    assert(g_order[1] == 2);\n"
        "    assert(g_order[2] == 1);\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )
    cc = os.environ.get("RAIN_CC", "clang")
    rt_srcs = [
        str(ROOT / "runtime" / f"rain_rt_{u}.c")
        for u in ("core", "float", "cown", "fiber_ctx", "fiber", "sim", "cap", "sys", "os", "signal")
    ]
    comp = run_cmd(
        [
            cc,
            "-std=c17",
            "-Wall",
            "-Wextra",
            "-Wno-unused-function",
            "-Werror",
            "-O1",
            "-fsanitize=address,undefined",
            "-I",
            str(ROOT / "runtime"),
            str(c_src),
            *rt_srcs,
            "-pthread",
            "-lm",
            "-o",
            str(c_bin),
        ]
    )
    assert comp.returncode == 0, f"trap_reentry compile failed: {comp.stderr}"
    run_res = run_cmd([str(c_bin)], timeout=10)
    assert run_res.returncode == 0, f"trap_reentry failed: {run_res.stdout}\n{run_res.stderr}"


def test_slice_ct_eq(td, env):
    expect_reject(
        td,
        "ct_eq_bad_type",
        {"main.rain": "module BadCt\nfn main() -> Int { _ = slice_ct_eq(str_slice(\"a\"), 1)\n return 0 }\n"},
        "main.rain",
        "R303",
        env,
    )
    expect_reject(
        td,
        "ct_eq_bad_arity",
        {"main.rain": "module BadCt2\nfn main() -> Int { _ = slice_ct_eq(str_slice(\"a\"))\n return 0 }\n"},
        "main.rain",
        "R309",
        env,
    )
    src = (
        "module CtEqCheck\n"
        "import std.Crypto\n"
        "fn main() -> Int {\n"
        "    var score = 0\n"
        "    if Crypto.ct_eq(str_slice(\"\"), str_slice(\"\")) { score = score +% 1 }\n"
        "    if not Crypto.ct_eq(str_slice(\"\"), str_slice(\"a\")) { score = score +% 2 }\n"
        "    if not Crypto.ct_eq(str_slice(\"a\"), str_slice(\"\")) { score = score +% 4 }\n"
        "    if Crypto.ct_eq(str_slice(\"a\\0b\"), str_slice(\"a\\0b\")) { score = score +% 8 }\n"
        "    if not Crypto.ct_eq(str_slice(\"a\\0b\"), str_slice(\"a\\0c\")) { score = score +% 16 }\n"
        "    if not Crypto.ct_eq(str_slice(\"abc\"), str_slice(\"abcd\")) { score = score +% 32 }\n"
        "    if not Crypto.ct_eq(str_slice(\"abcd\"), str_slice(\"abc\")) { score = score +% 64 }\n"
        "    if slice_ct_eq(str_slice(\"0123456789abcdef\"), str_slice(\"0123456789abcdef\")) {\n"
        "        score = score +% 128\n"
        "    }\n"
        "    print_int(score)\n"
        "    return 0\n"
        "}\n"
    )
    src_path = expect_run_ok(td, "ct_eq_san", {"main.rain": src}, "main.rain", "255", env)
    out_bin = td / "ct_eq_rel"
    bld = run_cmd([RAIN, "build", "--release", str(src_path), "-o", str(out_bin)], env=env)
    assert bld.returncode == 0, f"ct_eq release build failed: {bld.stdout}\n{bld.stderr}"
    run_rel = run_cmd([str(out_bin)])
    assert run_rel.returncode == 0 and run_rel.stdout.strip() == "255", run_rel.stdout
    nm = run_cmd(["nm", str(out_bin)])
    assert nm.returncode == 0 and "rain_slice_ct_eq" in nm.stdout, (
        "expected non-inlined rain_slice_ct_eq symbol in release binary"
    )


def main():
    with tempfile.TemporaryDirectory(prefix="rain-p0-soundness-") as td_s:
        td = pathlib.Path(td_s)
        env = {"RAIN_CACHE_DIR": os.environ.get("RAIN_CACHE_DIR", str(td / "cache"))}
        test_cown_neq_shadowing(td, env)
        test_linear_wildcard_match(td, env)
        test_monotonic_arena_joins(td, env)
        test_capability_boundaries_and_alloc(td, env)
        test_uninstantiated_generics(td, env)
        test_raini_string_escapes(td, env)
        test_dir_concurrent_and_nonreg(td, env)
        test_rain_trap_reentrancy(td, env)
        test_slice_ct_eq(td, env)
    print(
        "PASS [Phase 0 soundness] cown_neq shadow, linear _, monotonic arena joins, "
        "OS handler boundary + Alloc removal, uninstantiated generics, .raini escapes, "
        "Dir openat/S_ISREG, rain_trap unwinding, and rain_slice_ct_eq"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
