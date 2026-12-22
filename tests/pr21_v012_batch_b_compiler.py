import json
import os
import pathlib
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"


def run_rain(args, cwd=None, env=None):
    full_env = dict(os.environ)
    if env:
        full_env.update(env)
    return subprocess.run(
        [sys.executable, "-B", str(RAIN), *args],
        cwd=cwd or REPO,
        env=full_env,
        text=True,
        capture_output=True,
    )


def test_rf04_cross_package_generics_linear_and_trait_closers(tmp):
    d = tmp / "rf04"
    d.mkdir()
    (d / "helper.rain").write_text("module Helper\npub fn scale(x: Int) -> Int { return x *% 10 }\n")
    (d / "eng.rain").write_text("""module Eng
import Helper

pub trait App {
    fn step(self: inout Self) -> Int
    fn close_app(self: take Self) -> Unit
}

pub linear struct Wrapper[G: App] {
    inner: G,
    bonus: Int
}

pub fn add_bias(x: Int) -> Int {
    return x +% 7
}

pub fn run_app[G: App](app: take G) -> Int {
    let wrap = Wrapper { inner: app, bonus: Helper.scale(3) }
    with cown w = wrap {
        let res = when (inout w) {
            let s = App.step(inout w.inner)
            yield add_bias(s +% w.bonus)
        }
        return res
    } close unwrap_and_close(take w)
}

pub fn unwrap_and_close[G: App](w: take Wrapper(G)) -> Unit {
    let Wrapper { inner: inner, bonus: _ } = w
    with x = inner {
        _ = 0
    } close App.close_app(take x)
}

pub fn run_direct_cown[G: App](app: take G) -> Int {
    with cown a = app {
        let v = when (inout a) {
            yield App.step(inout a)
        }
        return v
    } close App.close_app(take a)
}
""")
    (d / "main.rain").write_text("""module Main
import Eng

linear struct MyApp {
    xs: List(Int)
}

impl App for MyApp {
    fn step(self: inout MyApp) -> Int {
        return list_len(read self.xs) +% 5
    }
    fn close_app(self: take MyApp) -> Unit {
        let MyApp { xs: xs } = self
        list_free(take xs)
    }
}

fn main() -> Int {
    match list_new(Int, 4) {
        ok(xs1) => {
            match list_new(Int, 4) {
                ok(xs2) => {
                    let a = Eng.run_app(take MyApp { xs: xs1 })
                    let b = Eng.run_direct_cown(take MyApp { xs: xs2 })
                    print_int(a +% b)
                    return 0
                }
                err(_) => {
                    list_free(take xs1)
                    return 1
                }
            }
        }
        err(_) => {
            return 1
        }
    }
}
""")
    assert run_rain(["check", str(d / "eng.rain")]).returncode == 0
    r_run = run_rain(["run", "--sanitize", str(d / "main.rain")])
    assert r_run.returncode == 0 and r_run.stdout.strip() == "47", r_run.stderr

    (d / "bad_r403.rain").write_text("""module Bad403
import Eng
linear struct MyApp { xs: List(Int) }
impl App for MyApp {
    fn step(self: inout MyApp) -> Int { return 0 }
    fn close_app(self: take MyApp) -> Unit { let MyApp { xs: xs } = self\n list_free(take xs) }
}
fn main() -> Int {
    match list_new(Int, 2) {
        ok(xs) => {
            let w = Wrapper { inner: MyApp { xs: xs }, bonus: 1 }
            Eng.unwrap_and_close(take w)
            return 0
        }
        err(_) => { return 1 }
    }
}
""")
    r_403 = run_rain(["check", "--json", str(d / "bad_r403.rain")])
    assert r_403.returncode != 0
    assert any(x["code"] == "R403" for x in json.loads(r_403.stdout)["diagnostics"]), r_403.stdout

    (d / "bad_unimported.rain").write_text("""module BadUnimp
import Eng
fn main() -> Int {
    return Helper.scale(2)
}
""")
    r_un = run_rain(["check", "--json", str(d / "bad_unimported.rain")])
    assert r_un.returncode != 0
    assert any(x["code"] == "R401" for x in json.loads(r_un.stdout)["diagnostics"]), r_un.stdout


