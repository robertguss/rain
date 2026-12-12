import itertools
import json
import os
import runpy
import subprocess

from pr9_contracts import CLI, ROOT
from stage1_codecs import check_error
from stage1_fmt import compare_execution, compile_sanitized


CLI_MODULE = ROOT / "std/cli.rain"
CLIENT = ROOT / "tests/v09/cli_client.rain"
LONG = "abcdefghijklmnopqrstuvwxyz0123456789"
SCRIPT = """module Script
import std.Cli

fn run() -> Result(Int, CliError) with Env {
    with args = try Cli.collect_args() {
        if not Cli.has_flag(read args, "--flag") {
            return ok(1)
        }
        let opt = try Cli.get_option(read args, "--name")
        if bytes_eq(read opt, "Rain") {
            return ok(0)
        }
        return ok(2)
    } close list_free(take args)
}

fn main() -> Int {
    handle Env with OsEnv {
        for i in 0 .. 2 {
            if args_count() == 0 {
                return 4
            }
            handle Env with MockEnv {
                if args_count() != 0 {
                    return 5
                }
                if i == 0 {
                    continue
                }
            }
        }
        return unwrap_or(run(), 3)
    }
}
"""
DRIVER = r"""
static void report(RainRes_Bytes_CliError r) {
    if (r.is_ok) {
        printf("ok ");
        rain_bytes_print(&r.ok);
        rain_drop_Bytes(&r.ok);
    } else {
        printf("err %lld\n", (long long)rain_fn_cli_err_code(r.err));
    }
}
int main(int argc, char **argv) {
    g_rain_argc = argc;
    g_rain_argv = argv;
    g_rain_caps.env_h = RAIN_CAP_OS;
    RainRes_List_Bytes_CliError r = rain_fn_collect_args();
    if (!r.is_ok) {
        printf("collect %lld\n", (long long)rain_fn_cli_err_code(r.err));
        return 0;
    }
    assert(r.ok.len == (uint32_t)(argc - 1));
    for (int i = 1; i < argc; ++i) {
        Rain_Bytes *b = &r.ok.items[i - 1];
        assert((size_t)rain_bytes_len(b) == strlen(argv[i]));
        assert(memcmp(rain_bytes_ptr(b), argv[i], strlen(argv[i])) == 0);
    }
    Rain_Bytes flag = rain_bytes_lit("--flag", 6);
    Rain_Bytes key = rain_bytes_lit("--key", 5);
    printf("flag %d\n", (int)rain_fn_has_flag(&r.ok, &flag));
    report(rain_fn_get_option(&r.ok, &key));
    int64_t n = rain_fn_positional_count(&r.ok);
    printf("count %lld\n", (long long)n);
    for (int64_t i = -1; i <= n; ++i)
        report(rain_fn_positional_at(&r.ok, i));
    rain_list_free_Bytes(r.ok);
    return 0;
}
"""


def expected(args):
    flag = False
    option = "err 1"
    positional = []
    raw = False
    for i, arg in enumerate(args):
        if not raw and arg == "--":
            raw = True
            continue
        if not raw:
            flag |= arg == "--flag"
            if option == "err 1":
                if arg == "--key":
                    option = "ok " + args[i + 1] if i + 1 < len(args) else "err 2"
                elif arg.startswith("--key="):
                    option = "ok " + arg[6:]
        if raw or not arg.startswith("-") or arg == "-":
            positional.append(arg)
    return [f"flag {int(flag)}", option, f"count {len(positional)}", "err 3",
            *("ok " + arg for arg in positional), "err 1"]


