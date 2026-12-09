import json
import os
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from run_all import RAIN_CLI, run_cmd


CONCURRENT = """
module ConcurrentLog

import std.Log

fn main() -> Int {
    handle Net with IoUring {
        handle Clock with MockClock {
            handle Stdio with OsStdio {
                scope {
                    for id in 0 .. 256 {
                        spawn [id] {
                            _ = Log.emit_stdio("info", "event: \\"quoted\\"\\nline", id, 0)
                        }
                    }
                }
            }
        }
    }
    return 0
}
"""


OOM = """
module StagedPercentEncoding

import std.Url

test "an allocation failure leaves the destination untouched" {
    with var out = try buf_new(1) {
        try buf_push_byte(inout out, 33)
        match Url.percent_decode(str_slice("first%20last"), inout out) {
            ok(_) => {
                expect(false)
            }
            err(e) => {
                expect(Eq.eq(read e, read UrlError.Oom))
            }
        }
        expect_eq(buf_len(read out), 1)
        expect_eq(try buf_byte_at(read out, 0), 33)
    } close buf_free(take out)
}
"""


def main():
    command = [sys.executable, str(RAIN_CLI)]
    env = {**os.environ, "RAIN_CHECK_LEAKS": "1", "UBSAN_OPTIONS": "halt_on_error=1"}
    for module in ("url", "base64", "log"):
        tested = run_cmd(command + ["test", "--sanitize", "--json", f"std/{module}.rain"], env)
        assert tested.returncode == 0 and json.loads(tested.stdout)["passed"] > 0, tested

    with TemporaryDirectory(prefix="rain-stdlib-v07-") as scratch:
        source = Path(scratch) / "concurrent_log.rain"
        source.write_text(CONCURRENT)
        ran = run_cmd(command + ["run", "--sanitize", str(source)], env)
        assert ran.returncode == 0, ran
        events = [json.loads(line) for line in ran.stdout.splitlines()]
        assert len(events) == 256, len(events)
        assert sorted(event["req_id"] for event in events) == list(range(256))
        for event in events:
            assert event == {
                "level": "info",
                "msg": 'event: "quoted"\nline',
                "req_id": event["req_id"],
                "latency_ms": 0,
                "timestamp_ms": 1700000001000,
            }, event

        source.write_text(OOM)
        for mask in ("0x2", "0x4"):
            replay = run_cmd(command + ["sim", "--seed", "1", "--faults", "oom", "--mask", mask,
                                        "--sanitize", "--json", str(source)], env)
            assert replay.returncode == 0, replay
            assert json.loads(replay.stdout)["faults_injected"] == 1, replay.stdout

    print("PASS [v0.7 stdlib] URL, RFC 4648, JSON lines, concurrent stdout, and atomic OOM")


if __name__ == "__main__":
    main()
