import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

ROOT = pathlib.Path(__file__).resolve().parents[1]
CLI = [sys.executable, "-B", str(ROOT / "tools" / "rain.py")]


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


def expect_run_ok(td: pathlib.Path, env: dict, name: str, src: str, want: str) -> None:
    p = td / f"pos_{name}.rain"
    p.write_text(src, encoding="utf-8")
    res = subprocess.run(
        [*CLI, "run", "--sanitize", str(p)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=120,
    )
    assert res.returncode == 0, f"{name} failed:\nstdout={res.stdout}\nstderr={res.stderr}"
    assert res.stdout.strip() == want, f"{name}: expected {want!r}, got {res.stdout.strip()!r}"


def test_nested_owned_and_borrows(td: pathlib.Path, env: dict) -> None:
    src = """module NestedOwned

struct Bucket {
    tag: Bytes,
    nums: List(Int),
    buf: ByteBuf,
}

struct Tree {
    name: Bytes,
    kids: List(Tree),
}

enum Entry {
    Empty,
    Group(List(Bytes), Map(Int, Set(Bytes))),
}

fn push_word(row: inout List(Bytes), w: Bytes) -> Result(Unit, Int) {
    _ = try list_push(inout row, w)
    return ok(())
}

fn build_tree(depth: Int) -> Result(Tree, Int) {
    var kids = try list_new(Tree, 2)
    if depth > 0 {
        let left = try build_tree(depth -% 1)
        let right = try build_tree(depth -% 1)
        _ = try list_push(inout kids, left)
        _ = try list_push(inout kids, right)
    }
    return ok(Tree { name: "node", kids: kids })
}

fn count_tree(t: read Tree) -> Int {
    var total = 1
    for child in read t.kids {
        total = total +% count_tree(read child)
    }
    return total
}

fn early_err_cleanup(fail: Bool) -> Result(Int, Int) {
    var outer = try list_new(List(Bytes), 4)
    var r0 = try list_new(Bytes, 2)
    _ = try list_push(inout r0, "heap_payload_ exceeding_23_bytes_sso_A")
    _ = try list_push(inout outer, r0)
    if fail {
        return err(9)
    }
    return ok(list_len(read outer))
}

fn generic_lookup[K: Eq + Hash](m: read Map(K, List(Int)), k: read K) -> Int {
    let r = map_with(read m, read k, |xs| => list_len(read xs))
    return unwrap_or(r, -1)
}

fn custom_close_list(xs: take List(Bytes)) -> Unit {
    list_free(take xs)
}

fn run_core() -> Result(Int, Int) {
    var matrix = try list_new(List(Bytes), 4)
    var row0 = try list_new(Bytes, 4)
    _ = try list_push(inout row0, "alpha_long_heap_string_000001")
    _ = try list_push(inout matrix, row0)
    var row1 = try list_new(Bytes, 4)
    _ = try list_push(inout matrix, row1)
    if 1 < list_len(read matrix) {
        try push_word(inout matrix[1], "beta_long_heap_string_000002")
        _ = try list_push(inout matrix[1], "gamma_long_heap_string_00003")
    }
    var total_words = 0
    for r in read matrix {
        total_words = total_words +% list_len(read r)
    }

    var idx = try map_new(Bytes, List(Int), 8)
    var b1 = try list_new(Int, 4)
    _ = try list_push(inout b1, 10)
    _ = try list_push(inout b1, 20)
    _ = try map_put(inout idx, "k1", take b1)
    var b1_repl = try list_new(Int, 4)
    _ = try list_push(inout b1_repl, 100)
    _ = try map_put(inout idx, "k1", take b1_repl)
    let mod_res = try map_modify(inout idx, "k1", |xs| => list_push(inout xs, 200))
    _ = mod_res
    let miss_res = map_modify(inout idx, "missing", |xs| => list_push(inout xs, 1))
    if is_ok(read miss_res) {
        return err(55)
    }
    let k1_len = generic_lookup(read idx, "k1")
    let k1_sum = try map_with(read idx, "k1", |xs| -> Int {
        var s = 0
        for v in read xs {
            s = s +% v
        }
        return s
    })

    var groups = try list_new(Entry, 2)
    var inner_m = try map_new(Int, Set(Bytes), 4)
    var st = try set_new(Bytes, 4)
    _ = try set_add(inout st, "member_exceeding_twenty_three_bytes_1")
    _ = try map_put(inout inner_m, 7, take st)
    var tags = try list_new(Bytes, 2)
    _ = try list_push(inout tags, "group_tag_exceeding_23_bytes_sso")
    _ = try list_push(inout groups, Entry.Group(tags, inner_m))
    _ = try list_push(inout groups, Entry.Empty)

    with var ar = try arena_new(Bucket, 4) {
        var bb = try buf_new(32)
        try buf_append_bytes(inout bb, "arena_nested_buffer_payload")
        var bn = try list_new(Int, 2)
        _ = try list_push(inout bn, 7)
        let h = try arena_push(inout ar, Bucket { tag: "b0", nums: bn, buf: bb })
        _ = try list_push(inout ar[h].nums, 8)
        if list_len(read ar[h].nums) != 2 {
            return err(56)
        }
    } close arena_free(take ar)

    var explicit_d = try list_new(Bytes, 2)
    defer custom_close_list(take explicit_d)
    _ = try list_push(inout explicit_d, "custom_deferred_heap_string_12345")

    _ = early_err_cleanup(true)
    let ok_c = try early_err_cleanup(false)
    let tree = try build_tree(3)
    let nodes = count_tree(read tree)

    with cown shared = try map_new(Bytes, List(Int), 4) {
        scope {
            spawn [shared] {
                when (inout shared) {
                    match list_new(Int, 2) {
                        ok(xs) => {
                            var loc = xs
                            _ = list_push(inout loc, 42)
                            _ = map_put(inout shared, "cown_k", take loc)
                        }
                        err(_) => {}
                    }
                }
            }
        }
        let cown_len = when (read shared) {
            yield unwrap_or(map_with(read shared, "cown_k", |xs| => list_len(read xs)), 0)
        }
        return ok(total_words +% k1_len +% k1_sum +% ok_c +% nodes +% cown_len)
    }
}

fn main() -> Int {
    print_int(unwrap_or(run_core(), -1))
    return 0
}
"""
    expect_run_ok(td, env, "nested_core", src, "322")
    print("PASS [pr22] nested Owned containers, in-place borrows, map_with/map_modify, Cown/Arena")


def test_dynamic_unwind_and_nll_loops(td: pathlib.Path, env: dict) -> None:
    src = """module DeepUnwindAndNll

fn must_list() -> List(Bytes) with Panic {
    match list_new(Bytes, 2) {
        ok(v) => { return v }
        err(_) => { panic(91) }
    }
    panic(92)
}

fn must_map() -> Map(Bytes, List(Bytes)) with Panic {
    match map_new(Bytes, List(Bytes), 4) {
        ok(m) => { return m }
        err(_) => { panic(93) }
    }
    panic(94)
}

fn deep_boom(depth: Int) -> Int with Panic {
    var a = must_list()
    var b = must_map()
    var c = must_list()
    var d = must_list()
    var e = must_list()
    var row = must_list()
    _ = list_push(inout a, "deep_frame_heap_allocation_payload_A_012345")
    _ = list_push(inout c, "deep_frame_heap_allocation_payload_C_012345")
    _ = list_push(inout d, "deep_frame_heap_allocation_payload_D_012345")
    _ = list_push(inout e, "deep_frame_heap_allocation_payload_E_012345")
    _ = list_push(inout row, "deep_frame_heap_allocation_payload_B_012345")
    _ = map_put(inout b, "deep_key_heap_allocation_payload_012345", take row)
    var defer_xs = must_list()
    defer list_free(take defer_xs)
    _ = list_push(inout defer_xs, "deferred_inside_deep_isolate_0123456789")
    if depth <= 0 {
        panic(77)
    }
    return deep_boom(depth -% 1) +% list_len(read a) +% map_len(read b) +%
           list_len(read c) +% list_len(read d) +% list_len(read e)
}

fn errdefer_owned_path(fail: Bool) -> Result(Int, Int) {
    var xs = try list_new(Bytes, 4)
    errdefer list_free(take xs)
    _ = try list_push(inout xs, "errdefer_on_owned_container_heap_01")
    _ = try list_push(inout xs, "errdefer_on_owned_container_heap_02")
    if fail {
        return err(8)
    }
    return ok(list_len(read xs))
}

fn nll_loop_reuse() -> Result(Int, Int) {
    var buf = try buf_new(32)
    var total = 0
    for i in 0 .. 5 {
        try buf_append_bytes(inout buf, "abcd")
        if buf_len(read buf) >= 4 {
            let sl = buf[0 .. 4]
            total = total +% slice_len(sl) +% i
        }
        buf_clear(inout buf)
    }
    let res: Result(Bytes, Int) = ok("owned_match_read_payload_exceeding_sso")
    var out = try buf_new(16)
    match read res {
        ok(b) => {
            if bytes_len(read b) >= 5 {
                let view = b[0 .. 5]
                try buf_append_slice(inout out, view)
            }
        }
        err(_) => {}
    }
    return ok(total +% buf_len(read out))
}

fn main() -> Int {
    handle Net with Evented {
        let iso1 = isolate {
            yield deep_boom(100)
        }
        var fiber_code = 0
        scope {
            spawn [var fiber_code] {
                let iso2 = isolate {
                    yield deep_boom(100)
                }
                match iso2 {
                    ok(_) => { fiber_code = -1 }
                    err(c) => { fiber_code = c }
                }
            }
        }
        let c1 = unwrap_err_or(iso1, -1)
        let nll = unwrap_or(nll_loop_reuse(), -1)
        let ed_ok = unwrap_or(errdefer_owned_path(false), -1)
        let ed_err = unwrap_err_or(errdefer_owned_path(true), -1)
        print_int(c1 +% fiber_code +% nll +% ed_ok +% ed_err)
    }
    return 0
}
"""
    expect_run_ok(td, env, "unwind_nll", src, "199")
    print("PASS [pr22] >512-slot dynamic Rain_Unwind (thread + fiber) & NLL-in-loop precision")


def test_vopr_oom_nested_containers(td: pathlib.Path, env: dict) -> None:
    src = """module SimNestedOom

fn exercise_once(iter: Int) -> Result(Int, Int) {
    var m = try map_new(Bytes, List(Bytes), 4)
    for k in 0 .. 6 {
        var row = try list_new(Bytes, 2)
        _ = try list_push(inout row, "simulated_oom_heap_bytes_payload_0001")
        _ = try list_push(inout row, "simulated_oom_heap_bytes_payload_0002")
        if k == 2 {
            _ = try map_put(inout m, "dup_key_exceeding_sso_23_bytes_01", take row)
        } else {
            var key = "key_prefix_exceeding_sso_"
            try bytes_append_int(inout key, iter *% 10 +% k)
            _ = try map_put(inout m, read key, take row)
        }
    }
    let mr = try map_modify(inout m, "dup_key_exceeding_sso_23_bytes_01", |xs| -> Result(Unit, Int) {
        _ = try list_push(inout xs, "extra_appended_under_map_modify_0003")
        return ok(())
    })
    _ = try mr
    let n = try map_with(read m, "dup_key_exceeding_sso_23_bytes_01", |xs| => list_len(read xs))
    return ok(n)
}

fn main() -> Int {
    var ok_runs = 0
    for i in 0 .. 4 {
        match exercise_once(i) {
            ok(n) => {
                if n != 3 {
                    return 88
                }
                ok_runs = ok_runs +% 1
            }
            err(_) => {}
        }
    }
    return 0
}
"""
    p = td / "sim_nested_oom.rain"
    p.write_text(src, encoding="utf-8")
    res = subprocess.run(
        [
            *CLI,
            "sim",
            "--jobs",
            "4",
            "--seeds",
            "80",
            "--faults",
            "oom,sched",
            "--rate",
            "20",
            str(p),
        ],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=180,
    )
    assert res.returncode == 0, f"VOPR nested container OOM failed:\n{res.stdout}\n{res.stderr}"
    print("PASS [pr22] 80-seed sanitized VOPR OOM + sched soak on Map(Bytes, List(Bytes))")


def test_negative_boundaries(td: pathlib.Path, env: dict) -> None:
    cases = [
        (
            "nest_arena_in_list",
            "R303",
            "module T\nstruct N { x: Int }\n"
            "fn bad() -> Result(Unit, Int) {\n"
            "    var xs = try list_new(Arena(N), 2)\n"
            "    _ = list_len(read xs)\n"
            "    return ok(())\n}\n",
        ),
        (
            "nest_pool_in_map",
            "R303",
            "module T\nstruct N { x: Int }\n"
            "fn bad() -> Result(Unit, Int) {\n"
            "    var m = try map_new(Int, Pool(N), 4)\n"
            "    _ = map_len(read m)\n"
            "    return ok(())\n}\n",
        ),
        (
            "nest_file_in_list",
            "R303",
            "module T\nfn bad() -> Result(Unit, Int) {\n"
            "    var xs = try list_new(File, 2)\n"
            "    _ = list_len(read xs)\n"
            "    return ok(())\n}\n",
        ),
        (
            "linear_arena_still_r201",
            "R201",
            "module T\narena struct N { v: Int }\n"
            "fn bad() -> Result(Int, Int) {\n"
            "    let a = try arena_new(N, 4)\n"
            "    _ = arena_len(read a)\n"
            "    return ok(0)\n}\n",
        ),
        (
            "linear_pool_still_r201",
            "R201",
            "module T\nstruct N { v: Int }\n"
            "fn bad() -> Result(Int, Int) {\n"
            "    let p = try pool_new(N, 4)\n"
            "    _ = pool_len(read p)\n"
            "    return ok(0)\n}\n",
        ),
        (
            "copy_nested_list_index",
            "R106",
            "module T\nfn bad(m: read List(List(Int))) -> Int {\n"
            "    if 0 < list_len(read m) {\n"
            "        let row = m[0]\n"
            "        return list_len(read row)\n"
            "    }\n"
            "    return 0\n}\n",
        ),
        (
            "copy_nested_list_get",
            "R106",
            "module T\nfn bad(m: read List(List(Int))) -> Result(Int, Int) {\n"
            "    let row = try list_get(read m, 0)\n"
            "    return ok(list_len(read row))\n}\n",
        ),
        (
            "copy_nested_map_get",
            "R106",
            "module T\nfn bad(m: read Map(Bytes, List(Int))) -> Result(Int, Int) {\n"
            "    let row = try map_get(read m, \"k\")\n"
            "    return ok(list_len(read row))\n}\n",
        ),
        (
            "copy_struct_container_field",
            "R106",
            "module T\nstruct Hold { xs: List(Int) }\n"
            "fn bad(h: read Hold) -> Int {\n"
            "    let ys = h.xs\n"
            "    return list_len(read ys)\n}\n",
        ),
        (
            "map_put_missing_take",
            "R310",
            "module T\nfn bad() -> Result(Unit, Int) {\n"
            "    var m = try map_new(Bytes, List(Int), 4)\n"
            "    var xs = try list_new(Int, 2)\n"
            "    _ = try map_put(inout m, \"k\", xs)\n"
            "    return ok(())\n}\n",
        ),
        (
            "map_modify_rehash_alias",
            "R107",
            "module T\nfn bad() -> Result(Unit, Int) {\n"
            "    var m = try map_new(Bytes, List(Int), 4)\n"
            "    _ = try map_modify(inout m, \"k\", |xs| -> Int {\n"
            "        map_clear(inout m)\n"
            "        return list_len(read xs)\n"
            "    })\n"
            "    return ok(())\n}\n",
        ),
        (
            "map_with_escape_slice",
            "R101",
            "module T\nfn bad(m: read Map(Int, Bytes)) -> Result(Int, Int) {\n"
            "    let s = try map_with(read m, 1, |b| => b[0 .. 0])\n"
            "    return ok(slice_len(s))\n}\n",
        ),
        (
            "list_index_alias_conflict",
            "R107",
            "module T\nfn touch(a: inout List(Int), b: read List(Int)) -> Int {\n"
            "    _ = list_push(inout a, list_len(read b))\n"
            "    return 0\n}\n"
            "fn bad(m: inout List(List(Int))) -> Int {\n"
            "    if 1 < list_len(read m) {\n"
            "        return touch(inout m[0], read m[1])\n"
            "    }\n"
            "    return 0\n}\n",
        ),
        (
            "inout_byte_index_rejected",
            "R302",
            "module T\nfn inc(x: inout Int) -> Unit { x = x +% 1 }\n"
            "fn bad() -> Result(Unit, Int) {\n"
            "    var b = try buf_new(4)\n"
            "    try buf_push_byte(inout b, 1)\n"
            "    if 0 < buf_len(read b) { inc(inout b[0]) }\n"
            "    return ok(())\n}\n",
        ),
        (
            "outer_view_across_loop_backedge",
            "R104",
            "module T\nfn bad() -> Result(Int, Int) {\n"
            "    var b = try buf_new(8)\n"
            "    try buf_push_byte(inout b, 65)\n"
            "    let sl = try buf_slice(read b, 0, 1)\n"
            "    var acc = 0\n"
            "    for i in 0 .. 2 {\n"
            "        acc = acc +% try slice_byte_at(sl, 0) +% i\n"
            "        try buf_push_byte(inout b, 66)\n"
            "    }\n"
            "    return ok(acc)\n}\n",
        ),
    ]
    for name, code, src in cases:
        expect_reject(td, env, name, code, src)
    print(f"PASS [pr22] {len(cases)}/{len(cases)} negative ownership, alias, and NLL checks")


def main() -> int:
    td = pathlib.Path(tempfile.mkdtemp(prefix="rain-pr22-"))
    cache_dir = pathlib.Path(os.environ.get("RAIN_CACHE_DIR", str(td / "cache")))
    env = base_env(cache_dir)
    try:
        test_nested_owned_and_borrows(td, env)
        test_dynamic_unwind_and_nll_loops(td, env)
        test_vopr_oom_nested_containers(td, env)
        test_negative_boundaries(td, env)
        print("PASS [pr22_phase1a_owned_containers] all Phase 1A checks passed")
        return 0
    finally:
        shutil.rmtree(td, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
