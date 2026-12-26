import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tests"))
import _rain_test_util as rain


HARNESS = r"""
#ifdef __linux__
#define _GNU_SOURCE
#include <errno.h>
#include <sys/random.h>
static int reject_entropy;
static ssize_t checked_random(void *out, size_t len, unsigned int flags) {
    if (reject_entropy) { errno = EIO; return -1; }
    return getrandom(out, len, flags);
}
#define getrandom checked_random
#endif
#define main rain_example_main
#include "runtime.c"
#include "rain_rt_os.c"
#undef main
#include <signal.h>

static Rain_Bytes str(const char *s) {
    Rain_Bytes b;
    assert(rain_bytes_from_raw((const uint8_t *)s, (uint32_t)strlen(s), &b));
    return b;
}

static void count(RainRes_Int_Int r, int64_t n) {
    assert(r.is_ok && r.ok == n);
}

static void entropy(void) {
    g_rain_caps.entropy_h = RAIN_CAP_OS;
    (void)rain_entropy_u64();
#if defined(__linux__) && !defined(RAIN_SIM_MODE)
    reject_entropy = 1;
    Rain_ByteBuf buf = {0};
    assert(!rain_entropy_fill(&buf, 16).is_ok && buf.len == 0); rain_buf_free(buf);
    g_rain_isolate_top = 1;
    if (setjmp(g_rain_isolates[0].jb) == 0) { (void)rain_entropy_u64(); abort(); }
    assert(g_rain_isolate_top == 0 && g_rain_isolates[0].trap_code == 1);
    reject_entropy = 0;
#endif
}

static void clocks_and_input(void) {
    g_rain_caps.clock_h = RAIN_CAP_MOCK;
    rain_clock_sleep_ms(INT64_MAX);
    assert(rain_clock_wall_ms() == INT64_MAX && rain_clock_now_ms() == INT64_MAX);
#ifdef RAIN_SIM_MODE
    g_rain_caps.clock_h = RAIN_CAP_OS;
    rain_clock_sleep_ms(INT64_MAX);
    assert(rain_clock_wall_ms() == INT64_MAX && rain_clock_now_ms() == INT64_MAX);
#endif
    Rain_ByteBuf b = {0};
    Rain_Bytes lines = str("abcd\nxy\n");
    rain_stdio_mock_push_input(&lines);
    g_rain_caps.stdio_h = RAIN_CAP_OS;
#ifdef RAIN_SIM_MODE
    count(rain_stdio_read_line(&b, 8), 0);
#else
    count(rain_stdio_read_line(&b, 8), 5);
    assert(!memcmp(b.data, "real\n", 5)); b.len = 0;
    assert(freopen("output", "w", stdin));
    assert(!rain_stdio_read_line(&b, 8).is_ok && ferror(stdin));
#endif
    g_rain_caps.stdio_h = RAIN_CAP_MOCK;
    count(rain_stdio_read_line(&b, 2), 2);
    count(rain_stdio_read_line(&b, 8), 3);
    count(rain_stdio_read_line(&b, 8), 3);
    count(rain_stdio_read_line(&b, 8), 0);
    assert(b.len == 8 && !memcmp(b.data, "abcd\nxy\n", 8));
    rain_buf_free(b);
}

static void dns(void) {
    Rain_Bytes host = str("localhost"), other = str("192.0.2.19");
    g_rain_caps.net_h = RAIN_CAP_MOCK;
    RainRes_List_Bytes_Int r = rain_dns_resolve(&host);
    assert(r.is_ok && r.ok.len == 2 && rain_dir_list_contains(&r.ok, "::1", 3));
    rain_list_free_Bytes(r.ok);
    rain_sim_dns_register(&host, &other);
    r = rain_dns_resolve(&host);
    assert(r.is_ok && r.ok.len == 1 && rain_dir_list_contains(&r.ok, "192.0.2.19", 10));
    rain_list_free_Bytes(r.ok);
    g_rain_caps.net_h = RAIN_CAP_OS;
#ifndef RAIN_SIM_MODE
    r = rain_dns_resolve(&host);
    assert(r.is_ok && r.ok.len && !rain_dir_list_contains(&r.ok, "192.0.2.19", 10));
    rain_list_free_Bytes(r.ok);
#endif
    Rain_Bytes v6 = str("::1");
    r = rain_dns_resolve(&v6);
    assert(r.is_ok && rain_dir_list_contains(&r.ok, "::1", 3)); rain_list_free_Bytes(r.ok);
}

static void unix_listener(void) {
    Rain_Bytes path = str("cap.sock");
    RainRes_UnixListener_Int l = rain_unix_listen(&path);
    assert(l.is_ok && !rain_unix_listen(&path).is_ok);
    RainRes_UnixStream_Int c = rain_unix_connect(&path);
    assert(c.is_ok);
    RainRes_UnixStream_Int s = rain_unix_accept(&l.ok);
    assert(s.is_ok);
    rain_unix_close_stream(c.ok); rain_unix_close_stream(s.ok);
    rain_unix_close_listener(l.ok);
#ifndef RAIN_SIM_MODE
    struct stat st;
    assert(lstat("cap.sock", &st) == 0 && S_ISSOCK(st.st_mode));
    assert(unlink("cap.sock") == 0);
#endif
}

static void tcp_and_udp(void) {
    g_rain_caps.net_h = RAIN_CAP_OS;
    Rain_Bytes loop = str("127.0.0.1"), v6 = str("::1");
    RainRes_TcpListener_Int l = rain_tcp_listen_addr(&v6, 0);
    assert(l.is_ok);
#ifdef RAIN_SIM_MODE
    Rain_Bytes other = str("2001:db8::2"), wild = str("::");
    RainRes_TcpListener_Int same_port = rain_tcp_listen_addr(&other, l.ok.port);
    assert(same_port.is_ok && !rain_tcp_listen_addr(&wild, l.ok.port).is_ok);
    RainRes_TcpStream_Int c2 = rain_tcp_connect(&other, l.ok.port);
    assert(c2.is_ok);
    RainRes_TcpStream_Int s2 = rain_tcp_accept(&same_port.ok);
    assert(s2.is_ok);
    rain_tcp_close_stream(s2.ok); rain_tcp_close_stream(c2.ok);
    rain_tcp_close_listener(same_port.ok);
#endif
    Rain_Bytes host = v6;
#ifdef RAIN_SIM_MODE
    host = str("localhost");
#endif
    RainRes_TcpStream_Int c = rain_tcp_connect(&host, l.ok.port);
    assert(c.is_ok);
    RainRes_TcpStream_Int s = rain_tcp_accept(&l.ok);
    assert(s.is_ok);
    rain_tcp_close_stream(s.ok); rain_tcp_close_stream(c.ok);
    rain_tcp_close_listener(l.ok);
    RainRes_UdpSocket_Int u6 = rain_udp_bind_addr(&v6, 0);
    assert(u6.is_ok && rain_udp_set_timeout(&u6.ok, 1000).is_ok);
    Rain_ByteBuf ping = {0}; assert(rain_buf_grow(&ping, 1));
    ping.data[0] = 'v'; ping.len = 1;
    count(rain_udp_send_to_addr(&u6.ok, &host, u6.ok.port, &ping), 1);
    ping.len = 0; assert(rain_udp_recv_from_buf(&u6.ok, &ping, 1).is_ok);
    assert(ping.len == 1 && ping.data[0] == 'v'); rain_buf_free(ping); rain_udp_close(u6.ok);
    RainRes_UdpSocket_Int u = rain_udp_bind_addr(&loop, 0);
    assert(u.is_ok);
    Rain_UdpSocket dest = u.ok;
    Rain_Bytes ip = loop;
#ifdef RAIN_SIM_MODE
    ip = str("127.0.0.2");
    RainRes_UdpSocket_Int second = rain_udp_bind_addr(&ip, u.ok.port);
    assert(second.is_ok); dest = second.ok;
#endif
    Rain_ByteBuf data = {0}, got = {0};
    assert(rain_buf_grow(&data, 65507)); memset(data.data, 'q', 65507); data.len = 65507;
    count(rain_udp_send_to_addr(&u.ok, &ip, dest.port, &data), 65507);
#ifdef RAIN_SIM_MODE
    rain_udp_close(u.ok);
#endif
    assert(rain_udp_set_timeout(&dest, 1000).is_ok);
    RainRes_UdpPacket_Int pkt = rain_udp_recv_from_buf(&dest, &got, 65507);
    assert(pkt.is_ok && pkt.ok.len == 65507 && !memcmp(data.data, got.data, 65507));
    rain_udp_close(dest); rain_buf_free(data); rain_buf_free(got);
}

#ifdef RAIN_SIM_MODE
static void wildcard(void) {
    Rain_Bytes wild = str("::"), addr = str("2001:db8::1");
    RainRes_TcpListener_Int l = rain_tcp_listen_addr(&wild, 0);
    assert(l.is_ok && !rain_tcp_listen_addr(&addr, l.ok.port).is_ok);
    RainRes_TcpStream_Int c = rain_tcp_connect(&addr, l.ok.port);
    assert(c.is_ok);
    RainRes_TcpStream_Int s = rain_tcp_accept(&l.ok); assert(s.is_ok);
    rain_tcp_close_stream(s.ok); rain_tcp_close_stream(c.ok); rain_tcp_close_listener(l.ok);
    RainRes_UdpSocket_Int u = rain_udp_bind_addr(&wild, 0);
    assert(u.is_ok && !rain_udp_bind_addr(&addr, u.ok.port).is_ok);
    Rain_ByteBuf b = {0};
    count(rain_udp_send_to_addr(&u.ok, &addr, u.ok.port, &b), 0);
    assert(rain_udp_set_timeout(&u.ok, 100).is_ok);
    assert(rain_udp_recv_from_buf(&u.ok, &b, 8).is_ok); rain_buf_free(b); rain_udp_close(u.ok);
}
#endif

static void process_contract(const char *self) {
    Rain_Bytes cmd = str(self), child = str("child"), empty = str("");
    Rain_List_Bytes args = { .items = &child, .len = 1 };
    Rain_ByteBuf ob = {0}, eb = {0};
    g_rain_caps.process_h = RAIN_CAP_MOCK;
    rain_proc_mock_register(&cmd, 3, &child, &empty);
    count(rain_proc_run(&cmd, &args, &ob, &eb), 3);
    Rain_Bytes nul;
    assert(rain_bytes_from_raw((const uint8_t *)"a\0b", 3, &nul));
    args.items = &nul;
    assert(!rain_proc_run(&cmd, &args, &ob, &eb).is_ok);
    args.items = &child; ob.len = 0;
#ifndef RAIN_SIM_MODE
    g_rain_caps.process_h = RAIN_CAP_OS;
    int fd = open("/dev/null", O_RDONLY);
    assert(fd >= 0 && dup2(fd, 55) == 55); close(fd);
    count(rain_proc_run(&cmd, &args, &ob, &eb), 7);
    assert(ob.len == 3 && eb.len == 3);
    assert(!memcmp(ob.data, "out", 3) && !memcmp(eb.data, "err", 3));
    close(55);
    assert(signal(SIGCHLD, SIG_IGN) != SIG_ERR);
    assert(!rain_proc_run(&cmd, &args, &ob, &eb).is_ok);
#endif
    rain_drop_Bytes(&cmd); rain_buf_free(ob); rain_buf_free(eb);
}

int main(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "child")) {
        if (fcntl(55, F_GETFD) != -1 || errno != EBADF) return 8;
        return write(1, "out", 3) == 3 && write(2, "err", 3) == 3 ? 7 : 9;
    }
    if (argc == 2 && !strcmp(argv[1], "closed")) {
        close(0); close(1); close(2);
        process_contract(argv[0]); return 0;
    }
#ifdef RAIN_SIM_MODE
    tcp_and_udp(); dns(); wildcard();
#else
    dns(); tcp_and_udp();
#endif
    unix_listener(); entropy(); process_contract(argv[0]); clocks_and_input(); return 0;
}
"""


