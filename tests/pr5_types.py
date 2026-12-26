import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]
sys.dont_write_bytecode = True
sys.path.insert(0, str(ROOT / "tests"))
import _rain_test_util as rain


IDENTITY = "fn identity[T](x: T) -> T { return x }\n"
APPLY = "fn apply[A](x: A, f: fn(A) -> Int) -> Int { return f(x) }\n"
TRAIT = """
trait Evaluate { fn evaluate(f: fn(read Self) -> Int) -> Int }
impl Evaluate for Int {
    fn evaluate(f: fn(read Int) -> Int) -> Int { return f(7) }
}
"""


def cases():
    yield "local-over-global", IDENTITY + """
fn go(identity: fn(Int) -> Bool) -> Bool { return identity(1) }
""", None
    yield "callback-context", IDENTITY + """
fn go(invoke: fn(fn(Int) -> Int) -> Int) -> Int {
    return invoke(|x| { let y = identity(x)
                        return y })
}
""", None
    yield "partial-param", """
fn consume[T](f: fn(T, Int) -> Int) -> Int { return 1 }
fn go() -> Int { return consume(|x: Bool, n,| { if x { return n } return 0 }) }
""", None
    yield "partial-result", """
fn consume[T](f: fn(Int) -> T) -> Int { return 1 }
fn go() -> Int { return consume(|n| -> Bool { return n > 0 }) }
""", None
    yield "whole-callback-context", """
fn pair[T](f: T, g: T) -> Int { return 1 }
fn named(x: Int) -> Bool { return x > 0 }
fn go() -> Int { return pair(|n: Int| { return n > 1 }, named) }
""", None
    yield "missing-constraint", """
fn consume[T](f: fn(T) -> Int) -> Int { return 1 }
fn go() -> Int { return consume(|x| { return 0 }) }
""", "R303"
    yield "specialization-keys", """
fn tag[T](f: T) -> Int { return 1 }
fn plain(x: Int) -> Int { return x }
fn borrowed(x: read Int) -> Int { return x }
fn change(x: inout Int) -> Int { return x }
fn truth(x: Int) -> Bool { return x == 1 }
fn panic(x: Int) -> Int with Panic { return x + 1 }
fn nested(f: fn(read Int) -> Int) -> Int { return f(2) }
fn go() -> Int {
    return tag(plain) +% tag(borrowed) +% tag(change) +% tag(truth) +% tag(panic) +% tag(nested)
}
""", None
    yield "trait-self", TRAIT + """
fn extract(x: read Int) -> Int { return x }
fn go() -> Int { return Evaluate.evaluate(extract) }
""", None
    yield "trait-mismatch", TRAIT.replace("f: fn(read Int)", "f: fn(Int)"), "R315"
    yield "captured-bound", """
fn go[T](x: T) -> Unit {
    let cb = || -> Int { return Hash.hash(read x) }
}
""", "R315"
    yield "inferred-bound", APPLY + """
fn go[T](x: T) -> Int {
    return apply(x, |y| { return Hash.hash(read y) })
}
""", "R315"
    yield "inferred-bound-satisfied", APPLY + """
fn go[T: Hash](x: T) -> Int {
    return apply(x, |y| { return Hash.hash(read y) })
}
fn main() -> Int { return go(1) }
""", None
    yield "shadowed-bound", """
fn cb[T: Hash](x: T) -> Int { return Hash.hash(read x) }
fn go[T](x: T, cb: fn(T) -> Int) -> Int { return cb(x) }
""", None
    yield "duplicate-closure", "fn f() -> Int { let g = |x: Int, x: Int| -> Int { return x }\n return 0 }", "R002"
    yield "duplicate-fn-label", "fn f(cb: fn(x: Int, x: Int) -> Int) -> Unit {}", "R002"
    yield "duplicate-fn-param", "fn f(x: Int, x: Int) -> Unit {}", "R002"
    for mode in ("read", "inout"):
        yield f"region-{mode}", f"fn f[r](cb: fn({mode}[r] Bytes) -> Int) -> Unit {{}}", "R002"
    yield "borrowed-result", "fn f[r](cb: fn(Slice(r)) -> Result(Slice(r), Int)) -> Unit {}", "R101"
    yield "borrowed-literal", """
fn f[r](s: Slice(r)) -> Unit { let cb = || -> Slice(r) { return s } }
""", "R101"
    yield "borrowed-reference", """
fn direct[r](s: Slice(r)) -> Slice(r) { return s }
fn f() -> Unit { let cb = direct }
""", "R101"
    yield "static-result", """
fn f(cb: fn() -> Slice(static)) -> Slice(static) { return cb() }
""", None
    for name in ("Dir", "UnixListener", "UnixStream", "FileStat"):
        yield f"reserved-{name}", f"fn f[{name}](x: {name}) -> Int {{ return 0 }}", "R305"
        yield f"reserved-struct-{name}", f"struct {name} {{ n: Int }}", "R305"
        yield f"reserved-enum-{name}", f"enum {name} {{ Case }}", "R305"


