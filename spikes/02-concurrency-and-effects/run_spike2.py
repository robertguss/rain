import hashlib
import os
import pathlib
import shutil
import subprocess
import sys
from typing import List, Tuple
from checker_conc import check_conc


ROOT = pathlib.Path(__file__).resolve().parent
TLC_SHA256 = "936a262061c914694dfd669a543be24573c45d5aa0ff20a8b96b23d01e050e88"


REJECT_CASES: List[Tuple[str, str, str]] = [
    (
        "duplicate_cown_aliasing",
        "C101",
        """
extern fn touch(a: Int, b: Int)
fn bad(a: cown Account) {
    when (a, a) {
        touch(a, a)
    }
}
""",
    ),
    (
        "when_captures_local_borrow",
        "C102",
        """
extern fn inspect(x: Int)
fn bad(a: cown Account, v: local Slice) {
    when (a) {
        inspect(v)
    }
}
""",
    ),
    (
        "when_captures_non_cown_outer",
        "C102",
        """
extern fn inspect(x: Int)
fn bad(a: cown Account, plain: Int) {
    when (a) {
        inspect(plain)
    }
}
""",
    ),
    (
        "blocking_lock_inside_when",
        "C103",
        """
fn bad(a: cown Account, m: Mutex) {
    when (a) {
        lock(m)
    }
}
""",
    ),
    (
        "unhandled_net_effect",
        "C201",
        """
extern fn net_read(fd: Int) with Net
fn pure_fn(fd: Int) {
    net_read(fd)
}
""",
    ),
    (
        "panic_inside_panic_free_fn",
        "C201",
        """
extern fn div_unchecked(a: Int) with Panic
fn safe_math(x: Int) {
    div_unchecked(x)
}
""",
    ),
    (
        "scope_sibling_data_race",
        "C301",
        """
extern fn work(x: Int)
fn bad(buf: Int) {
    scope {
        spawn [var buf] {
            work(buf)
        }
        spawn [buf] {
            work(buf)
        }
    }
}
""",
    ),
    (
        "return_local_view",
        "C302",
        """
extern fn mk_view(x: Int)
fn bad(x: Int) {
    let local v = mk_view(x)
    return v
}
""",
    ),
]


def run_tlc(jar: pathlib.Path, cfg: pathlib.Path, tla: pathlib.Path, meta: pathlib.Path, expect_exit: int, expect_text: str) -> bool:
    if meta.exists():
        shutil.rmtree(meta)
    meta.mkdir(parents=True, exist_ok=True)
    cmd = [
        "java",
        "-XX:+UseParallelGC",
        "-cp",
        str(jar),
        "tlc2.TLC",
        "-workers",
        "1",
        "-seed",
        "1",
        "-metadir",
        str(meta),
        "-config",
        str(cfg),
        str(tla),
    ]
    res = subprocess.run(cmd, text=True, capture_output=True)
    combined = res.stdout + "\n" + res.stderr
    ok = (res.returncode == expect_exit) and (expect_text in combined)
    status = "PASS" if ok else "FAIL"
    print(f"{status} [TLC] {cfg.name} (exit={res.returncode}, expected={expect_exit})")
    if not ok:
        print(combined)
    return ok


def main() -> int:
    failures = 0
    print("=== CONCURRENCY & EFFECT WORKLOADS ===")
    for path in sorted((ROOT / "workloads").glob("*.rain")):
        diags = check_conc(path.read_text())
        if diags:
            failures += 1
            print(f"FAIL {path.name}: {diags}")
        else:
            print(f"PASS {path.name}")

    print("\n=== NEGATIVE CONCURRENCY & EFFECT REJECTION TESTS ===")
    for name, expected, src in REJECT_CASES:
        diags = check_conc(src)
        codes = {d.code for d in diags}
        if expected in codes:
            print(f"PASS reject/{name} -> {expected}")
        else:
            failures += 1
            print(f"FAIL reject/{name}: expected {expected}, got {diags}")

    print("\n=== LEAN 4 FORMAL PROOF VERIFICATION ===")
    lean_path = ROOT / "lean" / "ConcurrencyEffects.lean"
    thms = [
        "RainSpike2.panic_free_never_traps",
        "RainSpike2.handler_discharges_net_effect",
        "RainSpike2.boc_always_has_unblocked_behaviour",
    ]
    lean_src = lean_path.read_text()
    script = lean_src + "\n" + "\n".join(f"#print axioms {t}" for t in thms) + "\n"
    lres = subprocess.run(["lean", "--stdin"], input=script, text=True, capture_output=True)
    if lres.returncode != 0 or "sorryAx" in lres.stdout:
        failures += 1
        print("FAIL [Lean]", lres.stdout, lres.stderr)
    else:
        print(f"PASS [Lean] {lean_path.name} ({len(lean_src.splitlines())} LOC, {len(thms)} theorems, 0 sorry)")

    print("\n=== TLA+ TLC MODEL CHECKING ===")
    jar = pathlib.Path(os.environ.get("TLA2TOOLS_JAR", "/tmp/tla2tools.jar"))
    if not jar.is_file():
        failures += 1
        print(f"FAIL [TLC] missing {jar}")
    elif hashlib.sha256(jar.read_bytes()).hexdigest() != TLC_SHA256:
        failures += 1
        print(f"FAIL [TLC] SHA-256 mismatch for {jar}")
    else:
        meta_root = pathlib.Path("/tmp/rain-tlc-verify")
        tlc_cases = [
            ("BoCScheduler.cfg", "BoCScheduler.tla", 0, "Model checking completed. No error has been found."),
            ("BoCParallelWitness.cfg", "BoCScheduler.tla", 12, "Invariant NoParallelExecution is violated."),
            ("MutexDeadlock.cfg", "MutexTransfers.tla", 11, "Error: Deadlock reached."),
            ("MutexOrdered.cfg", "MutexTransfers.tla", 0, "Model checking completed. No error has been found."),
        ]
        for cfg_name, tla_name, exp_code, exp_msg in tlc_cases:
            ok = run_tlc(
                jar,
                ROOT / "tla" / cfg_name,
                ROOT / "tla" / tla_name,
                meta_root / cfg_name.replace(".cfg", ""),
                exp_code,
                exp_msg,
            )
            if not ok:
                failures += 1

    print("\n=== NATIVE MULTI-THREADED BENCHMARK (C17 -O3, BINARY IN /tmp) ===")
    bin_path = pathlib.Path("/tmp/rain_conc_bench")
    cres = subprocess.run(
        ["clang", "-O3", "-std=c17", "-pthread", "-Wall", "-Wextra", "-Werror", str(ROOT / "bench" / "concurrency_bench.c"), "-o", str(bin_path)],
        text=True,
        capture_output=True,
    )
    if cres.returncode != 0:
        failures += 1
        print("FAIL [Bench compile]", cres.stderr)
    else:
        bres = subprocess.run([str(bin_path)], text=True, capture_output=True)
        if bres.returncode != 0:
            failures += 1
            print("FAIL [Bench run]", bres.stderr)
        else:
            print("PASS [Bench] 100% balance conservation & 0 deadlocks across all 36 runs:")
            print(bres.stdout.strip())

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
