import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
from unittest.mock import patch

REPO = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools"))
import rain


def check_ffi_cache(tmp):
    rainc = rain.ensure_rainc(rain.cache_root())
    root = tmp / "audit-cache"
    (root / "toolchain").mkdir(parents=True)
    shutil.copy2(rainc, root / "toolchain" / rainc.name)
    env = dict(os.environ, RAIN_CACHE_DIR=str(root), RAIN_CACHE_MAX_BYTES="1")
    src = tmp / "main.rain"
    previous = set()
    for i, command in enumerate((
        ["audit", "--json"],
        ["audit", "--json"],
        ["build", "--target", "wasm32-wasip1"],
    )):
        src.write_text(f"module Cache\n\nfn main() -> Int {{\n    return {i}\n}}\n")
        subprocess.run(
            [sys.executable, "-B", REPO / "tools/rain.py", *command, src],
            env=env, check=True, stdout=subprocess.DEVNULL,
        )
        meta = json.loads((root / "lru.json").read_text())
        files = {str(p.relative_to(root)) for p in (root / "ifaces").glob("ffi_*.json")}
        assert len(files) == 1 and files <= meta.keys() and not files & previous, (files, meta)
        previous = files
    pinned = set()
    assert rain.scan_ffi_externs(rainc, src, root, pinned) == []
    assert pinned == previous, pinned


def check_eviction(root):
    artifacts = {
        "ifaces/ffi_" + "a" * 24 + ".json",
        "pch/rt_" + "b" * 24 + ".pch",
        "probes/cc_" + "c" * 20 + ".json",
        "thinlto/llvmcache-ABC123",
    }
    keep = {"thinlto/llvmcache-partial.tmp", "probes/cc_tmp.json", "ifaces/other.json"}
    for name in artifacts | keep:
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"1234")
    link = root / "thinlto/llvmcache-link"
    link.symlink_to(root / "ifaces/other.json")
    with patch.dict(os.environ, RAIN_CACHE_MAX_BYTES="16"):
        rain.enforce_lru(root, set())
        meta = json.loads((root / "lru.json").read_text())
        assert set(meta) == artifacts and all(v["size"] == 4 for v in meta.values()), meta
    pinned = {"pch/rt_" + "b" * 24 + ".pch"}
    with patch.dict(os.environ, RAIN_CACHE_MAX_BYTES="1"):
        rain.enforce_lru(root, pinned)
        assert set(json.loads((root / "lru.json").read_text())) == pinned
        assert all((root / name).exists() == (name in pinned) for name in artifacts)
        rain.enforce_lru(root, set())
        assert not any((root / name).exists() for name in artifacts)
        assert link.is_symlink() and all((root / name).exists() for name in keep)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="rain-cache-budget-") as td:
        check_ffi_cache(pathlib.Path(td))
        check_eviction(pathlib.Path(td) / "evict-cache")
    print("PASS [audit and WASI FFI cache pinning, eviction of auxiliary build artifacts]")
