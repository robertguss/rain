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


def expect_diag(rainc, tmp, name, src, code):
    p = tmp / f"{name}.rain"
    p.write_text(src)
    r = subprocess.run([str(rainc), "check", "--json", str(p)], text=True, capture_output=True)
    assert r.returncode != 0, f"{name}: unexpectedly succeeded"
    diags = json.loads(r.stdout).get("diagnostics", [])
    codes = {d["code"] for d in diags}
    assert code in codes, f"{name}: expected {code}, got {codes}: {diags}"


def sanitize_env():
    env = {
        "RAIN_CHECK_LEAKS": "1",
        "UBSAN_OPTIONS": "halt_on_error=1",
    }
    if sys.platform.startswith("linux"):
        env["ASAN_OPTIONS"] = "detect_leaks=1"
    return env


def test_struct_field_containers_and_views(tmp, rainc):
    src = """module StructFieldContainers
linear struct Inner {
    vals: Map(Bytes, Bytes),
    tags: Set(Bytes),
    rx: ByteBuf,
}
linear struct Db {
    inner: Inner,
}
fn close_db(db: take Db) -> Unit {
    let Db { inner: inn } = db
    let Inner { vals: vs, tags: ts, rx: b } = inn
    map_free(take vs)
    set_free(take ts)
    buf_free(take b)
}
fn db_put(db: inout Db, k: read Bytes, v: read Bytes) -> Result(Bool, Int) {
    _ = try set_add(inout db.inner.tags, read k)
    return map_put(inout db.inner.vals, read k, read v)
}
fn db_view[r](db: read[r] Db, k: Slice(static)) -> Result(Slice(r), Int) {
    return map_get_view(read db.inner.vals, k)
}
fn make_db() -> Result(Db, Int) {
    let vs = try map_new(Bytes, Bytes, 8)
    match set_new(Bytes, 8) {
        ok(ts) => {
            match buf_new(16) {
                ok(b) => {
                    return ok(Db { inner: Inner { vals: vs, tags: ts, rx: b } })
                }
                err(e) => {
                    map_free(take vs)
                    set_free(take ts)
                    return err(e)
                }
            }
        }
        err(e) => {
            map_free(take vs)
            return err(e)
        }
    }
}
test "struct-field Map, Set, ByteBuf mutation and map_get_view work with 0 leaks" {
    with var db = try make_db() {
        let k1 = "alpha"
        let v1 = "one_two_three_four_five_six_seven_eight"
        expect(try db_put(inout db, read k1, read v1))
        let view = try db_view(read db, str_slice("alpha"))
        expect(slice_eq(view, str_slice("one_two_three_four_five_six_seven_eight")))
        expect(set_has_slice(read db.inner.tags, str_slice("alpha")))
        let removed = try map_remove(inout db.inner.vals, read k1)
        expect(bytes_eq(read removed, read v1))
        expect(set_remove(inout db.inner.tags, read k1))
        expect_eq(map_len(read db.inner.vals), 0)
        expect_eq(set_len(read db.inner.tags), 0)
        _ = try map_put(inout db.inner.vals, read k1, read v1)
        map_clear(inout db.inner.vals)
        set_clear(inout db.inner.tags)
        expect_eq(map_len(read db.inner.vals), 0)
        try buf_append_slice(inout db.inner.rx, str_slice("abcdef"))
        try buf_consume_front(inout db.inner.rx, 2)
        expect(slice_eq(try buf_slice(read db.inner.rx, 0, 4), str_slice("cdef")))
        buf_clear(inout db.inner.rx)
        expect_eq(buf_len(read db.inner.rx), 0)
    } close close_db(take db)
}
"""
    p = tmp / "struct_containers.rain"
    p.write_text(src)
    r = run_rain(["test", "--sanitize", str(p)], env=sanitize_env())
    assert r.returncode == 0, f"struct_containers failed:\n{r.stdout}\n{r.stderr}"

    expect_diag(
        rainc,
        tmp,
        "neg_immut_map_field",
        """module NegImmutMap
linear struct BoxM { m: Map(Bytes, Bytes) }
fn bad(b: read BoxM) -> Result(Bool, Int) {
    let k = "a"
    let v = "b"
    return map_put(inout b.m, read k, read v)
}
""",
        "R302",
    )

    expect_diag(
        rainc,
        tmp,
        "neg_immut_set_field",
        """module NegImmutSet
linear struct BoxS { s: Set(Bytes) }
fn bad(b: read BoxS) -> Result(Bool, Int) {
    let k = "a"
    return set_add(inout b.s, read k)
}
""",
        "R302",
    )

    expect_diag(
        rainc,
        tmp,
        "neg_view_mut_field",
        """module NegViewMut
linear struct BoxV { m: Map(Bytes, Bytes) }
fn bad(b: inout BoxV) -> Result(Int, Int) {
    let sl = try map_get_view(read b.m, str_slice("a"))
    let k = "b"
    let v = "c"
    _ = try map_put(inout b.m, read k, read v)
    return ok(slice_len(sl))
}
""",
        "R104",
    )

    expect_diag(
        rainc,
        tmp,
        "neg_buf_consume_while_borrowed",
        """module NegBufBorrow
linear struct BoxB { rx: ByteBuf }
fn bad(b: inout BoxB) -> Result(Int, Int) {
    let sl = try buf_slice(read b.rx, 0, 2)
    try buf_consume_front(inout b.rx, 1)
    return ok(slice_len(sl))
}
""",
        "R104",
    )

    expect_diag(
        rainc,
        tmp,
        "neg_temp_map_view",
        """module NegTempView
fn make_m() -> Result(Map(Bytes, Bytes), Int) {
    return map_new(Bytes, Bytes, 4)
}
fn bad() -> Result(Int, Int) {
    let sl = try map_get_view(read try make_m(), str_slice("a"))
    return ok(slice_len(sl))
}
""",
        "R101",
    )


