import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from run_all import RAIN_CLI, run_cmd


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
    print("PASS [v0.7 spawn] linear and owned capture transfer, leaks, and diagnostics")


if __name__ == "__main__":
    main()
