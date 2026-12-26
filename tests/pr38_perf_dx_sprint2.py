import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools"))
import rain as rain_cli

RAIN = [sys.executable, "-B", str(REPO / "tools" / "rain.py")]

COWN_DEKKER_ABBA_SRC = """module Sprint2CownStress

value struct Slot {
    seq: Int,
    ready: Bool,
    sum: Int
}

value struct Pair {
    v: Int
}

fn run_dekker_evented() -> Int with Net {
    let s0 = Slot { seq: 0, ready: false, sum: 0 }
    with cown ch = s0 {
        scope {
            spawn [ch] {
                var i = 1
                while i <= 1000 {
                    when (inout ch) {
                        if ch.ready {
                            retry
                        }
                        ch.seq = i
                        ch.ready = true
                    }
                    i = i +% 1
                }
            }
            spawn [ch] {
                var got = 0
                while got < 1000 {
                    when (inout ch) {
                        if not ch.ready {
                            retry
                        }
                        ch.sum = ch.sum +% ch.seq
                        ch.ready = false
                    }
                    got = got +% 1
                }
            }
        }
        return when (read ch) {
            yield ch.sum
        }
    }
}

fn run_abba_pthreads() -> Int {
    let a0 = Pair { v: 0 }
    let b0 = Pair { v: 0 }
    with cown ca = a0 {
        with cown cb = b0 {
            scope {
                for t in 0 .. 16 {
                    let rev = (t & 1) == 1
                    spawn [ca, cb, rev] {
                        var i = 0
                        while i < 400 {
                            if rev {
                                when (inout cb, inout ca) {
                                    ca.v = ca.v +% 1
                                    cb.v = cb.v +% 2
                                }
                            } else {
                                when (inout ca, inout cb) {
                                    ca.v = ca.v +% 1
                                    cb.v = cb.v +% 2
                                }
                            }
                            i = i +% 1
                        }
                    }
                }
            }
            return when (read ca, read cb) {
                yield ca.v +% cb.v
            }
        }
    }
}

fn main() -> Int {
    var d = 0
    handle Net with Evented {
        d = run_dekker_evented()
    }
    let abba = run_abba_pthreads()
    if d != 500500 {
        return 11
    }
    if abba != 19200 {
        return 12
    }
    print_int(d)
    print_int(abba)
    return 0
}
"""

SORT_EDGE_SRC = """module Sprint2SortEdge

import std.Sort

fn verify_small_n(n: Int) -> Result(Unit, Int) {
    with var xs = try list_new(Int, 16) {
        var i = n
        while i > 0 {
            i = i -% 1
            _ = try list_push(inout xs, (i *% 7) +% 3)
        }
        Sort.sort_list(inout xs)
        if not Sort.is_sorted(read xs) {
            return err(1)
        }
        Sort.sort_by(inout xs, |a, b| {
            if a > b {
                return -1
            }
            if a < b {
                return 1
            }
            return 0
        })
        if n > 1 {
            let first = try list_get(read xs, 0)
            let last = try list_get(read xs, n -% 1)
            if first < last {
                return err(2)
            }
        }
    } close list_free(take xs)
    return ok(())
}

fn verify_swap_guards() -> Result(Unit, Int) {
    with var xs = try list_new(Int, 4) {
        _ = try list_push(inout xs, 10)
        _ = try list_push(inout xs, 20)
        match list_swap(inout xs, 999, 0) {
            ok(_) => { return err(3) }
            err(code) => {
                if code != 1 {
                    return err(4)
                }
            }
        }
        let bad_idx = 99
        if bad_idx >= 0 and bad_idx < list_len(read xs) {
            _ = list_swap(inout xs, 0, bad_idx)
        }
        if try list_get(read xs, 0) != 10 {
            return err(5)
        }
        let ok_idx = 1
        if ok_idx >= 0 and ok_idx < list_len(read xs) {
            _ = list_swap(inout xs, 0, ok_idx)
        }
        if try list_get(read xs, 0) != 20 {
            return err(6)
        }
    } close list_free(take xs)
    return ok(())
}

fn verify_owned_and_large() -> Result(Unit, Int) {
    with var ws = try list_new(Bytes, 16) {
        _ = try list_push(inout ws, "zeta-owned-heap-string-for-sort-check")
        _ = try list_push(inout ws, "alpha")
        _ = try list_push(inout ws, "mu-owned-heap-string-for-sort-check")
        _ = try list_push(inout ws, "beta-owned-heap-string-for-sort-check")
        _ = try list_push(inout ws, "gamma")
        _ = try list_push(inout ws, "delta-owned-heap-string-for-sort-check")
        _ = try list_push(inout ws, "epsilon")
        _ = try list_push(inout ws, "omega-owned-heap-string-for-sort-check")
        Sort.sort_list(inout ws)
        if not Sort.is_sorted(read ws) {
            return err(7)
        }
    } close list_free(take ws)
    with var big = try list_new(Int, 10000) {
        var seed = 987654321
        for i in 0 .. 10000 {
            _ = i
            seed = (seed *% 6364136223846793005) +% 1442695040888963407
            _ = try list_push(inout big, seed)
        }
        Sort.sort_list(inout big)
        if not Sort.is_sorted(read big) {
            return err(8)
        }
    } close list_free(take big)
    return ok(())
}

fn run_all() -> Result(Unit, Int) {
    for n in 0 .. 12 {
        try verify_small_n(n)
    }
    try verify_swap_guards()
    try verify_owned_and_large()
    return ok(())
}

fn main() -> Int {
    match run_all() {
        ok(_) => {
            print_int(1)
            return 0
        }
        err(c) => { return c }
    }
}
"""