def interface(checker, temp, env):
    lib = temp / "provider.rain"
    iface = temp / "provider.ri"
    consumer = temp / "consumer.rain"
    lib.write_text("""module Provider
pub fn visit(f: fn(read Int, inout Int) -> Int with Panic, x: inout Int) -> Int with Panic {
    return f(1, inout x)
}
""")
    consumer.write_text("""module Consumer
import Provider
fn client(x: inout Int) -> Int with Panic {
    return Provider.visit(|a, n| { n = a
                                  return n }, inout x)
}
""")
    for args in [("iface", lib, "-o", iface), ("check", "-I", iface, consumer)]:
        proc = subprocess.run([checker, *args], cwd=ROOT, env=env, capture_output=True,
                              text=True, timeout=90)
        if proc.returncode != 0:
            raise AssertionError((args, proc.stdout, proc.stderr))
    if "fn(read Int, inout Int) -> Int with Panic" not in iface.read_text():
        raise AssertionError(iface.read_text())
    lib.write_text("module Provider\npub fn bad[r](cb: fn() -> Slice(r)) -> Unit {}\n")
    iface.unlink()
    proc = subprocess.run([checker, "iface", "--json", lib, "-o", iface], cwd=ROOT, env=env,
                          capture_output=True, text=True, timeout=90)
    codes = [d["code"] for d in json.loads(proc.stdout)["diagnostics"]]
    if proc.returncode != 1 or "R101" not in codes or iface.exists():
        raise AssertionError((proc, codes))


def native(checker, temp, env):
    src = temp / "native.rain"
    src.write_text("module Native\n" + IDENTITY + TRAIT + """
fn fold(f: fn(Int) -> Int) -> Int { return f(7) }
fn nested(fold: fn(fn(Int) -> Int) -> Int) -> Int {
    return fold(|v| { let n = identity(v)
                      return n +% 1 })
}
fn tag[F](f: F) -> Int { return 1 }
fn a(v: read Int) -> Int { return v }
fn b(v: Int) -> Bool { return v > 0 }
fn main() -> Int {
    let out = nested(fold) +% Evaluate.evaluate(a) +% tag(a) +% tag(b)
    return out -% 17
}
""")
    c = temp / "native.c"
    exe = temp / "native"
    inc_flags, rt_arc = rain.runtime_compile_args(Path(env["RAIN_CACHE_DIR"]), sanitize=True)
    commands = [[checker, "emit-c", src, "-o", c],
                [rain.find_cc(), "-std=c17", "-fsanitize=address,undefined", "-pthread",
                 "-ffp-contract=off", *inc_flags, c, rt_arc, "-lm", "-o", exe], [exe]]
    for cmd in commands:
        proc = subprocess.run(cmd, capture_output=True, text=True, env=env, timeout=90)
        if proc.returncode != 0 or proc.stderr.strip():
            raise AssertionError((cmd, proc.returncode, proc.stdout, proc.stderr))


def main():
    with TemporaryDirectory(dir="/tmp", prefix="rain-pr5-types-") as td:
        temp = Path(td)
        cache = Path(os.environ.get("RAIN_CACHE_DIR", str(temp / "cache")))
        env = dict(os.environ, RAIN_CACHE_DIR=str(cache), UBSAN_OPTIONS="halt_on_error=1")
        checker = sys.argv[1] if len(sys.argv) == 2 else rain.ensure_rainc(cache, sanitize=True)
        src = temp / "types.rain"
        for name, body, code in cases():
            src.write_text("module Types\n" + body + "\n")
            result = subprocess.run([checker, "check", "--json", str(src)], cwd=ROOT, env=env,
                                    capture_output=True, text=True, timeout=120)
            if result.returncode != int(code is not None) or result.stderr.strip():
                raise AssertionError((name, result.returncode, result.stdout, result.stderr))
            diagnostics = json.loads(result.stdout)["diagnostics"]
            if code and code not in {d["code"] for d in diagnostics}:
                raise AssertionError((name, code, diagnostics))
            if not code and diagnostics:
                raise AssertionError((name, diagnostics))
        interface(checker, temp, env)
        native(checker, temp, env)
    print("PASS callback inference, specialization, trait, parser and region checks")


if __name__ == "__main__":
    main()
