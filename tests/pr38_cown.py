import os
import pathlib
import subprocess
import sys
import tempfile


RUNTIME = pathlib.Path(__file__).resolve().parents[1] / "runtime"
INTERLEAVING = r"""
#include "rain_rt_internal.h"
#include <linux/futex.h>

Rain_FiberHooks g_rain_fiber_hooks;
static Rain_CownHeader cell;
enum { START, FIRST_WAIT, EMPTY_WAKE, BARGED, SECOND_WAIT, BARGER_DONE, OWNER_DONE };
static _Atomic int phase = START;
static _Atomic bool second_wake;

static void await_phase(int wanted) {
    while (atomic_load(&phase) != wanted) sched_yield();
}

static long scheduled_futex(long number, uint32_t *word, int op, uint32_t value) {
    assert(number == SYS_futex);
    assert(word == (uint32_t *)&cell.mu);
    if (op == FUTEX_WAIT_PRIVATE) {
        if (atomic_load(&phase) == START) {
            atomic_store(&phase, FIRST_WAIT);
            await_phase(BARGED);
            long rc = syscall(number, word, op, value, NULL, NULL, 0);
            assert(rc == -1);
            assert(errno == EAGAIN);
            return rc;
        }
        if (atomic_load(&phase) == BARGED) {
            assert(atomic_load(&cell.mu) == value);
            atomic_store(&phase, SECOND_WAIT);
        }
        return syscall(number, word, op, value, NULL, NULL, 0);
    }
    assert(op == FUTEX_WAKE_PRIVATE);
    assert(value == 1u);
    long rc = syscall(number, word, op, value, NULL, NULL, 0);
    if (atomic_load(&phase) == FIRST_WAIT) {
        assert(rc == 0);
        atomic_store(&phase, EMPTY_WAKE);
        await_phase(BARGER_DONE);
    } else if (atomic_load(&phase) == SECOND_WAIT) {
        assert(rc >= 0);
        atomic_store(&second_wake, true);
    }
    return rc;
}

#define syscall(number, word, op, value, ...) scheduled_futex(number, word, op, value)
#include "rain_rt_cown.c"
#undef syscall

static void *waiter(void *arg) {
    (void)arg;
    rain_cown_acquire_one(&cell);
    assert(atomic_load(&cell.version) == 1u);
    await_phase(OWNER_DONE);
    rain_cown_unlock_one_hdr(&cell);
    return NULL;
}

static void *barger(void *arg) {
    (void)arg;
    await_phase(EMPTY_WAKE);
    rain_cown_acquire_one(&cell);
    atomic_store(&phase, BARGED);
    await_phase(SECOND_WAIT);
    rain_cown_release_one(&cell, true);
    assert(atomic_load(&second_wake));
    atomic_store(&phase, BARGER_DONE);
    return NULL;
}

int main(void) {
    pthread_t waiting, barging;
    rain_cown_hdr_init(&cell.mu);
    rain_cown_acquire_one(&cell);
    assert(pthread_create(&waiting, NULL, waiter, NULL) == 0);
    assert(pthread_create(&barging, NULL, barger, NULL) == 0);
    await_phase(FIRST_WAIT);
    rain_cown_unlock_one_hdr(&cell);
    atomic_store(&phase, OWNER_DONE);
    assert(pthread_join(barging, NULL) == 0);
    assert(pthread_join(waiting, NULL) == 0);
    assert(atomic_load(&cell.mu) == 0u);
    rain_cown_hdr_destroy(&cell.mu);
}
"""


def main() -> int:
    if sys.platform != "linux":
        print("SKIP [pr38_cown] Linux futex interleaving")
        return 0
    with tempfile.TemporaryDirectory(prefix="rain-pr38-cown-") as directory:
        tmp = pathlib.Path(directory)
        source = tmp / "cown.c"
        binary = tmp / "cown"
        source.write_text(INTERLEAVING)
        subprocess.run(
            [
                os.environ.get("RAIN_CC", "clang"),
                "-std=c17", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread",
                "-ffunction-sections", "-Wl,--gc-sections",
                "-I", str(RUNTIME), str(source), "-o", str(binary),
            ],
            check=True,
            timeout=60,
        )
        subprocess.run([str(binary)], cwd=tmp, check=True, timeout=10)
    print("PASS [pr38_cown] Linux Cown wake after barging and EAGAIN")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
