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
#include <sys/epoll.h>
#endif
#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <unistd.h>

static int fail_alloc, partial_fd = -1, write_steps;
static void *checked_malloc(size_t n) {
    if (fail_alloc) { fail_alloc = 0; return NULL; }
    return malloc(n);
}
static ssize_t checked_write(int fd, const void *data, size_t n) {
    if (fd != partial_fd) return write(fd, data, n);
    if (write_steps++ == 0 && n >= 3) return write(fd, data, 3);
    errno = ENOSPC; return -1;
}
#ifdef __linux__
static int check_wait;
static int checked_wait(int ep, struct epoll_event *ev, int count, int ms) {
    if (!check_wait) return epoll_wait(ep, ev, count, ms);
    assert(ms == check_wait); check_wait = 0; return 0;
}
#define epoll_wait checked_wait
#endif
#define malloc checked_malloc
#define write checked_write
#define main rain_example_main
#include "runtime.c"
#include "rain_rt_sim.c"
#include "rain_rt_sys.c"
#undef main
#undef write
#undef malloc

static Rain_File open_file(const Rain_Bytes *path, int mode) {
    RainRes_File_Int f = rain_file_open(path, mode);
    assert(f.is_ok); return f.ok;
}
static void bytes_equal(RainRes_Bytes_Int r, const uint8_t *p, uint32_t n) {
    assert(r.is_ok && rain_bytes_raw_len(&r.ok) == n);
    assert(!memcmp(rain_bytes_ptr(&r.ok), p, n)); rain_drop_Bytes(&r.ok);
}
#define count_is(expr, n) check_count((expr), (n), #expr, __LINE__)
static void check_count(RainRes_Int_Int r, int64_t n, const char *expr, int line) {
    if (r.is_ok && r.ok == n) return;
    fprintf(stderr, "line %d: %s: %s(%lld), expected ok(%lld), errno %d\n", line,
            expr, r.is_ok ? "ok" : "err", (long long)(r.is_ok ? r.ok : r.err),
            (long long)n, errno);
    abort();
}
static void decimals(void) {
    uint8_t d[2048]; memset(d, '0', sizeof(d)); d[0] = '1'; d[1] = '.';
    Rain_Slice s = { .ptr = d, .len = sizeof(d) };
    RainRes_Float64_Int r = rain_slice_parse_float(s);
    assert(r.is_ok && r.ok == 1.0);
    d[sizeof(d)-1] = 'e'; assert(!rain_slice_parse_float(s).is_ok);
    memset(d, '9', sizeof(d)); assert(!rain_slice_parse_float(s).is_ok);
}
static void paths(int backend) {
    g_rain_caps.files_h = backend;
    uint8_t data[1025]; memset(data, 'q', sizeof(data));
    Rain_Bytes prefix, long_path;
    assert(rain_bytes_from_raw(data, 1024, &prefix));
    assert(rain_bytes_from_raw(data, 1025, &long_path));
    Rain_Bytes name = rain_bytes_lit("original", 8), empty = {0};
    Rain_ByteBuf b = {.data = data, .len = 1, .cap = sizeof(data)};
    count_is(rain_file_write(&name, &name), 8);
    assert(!rain_file_write(&long_path, &name).is_ok);
    assert(!rain_file_write_buf(&long_path, &b).is_ok);
    assert(!rain_file_append_buf(&long_path, &b).is_ok);
    assert(!rain_file_rename(&name, &long_path).is_ok);
    assert(!rain_file_write(&empty, &name).is_ok);
    Rain_Bytes nul = rain_bytes_lit("a\0b", 3);
    assert(!rain_file_write(&nul, &name).is_ok);
    assert(!rain_file_open(&long_path, 1).is_ok);
    assert(!rain_file_exists(&prefix)); assert(rain_file_remove(&name).is_ok);
    rain_drop_Bytes(&prefix); rain_drop_Bytes(&long_path);
}
static void *mock_values(void *arg) {
    (void)arg;
    g_rain_caps.env_h = RAIN_CAP_MOCK; g_rain_caps.files_h = RAIN_CAP_MOCK;
    uint8_t data[2050]; memset(data, 'x', sizeof(data));
    Rain_Bytes key, other, value;
    assert(rain_bytes_from_raw(data, 1025, &key));
    data[1024] = 'y'; assert(rain_bytes_from_raw(data, 1025, &other));
    assert(rain_bytes_from_raw(data, 2050, &value));
    rain_env_mock_set(&key, &key); rain_env_mock_set(&other, &other);
    rain_env_mock_set(&key, &value);
    bytes_equal(rain_env_get(&key), data, 2050);
    bytes_equal(rain_env_get(&other), data, 1025);
    Rain_Bytes name = rain_bytes_lit("mock", 4);
    count_is(rain_file_write(&name, &other), 1025);
    Rain_ByteBuf b = {.data = data + 1025, .len = 1025, .cap = 1025};
    count_is(rain_file_append_buf(&name, &b), 1025);
    bytes_equal(rain_file_read(&name), data, 2050);
    rain_drop_Bytes(&key); rain_drop_Bytes(&other); rain_drop_Bytes(&value); return NULL;
}
static void stream_files(void) {
    g_rain_caps.files_h = RAIN_CAP_OS;
    Rain_Bytes a = rain_bytes_lit("file", 4), b = rain_bytes_lit("second", 6);
    Rain_File old = open_file(&a, 3);
    Rain_ByteBuf chunk = {.data = (uint8_t *)"first", .len = 5, .cap = 5}, empty = {0};
    count_is(rain_file_write_chunk(&old, &chunk), 5);
    Rain_File reader = open_file(&a, 0);
    assert(rain_file_remove(&a).is_ok); assert(!rain_file_exists(&a));
    Rain_File fresh = open_file(&a, 3); count_is(rain_file_size(&fresh), 0);
    Rain_ByteBuf got = {0};
    count_is(rain_file_read_chunk(&reader, &got, 32), 5); assert(!memcmp(got.data, "first", 5));
    rain_file_close(reader);
    count_is(rain_file_seek(&old, 40), 40); count_is(rain_file_write_chunk(&old, &empty), 0);
    count_is(rain_file_size(&old), 5); rain_file_close(old);
    RainRes_ByteBuf_Int full = rain_buf_new(64); assert(full.is_ok);
    full.ok.len = RAIN_BYTES_MAX; full.ok.cap = RAIN_BYTES_MAX;
    count_is(rain_file_read_chunk(&fresh, &full.ok, 99), 0);
    count_is(rain_file_write_chunk(&fresh, &chunk), 5);
    count_is(rain_file_seek(&fresh, 0), 0);
    assert(!rain_file_read_chunk(&fresh, &full.ok, 99).is_ok);
    full.ok.len = 0; full.ok.cap = 64;
    count_is(rain_file_read_chunk(&fresh, &full.ok, 99), 5);
    assert(!memcmp(full.ok.data, "first", 5));
    rain_buf_free(full.ok);
    Rain_File dst = open_file(&b, 3); count_is(rain_file_write_chunk(&dst, &chunk), 5);
    assert(rain_file_rename(&a, &b).is_ok);
    count_is(rain_file_write_chunk(&dst, &chunk), 5); count_is(rain_file_size(&dst), 10);
    count_is(rain_file_size(&fresh), 5);
    rain_file_close(fresh); rain_file_close(dst); rain_buf_free(got);
    assert(rain_file_remove(&b).is_ok);
}
static void descriptor_progress(void) {
    Rain_Bytes a = rain_bytes_lit("dur", 3), b = rain_bytes_lit("new", 3);
    count_is(rain_file_write(&a, &a), 3);
#ifdef RAIN_SIM_MODE
    Rain_File handles[32];
    for (int i = 0; i < 32; i++) handles[i] = open_file(&a, 0);
    assert(rain_file_open(&a, 1).err == 2); assert(rain_file_open(&b, 3).err == 2);
    bytes_equal(rain_file_read(&a), (const uint8_t *)"dur", 3); assert(!rain_file_exists(&b));
    for (int i = 0; i < 32; i++) rain_file_close(handles[i]);
    Rain_File saved = open_file(&a, 3), unsaved = open_file(&b, 3);
    assert(rain_file_sync_fd(&saved).is_ok); rain_sim_crash_recover();
    Rain_File live = open_file(&a, 3), other = open_file(&b, 3);
    assert(!rain_file_size(&saved).is_ok); assert(!rain_file_size(&unsaved).is_ok);
    rain_file_close(saved); rain_file_close(unsaved);
    count_is(rain_file_size(&live), 3); count_is(rain_file_size(&other), 0);
    rain_file_close(live); rain_file_close(other); assert(rain_file_remove(&b).is_ok);
#else
    Rain_File f = open_file(&a, 1);
    Rain_ByteBuf bfr = {.data = (uint8_t *)"prefix", .len = 6, .cap = 6};
    partial_fd = f.fd; count_is(rain_file_write_chunk(&f, &bfr), 3);
    assert(rain_file_write_chunk(&f, &bfr).err == 2); partial_fd = -1;
    bfr.data += 3; bfr.len = 3; count_is(rain_file_write_chunk(&f, &bfr), 3);
    rain_file_close(f); bytes_equal(rain_file_read(&a), (const uint8_t *)"prefix", 6);
#endif
    assert(rain_file_remove(&a).is_ok);
}
static void packets(void) {
    RainRes_UdpSocket_Int rx = rain_udp_bind(0), tx = rain_udp_bind(0);
    assert(rx.is_ok && tx.is_ok); assert(!rain_udp_bind(rx.ok.port).is_ok);
    assert(!rain_udp_set_timeout(&rx.ok, 3600001).is_ok);
    assert(rain_udp_set_timeout(&rx.ok, 900000).is_ok);
#if defined(__linux__) && !defined(RAIN_SIM_MODE)
    if (g_rain_caps.net_h == RAIN_CAP_EVENT) {
        check_wait = 900000;
        Rain_ByteBuf tmp = {0}; assert(rain_udp_recv_from_buf(&rx.ok, &tmp, 1).err == 12);
        assert(check_wait == 0); rain_buf_free(tmp);
    }
#endif
    assert(rain_udp_set_timeout(&rx.ok, 2000).is_ok);
    uint8_t data[65508]; memset(data, 42, sizeof(data));
    Rain_ByteBuf b = {.data = data, .len = sizeof(data), .cap = sizeof(data)};
    assert(!rain_udp_send_to(&tx.ok, rx.ok.port, &b).is_ok);
    b.len--; count_is(rain_udp_send_to(&tx.ok, rx.ok.port, &b), b.len);
    RainRes_ByteBuf_Int recv = rain_buf_new(65536); assert(recv.is_ok);
    recv.ok.len = RAIN_BYTES_MAX; recv.ok.cap = RAIN_BYTES_MAX;
    assert(rain_udp_recv_from_buf(&rx.ok, &recv.ok, b.len).err == 2);
    recv.ok.len = 0; recv.ok.cap = 65536;
    RainRes_UdpPacket_Int pkt = rain_udp_recv_from_buf(&rx.ok, &recv.ok, b.len);
    assert(pkt.is_ok && pkt.ok.len == b.len && pkt.ok.port == tx.ok.port);
    assert(!memcmp(recv.ok.data, data, b.len)); rain_buf_free(recv.ok);
    rain_udp_close(rx.ok); rain_udp_close(tx.ok);
}
static void streams(void) {
    RainRes_TcpListener_Int l = rain_tcp_listen(0); assert(l.is_ok);
    RainRes_TcpStream_Int tx = rain_tcp_connect_local(l.ok.port); assert(tx.is_ok);
    RainRes_TcpStream_Int rx = rain_tcp_accept(&l.ok); assert(rx.is_ok);
    assert(rain_tcp_set_timeout(&rx.ok, 1000).is_ok);
    uint8_t data[512]; memset(data, 'b', sizeof(data));
    Rain_ByteBuf b = {.data = data, .len = sizeof(data), .cap = sizeof(data)};
    count_is(rain_tcp_send_buf(&tx.ok, &b), 512);
    fail_alloc = 1; assert(rain_tcp_recv(&rx.ok).err == 2); assert(!fail_alloc);
    uint32_t got = 0;
    while (got < 512) {
        RainRes_Bytes_Int chunk = rain_tcp_recv(&rx.ok); assert(chunk.is_ok);
        uint32_t n = rain_bytes_raw_len(&chunk.ok); assert(n && n <= 512 - got);
        bytes_equal(chunk, data + got, n); got += n;
    }
    rain_tcp_close_stream(tx.ok); rain_tcp_close_stream(rx.ok); rain_tcp_close_listener(l.ok);
    uint32_t len = 1024u * 1024u;
    Rain_Bytes in = {0}; assert(rain_bytes_reserve(&in, len));
    for (uint32_t i = 0; i < len; i++) in.u.heap.ptr[i] = (uint8_t)(i * 7u);
    in.u.heap.len = len; in.u.heap.ptr[len] = 0;
    bytes_equal(rain_net_loopback_roundtrip(&in), rain_bytes_ptr(&in), len);
    bytes_equal(rain_tcp_echo_roundtrip(&in), rain_bytes_ptr(&in), len);
    rain_drop_Bytes(&in);
    bytes_equal(rain_net_loopback_roundtrip(&in), (const uint8_t *)"", 0);
}
int main(void) {
    decimals(); paths(RAIN_CAP_OS); paths(RAIN_CAP_MOCK);
    pthread_t th; assert(!pthread_create(&th, NULL, mock_values, NULL));
    assert(!pthread_join(th, NULL)); mock_values(NULL);
    stream_files(); descriptor_progress();
    for (int h = RAIN_CAP_OS; h <= RAIN_CAP_EVENT; h++) {
        g_rain_caps.net_h = h; packets(); streams();
    }
    return 0;
}
"""


def main():
    with tempfile.TemporaryDirectory(prefix="rain-pr4-io-", dir="/tmp") as tmp:
        work = Path(tmp)
        cache = Path(os.environ.get("RAIN_CACHE_DIR", work / "cache"))
        compiler = rain.ensure_rainc(cache)
        source = work / "fixture.rain"
        source.write_text("module Fixture\nfn main() -> Int { return 0 }\n")
        subprocess.run([compiler, "emit-c", source, "-o", work / "runtime.c"], check=True)
        harness = work / "io.c"
        harness.write_text(HARNESS)
        env = {k: v for k, v in os.environ.items() if not k.startswith("RAIN_SIM_")}
        env.update(UBSAN_OPTIONS="halt_on_error=1", RAIN_CHECK_LEAKS="1")
        for name, flags in (("native", []), ("sim", ["-DRAIN_SIM_MODE"])):
            binary = work / name
            inc_flags, rt_arc = rain.runtime_compile_args(
                cache, sanitize=True, sim=(name == "sim")
            )
            subprocess.run([
                rain.find_cc(), "-std=c17", "-Wall", "-Wextra", "-Werror",
                "-Wno-unused-function", "-Wno-unused-variable", "-ffp-contract=off",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-g", "-O1",
                *flags, *inc_flags, harness, rt_arc, "-pthread", "-lm", "-o", binary,
            ], check=True, cwd=work, timeout=90)
            subprocess.run([binary], check=True, cwd=work, env=env, timeout=30)
            print(f"{name} I/O contracts: passed", flush=True)


if __name__ == "__main__":
    main()
