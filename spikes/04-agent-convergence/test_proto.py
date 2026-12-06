import sys
from typing import List, Tuple
from rain_proto import check_source


POSITIVE_CASES: List[Tuple[str, str]] = [
    (
        "inferred_region_zero_copy_return",
        """
struct RequestView[r] { method: Slice(r), path: Slice(r) }
extern fn slice_bytes[r](buf: read[r] Bytes, start: Int, len: Int) -> Slice(r)
extern fn slice_len[r](s: Slice(r)) -> Int
extern fn mk_bytes() -> Bytes

fn parse_request[r](buf: read[r] Bytes) -> Result(RequestView(r), Int) {
    let m = slice_bytes(read buf, 0, 3)
    let p = slice_bytes(read buf, 4, 8)
    return ok(RequestView { method: m, path: p })
}

fn handle_buf() -> Result(Int, Int) {
    let raw = mk_bytes()
    let view = try parse_request(read raw)
    return ok(slice_len(view.method))
}
""",
    ),
    (
        "inferred_region_branded_arena_handles",
        """
arena struct Node { v: Int }
extern fn arena_new() -> Arena(Node)
extern fn arena_free(a: take Arena(Node)) -> Unit
extern fn arena_push[r](a: inout[r] Arena(Node), v: Int) -> Handle(Node, r)
extern fn arena_get[r](a: read[r] Arena(Node), h: Handle(Node, r)) -> Int

fn build_and_read() -> Int {
    with a = arena_new() {
        let h = arena_push(inout a, 42)
        return arena_get(read a, h)
    } close arena_free(a)
}
""",
    ),
    (
        "boc_and_effects_and_scope",
        """
struct Account { bal: Int }
struct Graph { n: Int }
extern fn debit_credit(a: inout Account, b: inout Account) -> Unit
extern fn walk_graph(g: read Graph) -> Unit
extern fn net_read(fd: Int) -> Bytes with Net

fn serve(fd: Int) -> Bytes with Net {
    return net_read(fd)
}

fn main_app(fd: Int, a: Cown(Account), b: Cown(Account), g: Graph) -> Unit {
    handle Net with IoUring {
        let _b = serve(fd)
    }
    when (a, b) {
        debit_credit(inout a, inout b)
    }
    scope {
        spawn [g] {
            walk_graph(read g)
        }
        spawn [g] {
            walk_graph(read g)
        }
    }
}
""",
    ),
    (
        "arena_handle_allows_inout_mutation",
        """
arena struct Node { v: Int }
extern fn arena_new() -> Arena(Node)
extern fn arena_free(a: take Arena(Node)) -> Unit
extern fn arena_push[r](a: inout[r] Arena(Node), v: Int) -> Handle(Node, r)
extern fn arena_link[r](a: inout[r] Arena(Node), x: Handle(Node, r), y: Handle(Node, r)) -> Int

fn build_cycle() -> Int {
    with a = arena_new() {
        let h1 = arena_push(inout a, 1)
        let h2 = arena_push(inout a, 2)
        return arena_link(inout a, h1, h2)
    } close arena_free(a)
}
""",
    ),
]