CTRL_SWAR_SRC = """module Sprint2CtrlSwar

fn test_ctrl_boundaries() -> Result(Unit, Int) {
    for off in 0 .. 16 {
        with var b = try buf_new(64) {
            for k in 0 .. 24 {
                if k == off {
                    try buf_push_byte(inout b, 13)
                } else if (k & 3) == 0 {
                    try buf_push_byte(inout b, 200)
                } else {
                    try buf_push_byte(inout b, 65)
                }
            }
            let sl = try buf_slice(read b, 0, buf_len(read b))
            let hit = try slice_first_ctrl(sl, 0, true)
            if hit != off {
                return err(10 +% off)
            }
        } close buf_free(take b)
    }
    with var tb = try buf_new(64) {
        try buf_append_slice(inout tb, str_slice("abcdefgh"))
        try buf_push_byte(inout tb, 9)
        try buf_append_slice(inout tb, str_slice("ijklm"))
        try buf_push_byte(inout tb, 127)
        try buf_append_slice(inout tb, str_slice("nop"))
        let tsl = try buf_slice(read tb, 0, buf_len(read tb))
        let h_allow = try slice_first_ctrl(tsl, 0, true)
        if h_allow != 14 {
            return err(40)
        }
        let h_forbid = try slice_first_ctrl(tsl, 0, false)
        if h_forbid != 8 {
            return err(41)
        }
        let h_after = slice_first_ctrl(tsl, 15, false)
        match h_after {
            ok(_) => { return err(42) }
            err(e) => {
                if e != 1 {
                    return err(43)
                }
            }
        }
    } close buf_free(take tb)
    with var hi = try buf_new(32) {
        for k in 0 .. 17 {
            try buf_push_byte(inout hi, 128 +% k)
        }
        let hsl = try buf_slice(read hi, 0, buf_len(read hi))
        match slice_first_ctrl(hsl, 0, true) {
            ok(_) => { return err(50) }
            err(_) => {}
        }
        match slice_first_ctrl(hsl, -1, true) {
            ok(_) => { return err(51) }
            err(_) => {}
        }
        match slice_first_ctrl(hsl, 17, true) {
            ok(_) => { return err(52) }
            err(_) => {}
        }
    } close buf_free(take hi)
    return ok(())
}

fn main() -> Int {
    match test_ctrl_boundaries() {
        ok(_) => {
            print_int(1)
            return 0
        }
        err(c) => { return c }
    }
}
"""

