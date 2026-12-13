import os
import random
import re
import runpy
import subprocess

from pr9_contracts import CLI, ROOT
from stage1_codecs import check_error
from stage1_fmt import compare_execution, compile_sanitized, driver_binaries


SORT = ROOT / "std/sort.rain"


def driver_module(ty):
    functions = SORT.read_text().split('test "', 1)[0].removeprefix("module Sort")
    return functions + f"""
fn descending(a: read {ty}, b: read {ty}) -> Int {{
    return Ord.cmp(read b, read a)
}}

fn via[T](xs: inout List(T), cmp: fn(read T, read T) -> Int) -> Unit {{
    sort_by(inout xs, cmp)
}}

pub fn reverse_order(xs: inout List({ty})) -> Bool {{
    via(inout xs, descending)
    return is_sorted_by(read xs, descending)
}}

pub fn reverse_find(xs: read List({ty}), needle: read {ty}) -> Int {{
    return binary_search_by(read xs, read needle, descending)
}}

pub fn reorder(xs: inout List({ty})) -> Unit {{
    sort_list(inout xs)
}}

pub fn ordered(xs: read List({ty})) -> Bool {{
    return is_sorted(read xs)
}}

pub fn find_key(xs: read List({ty}), needle: read {ty}) -> Int {{
    return binary_search(read xs, read needle)
}}
"""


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
    compare_execution(td, stages, compiler, runtime, SORT, (), [0])
    print("PASS unmodified std.Sort stress test under both bootstrap stages")
    source = td / "order.rain"
    program = PROGRAM + "\n" + driver_module("Bytes") + "\n"
    source.write_text(program + '\ntest "ordering" { expect_eq(try probe(), 0) }\n')
    generated = compare_execution(td, stages, compiler, runtime, source, (), [0])
    rainc = driver["ensure_rainc"](cache)
    includes, archive = driver["runtime_compile_args"](cache, sanitize=True, sim=True)
    sim = ([*includes, "-DRAIN_SIM_MODE"], archive)
    env = dict(os.environ, RAIN_SIM_FAULTS="oom", RAIN_SIM_FAULT_MASK="0",
               RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    for binary, _ in driver_binaries("Order", source, generated, BYTES_DRIVER, compiler, sim, rainc):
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
    check_templates(td, stages, compiler, runtime)
    check_closure_example(td, stages, compiler, runtime)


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
    assert(!rain_fn_ordered(&xs));
    rain_fn_reorder(&xs);
    assert(rain_fn_ordered(&xs));
    for (unsigned i = 0; i < 256; ++i) {
        assert(rain_fn_find_key(&xs, &words[i]) == (int64_t)i);
    }
    Rain_Bytes missing = rain_bytes_lit("", 0);
    assert(rain_fn_find_key(&xs, &missing) == -1);
    assert(rain_fn_reverse_order(&xs));
    for (unsigned i = 0; i < 256; ++i) {
        assert(rain_bytes_ptr(&words[i]) == original[255 - i]);
        assert(rain_fn_reverse_find(&xs, &words[i]) == (int64_t)i);
    }
    assert(rain_fn_reverse_find(&xs, &missing) == -1);
    rain_fn_reorder(&xs);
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
        printf("%d ", (int)rain_fn_ordered(&xs));
        rain_fn_reorder(&xs);
        assert(rain_fn_ordered(&xs));
        for (unsigned i = 0; i < len; ++i) {
            int64_t found = rain_fn_find_key(&xs, &values[i]);
            assert((uint64_t)found < len && values[found] == values[i]);
        }
        int64_t probes[] = { INT64_MIN, -1, 0, 1, INT64_MAX };
        for (unsigned i = 0; i < 5; ++i) {
            bool present = false;
            for (unsigned j = 0; j < len; ++j) present |= values[j] == probes[i];
            int64_t found = rain_fn_find_key(&xs, &probes[i]);
            if (present) assert((uint64_t)found < len && values[found] == probes[i]);
            else assert(found == -1);
        }
        assert(xs.items == values && xs.len == len);
        for (unsigned i = 0; i < len; ++i) printf("%lld ", (long long)values[i]);
        assert(rain_fn_reverse_order(&xs));
        for (unsigned i = 0; i < len; ++i) {
            int64_t found = rain_fn_reverse_find(&xs, &values[i]);
            assert((uint64_t)found < len && values[found] == values[i]);
            printf("%lld ", (long long)values[i]);
        }
        putchar('\n');
    }
    return 0;
}
"""


def check_int_sort(td, compiler, stages, runtime, rainc):
    source = td / "int_sort.rain"
    source.write_text("module Order\n\n" + driver_module("Int") +
                      '\n\ntest "empty" { with var xs = try list_new(Int, 1) { sort_list(inout xs) } close list_free(take xs) }\n')
    generated = compare_execution(td, stages, compiler, runtime, source, (), [0])
    rng = random.Random(0x0D09)
    cases = [[2**63 - 1, -(2**63), 0, 1, -1, 2**63 - 1]]
    for n in (0, 1, 2, 3, 15, 16, 17, 31, 32, 33, 127, 256, 511, 1024, 4096):
        cases.extend([list(range(n)), list(reversed(range(n))), [5] * n,
                      [rng.randrange(-3, 4) for _ in range(n)],
                      [rng.randrange(-(2**63), 2**63) for _ in range(n)]])
    data = "".join(" ".join(map(str, [len(xs), *xs])) + "\n" for xs in cases)
    for binary, prefix in driver_binaries("Order", source, generated, INT_DRIVER, compiler, runtime, rainc):
        result = subprocess.run([binary], input=data, capture_output=True, text=True, timeout=15,
                                env=dict(os.environ, UBSAN_OPTIONS="halt_on_error=1"))
        assert result.returncode == 0, result.stderr[:1000]
        rows = result.stdout.splitlines()
        assert len(rows) == len(cases)
        for i, (row, xs) in enumerate(zip(rows, cases)):
            before, *actual = map(int, row.split())
            expected = sorted(xs)
            assert before == int(xs == expected) and actual == expected + expected[::-1], (prefix, i, len(xs))
    print("PASS ascending and descending sort, order checks and binary search on", len(cases), "Int lists")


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


ORDER_CLIENT = """module OrderClient