def cli_driver(td, compiler, driver, cache, generated):
    stage0 = td / "cli_reference.c"
    subprocess.run([driver["ensure_rainc"](cache), "emit-c", "--mode", "test", CLI_MODULE, "-o", stage0],
                   check=True, timeout=30)
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    env = dict(os.environ, RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1",
               RAIN_SIM_FAULTS="oom", RAIN_SIM_FAULT_MASK="0")
    cases = [(), (LONG,), ("--key", "--", "--flag"), ("--key=", "--key=value"),
             ("--key=one=two", "--key", "later"), ("--", "--", ""), ("--key", "é" * 20),
             ("--key", "a" * 23), ("--key", "b" * 24), ("--key=" + LONG,), ("--key", " ")]
    cases.extend(itertools.product(("", "-", "--", "--flag", "--key", "--key=x", LONG), repeat=2))
    for code, prefix in [(stage0.read_text(), "rain_Cli_"), (generated.decode(), "rain_fn_")]:
        source = td / "cli_oracle.c"
        binary = source.with_suffix("")
        assert code.count("int main(void)") == 1
        source.write_text(code.replace("int main(void)", "int inline_suite(void)") +
                          DRIVER.replace("rain_fn_", prefix))
        compile_sanitized(compiler, ([*includes, "-DRAIN_SIM_MODE"], archive), source, binary)

        def invoke(args, mask=0):
            r = subprocess.run([binary, *args], text=True, capture_output=True, timeout=10,
                               env=dict(env, RAIN_SIM_FAULT_MASK=hex(mask)))
            assert r.returncode == 0, (args, mask, r)
            trace = json.loads(r.stderr.split("RAIN_SIM_TRACE:")[1])
            assert trace["faults"] == int(bool(mask)) and int(trace["mask"], 16) == mask, trace
            return r.stdout.splitlines(), trace["events"]

        for args in cases:
            actual, _ = invoke(args)
            assert actual == expected(args), (prefix, args, actual, expected(args))
        for args, sites in [((LONG, "--key", LONG), [None, None, None, 1, 4, 5]),
                            (("--key=" + LONG,), [None, None, 1])]:
            baseline, count = invoke(args)
            assert baseline == expected(args) and count == len(sites), (args, baseline, count)
            for i, site in enumerate(sites):
                actual, _ = invoke(args, 1 << i)
                want = baseline.copy()
                if site is None:
                    want = ["collect 4"]
                else:
                    want[site] = "err 4"
                assert actual == want, (prefix, args, i, actual, want)
    print("PASS Cli across stages on", len(cases), "argv vectors and 9 allocation failures")


HANDLER = """
int main(int argc, char **argv) {
    g_rain_argc = argc;
    g_rain_argv = argv;
    g_rain_caps.env_h = RAIN_CAP_NONE;
    RainRes_Int_Int count = rain_fn_collect_count();
    assert(g_rain_caps.env_h == RAIN_CAP_NONE);
    if (count.is_ok) {
        assert(count.ok == argc - 1);
        puts("collected");
    } else {
        assert(count.err == 11);
        puts("failed");
    }
    return 0;
}
"""


def check_handler(td, cache, compiler, driver, client_c):
    source = td / "cli_handler.c"
    binary = source.with_suffix("")
    source.write_bytes(client_c.replace(b"int main(void)", b"int inline_suite(void)") + HANDLER.encode())
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    compile_sanitized(compiler, ([*includes, "-DRAIN_SIM_MODE"], archive), source, binary)
    for mask in (0, 1, 2, 4):
        env = dict(os.environ, RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1",
                   RAIN_SIM_FAULTS="oom", RAIN_SIM_FAULT_MASK=hex(mask))
        result = subprocess.run([binary, LONG, "arg", LONG], text=True, capture_output=True, env=env,
                                timeout=10)
        assert result.returncode == 0, result
        assert result.stdout.strip() == ("failed" if mask else "collected"), result
        trace = json.loads(result.stderr.split("RAIN_SIM_TRACE:")[1])
        assert int(trace["mask"], 16) == mask, trace
    print("PASS Env handler restored after return and three failed argument allocations")


def check_standalone(td, compiler, stages):
    source = td / "cli_main.rain"
    source.write_text(SCRIPT)
    reference = td / "cli_main_ref"
    subprocess.run([*CLI, "build", "--sanitize", source, "-o", reference], cwd=ROOT,
                   check=True, capture_output=True, timeout=60)
    outputs = []
    for i, stage in enumerate(stages):
        c = td / f"cli_main_{i}.c"
        subprocess.run([stage, "emit", "--dep", CLI_MODULE, source, c], check=True, timeout=30)
        outputs.append(c.read_bytes())
    assert outputs[0] == outputs[1]
    binary = td / "cli_main"
    subprocess.run([compiler, "-std=c17", "-O1", "-fsanitize=address,undefined", c, "-o", binary],
                   check=True, timeout=60)
    for program in (reference, binary):
        for args, want in [(("--flag", "--name=Rain"), 0), (("--flag", "--name", "Rain"), 0),
                           (("--", "--flag", "--name=Rain"), 1), (("--flag", "--name=fog"), 2),
                           (("--flag", "--name"), 3)]:
            result = subprocess.run([program, *args], capture_output=True, timeout=10)
            assert result.returncode == want and not result.stderr, (args, result)
    print("PASS standalone Cli arguments and exit codes across stages")


