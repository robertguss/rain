import os
import pathlib
import platform
import subprocess
import sys
import tempfile


REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"


POSITIVE_RAIN = """module Phase1Containers

import std.Sort

value struct Collide {
    id: Int,
}

impl Eq for Collide {
    fn eq(a: read Collide, b: read Collide) -> Bool {
        return a.id == b.id
    }
}

impl Hash for Collide {
    fn hash(a: read Collide) -> Int {
        _ = a.id
        return 0
    }
}

fn make_key(b: inout ByteBuf, pfx: Slice(static), idx: Int) -> Result(Bytes, Int) {
    buf_clear(inout b)
    try buf_append_slice(inout b, pfx)
    try buf_append_int(inout b, idx)
    let sl = try buf_slice(read b, 0, buf_len(read b))
    return bytes_from_slice(sl)
}

fn lookup_view[r, s](m: read[r] Map(Bytes, Bytes), k: Slice(s)) -> Result(Slice(r), Int) {
    return map_get_view(read m, k)
}

fn check_i64_fmt() -> Result(Unit, Int) {
    with var b = try buf_new(64) {
        try buf_append_int(inout b, 0)
        try buf_append_slice(inout b, str_slice(","))
        try buf_append_int(inout b, -1)
        try buf_append_slice(inout b, str_slice(","))
        try buf_append_int(inout b, 9223372036854775807)
        try buf_append_slice(inout b, str_slice(","))
        try buf_append_int(inout b, -9223372036854775807 - 1)
        let sl = try buf_slice(read b, 0, buf_len(read b))
        let want = str_slice("0,-1,9223372036854775807,-9223372036854775808")
        if not slice_eq(sl, want) {
            return err(10)
        }
        var bs = try bytes_from_slice(str_slice("x="))
        try bytes_append_int(inout bs, -9223372036854775807 - 1)
        let bsl = try bytes_slice(read bs, 0, bytes_len(read bs))
        if not slice_eq(bsl, str_slice("x=-9223372036854775808")) {
            return err(11)
        }
        return ok(())
    } close buf_free(take b)
}

fn check_swiss_churn_and_collisions() -> Result(Unit, Int) {
    with var scratch = try buf_new(64) {
        with var m = try map_new(Bytes, Int, 16) {
            for i in 0 .. 50000 {
                let k = try make_key(inout scratch, str_slice("k_"), i)
                _ = try map_put(inout m, read k, read i)
                let removed = try map_remove(inout m, read k)
                if removed != i {
                    return err(20)
                }
            }
            if map_len(read m) != 0 {
                return err(21)
            }
            if map_cap(read m) > 32 {
                return err(22)
            }
        } close map_free(take m)
        with var s = try set_new(Bytes, 16) {
            for i in 0 .. 20000 {
                let k = try make_key(inout scratch, str_slice("s_"), i)
                _ = try set_add(inout s, read k)
                if not set_remove(inout s, read k) {
                    return err(23)
                }
            }
            if set_len(read s) != 0 {
                return err(24)
            }
            if set_cap(read s) > 32 {
                return err(25)
            }
        } close set_free(take s)
    } close buf_free(take scratch)
    with var cm = try map_new(Collide, Int, 16) {
        for i in 0 .. 512 {
            let ck = Collide { id: i }
            let val = i *% 3 +% 1
            _ = try map_put(inout cm, read ck, read val)
        }
        for i in 0 .. 256 {
            let ck = Collide { id: i *% 2 }
            let rv = try map_remove(inout cm, read ck)
            if rv != i *% 6 +% 1 {
                return err(26)
            }
        }
        for i in 0 .. 256 {
            let ck = Collide { id: i *% 2 +% 1 }
            let gv = try map_get(read cm, read ck)
            if gv != (i *% 2 +% 1) *% 3 +% 1 {
                return err(27)
            }
        }
        if map_len(read cm) != 256 {
            return err(28)
        }
    } close map_free(take cm)
    return ok(())
}

fn check_borrowed_slice_lookups() -> Result(Unit, Int) {
    with var scratch = try buf_new(64) {
        with var m = try map_new(Bytes, Bytes, 16) {
            let ksso = try bytes_from_slice(str_slice("short_key"))
            let vsso = try bytes_from_slice(str_slice("short_val"))
            let kheap = try bytes_from_slice(str_slice("long_heap_allocated_map_key_0123456789"))
            let vheap = try bytes_from_slice(str_slice("long_heap_allocated_map_val_abcdefghij"))
            _ = try map_put(inout m, read ksso, read vsso)
            _ = try map_put(inout m, read kheap, read vheap)
            if not map_has_slice(read m, str_slice("short_key")) {
                return err(30)
            }
            if not map_has_slice(read m, str_slice("long_heap_allocated_map_key_0123456789")) {
                return err(31)
            }
            if map_has_slice(read m, str_slice("absent")) {
                return err(32)
            }
            let cloned = try map_get_slice(read m, str_slice("short_key"))
            if not bytes_eq(read cloned, read vsso) {
                return err(33)
            }
            let view1 = try map_get_view(read m, str_slice("short_key"))
            if not slice_eq(view1, str_slice("short_val")) {
                return err(34)
            }
            buf_clear(inout scratch)
            try buf_append_slice(inout scratch, str_slice("long_heap_allocated_map_key_0123456789"))
            let qsl = try buf_slice(read scratch, 0, buf_len(read scratch))
            let view2 = try lookup_view(read m, qsl)
            if not slice_eq(view2, str_slice("long_heap_allocated_map_val_abcdefghij")) {
                return err(35)
            }
            match map_get_view(read m, str_slice("missing")) {
                ok(_) => {
                    return err(36)
                }
                err(code) => {
                    if code != 1 {
                        return err(37)
                    }
                }
            }
        } close map_free(take m)
        with var s = try set_new(Bytes, 16) {
            let ksso = try bytes_from_slice(str_slice("alpha"))
            let kheap = try bytes_from_slice(str_slice("omega_long_heap_set_key_0123456789"))
            _ = try set_add(inout s, read ksso)
            _ = try set_add(inout s, read kheap)
            if not set_has_slice(read s, str_slice("alpha")) {
                return err(38)
            }
            if not set_has_slice(read s, str_slice("omega_long_heap_set_key_0123456789")) {
                return err(39)
            }
            _ = set_remove(inout s, read ksso)
            if set_has_slice(read s, str_slice("alpha")) {
                return err(40)
            }
        } close set_free(take s)
    } close buf_free(take scratch)
    return ok(())
}

fn check_sort_distributions() -> Result(Unit, Int) {
    with var sizes = try list_new(Int, 24) {
        _ = try list_push(inout sizes, 0)
        _ = try list_push(inout sizes, 1)
        _ = try list_push(inout sizes, 2)
        _ = try list_push(inout sizes, 3)
        _ = try list_push(inout sizes, 4)
        _ = try list_push(inout sizes, 5)
        _ = try list_push(inout sizes, 6)
        _ = try list_push(inout sizes, 7)
        _ = try list_push(inout sizes, 8)
        _ = try list_push(inout sizes, 9)
        _ = try list_push(inout sizes, 15)
        _ = try list_push(inout sizes, 16)
        _ = try list_push(inout sizes, 33)
        _ = try list_push(inout sizes, 127)
        _ = try list_push(inout sizes, 128)
        _ = try list_push(inout sizes, 257)
        _ = try list_push(inout sizes, 1024)
        for sz in read sizes {
            for mode in 0 .. 6 {
                var cap = sz
                if cap < 4 {
                    cap = 4
                }
                with var a = try list_new(Int, cap) {
                    with var b = try list_new(Int, cap) {
                        var st = 987654321 +% sz *% 17 +% mode
                        var sum_before = 0
                        for i in 0 .. sz {
                            var v = 0
                            if mode == 0 {
                                st = (st *% 6364136223846793005) +% 1442695040888963407
                                v = st ^ (st >> 17)
                            } else if mode == 1 {
                                v = i
                            } else if mode == 2 {
                                v = sz -% i
                            } else if mode == 3 {
                                v = 42
                            } else if mode == 4 {
                                v = i & 3
                            } else {
                                let half = sz >> 1
                                if i < half {
                                    v = i
                                } else {
                                    v = sz -% i
                                }
                            }
                            sum_before = sum_before +% v
                            _ = try list_push(inout a, v)
                            _ = try list_push(inout b, v)
                        }
                        Sort.sort_list(inout a)
                        if not Sort.is_sorted(read a) {
                            return err(50)
                        }
                        var sum_a = 0
                        for x in read a {
                            sum_a = sum_a +% x
                        }
                        if sum_a != sum_before {
                            return err(51)
                        }
                        let mask = 6148914691236517205
                        Sort.sort_by(inout b, |x, y| {
                            let kx = x ^ mask
                            let ky = y ^ mask
                            if kx < ky {
                                return -1
                            }
                            if kx > ky {
                                return 1
                            }
                            return 0
                        })
                        if not Sort.is_sorted_by(read b, |x, y| {
                            let kx = x ^ mask
                            let ky = y ^ mask
                            if kx < ky {
                                return -1
                            }
                            if kx > ky {
                                return 1
                            }
                            return 0
                        }) {
                            return err(52)
                        }
                        var sum_b = 0
                        for x in read b {
                            sum_b = sum_b +% x
                        }
                        if sum_b != sum_before {
                            return err(53)
                        }
                    } close list_free(take b)
                } close list_free(take a)
            }
        }
    } close list_free(take sizes)
    with var ws = try list_new(Bytes, 8) {
        _ = try list_push(inout ws, "zebra_long_heap_bytes_entry_0001")
        _ = try list_push(inout ws, "alpha_short")
        _ = try list_push(inout ws, "middle_long_heap_bytes_entry_0002")
        _ = try list_cswap(inout ws, 0, 1, false)
        _ = try list_cswap(inout ws, 0, 1, true)
        _ = try list_cswap(inout ws, 1, 1, true)
        match list_cswap(inout ws, 0, 99, true) {
            ok(_) => {
                return err(54)
            }
            err(code) => {
                if code != 1 {
                    return err(55)
                }
            }
        }
        Sort.sort_list(inout ws)
        if not Sort.is_sorted(read ws) {
            return err(56)
        }
    } close list_free(take ws)
    return ok(())
}

fn main() -> Int {
    match check_i64_fmt() {
        ok(_) => {}
        err(c) => {
            return c
        }
    }
    match check_swiss_churn_and_collisions() {
        ok(_) => {}
        err(c) => {
            return c
        }
    }
    match check_borrowed_slice_lookups() {
        ok(_) => {}
        err(c) => {
            return c
        }
    }
    match check_sort_distributions() {
        ok(_) => {}
        err(c) => {
            return c
        }
    }
    print_int(901)
    return 0
}
"""