NEGATIVE_CASES: List[Tuple[str, str, str]] = [
    (
        "move_arena_while_handle_live",
        "R106",
        """
arena struct Node { v: Int }
extern fn arena_new() -> Arena(Node)
extern fn arena_free(a: take Arena(Node)) -> Unit
extern fn arena_push[r](a: inout[r] Arena(Node), v: Int) -> Handle(Node, r)

fn bad() -> Unit {
    var a = arena_new()
    let h = arena_push(inout a, 1)
    arena_free(take a)
}
""",
    ),
    (
        "wrong_arena_handle_inferred",
        "R109",
        """
arena struct Node { v: Int }
extern fn arena_new() -> Arena(Node)
extern fn arena_free(a: take Arena(Node)) -> Unit
extern fn arena_push[r](a: inout[r] Arena(Node), v: Int) -> Handle(Node, r)
extern fn arena_get[r](a: read[r] Arena(Node), h: Handle(Node, r)) -> Int

fn bad() -> Int {
    with a1 = arena_new() {
        with a2 = arena_new() {
            let h1 = arena_push(inout a1, 10)
            return arena_get(read a2, h1)
        } close arena_free(a2)
    } close arena_free(a1)
}
""",
    ),
    (
        "escaping_local_region_view",
        "R105",
        """
struct View[r] { s: Slice(r) }
extern fn mk_bytes() -> Bytes
extern fn slice_bytes[r](buf: read[r] Bytes, a: Int, b: Int) -> Slice(r)

fn bad[ro]() -> View(ro) {
    let b = mk_bytes()
    let s = slice_bytes(read b, 0, 2)
    return View { s: s }
}
""",
    ),
    (
        "linear_leak_on_try",
        "R201",
        """
linear struct File { fd: Int }
extern fn open_f() -> File
extern fn close_f(f: take File) -> Unit
extern fn fail_op() -> Result(Int, Int)

fn bad() -> Result(Int, Int) {
    let f = open_f()
    let n = try fail_op()
    close_f(take f)
    return ok(n)
}
""",
    ),
    (
        "linear_branch_mismatch",
        "R203",
        """
linear struct Tx { id: Int }
extern fn tx_new() -> Tx
extern fn tx_commit(t: take Tx) -> Unit

fn bad(ok_flag: Bool) -> Unit {
    let tx = tx_new()
    if ok_flag {
        tx_commit(take tx)
    } else {
        let x = 1
    }
}
""",
    ),
    (
        "use_after_move",
        "R206",
        """
struct Buf { cap: Int }
extern fn mk() -> Buf
extern fn drop_b(b: take Buf) -> Unit

fn bad() -> Unit {
    let b = mk()
    drop_b(take b)
    drop_b(take b)
}
""",
    ),
    (
        "inout_aliasing_conflict",
        "R107",
        """
struct Buf { cap: Int }
extern fn mk() -> Buf
extern fn swap(a: inout Buf, b: inout Buf) -> Unit

fn bad() -> Unit {
    var b = mk()
    swap(inout b, inout b)
}
""",
    ),
    (
        "mutate_while_view_active",
        "R103",
        """
extern fn mk_bytes() -> Bytes
extern fn slice_bytes[r](b: read[r] Bytes, a: Int, c: Int) -> Slice(r)

fn bad() -> Unit {
    var b = mk_bytes()
    let s = slice_bytes(read b, 0, 1)
    b = mk_bytes()
}
""",
    ),
    (
        "send_region_view_across_thread",
        "R108",
        """
extern fn mk_bytes() -> Bytes
extern fn slice_bytes[r](b: read[r] Bytes, a: Int, c: Int) -> Slice(r)
extern fn spawn_send[r](x: Slice(r)) -> Unit

fn bad() -> Unit {
    let b = mk_bytes()
    let s = slice_bytes(read b, 0, 1)
    spawn_send(s)
}
""",
    ),
    (
        "boc_duplicate_cown",
        "R401",
        """
struct Account { bal: Int }
extern fn touch(a: inout Account, b: inout Account) -> Unit

fn bad(a: Cown(Account)) -> Unit {
    when (a, a) {
        touch(inout a, inout a)
    }
}
""",
    ),
    (
        "boc_capture_outer_var",
        "R402",
        """
struct Account { bal: Int }
extern fn use_pair(a: inout Account, b: read Bytes) -> Unit

fn bad(a: Cown(Account), raw: Bytes) -> Unit {
    when (a) {
        use_pair(inout a, read raw)
    }
}
""",
    ),
    (
        "boc_blocking_lock_inside_when",
        "R403",
        """
struct Account { bal: Int }
fn bad(a: Cown(Account), m: Int) -> Unit {
    when (a) {
        lock(m)
    }
}
""",
    ),
    (
        "scope_data_race",
        "R404",
        """
struct Graph { n: Int }
extern fn work(g: read Graph) -> Unit

fn bad(g: Graph) -> Unit {
    scope {
        spawn [var g] {
            work(read g)
        }
        spawn [g] {
            work(read g)
        }
    }
}
""",
    ),
    (
        "unhandled_panic_effect",
        "R501",
        """
extern fn div_unchecked(a: Int, b: Int) -> Int with Panic

fn panic_free_math(a: Int, b: Int) -> Int {
    return div_unchecked(a, b)
}
""",
    ),
]


def main() -> int:
    fails = 0
    for name, src in POSITIVE_CASES:
        diags = check_source(src)
        if diags:
            fails += 1
            print(f"FAIL pos/{name}: {diags}")
        else:
            print(f"PASS pos/{name}")
    for name, code, src in NEGATIVE_CASES:
        diags = check_source(src)
        codes = {d.code for d in diags}
        if code in codes:
            print(f"PASS neg/{name} -> {code}")
        else:
            fails += 1
            print(f"FAIL neg/{name}: expected {code}, got {diags}")
    print(f"\nSUMMARY: {len(POSITIVE_CASES)} positive + {len(NEGATIVE_CASES)} negative, failures={fails}")
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
