import os
import pathlib
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = [sys.executable, "-B", str(REPO / "tools" / "rain.py")]


def run_rain(args, env_extra=None):
    env = dict(os.environ)
    env["RAIN_CC"] = env.get("RAIN_CC", "clang")
    env["RAIN_CHECK_LEAKS"] = "1"
    if env_extra:
        env.update(env_extra)
    return subprocess.run(RAIN + args, capture_output=True, text=True, env=env, cwd=str(REPO))


def make_stream_json_src():
    fields = ",\n".join(f"    f{i}: Int" for i in range(64))
    inits = ", ".join(f"f{i}: {i}" for i in range(64))
    checks = "\n".join(f"    expect_eq(back.f{i}, {i})" for i in (0, 31, 32, 62, 63))
    esc_ok = (
        '{\\"\\\\u0069d\\":9,\\"extra\\":{\\"a\\":1,\\"b\\":[true,false,null,-0.5]},'
        '\\"name\\":\\"\\\\uD83D\\\\uDE00\\",\\"score\\":2.25,\\"tags\\":[],\\"meta\\":{},'
        '\\"msg\\":\\"\\\\u0049dle\\"}'
    )
    dup_esc = (
        '{\\"\\\\u0069d\\":9,\\"id\\":10,\\"name\\":\\"a\\",\\"score\\":1.0,'
        '\\"tags\\":[],\\"meta\\":{},\\"msg\\":\\"Idle\\"}'
    )
    dup_unk = (
        '{\\"x\\":1,\\"x\\":2,\\"id\\":9,\\"name\\":\\"a\\",\\"score\\":1.0,'
        '\\"tags\\":[],\\"meta\\":{},\\"msg\\":\\"Idle\\"}'
    )
    dup_nested = (
        '{\\"extra\\":{\\"k\\":1,\\"k\\":2},\\"id\\":9,\\"name\\":\\"a\\",\\"score\\":1.0,'
        '\\"tags\\":[],\\"meta\\":{},\\"msg\\":\\"Idle\\"}'
    )
    dup_map = (
        '{\\"id\\":9,\\"name\\":\\"a\\",\\"score\\":1.0,'
        '\\"tags\\":[\\"owned_str_long_0123456789abcdef\\"],'
        '\\"meta\\":{\\"k\\":1,\\"k\\":2},\\"msg\\":\\"Idle\\"}'
    )
    trail = (
        '{\\"id\\":9,\\"name\\":\\"long_owned_string_0123456789abcdef\\",\\"score\\":1.0,'
        '\\"tags\\":[],\\"meta\\":{},\\"msg\\":\\"Idle\\"} trailing'
    )
    bad_sur = (
        '{\\"id\\":9,\\"name\\":\\"\\\\uD800\\",\\"score\\":1.0,'
        '\\"tags\\":[],\\"meta\\":{},\\"msg\\":\\"Idle\\"}'
    )
    bad_enum = (
        '{\\"id\\":9,\\"name\\":\\"a\\",\\"score\\":1.0,\\"tags\\":[],\\"meta\\":{},'
        '\\"msg\\":{\\"Pair\\":[1,\\"long_owned_payload_0123456789abcdef\\"],\\"One\\":2}}'
    )
    return f"""module PhaseBStreamJson

import std.Json

derive(Eq, Json)
struct Wide64 {{
{fields}
}}

derive(Eq, Json)
enum Msg {{
    Idle,
    One(Int),
    Pair(Int, Bytes)
}}

derive(Json)
struct Item {{
    id: Int,
    name: Bytes,
    score: Float64,
    tags: List(Bytes),
    meta: Map(Bytes, Int),
    msg: Msg
}}

fn build_item() -> Result(Item, Int) {{
    var tags = try list_new(Bytes, 4)
    try list_push(inout tags, "alpha")
    try list_push(inout tags, "line\\n\\\"q\\\"")
    var meta = try map_new(Bytes, Int, 4)
    try map_put(inout meta, "z", 9)
    try map_put(inout meta, "a", 1)
    return ok(Item {{
        id: 42,
        name: "hello\\t\\\\world",
        score: 3.5,
        tags: tags,
        meta: meta,
        msg: Msg.Pair(7, "ok")
    }})
}}

fn check_err_tag[T](r: Result(T, JsonError), want: JsonError) -> Bool {{
    match r {{
        ok(_) => {{ return false }}
        err(e) => {{ return Eq.eq(read e, read want) }}
    }}
}}

test "streaming_json_roundtrip_and_to_json_buf" {{
    let it = try build_item()
    let jb = try map_err(Json.to_json(read it), |_| => 1)
    var buf = try buf_new(32)
    try map_err(Json.to_json_buf(read it, inout buf), |_| => 2)
    let jsl = try bytes_slice(read jb, 0, bytes_len(read jb))
    let bsl = try buf_slice(read buf, 0, buf_len(read buf))
    expect(slice_eq(jsl, bsl))

    let back = try map_err(Json.from_json(Item, bsl), |_| => 3)
    let jb2 = try map_err(Json.to_json(read back), |_| => 4)
    let jsl2 = try bytes_slice(read jb2, 0, bytes_len(read jb2))
    expect(slice_eq(jsl, jsl2))
    expect_eq(back.id, 42)
    let want_msg = Msg.Pair(7, "ok")
    expect(Eq.eq(read back.msg, read want_msg))

    buf_clear(inout buf)
    try buf_append_slice(inout buf, str_slice("PREFIX:"))
    let empty_t1 = try list_new(Bytes, 1)
    let empty_m1 = try map_new(Bytes, Int, 1)
    let bad_nan = Item {{
        id: 1,
        name: "x",
        score: 0.0 / 0.0,
        tags: empty_t1,
        meta: empty_m1,
        msg: Msg.Idle
    }}
    let nan_res = Json.to_json_buf(read bad_nan, inout buf)
    expect(check_err_tag(take nan_res, JsonError.InvalidNumber))
    expect_eq(buf_len(read buf), 7)

    var bad_utf = try buf_new(4)
    try buf_push_byte(inout bad_utf, 255)
    let bad_u_sl = try buf_slice(read bad_utf, 0, 1)
    let bad_u_bytes = try bytes_from_slice(bad_u_sl)
    let empty_t2 = try list_new(Bytes, 1)
    let empty_m2 = try map_new(Bytes, Int, 1)
    let u_item = Item {{
        id: 1,
        name: bad_u_bytes,
        score: 1.0,
        tags: empty_t2,
        meta: empty_m2,
        msg: Msg.Idle
    }}
    let u_res = Json.to_json(read u_item)
    expect(check_err_tag(take u_res, JsonError.InvalidUnicode))
    buf_free(take bad_utf)
    buf_free(take buf)
}}

test "streaming_json_adversarial_keys_unicode_and_errors" {{
    let esc_ok = str_slice("{esc_ok}")
    let d_ok = try map_err(Json.from_json(Item, esc_ok), |_| => 10)
    expect_eq(d_ok.id, 9)
    expect_eq(bytes_len(read d_ok.name), 4)
    let want_idle = Msg.Idle
    expect(Eq.eq(read d_ok.msg, read want_idle))

    let dup_esc = str_slice("{dup_esc}")
    expect(check_err_tag(Json.from_json(Item, dup_esc), JsonError.InvalidSyntax))

    let dup_unk = str_slice("{dup_unk}")
    expect(check_err_tag(Json.from_json(Item, dup_unk), JsonError.InvalidSyntax))

    let dup_nested = str_slice("{dup_nested}")
    expect(check_err_tag(Json.from_json(Item, dup_nested), JsonError.InvalidSyntax))

    let dup_map = str_slice("{dup_map}")
    expect(check_err_tag(Json.from_json(Item, dup_map), JsonError.InvalidSyntax))

    let trail = str_slice("{trail}")
    expect(check_err_tag(Json.from_json(Item, trail), JsonError.InvalidSyntax))

    let bad_sur = str_slice("{bad_sur}")
    expect(check_err_tag(Json.from_json(Item, bad_sur), JsonError.InvalidUnicode))

    let bad_enum = str_slice("{bad_enum}")
    expect(check_err_tag(Json.from_json(Item, bad_enum), JsonError.InvalidType))

    var deep_buf = try buf_new(256)
    try buf_append_slice(inout deep_buf, str_slice("{{\\"extra\\":"))
    var i = 0
    while i < 70 {{
        try buf_push_byte(inout deep_buf, 91)
        i = i +% 1
    }}
    var j = 0
    while j < 70 {{
        try buf_push_byte(inout deep_buf, 93)
        j = j +% 1
    }}
    try buf_push_byte(inout deep_buf, 125)
    let dsl = try buf_slice(read deep_buf, 0, buf_len(read deep_buf))
    expect(check_err_tag(Json.from_json(Item, dsl), JsonError.DepthLimit))
    buf_free(take deep_buf)
}}

test "streaming_json_wide_64_fields" {{
    let w = Wide64 {{ {inits} }}
    let enc = try map_err(Json.to_json(read w), |_| => 20)
    let sl = try bytes_slice(read enc, 0, bytes_len(read enc))
    let back = try map_err(Json.from_json(Wide64, sl), |_| => 21)
{checks}
    let miss = str_slice("{{\\"f0\\":0}}")
    expect(check_err_tag(Json.from_json(Wide64, miss), JsonError.NotFound))
}}

fn sim_step() -> Result(Int, Int) {{
    let it = try build_item()
    var buf = try buf_new(64)
    try map_err(Json.to_json_buf(read it, inout buf), |_| => 1)
    let bsl = try buf_slice(read buf, 0, buf_len(read buf))
    let back = try map_err(Json.from_json(Item, bsl), |_| => 2)
    let jb2 = try map_err(Json.to_json(read back), |_| => 3)
    let jsl2 = try bytes_slice(read jb2, 0, bytes_len(read jb2))
    let same = slice_eq(bsl, jsl2)
    buf_free(take buf)
    if same {{
        return ok(0)
    }}
    return err(99)
}}

pub fn main() -> Int {{
    match sim_step() {{
        ok(_) => {{ return 0 }}
        err(c) => {{
            if c == 99 {{
                return 99
            }}
            return 0
        }}
    }}
}}
"""