import std.Sort
import Policy

struct Row { label: Bytes, score: Int }

fn rank(a: read Row, b: read Row) -> Int {
    return Ord.cmp(read a.score, read b.score)
}

fn sort_count(xs: inout List(Row), count: inout Int, reverse: read Bool) -> Unit {
    Sort.sort_by(inout xs, |a, b| {
        count +%= 1
        if reverse {
            return rank(read b, read a)
        }
        return rank(read a, read b)
    })
}

fn check_rows(xs: read List(Row), cmp: fn(read Row, read Row) -> Int) -> Bool {
    let alias = cmp
    return Sort.is_sorted_by(read xs, |x, y| { return alias(read x, read y) })
}

fn pair(one: fn(read Int, read Int) -> Int, two: fn(read Int, read Int) -> Int) -> Int {
    return one(2, 1) +% two(3, 4)
}

fn reverse(cb: fn(read Int, read Int) -> Int, x: inout Int) -> Unit {
    x = cb(3, 1)
}

fn snapshot(n: Int, cb: fn(read Int, read Int) -> Int) -> Int {
    return cb(n, 2) +% n
}

fn ignored[T: Ord](x: read T) -> Int {
    return compare(read x, read x)
}

fn forward[Key: Ord](xs: inout List(Key), needle: read Key) -> Int {
    Sort.sort_list(inout xs)
    return Sort.binary_search(read xs, read needle)
}

fn compare[A: Ord](a: read A, b: read A) -> Int {
    return Ord.cmp(read a, read b)
}

fn first_match[A: Ord](xs: read List(A), needle: read A) -> Int {
    let n = list_len(read xs)
    var i = 0
    while i < n {
        if compare(read xs[i], read needle) == 0 {
            return i
        }
        i += 1
    }
    return -1
}

fn give_back[T: Ord](item: take T) -> T {
    return item
}

fn compare_again[T: Ord](a: read T, b: read T, again: Bool) -> Int {
    if again {
        return compare_again(read a, read b, false)
    }
    return compare(read a, read b)
}

fn sorted[T: Ord](xs: inout List(T)) -> Bool {
    Sort.sort_list(inout xs)
    return Sort.is_sorted(read xs)
}

