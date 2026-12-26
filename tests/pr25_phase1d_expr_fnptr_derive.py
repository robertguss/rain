import json
import os
import pathlib
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

ROOT = pathlib.Path(__file__).resolve().parents[1]
if str(ROOT / "tests") not in sys.path:
    sys.path.insert(0, str(ROOT / "tests"))
from _rain_test_util import ensure_rainc

CLI = [str(ROOT / "bin" / "rain")]
CHECK_CERTS = [str(ROOT / "bin" / "rain"), "verify-certs"]


def base_env(cache_dir: pathlib.Path) -> dict:
    env = os.environ.copy()
    env["RAIN_CACHE_DIR"] = str(cache_dir)
    env["RAIN_CHECK_LEAKS"] = "1"
    env["UBSAN_OPTIONS"] = "halt_on_error=1"
    return env


def run_check_json(src_path: pathlib.Path, env: dict, cwd: pathlib.Path = ROOT) -> dict:
    res = subprocess.run(
        [*CLI, "check", "--json", str(src_path)],
        cwd=cwd,
        env=env,
        text=True,
        capture_output=True,
        timeout=90,
    )
    assert res.stdout.strip(), (res.returncode, res.stderr)
    return json.loads(res.stdout)


def expect_reject(
    td: pathlib.Path, env: dict, name: str, code: str, src: str, cwd: pathlib.Path = ROOT
) -> None:
    p = td / f"neg_{name}.rain"
    p.write_text(src, encoding="utf-8")
    data = run_check_json(p, env, cwd=cwd)
    assert not data["ok"], f"expected {name} to fail with {code}, but check passed"
    got = [d["code"] for d in data["diagnostics"]]
    assert code in got, f"{name}: expected {code}, got {got}: {data['diagnostics']}"


def expect_test_ok(
    td: pathlib.Path, env: dict, name: str, src: str, cwd: pathlib.Path = ROOT
) -> pathlib.Path:
    p = td / f"pos_{name}.rain"
    p.write_text(src, encoding="utf-8")
    res = subprocess.run(
        [*CLI, "test", "--sanitize", str(p)],
        cwd=cwd,
        env=env,
        text=True,
        capture_output=True,
        timeout=180,
    )
    assert res.returncode == 0, f"{name} failed:\nstdout={res.stdout}\nstderr={res.stderr}"
    return p


