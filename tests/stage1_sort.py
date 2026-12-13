import os
import random
import runpy
import subprocess

from pr9_contracts import CLI, ROOT
from stage1_codecs import check_error
from stage1_fmt import compare_execution, compile_sanitized


SORT = ROOT / "std/sort.rain"


def concrete_sort(ty):
    source = SORT.read_text()
    functions = []
    for name in ("sort_list", "is_sorted", "binary_search"):
        signature = f"pub fn {name}[T: Ord]"
        start = source.index(signature)
        body = source[start:source.index("\n}", start) + 2]
        functions.append(body.replace("[T: Ord]", "").replace("List(T)", f"List({ty})")
                         .replace("needle: read T", f"needle: read {ty}"))
    return "\n\n".join(functions)


PROGRAM = r'''module Order

struct Entry {
    name: Bytes,
    index: Int,
}

fn probe() -> Result(Int, Int) {
    if Ord.cmp(read false, read true) != -1 or Ord.cmp(true, true) != 0 {
        return err(1)
    }
    if Ord.cmp(read -9223372036854775807 - 1, read 9223372036854775807) != -1 {
        return err(2)
    }
    if Ord.cmp(read str_slice("a\0z"), read str_slice("a\0a")) != 1 {
        return err(3)
    }
    if Ord.cmp(read str_slice(""), read str_slice("a")) != -1 {
        return err(4)
    }
    if Ord.cmp(read "ab", read "abc") != -1 or Ord.cmp("a", "a") != 0 {
        return err(5)
    }
    with var xs = try list_new(Bytes, 1) {
        _ = try list_push(inout xs, "a long heap allocated string z")
        _ = try list_push(inout xs, "a long heap allocated string a")
        _ = try list_push(inout xs, "")
        if unwrap_err_or(list_swap(inout xs, -1, 1), 0) != 1 {
            return err(6)
        }
        if unwrap_err_or(list_swap(inout xs, 0, 3), 0) != 1 {
            return err(7)
        }
        try list_swap(inout xs, 0, 0)
        let first = try list_get(read xs, 0)
        if Ord.cmp(read first, read "a long heap allocated string z") != 0 {
            return err(8)
        }
        if is_sorted(read xs) {
            return err(11)
        }
        sort_list(inout xs)
        if not is_sorted(read xs) or binary_search(read xs, read first) != 2 {
            return err(12)
        }
        let missing = "a long heap allocated string m"
        if binary_search(read xs, read missing) != -1 {
            return err(13)
        }
        let last = try list_get(read xs, 2)
        let middle = try list_get(read xs, 1)
        let smallest = try list_get(read xs, 0)
        if Ord.cmp(read first, read last) != 0 or Ord.cmp(read middle, read last) != -1 or bytes_len(read smallest) != 0 {
            return err(9)
        }
    } close list_free(take xs)
    with var entries = try list_new(Entry, 1) {
        _ = try list_push(inout entries, Entry { name: "first record with a string on the heap", index: 1 })
        _ = try list_push(inout entries, Entry { name: "last record with a string on the heap", index: 2 })
        try list_swap(inout entries, 1, 0)
        let a = try list_pop(inout entries)
        let b = try list_pop(inout entries)
        if a.index != 1 or b.index != 2 or Ord.cmp(read a.name, read b.name) != -1 {
            return err(10)
        }
    } close list_free(take entries)
    return ok(0)
}
'''


