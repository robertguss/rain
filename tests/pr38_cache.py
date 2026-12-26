import json
import os
import pathlib
import subprocess
import sys
import tempfile

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN_BIN = REPO / "bin" / "rain"


def check_ffi_cache(tmp):
    root = tmp / "audit-cache"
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
            [str(RAIN_BIN), *command, str(src)],
            env=env, check=True, stdout=subprocess.DEVNULL,
        )
        meta = json.loads((root / "lru.json").read_text())
        files = {str(p.relative_to(root)) for p in (root / "ifaces").glob("ffi_*.json")}
        assert len(files) == 1 and files <= meta.keys() and not files & previous, (files, meta)
        previous = files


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
    probe = root.parent / "evict_probe.rain"
    probe.write_text("module Evict\n\nfn main() -> Int {\n    return 0\n}\n")
    env = dict(os.environ, RAIN_CACHE_DIR=str(root), RAIN_CACHE_MAX_BYTES="1")
    subprocess.run(
        [str(RAIN_BIN), "audit", "--json", str(probe)],
        env=env, check=True, stdout=subprocess.DEVNULL,
    )
    assert not any((root / name).exists() for name in artifacts)
    assert link.is_symlink() and all((root / name).exists() for name in keep)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="rain-cache-budget-") as td:
        check_ffi_cache(pathlib.Path(td))
        check_eviction(pathlib.Path(td) / "evict-cache")
    print("PASS [audit and WASI FFI cache pinning, eviction of auxiliary build artifacts]")
