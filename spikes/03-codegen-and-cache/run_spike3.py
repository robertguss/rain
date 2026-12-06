import pathlib
import shutil
import statistics
import subprocess
import sys
import time
from typing import Dict, List, Tuple
from gen_workloads import (
    c_core_source,
    c_worker_source,
    generate_c_workspace,
    generate_rust_workspace,
    generate_zig_workspace,
    rust_core_source,
    rust_worker_source,
    zig_core_source,
    zig_worker_source,
)
from rain_cache import GlobalBuildCache


WORK = pathlib.Path("/tmp/rain-spike3")


def dir_size_bytes(path: pathlib.Path) -> int:
    if not path.exists():
        return 0
    return sum(p.stat().st_size for p in path.rglob("*") if p.is_file())


def timed_run(cmd: List[str], cwd: pathlib.Path, env: Dict[str, str] | None = None) -> Tuple[float, str]:
    t0 = time.perf_counter()
    res = subprocess.run(cmd, cwd=cwd, env=env, text=True, capture_output=True)
    dt = (time.perf_counter() - t0) * 1000.0
    if res.returncode != 0:
        raise RuntimeError(f"command failed {cmd}: {res.stderr}\n{res.stdout}")
    return dt, (res.stdout + res.stderr).strip()


def bench_binary(bin_path: pathlib.Path, trials: int = 5) -> Tuple[float, str]:
    times: List[float] = []
    out_val = ""
    for _ in range(trials):
        dt, out = timed_run([str(bin_path)], cwd=bin_path.parent)
        times.append(dt)
        out_val = out.splitlines()[-1].strip()
    return statistics.median(times), out_val