def test_rf10_callback_sync_polymorphism_and_r606_soundness(tmp):
    d = tmp / "rf10"
    d.mkdir()
    (d / "sorter.rain").write_text("""module Sorter
import std.Sort

fn cmp_desc(a: read Int, b: read Int) -> Int {
    if a > b { return -1 }
    if a < b { return 1 }
    return 0
}

pub fn sort_desc(xs: inout List(Int)) -> Unit {
    Sort.sort_by(inout xs, cmp_desc)
}
""")
    (d / "ok_when.rain").write_text("""module OkWhen
import std.Sort
import Sorter

fn cmp_asc(a: read Int, b: read Int) -> Int {
    if a < b { return -1 }
    if a > b { return 1 }
    return 0
}

fn apply_twice(x: Int, f: fn(Int) -> Int) -> Int {
    return f(f(x))
}

fn inc(x: Int) -> Int {
    return x +% 1
}

fn main() -> Int {
    match list_new(Int, 4) {
        ok(raw) => {
            var xs = raw
            _ = list_push(inout xs, 3)
            _ = list_push(inout xs, 1)
            _ = list_push(inout xs, 2)
            with cown c = xs {
                let first = when (inout c) {
                    Sort.sort_by(inout c, cmp_asc)
                    Sort.sort_by(inout c, |a: read Int, b: read Int| -> Int => a -% b)
                    Sorter.sort_desc(inout c)
                    let bumped = apply_twice(10, inc)
                    match list_get(read c, 0) {
                        ok(v) => { yield v +% bumped }
                        err(_) => { yield -1 }
                    }
                }
                print_int(first)
            } close list_free(take c)
            return 0
        }
        err(_) => { return 1 }
    }
}
""")
    r_ok = run_rain(["run", "--sanitize", str(d / "ok_when.rain")])
    assert r_ok.returncode == 0 and r_ok.stdout.strip() == "15", r_ok.stderr

    (d / "bad_sync_cb.rain").write_text("""module BadSyncCb
import std.Sort
fn sync_cmp(a: read Int, b: read Int) -> Int {
    with cown k = 0 {
        when (read k) { _ = k }
    }
    return a -% b
}
fn main() -> Int {
    match list_new(Int, 2) {
        ok(xs) => {
            with cown c = xs {
                when (inout c) {
                    Sort.sort_by(inout c, sync_cmp)
                }
            } close list_free(take c)
            return 0
        }
        err(_) => { return 1 }
    }
}
""")
    r_b1 = run_rain(["check", "--json", str(d / "bad_sync_cb.rain")])
    assert r_b1.returncode != 0 and any(x["code"] == "R606" for x in json.loads(r_b1.stdout)["diagnostics"])

    (d / "bad_opaque_cb.rain").write_text("""module BadOpaqueCb
import std.Sort
fn sync_cmp(a: read Int, b: read Int) -> Int {
    with cown k = 0 {
        when (read k) { _ = k }
    }
    return a -% b
}
fn main() -> Int {
    let cb: fn(read Int, read Int) -> Int with CownSync = sync_cmp
    match list_new(Int, 2) {
        ok(xs) => {
            with cown c = xs {
                when (inout c) {
                    Sort.sort_by(inout c, cb)
                }
            } close list_free(take c)
            return 0
        }
        err(_) => { return 1 }
    }
}
""")
    r_b2 = run_rain(["check", "--json", str(d / "bad_opaque_cb.rain")])
    assert r_b2.returncode != 0 and any(x["code"] == "R606" for x in json.loads(r_b2.stdout)["diagnostics"])

    (d / "bad_inline_when.rain").write_text("""module BadInlineWhen
import std.Sort
fn main() -> Int {
    match list_new(Int, 2) {
        ok(xs) => {
            with cown c = xs {
                with cown d = 0 {
                    when (inout c) {
                        Sort.sort_by(inout c, |a: read Int, b: read Int| -> Int {
                            when (read d) { _ = d }
                            return a -% b
                        })
                    }
                }
            } close list_free(take c)
            return 0
        }
        err(_) => { return 1 }
    }
}
""")
    r_b3 = run_rain(["check", "--json", str(d / "bad_inline_when.rain")])
    assert r_b3.returncode != 0 and any(x["code"] == "R606" for x in json.loads(r_b3.stdout)["diagnostics"])

    (d / "bad_transitive_sync.rain").write_text("""module BadTransSync
import std.Sort
fn sync_cmp(a: read Int, b: read Int) -> Int {
    with cown k = 0 {
        when (read k) { _ = k }
    }
    return a -% b
}
fn tainted_sort(xs: inout List(Int)) -> Unit {
    Sort.sort_by(inout xs, sync_cmp)
}
fn main() -> Int {
    match list_new(Int, 2) {
        ok(xs) => {
            with cown c = xs {
                when (inout c) {
                    tainted_sort(inout c)
                }
            } close list_free(take c)
            return 0
        }
        err(_) => { return 1 }
    }
}
""")
    r_b4 = run_rain(["check", "--json", str(d / "bad_transitive_sync.rain")])
    assert r_b4.returncode != 0 and any(x["code"] == "R606" for x in json.loads(r_b4.stdout)["diagnostics"])


