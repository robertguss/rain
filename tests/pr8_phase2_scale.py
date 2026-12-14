import json
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
RAIN = ROOT / "tools" / "rain.py"
SAN_ENV = {
    "RAIN_CHECK_LEAKS": "1",
    "UBSAN_OPTIONS": "halt_on_error=1",
    "ASAN_OPTIONS": "detect_stack_use_after_return=1",
}


def run_cli(env, *args, timeout=180):
    return subprocess.run(
        [sys.executable, "-B", str(RAIN), *[str(a) for a in args]],
        cwd=ROOT,
        env=env,
        capture_output=True,
        text=True,
        timeout=timeout,
    )


def gen_locals_and_block_program():
    lines = ["module ScaleLocals", "", "fn many_locals(seed: Int) -> Int {"]
    lines.append("    var acc = seed")
    for i in range(260):
        lines.append(f"    let v{i} = {i}")
        lines.append(f"    acc +%= v{i}")
    lines.append("    let msg = \"scale_ok\"")
    lines.append("    let sl = msg[0 .. 5]")
    lines.append("    acc +%= slice_len(sl)")
    lines.append("    return acc")
    lines.append("}")
    lines.append("")
    lines.append("fn main() -> Int {")
    lines.append("    let res = many_locals(1)")
    lines.append("    if res != 33676 { return 1 }")
    lines.append("    return 0")
    lines.append("}")
    return "\n".join(lines) + "\n"


def gen_match_arms_program():
    lines = ["module ScaleMatch", "", "fn dispatch(code: Int) -> Int {"]
    lines.append("    var out = 0")
    lines.append("    match code {")
    for i in range(104):
        lines.append(f"        {i} => {{ out = {i * 3 + 1} }}")
    lines.append("        _ => { out = -1 }")
    lines.append("    }")
    lines.append("    return out")
    lines.append("}")
    lines.append("")
    lines.append("fn main() -> Int {")
    lines.append("    var s = 0")
    lines.append("    for i in 0 .. 104 {")
    lines.append("        s +%= dispatch(i)")
    lines.append("    }")
    lines.append("    if s != 16172 { return 1 }")
    lines.append("    return 0")
    lines.append("}")
    return "\n".join(lines) + "\n"


def gen_mono_and_results_program():
    lines = ["module ScaleMono", ""]
    for i in range(21):
        lines.append(f"value struct Tag{i} {{ v: Int }}")
    for i in range(10):
        lines.append(f"enum Err{i} {{ E{i}(Int) }}")
    lines.append("")
    lines.append("value struct Pair[A, B] { a: A, b: B }")
    lines.append("")
    lines.append("fn mix[A, B](a: A, b: B) -> Pair(A, B) {")
    lines.append("    return Pair { a: a, b: b }")
    lines.append("}")
    lines.append("")
    for i in range(19):
        for j in range(10):
            idx = i * 10 + j
            lines.append(f"fn res_{idx}(k: Int) -> Result(Tag{i}, Err{j}) {{")
            lines.append(f"    if k == 0 {{ return err(Err{j}.E{j}({idx})) }}")
            lines.append(f"    return ok(Tag{i} {{ v: k }})")
            lines.append("}")
    lines.append("")
    lines.append("fn main() -> Int {")
    lines.append("    var total = 0")
    for i in range(21):
        for j in range(20):
            lines.append(
                f"    let p_{i}_{j} = mix(Tag{i} {{ v: {i} }}, Tag{j} {{ v: {j} }})"
            )
            lines.append(f"    total +%= p_{i}_{j}.a.v +% p_{i}_{j}.b.v")
    for idx in range(190):
        lines.append(f"    match res_{idx}(1) {{")
        lines.append("        ok(t) => { total +%= t.v }")
        lines.append("        err(_) => { return 2 }")
        lines.append("    }")
    lines.append("    if total != 8380 { return 1 }")
    lines.append("    return 0")
    lines.append("}")
    return "\n".join(lines) + "\n"


def gen_many_decls_program():
    lines = ["module ScaleDecls", ""]
    for i in range(420):
        lines.append(f"const C{i}: Int = {i}")
    for i in range(420):
        lines.append(f"value struct S{i} {{ x: Int }}")
    for i in range(420):
        lines.append(f"fn f{i}(a: S{i}) -> Int {{ return a.x +% C{i} }}")
    lines.append("")
    lines.append("fn main() -> Int {")
    lines.append("    var acc = 0")
    for i in range(0, 420, 7):
        lines.append(f"    acc +%= f{i}(S{i} {{ x: 1 }})")
    lines.append("    if acc != 12450 { return 1 }")
    lines.append("    return 0")
    lines.append("}")
    return "\n".join(lines) + "\n"


