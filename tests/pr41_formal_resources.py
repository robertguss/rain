import contextlib
import io
import json
import pathlib
import subprocess
import sys
from unittest.mock import patch

sys.dont_write_bytecode = True
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "formal"))
import kernel_check
from tla import check_tla


def test_lean_preflight() -> None:
    source = kernel_check.CORE_FILE.read_text()
    baseline = json.loads(kernel_check.BASELINE_FILE.read_text())
    with patch.object(kernel_check, "query_lean_kernel") as lean:
        for extra in ("#eval IO.Process.exit 0", "namespace Decoy"):
            assert kernel_check.audit_source(source + "\n" + extra, baseline)
        lean.assert_not_called()
        lean.return_value = (1, {}, {}, "test failure")
        errors = kernel_check.audit_source(source, baseline)
        lean.assert_called_once()
        assert any("test failure" in e for e in errors)


def test_ablation_oom() -> None:
    def fail_java(cmd, **kwargs):
        assert "-Xmx256m" in cmd[:cmd.index("tlc2.TLC")], cmd
        return subprocess.CompletedProcess(cmd, 1, "", "java.lang.OutOfMemoryError\n")

    errors = io.StringIO()
    with (
        patch.object(check_tla, "resolve_jar", return_value=pathlib.Path(__file__)),
        patch.object(check_tla, "check_model", return_value=0),
        patch.object(subprocess, "run", side_effect=fail_java),
        contextlib.redirect_stderr(errors),
    ):
        rc = check_tla.main()
    assert rc != 0, errors.getvalue()
    assert errors.getvalue().count("java.lang.OutOfMemoryError") == 4, errors.getvalue()


if __name__ == "__main__":
    test_lean_preflight()
    test_ablation_oom()
    print("PASS [TLA+ TLC] all four ablations reject JVM memory failures")