def check_rejections(td, stages):
    cases = [
        ("for a in xs { _ = bytes_len(read a) }", "R310"),
        ("for a in read xs { _ = list_pop(inout xs) }", "R104"),
        ("for a in read xs { for b in read ys { _ = list_pop(inout xs) } }", "R104"),
        ("for a in read xs { let b = a }", "R106"),
        ("for a in read xs { try bytes_push_byte(inout a, 65) }", "R302"),
        ("for i, i in read xs { _ = i }", "R305"),
        ("for i in 0 .. 2 { let b = try buf_new(4) continue }", "R201"),
        ("let b = try buf_new(4)\n    while false {\n        buf_free(take b)\n    }", "R208"),
        ("let b = try buf_new(4)\n    for i in 0 .. 2 {\n        buf_free(take b)\n        continue\n    }", "R208"),
        ("let b = try buf_new(4)\n    while false { if true { buf_free(take b) } }\n    buf_free(take b)", "R203"),
        ("_ = s[0]", "R504"),
        ("for a in read xs { _ = a }", "R106"),
        ("for a in read ys { _ = list_pop(inout ys) }", "R302"),
        ("_ = bytes_len(inout s)", "R310"),
        ("_ = args_get(1)", "R501"),
        ("handle Env with OsFiles { _ = args_count() }", "R501"),
        ("handle Env with OsEnv { _ = args_get(true) }", "R303"),
        ("handle Env with OsEnv { _ = args_get() }", "R303"),
        ("handle Env with OsEnv { _ = args_count(0) }", "R309"),
        ("_ = map_err(div_checked(4, 0), |e| { if e == 1 { return 2 } })", "R311"),
        ("_ = map_err(div_checked(4, 0), |e| { return 1 }) _ = e", "R301"),
        ("_ = bytes_len(read s) > 0 and s[0] == 1 _ = s[0]", "R504"),
        ("_ = bytes_len(read t) > 0 and s[0] == 1", "R504"),
        ("if bytes_len(read s) >= 1 { _ = s[1] }", "R504"),
        ("if bytes_len(read t) >= 2 { _ = s[0] }", "R504"),
        ("for i, b in read t { _ = s[i] }", "R504"),
        ("_ = map_err(div_checked(5, 0), |e: Bool| { return 0 })", "R303"),
        ("_ = map_err(div_checked(5, 0), |e, f| { return 0 })", "R309"),
        ("_ = map_err(div_checked(5, 0), |e| { if e == 0 { return true } return 1 })", "R303"),
        ("_ = map_err(div_checked(5, 0), |e| { return args_count() })", "R501"),
    ]
    bad = td / "bad_cli.rain"
    for body, code in cases:
        bad.write_text("module BadCli\nfn f(xs: inout List(Bytes), ys: read List(Bytes), "
                       "s: read Bytes, t: read Bytes) -> Result(Unit, Int) {\n    " +
                       body + "\n    return ok(())\n}\n")
        check_error(stages, bad, code)
    print("PASS Stage-0/1/2 agree on", len(cases), "Cli diagnostic codes and lines")


def check_cli(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    generated = compare_execution(td, stages, compiler, runtime, CLI_MODULE, (), [0])
    cli_driver(td, compiler, driver, cache, generated)
    dep = ("--dep", CLI_MODULE)
    client_c = compare_execution(td, stages, compiler, runtime, CLIENT, dep, [0, 0, 0])
    check_handler(td, cache, compiler, driver, client_c)
    broken = td / "broken_cli.rain"
    source = CLIENT.read_text()
    marker = "expect_eq(checked_sum(read arg), 5694)"
    line = source.split(marker)[0].count("\n") + 1
    broken.write_text(source.replace(marker, "expect(false)"))
    compare_execution(td, stages, compiler, runtime, broken, dep, [line, 0, 0])
    check_standalone(td, compiler, stages)
    check_rejections(td, stages)
