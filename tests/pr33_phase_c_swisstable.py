import os
import pathlib
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = [sys.executable, "-B", str(REPO / "tools" / "rain.py")]

SWISS_TEST_SRC = """module PhaseCSwissTable

test "swisstable_insert_remove_swap_and_tombstone_rehash" {
    var m = try map_new(Bytes, Bytes, 16)
    var i = 0
    while i < 200 {
        var k = "k-long-prefix-0123456789-"
        try bytes_append_int(inout k, i)
        var v = "v-long-payload-0123456789-"
        try bytes_append_int(inout v, i *% 3)
        let ins = try map_put(inout m, read k, read v)
        expect(ins)
        i = i +% 1
    }
    expect_eq(map_len(read m), 200)
    let cap_after_fill = map_cap(read m)
    expect_eq(cap_after_fill, 256)

    var round = 0
    while round < 1200 {
        var old_k = "k-long-prefix-0123456789-"
        try bytes_append_int(inout old_k, round)
        let rem = try map_remove(inout m, read old_k)
        expect(bytes_len(read rem) > 20)
        expect(not map_has(read m, read old_k))

        var new_k = "k-long-prefix-0123456789-"
        try bytes_append_int(inout new_k, round +% 200)
        var new_v = "v-long-payload-0123456789-"
        try bytes_append_int(inout new_v, (round +% 200) *% 3)
        let ins = try map_put(inout m, read new_k, read new_v)
        expect(ins)
        round = round +% 1
    }
    expect_eq(map_len(read m), 200)
    expect_eq(map_cap(read m), cap_after_fill)

    var j = 1200
    while j < 1400 {
        var k = "k-long-prefix-0123456789-"
        try bytes_append_int(inout k, j)
        var want = "v-long-payload-0123456789-"
        try bytes_append_int(inout want, j *% 3)
        let ksl = try bytes_slice(read k, 0, bytes_len(read k))
        let got = try map_get_view(read m, ksl)
        let wsl = try bytes_slice(read want, 0, bytes_len(read want))
        expect(slice_eq(got, wsl))
        j = j +% 1
    }

    let cloned = try Clone.clone(read m)
    expect_eq(map_len(read cloned), 200)
    let ks = try map_keys(read cloned)
    expect_eq(list_len(read ks), 200)

    map_clear(inout m)
    expect_eq(map_len(read m), 0)
    let re = try map_put(inout m, "after-clear", "ok")
    expect(re)
    expect_eq(map_len(read m), 1)
}

test "swisstable_owned_values_map_with_modify_and_set" {
    var m = try map_new(Bytes, List(Int), 0)
    var i = 0
    while i < 64 {
        var k = "bucket-"
        try bytes_append_int(inout k, i)
        var xs = try list_new(Int, 2)
        try list_push(inout xs, i)
        try list_push(inout xs, i +% 1)
        let added = try map_put(inout m, read k, take xs)
        expect(added)
        i = i +% 1
    }
    expect_eq(map_len(read m), 64)

    let sum0 = try map_with(read m, "bucket-10", |xs| -> Int {
        var acc = 0
        for x in read xs {
            acc = acc +% x
        }
        return acc
    })
    expect_eq(sum0, 21)

    let pushed = try map_modify(inout m, "bucket-10", |xs| -> Int {
        match list_push(inout xs, 100) {
            ok(_) => { return 1 }
            err(_) => { return 0 }
        }
    })
    expect_eq(pushed, 1)

    let sum1 = try map_with(read m, "bucket-10", |xs| -> Int {
        var acc = 0
        for x in read xs {
            acc = acc +% x
        }
        return acc
    })
    expect_eq(sum1, 121)

    let removed = try map_remove(inout m, "bucket-10")
    expect_eq(list_len(read removed), 3)
    expect(not map_has(read m, "bucket-10"))
    expect_eq(map_len(read m), 63)

    var s = try set_new(Bytes, 0)
    var n = 0
    while n < 100 {
        var sk = "set-item-long-0123456789-"
        try bytes_append_int(inout sk, n)
        let ins = try set_add(inout s, read sk)
        expect(ins)
        n = n +% 1
    }
    let sc = try Clone.clone(read s)
    expect_eq(set_len(read sc), 100)
    var d = 0
    while d < 50 {
        var sk = "set-item-long-0123456789-"
        try bytes_append_int(inout sk, d *% 2)
        expect(set_remove(inout s, read sk))
        expect(not set_has(read s, read sk))
        d = d +% 1
    }
    expect_eq(set_len(read s), 50)
    var c = 0
    while c < 50 {
        var sk = "set-item-long-0123456789-"
        try bytes_append_int(inout sk, c *% 2 +% 1)
        let ssl = try bytes_slice(read sk, 0, bytes_len(read sk))
        expect(set_has_slice(read s, ssl))
        c = c +% 1
    }
}
"""