BAD_TO_BUF_TYPE = """module BadToBufType

import std.Json

derive(Json)
struct P { x: Int }

pub fn main() -> Result(Unit, JsonError) {
    let p = P { x: 1 }
    var x = 1
    return Json.to_json_buf(read p, inout x)
}
"""

BAD_TO_BUF_IMMUT = """module BadToBufImmut

import std.Json

derive(Json)
struct P { x: Int }

pub fn main() -> Result(Int, Int) {
    let p = P { x: 1 }
    let buf = try buf_new(16)
    _ = Json.to_json_buf(read p, inout buf)
    buf_free(take buf)
    return ok(0)
}
"""


SIM_OOM_SRC = """module PhaseBSimOom

import std.Json

derive(Eq, Json)
enum Msg {
    Idle,
    Pair(Int, Bytes)
}

derive(Json)
struct Item {
    id: Int,
    name: Bytes,
    score: Float64,
    tags: List(Bytes),
    meta: Map(Bytes, Int),
    msg: Msg
}

fn sim_step() -> Result(Int, Int) {
    var tags = try list_new(Bytes, 2)
    try list_push(inout tags, "heap-tag-0123456789abcdef0123456789")
    try list_push(inout tags, "line\\n\\\"quoted-heap-0123456789abcdef\\\"")
    var meta = try map_new(Bytes, Int, 4)
    try map_put(inout meta, "key-b-heap-0123456789abcdef012345", 9)
    try map_put(inout meta, "key-a-heap-0123456789abcdef012345", 1)
    let it = Item {
        id: 42,
        name: "hello\\t\\\\world-heap-0123456789abcdef",
        score: 3.5,
        tags: tags,
        meta: meta,
        msg: Msg.Pair(7, "payload-heap-0123456789abcdef012345")
    }
    var buf = try buf_new(32)
    try map_err(Json.to_json_buf(read it, inout buf), |_| => 1)
    let bsl = try buf_slice(read buf, 0, buf_len(read buf))
    let back = try map_err(Json.from_json(Item, bsl), |_| => 2)
    let jb2 = try map_err(Json.to_json(read back), |_| => 3)
    let jsl2 = try bytes_slice(read jb2, 0, bytes_len(read jb2))
    let same = slice_eq(bsl, jsl2)
    buf_free(take buf)
    if same {
        return ok(0)
    }
    return err(99)
}

pub fn main() -> Int {
    match sim_step() {
        ok(_) => { return 0 }
        err(c) => {
            if c == 99 {
                return 99
            }
            return 0
        }
    }
}
"""