OOM_SIM_RAIN = """module Phase1OomSim

fn run_once() -> Result(Int, Int) {
    with var b = try buf_new(32) {
        with var m = try map_new(Bytes, Bytes, 16) {
            with var s = try set_new(Bytes, 16) {
                for i in 0 .. 80 {
                    buf_clear(inout b)
                    try buf_append_slice(inout b, str_slice("oom_key_long_heap_prefix_"))
                    try buf_append_int(inout b, i)
                    let sl = try buf_slice(read b, 0, buf_len(read b))
                    let k = try bytes_from_slice(sl)
                    let v = try bytes_from_slice(sl)
                    _ = try map_put(inout m, read k, read v)
                    _ = try set_add(inout s, read k)
                    if not map_has_slice(read m, sl) {
                        return err(80)
                    }
                    if not set_has_slice(read s, sl) {
                        return err(81)
                    }
                    let vw = try map_get_view(read m, sl)
                    if not slice_eq(vw, sl) {
                        return err(82)
                    }
                }
                return ok(map_len(read m) +% set_len(read s))
            } close set_free(take s)
        } close map_free(take m)
    } close buf_free(take b)
}

fn main() -> Int {
    let r = run_once()
    match r {
        ok(v) => {
            if v != 160 {
                return 1
            }
            return 0
        }
        err(_) => {
            return 0
        }
    }
}
"""


