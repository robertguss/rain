import json
import os
import pathlib
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"
RUNTIME = REPO / "runtime"


def run_cmd(cmd: list[str], env: dict[str, str], timeout: int = 120) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, cwd=REPO, env=env, text=True, capture_output=True, timeout=timeout)


def check_evented_and_rejected_iouring(tmp: pathlib.Path, env: dict[str, str]) -> None:
    bad = tmp / "bad_iouring.rain"
    bad.write_text(
        "module BadIoUring\n"
        "fn main() -> Int {\n"
        "    handle Net with IoUring {\n"
        "        return 0\n"
        "    }\n"
        "}\n",
        encoding="utf-8",
    )
    res = run_cmd([sys.executable, "-B", str(RAIN), "check", "--json", str(bad)], env)
    assert res.returncode != 0, (res.stdout, res.stderr)
    payload = json.loads(res.stdout)
    diags = [d for d in payload["diagnostics"] if d["code"] == "R501"]
    assert diags and "Evented" in diags[0]["fix_hint"], payload

    good = tmp / "good_evented_dns.rain"
    good.write_text(
        "module GoodEventedDns\n"
        "fn main() -> Int {\n"
        "    handle Net with Evented {\n"
        "        var port = 0\n"
        "        scope {\n"
        "            spawn [var port] {\n"
        "                match tcp_listen_addr(\"localhost\", 0) {\n"
        "                    ok(l0) => {\n"
        "                        with lst = l0 {\n"
        "                            port = tcp_local_port(read lst)\n"
        "                        } close tcp_close_listener(take lst)\n"
        "                    }\n"
        "                    err(_) => {}\n"
        "                }\n"
        "                match udp_bind_addr(\"localhost\", 0) {\n"
        "                    ok(u0) => {\n"
        "                        with u = u0 {\n"
        "                            let up = udp_local_port(read u)\n"
        "                            match buf_new(16) {\n"
        "                                ok(b0) => {\n"
        "                                    with var b = b0 {\n"
        "                                        _ = buf_append_bytes(inout b, \"hi\")\n"
        "                                        _ = udp_send_to_addr(read u, \"localhost\", up, read b)\n"
        "                                    } close buf_free(take b)\n"
        "                                }\n"
        "                                err(_) => {}\n"
        "                            }\n"
        "                        } close udp_close(take u)\n"
        "                    }\n"
        "                    err(_) => {}\n"
        "                }\n"
        "            }\n"
        "        }\n"
        "        if port > 0 { print_int(1) } else { print_int(0) }\n"
        "    }\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    ok_res = run_cmd([sys.executable, "-B", str(RAIN), "run", "--sanitize", str(good)], env)
    assert ok_res.returncode == 0 and ok_res.stdout.strip() == "1", (ok_res.stdout, ok_res.stderr)


def check_release_zero_alloc_atomics(tmp: pathlib.Path, env: dict[str, str]) -> None:
    src = tmp / "alloc_rel.rain"
    src.write_text(
        "module AllocRel\n"
        "fn work() -> Result(Int, Int) {\n"
        "    with var xs = try list_new(Bytes, 8) {\n"
        "        _ = try list_push(inout xs, \"this-string-exceeds-23-bytes-for-heap-allocation\")\n"
        "        return ok(list_len(read xs))\n"
        "    } close list_free(take xs)\n"
        "}\n"
        "fn main() -> Int {\n"
        "    print_int(unwrap_or(work(), 0))\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    rel_bin = tmp / "alloc_rel_bin"
    dev_bin = tmp / "alloc_dev_bin"
    r1 = run_cmd(
        [sys.executable, "-B", str(RAIN), "build", "--release", str(src), "-o", str(rel_bin)],
        env,
    )
    assert r1.returncode == 0, (r1.stdout, r1.stderr)
    r2 = run_cmd(
        [sys.executable, "-B", str(RAIN), "build", str(src), "-o", str(dev_bin)],
        env,
    )
    assert r2.returncode == 0, (r2.stdout, r2.stderr)
    rr = run_cmd([str(rel_bin)], env)
    assert rr.returncode == 0 and rr.stdout.strip() == "1", (rr.stdout, rr.stderr)
    nm_rel = run_cmd(["nm", str(rel_bin)], env)
    nm_dev = run_cmd(["nm", str(dev_bin)], env)
    assert nm_rel.returncode == 0 and nm_dev.returncode == 0
    for sym in ("rain_alloc_inc", "rain_alloc_dec", "g_rain_live_allocs"):
        assert sym not in nm_rel.stdout, f"unexpected {sym} in --release binary"
        assert sym in nm_dev.stdout, f"expected {sym} in dev binary"


def check_proc_fork_fallback_and_vma_layout(tmp: pathlib.Path, env: dict[str, str]) -> None:
    cc = os.environ.get("RAIN_CC", "clang")
    harness = tmp / "rt_probe.c"
    harness.write_text(
        '#include "rain_rt_internal.h"\n'
        "static Rain_Bytes mk_b(const char *s) {\n"
        "    Rain_Bytes b = {0};\n"
        "    if (!rain_bytes_from_raw((const uint8_t *)s, (uint32_t)strlen(s), &b)) abort();\n"
        "    return b;\n"
        "}\n"
        "int main(void) {\n"
        "    Rain_FiberStack st = {0};\n"
        "    if (!rain_fiber_stack_map(&st)) return 10;\n"
        "    long page = sysconf(_SC_PAGESIZE);\n"
        "    if (st.mapping_size != RAIN_FIBER_STACK_BYTES + (size_t)page) return 11;\n"
        "    if (st.bottom != (uint8_t *)st.mapping + (size_t)page) return 12;\n"
        "    rain_fiber_stack_unmap(&st);\n"
        "    rain_fd_timeout_set(70000, 1234LL);\n"
        "    Rain_TcpStream ts = { .fd = 70000 };\n"
        "    if (RAIN_FD_CAP_MAX != 1048576u) return 13;\n"
        "    (void)ts;\n"
        "#if defined(__linux__)\n"
        "    int leak_pipe[2];\n"
        "    if (pipe(leak_pipe) != 0) return 20;\n"
        "    if (dup2(leak_pipe[0], 42) != 42) return 20;\n"
        "    g_rain_caps.process_h = RAIN_CAP_OS;\n"
        "    Rain_Bytes cmd = mk_b(\"sh\");\n"
        "    RainRes_List_Bytes_Int lr = rain_list_new_Bytes(2);\n"
        "    if (!lr.is_ok) return 21;\n"
        "    Rain_List_Bytes args = lr.ok;\n"
        "    (void)rain_list_push_Bytes(&args, mk_b(\"-c\"));\n"
        "    (void)rain_list_push_Bytes(&args, mk_b(\"ls /proc/self/fd\"));\n"
        "    RainRes_ByteBuf_Int ob = rain_buf_new(256);\n"
        "    RainRes_ByteBuf_Int eb = rain_buf_new(256);\n"
        "    RainRes_Int_Int pr = rain_proc_run(&cmd, &args, &ob.ok, &eb.ok);\n"
        "    close(42); close(leak_pipe[0]); close(leak_pipe[1]);\n"
        "    int rc = 0;\n"
        "    if (!pr.is_ok || pr.ok != 0) rc = 22;\n"
        "    char outbuf[512];\n"
        "    size_t n = ob.ok.len < 500u ? ob.ok.len : 500u;\n"
        "    outbuf[0] = '\\n';\n"
        "    memcpy(outbuf + 1, ob.ok.data, n);\n"
        "    outbuf[n + 1] = '\\n'; outbuf[n + 2] = '\\0';\n"
        "    if (strstr(outbuf, \"\\n42\\n\") != NULL) rc = 23;\n"
        "    rain_drop_Bytes(&cmd);\n"
        "    (void)rain_list_free_Bytes(args);\n"
        "    (void)rain_buf_free(ob.ok);\n"
        "    (void)rain_buf_free(eb.ok);\n"
        "    if (rc != 0) return rc;\n"
        "#endif\n"
        "    return 0;\n"
        "}\n",
        encoding="utf-8",
    )
    exe = tmp / "rt_probe"
    rt_srcs = [str(p) for p in sorted(RUNTIME.glob("rain_rt_*.c"))]
    res = run_cmd(
        [
            cc, "-std=c17", "-O1", "-DRAIN_FORCE_PROC_FORK",
            "-fsanitize=address,undefined", "-pthread",
            "-I", str(RUNTIME), str(harness), *rt_srcs, "-o", str(exe), "-lm",
        ],
        env,
    )
    assert res.returncode == 0, (res.stdout, res.stderr)
    rr = run_cmd([str(exe)], env)
    assert rr.returncode == 0, (rr.returncode, rr.stdout, rr.stderr)
    sys_src = (RUNTIME / "rain_rt_sys.c").read_text(encoding="utf-8")
    assert "u->fd >= 4096" not in sys_src and "s->fd >= 16384" not in sys_src


def main() -> int:
    env = os.environ.copy()
    with tempfile.TemporaryDirectory(prefix="rain-phase3-rt-") as td:
        tmp = pathlib.Path(td)
        if "RAIN_CACHE_DIR" not in env:
            env["RAIN_CACHE_DIR"] = str(tmp / "cache")
        check_evented_and_rejected_iouring(tmp, env)
        check_release_zero_alloc_atomics(tmp, env)
        check_proc_fork_fallback_and_vma_layout(tmp, env)
    print(
        "PASS [Phase 3A runtime] Evented handler + IoUring rejected, "
        "0 alloc atomics in --release, Linux proc_run fork/close_range fallback, "
        "unified 1M FD ceiling & 2-VMA bottom-guard fiber stacks"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
