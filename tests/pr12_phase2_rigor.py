from concurrent.futures import ThreadPoolExecutor
import json
import os
import pathlib
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"
BENCH = REPO / "benchmarks" / "run_benchmarks.py"
CHECK_CERTS = REPO / "formal" / "check_certs.py"


def run_cmd(cmd: list[str], env: dict[str, str], timeout: int = 120) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, cwd=REPO, env=env, text=True, capture_output=True, timeout=timeout)


def check_sim_event_overflow(tmp: pathlib.Path, env: dict[str, str]) -> None:
    src = tmp / "sim_overflow.rain"
    src.write_text(
        "module SimOverflow\n"
        'test "overflow" {\n'
        "    handle Clock with OsClock {\n"
        "        var acc = 0\n"
        "        for i in 0 .. 4200 {\n"
        "            acc +%= clock_now_ms()\n"
        "        }\n"
        "        expect(acc != 0)\n"
        "    }\n"
        "}\n",
        encoding="utf-8",
    )
    res = run_cmd(
        [
            sys.executable, "-B", str(RAIN), "sim",
            "--seeds", "1", "--faults", "clock", "--rate", "10", "--shrink", "--json", str(src),
        ],
        env,
    )
    assert res.returncode == 1, (res.returncode, res.stdout, res.stderr)
    data = json.loads(res.stdout)
    assert data["ok"] is False and data["overflows"] == 1, data
    ff = data["first_failure"]
    assert ff["rc"] == 98 and ff["overflow"] is True and data["shrunk"] is None, data
    assert "RAIN_SIM_OVERFLOW" in ff["stderr"], ff


def run_mutated_sim(
    src_path: pathlib.Path,
    label: str,
    old: str,
    new: str,
    tmp: pathlib.Path,
    env: dict[str, str],
    manifest_toml: str | None = None,
    ffi_manifest: pathlib.Path | None = None,
) -> None:
    text = src_path.read_text(encoding="utf-8")
    assert text.count(old) == 1, f"{label}: expected 1 occurrence of {old!r} in {src_path}"
    mdir = tmp / f"mut_{label}"
    mdir.mkdir(parents=True, exist_ok=True)
    if manifest_toml is not None:
        (mdir / "rain.toml").write_text(manifest_toml, encoding="utf-8")
    mut = mdir / src_path.name
    mut.write_text(text.replace(old, new, 1), encoding="utf-8")
    cmd = [
        sys.executable, "-B", str(RAIN), "sim",
        "--jobs", "4", "--seeds", "20",
        "--faults", "net,files,clock,oom,sched,crash", "--rate", "10",
        "--json",
    ]
    if ffi_manifest is not None:
        cmd += ["--ffi", str(ffi_manifest)]
    cmd.append(str(mut))
    res = run_cmd(cmd, env)
    assert res.returncode != 0, f"{label}: mutation was NOT caught by VOPR!\n{res.stdout}\n{res.stderr}"
    assert res.stdout.strip(), f"{label}: build error instead of VOPR failure:\n{res.stderr}"
    data = json.loads(res.stdout)
    assert data["ok"] is False and data["failed"] >= 1, (label, data)


def check_workload_mutations(tmp: pathlib.Path, env: dict[str, str]) -> None:
    gw = REPO / "examples" / "workloads" / "http_gateway.rain"
    edge = REPO / "examples" / "workloads" / "edge_proxy.rain"
    tls_ffi = REPO / "examples" / "tls_kit" / "rain.ffi.json"
    tls_toml = (
        '[package]\nname = "edge_mut"\n'
        '[dependencies]\n'
        f'tls_kit = {{ path = "{REPO / "examples" / "tls_kit"}" }}\n'
    )
    mutations = [
        (gw, "gw_drop_served_ok", "ok_n = ok_n +% 1", "ok_n = ok_n", None, None),
        (
            gw,
            "gw_allow_traversal_200",
            'status = serve_static_file(read webdir, "../secret", inout out)',
            "status = 200",
            None,
            None,
        ),
        (
            gw,
            "gw_drop_audit_sync",
            "try file_sync_fd(read f)\n        } close file_close(take f)\n        if sim_is_active()",
            "_ = 0\n        } close file_close(take f)\n        if sim_is_active()",
            None,
            None,
        ),
        (
            edge,
            "edge_rate_bypass",
            "if stats.window_count >= limit {",
            "if stats.window_count > limit {",
            tls_toml,
            tls_ffi,
        ),
        (
            edge,
            "edge_unauth_200",
            "if not try credentials(request.headers_block, read cfg.token) {",
            "if false and not try credentials(request.headers_block, read cfg.token) {",
            tls_toml,
            tls_ffi,
        ),
        (
            edge,
            "edge_drop_fwd_stat",
            "stats.forwarded +%= 1",
            "stats.forwarded +%= 0",
            tls_toml,
            tls_ffi,
        ),
    ]
    with ThreadPoolExecutor(max_workers=3) as pool:
        futs = [
            pool.submit(run_mutated_sim, src, lbl, old, new, tmp, env, toml, ffi)
            for src, lbl, old, new, toml, ffi in mutations
        ]
        for fut in futs:
            fut.result()


def check_multimodule_certs(tmp: pathlib.Path, env: dict[str, str]) -> None:
    out_json = tmp / "gw.certs.json"
    res = run_cmd(
        [
            sys.executable, "-B", str(RAIN), "check",
            "--emit-certs", str(out_json), "examples/workloads/http_gateway.rain",
        ],
        env,
    )
    assert res.returncode == 0, (res.stdout, res.stderr)
    certs = json.loads(out_json.read_text(encoding="utf-8"))
    mods = {c.get("module") for c in certs}
    assert "HttpGateway" in mods and "Http" in mods and "Sort" in mods, mods
    v = run_cmd([sys.executable, "-B", str(CHECK_CERTS), str(out_json)], env)
    assert v.returncode == 0, (v.stdout, v.stderr)
    empty_shas = [c for c in certs if not c.get("source_sha256")]
    assert not empty_shas, f"imported certs missing source_sha256: {empty_shas[:2]}"
    check_r902_live_drop(tmp, env)


