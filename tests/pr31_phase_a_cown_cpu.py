import os
import pathlib
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = [sys.executable, "-B", str(REPO / "tools" / "rain.py")]

COWN_STRESS_SRC = """module PhaseACownStress

value struct Box {
    val: Int,
    ready: Bool
}

fn run_retry_handoff() -> Int with Net {
    let b0 = Box { val: 0, ready: false }
    with cown ch = b0 {
        scope {
            spawn [ch] {
                var i = 1
                while i <= 200 {
                    when (inout ch) {
                        if ch.ready {
                            retry
                        }
                        ch.val = i
                        ch.ready = true
                    }
                    i = i +% 1
                }
            }
            spawn [ch] {
                var got = 0
                while got < 200 {
                    let v = when (inout ch) {
                        if not ch.ready {
                            retry
                        }
                        ch.ready = false
                        yield ch.val
                    }
                    if v > 0 {
                        got = got +% 1
                    }
                }
            }
        }
        when (inout ch) {
            ch.val = ch.val +% 10
        }
        let iso_res = isolate {
            let lb0 = Box { val: 7, ready: false }
            with cown lch = lb0 {
                when (inout lch) {
                    lch.val = lch.val +% 1
                    let z = lch.val -% 8
                    let _q = 10 / z
                }
            }
            yield 0
        }
        let trap_caught = match iso_res {
            ok(_) => { yield 0 }
            err(_) => { yield 1 }
        }
        let final_v = when (read ch) {
            yield ch.val
        }
        return final_v +% trap_caught
    }
}

fn main() -> Int {
    var out = 0
    handle Net with Evented {
        out = run_retry_handoff()
    }
    print_int(out)
    if out != 211 {
        return 1
    }
    return 0
}
"""

COWN_OS_THREAD_SRC = """module PhaseACownOsThread

value struct Gate {
    step: Int
}

fn main() -> Int {
    let g0 = Gate { step: 0 }
    with cown g = g0 {
        scope {
            spawn [g] {
                var i = 0
                while i < 100 {
                    when (inout g) {
                        if (g.step & 1) != 0 {
                            retry
                        }
                        g.step = g.step +% 1
                    }
                    i = i +% 1
                }
            }
            spawn [g] {
                var i = 0
                while i < 100 {
                    when (inout g) {
                        if (g.step & 1) == 0 {
                            retry
                        }
                        g.step = g.step +% 1
                    }
                    i = i +% 1
                }
            }
        }
        let s = when (read g) {
            yield g.step
        }
        if s != 200 {
            return 1
        }
    }
    return 0
}
"""

CPU_SMOKE_SRC = """module PhaseACpuSmoke

fn main() -> Int {
    var acc = 0
    for i in 0 .. 1000 {
        acc = acc +% i
    }
    print_int(acc)
    if acc != 499500 {
        return 1
    }
    return 0
}
"""

WASM_COWN_SRC = """module PhaseAWasmCown

value struct Acc {
    sum: Int
}

fn main() -> Int {
    let a0 = Acc { sum: 0 }
    with cown acc = a0 {
        scope {
            spawn [acc] {
                when (inout acc) {
                    acc.sum = acc.sum +% 19
                }
            }
            spawn [acc] {
                when (inout acc) {
                    acc.sum = acc.sum +% 23
                }
            }
        }
        let res = when (read acc) {
            yield acc.sum
        }
        if res != 42 {
            return 1
        }
    }
    return 0
}
"""


def run_rain(args, env=None):
    return subprocess.run(RAIN + args, text=True, capture_output=True, env=env, timeout=120)


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="rain-pr31-phase-a-") as td:
        tmp = pathlib.Path(td)
        env = os.environ.copy()
        env["RAIN_CC"] = "clang"
        env["RAIN_CHECK_LEAKS"] = "1"

        stress_f = tmp / "cown_stress.rain"
        stress_f.write_text(COWN_STRESS_SRC)
        r = run_rain(["run", "--sanitize", str(stress_f)], env=env)
        assert r.returncode == 0, f"cown stress sanitize failed:\n{r.stdout}\n{r.stderr}"
        assert r.stdout.strip() == "211", f"unexpected output: {r.stdout}"

        r_rel = run_rain(["run", "--release", str(stress_f)], env=env)
        assert r_rel.returncode == 0, f"cown stress release failed:\n{r_rel.stdout}\n{r_rel.stderr}"
        assert r_rel.stdout.strip() == "211", f"unexpected release output: {r_rel.stdout}"

        os_f = tmp / "cown_os.rain"
        os_f.write_text(COWN_OS_THREAD_SRC)
        r_os = run_rain(["run", "--sanitize", str(os_f)], env=env)
        assert r_os.returncode == 0, f"cown os thread failed:\n{r_os.stdout}\n{r_os.stderr}"

        cpu_f = tmp / "cpu_smoke.rain"
        cpu_f.write_text(CPU_SMOKE_SRC)
        for cpu_mode in ("generic", "native"):
            out_b = tmp / f"cpu_{cpu_mode}"
            rb = run_rain(["build", "--release", "--cpu", cpu_mode, str(cpu_f), "-o", str(out_b)], env=env)
            assert rb.returncode == 0, f"--cpu {cpu_mode} build failed:\n{rb.stderr}"
            rr = subprocess.run([str(out_b)], text=True, capture_output=True, timeout=30)
            assert rr.returncode == 0 and rr.stdout.strip() == "499500", f"bad run: {rr.stdout}"

        if os.uname().machine in ("x86_64", "amd64"):
            out_v3 = tmp / "cpu_v3"
            rv3 = run_rain(["build", "--release", "--cpu=v3", str(cpu_f), "-o", str(out_v3)], env=env)
            assert rv3.returncode == 0, f"--cpu=v3 failed:\n{rv3.stderr}"
            rr = subprocess.run([str(out_v3)], text=True, capture_output=True, timeout=30)
            assert rr.returncode == 0 and rr.stdout.strip() == "499500"

        bad_cpu = run_rain(["build", "--cpu", "invalid_arch", str(cpu_f)], env=env)
        assert bad_cpu.returncode == 2, f"expected rc=2 for bad --cpu, got {bad_cpu.returncode}"

        bad_cmd = run_rain(["check", "--cpu", "native", str(cpu_f)], env=env)
        assert bad_cmd.returncode == 2, f"expected rc=2 for check --cpu, got {bad_cmd.returncode}"

        bad_wasm = run_rain(
            ["build", "--target", "wasm32-wasip1", "--cpu", "native", str(cpu_f)], env=env
        )
        assert bad_wasm.returncode == 2, f"expected rc=2 for wasm --cpu, got {bad_wasm.returncode}"

        wasm_f = tmp / "cown_wasm.rain"
        wasm_f.write_text(WASM_COWN_SRC)
        r_wasm = run_rain(["run", "--target", "wasm32-wasip1", str(wasm_f)], env=env)
        assert r_wasm.returncode == 0, f"wasm single-cown failed:\n{r_wasm.stderr}"

        print("PASS [pr31_phase_a_cown_cpu] single-cown fast path, retry handoff, isolate, --cpu, wasm32")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