def test_buf_consume_front_and_rem_checked(tmp, rainc):
    src = """module BufConsumeAndRem
test "buf_consume_front shifts tail in place and checks bounds" {
    with var b = try buf_new(8) {
        try buf_append_slice(inout b, str_slice("hello world"))
        try buf_consume_front(inout b, 0)
        expect_eq(buf_len(read b), 11)
        try buf_consume_front(inout b, 6)
        expect_eq(buf_len(read b), 5)
        expect(slice_eq(try buf_slice(read b, 0, 5), str_slice("world")))
        expect_eq(unwrap_err_or(buf_consume_front(inout b, -1), 0), 1)
        expect_eq(unwrap_err_or(buf_consume_front(inout b, 6), 0), 1)
        expect_eq(buf_len(read b), 5)
        try buf_consume_front(inout b, 5)
        expect_eq(buf_len(read b), 0)
        try buf_append_slice(inout b, str_slice("ok"))
        expect(slice_eq(try buf_slice(read b, 0, 2), str_slice("ok")))
    } close buf_free(take b)
}
test "rem_checked handles signs, zero, and INT64_MIN % -1 without UB" {
    expect_eq(try rem_checked(17, 5), 2)
    expect_eq(try rem_checked(-17, 5), -2)
    expect_eq(try rem_checked(17, -5), 2)
    expect_eq(try rem_checked(-17, -5), -2)
    expect_eq(try rem_checked(0, 7), 0)
    expect_eq(unwrap_err_or(rem_checked(10, 0), 0), 1)
    let min_i64 = (0 -% 9223372036854775807) -% 1
    expect_eq(unwrap_err_or(rem_checked(min_i64, -1), 0), 1)
}
"""
    p = tmp / "buf_and_rem.rain"
    p.write_text(src)
    r = run_rain(["test", "--sanitize", str(p)], env=sanitize_env())
    assert r.returncode == 0, f"buf_and_rem failed:\n{r.stdout}\n{r.stderr}"

    expect_diag(
        rainc,
        tmp,
        "neg_stale_len_after_consume",
        """module NegStaleLen
fn bad(b: inout ByteBuf) -> Result(Int, Int) {
    let n = buf_len(read b)
    if n > 0 {
        try buf_consume_front(inout b, 1)
        return ok(b[n - 1])
    }
    return ok(0)
}
""",
        "R504",
    )


