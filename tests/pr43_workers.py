import contextlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from unittest.mock import patch

import run_all


def check_runner() -> None:
    with patch.dict(os.environ, GITHUB_ACTIONS="false"), patch.object(os, "cpu_count", return_value=8):
        with patch.object(os, "sched_getaffinity", return_value=set(range(8)), create=True):
            assert run_all.default_jobs() == 6
            os.environ["GITHUB_ACTIONS"] = "true"
            assert run_all.default_jobs() == 8
        with patch.object(os, "sched_getaffinity", return_value={1}, create=True):
            assert run_all.default_jobs() == 1

    class StopBeforeBuild(Exception):
        pass

    for value, args, expected in (("3", [], 3), ("2", ["--jobs", "1"], 1), ("0", [], None)):
        with (
            patch.dict(os.environ, RAIN_JOBS=value),
            patch.object(sys, "argv", ["run_all.py", *args]),
            patch.object(run_all, "prewarm_seed_cache", side_effect=StopBeforeBuild) as warm,
            contextlib.redirect_stderr(io.StringIO()),
        ):
            try:
                run_all.main()
            except SystemExit as exc:
                assert expected is None and exc.code == 2
                warm.assert_not_called()
            except StopBeforeBuild:
                assert warm.call_args.args[1] == expected
                assert int(os.environ["RAIN_TEST_INNER_JOBS"]) == min(2, expected)
            else:
                raise AssertionError("unexpected verification run")


def check_bootstrap(root: Path) -> None:
    log = root / "events"
    cc = root / "fake compiler"
    cc.write_text("""#!/bin/sh
echo "+ $$" >> "$EVENTS"
sleep 0.03
echo "- $$" >> "$EVENTS"
case " $* " in *"/src/main.c "*) exit 13 ;; esac
""")
    cc.chmod(0o700)
    out = root / "rain"
    script = run_all.REPO_ROOT / "scripts" / "bootstrap.sh"
    for jobs in ("0", "invalid", "2"):
        result = subprocess.run(
            ["sh", script, "--cc", cc, "--out", out],
            env=dict(os.environ, RAIN_JOBS=jobs, EVENTS=str(log), TMPDIR=str(root)),
            text=True, capture_output=True, timeout=30,
        )
        assert not out.exists() and not list(root.glob("rain-bootstrap-*"))
        if jobs != "2":
            assert result.returncode == 2 and "RAIN_JOBS" in result.stderr and not log.exists()
            continue
        assert result.returncode == 13, result
        active = set()
        for event in log.read_text().splitlines():
            op, pid = event.split()
            if op == "+":
                active.add(pid)
            else:
                active.remove(pid)
            assert len(active) <= 2
        assert not active


if __name__ == "__main__":
    check_runner()
    with tempfile.TemporaryDirectory(prefix="rain-worker-test-") as td:
        check_bootstrap(Path(td))
    print("PASS [workers] CPU defaults, overrides, compiler limit and failure cleanup")