NEGATIVE_CASES = [
    (
        "view_escape_region",
        ("R101",),
        """module NegEscape
fn bad() -> Result(Slice(static), Int) {
    with var m = try map_new(Bytes, Bytes, 8) {
        let k = try bytes_from_slice(str_slice("k"))
        let v = try bytes_from_slice(str_slice("v"))
        _ = try map_put(inout m, read k, read v)
        let vw = try map_get_view(read m, str_slice("k"))
        return ok(vw)
    } close map_free(take m)
}
fn main() -> Int { return 0 }
""",
    ),
    (
        "mutate_while_view_live",
        ("R104",),
        """module NegMut
fn bad() -> Result(Int, Int) {
    with var m = try map_new(Bytes, Bytes, 8) {
        let k = try bytes_from_slice(str_slice("k"))
        let v = try bytes_from_slice(str_slice("v"))
        _ = try map_put(inout m, read k, read v)
        let vw = try map_get_view(read m, str_slice("k"))
        _ = try map_put(inout m, read k, read v)
        return ok(slice_len(vw))
    } close map_free(take m)
}
fn main() -> Int { return 0 }
""",
    ),
    (
        "free_while_view_live",
        ("R105",),
        """module NegFree
fn bad() -> Result(Int, Int) {
    var m = try map_new(Bytes, Bytes, 8)
    let k = try bytes_from_slice(str_slice("k"))
    let v = try bytes_from_slice(str_slice("v"))
    _ = try map_put(inout m, read k, read v)
    let vw = try map_get_view(read m, str_slice("k"))
    map_free(take m)
    return ok(slice_len(vw))
}
fn main() -> Int { return 0 }
""",
    ),
    (
        "map_has_slice_wrong_key",
        ("R303",),
        """module NegMapKey
fn bad() -> Result(Bool, Int) {
    with var m = try map_new(Int, Int, 8) {
        return ok(map_has_slice(read m, str_slice("a")))
    } close map_free(take m)
}
fn main() -> Int { return 0 }
""",
    ),
    (
        "map_get_view_wrong_val",
        ("R303",),
        """module NegMapVal
fn bad() -> Result(Int, Int) {
    with var m = try map_new(Bytes, Int, 8) {
        let vw = try map_get_view(read m, str_slice("a"))
        return ok(slice_len(vw))
    } close map_free(take m)
}
fn main() -> Int { return 0 }
""",
    ),
    (
        "set_has_slice_wrong_key",
        ("R303",),
        """module NegSetKey
fn bad() -> Result(Bool, Int) {
    with var s = try set_new(Int, 8) {
        return ok(set_has_slice(read s, str_slice("a")))
    } close set_free(take s)
}
fn main() -> Int { return 0 }
""",
    ),
    (
        "list_cswap_wrong_cond",
        ("R303",),
        """module NegCswap
fn bad() -> Result(Unit, Int) {
    with var xs = try list_new(Int, 4) {
        _ = try list_push(inout xs, 1)
        _ = try list_push(inout xs, 2)
        _ = try list_cswap(inout xs, 0, 1, 1)
        return ok(())
    } close list_free(take xs)
}
fn main() -> Int { return 0 }
""",
    ),
]


