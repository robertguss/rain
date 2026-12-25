import os
import pathlib
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = [sys.executable, "-B", str(REPO / "tools" / "rain.py")]

ALLOC_TEST_SRC = """module PhaseEAllocCount

import std.Crypto
import std.Json

derive(Eq, Json)
struct SmallRec {
    id: Int,
    name: Bytes,
    ok_flag: Bool
}

test "alloc_count_tracks_heap_and_verifies_zero_alloc_paths" {
    let a0 = alloc_count()
    let sso = "short-sso-20-bytes!!"
    expect_eq(bytes_len(read sso), 20)
    expect(Crypto.ct_eq(str_slice("abc123"), str_slice("abc123")))
    let raw_json = str_slice("{\\"id\\":7,\\"name\\":\\"node-1\\",\\"ok_flag\\":true}")
    let rec = try map_err(Json.from_json(SmallRec, raw_json), |_| => 2)
    expect_eq(rec.id, 7)
    expect_eq(alloc_count(), a0)

    var buf = try buf_new(128)
    let a1 = alloc_count()
    expect(a1 > a0)
    try map_err(Json.to_json_buf(read rec, inout buf), |_| => 3)
    expect_eq(alloc_count(), a1)
    buf_free(take buf)

    let big = "this-string-exceeds-23-bytes-so-it-must-heap-allocate"
    expect(bytes_len(read big) > 23)
    expect(alloc_count() > a1)
}
"""

ALLOC_REL_SRC = """module PhaseEAllocRelease

fn run() -> Result(Int, Int) {
    let a0 = alloc_count()
    var buf = try buf_new(64)
    let a1 = alloc_count()
    buf_free(take buf)
    return ok(a1 -% a0)
}

pub fn main() -> Int {
    print_int(unwrap_or(run(), -1))
    return 0
}
"""


def run_rain(args):
    env = dict(os.environ)
    env["RAIN_CC"] = env.get("RAIN_CC", "clang")
    env["RAIN_CHECK_LEAKS"] = "1"
    return subprocess.run(RAIN + args, capture_output=True, text=True, env=env, cwd=str(REPO))


def main():
    with tempfile.TemporaryDirectory(prefix="rain_phase_e_") as td:
        p = pathlib.Path(td) / "alloc_test.rain"
        p.write_text(ALLOC_TEST_SRC, encoding="utf-8")

        r = run_rain(["test", "--sanitize", str(p)])
        assert r.returncode == 0, f"alloc_count dev test failed:\n{r.stdout}\n{r.stderr}"
        print("PASS [Phase E alloc_count dev/test zero-alloc assertions + ASan]")

        rw = run_rain(["test", "--target", "wasm32-wasip1", str(p)])
        assert rw.returncode == 0, f"alloc_count wasm32 failed:\n{rw.stdout}\n{rw.stderr}"
        print("PASS [Phase E alloc_count wasm32-wasip1 parity]")

        pr = pathlib.Path(td) / "alloc_rel.rain"
        pr.write_text(ALLOC_REL_SRC, encoding="utf-8")
        rd = run_rain(["run", str(pr)])
        assert rd.returncode == 0 and int(rd.stdout.strip()) >= 1, (
            f"expected >=1 in dev mode, got rc={rd.returncode} out={rd.stdout!r}\n{rd.stderr}"
        )
        rr = run_rain(["run", "--release", str(pr)])
        assert rr.returncode == 0 and rr.stdout.strip() == "0", (
            f"expected 0 in --release, got rc={rr.returncode} out={rr.stdout!r}\n{rr.stderr}"
        )
        print("PASS [Phase E alloc_count returns 0 in --release (zero release overhead)]")

        rc = run_rain(["test", str(REPO / "std" / "crypto.rain")])
        assert rc.returncode == 0, f"std/crypto.rain failed:\n{rc.stdout}\n{rc.stderr}"
        print("PASS [Phase E std/crypto.rain zero-alloc assertion]")
    print("ALL PHASE E ALLOC_COUNT TESTS PASSED")


if __name__ == "__main__":
    main()