JSON_CLOCK_SRC = """module Sprint2JsonClock

import std.Json

derive(Json)
struct Rec {
    id: Int,
    label: Bytes,
    flag: Bool,
    big: Int
}

fn jerr(e: JsonError) -> Int {
    match e {
        JsonError.InvalidSyntax => { return 101 }
        JsonError.InvalidNumber => { return 102 }
        JsonError.NotFound => { return 103 }
        _ => { return 109 }
    }
}

fn check_json_cases() -> Result(Unit, Int) {
    let canon = str_slice("{\\"id\\":9223372036854775807,\\"label\\":\\"0123456789abcdef\\",\\"flag\\":true,\\"big\\":-9223372036854775808}")
    let r1 = try map_err(Json.from_json(Rec, canon), jerr)
    if r1.id != 9223372036854775807 or r1.big != -9223372036854775807 - 1 or not r1.flag {
        return err(1)
    }
    let reordered = str_slice("{ \\"big\\" : -1 , \\"flag\\" : false , \\"label\\" : \\"a\\\\\\"b\\", \\"id\\" : 999999999999999999 }")
    let r2 = try map_err(Json.from_json(Rec, reordered), jerr)
    if r2.id != 999999999999999999 or r2.big != -1 or r2.flag {
        return err(2)
    }
    let dup_tail = str_slice("{\\"id\\":1,\\"label\\":\\"ok\\",\\"flag\\":true,\\"big\\":2,\\"id\\":3}")
    match Json.from_json(Rec, dup_tail) {
        ok(_) => { return err(3) }
        err(e) => {
            if jerr(e) != 101 {
                return err(4)
            }
        }
    }
    let ovf = str_slice("{\\"id\\":9223372036854775808,\\"label\\":\\"ok\\",\\"flag\\":true,\\"big\\":2}")
    match Json.from_json(Rec, ovf) {
        ok(_) => { return err(5) }
        err(e) => {
            if jerr(e) != 102 {
                return err(6)
            }
        }
    }
    with var out = try buf_new(128) {
        try map_err(Json.to_json_buf(read r1, inout out), jerr)
        let sl = try buf_slice(read out, 0, buf_len(read out))
        if not slice_eq(sl, canon) {
            return err(7)
        }
    } close buf_free(take out)
    return ok(())
}

fn check_mock_clock() -> Result(Unit, Int) with Clock {
    let base_ms = clock_now_ms()
    let base_ns = clock_now_ns()
    if base_ns != base_ms *% 1000000 {
        return err(19)
    }
    clock_tick(123)
    let t0 = clock_now_ns()
    if t0 != (base_ms +% 123) *% 1000000 {
        return err(20)
    }
    clock_tick(45)
    let t1 = clock_now_ns()
    if t1 != (base_ms +% 168) *% 1000000 {
        return err(21)
    }
    if t1 != clock_now_ms() *% 1000000 {
        return err(22)
    }
    clock_tick(9223372036854775800)
    if clock_now_ns() != 9223372036854775807 {
        return err(23)
    }
    return ok(())
}

fn check_os_clock() -> Result(Unit, Int) with Clock {
    let a = clock_now_ns()
    var s = 0
    for i in 0 .. 1000 {
        s = s +% i
    }
    let b = clock_now_ns()
    if b < a or s < 0 {
        return err(30)
    }
    return ok(())
}

fn main() -> Int {
    match check_json_cases() {
        ok(_) => {}
        err(c) => { return c }
    }
    var mc_err = 0
    handle Clock with MockClock {
        match check_mock_clock() {
            ok(_) => {}
            err(c) => { mc_err = c }
        }
    }
    if mc_err != 0 {
        return mc_err
    }
    var os_err = 0
    handle Clock with OsClock {
        match check_os_clock() {
            ok(_) => {}
            err(c) => { os_err = c }
        }
    }
    if os_err != 0 {
        return os_err
    }
    print_int(1)
    return 0
}
"""