test "one instance per type and function across modules" {
    var number = 0
    let offset = 11
    reverse(|a, b| { return a -% b +% offset }, inout number)
    expect_eq(number, 13)
    expect_eq(pair(|a, b| { return number +% a }, |a, b| { return number -% b }), 24)
    expect_eq(snapshot(number, |a, b| { number = b return a }), 26)
    expect_eq(number, 2)
    with var rows = try list_new(Row, 1) {
        _ = try list_push(inout rows, Row { label: "heap allocated label for the first row", score: 1 })
        _ = try list_push(inout rows, Row { label: "heap allocated label for the next row", score: 2 })
        var count = 0
        sort_count(inout rows, inout count, read true)
        expect(count > 0)
        expect(not check_rows(read rows, rank))
        let first = try list_get(read rows, 0)
        expect_eq(first.score, 2)
        let expected = "heap allocated label for the next row"
        expect(Sort.is_sorted_by(read rows, |x: read Row, y: read Row| -> Int {
            if Ord.cmp(read expected, read x.label) == 0 {
                return -1
            }
            return 1
        }))
        Sort.sort_by(inout rows, rank)
        expect(check_rows(read rows, rank))
        expect_eq(Sort.binary_search_by(read rows, read first, rank), 1)
    } close list_free(take rows)
    with var numbers = try list_new(Int, 1) {
        _ = try list_push(inout numbers, 18)
        _ = try list_push(inout numbers, -5)
        expect_eq(first_match(read numbers, read 18), 0)
        expect_eq(forward(inout numbers, read 18), 1)
        expect_eq(first_match(read numbers, read 18), 1)
        expect_eq(compare_again(read 5, read 2, true), 1)
        expect(sorted(inout numbers))
        expect_eq(forward(inout numbers, read 10), -1)
        Sort.sort_by(inout numbers, Policy.descending)
        expect_eq(try list_get(read numbers, 0), 18)
        expect(Sort.is_sorted_by(read numbers, Policy.descending))
    } close list_free(take numbers)
    with var names = try list_new(Bytes, 1) {
        let key = "this search key is on the heap"
        _ = try list_push(inout names, "this search key is on the heap")
        _ = try list_push(inout names, "abc")
        expect_eq(forward(inout names, read key), 1)
        expect(sorted(inout names))
        expect_eq(first_match(read names, read key), 1)
        expect_eq(compare(key, key), 0)
        let returned = give_back(take key)
        expect_eq(first_match(read names, read returned), 1)
    } close list_free(take names)
    with var flags = try list_new(Bool, 1) {
        _ = try list_push(inout flags, true)
        _ = try list_push(inout flags, false)
        expect_eq(forward(inout flags, read true), 1)
        expect(sorted(inout flags))
    } close list_free(take flags)
    with var floats = try list_new(Float64, 1) {
        let nan = 0.0 / 0.0
        _ = try list_push(inout floats, nan)
        _ = try list_push(inout floats, -0.0)
        _ = try list_push(inout floats, 2.0)
        expect_eq(forward(inout floats, read nan), 2)
        expect_eq(forward(inout floats, read 0.0), 0)
        expect(sorted(inout floats))
    } close list_free(take floats)
    expect_eq(compare(str_slice("abc"), str_slice("abcd")), -1)
}
"""


def check_templates(td, stages, compiler, runtime):
    policy = td / "policy.rain"
    policy.write_text("""module Policy

pub fn descending(a: read Int, b: read Int) -> Int {
    return Ord.cmp(read b, read a)
}

fn hidden(a: read Int, b: read Int) -> Int { return 0 }
""")
    deps = ("--dep", policy, "--dep", SORT)
    client = td / "order_client.rain"
    client.write_text(ORDER_CLIENT)
    code = compare_execution(td, stages, compiler, runtime, client, deps, [0])
    names = re.findall(rb"^static [^\n]+ rain_inst_\d+_(\w+)\([^\n]*\) \{$", code, re.M)
    for name in (b"sort_list", b"is_sorted", b"binary_search", b"forward", b"sorted"):
        assert names.count(name) == 4, names
    assert b"ignored" not in names and names.count(b"compare") == 3, names
    assert names.count(b"compare_again") == 1 and names.count(b"first_match") == 2, names
    print("PASS imported generic ordering on Int, Bytes, Bool and Float64 with instance reuse")
    for invalid in ("Policy.hidden", "Policy.absent", "Absent.descending"):
        client.write_text(ORDER_CLIENT.replace("Policy.descending", invalid))
        check_error(stages, client, "R301", deps)
    check_generic_errors(td, stages, SORT)
    check_comparator_errors(td, stages)


def check_generic_errors(td, stages, module):
    path = td / "broken_order.rain"
    prelude = """module BrokenOrder
import std.Sort

struct Key { n: Int }

fn compare[K: Ord](a: read K, b: read K) -> Int {
    return Ord.cmp(read a, read b)
}

fn unused[V: Ord]() -> Int { return 0 }