def gen_scaling_program(fn_count):
    lines = [
        "module ScaleBench",
        "",
        "trait Score {",
        "    fn score(x: read Self) -> Int",
        "}",
        "",
        "value struct Item { val: Int }",
        "",
        "impl Score for Item {",
        "    fn score(x: read Item) -> Int {",
        "        return x.val *% 3 +% 1",
        "    }",
        "}",
        "",
        "fn apply_cb(x: Int, f: fn(Int) -> Int) -> Int {",
        "    return f(x)",
        "}",
        "",
    ]
    for i in range(fn_count):
        lines.extend([
            f"fn work_{i}[r](s: Slice(r), bias: Int) -> Int {{",
            "    let n = slice_len(s)",
            "    var acc = 0",
            "    var off = 0",
            "    while off >= 0 and off <= 1048576 {",
            "        let nxt = off + 4",
            "        if nxt > n {",
            "            break",
            "        }",
            "        let chunk = s[off .. nxt]",
            "        let b0 = chunk[0]",
            "        let it = Item { val: b0 +% bias }",
            "        let sc = Score.score(read it)",
            "        acc +%= apply_cb(sc, |v| { return v +% 1 })",
            "        off = nxt",
            "    }",
            "    return acc",
            "}",
            "",
        ])
    lines.append("fn main() -> Int {")
    lines.append("    let raw = str_slice(\"abcdefgh12345678\")")
    lines.append("    var total = 0")
    for i in range(fn_count):
        lines.append(f"    total +%= work_{i}(raw, {i})")
    lines.append("    if total == 0 { return 1 }")
    lines.append("    return 0")
    lines.append("}")
    return "\n".join(lines) + "\n"


def build_rainc(cache_dir, sanitize):
    sys.path.insert(0, str(ROOT / "tools"))
    import rain as rain_tool
    return rain_tool.ensure_rainc(cache_dir, sanitize=sanitize)


def run_scale_cases(td, env, rainc_san):
    cases = [
        ("locals_and_block", gen_locals_and_block_program()),
        ("match_arms_104", gen_match_arms_program()),
        ("mono_420_results_190", gen_mono_and_results_program()),
        ("decls_1260", gen_many_decls_program()),
    ]
    for name, src in cases:
        fp = td / f"{name}.rain"
        fp.write_text(src)
        chk = subprocess.run(
            [str(rainc_san), "check", "--json", "--forbid-comments", str(fp)],
            env=env,
            capture_output=True,
            text=True,
            timeout=120,
        )
        assert chk.returncode == 0, f"{name} check failed: {chk.stdout} {chk.stderr}"
        payload = json.loads(chk.stdout)
        assert payload.get("ok") is True, f"{name} diag: {payload}"
        run = run_cli(env, "run", "--sanitize", "--forbid-comments", fp, timeout=180)
        assert run.returncode == 0, f"{name} run failed: {run.stdout} {run.stderr}"
    print("PASS [phase2 scale caps] 260 locals, 104 match arms, 420 monos, 190 Results, 1260 decls")


def run_scaling_curve(td, env, rainc_opt, rainc_san):
    sizes = [64, 128, 256, 512]
    medians = {}
    for n in sizes:
        fp = td / f"bench_{n}.rain"
        fp.write_text(gen_scaling_program(n))
        samples = []
        for _ in range(3):
            t0 = time.perf_counter()
            res = subprocess.run(
                [str(rainc_opt), "check", "--forbid-comments", str(fp)],
                env=env,
                capture_output=True,
                text=True,
                timeout=120,
            )
            dt = time.perf_counter() - t0
            assert res.returncode == 0, f"bench_{n} failed: {res.stdout} {res.stderr}"
            samples.append(dt)
        medians[n] = statistics.median(samples)
    fp512 = td / "bench_512.rain"
    c512 = td / "bench_512.c"
    emit = subprocess.run(
        [str(rainc_san), "emit-c", "--forbid-comments", str(fp512), "-o", str(c512)],
        env=env,
        capture_output=True,
        text=True,
        timeout=120,
    )
    assert emit.returncode == 0, f"bench_512 emit-c failed: {emit.stdout} {emit.stderr}"
    ratio_8x = medians[512] / max(medians[64], 1e-6)
    summary = ", ".join(f"{n}:{medians[n]*1000:.1f}ms" for n in sizes)
    assert ratio_8x <= 20.0, f"compile scaling regression: {summary} (8x/1x={ratio_8x:.2f}x > 20.0)"
    print(f"PASS [phase2 1x->8x scaling] {summary} (t(8x)/t(1x)={ratio_8x:.2f}x <= 20.0)")


def main():
    with tempfile.TemporaryDirectory(prefix="rain-p2-scale-") as tmpd:
        td = Path(tmpd)
        cache_dir = Path(os.environ.get("RAIN_CACHE_DIR", str(td / "cache")))
        cache_dir.mkdir(parents=True, exist_ok=True)
        env = {**os.environ, **SAN_ENV, "RAIN_CACHE_DIR": str(cache_dir)}
        rainc_opt = build_rainc(cache_dir, sanitize=False)
        rainc_san = build_rainc(cache_dir, sanitize=True)
        run_scale_cases(td, env, rainc_san)
        run_scaling_curve(td, env, rainc_opt, rainc_san)


if __name__ == "__main__":
    main()
