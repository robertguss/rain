import json
import os
from pathlib import Path
import runpy
import subprocess
import sys
from tempfile import TemporaryDirectory

from run_all import RAIN_CLI, run_cmd


MOCK = """
module SignalTest

test "mock pending signals and deadlines" {
    handle Signal with MockSignal {
        _ = try signal_listen(2)
        _ = try signal_listen(15)
        expect_eq(signal_poll(), 0)
        scope {
            spawn [] {
                signal_mock_raise(15)
            }
            let received = try signal_wait(1000)
            expect_eq(received, 15)
        }
        signal_mock_raise(2)
        signal_mock_raise(2)
        expect_eq(signal_poll(), 2)
        expect_eq(signal_poll(), 0)
        match signal_wait(1) {
            ok(_) => { expect(false) }
            err(code) => { expect_eq(code, 12) }
        }
    }
}

test "mock signal scopes do not bleed" {
    handle Signal with MockSignal {
        _ = try signal_listen(15)
        signal_mock_raise(15)
    }
    handle Signal with MockSignal {
        _ = try signal_listen(15)
        expect_eq(signal_poll(), 0)
    }
}

test "listener deadline keeps shutdown responsive" {
    handle Net with Evented {
        with listener = try tcp_listen(0) {
            match tcp_accept_for(read listener, 1) {
                ok(stream) => {
                    tcp_close_stream(take stream)
                    expect(false)
                }
                err(code) => { expect_eq(code, 12) }
            }
        } close tcp_close_listener(take listener)
    }
}
"""


NATIVE = """
#include <signal.h>
#include <time.h>
static void *send_signals(void *unused) {
    (void)unused;
    struct timespec ts = {0, 20000000L};
    (void)nanosleep(&ts, NULL);
    assert(raise(SIGINT) == 0);
    assert(raise(SIGTERM) == 0);
    return NULL;
}

typedef struct {
    pthread_t target;
    _Atomic bool waiting;
} AcceptInterrupts;

static void *interrupt_accept(void *raw) {
    AcceptInterrupts *interrupts = raw;
    const struct timespec interval = {0, 2000000L};
    for (unsigned i = 0; i < 200u; i++) {
        (void)nanosleep(&interval, NULL);
        if (!atomic_load(&interrupts->waiting)) return NULL;
        assert(pthread_kill(interrupts->target, SIGHUP) == 0);
    }
    atomic_store(&interrupts->waiting, false);
    return NULL;
}

static void check_interrupted_accept(void) {
    g_rain_caps.signal_h = RAIN_CAP_OS;
    g_rain_caps.net_h = RAIN_CAP_OS;
    assert(rain_signal_listen(SIGHUP).is_ok);
    RainRes_TcpListener_Int listener = rain_tcp_listen(0);
    assert(listener.is_ok);
    AcceptInterrupts interrupts = {.target = pthread_self(), .waiting = true};
    pthread_t sender;
    assert(pthread_create(&sender, NULL, interrupt_accept, &interrupts) == 0);
    RainRes_TcpStream_Int accepted = rain_tcp_accept_for(&listener.ok, 40);
    bool returned_during_interrupts = atomic_exchange(&interrupts.waiting, false);
    assert(pthread_join(sender, NULL) == 0);
    (void)rain_tcp_close_listener(listener.ok);
    assert(!accepted.is_ok && accepted.err == 12);
    assert(returned_during_interrupts);
}

int main(void) {
    g_rain_caps.signal_h = RAIN_CAP_OS;
    assert(rain_signal_listen(SIGINT).is_ok);
    assert(rain_signal_listen(SIGTERM).is_ok);
    pthread_t sender;
    assert(pthread_create(&sender, NULL, send_signals, NULL) == 0);
    RainRes_Int_Int first = rain_signal_wait(1000), second = rain_signal_wait(1000);
    assert(first.is_ok && first.ok == SIGINT && second.is_ok && second.ok == SIGTERM);
    assert(pthread_join(sender, NULL) == 0);
    assert(rain_signal_poll() == 0);
    g_rain_caps.signal_h = RAIN_CAP_MOCK;
    assert(rain_signal_listen(SIGHUP).is_ok);
    assert(rain_signal_listen(SIGTERM).is_ok);
    for (uint32_t i = 0; i < 131072u; i++) (void)rain_signal_mock_raise(SIGHUP);
    (void)rain_signal_mock_raise(SIGTERM);
    assert(rain_signal_poll() == SIGHUP);
    assert(rain_signal_poll() == SIGTERM);
    assert(rain_signal_poll() == 0);
    check_interrupted_accept();
    return 0;
}
"""