def check_r902_live_drop(tmp: pathlib.Path, env: dict[str, str]) -> None:
    harness = tmp / "test_r902.c"
    bin_path = tmp / "test_r902"
    harness.write_text(
        '#include "interval.c"\n'
        '#include <assert.h>\n'
        '#include <stdio.h>\n'
        '#include <string.h>\n'
        'int main(void) {\n'
        '    RainArena arena;\n'
        '    assert(arena_init(&arena, 1024u * 1024u));\n'
        '    DiagList dl;\n'
        '    diag_init(&dl, &arena);\n'
        '    Program prog = {0};\n'
        '    snprintf(prog.module_name, sizeof(prog.module_name), "R902Test");\n'
        '    FILE *fp = tmpfile();\n'
        '    assert(fp != NULL);\n'
        '    uint32_t cert_count = 0u, proved_count = 0u, dropped_count = 0u;\n'
        '    IChecker ic = {0};\n'
        '    ic.arena = &arena;\n'
        '    ic.prog = &prog;\n'
        '    ic.dl = &dl;\n'
        '    ic.cert_out = fp;\n'
        '    ic.cert_count = &cert_count;\n'
        '    ic.proved_count = &proved_count;\n'
        '    ic.dropped_count = &dropped_count;\n'
        '    ic.fn_name = "drop_probe";\n'
        '    IState st = {0};\n'
        '    st.var_count = 2u;\n'
        '    st.var_cap = 2u;\n'
        '    st.vars = (IVar *)arena_alloc(&arena, sizeof(IVar) * 2u);\n'
        '    st.luf_parent = (int32_t *)arena_alloc(&arena, sizeof(int32_t) * 2u);\n'
        '    st.luf_delta = (int64_t *)arena_alloc(&arena, sizeof(int64_t) * 2u);\n'
        '    snprintf(st.vars[0].name, sizeof(st.vars[0].name), "a");\n'
        '    snprintf(st.vars[1].name, sizeof(st.vars[1].name), "b");\n'
        '    st.luf_parent[0] = -1;\n'
        '    st.luf_parent[1] = -1;\n'
        '    cert_emit_arith(&ic, &st, 10u, 5u, "sub_luf", iv_const(0), iv_const(0), 0, 1);\n'
        '    assert(proved_count == 1u);\n'
        '    assert(cert_count == 0u);\n'
        '    assert(dropped_count == 1u);\n'
        '    assert(dl.count == 1u);\n'
        '    assert(strcmp(dl.items[0].code, "R902") == 0);\n'
        '    assert(dl.items[0].line == 10u);\n'
        '    assert(dl.items[0].col == 5u);\n'
        '    assert(cert_count != proved_count || dropped_count != 0u);\n'
        '    fclose(fp);\n'
        '    arena_destroy(&arena);\n'
        '    return 0;\n'
        '}\n',
        encoding="utf-8",
    )
    sys.path.insert(0, str(REPO / "tools"))
    import rain as rain_cli
    cc = os.environ.get("CC", "clang")
    c_srcs = [
        str(REPO / "src" / name)
        for name in rain_cli.SRC_NAMES
        if name.endswith(".c") and name not in ("main.c", "interval.c")
    ]
    comp = run_cmd(
        [
            cc, "-std=c17", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined",
            "-I", str(REPO / "src"),
            str(harness), *c_srcs, "-lm", "-o", str(bin_path),
        ],
        env,
    )
    assert comp.returncode == 0, (comp.stdout, comp.stderr)
    exec_r = run_cmd([str(bin_path)], env)
    assert exec_r.returncode == 0, (exec_r.stdout, exec_r.stderr)


def check_benchmarks_smoke(env: dict[str, str]) -> None:
    res = run_cmd([sys.executable, "-B", str(BENCH), "--smoke", "--json"], env)
    assert res.returncode == 0, (res.stdout, res.stderr)
    data = json.loads(res.stdout)
    assert data["mode"] == "smoke", data
    comp = {row["name"]: row for row in data["compiler"]}
    assert comp["compiler_check_fibonacci"]["max_rss_kib"] < 8192, comp
    assert comp["compiler_check_fibonacci"]["median_minflt"] < 1500, comp
    assert data["wuffs_vs_c17"]["iters"] == 2000000, data["wuffs_vs_c17"]
    assert data["wuffs_vs_c17"]["checksum"] == -1614808903755380533, data["wuffs_vs_c17"]
    rt = {row["name"]: row for row in data["runtime"]}
    assert rt["hashmap_churn"]["checksum"] == 1777780, rt
    assert "sort_by_closure" in rt, rt


def main() -> int:
    env = os.environ.copy()
    with tempfile.TemporaryDirectory(prefix="rain-phase2-") as td:
        tmp = pathlib.Path(td)
        if "RAIN_CACHE_DIR" not in env:
            env["RAIN_CACHE_DIR"] = str(tmp / "cache")
        check_sim_event_overflow(tmp, env)
        check_workload_mutations(tmp, env)
        check_multimodule_certs(tmp, env)
        check_benchmarks_smoke(env)
    print(
        "PASS [Phase 2 rigor] sim overflow fail-loud (rc=98), "
        "6/6 http_gateway+edge_proxy negative VOPR mutations caught, "
        "multi-module --emit-certs completeness, benchmarks --smoke verified"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
