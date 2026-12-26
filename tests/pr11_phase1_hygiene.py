import json
import os
from pathlib import Path
import re
import runpy
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CLI = [sys.executable, "-B", str(ROOT / "tools" / "rain.py")]


def run_json(*args, env=None):
    merged = os.environ.copy()
    if env:
        merged.update(env)
    r = subprocess.run(args, cwd=ROOT, env=merged, text=True, capture_output=True, timeout=180)
    assert r.stdout.strip(), (args, r.returncode, r.stderr)
    data = json.loads(r.stdout)
    assert (r.returncode == 0) == data["ok"], (args, data, r.stderr)
    return data


def measure_rainc(rainc: str) -> None:
    devnull = os.open(os.devnull, os.O_WRONLY)
    try:
        pid = os.posix_spawn(
            rainc,
            [rainc, "check", str(ROOT / "examples" / "fibonacci.rain")],
            os.environ,
            file_actions=[(os.POSIX_SPAWN_DUP2, devnull, 1), (os.POSIX_SPAWN_DUP2, devnull, 2)],
        )
    finally:
        os.close(devnull)
    _, status, ru = os.wait4(pid, 0)
    assert os.WIFEXITED(status) and os.WEXITSTATUS(status) == 0, status
    rss_kib = ru.ru_maxrss // 1024 if sys.platform == "darwin" else ru.ru_maxrss
    print(json.dumps([rss_kib, ru.ru_minflt]))


def check_arena_high_water(cache_dir: Path, td: Path) -> None:
    driver = runpy.run_path(str(ROOT / "tools" / "rain.py"))
    rainc = driver["ensure_rainc"](cache_dir, sanitize=False)
    rss_kib, minflt = json.loads(subprocess.check_output(
        [sys.executable, "-B", "-S", __file__, "--measure-rainc", str(rainc)],
    ))
    assert rss_kib < 32768, f"rainc RSS regressed: {rss_kib} KiB >= 32768 KiB"
    assert minflt < 1500, f"rainc minor page faults regressed: {minflt} >= 1500"

    rainc_san = driver["ensure_rainc"](cache_dir, sanitize=True)
    multi = td / "scratch_reuse.rain"
    lines = ["module ScratchReuse"]
    for i in range(40):
        lines.append(f"pub const C_{i}: Int = {i} * 3 + 1")
    for i in range(30):
        lines.append(f"pub fn f_{i}(n: Int) -> Int {{")
        lines.append(f"    var acc = C_{i}")
        lines.append("    if n >= 0 and n <= 100 {")
        lines.append("        var k = 0")
        lines.append("        while k < n {")
        lines.append("            acc +%= k")
        lines.append("            k += 1")
        lines.append("        }")
        lines.append("    }")
        lines.append("    return acc")
        lines.append("}")
    lines.append("fn main() -> Int { return f_29(10) }")
    multi.write_text("\n".join(lines) + "\n")

    san_env = os.environ.copy()
    san_env["UBSAN_OPTIONS"] = "halt_on_error=1"
    for args in (
        [str(rainc_san), "check", "--json", str(multi)],
        [str(rainc_san), "iface", str(multi), "-o", str(td / "ScratchReuse.raini")],
        [str(rainc_san), "emit-c", str(multi), "-o", str(td / "scratch.c")],
    ):
        r = subprocess.run(args, cwd=ROOT, env=san_env, text=True, capture_output=True, timeout=60)
        assert r.returncode == 0, (args, r.stdout, r.stderr)
    print(f"PASS [Phase 1 arena high-water] rainc RSS={rss_kib} KiB, minflt={minflt} + ASan reuse")