def test_rf02_pool_and_arena_struct_fields_and_safety(tmp):
    d = tmp / "rf02"
    d.mkdir()
    (d / "ok_slab.rain").write_text("""module OkSlab

linear struct World {
    entities: Pool(Int),
    nodes: Arena(Int),
    other: Arena(Int)
}

fn free_world(w: take World) -> Unit {
    let World { entities: e, nodes: n, other: o } = w
    pool_free(take e)
    arena_free(take n)
    arena_free(take o)
}

fn spawn_ent[r](w: inout[r] World, v: Int) -> Result(PoolHandle(Int, r), Int) {
    return pool_push(inout w.entities, v)
}

fn run_ok() -> Result(Int, Int) {
    let pe = try pool_new(Int, 8)
    errdefer pool_free(take pe)
    let an = try arena_new(Int, 8)
    errdefer arena_free(take an)
    let ao = try arena_new(Int, 8)
    let init_w = World { entities: pe, nodes: an, other: ao }
    with var w = init_w {
        let h1 = try spawn_ent(inout w, 40)
        let v1 = try pool_get(read w.entities, h1)
        try pool_set(inout w.entities, h1, v1 +% 2)
        let v2 = try pool_get(read w.entities, h1)
        let ah = try arena_push(inout w.nodes, 100)
        let av = w.nodes[ah]
        try pool_remove(inout w.entities, h1)
        return ok(v2 +% av)
    } close free_world(take w)
}

fn main() -> Int {
    match run_ok() {
        ok(v) => { print_int(v)\n return 0 }
        err(_) => { return 1 }
    }
}
""")
    r_ok = run_rain(["run", "--sanitize", str(d / "ok_slab.rain")])
    assert r_ok.returncode == 0 and r_ok.stdout.strip() == "142", r_ok.stderr

    (d / "bad_cross_arena.rain").write_text("""module BadCrossArena
linear struct S { a1: Arena(Int), a2: Arena(Int) }
fn free_s(s: take S) -> Unit { let S { a1: a1, a2: a2 } = s\n arena_free(take a1)\n arena_free(take a2) }
fn f() -> Result(Int, Int) {
    let x1 = try arena_new(Int, 4)
    errdefer arena_free(take x1)
    let x2 = try arena_new(Int, 4)
    let init_s = S { a1: x1, a2: x2 }
    with var s = init_s {
        let h = try arena_push(inout s.a1, 7)
        return ok(s.a2[h])
    } close free_s(take s)
}
""")
    r_ca = run_rain(["check", "--json", str(d / "bad_cross_arena.rain")])
    assert r_ca.returncode != 0 and any(x["code"] == "R109" for x in json.loads(r_ca.stdout)["diagnostics"])

    (d / "bad_cross_world.rain").write_text("""module BadCrossWorld
linear struct W { p: Pool(Int) }
fn free_w(w: take W) -> Unit { let W { p: p } = w\n pool_free(take p) }
fn f() -> Result(Int, Int) {
    let p1 = try pool_new(Int, 4)
    errdefer pool_free(take p1)
    let p2 = try pool_new(Int, 4)
    let iw1 = W { p: p1 }
    let iw2 = W { p: p2 }
    with var w1 = iw1 {
        with var w2 = iw2 {
            let h = try pool_push(inout w1.p, 5)
            return pool_get(read w2.p, h)
        } close free_w(take w2)
    } close free_w(take w1)
}
""")
    r_cw = run_rain(["check", "--json", str(d / "bad_cross_world.rain")])
    assert r_cw.returncode != 0 and any(x["code"] == "R109" for x in json.loads(r_cw.stdout)["diagnostics"])

    (d / "bad_immut.rain").write_text("""module BadImmut
linear struct W { p: Pool(Int) }
fn free_w(w: take W) -> Unit { let W { p: p } = w\n pool_free(take p) }
fn f() -> Result(Int, Int) {
    let p1 = try pool_new(Int, 4)
    let iw = W { p: p1 }
    with w = iw {
        let h = try pool_push(inout w.p, 5)
        return ok(pool_handle_id(h))
    } close free_w(take w)
}
""")
    r_im = run_rain(["check", "--json", str(d / "bad_immut.rain")])
    assert r_im.returncode != 0 and any(x["code"] == "R302" for x in json.loads(r_im.stdout)["diagnostics"])

    (d / "bad_uaf.rain").write_text("""module BadUaf
linear struct S { a1: Arena(Int) }
fn free_s(s: take S) -> Unit { let S { a1: a1 } = s\n arena_free(take a1) }
fn f() -> Result(Int, Int) {
    let x1 = try arena_new(Int, 4)
    var s = S { a1: x1 }
    let h = try arena_push(inout s.a1, 7)
    free_s(take s)
    return ok(handle_id(h))
}
""")
    r_uaf = run_rain(["check", "--json", str(d / "bad_uaf.rain")])
    assert r_uaf.returncode != 0 and any(x["code"] == "R105" for x in json.loads(r_uaf.stdout)["diagnostics"])


def main():
    with tempfile.TemporaryDirectory(prefix="rain_pr21_") as td:
        tmp = pathlib.Path(td)
        test_rf04_cross_package_generics_linear_and_trait_closers(tmp)
        print("PASS test_rf04_cross_package_generics_linear_and_trait_closers")
        test_rf10_callback_sync_polymorphism_and_r606_soundness(tmp)
        print("PASS test_rf10_callback_sync_polymorphism_and_r606_soundness")
        test_rf02_pool_and_arena_struct_fields_and_safety(tmp)
        print("PASS test_rf02_pool_and_arena_struct_fields_and_safety")
    print("ALL PR21 BATCH B COMPILER TESTS PASSED")


if __name__ == "__main__":
    main()