def verify_lean_certs(td: pathlib.Path, env: dict, src_path: pathlib.Path, label: str) -> None:
    cert_path = td / f"{label}.certs.json"
    c_res = subprocess.run(
        [*CLI, "check", "--emit-certs", str(cert_path), str(src_path)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=90,
    )
    assert c_res.returncode == 0, f"emit-certs {label} failed:\n{c_res.stdout}\n{c_res.stderr}"
    v_res = subprocess.run(
        [*CHECK_CERTS, "--source", str(src_path), str(cert_path)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=90,
    )
    assert v_res.returncode == 0, f"check_certs {label} failed:\n{v_res.stdout}\n{v_res.stderr}"


PILLAR1_POS = """module P1ExprCtrl

enum Shape {
    Dot,
    Box(Int, Int),
    Tag(Bytes)
}

linear struct LinTok {
    v: Int
}

fn consume_tok(t: take LinTok) -> Int {
    let LinTok { v: n } = t
    return n
}

fn fallible_half(x: Int) -> Result(Int, Int) {
    if x < 0 { return err(7) }
    return ok(x >> 1)
}

fn choose_region_slice[r](x: Slice(r), y: Slice(r), pick_x: Bool) -> Slice(r) {
    return if pick_x {
        yield x
    } else {
        yield y
    }
}

fn pick_wuffs_index(flag: Bool, s: read Shape) -> Int {
    let arr: [Int; 4] = [10, 20, 30, 40]
    let i = if flag {
        yield 1
    } else {
        yield 2
    }
    let j = match read s {
        Shape.Dot => { yield 0 }
        Shape.Box(_, _) => { yield 3 }
        Shape.Tag(_) => { yield 2 }
    }
    return arr[i] +% arr[j]
}

fn eval_nested(c: Bool, x: Int) -> Result(Int, Int) {
    let out = if c {
        let base = try fallible_half(x) else 70
        let bonus = match base {
            0 => { yield 1 }
            _ => { yield 2 }
        }
        yield base +% bonus
    } else if x == 0 {
        yield 99
    } else {
        yield -1
    }
    return ok(out)
}

fn run_p1() -> Result(Int, Int) {
    let s1 = Shape.Box(4, 5)
    if pick_wuffs_index(true, read s1) != 60 { return err(1) }
    let s2 = Shape.Tag("hello")
    let msg_len = match read s2 {
        Shape.Dot => { yield 0 }
        Shape.Box(a, b) => { yield a +% b }
        Shape.Tag(b) => { yield bytes_len(read b) }
    }
    if msg_len != 5 { return err(2) }

    if unwrap_or(eval_nested(true, 10), 0) != 7 { return err(3) }
    if unwrap_err_or(eval_nested(true, -4), 0) != 70 { return err(4) }
    if unwrap_or(eval_nested(false, 0), 0) != 99 { return err(5) }
    if unwrap_or(eval_nested(false, 3), 0) != -1 { return err(6) }

    let a = "alpha!"
    var pick_a = true
    let sl = if pick_a {
        yield try bytes_slice(read a, 0, 5)
    } else {
        yield str_slice("bravo!")
    }
    if slice_len(sl) != 5 { return err(7) }
    let sl_left = try bytes_slice(read a, 0, 2)
    let sl_right = try bytes_slice(read a, 2, 4)
    let sl_joined = choose_region_slice(sl_left, sl_right, false)
    if slice_len(sl_joined) != 4 { return err(71) }

    let t = LinTok { v: 42 }
    let consumed = if pick_a {
        yield consume_tok(take t)
    } else {
        yield consume_tok(take t) +% 1
    }
    if consumed != 42 { return err(8) }

    let iso_res = isolate {
        let inner = if true { yield 11 } else { yield 22 }
        yield inner +% 1
    }
    let iso_v = try iso_res
    if iso_v != 12 { return err(9) }

    with cown cw = 7 {
        let wv = when (cw) {
            let nxt = match cw {
                7 => { yield 19 }
                _ => { yield 0 }
            }
            cw = nxt
            yield nxt
        }
        if wv != 19 { return err(10) }
    }
    return ok(1)
}

test "if and match expressions borrow wuffs linear and concurrency" {
    let r = match run_p1() {
        ok(v) => { yield v }
        err(e) => { yield 0 -% e }
    }
    expect_eq(r, 1)
}
"""


def check_pillar1(td: pathlib.Path, env: dict) -> None:
    p = expect_test_ok(td, env, "p1_expr_ctrl", PILLAR1_POS)
    verify_lean_certs(td, env, p, "p1_expr_ctrl")

    fmt_p = td / "fmt_p1.rain"
    fmt_p.write_text(PILLAR1_POS, encoding="utf-8")
    r1 = subprocess.run(
        [*CLI, "format", "--write", str(fmt_p)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=60,
    )
    assert r1.returncode == 0, r1.stderr
    after1 = fmt_p.read_text(encoding="utf-8")
    r2 = subprocess.run(
        [*CLI, "format", "--check", str(fmt_p)],
        cwd=ROOT,
        env=env,
        text=True,
        capture_output=True,
        timeout=60,
    )
    assert r2.returncode == 0, f"rain format not idempotent:\n{r2.stderr}"
    assert fmt_p.read_text(encoding="utf-8") == after1

    expect_reject(
        td,
        env,
        "p1_r101_branch_slice_escape",
        "R101",
        """module NegP1R101
fn bad(c: Bool) -> Result(Int, Int) {
    let outer = "keep"
    let sl = if c {
        let inner = "temp"
        yield try bytes_slice(read inner, 0, 2)
    } else {
        yield try bytes_slice(read outer, 0, 2)
    }
    return ok(slice_len(sl))
}
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p1_r201_discard_linear_expr",
        "R201",
        """module NegP1R201
linear struct Tok { x: Int }
fn f(c: Bool) -> Int {
    _ = if c {
        yield Tok { x: 1 }
    } else {
        yield Tok { x: 2 }
    }
    return 0
}
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p1_r207_unused_result_in_expr_arm",
        "R207",
        """module NegP1R207
fn fallible() -> Result(Int, Int) { return ok(1) }
fn f(c: Bool) -> Int {
    let x = if c {
        fallible()
        yield 1
    } else {
        yield 2
    }
    return x
}
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p1_r203_asym_linear",
        "R203",
        """module NegP1R203
linear struct Tok { x: Int }
fn eat(t: take Tok) -> Int {
    let Tok { x: v } = t
    return v
}
fn bad(c: Bool) -> Int {
    let t = Tok { x: 3 }
    let r = if c {
        yield eat(take t)
    } else {
        yield 0
    }
    return r
}
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p1_r303_arm_mismatch",
        "R303",
        """module NegP1R303
fn bad(c: Bool) -> Int {
    let x = if c { yield 1 } else { yield true }
    return 0
}
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p1_r002_missing_else",
        "R002",
        """module NegP1R002
fn bad(c: Bool) -> Int {
    let x = if c { yield 1 }
    return x
}
fn main() -> Int { return 0 }
""",
    )


CB_API_RAIN = """module CbApi

pub struct Holder {
    f: fn(Int) -> Int
}

pub fn stash(cb: fn(Int) -> Int) -> Holder {
    return Holder { f: cb }
}

pub fn apply_once(cb: fn(Int) -> Int, x: Int) -> Int {
    return cb(x)
}

pub fn run_holder(h: read Holder, x: Int) -> Int {
    let f = h.f
    return f(x)
}
"""

PILLAR2_MAIN_RAIN = """module Main

import CbApi

enum Action {
    Unary(fn(Int) -> Int),
    EntEnv(fn() -> Int with Entropy + Env)
}

fn add1(x: Int) -> Int {
    return x +% 1
}

fn mul3(x: Int) -> Int {
    return x *% 3
}

fn pure_seven() -> Int {
    return 7
}

fn read_ent_argc() -> Int with Entropy, Env {
    return (entropy_u64() & 15) +% args_count()
}

fn choose_fn(flag: Bool) -> fn(Int) -> Int {
    return if flag {
        yield add1
    } else {
        yield |v| => v +% 100
    }
}

fn run_p2() -> Result(Int, Int) {
    let h1 = CbApi.stash(add1)
    let h2 = CbApi.stash(|v| => v *% 2)
    if CbApi.run_holder(read h1, 10) != 11 { return err(1) }
    if CbApi.run_holder(read h2, 10) != 20 { return err(2) }

    let local_bias = 5
    if CbApi.apply_once(|v| => v +% local_bias, 9) != 14 { return err(3) }

    let tbl: [fn(Int) -> Int; 3] = [add1, mul3, choose_fn(false)]
    let f0 = tbl[0]
    let f1 = tbl[1]
    let f2 = tbl[2]
    if f0(4) +% f1(4) +% f2(4) != 121 { return err(4) }

    var fn_list = try list_new(fn(Int) -> Int, 4)
    _ = try list_push(inout fn_list, add1)
    _ = try list_push(inout fn_list, |z| => z -% 2)
    let lf = try list_get(read fn_list, 1)
    if lf(10) != 8 { return err(5) }

    var fn_map = try map_new(Bytes, fn(Int) -> Int, 4)
    _ = try map_put(inout fn_map, "inc", add1)
    let mf = try map_get(read fn_map, "inc")
    if mf(41) != 42 { return err(6) }

    with var ar = try arena_new(fn(Int) -> Int, 4) {
        let ah = try arena_push(inout ar, mul3)
        let af = try arena_get(read ar, ah)
        if af(6) != 18 { return err(7) }
    } close arena_free(take ar)

    with var pl = try pool_new(fn(Int) -> Int, 4) {
        let ph = try pool_push(inout pl, add1)
        let pf = try pool_get(read pl, ph)
        if pf(6) != 7 { return err(8) }
    } close pool_free(take pl)

    let self_handled: fn(Int) -> Int = |x| {
        var t = 0
        handle Entropy with MockEntropy {
            entropy_mock_seed(42)
            t = entropy_u64() & 7
        }
        return x +% t
    }
    if self_handled(8) < 8 { return err(9) }

    var cur_fn: fn(Int) -> Int = add1
    cur_fn = mul3
    if cur_fn(5) != 15 { return err(10) }

    with cown cw_fn = choose_fn(true) {
        let cw_out = when (read cw_fn) {
            let fp = cw_fn
            yield fp(30)
        }
        if cw_out != 31 { return err(11) }
    }

    let sp_fn = choose_fn(false)
    with cown res_cw = 0 {
        scope {
            spawn [sp_fn, res_cw] {
                let v = sp_fn(23)
                when (res_cw) {
                    res_cw = v
                }
            }
        }
        let got_sp = when (read res_cw) {
            yield res_cw
        }
        if got_sp != 123 { return err(12) }
    }

    let act1 = Action.EntEnv(pure_seven)
    let act2 = Action.EntEnv(read_ent_argc)
    var eff_sum = 0
    handle Entropy with MockEntropy {
        entropy_mock_seed(11)
        handle Env with OsEnv {
            let v1 = match act1 {
                Action.Unary(u) => { yield u(1) }
                Action.EntEnv(c) => { yield c() }
            }
            let v2 = match act2 {
                Action.Unary(u) => { yield u(1) }
                Action.EntEnv(c) => { yield c() }
            }
            eff_sum = v1 +% v2
        }
    }
    if eff_sum < 7 { return err(13) }
    return ok(1)
}

test "fn pointers across containers cown spawn when and effects" {
    let r = match run_p2() {
        ok(v) => { yield v }
        err(e) => { yield 0 -% e }
    }
    expect_eq(r, 1)
}
"""


def check_pillar2(td: pathlib.Path, env: dict) -> None:
    pkg = td / "p2_pkg"
    (pkg / "src").mkdir(parents=True)
    (pkg / "rain.toml").write_text(
        '[package]\nname = "p2_pkg"\nversion = "0.1.0"\n', encoding="utf-8"
    )
    (pkg / "src" / "cb_api.rain").write_text(CB_API_RAIN, encoding="utf-8")
    main_p = pkg / "src" / "main.rain"
    main_p.write_text(PILLAR2_MAIN_RAIN, encoding="utf-8")

    rainc = ensure_rainc(pathlib.Path(env["RAIN_CACHE_DIR"]))
    iface_p = td / "cb_api.raini"
    ir = subprocess.run(
        [str(rainc), "iface", str(pkg / "src" / "cb_api.rain"), "-o", str(iface_p)],
        cwd=pkg,
        env=env,
        text=True,
        capture_output=True,
        timeout=60,
    )
    assert ir.returncode == 0, ir.stderr
    assert "FnEscape_1" in iface_p.read_text(encoding="utf-8")

    tr = subprocess.run(
        [*CLI, "test", "--sanitize", str(main_p)],
        cwd=pkg,
        env=env,
        text=True,
        capture_output=True,
        timeout=180,
    )
    assert tr.returncode == 0, f"Pillar 2 pkg failed:\n{tr.stdout}\n{tr.stderr}"

    neg_dir = pkg / "src"
    expect_reject(
        neg_dir,
        env,
        "p2_r105_cross_mod_escape",
        "R105",
        """module NegEscape
import CbApi
fn main() -> Int {
    let k = 9
    let h = CbApi.stash(|x| => x +% k)
    return CbApi.run_holder(read h, 1)
}
""",
        cwd=pkg,
    )
    expect_reject(
        td,
        env,
        "p2_r501_unlisted_eff",
        "R501",
        """module NegR501
fn tick() -> Int with Clock { return mono_now_ns() }
struct BoxFn { f: fn() -> Int }
fn main() -> Int {
    let b = BoxFn { f: tick }
    return 0
}
""",
    )
    expect_reject(
        td,
        env,
        "p2_r501_call_without_eff",
        "R501",
        """module NegR501Call
fn invoke(f: fn() -> Int with Clock) -> Int {
    return f()
}
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p2_r502_unlisted_ffi",
        "R502",
        """module NegR502
extern fn abs(x: Int) -> Int
fn wrap_ffi(x: Int) -> Int with Ffi {
    return abs(x)
}
fn main() -> Int {
    let f: fn(Int) -> Int = wrap_ffi
    return f(1)
}
""",
    )
    expect_reject(
        td,
        env,
        "p2_r606_store_when_fn",
        "R606",
        """module NegR606Store
fn touches_when() -> Int {
    with cown c = 1 {
        let v = when (read c) { yield c }
        return v
    }
}
fn main() -> Int {
    let f: fn() -> Int = touches_when
    return f()
}
""",
    )
    expect_reject(
        td,
        env,
        "p2_r606_call_cownsync_in_when",
        "R606",
        """module NegR606Call
fn run(f: fn() -> Int with CownSync) -> Int {
    with cown c = 1 {
        let r = when (read c) {
            yield f() +% c
        }
        return r
    }
}
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p2_r608_store_scope_fn",
        "R608",
        """module NegR608
fn uses_scope() -> Int {
    scope {
        spawn [] {
            let x = 1
            _ = x
        }
    }
    return 0
}
fn main() -> Int {
    let f: fn() -> Int with CownSync = uses_scope
    return f()
}
""",
    )


MODELS_RAIN = """module Models

derive(Eq, Clone, Json)
pub value struct GeoPoint {
    coords: [i32; 2],
    id: u64,
    weight: Float64,
    ratio: f32,
    active: Bool
}

derive(Eq, Clone, Json)
pub struct BoxedId {
    v: Int
}

derive(Clone, Json)
pub enum ShapeKind {
    Origin,
    Scale(Float64),
    Rect(i32, i32),
    Named(Bytes, List(u8))
}

derive(Clone, Json)
pub struct Payload {
    title: Bytes,
    pt: GeoPoint,
    shapes: List(ShapeKind),
    tags: [Bytes; 2],
    scores: Map(Bytes, Int)
}

derive(Clone)
pub struct ScratchBundle {
    raw: ByteBuf,
    seen: Set(Int),
    outcome: Result(Bytes, Int)
}
"""

PILLAR3_MAIN_RAIN = """module Main

import Models
import std.Json
import std.Str

fn dup_pair[T: Clone](x: read T) -> Result(List(T), Int) {
    var out = try list_new(T, 2)
    _ = try list_push(inout out, try Clone.try_clone(read x))
    _ = try list_push(inout out, try Clone.try_clone(read x))
    return ok(out)
}

fn roundtrip_check[T: Json + Eq](x: read T) -> Result(Bool, Int) {
    let enc = try map_err(Json.to_json(read x), |_| => 91)
    let sl = try bytes_slice(read enc, 0, bytes_len(read enc))
    let dec = try map_err(Json.from_json(T, sl), |_| => 92)
    return ok(Eq.eq(read x, read dec))
}

fn make_sample_payload() -> Result(Payload, Int) {
    var nums = try list_new(u8, 3)
    _ = try list_push(inout nums, 7)
    _ = try list_push(inout nums, 255)
    var sh = try list_new(ShapeKind, 4)
    _ = try list_push(inout sh, ShapeKind.Origin)
    _ = try list_push(inout sh, ShapeKind.Scale(0.1))
    _ = try list_push(inout sh, ShapeKind.Rect(-12, 34))
    _ = try list_push(inout sh, ShapeKind.Named(" edge\\\"x\\n", nums))
    var sc = try map_new(Bytes, Int, 8)
    _ = try map_put(inout sc, "z_last", 4)
    _ = try map_put(inout sc, "a_first", 1)
    _ = try map_put(inout sc, "m_mid", -99)
    let pt = GeoPoint {
        coords: [-5, 42],
        id: 18446744073709551615,
        weight: 0.1,
        ratio: f32(0.1),
        active: true,
    }
    return ok(Payload {
        title: "alpha/beta",
        pt: pt,
        shapes: sh,
        tags: ["k0", "long-sso-bypass-tag-string-0123456789"],
        scores: sc,
    })
}

fn run_p3() -> Result(Int, Int) {
    let p0 = GeoPoint {
        coords: [3, -4],
        id: 9223372036854775808,
        weight: -0.0,
        ratio: -f32(0.0),
        active: false,
    }
    let p1 = Clone.clone(read p0)
    if not Eq.eq(read p0, read p1) { return err(1) }
    let p_pair = try dup_pair(read p0)
    if list_len(read p_pair) != 2 { return err(2) }
    let bid = BoxedId { v: 77 }
    let bid2 = try Clone.clone(read bid)
    if not Eq.eq(read bid, read bid2) { return err(21) }

    let p0_json = try map_err(Json.to_json(read p0), |_| => 10)
    if not bytes_eq(
        read p0_json,
        "{\\"coords\\":[3,-4],\\"id\\":9223372036854775808,\\"weight\\":0,\\"ratio\\":0,\\"active\\":false}"
    ) {
        return err(3)
    }

    if not (try roundtrip_check(read p0)) { return err(31) }

    var pl = try make_sample_payload()
    var pl_clone = try Clone.clone(read pl)
    let pl_bytes = try map_err(Json.to_json(read pl), |_| => 11)
    let pl_clone_bytes = try map_err(Json.to_json(read pl_clone), |_| => 111)
    if not bytes_eq(read pl_bytes, read pl_clone_bytes) { return err(4) }
    _ = try map_put(inout pl_clone.scores, "mutated", 777)
    if map_has(read pl.scores, "mutated") { return err(5) }
    let pl_pair = try dup_pair(read pl)
    if list_len(read pl_pair) != 2 { return err(6) }

    let pl_sl = try bytes_slice(read pl_bytes, 0, bytes_len(read pl_bytes))
    if not Str.contains(pl_sl, str_slice("\\"id\\":18446744073709551615")) {
        return err(8)
    }
    if not Str.contains(pl_sl, str_slice("\\"weight\\":0.1,\\"ratio\\":0.1")) {
        return err(9)
    }
    if not Str.contains(
        pl_sl,
        str_slice("\\"scores\\":{\\"a_first\\":1,\\"m_mid\\":-99,\\"z_last\\":4}")
    ) {
        return err(10)
    }
    let pl_back = try map_err(Json.from_json(Payload, pl_sl), |_| => 12)
    let pl_back_bytes = try map_err(Json.to_json(read pl_back), |_| => 121)
    if not bytes_eq(read pl_bytes, read pl_back_bytes) { return err(11) }
    if not Eq.eq(read pl.pt, read pl_back.pt) { return err(112) }

    var raw_b = try buf_new(16)
    try buf_append_slice(inout raw_b, str_slice("hello"))
    var seen_s = try set_new(Int, 4)
    _ = try set_add(inout seen_s, 17)
    let sb = ScratchBundle {
        raw: raw_b,
        seen: seen_s,
        outcome: ok("fine"),
    }
    var sb2 = try Clone.clone(read sb)
    try buf_push_byte(inout sb2.raw, 33)
    if buf_len(read sb.raw) != 5 or buf_len(read sb2.raw) != 6 { return err(12) }
    if not set_has(read sb2.seen, 17) { return err(13) }

    let extra_ok = str_slice(
        "{\\"unknown\\":[1,2,3],\\"coords\\":[9,8],\\"id\\":42,\\"weight\\":3.14,\\"ratio\\":3.14,\\"active\\":true}"
    )
    let gp_extra = try map_err(Json.from_json(GeoPoint, extra_ok), |_| => 13)
    if i64(gp_extra.coords[0]) != 9 or gp_extra.ratio != f32(3.14) { return err(14) }

    let dup_key = str_slice(
        "{\\"coords\\":[1,2],\\"coords\\":[3,4],\\"id\\":1,\\"weight\\":1,\\"ratio\\":1,\\"active\\":true}"
    )
    let is_syn = match Json.from_json(GeoPoint, dup_key) {
        ok(_) => { yield false }
        err(e) => {
            yield match e {
                JsonError.InvalidSyntax => { yield true }
                _ => { yield false }
            }
        }
    }
    if not is_syn { return err(15) }

    let missing_f = str_slice("{\\"coords\\":[1,2],\\"id\\":1,\\"weight\\":1,\\"active\\":true}")
    let is_nf = match Json.from_json(GeoPoint, missing_f) {
        ok(_) => { yield false }
        err(e) => {
            yield match e {
                JsonError.NotFound => { yield true }
                _ => { yield false }
            }
        }
    }
    if not is_nf { return err(16) }

    let bad_arr = str_slice(
        "{\\"coords\\":[1,2,3],\\"id\\":1,\\"weight\\":1,\\"ratio\\":1,\\"active\\":true}"
    )
    let is_ty = match Json.from_json(GeoPoint, bad_arr) {
        ok(_) => { yield false }
        err(e) => {
            yield match e {
                JsonError.InvalidType => { yield true }
                _ => { yield false }
            }
        }
    }
    if not is_ty { return err(17) }

    let bad_u8 = str_slice("{\\"Named\\":[\\"tag\\",[256]]}")
    let is_num = match Json.from_json(ShapeKind, bad_u8) {
        ok(_) => { yield false }
        err(e) => {
            yield match e {
                JsonError.InvalidNumber => { yield true }
                _ => { yield false }
            }
        }
    }
    if not is_num { return err(18) }

    let nan_pt = GeoPoint {
        coords: [0, 0],
        id: 0,
        weight: float_from_bits(9221120237041090560),
        ratio: f32(1.0),
        active: false,
    }
    let is_nan_err = match Json.to_json(read nan_pt) {
        ok(_) => { yield false }
        err(e) => {
            yield match e {
                JsonError.InvalidNumber => { yield true }
                _ => { yield false }
            }
        }
    }
    if not is_nan_err { return err(19) }
    return ok(1)
}

test "derive Clone and Json across modules generics floats u64 and errors" {
    let r = match run_p3() {
        ok(v) => { yield v }
        err(e) => { yield 0 -% e }
    }
    expect_eq(r, 1)
}
"""

PILLAR3_SIM_RAIN = """module SimOomDerive

import Models
import std.Json

fn step() -> Result(Int, Int) {
    var nums = try list_new(u8, 4)
    _ = try list_push(inout nums, 1)
    _ = try list_push(inout nums, 2)
    var sh = try list_new(ShapeKind, 4)
    _ = try list_push(inout sh, ShapeKind.Named("heap-string-exceeding-32-bytes-0123456789", nums))
    _ = try list_push(inout sh, ShapeKind.Rect(10, 20))
    var sc = try map_new(Bytes, Int, 8)
    _ = try map_put(inout sc, "key_b_long_heap_0123456789abcdef", 20)
    _ = try map_put(inout sc, "key_a_long_heap_0123456789abcdef", 10)
    let pl = Payload {
        title: "payload-title-long-heap-0123456789abcdef",
        pt: GeoPoint {
            coords: [7, 8],
            id: 18446744073709551615,
            weight: 0.1,
            ratio: f32(0.1),
            active: true,
        },
        shapes: sh,
        tags: [
            "tag-zero-long-heap-0123456789abcdef",
            "tag-one-long-heap-0123456789abcdef",
        ],
        scores: sc,
    }
    let jb0 = try map_err(Json.to_json(read pl), |_| => 1)
    let c1 = try Clone.clone(read pl)
    let jb = try map_err(Json.to_json(read c1), |_| => 2)
    if not bytes_eq(read jb0, read jb) { return err(98) }
    let jsl = try bytes_slice(read jb, 0, bytes_len(read jb))
    let back = try map_err(Json.from_json(Payload, jsl), |_| => 3)
    let jb2 = try map_err(Json.to_json(read back), |_| => 4)
    if not bytes_eq(read jb0, read jb2) or not Eq.eq(read pl.pt, read back.pt) {
        return err(99)
    }
    return ok(0)
}

fn main() -> Int {
    match step() {
        ok(_) => { return 0 }
        err(_) => { return 0 }
    }
}
"""


def check_pillar3(td: pathlib.Path, env: dict) -> None:
    pkg = td / "p3_pkg"
    (pkg / "src").mkdir(parents=True)
    (pkg / "rain.toml").write_text(
        '[package]\nname = "p3_pkg"\nversion = "0.1.0"\n', encoding="utf-8"
    )
    (pkg / "src" / "models.rain").write_text(MODELS_RAIN, encoding="utf-8")
    main_p = pkg / "src" / "main.rain"
    main_p.write_text(PILLAR3_MAIN_RAIN, encoding="utf-8")

    tr = subprocess.run(
        [*CLI, "test", "--sanitize", str(main_p)],
        cwd=pkg,
        env=env,
        text=True,
        capture_output=True,
        timeout=180,
    )
    assert tr.returncode == 0, f"Pillar 3 pkg failed:\n{tr.stdout}\n{tr.stderr}"

    sim_p = pkg / "src" / "sim_oom.rain"
    sim_p.write_text(PILLAR3_SIM_RAIN, encoding="utf-8")
    sr = subprocess.run(
        [*CLI, "sim", "--sanitize", "--faults", "oom", "--seeds", "32", str(sim_p)],
        cwd=pkg,
        env=env,
        text=True,
        capture_output=True,
        timeout=240,
    )
    assert sr.returncode == 0, f"Pillar 3 VOPR OOM sim failed:\n{sr.stdout}\n{sr.stderr}"

    expect_reject(
        td,
        env,
        "p3_r315_clone_linear",
        "R315",
        """module NegCloneLin
derive(Clone)
linear struct Res { fd: Int }
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p3_r315_clone_unclone_field",
        "R315",
        """module NegCloneField
struct Inner { x: Int }
derive(Clone)
struct Outer { a: Inner }
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p3_r315_json_linear",
        "R315",
        """module NegJsonLin
derive(Json)
linear struct Res { fd: Int }
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p3_r315_json_bytebuf",
        "R315",
        """module NegJsonBuf
derive(Json)
struct Bad { b: ByteBuf }
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p3_r315_json_set",
        "R315",
        """module NegJsonSet
derive(Json)
struct Bad { s: Set(Int) }
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p3_r315_json_int_map",
        "R315",
        """module NegJsonMap
derive(Json)
struct Bad { m: Map(Int, Int) }
fn main() -> Int { return 0 }
""",
    )
    expect_reject(
        td,
        env,
        "p3_r315_json_fnptr",
        "R315",
        """module NegJsonFn
derive(Json)
struct Bad { f: fn(Int) -> Int }
fn main() -> Int { return 0 }
""",
    )


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="rain_pr25_phase1d_") as tmp:
        td = pathlib.Path(tmp)
        cache = pathlib.Path(os.getenv("RAIN_CACHE_DIR") or td / "cache").absolute()
        env = base_env(cache)
        check_pillar1(td, env)
        check_pillar2(td, env)
        check_pillar3(td, env)
    print(
        "PASS [pr25_phase1d_expr_fnptr_derive] expression if/match + Wuffs certs + fmt, "
        "effect/sync-safe fn pointers, derive(Clone, Json) + 32-seed VOPR OOM (ASan+UBSan+leaks)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