def check_sort(td, cache, compiler, stages):
    driver = runpy.run_path(str(ROOT / "tools/rain.py"))
    runtime = driver["runtime_compile_args"](cache, sanitize=True)
    source = td / "order.rain"
    program = PROGRAM + "\n" + concrete_sort("Bytes") + "\n"
    source.write_text(program + '\ntest "ordering" { expect_eq(try probe(), 0) }\n')
    generated = compare_execution(td, stages, compiler, runtime, source, (), [0])
    rainc = driver["ensure_rainc"](cache)
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    sim = ([*includes, "-DRAIN_SIM_MODE"], archive)
    env = dict(os.environ, RAIN_SIM_FAULTS="oom", RAIN_SIM_FAULT_MASK="0",
               RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    for binary, _ in sort_binaries(source, generated, BYTES_DRIVER, compiler, sim, rainc):
        result = subprocess.run([binary], env=env, capture_output=True, timeout=15)
        assert result.returncode == 0, result.stderr[:1000]
    print("PASS in-place sort, order checks and binary search on 256 heap strings with no allocation events")

    source.write_text(program + '\nfn main() -> Int { return unwrap_or(probe(), 1) }\n')
    reference = td / "order_ref"
    subprocess.run([*CLI, "build", "--sanitize", source, "-o", reference], check=True, timeout=60)
    subprocess.run([reference], check=True, timeout=10)
    outputs = []
    c = td / "order.c"
    for stage in stages:
        subprocess.run([stage, "emit", source, c], check=True, timeout=30)
        outputs.append(c.read_bytes())
    assert outputs[0] == outputs[1]
    binary = td / "order"
    subprocess.run([compiler, "-std=c17", "-O1", "-fsanitize=address,undefined", c, "-lm",
                    "-o", binary], check=True, timeout=60)
    subprocess.run([binary], check=True, timeout=10)
    print("PASS built-in ordering, failed swaps, heap Bytes sorting and standalone output")
    check_int_sort(td, compiler, stages, runtime, rainc)
    check_rejections(td, stages)


BYTES_DRIVER = r"""
int main(void) {
    Rain_Bytes words[256];
    const uint8_t *original[256];
    uint8_t key[48] = {0};
    for (unsigned i = 0; i < 256; ++i) {
        uint8_t suffix = (uint8_t)(i * 197u);
        key[47] = suffix;
        assert(rain_bytes_from_raw(key, sizeof(key), &words[i]));
        original[suffix] = rain_bytes_ptr(&words[i]);
    }
    Rain_List_Bytes xs = { .items = words, .len = 256, .cap = 256 };
    uint32_t before = g_rain_sim_events;
    assert(before == 256);
    assert(!rain_fn_is_sorted(&xs));
    rain_fn_sort_list(&xs);
    assert(rain_fn_is_sorted(&xs));
    for (unsigned i = 0; i < 256; ++i) {
        assert(rain_fn_binary_search(&xs, &words[i]) == (int64_t)i);
    }
    Rain_Bytes missing = rain_bytes_lit("", 0);
    assert(rain_fn_binary_search(&xs, &missing) == -1);
    assert(xs.items == words && xs.len == 256 && g_rain_sim_events == before);
    for (unsigned i = 0; i < 256; ++i) {
        assert(rain_bytes_ptr(&words[i]) == original[i]);
        key[47] = (uint8_t)i;
        assert(rain_bytes_len(&words[i]) == 48);
        assert(memcmp(key, original[i], 48) == 0);
        rain_drop_Bytes(&words[i]);
    }
    return 0;
}
"""


def sort_binaries(source, generated, driver, compiler, runtime, rainc):
    c = source.with_suffix(".c")
    binary = c.with_suffix("")
    subprocess.run([rainc, "emit-c", "--mode", "test", source, "-o", c], check=True, timeout=30)
    for code, prefix in [(c.read_text(), "rain_Order_"), (generated.decode(), "rain_fn_")]:
        assert code.count("int main(void)") == 1
        c.write_text(code.replace("int main(void)", "int inline_suite(void)") +
                     driver.replace("rain_fn_", prefix))
        compile_sanitized(compiler, runtime, c, binary)
        yield binary, prefix


INT_DRIVER = r"""
int main(void) {
    int64_t values[4096];
    unsigned len;
    while (scanf("%u", &len) == 1) {
        assert(len <= 4096);
        for (unsigned i = 0; i < len; ++i) {
            long long v;
            assert(scanf("%lld", &v) == 1);
            values[i] = (int64_t)v;
        }
        Rain_List_Int xs = { .items = values, .len = len, .cap = 4096 };
        printf("%d ", (int)rain_fn_is_sorted(&xs));
        rain_fn_sort_list(&xs);
        assert(rain_fn_is_sorted(&xs));
        for (unsigned i = 0; i < len; ++i) {
            int64_t found = rain_fn_binary_search(&xs, &values[i]);
            assert((uint64_t)found < len && values[found] == values[i]);
        }
        int64_t probes[] = { INT64_MIN, -1, 0, 1, INT64_MAX };
        for (unsigned i = 0; i < 5; ++i) {
            bool present = false;
            for (unsigned j = 0; j < len; ++j) present |= values[j] == probes[i];
            int64_t found = rain_fn_binary_search(&xs, &probes[i]);
            if (present) assert((uint64_t)found < len && values[found] == probes[i]);
            else assert(found == -1);
        }
        assert(xs.items == values && xs.len == len);
        for (unsigned i = 0; i < len; ++i) printf("%lld ", (long long)values[i]);
        putchar('\n');
    }
    return 0;
}
"""


def check_int_sort(td, compiler, stages, runtime, rainc):
    source = td / "int_sort.rain"
    source.write_text("module Order\n\n" + concrete_sort("Int") +
                      '\n\ntest "empty" { with var xs = try list_new(Int, 1) { sort_list(inout xs) } close list_free(take xs) }\n')
    generated = compare_execution(td, stages, compiler, runtime, source, (), [0])
    rng = random.Random(0x0D09)
    cases = [[2**63 - 1, -(2**63), 0, 1, -1, 2**63 - 1]]
    for n in (0, 1, 2, 3, 15, 16, 17, 31, 32, 33, 127, 256, 511, 1024, 4096):
        cases.extend([list(range(n)), list(reversed(range(n))), [5] * n,
                      [rng.randrange(-3, 4) for _ in range(n)],
                      [rng.randrange(-(2**63), 2**63) for _ in range(n)]])
    data = "".join(" ".join(map(str, [len(xs), *xs])) + "\n" for xs in cases)
    for binary, prefix in sort_binaries(source, generated, INT_DRIVER, compiler, runtime, rainc):
        result = subprocess.run([binary], input=data, capture_output=True, text=True, timeout=15,
                                env=dict(os.environ, UBSAN_OPTIONS="halt_on_error=1"))
        assert result.returncode == 0, result.stderr[:1000]
        rows = result.stdout.splitlines()
        assert len(rows) == len(cases)
        for i, (row, xs) in enumerate(zip(rows, cases)):
            before, *actual = map(int, row.split())
            expected = sorted(xs)
            assert before == int(xs == expected) and actual == expected, (prefix, i, len(xs))
    print("PASS concrete sort, order checks and binary search on", len(cases), "Int lists")


def check_rejections(td, stages):
    bad = td / "bad_order.rain"
    cases = [
        ("R309", "Ord.cmp(1)"),
        ("R303", "Ord.cmp(1, true)"),
        ("R303", 'Ord.cmp(read "a", read str_slice("a"))'),
        ("R310", "Ord.cmp(inout i, read 1)"),
        ("R310", "Ord.cmp(read 1, take i)"),
        ("R315", "Ord.cmp(read (), read ())"),
        ("R315", "Ord.cmp(read xs, read xs)"),
        ("R310", "list_get(read xs, take i)"),
        ("R310", "list_set(inout xs, inout i, 0)"),
        ("R104", "for x in read xs { _ = list_swap(inout xs, 0, x) }"),
        ("R309", "list_swap(inout xs, 0)"),
        ("R303", "list_swap(inout i, 0, 0)"),
        ("R303", "list_swap(inout xs, false, 0)"),
        ("R303", "list_swap(inout xs, 1, false)"),
        ("R310", "list_swap(read xs, 1, 2)"),
        ("R310", "list_swap(inout xs, inout i, 2)"),
        ("R310", "list_swap(inout xs, 0, take i)"),
    ]
    for code, call in cases:
        stmt = call if call.startswith("for ") else "_ = " + call
        bad.write_text("module Order\nfn f(xs: inout List(Int)) -> Unit {\n    var i = 0\n"
                       "    " + stmt + "\n}\n")
        check_error(stages, bad, code)
    print("PASS ordering and swap diagnostics on", len(cases), "invalid programs")