def main():
    with tempfile.TemporaryDirectory(prefix="rain-pr5-network-", dir="/tmp") as dirname:
        work = Path(dirname)
        cache = Path(os.environ.get("RAIN_CACHE_DIR", work / "cache"))
        compiler = rain.ensure_rainc(cache)
        fixture = work / "fixture.rain"
        fixture.write_text("module Fixture\nfn main() -> Int { return 0 }\n")
        subprocess.run([compiler, "emit-c", fixture, "-o", work / "runtime.c"], check=True)
        harness = work / "test.c"
        harness.write_text(HARNESS)
        env = {k: v for k, v in os.environ.items() if not k.startswith("RAIN_SIM_")}
        env.update(UBSAN_OPTIONS="halt_on_error=1", RAIN_SIM_RATE="0")
        for backend, flags in (("native", []), ("sim", ["-DRAIN_SIM_MODE"])):
            exe = work / backend
            inc_flags, rt_arc = rain.runtime_compile_args(
                cache, sanitize=True, sim=(backend == "sim")
            )
            subprocess.run([
                rain.find_cc(), "-std=c17", "-Wall", "-Wextra", "-Werror", "-Wno-unused-variable",
                "-Wno-unused-function", "-fsanitize=address,undefined", "-fno-omit-frame-pointer",
                "-ffp-contract=off", "-g", "-O1", *flags, *inc_flags, harness, rt_arc,
                "-pthread", "-lm", "-o", exe,
            ], check=True, timeout=90)
            subprocess.run([exe], input=b"real\n", cwd=work, env=env, check=True, timeout=20)
            if backend == "native":
                subprocess.run([exe, "closed"], cwd=work, env=env, check=True, timeout=20)
            print(f"{backend} network and process contracts: passed", flush=True)


if __name__ == "__main__":
    main()
