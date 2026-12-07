import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from run_all import RAIN_CLI, run_cmd


WORKLOAD = "examples/v07a_mn_fibers.rain"


HEADER = """module Transfer

linear struct Ticket { id: Int }

fn redeem(ticket: take Ticket) -> Int {
    let Ticket { id: number } = ticket
    return number
}
"""


def main():
    with TemporaryDirectory(prefix="rain-spawn-") as scratch:
        path = Path(scratch) / "transfer.rain"
        path.write_text(HEADER + """
fn main() -> Int {
    let first = Ticket { id: 13 }
    let payload = "abcdefghijklmnopqrstuvwxyz0123456789"
    var result = 0
    scope {
        spawn [take first, take payload, var result] {
            result = redeem(take first) +% bytes_len(read payload)
        }
    }
    print_int(result)
    return 0
}
""")
        run = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(path)],
                      {"RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1"})
        assert run.returncode == 0 and run.stdout.strip() == "49", (run.stdout, run.stderr)
        negatives = [
            ("let ticket = Ticket { id: 1 }", "_ = ticket.id", "", "R201"),
            ("let ticket = Ticket { id: 1 }", "_ = redeem(take ticket)",
             "_ = redeem(take ticket)", "R206"),
            ("let ticket = 0", "_ = ticket", "", "R604"),
            ("let bytes = \"loan\"\n let ticket = try bytes_slice(read bytes, 0, 1)",
             "_ = ticket", "", "R101"),
        ]
        for setup, child, after, code in negatives:
            path.write_text(HEADER + f"""
fn bad() -> Result(Int, Int) {{
    {setup}
    scope {{ spawn [take ticket] {{ {child} }} }}
    {after}
    return ok(0)
}}
""")
            chk = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(path)])
            assert chk.returncode != 0, chk.stdout
            assert code in {d["code"] for d in json.loads(chk.stdout)["diagnostics"]}, chk.stdout
        for statements, code in [
            ("var n = 0\n scope { for i in 0 .. 1 { spawn [var n] { n = 1 } } }", "R604"),
            ("scope { for i in 0 .. 1 { let b = \"owned\"\n spawn [b] { _ = b } } }", "R101"),
            ("var n = 0\n scope { spawn [var n] { n = 1 }\n _ = n }", "R604"),
            ("scope { while true { spawn [] { break } } }", "R605"),
            ("spawn [] { _ = 0 }", "R604"),
        ]:
            path.write_text(HEADER + f"\nfn bad() -> Unit {{\n    {statements}\n}}\n")
            chk = run_cmd([sys.executable, str(RAIN_CLI), "check", "--json", str(path)])
            assert chk.returncode != 0, chk.stdout
            assert code in {d["code"] for d in json.loads(chk.stdout)["diagnostics"]}, chk.stdout
        path.write_text(HEADER + """
fn trapped(code: Int) -> Int {
    let outcome = isolate {
        let payload = "an owned value released by fiber-local isolate cleanup"
        if bytes_len(read payload) > 0 {
            panic(code)
        }
        yield -1
    }
    return unwrap_err_or(outcome, -1)
}

fn count() -> Int {
    with cown total = 0 {
        scope {
            for index in 0 .. 210 {
                let ticket = Ticket { id: index }
                spawn [total, take ticket] {
                    let redeemed = trapped(redeem(take ticket))
                    when (total) { total +%= redeemed }
                }
            }
        }
        let result = when (total) { yield total }
        return result
    }
}

fn main() -> Int {
    handle Net with IoUring {
        print_int(count())
    }
    return 0
}
""")
        run = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", str(path)],
                      {"RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1"})
        assert run.returncode == 0 and run.stdout.strip() == "21945", (run.stdout, run.stderr)
    env = {"RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1",
           "ASAN_OPTIONS": "detect_stack_use_after_return=1"}
    run = run_cmd([sys.executable, str(RAIN_CLI), "run", "--sanitize", WORKLOAD], env)
    assert run.returncode == 0 and run.stdout.strip() == "220", (run.stdout, run.stderr)
    replay = run_cmd([sys.executable, str(RAIN_CLI), "sim", "--seeds", "50", "--jobs", "4",
                      "--rate", "15", "--sanitize", "--json", WORKLOAD], env)
    assert replay.returncode == 0, (replay.stdout, replay.stderr)
    report = json.loads(replay.stdout)
    assert report["passed"] == 50 and report["faults_injected"] > 0, report
    print(f"PASS [v0.7 spawn] ownership, 220 native TCP fibers and 50 VOPR seeds "
          f"({report['faults_injected']} faults)")


if __name__ == "__main__":
    main()
