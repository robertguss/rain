import pathlib
import platform
import shutil
import statistics
import subprocess
import time
from typing import Any, Dict, List, Optional


def timed_run(
    cmd: List[str],
    env: Dict[str, str],
    cwd: pathlib.Path,
    timeout: int = 300,
) -> float:
    t0 = time.perf_counter()
    res = subprocess.run(cmd, cwd=cwd, env=env, text=True, capture_output=True, timeout=timeout)
    dt_ms = (time.perf_counter() - t0) * 1000.0
    if res.returncode != 0:
        raise RuntimeError(f"dx command failed ({res.returncode}): {cmd}\n{res.stdout}\n{res.stderr}")
    return dt_ms


def stripped_kib(exe: pathlib.Path, strip_bin: Optional[str], env: Dict[str, str], is_go: bool) -> float:
    copy_p = exe.with_suffix(".stripped_dx")
    shutil.copy2(exe, copy_p)
    try:
        if not is_go and strip_bin:
            flag = "-x" if platform.system() == "Darwin" else "-s"
            subprocess.run([strip_bin, flag, str(copy_p)], env=env, capture_output=True, timeout=30)
        return round(copy_p.stat().st_size / 1024.0, 1)
    finally:
        copy_p.unlink(missing_ok=True)


def stat_summary(vals: List[float]) -> Dict[str, float]:
    s = sorted(vals)
    q_lo = s[len(s) // 4]
    q_hi = s[(len(s) * 3) // 4]
    return {
        "median_ms": round(statistics.median(s), 2),
        "min_ms": round(s[0], 2),
        "iqr_ms": round(q_hi - q_lo, 2),
    }


def measure_lang_dx(
    lang: str,
    proj_dir: pathlib.Path,
    src_file: pathlib.Path,
    orig_src: str,
    needle: str,
    repl_fmt: str,
    check_cmd: List[str],
    dev_cmd: List[str],
    rel_cmd: List[str],
    out_bin: pathlib.Path,
    env: Dict[str, str],
    strip_bin: Optional[str],
    runs: int,
    has_noop: bool,
) -> Dict[str, Any]:
    timed_run(rel_cmd, env, proj_dir)
    size_kib = stripped_kib(out_bin, strip_bin, env, is_go=(lang == "go"))
    timed_run(dev_cmd, env, proj_dir)
    timed_run(check_cmd, env, proj_dir)

    noop_chk: List[float] = []
    noop_rel: List[float] = []
    if has_noop:
        timed_run(rel_cmd, env, proj_dir)
        timed_run(check_cmd, env, proj_dir)
        for _ in range(runs):
            noop_chk.append(timed_run(check_cmd, env, proj_dir))
            noop_rel.append(timed_run(rel_cmd, env, proj_dir))

    edit_chk: List[float] = []
    edit_dev: List[float] = []
    edit_rel: List[float] = []
    for k in range(runs):
        base = k * 3
        for idx, (bucket, cmd) in enumerate(
            ((edit_chk, check_cmd), (edit_dev, dev_cmd), (edit_rel, rel_cmd))
        ):
            patched = orig_src.replace(needle, repl_fmt.format(base + idx + 1), 1)
            assert patched != orig_src, f"needle not found for {lang}: {needle}"
            src_file.write_text(patched, encoding="utf-8")
            bucket.append(timed_run(cmd, env, proj_dir))

    src_file.write_text(orig_src, encoding="utf-8")
    row: Dict[str, Any] = {
        "edit_check": stat_summary(edit_chk),
        "edit_dev": stat_summary(edit_dev),
        "edit_release": stat_summary(edit_rel),
        "binary_kib": size_kib,
    }
    if has_noop:
        row["noop_check"] = stat_summary(noop_chk)
        row["noop_release"] = stat_summary(noop_rel)
    return row


def run_dx_suite(
    runs: int,
    tmp: pathlib.Path,
    env: Dict[str, str],
    tools: Dict[str, Optional[str]],
    rain_cmd: List[str],
    io_src: Any,
    blood_src: Any,
    allow_cargo: bool,
    allow_blood: bool,
) -> Dict[str, Any]:
    strip_bin = tools.get("strip")
    dx_root = tmp / "dx_suite"
    dx_root.mkdir(parents=True, exist_ok=True)
    out: Dict[str, Any] = {"dx_http_zero_dep": {}, "dx_json_typed": {}}

    http_dir = dx_root / "http"
    http_dir.mkdir()

    r_dir = http_dir / "rain"
    r_dir.mkdir()
    r_file = r_dir / "main.rain"
    r_file.write_text(io_src.HTTP_PARSE_RAIN, encoding="utf-8")
    r_bin = r_dir / "out"
    out["dx_http_zero_dep"]["rain"] = measure_lang_dx(
        "rain", r_dir, r_file, io_src.HTTP_PARSE_RAIN,
        "var iters = 200000", "var iters = 20000{}",
        [*rain_cmd, "check", str(r_file)],
        [*rain_cmd, "build", str(r_file), "-o", str(r_bin)],
        [*rain_cmd, "build", "--release", str(r_file), "-o", str(r_bin)],
        r_bin, env, strip_bin, runs, has_noop=True,
    )

    if tools.get("c17"):
        c_dir = http_dir / "c17"
        c_dir.mkdir()
        c_file = c_dir / "main.c"
        c_file.write_text(io_src.HTTP_PARSE_C, encoding="utf-8")
        c_bin = c_dir / "out"
        cc = tools["c17"]
        assert cc is not None
        out["dx_http_zero_dep"]["c17"] = measure_lang_dx(
            "c17", c_dir, c_file, io_src.HTTP_PARSE_C,
            ": 200000;", ": 20000{};",
            [cc, "-std=c17", "-fsyntax-only", str(c_file)],
            [cc, "-std=c17", "-O0", str(c_file), "-o", str(c_bin)],
            [cc, "-std=c17", "-O3", str(c_file), "-o", str(c_bin)],
            c_bin, env, strip_bin, runs, has_noop=False,
        )

    if tools.get("cpp20"):
        p_dir = http_dir / "cpp20"
        p_dir.mkdir()
        p_file = p_dir / "main.cpp"
        p_file.write_text(io_src.HTTP_PARSE_CPP, encoding="utf-8")
        p_bin = p_dir / "out"
        cxx = tools["cpp20"]
        assert cxx is not None
        out["dx_http_zero_dep"]["cpp20"] = measure_lang_dx(
            "cpp20", p_dir, p_file, io_src.HTTP_PARSE_CPP,
            ": 200000;", ": 20000{};",
            [cxx, "-std=c++20", "-fsyntax-only", str(p_file)],
            [cxx, "-std=c++20", "-O0", str(p_file), "-o", str(p_bin)],
            [cxx, "-std=c++20", "-O3", str(p_file), "-o", str(p_bin)],
            p_bin, env, strip_bin, runs, has_noop=False,
        )

    if tools.get("rust"):
        rs_dir = http_dir / "rust"
        rs_dir.mkdir()
        rs_file = rs_dir / "main.rs"
        rs_file.write_text(io_src.HTTP_PARSE_RS, encoding="utf-8")
        rs_bin = rs_dir / "out"
        rs_meta = rs_dir / "out.rmeta"
        rustc = tools["rust"]
        assert rustc is not None
        out["dx_http_zero_dep"]["rust"] = measure_lang_dx(
            "rust", rs_dir, rs_file, io_src.HTTP_PARSE_RS,
            "unwrap_or(200_000)", "unwrap_or(200_00{})",
            [rustc, "--emit=metadata", str(rs_file), "-o", str(rs_meta)],
            [rustc, str(rs_file), "-o", str(rs_bin)],
            [rustc, "-C", "opt-level=3", str(rs_file), "-o", str(rs_bin)],
            rs_bin, env, strip_bin, runs, has_noop=False,
        )

    if tools.get("zig"):
        z_dir = http_dir / "zig"
        z_dir.mkdir()
        z_file = z_dir / "main.zig"
        z_file.write_text(io_src.HTTP_PARSE_ZIG, encoding="utf-8")
        z_bin = z_dir / "out"
        zig = tools["zig"]
        assert zig is not None
        out["dx_http_zero_dep"]["zig"] = measure_lang_dx(
            "zig", z_dir, z_file, io_src.HTTP_PARSE_ZIG,
            'orelse "200000"', 'orelse "20000{}"',
            [zig, "build-exe", "-fno-emit-bin", "-mcpu=x86_64", str(z_file)],
            [zig, "build-exe", "-ODebug", "-mcpu=x86_64", str(z_file), f"-femit-bin={z_bin}"],
            [zig, "build-exe", "-OReleaseFast", "-mcpu=x86_64", str(z_file), f"-femit-bin={z_bin}"],
            z_bin, env, strip_bin, runs, has_noop=False,
        )

    if tools.get("go"):
        g_dir = http_dir / "go"
        g_dir.mkdir()
        g_file = g_dir / "main.go"
        g_file.write_text(io_src.HTTP_PARSE_GO, encoding="utf-8")
        (g_dir / "go.mod").write_text("module dxhttp\n\ngo 1.22\n", encoding="utf-8")
        g_bin = g_dir / "out"
        gobin = tools["go"]
        assert gobin is not None
        g_env = dict(env, GOAMD64="v1")
        out["dx_http_zero_dep"]["go"] = measure_lang_dx(
            "go", g_dir, g_file, io_src.HTTP_PARSE_GO,
            "var n int64 = 200000", "var n int64 = 20000{}",
            [gobin, "vet", "."],
            [gobin, "build", "-o", str(g_bin), "."],
            [gobin, "build", "-ldflags=-s -w", "-o", str(g_bin), "."],
            g_bin, g_env, strip_bin, runs, has_noop=True,
        )

    if allow_blood and tools.get("blood"):
        b_dir = http_dir / "blood"
        b_dir.mkdir()
        (b_dir / "package.blood").write_text(
            'Package { name: "dx_http", entry: "bench_http.main" }\n', encoding="utf-8"
        )
        b_file = b_dir / "main.blood"
        b_file.write_text(blood_src.HTTP_PARSE_BLOOD, encoding="utf-8")
        b_db = b_dir / ".blood_db"
        b_bin = b_dir / "out"
        blood = tools["blood"]
        assert blood is not None
        b_env = dict(env, BLOOD_CC=env.get("RAIN_CC", "clang"), BLOOD_CPU="generic")
        out["dx_http_zero_dep"]["blood"] = measure_lang_dx(
            "blood", b_dir, b_file, blood_src.HTTP_PARSE_BLOOD,
            "?? 200000 } else { 200000 }", "?? 20000{} }} else {{ 200000 }}",
            [blood, "--db", str(b_db), "check"],
            [blood, "--db", str(b_db), "build", "--dev", "-o", str(b_bin)],
            [blood, "--db", str(b_db), "build", "-o", str(b_bin)],
            b_bin, b_env, strip_bin, runs, has_noop=True,
        )

    json_dir = dx_root / "json"
    json_dir.mkdir()

    rj_dir = json_dir / "rain"
    rj_dir.mkdir()
    rj_file = rj_dir / "main.rain"
    rj_file.write_text(io_src.JSON_RAIN, encoding="utf-8")
    rj_bin = rj_dir / "out"
    out["dx_json_typed"]["rain"] = measure_lang_dx(
        "rain", rj_dir, rj_file, io_src.JSON_RAIN,
        "for r in 0 .. 100", "for r in 0 .. 10{}",
        [*rain_cmd, "check", str(rj_file)],
        [*rain_cmd, "build", str(rj_file), "-o", str(rj_bin)],
        [*rain_cmd, "build", "--release", str(rj_file), "-o", str(rj_bin)],
        rj_bin, env, strip_bin, runs, has_noop=True,
    )

    if allow_cargo and tools.get("cargo"):
        cj_dir = json_dir / "rust_serde"
        (cj_dir / "src").mkdir(parents=True)
        (cj_dir / "Cargo.toml").write_text(io_src.JSON_RS_SERDE_TOML, encoding="utf-8")
        cj_file = cj_dir / "src" / "main.rs"
        cj_file.write_text(io_src.JSON_RS_SERDE, encoding="utf-8")
        cargo = tools["cargo"]
        assert cargo is not None
        timed_run([cargo, "fetch"], env, cj_dir)
        cj_bin = cj_dir / "target" / "release" / "bench_json_serde"
        out["dx_json_typed"]["rust_serde"] = measure_lang_dx(
            "rust_serde", cj_dir, cj_file, io_src.JSON_RS_SERDE,
            "for _ in 0..100", "for _ in 0..10{}",
            [cargo, "check", "--offline"],
            [cargo, "build", "--offline"],
            [cargo, "build", "--release", "--offline"],
            cj_bin, env, strip_bin, runs, has_noop=True,
        )

    if tools.get("zig"):
        zj_dir = json_dir / "zig"
        zj_dir.mkdir()
        zj_file = zj_dir / "main.zig"
        zj_file.write_text(io_src.JSON_ZIG, encoding="utf-8")
        zj_bin = zj_dir / "out"
        zig = tools["zig"]
        assert zig is not None
        out["dx_json_typed"]["zig"] = measure_lang_dx(
            "zig", zj_dir, zj_file, io_src.JSON_ZIG,
            "while (r < 100)", "while (r < 10{})",
            [zig, "build-exe", "-fno-emit-bin", "-mcpu=x86_64", str(zj_file)],
            [zig, "build-exe", "-ODebug", "-mcpu=x86_64", str(zj_file), f"-femit-bin={zj_bin}"],
            [zig, "build-exe", "-OReleaseFast", "-mcpu=x86_64", str(zj_file), f"-femit-bin={zj_bin}"],
            zj_bin, env, strip_bin, runs, has_noop=False,
        )

    if tools.get("go"):
        gj_dir = json_dir / "go"
        gj_dir.mkdir()
        gj_file = gj_dir / "main.go"
        gj_file.write_text(io_src.JSON_GO, encoding="utf-8")
        (gj_dir / "go.mod").write_text("module dxjson\n\ngo 1.22\n", encoding="utf-8")
        gj_bin = gj_dir / "out"
        gobin = tools["go"]
        assert gobin is not None
        g_env = dict(env, GOAMD64="v1")
        out["dx_json_typed"]["go"] = measure_lang_dx(
            "go", gj_dir, gj_file, io_src.JSON_GO,
            "for r := 0; r < 100; r++", "for r := 0; r < 10{}; r++",
            [gobin, "vet", "."],
            [gobin, "build", "-o", str(gj_bin), "."],
            [gobin, "build", "-ldflags=-s -w", "-o", str(gj_bin), "."],
            gj_bin, g_env, strip_bin, runs, has_noop=True,
        )

    if allow_blood and tools.get("blood"):
        bj_dir = json_dir / "blood"
        bj_dir.mkdir()
        (bj_dir / "package.blood").write_text(
            'Package { name: "dx_json", entry: "bench_json.main" }\n', encoding="utf-8"
        )
        bj_file = bj_dir / "main.blood"
        bj_file.write_text(blood_src.JSON_BLOOD, encoding="utf-8")
        bj_db = bj_dir / ".blood_db"
        bj_bin = bj_dir / "out"
        blood = tools["blood"]
        assert blood is not None
        b_env = dict(env, BLOOD_CC=env.get("RAIN_CC", "clang"), BLOOD_CPU="generic")
        out["dx_json_typed"]["blood"] = measure_lang_dx(
            "blood", bj_dir, bj_file, blood_src.JSON_BLOOD,
            "for _ in 0..100u64", "for _ in 0..10{}u64",
            [blood, "--db", str(bj_db), "check"],
            [blood, "--db", str(bj_db), "build", "--dev", "-o", str(bj_bin)],
            [blood, "--db", str(bj_db), "build", "-o", str(bj_bin)],
            bj_bin, b_env, strip_bin, runs, has_noop=True,
        )

    return out
