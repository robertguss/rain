import os
from pathlib import Path
import tempfile
from unittest.mock import patch

import _rain_test_util as rtu
import run_all


def check_seed(root: Path) -> None:
    seed = root / "seed"
    keep = ("toolchain/rainc-abc", "runtime/lib.a", "ifaces/mod.raini", "objs/mod.o",
            "pch/rt_abc.pch", "probes/cc_abc.json", "lean/abc/RainCore.olean")
    skip = ("lean/abc/RainCore.1.olean", "toolchain/.rainc.tmp", "lru.json", "bins/app")
    for name in (*keep, *skip):
        path = seed / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(name)
    linked = run_all.clone_seed_cache(seed, root / "linked")
    with patch.object(os, "link", side_effect=OSError):
        copied = run_all.clone_seed_cache(seed, root / "copied")
    for worker in (linked, copied):
        assert all((worker / name).read_text() == name for name in keep)
        assert not any((worker / name).exists() for name in skip)
    artifact = linked / keep[0]
    replacement = linked / "new"
    replacement.write_text("worker")
    replacement.replace(artifact)
    assert artifact.read_text() == "worker"
    assert (copied / keep[0]).read_text() == (seed / keep[0]).read_text() == keep[0]


def check_compile_jobs() -> None:
    with patch.dict(os.environ, RAIN_TEST_WORKER="1"), patch.object(os, "cpu_count", return_value=8):
        assert rtu.compile_jobs(21) == 1
        del os.environ["RAIN_TEST_WORKER"]
        assert rtu.compile_jobs(21) == 8
        assert rtu.compile_jobs(3) == 3


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="rain-test-seed-") as tmp:
        check_seed(Path(tmp))
    check_compile_jobs()
    print("PASS [verification] worker cache isolation, copy fallback and nested builds")