def test_rain_format_dir_arg(tmp):
    src_dir = tmp / "fmt_tree"
    sub_dir = src_dir / "nested"
    sub_dir.mkdir(parents=True)
    a = src_dir / "a.rain"
    b = sub_dir / "b.rain"
    a.write_text("module A\nfn f()->Int{return 1}\n")
    b.write_text("module B\nfn g(x:Int)->Int{return x}\n")

    r_chk = run_rain(["format", "--check", str(src_dir)])
    assert r_chk.returncode == 1, f"expected check failure:\n{r_chk.stdout}\n{r_chk.stderr}"
    assert "a.rain" in r_chk.stderr and "b.rain" in r_chk.stderr, r_chk.stderr

    r_wr = run_rain(["format", "--write", str(src_dir)])
    assert r_wr.returncode == 0, f"format --write dir failed:\n{r_wr.stdout}\n{r_wr.stderr}"

    r_ok = run_rain(["format", "--check", "--forbid-comments", str(src_dir)])
    assert r_ok.returncode == 0, f"format --check dir failed:\n{r_ok.stdout}\n{r_ok.stderr}"

    r_missing = run_rain(["format", "--check", str(tmp / "no_such_dir")])
    assert r_missing.returncode == 1
    assert "path not found" in r_missing.stderr and "Traceback" not in r_missing.stderr

    empty = tmp / "empty_dir"
    empty.mkdir()
    r_empty = run_rain(["format", "--check", str(empty)])
    assert r_empty.returncode == 1
    assert "no .rain files found" in r_empty.stderr and "Traceback" not in r_empty.stderr


def test_transitive_opaque_linear_field(tmp):
    proj = tmp / "trans_proj"
    proj.mkdir()
    (proj / "leaf.rain").write_text(
        """module Leaf
pub linear struct LeafStore {
    items: List(Int),
}
pub fn make_leaf() -> Result(LeafStore, Int) {
    let xs = try list_new(Int, 4)
    return ok(LeafStore { items: xs })
}
pub fn free_leaf(l: take LeafStore) -> Unit {
    let LeafStore { items: xs } = l
    list_free(take xs)
}
pub fn add(l: inout LeafStore, v: Int) -> Result(Int, Int) {
    return list_push(inout l.items, v)
}
pub fn count(l: read LeafStore) -> Int {
    return list_len(read l.items)
}
"""
    )
    (proj / "mid.rain").write_text(
        """module Mid
import Leaf
pub linear struct MidDb {
    leaf: LeafStore,
}
pub fn make_db() -> Result(MidDb, Int) {
    let l = try Leaf.make_leaf()
    return ok(MidDb { leaf: l })
}
pub fn free_db(db: take MidDb) -> Unit {
    let MidDb { leaf: l } = db
    Leaf.free_leaf(take l)
}
pub fn push(db: inout MidDb, v: Int) -> Result(Int, Int) {
    return Leaf.add(inout db.leaf, v)
}
pub fn len(db: read MidDb) -> Int {
    return Leaf.count(read db.leaf)
}
"""
    )
    top = proj / "top.rain"
    top.write_text(
        """module Top
import Mid
test "opaque transitive linear field compiles and runs without re-importing Leaf" {
    with var db = try Mid.make_db() {
        _ = try Mid.push(inout db, 11)
        _ = try Mid.push(inout db, 22)
        expect_eq(Mid.len(read db), 2)
    } close Mid.free_db(take db)
}
"""
    )
    r = run_rain(["test", "--sanitize", str(top)], env=sanitize_env())
    assert r.returncode == 0, f"transitive opaque test failed:\n{r.stdout}\n{r.stderr}"
    ri = run_rain(["inspect", str(top)])
    assert ri.returncode == 0, f"transitive inspect failed:\n{ri.stdout}\n{ri.stderr}"

    bad_call = proj / "top_bad_call.rain"
    bad_call.write_text(
        """module TopBadCall
import Mid
fn bad() -> Result(Int, Int) {
    with var l = try Leaf.make_leaf() {
        return ok(0)
    } close Leaf.free_leaf(take l)
}
"""
    )
    rc1 = run_rain(["check", "--json", str(bad_call)])
    assert rc1.returncode != 0
    codes1 = {d["code"] for d in json.loads(rc1.stdout).get("diagnostics", [])}
    assert "R401" in codes1, f"expected R401, got {codes1}"

    bad_field = proj / "top_bad_field.rain"
    bad_field.write_text(
        """module TopBadField
import Mid
fn bad(db: read MidDb) -> Int {
    _ = db.leaf
    return 0
}
"""
    )
    rc2 = run_rain(["check", "--json", str(bad_field)])
    assert rc2.returncode != 0
    codes2 = {d["code"] for d in json.loads(rc2.stdout).get("diagnostics", [])}
    assert "R403" in codes2, f"expected R403, got {codes2}"