SIM_CLOCK_SRC = """module Sprint2SimClock

fn run_sim_clock() -> Int with Clock {
    let a = clock_now_ns()
    clock_sleep_ms(10)
    let b = clock_now_ns()
    if b < a {
        return 1
    }
    return 0
}

fn main() -> Int {
    var rc = 0
    handle Clock with OsClock {
        rc = run_sim_clock()
    }
    if rc != 0 {
        return rc
    }
    handle Clock with MockClock {
        let m0 = clock_now_ns()
        clock_tick(25)
        let m1 = clock_now_ns()
        if m1 < m0 {
            rc = 2
        }
    }
    return rc
}
"""

CLOCK_NO_EFF_SRC = """module Sprint2ClockNoEff

fn bad() -> Int {
    return clock_now_ns()
}

fn main() -> Int {
    return bad()
}
"""

DX_CACHE_MOD = """module DxHelper

pub fn add_one(x: Int) -> Int {
    return x +% 1
}
"""

DX_CACHE_MAIN = """module DxEntry

import DxHelper

fn main() -> Int {
    print_int(DxHelper.add_one(41))
    return 0
}
"""


def run_rain(args, env=None):
    return subprocess.run(RAIN + args, text=True, capture_output=True, env=env, timeout=120)


def test_tsan_cown(tmp: pathlib.Path, env: dict) -> None:
    root = pathlib.Path(env["RAIN_CACHE_DIR"])
    rainc = rain_cli.ensure_rainc(root, sanitize=False)
    rt_tsan = rain_cli.ensure_runtime_archive(root, release=False, sanitize=False, tsan=True)
    cc = rain_cli.find_cc()
    src = tmp / "tsan_cown.rain"
    src.write_text(COWN_DEKKER_ABBA_SRC)
    c_out = tmp / "tsan_cown.c"
    bin_out = tmp / "tsan_cown"
    r_emit = subprocess.run(
        [str(rainc), "emit-c", "--mode", "main", str(src), "-o", str(c_out)],
        text=True,
        capture_output=True,
        timeout=60,
    )
    assert r_emit.returncode == 0, r_emit.stderr
    r_cc = subprocess.run(
        [
            cc,
            "-std=c17",
            "-O1",
            "-g",
            "-fsanitize=thread",
            "-pthread",
            "-I",
            str(REPO / "runtime"),
            str(c_out),
            str(rt_tsan),
            "-lm",
            "-o",
            str(bin_out),
        ],
        text=True,
        capture_output=True,
        timeout=60,
    )
    assert r_cc.returncode == 0, f"tsan build failed:\n{r_cc.stderr}"
    r_run = subprocess.run([str(bin_out)], text=True, capture_output=True, timeout=60)
    assert r_run.returncode == 0, f"tsan run failed:\n{r_run.stdout}\n{r_run.stderr}"
    assert r_run.stdout.splitlines() == ["500500", "19200"], r_run.stdout