SWISS_SIM_SRC = """module PhaseCSwissSim

fn sim_step() -> Result(Int, Int) {
    var m = try map_new(Bytes, Bytes, 4)
    var i = 0
    while i < 40 {
        var k = "sim-key-long-heap-0123456789-"
        try bytes_append_int(inout k, i)
        var v = "sim-val-long-heap-0123456789-"
        try bytes_append_int(inout v, i)
        _ = try map_put(inout m, read k, read v)
        i = i +% 1
    }
    let mc = try Clone.clone(read m)
    if map_len(read mc) != 40 {
        return err(99)
    }
    var j = 0
    while j < 20 {
        var k = "sim-key-long-heap-0123456789-"
        try bytes_append_int(inout k, j)
        _ = try map_remove(inout m, read k)
        j = j +% 1
    }
    var s = try set_new(Bytes, 4)
    var u = 0
    while u < 30 {
        var sk = "sim-set-long-heap-0123456789-"
        try bytes_append_int(inout sk, u)
        _ = try set_add(inout s, read sk)
        u = u +% 1
    }
    let sc = try Clone.clone(read s)
    if set_len(read sc) != 30 {
        return err(98)
    }
    return ok(0)
}

pub fn main() -> Int {
    match sim_step() {
        ok(_) => { return 0 }
        err(c) => {
            if c >= 90 {
                return c
            }
            return 0
        }
    }
}
"""


def run_rain(args):
    env = dict(os.environ)
    env["RAIN_CC"] = env.get("RAIN_CC", "clang")
    env["RAIN_CHECK_LEAKS"] = "1"
    return subprocess.run(RAIN + args, capture_output=True, text=True, env=env, cwd=str(REPO))


def main():
    with tempfile.TemporaryDirectory(prefix="rain_phase_c_") as td:
        p = pathlib.Path(td) / "swiss.rain"
        p.write_text(SWISS_TEST_SRC, encoding="utf-8")

        r = run_rain(["test", "--sanitize", str(p)])
        assert r.returncode == 0, f"SwissTable tests failed:\n{r.stdout}\n{r.stderr}"
        print("PASS [Phase C SwissTable tests + tombstone rehash + ASan + leak check]")

        ps = pathlib.Path(td) / "swiss_sim.rain"
        ps.write_text(SWISS_SIM_SRC, encoding="utf-8")
        rs = run_rain(["sim", "--sanitize", "--faults", "oom", "--seeds", "25", str(ps)])
        assert rs.returncode == 0, f"SwissTable VOPR OOM failed:\n{rs.stdout}\n{rs.stderr}"
        print("PASS [Phase C SwissTable VOPR OOM rollback 25 seeds]")

        rw = run_rain(["test", "--target", "wasm32-wasip1", str(p)])
        assert rw.returncode == 0, f"SwissTable wasm32 failed:\n{rw.stdout}\n{rw.stderr}"
        print("PASS [Phase C SwissTable wasm32-wasip1 parity]")
    print("ALL PHASE C SWISSTABLE TESTS PASSED")


if __name__ == "__main__":
    main()