def main() -> int:
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True, exist_ok=True)

    c_ws1 = WORK / "c_ws1"
    c_ws2 = WORK / "c_ws2"
    rs_ws1 = WORK / "rs_ws1"
    rs_ws2 = WORK / "rs_ws2"
    zig_ws1 = WORK / "zig_ws1"
    cache_dir = WORK / "rain_global_cache"
    zig_cache = WORK / "zig_global_cache"

    rounds = 4000
    c_mods1 = generate_c_workspace(c_ws1, rounds=rounds)
    c_src_bytes = dir_size_bytes(c_ws1)
    c_mods2 = generate_c_workspace(c_ws2, rounds=rounds, leaf_tweak=77)
    generate_rust_workspace(rs_ws1, rounds=rounds)
    generate_rust_workspace(rs_ws2, rounds=rounds, leaf_tweak=77)
    zig_main1 = generate_zig_workspace(zig_ws1, rounds=rounds)

    cache = GlobalBuildCache(cache_dir, max_bytes=64 * 1024 * 1024)

    print("=== 1. RAIN C17 + GLOBAL CONTENT-ADDRESSED CACHE (clang) ===")
    c_dev_cold = cache.build_c_project(c_mods1, c_ws1, opt_flag="-O0", workers=8)
    c_ws1_bloat = dir_size_bytes(c_ws1) - c_src_bytes
    assert c_ws1_bloat == 0, f"expected 0 workspace bloat, got {c_ws1_bloat}"
    c_dev_run_ms, c_dev_chk = bench_binary(c_dev_cold.bin_path)

    (c_ws1 / "mod_17.c").write_text(c_worker_source(17, tweak=1))
    c_dev_leaf = cache.build_c_project(c_mods1, c_ws1, opt_flag="-O0", workers=8)
    assert c_dev_leaf.cache_hits == 19 and c_dev_leaf.cache_misses == 1

    (c_ws1 / "core.c").write_text(c_core_source(tweak=1))
    c_dev_core = cache.build_c_project(c_mods1, c_ws1, opt_flag="-O0", workers=8)
    assert c_dev_core.cache_hits == 19 and c_dev_core.cache_misses == 1

    (c_ws1 / "mod_17.c").write_text(c_worker_source(17, tweak=0))
    (c_ws1 / "core.c").write_text(c_core_source(tweak=0))

    c_ws2_dev = cache.build_c_project(c_mods2, c_ws2, opt_flag="-O0", workers=8)
    assert c_ws2_dev.cache_hits == 19 and c_ws2_dev.cache_misses == 1

    c_rel_cold = cache.build_c_project(c_mods1, c_ws1, opt_flag="-O3", workers=8)
    c_rel_run_ms, c_rel_chk = bench_binary(c_rel_cold.bin_path)
    assert c_rel_chk == c_dev_chk

    c_lto_cold = cache.build_c_project(c_mods1, c_ws1, opt_flag="-O3", extra_flags=("-flto=thin",), workers=8)
    c_lto_run_ms, c_lto_chk = bench_binary(c_lto_cold.bin_path)
    assert c_lto_chk == c_dev_chk

    print(f"Rain C-dev cold:        {c_dev_cold.total_ms:6.1f} ms (comp={c_dev_cold.compile_ms:.1f}, link={c_dev_cold.link_ms:.1f}, hits={c_dev_cold.cache_hits}, repo_bloat={c_ws1_bloat} B)")
    print(f"Rain C-dev leaf edit:   {c_dev_leaf.total_ms:6.1f} ms (comp={c_dev_leaf.compile_ms:.1f}, link={c_dev_leaf.link_ms:.1f}, hits={c_dev_leaf.cache_hits}/20)")
    print(f"Rain C-dev core body:   {c_dev_core.total_ms:6.1f} ms (comp={c_dev_core.compile_ms:.1f}, link={c_dev_core.link_ms:.1f}, hits={c_dev_core.cache_hits}/20 via interface cutoff)")
    print(f"Rain C-dev 2nd repo:    {c_ws2_dev.total_ms:6.1f} ms (comp={c_ws2_dev.compile_ms:.1f}, link={c_ws2_dev.link_ms:.1f}, hits={c_ws2_dev.cache_hits}/20 cross-workspace dedup)")
    print(f"Rain C-rel cold (-O3):  {c_rel_cold.total_ms:6.1f} ms (bin={c_rel_cold.bin_bytes // 1024} KB)")
    print(f"Rain C-rel ThinLTO:     {c_lto_cold.total_ms:6.1f} ms (bin={c_lto_cold.bin_bytes // 1024} KB)")
    print(f"Rain runtime:           dev={c_dev_run_ms:6.2f} ms, rel_O3={c_rel_run_ms:6.2f} ms, rel_ThinLTO={c_lto_run_ms:6.2f} ms, checksum={c_lto_chk}")

    print("\n=== 2. RUST 1.98 + CARGO BASELINE ===")
    rs_src_bytes = dir_size_bytes(rs_ws1)
    rs_dev_cold_ms, _ = timed_run(["cargo", "build", "--quiet"], cwd=rs_ws1)
    rs_dev_bloat = dir_size_bytes(rs_ws1 / "target")
    rs_dev_run_ms, rs_dev_chk = bench_binary(rs_ws1 / "target" / "debug" / "rain_bench_rs")
    assert rs_dev_chk == c_rel_chk, f"Rust dev checksum {rs_dev_chk} != C {c_rel_chk}"

    (rs_ws1 / "src" / "mod_17.rs").write_text(rust_worker_source(17, tweak=1))
    rs_dev_leaf_ms, _ = timed_run(["cargo", "build", "--quiet"], cwd=rs_ws1)

    (rs_ws1 / "src" / "core.rs").write_text(rust_core_source(tweak=1))
    rs_dev_core_ms, _ = timed_run(["cargo", "build", "--quiet"], cwd=rs_ws1)

    (rs_ws1 / "src" / "mod_17.rs").write_text(rust_worker_source(17, tweak=0))
    (rs_ws1 / "src" / "core.rs").write_text(rust_core_source(tweak=0))

    rs_ws2_dev_ms, _ = timed_run(["cargo", "build", "--quiet"], cwd=rs_ws2)
    rs_two_repo_bloat = dir_size_bytes(rs_ws1 / "target") + dir_size_bytes(rs_ws2 / "target")

    rs_rel_cold_ms, _ = timed_run(["cargo", "build", "--release", "--quiet"], cwd=rs_ws1)
    rs_rel_bin = rs_ws1 / "target" / "release" / "rain_bench_rs"
    rs_rel_run_ms, rs_rel_chk = bench_binary(rs_rel_bin)
    assert rs_rel_chk == c_rel_chk, f"Rust rel checksum {rs_rel_chk} != C {c_rel_chk}"
    rs_total_ws1_bloat = dir_size_bytes(rs_ws1 / "target")

    print(f"Rust dev cold:          {rs_dev_cold_ms:6.1f} ms (target/={rs_dev_bloat / 1024 / 1024:.2f} MB, src={rs_src_bytes / 1024:.1f} KB)")
    print(f"Rust dev leaf edit:     {rs_dev_leaf_ms:6.1f} ms")
    print(f"Rust dev core body:     {rs_dev_core_ms:6.1f} ms")
    print(f"Rust dev 2nd repo:      {rs_ws2_dev_ms:6.1f} ms (combined 2-repo target/={rs_two_repo_bloat / 1024 / 1024:.2f} MB)")
    print(f"Rust rel cold:          {rs_rel_cold_ms:6.1f} ms (bin={rs_rel_bin.stat().st_size // 1024} KB, ws1 target/={rs_total_ws1_bloat / 1024 / 1024:.2f} MB)")
    print(f"Rust runtime:           dev={rs_dev_run_ms:6.2f} ms, rel={rs_rel_run_ms:6.2f} ms, checksum={rs_rel_chk}")

    print("\n=== 3. ZIG 0.17.1 BACKEND ===")
    zig_bin_dev = WORK / "zig_out_dev"
    zig_bin_rel = WORK / "zig_out_rel"
    zig_ws_src_bytes = dir_size_bytes(zig_ws1)
    zig_flags_dev = [
        "zig",
        "build-exe",
        str(zig_main1),
        "-ODebug",
        f"-femit-bin={zig_bin_dev}",
        "--global-cache-dir",
        str(zig_cache),
        "--cache-dir",
        str(WORK / "zig_local_cache"),
    ]
    zig_dev_cold_ms, _ = timed_run(zig_flags_dev, cwd=zig_ws1)
    zig_ws_bloat = dir_size_bytes(zig_ws1) - zig_ws_src_bytes
    zig_dev_run_ms, zig_dev_chk = bench_binary(zig_bin_dev)
    assert zig_dev_chk == c_rel_chk, f"Zig dev checksum {zig_dev_chk} != C {c_rel_chk}"

    (zig_ws1 / "mod_17.zig").write_text(zig_worker_source(17, tweak=1))
    zig_dev_leaf_ms, _ = timed_run(zig_flags_dev, cwd=zig_ws1)

    (zig_ws1 / "core.zig").write_text(zig_core_source(tweak=1))
    zig_dev_core_ms, _ = timed_run(zig_flags_dev, cwd=zig_ws1)

    (zig_ws1 / "mod_17.zig").write_text(zig_worker_source(17, tweak=0))
    (zig_ws1 / "core.zig").write_text(zig_core_source(tweak=0))

    zig_flags_rel = [
        "zig",
        "build-exe",
        str(zig_main1),
        "-OReleaseFast",
        f"-femit-bin={zig_bin_rel}",
        "--global-cache-dir",
        str(zig_cache),
        "--cache-dir",
        str(WORK / "zig_local_cache"),
    ]
    zig_rel_cold_ms, _ = timed_run(zig_flags_rel, cwd=zig_ws1)
    zig_rel_run_ms, zig_rel_chk = bench_binary(zig_bin_rel)
    assert zig_rel_chk == c_rel_chk, f"Zig rel checksum {zig_rel_chk} != C {c_rel_chk}"

    print(f"Zig dev cold:           {zig_dev_cold_ms:6.1f} ms (repo_bloat={zig_ws_bloat} B)")
    print(f"Zig dev leaf edit:      {zig_dev_leaf_ms:6.1f} ms")
    print(f"Zig dev core body:      {zig_dev_core_ms:6.1f} ms")
    print(f"Zig rel cold:           {zig_rel_cold_ms:6.1f} ms (bin={zig_bin_rel.stat().st_size // 1024} KB)")
    print(f"Zig runtime:            dev={zig_dev_run_ms:6.2f} ms, rel={zig_rel_run_ms:6.2f} ms, checksum={zig_rel_chk}")

    print("\n=== 4. HARD LRU DISK CAP VERIFICATION ===")
    capped_dir = WORK / "rain_capped_cache"
    cap_bytes = 256 * 1024
    capped = GlobalBuildCache(capped_dir, max_bytes=cap_bytes)
    total_evictions = 0
    for step in range(4):
        (c_ws1 / "mod_17.c").write_text(c_worker_source(17, tweak=100 + step))
        st = capped.build_c_project(c_mods1, c_ws1, opt_flag="-O0", workers=8)
        total_evictions += st.evictions
        actual_disk = dir_size_bytes(capped_dir / "objects") + dir_size_bytes(capped_dir / "bins")
        assert actual_disk <= cap_bytes, f"cache exceeded cap: {actual_disk} > {cap_bytes}"
    print(
        f"PASS LRU cap: max={cap_bytes // 1024} KB, final_disk={(dir_size_bytes(capped_dir / 'objects') + dir_size_bytes(capped_dir / 'bins')) // 1024} KB, evictions={total_evictions}"
    )
    print(f"PASS Global cache disk (2 repos, dev+rel): {(dir_size_bytes(cache_dir / 'objects') + dir_size_bytes(cache_dir / 'bins')) / 1024:.1f} KB")
    print(f"PASS Semantic parity: ALL 7 binaries produced identical checksum {c_rel_chk}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