def test_dx_caches(tmp: pathlib.Path) -> None:
    import json

    dx_dir = tmp / "dx_proj"
    dx_dir.mkdir()
    cache_dir = tmp / "dx,cache"
    env = os.environ.copy()
    for name in (
        "RAIN_NO_LLD", "RAIN_NO_PCH", "RAIN_NO_FAST_CLI", "RAIN_CACHE_STATS", "RAIN_HOME",
    ):
        env.pop(name, None)
    env["RAIN_PYTHON"] = sys.executable
    env["RAIN_CC"] = "clang"
    env["RAIN_CACHE_DIR"] = str(cache_dir)
    (dx_dir / "dx_helper.rain").write_text(DX_CACHE_MOD)
    main_f = dx_dir / "dx_entry.rain"
    main_f.write_text(DX_CACHE_MAIN)
    out_dev = tmp / "dx_dev"
    r1 = run_rain(["build", str(main_f), "-o", str(out_dev)], env=env)
    assert r1.returncode == 0, r1.stderr
    pchs = list((cache_dir / "pch").glob("rt_*.pch"))
    assert len(pchs) == 1, f"expected 1 dev PCH, got {pchs}"
    pch_mtime = pchs[0].stat().st_mtime_ns
    assert list((cache_dir / "probes").glob("cc_*.json")), "expected cached cc probe"
    assert list((cache_dir / "ifaces").glob("ffi_*.json")), "expected cached ffi-symbols"
    main_f.write_text(DX_CACHE_MAIN.replace("41", "42"))
    r2 = run_rain(["build", str(main_f), "-o", str(out_dev)], env=env)
    assert r2.returncode == 0, r2.stderr
    assert pchs[0].stat().st_mtime_ns == pch_mtime, "expected PCH reuse on 1-line edit"
    rr = subprocess.run([str(out_dev)], text=True, capture_output=True, timeout=30)
    assert rr.returncode == 0 and rr.stdout.strip() == "43", rr.stdout
    out_rel = tmp / "dx_rel"
    r3 = run_rain(["build", "--release", str(main_f), "-o", str(out_rel)], env=env)
    assert r3.returncode == 0, r3.stderr
    pchs_after = list((cache_dir / "pch").glob("rt_*.pch"))
    assert len(pchs_after) == 2, f"expected distinct release PCH, got {pchs_after}"
    env_no = dict(env)
    env_no["RAIN_NO_PCH"] = "1"
    env_no["RAIN_NO_LLD"] = "1"
    probe = next((cache_dir / "probes").glob("cc_*.json"))
    caps = json.loads(probe.read_text())
    meta = json.loads((cache_dir / "lru.json").read_text())
    assert str(probe.relative_to(cache_dir)) in meta
    for path in (cache_dir / "thinlto").glob("llvmcache-*"):
        assert str(path.relative_to(cache_dir)) in meta, path
    if sys.platform == "linux":
        assert (cache_dir / "thinlto").is_dir() == caps["lld_thin"]
    if caps["lld"]:
        def fast_build(build_env: dict, *flags: str) -> str:
            res = subprocess.run(
                [str(REPO / "bin" / "rain"), "build", *flags, str(main_f)],
                env=build_env, capture_output=True, text=True, timeout=30,
            )
            assert res.returncode == 0 and res.stdout.startswith("BUILT "), res.stderr
            return res.stdout.strip()

        default_dev = fast_build(env)
        assert fast_build(dict(env, RAIN_PYTHON="/bin/false")) == default_dev
        no_lld_dev = fast_build(env_no)
        assert no_lld_dev != default_dev
        assert fast_build(env) == default_dev
        disabled_rel = fast_build(env_no, "--release")
        default_rel = fast_build(env, "--release")
        assert (disabled_rel != default_rel) == caps["lld_thin"]

        wrapper = tmp / "ld.lld"
        wrapper.write_text(
            "#!/bin/sh\n"
            "for arg; do\n"
            "    case \"$arg\" in --thinlto-cache-dir=*) exit 1 ;; esac\n"
            "done\n"
            "exec \"$RAIN_TEST_LLD\" \"$@\"\n"
        )
        wrapper.chmod(0o755)
        mixed = dict(env, RAIN_TEST_LLD=shutil.which("ld.lld"), PATH=f"{tmp}:{env['PATH']}")
        assert fast_build(mixed) not in (default_dev, no_lld_dev)
        assert fast_build(mixed, "--release") == disabled_rel
        assert fast_build(env, "--release") == default_rel
        wrapper.write_text("#!/bin/sh\nexit 1\n")
        assert fast_build(mixed) == no_lld_dev
    main_f.write_text(DX_CACHE_MAIN.replace("41", "43"))
    r4 = run_rain(["build", str(main_f), "-o", str(out_dev)], env=env_no)
    assert r4.returncode == 0, r4.stderr
    rr4 = subprocess.run([str(out_dev)], text=True, capture_output=True, timeout=30)
    assert rr4.returncode == 0 and rr4.stdout.strip() == "44", rr4.stdout


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="rain-pr38-sprint2-") as td:
        tmp = pathlib.Path(td)
        env = os.environ.copy()
        env["RAIN_CC"] = "clang"
        env["RAIN_CHECK_LEAKS"] = "1"
        env.setdefault("RAIN_CACHE_DIR", str(tmp / "shared_cache"))

        cown_f = tmp / "cown_dekker_abba.rain"
        cown_f.write_text(COWN_DEKKER_ABBA_SRC)
        r = run_rain(["run", "--release", str(cown_f)], env=env)
        assert r.returncode == 0 and r.stdout.splitlines() == ["500500", "19200"], (
            r.returncode,
            r.stdout,
            r.stderr,
        )
        r_san = run_rain(["run", "--sanitize", str(cown_f)], env=env)
        assert r_san.returncode == 0 and r_san.stdout.splitlines() == ["500500", "19200"], (
            r_san.returncode,
            r_san.stdout,
            r_san.stderr,
        )
        test_tsan_cown(tmp, env)
        print("PASS [pr38] Phase 1: Cown futex Dekker 1000-iter retry + ABBA + TSan")

        sort_f = tmp / "sort_edge.rain"
        sort_f.write_text(SORT_EDGE_SRC)
        rs = run_rain(["run", "--sanitize", str(sort_f)], env=env)
        assert rs.returncode == 0 and rs.stdout.strip() == "1", (rs.returncode, rs.stdout, rs.stderr)
        rs_w = run_rain(["run", "--target", "wasm32-wasip1", str(sort_f)], env=env)
        assert rs_w.returncode == 0 and rs_w.stdout.strip() == "1", (rs_w.returncode, rs_w.stderr)
        print("PASS [pr38] Phase 2: std.Sort networks, Owned Bytes, Wuffs list_swap/cswap, WASM")

        test_dx_caches(tmp)
        print("PASS [pr38] Phase 3: Clang PCH hit/invalidation, cc probes, ffi-symbols, ThinLTO")

        ctrl_f = tmp / "ctrl_swar.rain"
        ctrl_f.write_text(CTRL_SWAR_SRC)
        rc = run_rain(["run", "--sanitize", str(ctrl_f)], env=env)
        assert rc.returncode == 0 and rc.stdout.strip() == "1", (rc.returncode, rc.stdout, rc.stderr)
        rc_w = run_rain(["run", "--target", "wasm32-wasip1", str(ctrl_f)], env=env)
        assert rc_w.returncode == 0 and rc_w.stdout.strip() == "1", (rc_w.returncode, rc_w.stderr)
        print("PASS [pr38] Phase 4: slice_first_ctrl SWAR offsets 0..15, allow_tab, DEL, obs-text, WASM")

        jc_f = tmp / "json_clock.rain"
        jc_f.write_text(JSON_CLOCK_SRC)
        rj = run_rain(["run", "--sanitize", str(jc_f)], env=env)
        assert rj.returncode == 0 and rj.stdout.strip() == "1", (rj.returncode, rj.stdout, rj.stderr)
        rj_w = run_rain(["run", "--target", "wasm32-wasip1", str(jc_f)], env=env)
        assert rj_w.returncode == 0 and rj_w.stdout.strip() == "1", (rj_w.returncode, rj_w.stderr)
        sim_f = tmp / "sim_clock.rain"
        sim_f.write_text(SIM_CLOCK_SRC)
        rj_sim = run_rain(["sim", "--seed", "7", str(sim_f)], env=env)
        assert rj_sim.returncode == 0, (rj_sim.returncode, rj_sim.stdout, rj_sim.stderr)
        rj_sim2 = run_rain(["sim", "--seed", "7", str(sim_f)], env=env)
        assert rj_sim2.returncode == 0 and rj_sim2.stdout == rj_sim.stdout, (
            rj_sim2.returncode,
            rj_sim2.stdout,
        )
        bad_clk = tmp / "clock_no_eff.rain"
        bad_clk.write_text(CLOCK_NO_EFF_SRC)
        r_bad = run_rain(["check", str(bad_clk)], env=env)
        assert r_bad.returncode != 0 and "R501" in (r_bad.stdout + r_bad.stderr), (
            r_bad.returncode,
            r_bad.stdout,
            r_bad.stderr,
        )
        print("PASS [pr38] Phase 5: JSON SWAR/canonical/18-digit/dup-key + clock_now_ns (Os/Mock/Sim/WASI/R501)")

    print("ALL PR38 PERF & DX SPRINT 2 TESTS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
