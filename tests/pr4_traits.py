import os
import pathlib
import shutil
import subprocess
import sys
import tempfile


ROOT = pathlib.Path(__file__).resolve().parents[1]
CLI = [sys.executable, str(ROOT / "tools/rain.py")]


def run(args, env, expect=0, contains=None):
    p = subprocess.run(args, env=env, capture_output=True, text=True, timeout=180)
    if p.returncode != expect or (contains and contains not in p.stdout + p.stderr):
        raise AssertionError(f"{args}: status {p.returncode}\n{p.stdout}\n{p.stderr}")


def program(directory, name, body):
    path = directory / f"{name}.rain"
    path.write_text(f"module {name}\n{body}\n")
    return path


NESTED = """
derive(Eq)
struct Box[T] { item: T }
derive(Eq)
enum Parcel[T] { Full(Box(T)) }
derive(Eq)
struct Envelope[T] { parcel: Parcel(T) }
derive(Eq)
struct Record { envelope: Envelope(Int) }
derive(Eq)
enum Entry { Saved(Record) }
fn main() -> Int {
    let a = Entry.Saved(Record { envelope: Envelope(Int) {
        parcel: Parcel.Full(Box(Int) { item: 3 }) } })
    let b = Entry.Saved(Record { envelope: Envelope(Int) {
        parcel: Parcel.Full(Box(Int) { item: 4 }) } })
    if Eq.eq(read a, read a) and not Eq.eq(read a, read b) { return 0 }
    return 1
}
"""

REGION = """
derive(Eq, Hash, Ord)
pub struct View[r] { label: Slice(r) }
fn same[r](a: read View(r), b: read View(r)) -> Bool {
    return Eq.eq(read a, read b) and Hash.hash(read a) == Hash.hash(read b)
        and Ord.cmp(read a, read b) == 0
}
fn main() -> Int {
    let a = View { label: str_slice("regions") }
    if same(read a, read a) { return 0 }
    return 1
}
"""

INFERENCE = """
trait Positive { fn positive(a: read Self) -> Bool }
impl Positive for Float64 {
    fn positive(a: read Float64) -> Bool { return a > 0.0 }
}
impl Positive for f32 {
    fn positive(a: read f32) -> Bool { return a > 0.0 }
}
value struct Sample { x: f32, y: f64 }
fn inspect(p: read UdpPacket) -> Bool {
    return Eq.eq(read p.port, read p.len) or Hash.hash(read p.port) == Hash.hash(read p.len)
}
fn main() -> Int {
    let s = Sample { x: 1.25, y: 2.5 }
    let Sample { x: first, y: second } = s
    if Positive.positive(read first) and Hash.hash(read first) == Hash.hash(f32(1.25))
        and Hash.hash(read second) == Hash.hash(2.5) { return 0 }
    return 1
}
"""

LOOP = """
fn scan[T: Hash](xs: read List(T)) -> Unit {
    for i, x in read xs { _ = Hash.hash(read x) }
}
fn main() -> Int { return 0 }
"""


LOCAL_LOOP = """
fn scan[T]() -> Result(Unit, Int) {
    with var xs = try list_new(T, 4) {
        for item in read xs { _ = Hash.hash(read item) }
    } close list_free(take xs)
    return ok(())
}
fn main() -> Int { return 0 }
"""


def check_traits(work, env):
    for name, src in [("Nested", NESTED), ("Regions", REGION), ("Inference", INFERENCE)]:
        run([*CLI, "run", "--sanitize", program(work, name, src)], env)
    imported = program(work, "Imported", """
import Regions
fn main() -> Int {
    let a = View { label: str_slice("imported") }
    if Eq.eq(read a, read a) { return 0 }
    return 1
}
""")
    run([*CLI, "run", "--sanitize", imported], env)
    bad_nested = """
struct Plain { v: Int }
derive(Eq)
struct Box[T] { item: T }
derive(Eq)
enum Outer { Full(Box(Plain)) }
fn main() -> Int { return 0 }
"""
    cases = [
        ("Bound", LOOP, None),
        ("NoBound", LOOP.replace("T: Hash", "T"), "lacks required trait bound 'Hash'"),
        ("LocalNoBound", LOCAL_LOOP, "lacks required trait bound 'Hash'"),
        ("NestedNoEq", bad_nested, "lacks 'Eq'"),
        (
            "TooMany",
            "derive(Eq, Hash, Ord, Clone, Json, Eq, Hash, Ord, Clone)\nstruct S { v: Int }",
            "at most 8 traits",
        ),
    ]
    for name, src, error in cases:
        path = program(work, name, src)
        run([*CLI, "check", "--json", "--sanitize", path], env, 1 if error else 0, error)


def check_lexers(work, env):
    bison = pathlib.Path("/opt/homebrew/opt/bison/bin/bison")
    if not bison.is_file():
        bison = shutil.which("bison") or "bison"
    tab = work / "rain.tab.c"
    grammar = work / "rain_grammar"
    run([bison, "-Werror", f"--header={work / 'rain.tab.h'}", "-o", tab,
         ROOT / "grammar/rain.y"], env)
    run(["clang", "-std=c17", "-Wall", "-Wextra", "-Werror", "-I", work,
         tab, ROOT / "grammar/lex.c", "-o", grammar], env)
    cases = [("1." + "0" * 125, True), ("1." + "0" * 126, False),
             ("1.25e2", True), ("1e999", False), ("2e+", False)]
    for literal, accept in cases:
        path = program(work, "FloatToken", f"fn f() -> Float64 {{ return {literal} }}")
        code = 0 if accept else 1
        run([grammar, path], env, code)
        run([*CLI, "check", "--sanitize", path], env, code, None if accept else "R001")


def main():
    with tempfile.TemporaryDirectory(prefix="rain-pr4-traits-", dir="/tmp") as tmp:
        work = pathlib.Path(tmp)
        env = dict(
            os.environ,
            RAIN_CACHE_DIR=os.environ.get("RAIN_CACHE_DIR", str(work / "cache")),
            UBSAN_OPTIONS="halt_on_error=1",
        )
        check_traits(work, env)
        check_lexers(work, env)
    print("PASS PR4 trait, inference, and lexer regressions")


if __name__ == "__main__":
    main()