def test_module_named_hash_coexists_with_trait(tmp, rainc):
    proj = tmp / "hash_mod_proj"
    proj.mkdir()
    (proj / "hash.rain").write_text(
        """module Hash
pub fn make_tag() -> Int {
    return 77
}
"""
    )
    user = proj / "use_hash.rain"
    user.write_text(
        """module UseHash
import Hash
test "imported module Hash resolves module fn and still allows Hash.hash trait" {
    expect_eq(Hash.make_tag(), 77)
    let h = Hash.hash(42)
    expect(h != 0)
}
"""
    )
    r = run_rain(["test", "--sanitize", str(user)], env=sanitize_env())
    assert r.returncode == 0, f"module Hash test failed:\n{r.stdout}\n{r.stderr}"

    bad_mod = proj / "bad_mod_call.rain"
    bad_mod.write_text(
        """module BadModCall
import Hash
fn bad() -> Int {
    return Hash.nope()
}
"""
    )
    r_bad_mod = run_rain(["check", "--json", str(bad_mod)])
    assert r_bad_mod.returncode != 0
    codes_bm = {d["code"] for d in json.loads(r_bad_mod.stdout).get("diagnostics", [])}
    assert "R402" in codes_bm, f"expected R402, got {codes_bm}"

    expect_diag(
        rainc,
        tmp,
        "neg_trait_hash_no_import",
        """module NegTraitHash
fn bad() -> Int {
    return Hash.nope()
}
""",
        "R315",
    )


def main():
    sys.path.insert(0, str(REPO / "tools"))
    import rain as rain_cli

    rainc = rain_cli.ensure_rainc(rain_cli.cache_root())
    with tempfile.TemporaryDirectory(prefix="rain_pr18_") as td:
        tmp = pathlib.Path(td)
        test_struct_field_containers_and_views(tmp, rainc)
        test_buf_consume_front_and_rem_checked(tmp, rainc)
        test_rain_format_dir_arg(tmp)
        test_transitive_opaque_linear_field(tmp)
        test_module_named_hash_coexists_with_trait(tmp, rainc)
    print("PASS [pr18_v091_drain_gaps] struct Map/Set/ByteBuf, map_get_view, buf_consume_front, "
          "rem_checked, format DIR, transitive .raini, module Hash")


if __name__ == "__main__":
    main()
