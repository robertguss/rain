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
#endif
#include <stddef.h>
#include <dirent.h>
#include <errno.h>
static int fail_read;
static struct dirent *read_entry(DIR *dir) {
    if (fail_read) { errno = EIO; return NULL; }
    return readdir(dir);
}
#define readdir read_entry
#define main rain_example_main
#include "runtime.c"
#include "rain_rt_os.c"
#undef main
#undef readdir

static Rain_Bytes bytes(const char *s) {
    Rain_Bytes b;
    assert(rain_bytes_from_raw((const uint8_t *)s, (uint32_t)strlen(s), &b)); return b;
}
static void advance_clock(void) {
    g_rain_mock_clock_ms += 50;
#ifdef RAIN_SIM_MODE
    g_rain_sim_clock += 50;
#endif
}
static void directory_contracts(int backend, bool virt) {
    g_rain_caps.files_h = backend;
    Rain_Bytes root = bytes("workspace"), sub = bytes("nested");
    Rain_Bytes child = bytes("nested/file"), path = bytes("workspace/nested/file");
    Rain_Bytes nested = bytes("workspace/nested"), missing = bytes("missing/grandchild");
    assert(!rain_dir_create(&missing).is_ok && rain_dir_create(&root).is_ok);
    RainRes_Dir_Int d = rain_dir_open(&root); assert(d.is_ok);
    assert(!rain_dir_create_sub(&d.ok, &missing).is_ok);
    assert(rain_dir_create_sub(&d.ok, &sub).is_ok);
    assert(rain_dir_create_sub(&d.ok, &sub).is_ok);
    RainRes_File_Int f = rain_dir_open_file(&d.ok, &child, 3); assert(f.is_ok);
    assert(!rain_dir_create_sub(&d.ok, &child).is_ok && !rain_dir_create(&path).is_ok);
    uint8_t data[] = "contents"; Rain_ByteBuf buf = { .data = data, .cap = 8, .len = 8 };
    assert(rain_file_write_chunk(&f.ok, &buf).ok == 8);
    assert(rain_file_sync_fd(&f.ok).is_ok && rain_file_size(&f.ok).ok == 8);
    RainRes_FileStat_Int first = rain_dir_stat(&d.ok, &child);
    assert(first.is_ok && first.ok.size == 8 && !first.ok.is_dir);
    advance_clock();
    assert(rain_file_stat(&path).ok.mtime_ms == first.ok.mtime_ms);
    assert(rain_file_write_chunk(&f.ok, &buf).ok == 8);
    if (virt) assert(rain_file_stat(&path).ok.mtime_ms > first.ok.mtime_ms);
    assert(rain_file_seek(&f.ok, 0).is_ok);
    RainRes_ByteBuf_Int readbuf = rain_buf_new(8); assert(readbuf.is_ok);
    assert(rain_file_read_chunk(&f.ok, &readbuf.ok, 8).ok == 8);
    assert(!memcmp(data, readbuf.ok.data, 8)); rain_buf_free(readbuf.ok);
    assert(!rain_dir_remove(&nested).is_ok && !rain_dir_remove(&root).is_ok);
    assert(rain_file_remove(&path).is_ok && rain_file_size(&f.ok).ok == 16);
    rain_file_close(f.ok);
    assert(rain_dir_remove(&nested).is_ok);
    for (int i = 10; i >= 0; i--) {
        char name[64]; snprintf(name, sizeof(name), "long_directory_name_exceeds_inline_%02d", i);
        Rain_Bytes b = bytes(name); assert(rain_dir_create_sub(&d.ok, &b).is_ok);
        rain_drop_Bytes(&b);
    }
    Rain_Bytes dot = bytes(".");
    RainRes_List_Bytes_Int xs = rain_dir_list_dir(&d.ok, &dot);
    assert(xs.is_ok && xs.ok.len == 11);
    for (int i = 0; i <= 10; i++) {
        char name[64]; snprintf(name, sizeof(name), "long_directory_name_exceeds_inline_%02d", i);
        assert(rain_bytes_raw_len(&xs.ok.items[i]) == strlen(name));
        assert(!memcmp(rain_bytes_ptr(&xs.ok.items[i]), name, strlen(name)));
    }
    rain_list_free_Bytes(xs.ok);
#ifdef RAIN_SIM_MODE
    if (backend == RAIN_CAP_OS) {
        Rain_Bytes rel = bytes("long_directory_name_exceeds_inline_01");
        g_rain_sim_kinds = RAIN_SIM_OOM; g_rain_sim_rate = 100;
        assert(rain_dir_stat(&d.ok, &rel).err == 2);
        assert(g_rain_sim_events < 61);
        g_rain_sim_mask[0] = 1ull << (g_rain_sim_events + 2); g_rain_sim_use_mask = true;
        assert(rain_dir_list(&root).err == 2);
        g_rain_sim_kinds = 0; g_rain_sim_mask[0] = 0; g_rain_sim_use_mask = false;
        rain_drop_Bytes(&rel);
    }
#endif
    if (!virt) {
        fail_read = 1; assert(rain_dir_list(&root).err == 1); fail_read = 0;
    }
    if (virt) {
        Rain_Bytes slash = bytes("/"), full = bytes("/rootchild"), leaf = bytes("rootchild");
        assert(rain_dir_create(&full).is_ok);
        RainRes_Dir_Int rd = rain_dir_open(&slash); assert(rd.is_ok);
        assert(rain_dir_stat(&rd.ok, &leaf).ok.is_dir);
        xs = rain_dir_list(&slash); assert(xs.is_ok && rain_dir_list_contains(&xs.ok, "rootchild", 9));
        rain_list_free_Bytes(xs.ok); rain_dir_close(rd.ok); assert(rain_dir_remove(&full).is_ok);
    }
    rain_dir_close(d.ok);
}
int main(void) {
    directory_contracts(RAIN_CAP_MOCK, true);
#ifdef RAIN_SIM_MODE
    directory_contracts(RAIN_CAP_OS, true);
#else
    directory_contracts(RAIN_CAP_OS, false);
#endif
    return 0;
}
"""


def main():
    with tempfile.TemporaryDirectory(prefix="rain-pr5-dirs-", dir="/tmp") as name:
        work = Path(name)
        cache = Path(os.environ.get("RAIN_CACHE_DIR", work / "cache"))
        compiler = rain.ensure_rainc(cache)
        fixture = work / "fixture.rain"
        fixture.write_text("module Fixture\nfn main() -> Int { return 0 }\n")
        subprocess.run([compiler, "emit-c", fixture, "-o", work / "runtime.c"], check=True)
        harness = work / "dirs.c"
        harness.write_text(HARNESS)
        env = {k: v for k, v in os.environ.items() if not k.startswith("RAIN_SIM_")}
        env["UBSAN_OPTIONS"] = "halt_on_error=1"
        for backend, flags in (("native", []), ("sim", ["-DRAIN_SIM_MODE"])):
            binary = work / backend
            inc_flags, rt_arc = rain.runtime_compile_args(
                cache, sanitize=True, sim=(backend == "sim")
            )
            subprocess.run([
                rain.find_cc(), "-std=c17", "-Werror", "-Wall", "-Wextra",
                "-Wno-unused-variable", "-Wno-unused-function", "-ffp-contract=off",
                "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-g", "-O1",
                *flags, *inc_flags, harness, rt_arc, "-pthread", "-lm", "-o", binary,
            ], check=True, timeout=90)
            subprocess.run([binary], cwd=work, env=env, check=True, timeout=15)
            print(f"{backend} directory contracts: passed", flush=True)


if __name__ == "__main__":
    main()