def check_native(source, env):
    sys.path.insert(0, str(RAIN_CLI.parents[1] / "tests")); import _rain_test_util as _rtu; driver = vars(_rtu)
    compiler = driver["ensure_rainc"](driver["cache_root"]())
    generated = source.with_suffix(".c")
    binary = source.with_suffix("")
    source.write_text("module SignalNative\nfn empty() -> Unit {}\n")
    emitted = run_cmd([str(compiler), "emit-c", "--mode", "obj", str(source),
                       "-o", str(generated)], env)
    assert emitted.returncode == 0, emitted.stderr
    with generated.open("a") as out:
        out.write(NATIVE)
    for flags, is_tsan in (("-fsanitize=address,undefined", False), ("-fsanitize=thread", True)):
        inc_flags, rt_arc = driver["runtime_compile_args"](
            driver["cache_root"](), sanitize=not is_tsan, tsan=is_tsan
        )
        compiled = run_cmd([driver["find_cc"](), "-std=c17", "-O1", flags, "-pthread",
                            *inc_flags, str(generated), str(rt_arc), "-lm", "-o", str(binary)], env)
        assert compiled.returncode == 0, compiled.stderr
        subprocess.run([binary], env={**os.environ, **env, "TSAN_OPTIONS": "halt_on_error=1"},
                       check=True, timeout=10)


def main():
    with TemporaryDirectory(prefix="rain-signal-") as scratch:
        source = Path(scratch) / "signal_case.rain"
        source.write_text(MOCK)
        env = {"RAIN_CHECK_LEAKS": "1", "ASAN_OPTIONS": "detect_stack_use_after_return=1",
               "UBSAN_OPTIONS": "halt_on_error=1"}
        cmd = [str(RAIN_CLI)]
        tested = run_cmd(cmd + ["test", "--sanitize", "--json", str(source)], env)
        assert tested.returncode == 0 and json.loads(tested.stdout)["passed"] == 3, tested
        tested = run_cmd(cmd + ["sim", "--seeds", "12", "--sanitize", "--json", str(source)], env)
        assert tested.returncode == 0 and json.loads(tested.stdout)["passed"] == 12, tested
        restore = Path(scratch) / "os_restore.rain"
        restore.write_text(
            "module Restore\nfn main() -> Int {\n"
            "    handle Signal with OsSignal { _ = signal_listen(15) }\n"
            "    handle Stdio with OsStdio { _ = stdio_write(\"ready\") }\n"
            "    handle Clock with OsClock { clock_sleep_ms(5000) }\n"
            "    return 0\n}\n"
        )
        rbin = Path(scratch) / "os_restore"
        built = run_cmd(cmd + ["build", "--sanitize", str(restore), "-o", str(rbin)], env)
        assert built.returncode == 0, built.stderr
        proc = subprocess.Popen([str(rbin)], stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                text=True, env={**os.environ, **env})
        assert proc.stdout.readline().strip() == "ready"
        proc.terminate()
        assert proc.wait(timeout=5) == -15
        for signature, body, code in [
            ("", "_ = signal_wait(1)", "R501"),
            (" with Signal", "with cown gate = 0 { when (gate) { _ = signal_wait(1) } }", "R606"),
            (" with Signal", "_ = signal_listen(true)", "R303"),
        ]:
            source.write_text(f"module Invalid\nfn bad() -> Unit{signature} {{ {body} }}\n")
            checked = run_cmd(cmd + ["check", "--json", str(source)], env)
            assert checked.returncode != 0, checked.stdout
            reasons = {d["code"] for d in json.loads(checked.stdout)["diagnostics"]}
            assert code in reasons, checked.stdout
        source.write_text("module Invalid\nfn poll() -> Int with Signal { return signal_poll() }\n"
                          "fn bad() -> Int { return poll() }\n")
        checked = run_cmd(cmd + ["check", "--json", str(source)], env)
        assert checked.returncode != 0 and any(
            d["code"] == "R501" and "Signal" in d["message"]
            for d in json.loads(checked.stdout)["diagnostics"]
        ), checked.stdout
        check_native(source, env)
    print("PASS [v0.7 Signal] native signals, full pipe, interrupted accept, mock replay, and diagnostics")


if __name__ == "__main__":
    main()