def main():
    with tempfile.TemporaryDirectory(prefix="rain_phase_b_") as td:
        p = pathlib.Path(td) / "stream_json.rain"
        p.write_text(make_stream_json_src(), encoding="utf-8")

        r = run_rain(["test", "--sanitize", str(p)])
        assert r.returncode == 0, f"streaming json test failed:\n{r.stdout}\n{r.stderr}"
        print("PASS [Phase B streaming Json tests + ASan + leak check]")

        ps = pathlib.Path(td) / "sim_oom.rain"
        ps.write_text(SIM_OOM_SRC, encoding="utf-8")
        rs = run_rain(["sim", "--sanitize", "--faults", "oom", "--seeds", "25", str(ps)])
        assert rs.returncode == 0, f"streaming json VOPR OOM failed:\n{rs.stdout}\n{rs.stderr}"
        print("PASS [Phase B streaming Json VOPR OOM rollback 25 seeds]")

        rw = run_rain(["test", "--target", "wasm32-wasip1", str(p)])
        assert rw.returncode == 0, f"streaming json wasm32 failed:\n{rw.stdout}\n{rw.stderr}"
        print("PASS [Phase B streaming Json wasm32-wasip1 parity]")

        b1 = pathlib.Path(td) / "bad_type.rain"
        b1.write_text(BAD_TO_BUF_TYPE, encoding="utf-8")
        r1 = run_rain(["check", str(b1)])
        assert r1.returncode != 0 and "R303" in (r1.stdout + r1.stderr), (
            f"expected R303:\n{r1.stdout}\n{r1.stderr}"
        )

        b2 = pathlib.Path(td) / "bad_immut.rain"
        b2.write_text(BAD_TO_BUF_IMMUT, encoding="utf-8")
        r2 = run_rain(["check", str(b2)])
        assert r2.returncode != 0 and "R302" in (r2.stdout + r2.stderr), (
            f"expected R302:\n{r2.stdout}\n{r2.stderr}"
        )
        print("PASS [Phase B Json.to_json_buf negative static checks]")
    print("ALL PHASE B STREAMING JSON TESTS PASSED")


if __name__ == "__main__":
    main()