fn bad[r](xs: inout List(Int), keys: inout List(Key), borrowed: Slice(r)) -> Unit {
    var i = 1
    let key = Key { n: 3 }
"""
    cases = [
        ("R303", "compare(read i, read true)"),
        ("R303", "compare(read borrowed, read borrowed)"),
        ("R303", 'compare(read str_slice("x"), read borrowed)'),
        ("R303", "unused()"),
        ("R303", "Sort.is_sorted(read i)"),
        ("R303", 'Sort.binary_search(read xs, read "wrong")'),
        ("R309", "compare(read i)"),
        ("R309", "Sort.is_sorted(read xs, read xs)"),
        ("R310", "compare(inout i, read 1)"),
        ("R310", "compare(take i, read 1)"),
        ("R310", "Sort.sort_list(read xs)"),
        ("R310", "Sort.is_sorted(inout xs)"),
        ("R315", "compare(read key, read key)"),
        ("R315", "compare(read (), read ())"),
        ("R315", "Sort.sort_list(inout keys)"),
        ("R315", "Sort.binary_search(read keys, read key)"),
    ]
    for code, call in cases:
        path.write_text(prelude + "    _ = " + call + "\n}\n")
        check_error(stages, path, code, ("--dep", module))
    bodies = [
        ("R002", "fn f[T: Ord](x: read T) -> Int { return }"),
        ("R002", "fn f[T: Ord](x: read T) -> Int { let k = return }"),
        ("R315", "fn f[T: Missing](x: read T) -> Int { return 0 }"),
        ("R303", "fn f[T: Ord](x: read T) -> Int { return x }\n"
                 "fn g() -> Int { return f(read false) }"),
        ("R106", "fn f[T: Ord](x: read T) -> T { return x }\n"
                 'fn g() -> Bytes { return f(read "hello") }'),
        ("R206", "fn f[T: Ord](x: take T) -> T { return x }\n"
                 'fn g() -> Bytes { let x = "moved" let y = f(take x) return x }'),
    ]
    for code, body in bodies:
        path.write_text("module BrokenOrder\n" + body + "\n")
        check_error(stages, path, code)
    print("PASS generic inference, modes, constraints, bodies and lifetimes on",
          len(cases) + len(bodies), "invalid programs")


def check_comparator_errors(td, stages):
    path = td / "bad_comparator.rain"
    prelude = """module BadComparator
import std.Sort

fn cmp(a: read Int, b: read Int) -> Int { return 0 }
fn by_value(a: Int, b: Int) -> Int { return 0 }
fn wrong(a: read Bool, b: read Bool) -> Int { return 0 }
fn boolean(a: read Int, b: read Int) -> Bool { return false }
fn unary(a: Int) -> Int { return a }
fn noisy(a: read Int, b: read Int) -> Int with Stdio { return 0 }

fn reverse(cb: fn(read Int, read Int) -> Int, x: inout Int) -> Unit {}
fn pair(one: fn(read Int, read Int) -> Int, two: fn(read Int, read Int) -> Int) -> Unit {}
fn borrow(x: read Int, cb: fn(read Int, read Int) -> Int) -> Unit {}

fn bad(xs: inout List(Int), i: inout Int, cb: fn(read Int, read Int) -> Int) -> Unit {
    let x = 1
"""
    callbacks = [
        ("R303", "by_value"),
        ("R303", "wrong"),
        ("R303", "boolean"),
        ("R303", "unary"),
        ("R501", "noisy"),
        ("R301", "missing"),
        ("R303", "2"),
        ("R310", "read cmp"),
        ("R002", "|a, a| { return a }"),
        ("R309", "|a| { return a }"),
        ("R309", "|a, b, c| { return a }"),
        ("R303", "|a: read Bool, b: read Bool| { return 1 }"),
        ("R303", "|a, b| -> Bool { return false }"),
        ("R303", "|a, b| { return true }"),
        ("R311", "|a, b| { _ = a }"),
        ("R503", "|a, b| { return a - b }"),
        ("R503", "|a, b| { i += 1 return 0 }"),
        ("R107", "|a, b| { return list_len(read xs) }"),
        ("R302", "|a, b| { x = 3 return x }"),
        ("R302", "|a, b| { a = 3 return a }"),
    ]
    cases = [(code, f"Sort.sort_by(inout xs, {expr})") for code, expr in callbacks]
    cases.extend([
        ("R105", "var alias = cb"),
        ("R107", "reverse(|a, b| { return i }, inout i)"),
        ("R107", "pair(|a, b| { i = 1 return a }, |a, b| { i = 2 return b })"),
        ("R107", "borrow(read i, |a, b| { i = 2 return b })"),
        ("R309", "_ = cb(1)"),
        ("R303", "_ = cb(1, true)"),
        ("R310", "_ = cb(inout i, read i)"),
        ("R503", "var k = 1\n    Sort.sort_by(inout xs, |a, b| { k = -1 return 1 })\n    _ = k - 1"),
    ])
    for code, call in cases:
        path.write_text(prelude + "    " + call + "\n}\n")
        check_error(stages, path, code, ("--dep", SORT))
    print("PASS comparator signature, effect, capture and call diagnostics on",
          len(cases), "invalid programs")


CLOCK = r'''module ClockTests

test "deterministic clock and signed integers" {
    handle Clock with MockClock {
        let start = clock_now_ms()
        clock_tick(37)
        expect_eq(clock_now_ms() -% start, 37)
        clock_tick(9223372036854775807)
        expect_eq(clock_now_ms(), 9223372036854775807)
        clock_tick(-9223372036854775807 -% 1)
        expect_eq(clock_now_ms(), 0)
    }
    expect_eq(try slice_parse_int(str_slice("-9223372036854775808")), -9223372036854775807 -% 1)
    expect_eq(try slice_parse_int(str_slice("9223372036854775807")), 9223372036854775807)
    expect_eq(unwrap_err_or(slice_parse_int(str_slice("9223372036854775808")), 0), 2)
    expect_eq(unwrap_err_or(slice_parse_int(str_slice("-9223372036854775809")), 0), 2)
    expect_eq(unwrap_err_or(slice_parse_int(str_slice("1\0")), 0), 1)
}
'''


def closure_checksum(count):
    mask = (1 << 64) - 1
    seed = 123456789
    values = []
    for _ in range(count):
        seed = (seed * 6364136223846793005 + 1442695040888963407) & mask
        values.append(seed if seed < 1 << 63 else seed - (1 << 64))
    checksum = 0
    for value in sorted(values, key=lambda x: x ^ 1431655765):
        checksum = ((checksum * 1099511628211) ^ value) & mask
    return checksum if checksum < 1 << 63 else checksum - (1 << 64)


def check_closure_example(td, stages, compiler, runtime):
    source = ROOT / "examples/v07b_closure_spec.rain"
    deps = ("--dep", SORT)
    compare_execution(td, stages, compiler, runtime, source, deps, [0])
    binary = td / "closure_example"
    c = binary.with_suffix(".c")
    generated = []
    env = dict(os.environ, RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
    checksums = {count: closure_checksum(count) for count in (1, 4096, 200000)}
    for stage in (None, *stages):
        if stage is None:
            subprocess.run([*CLI, "build", "--sanitize", source, "-o", binary], check=True, timeout=60)
        else:
            subprocess.run([stage, "emit", *deps, source, c], check=True, timeout=30)
            generated.append(c.read_bytes())
            compile_sanitized(compiler, runtime, c, binary)
        for count, expected in checksums.items():
            args = [] if count == 200000 else [str(count)]
            run = subprocess.run([binary, *args], env=env, capture_output=True, check=True, timeout=30)
            elapsed, checksum = map(int, run.stdout.splitlines())
            assert elapsed >= 0 and checksum == expected, (stage, count, run)
        for args, code in [(["no"], 1), (["9223372036854775808"], 2), (["1", "2"], 1)]:
            run = subprocess.run([binary, *args], env=env, capture_output=True, timeout=10)
            assert run.returncode == code and not run.stdout and not run.stderr, (stage, args, run)
    assert generated[0] == generated[1]
    clock = td / "clock.rain"
    clock.write_text(CLOCK)
    compare_execution(td, stages, compiler, runtime, clock, (), [0])
    for code, effect, call in [
        ("R501", "", "clock_now_ms()"),
        ("R501", "", "clock_tick(10)"),
        ("R309", " with Clock", "clock_tick()"),
        ("R309", " with Clock", "clock_now_ms(1)"),
        ("R303", " with Clock", "clock_tick(false)"),
        ("R303", "", "slice_parse_int()"),
        ("R303", "", 'slice_parse_int("42")'),
    ]:
        clock.write_text("module BadClock\nfn bad() -> Unit" + effect + " {\n    _ = " + call + "\n}\n")
        check_error(stages, clock, code)
    print("PASS v0.7b closure example, independent sort checksums, mock clock and integer boundaries")