SWAR_TEST_C = """#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "rain_rt.h"

int main(void) {
    assert(RAIN_SWISS_WIDTH == 8u);
    uint8_t grp[16];
    for (uint32_t tag = 0u; tag < 256u; tag++) {
        for (uint32_t i = 0u; i < 8u; i++) {
            grp[i] = (uint8_t)(tag ^ 1u);
        }
        grp[0] = (uint8_t)tag;
        Rain_CtrlMask m = rain_ctrl_match(grp, (uint8_t)tag);
        assert(m != 0u);
        assert(rain_ctrl_next(&m) == 0u);
        assert(m == 0u);
        for (uint32_t pos = 0u; pos < 8u; pos++) {
            for (uint32_t i = 0u; i < 8u; i++) {
                grp[i] = (uint8_t)((tag + 1u + i) & 255u);
            }
            grp[pos] = (uint8_t)tag;
            Rain_CtrlMask mp = rain_ctrl_match(grp, (uint8_t)tag);
            assert(mp != 0u);
            assert(rain_ctrl_next(&mp) == pos);
            assert(mp == 0u);
        }
    }
    for (uint32_t i = 0u; i < 8u; i++) {
        grp[i] = (i == 2u) ? (uint8_t)RAIN_CTRL_EMPTY
               : (i == 5u) ? (uint8_t)RAIN_CTRL_DELETED
               : (uint8_t)i;
    }
    Rain_CtrlMask em = rain_ctrl_match_empty(grp);
    assert(em != 0u);
    assert(rain_ctrl_next(&em) == 2u);
    assert(em == 0u);
    Rain_CtrlMask av = rain_ctrl_match_avail(grp);
    assert(av != 0u);
    assert(rain_ctrl_next(&av) == 2u);
    assert(av != 0u);
    assert(rain_ctrl_next(&av) == 5u);
    assert(av == 0u);
    puts("PASS_SWAR");
    return 0;
}
"""