def check_builtin_registry_parity(cache_dir: Path, td: Path) -> None:
    reg_src = (ROOT / "src" / "builtin_reg.c").read_text()
    rt_hdr = (
        (ROOT / "runtime" / "rain_rt_core.h").read_text()
        + "\n"
        + (ROOT / "runtime" / "rain_rt.h").read_text()
    )
    start = reg_src.index("BUILTIN_SPECS[] = {")
    end = reg_src.index("};", start)
    body = reg_src[start:end]

    entries = re.findall(
        r'\{"([a-z0-9_]+)",\s*([^,]+),\s*([^,]+),\s*(\d+)u,\s*\{([^}]*)\},\s*([^,]+),\s*\{([^}]*)\}',
        body,
    )
    assert len(entries) >= 170, f"unexpectedly few BUILTIN_SPECS entries: {len(entries)}"
    seen = set()
    rt_sigs = {}
    for m in re.finditer(
        r'(?:static\s+inline\s+|extern\s+|)[\w\s\*]+\s+rain_([a-z0-9_]+)\s*\(([^)]*)\)',
        rt_hdr,
    ):
        rt_sigs[m.group(1)] = " ".join(m.group(2).split())

    checked_rt = 0
    for name, _eff, flags, arity_s, modes_s, _ret, args_s in entries:
        assert name not in seen, f"duplicate builtin in BUILTIN_SPECS: {name}"
        seen.add(name)
        arity = int(arity_s)
        assert arity <= 4, (name, arity)
        if "F_POLY" in flags:
            continue
        assert name in rt_sigs, f"monomorphic builtin missing in runtime/rain_rt.h: rain_{name}"
        raw_params = rt_sigs[name]
        c_params = [] if raw_params in ("", "void") else [p.strip() for p in raw_params.split(",")]
        assert len(c_params) == arity, (name, arity, c_params)
        modes = [m.strip() for m in modes_s.split(",") if m.strip()]
        atypes = [a.strip() for a in args_s.split(",") if a.strip() and a.strip() != "NULL"]
        assert len(atypes) == arity, (name, arity, atypes)
        for i in range(arity):
            mode = modes[i] if i < len(modes) else "M_R"
            ty = atypes[i]
            want_ptr = mode != "M_T" and ty not in (
                "&TY_INT", "&TY_FLOAT64", "&TY_BOOL", "&TY_ANY_SLICE",
                "&TY_U8", "&TY_U16", "&TY_U32", "&TY_U64",
                "&TY_I8", "&TY_I16", "&TY_I32", "&TY_F32",
            )
            got_ptr = "*" in c_params[i]
            assert want_ptr == got_ptr, (name, i, ty, mode, c_params[i])
        checked_rt += 1

    env = {"RAIN_CACHE_DIR": str(cache_dir)}
    neg_cases = [
        ("R501", "module T\nfn f() -> Int { return clock_now_ms() }\n"),
        ("R501", "module T\nfn f() -> Result(Int, Int) { return dir_create(\"x\") }\n"),
        ("R606", "module T\nfn f() -> Unit with Clock {\n    with cown c = 1 {\n        when (read c) { clock_sleep_ms(1) }\n    }\n}\n"),
        ("R309", "module T\nfn f() -> Int { return bytes_len(\"a\", \"b\") }\n"),
        ("R302", "module T\nfn f() -> Result(Unit, Int) { return bytes_push_byte(inout \"a\", 1) }\n"),
        ("R303", "module T\nfn f() -> Int { return bytes_len(42) }\n"),
        ("R501", "module T\nfn f(s: take TcpStream) -> Unit {\n    with x = s { } close tcp_close_stream(take x)\n}\n"),
        ("R606", "module T\nfn f(f0: take File) -> Unit with Files {\n    with cown c = 1 {\n        when (read c) {\n            with x = f0 { } close file_close(take x)\n        }\n    }\n}\n"),
    ]
    for idx, (want_code, src) in enumerate(neg_cases):
        p = td / f"reg_neg_{idx}.rain"
        p.write_text(src)
        res = run_json(*CLI, "check", "--json", p, env=env)
        codes = [d["code"] for d in res["diagnostics"]]
        assert not res["ok"] and want_code in codes, (idx, want_code, res)

    pos = td / "reg_pos.rain"
    pos.write_text(
        "module T\n"
        "fn main() -> Result(Int, Int) {\n"
        "    with var b = try buf_new(16) {\n"
        "        try buf_push_byte(inout b, 65)\n"
        "        let n = buf_len(read b)\n"
        "        if n != 1 { return err(1) }\n"
        "    } close buf_free(take b)\n"
        "    return ok(0)\n"
        "}\n"
    )
    pres = run_json(*CLI, "check", "--json", pos, env=env)
    assert pres["ok"], pres
    print(f"PASS [Phase 1 builtin registry] {len(seen)} unique specs, {checked_rt} runtime ABI matches, {len(neg_cases)} negative checks")


def check_module_layout_and_filenames() -> None:
    driver = runpy.run_path(str(ROOT / "tools" / "rain.py"))
    src_actual = sorted(p.name for p in (ROOT / "src").glob("*.[ch]"))
    rt_actual = sorted(p.name for p in (ROOT / "runtime").glob("*.[ch]"))
    assert sorted(driver["SRC_NAMES"]) == src_actual, (driver["SRC_NAMES"], src_actual)
    assert sorted(driver["ALL_RUNTIME_NAMES"]) == rt_actual, (
        driver["ALL_RUNTIME_NAMES"],
        rt_actual,
    )
    assert "emit_iface.c" in src_actual and "builtin_reg.c" in src_actual
    assert not (ROOT / "stage1").exists(), "stage1/ should be removed in Phase 1"
    versioned = [n for n in src_actual + rt_actual if re.search(r"_v0\d", n)]
    assert not versioned, f"version-stamped C filenames remain: {versioned}"
    print(f"PASS [Phase 1 module layout] {len(src_actual)} src + {len(rt_actual)} runtime files, 0 versioned names, 0 stage1/")


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="rain-p1-hygiene-") as tmp:
        td = Path(tmp)
        cache_dir = Path(os.environ.get("RAIN_CACHE_DIR", str(td / "cache")))
        cache_dir.mkdir(parents=True, exist_ok=True)
        check_arena_high_water(cache_dir, td)
        check_builtin_registry_parity(cache_dir, td)
        check_module_layout_and_filenames()


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "--measure-rainc":
        measure_rainc(sys.argv[2])
    else:
        main()