def run_cmd(cmd, env):
    return subprocess.run(cmd, cwd=REPO, env=env, text=True, capture_output=True)


def main() -> int:
    env = dict(os.environ)
    env.setdefault("RAIN_CHECK_LEAKS", "1")
    env.setdefault("UBSAN_OPTIONS", "halt_on_error=1")
    with tempfile.TemporaryDirectory(prefix="rain-pr9-p1-", dir="/tmp") as td:
        tmp = pathlib.Path(td)
        pos_src = tmp / "phase1_pos.rain"
        pos_src.write_text(POSITIVE_RAIN, encoding="utf-8")
        r = run_cmd([sys.executable, "-B", str(RAIN), "run", "--sanitize", str(pos_src)], env)
        assert r.returncode == 0 and r.stdout.strip() == "901", (
            f"positive SwissTable/slice/sort test failed:\n{r.stdout}\n{r.stderr}"
        )

        oom_src = tmp / "phase1_oom.rain"
        oom_src.write_text(OOM_SIM_RAIN, encoding="utf-8")
        r_sim = run_cmd(
            [
                sys.executable,
                "-B",
                str(RAIN),
                "sim",
                "--seeds",
                "50",
                "--faults",
                "oom",
                "--sanitize",
                str(oom_src),
            ],
            env,
        )
        assert r_sim.returncode == 0, (
            f"SwissTable OOM VOPR failed:\n{r_sim.stdout}\n{r_sim.stderr}"
        )

        for name, codes, src in NEGATIVE_CASES:
            p = tmp / f"{name}.rain"
            p.write_text(src, encoding="utf-8")
            rn = run_cmd([sys.executable, "-B", str(RAIN), "check", str(p)], env)
            comb = rn.stdout + "\n" + rn.stderr
            assert rn.returncode != 0 and any(c in comb for c in codes), (
                f"negative case {name} expected {codes}, got rc={rn.returncode}:\n{comb}"
            )

        swar_c = tmp / "test_swar.c"
        swar_bin = tmp / "test_swar"
        swar_c.write_text(SWAR_TEST_C, encoding="utf-8")
        cc = os.environ.get("CC", "clang")
        extra = ["-U__SSE2__", "-mno-sse2"] if platform.machine() in ("x86_64", "AMD64") else []
        rc = run_cmd(
            [
                cc,
                "-std=c17",
                "-O2",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-function",
                "-fsanitize=address,undefined",
                *extra,
                "-I",
                str(REPO / "runtime"),
                str(swar_c),
                "-o",
                str(swar_bin),
            ],
            env,
        )
        assert rc.returncode == 0, f"SWAR compile failed:\n{rc.stdout}\n{rc.stderr}"
        rr = run_cmd([str(swar_bin)], env)
        assert rr.returncode == 0 and "PASS_SWAR" in rr.stdout, (
            f"SWAR run failed:\n{rr.stdout}\n{rr.stderr}"
        )

    print(
        "PASS [v0.9a Phase 1 containers] SwissTable churn/collisions/OOM-50, "
        "borrowed Slice(r) lookups + 7 negative gates, SWAR exactness, and Sort stress"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
