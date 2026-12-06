import pathlib
import subprocess
import sys
from typing import Dict, List, Tuple
from checker_a import check_source_a
from checker_b import check_source_b
from syntax import tokenize


ROOT = pathlib.Path(__file__).resolve().parent


REJECT_CASES_A: List[Tuple[str, str, str]] = [
    (
        "use_after_move",
        "A206",
        """
struct Buf { cap: Int }
extern fn mk() -> Buf
extern fn drop_buf(b: take Buf) -> Unit
fn bad() -> Unit {
    let b = mk()
    drop_buf(take b)
    drop_buf(take b)
}
""",
    ),
    (
        "forgotten_linear_resource",
        "A201",
        """
linear struct File { fd: Int }
extern fn open_f() -> File
fn bad() -> Unit {
    let f = open_f()
}
""",
    ),
    (
        "linear_leak_on_try_early_return",
        "A201",
        """
linear struct File { fd: Int }
extern fn open_f() -> File
extern fn close_f(f: take File) -> Unit
extern fn might_fail() -> Result(Int, Int)
fn bad() -> Result(Int, Int) {
    let f = open_f()
    let x = try might_fail()
    close_f(take f)
    return ok(x)
}
""",
    ),
    (
        "linear_branch_mismatch",
        "A203",
        """
linear struct File { fd: Int }
extern fn open_f() -> File
extern fn close_f(f: take File) -> Unit
fn bad(flag: Bool) -> Unit {
    let f = open_f()
    if flag {
        close_f(take f)
    } else {
        let x = 1
    }
}
""",
    ),
    (
        "alias_inout_inout",
        "A107",
        """
struct Buf { cap: Int }
extern fn mk() -> Buf
extern fn swap_buf(a: inout Buf, b: inout Buf) -> Unit
fn bad() -> Unit {
    var b = mk()
    swap_buf(inout b, inout b)
}
""",
    ),
    (
        "alias_inout_read",
        "A107",
        """
struct Buf { cap: Int }
extern fn mk() -> Buf
extern fn copy_into(dst: inout Buf, src: read Buf) -> Unit
fn bad() -> Unit {
    var b = mk()
    copy_into(inout b, read b)
}
""",
    ),
    (
        "escape_local_view_via_return",
        "A102",
        """
local struct View { s: Slice }
extern fn mk_bytes() -> Bytes
extern fn slice_of(b: read Bytes) -> Slice
fn bad() -> View {
    let b = mk_bytes()
    let v = View { s: slice_of(read b) }
    return v
}
""",
    ),
    (
        "store_local_in_global_struct",
        "A101",
        """
struct Holder { v: Slice }
fn noop() -> Unit {
    let x = 0
}
""",
    ),
    (
        "mutate_owner_while_local_view_live",
        "A103",
        """
local struct View { s: Slice }
extern fn mk_bytes() -> Bytes
extern fn slice_of(b: read Bytes) -> Slice
fn bad() -> Unit {
    var b = mk_bytes()
    let v = View { s: slice_of(read b) }
    b = mk_bytes()
}
""",
    ),
    (
        "send_local_view_across_thread",
        "A108",
        """
local struct View { s: Slice }
extern fn mk_bytes() -> Bytes
extern fn slice_of(b: read Bytes) -> Slice
extern fn spawn_send(x: read View) -> Unit
fn bad() -> Unit {
    let b = mk_bytes()
    let v = View { s: slice_of(read b) }
    spawn_send(read v)
}
""",
    ),
]


REJECT_CASES_B: List[Tuple[str, str, str]] = [
    (
        "use_after_move",
        "B206",
        """
struct Buf { cap: Int }
extern fn mk() -> Buf
extern fn drop_buf(b: Buf) -> Unit
fn bad() -> Unit {
    let b = mk()
    drop_buf(b)
    drop_buf(b)
}
""",
    ),
    (
        "forgotten_linear_resource",
        "B201",
        """
linear struct File { fd: Int }
extern fn open_f() -> File
fn bad() -> Unit {
    let f = open_f()
}
""",
    ),
    (
        "linear_leak_on_try_early_return",
        "B201",
        """
linear struct File { fd: Int }
extern fn open_f() -> File
extern fn close_f(f: File) -> Unit
extern fn might_fail() -> Result(Int, Int)
fn bad() -> Result(Int, Int) {
    let f = open_f()
    let x = try might_fail()
    close_f(f)
    return ok(x)
}
""",
    ),
    (
        "linear_branch_mismatch",
        "B203",
        """
linear struct File { fd: Int }
extern fn open_f() -> File
extern fn close_f(f: File) -> Unit
fn bad(flag: Bool) -> Unit {
    let f = open_f()
    if flag {
        close_f(f)
    } else {
        let x = 1
    }
}
""",
    ),
    (
        "alias_double_mut_borrow",
        "B107",
        """
struct Buf { cap: Int }
extern fn mk() -> Buf
fn bad() -> Unit {
    var b = mk()
    borrow_mut b as m1 in r1 {
        borrow_mut b as m2 in r2 {
            let x = 1
        }
    }
}
""",
    ),
    (
        "alias_mut_and_read_borrow",
        "B107",
        """
struct Buf { cap: Int }
extern fn mk() -> Buf
fn bad() -> Unit {
    var b = mk()
    borrow_mut b as m1 in r1 {
        borrow b as s1 in r2 {
            let x = 1
        }
    }
}
""",
    ),
    (
        "escape_local_region_via_return",
        "B105",
        """
struct View[r] { b: Ref(Bytes, r) }
extern fn mk_bytes() -> Bytes
fn bad[ro]() -> View(ro) {
    let b = mk_bytes()
    borrow b as br in rl {
        return View[rl] { b: br }
    }
}
""",
    ),
    (
        "store_local_region_in_outer_var",
        "B104",
        """
extern fn mk_bytes() -> Bytes
fn bad[ro](init: Ref(Bytes, ro)) -> Unit {
    var slot = init
    let b = mk_bytes()
    borrow b as br in rl {
        slot = br
    }
}
""",
    ),
    (
        "move_owner_while_borrowed",
        "B108",
        """
struct Buf { cap: Int }
extern fn mk() -> Buf
extern fn drop_buf(b: Buf) -> Unit
fn bad() -> Unit {
    let b = mk()
    borrow b as br in r {
        drop_buf(b)
    }
}
""",
    ),
    (
        "send_region_ref_across_thread",
        "B110",
        """
extern fn mk_bytes() -> Bytes
extern fn spawn_send[r](x: Ref(Bytes, r)) -> Unit
fn bad() -> Unit {
    let b = mk_bytes()
    borrow b as br in r {
        spawn_send[r](br)
    }
}
""",
    ),
    (
        "wrong_arena_handle_compile_time_catch",
        "B303",
        """
arena struct Node { v: Int }
extern fn mk_arena() -> Arena(Node)
extern fn free_arena(a: Arena(Node)) -> Unit
extern fn push_node[r](a: MutRef(Arena(Node), r), v: Int) -> Handle(Node, r)
extern fn read_node[r](a: MutRef(Arena(Node), r), h: Handle(Node, r)) -> Int
fn bad() -> Int {
    with a1 = mk_arena() {
        with a2 = mk_arena() {
            borrow_mut a1 as r1a in r1 {
                borrow_mut a2 as r2a in r2 {
                    let h1 = push_node[r1](r1a, 42)
                    return read_node[r2](r2a, h1)
                }
            }
        } close free_arena(a2)
    } close free_arena(a1)
}
""",
    ),
    (
        "alias_reborrow_same_mutref",
        "B107",
        """
struct Buf { cap: Int }
extern fn mk() -> Buf
extern fn swap_mut[r](a: MutRef(Buf, r), b: MutRef(Buf, r)) -> Unit
fn bad() -> Unit {
    var b = mk()
    borrow_mut b as m in r {
        swap_mut[r](m, m)
    }
}
""",
    ),
]


WRONG_ARENA_A = """
arena struct Node { v: Int }
extern fn mk_arena() -> Arena(Node)
extern fn free_arena(a: take Arena(Node)) -> Unit
extern fn push_node(a: inout Arena(Node), v: Int) -> Handle(Node)
extern fn read_node(a: read Arena(Node), h: Handle(Node)) -> Int
fn sneaky() -> Int {
    with a1 = mk_arena() {
        with a2 = mk_arena() {
            let h1 = push_node(inout a1, 42)
            return read_node(read a2, h1)
        } close free_arena(a2)
    } close free_arena(a1)
}
"""


def count_annotations(source: str, variant: str) -> Dict[str, int]:
    toks = [t for t in tokenize(source) if t.kind != "EOF"]
    if variant == "A":
        ann = sum(1 for t in toks if t.kind in ("read", "inout", "take", "local"))
    else:
        ann = sum(
            1
            for t in toks
            if t.kind in ("borrow", "borrow_mut", "as", "in", "[", "]")
            or t.value in ("Ref", "MutRef")
        )
    return {"tokens": len(toks), "annotations": ann}


def main() -> int:
    failures = 0
    print("=== POSITIVE WORKLOADS ===")
    metrics: Dict[str, Dict[str, Dict[str, int]]] = {"A": {}, "B": {}}
    for variant, checker, folder in [
        ("A", check_source_a, ROOT / "workloads" / "variant_a"),
        ("B", check_source_b, ROOT / "workloads" / "variant_b"),
    ]:
        for path in sorted(folder.glob("*.rain")):
            src = path.read_text()
            diags = checker(src)
            metrics[variant][path.name] = count_annotations(src, variant)
            if diags:
                failures += 1
                print(f"FAIL [{variant}] {path.name}:")
                for d in diags:
                    print(f"  {d.code} line {d.line}: {d.message}")
            else:
                m = metrics[variant][path.name]
                print(f"PASS [{variant}] {path.name} (tokens={m['tokens']}, annotations={m['annotations']})")

    print("\n=== NEGATIVE SAFETY REJECTION TESTS ===")
    for variant, checker, cases in [
        ("A", check_source_a, REJECT_CASES_A),
        ("B", check_source_b, REJECT_CASES_B),
    ]:
        for name, expected_code, src in cases:
            diags = checker(src)
            codes = {d.code for d in diags}
            if expected_code in codes:
                print(f"PASS [{variant}] reject/{name} -> {expected_code}")
            else:
                failures += 1
                print(f"FAIL [{variant}] reject/{name}: expected {expected_code}, got {diags}")

    print("\n=== HONEST DIFFERENTIAL GAP CHECK (WRONG-ARENA HANDLE) ===")
    wrong_a = check_source_a(WRONG_ARENA_A)
    if not wrong_a:
        print("CONFIRMED GAP [A]: wrong-arena Handle(Node) compiles in Variant A (requires runtime arena-id/generation check)")
    else:
        failures += 1
        print(f"UNEXPECTED [A]: {wrong_a}")

    print("\n=== LEAN 4 FORMAL PROOF VERIFICATION ===")
    lean_specs = [
        (
            "A",
            ROOT / "lean" / "VariantA.lean",
            [
                "RainSpike1A.return_never_escapes_local",
                "RainSpike1A.local_view_deref_safe",
                "RainSpike1A.consume_frees_linear_without_leak",
                "RainSpike1A.preservation",
            ],
        ),
        (
            "B",
            ROOT / "lean" / "VariantB.lean",
            [
                "RainSpike1B.region_pop_preserves_outer_values",
                "RainSpike1B.region_deref_always_alive",
                "RainSpike1B.wrong_arena_handle_impossible",
                "RainSpike1B.borrow_then_pop_restores_linear_consumption",
            ],
        ),
    ]
    lean_loc: Dict[str, int] = {}
    for variant, lpath, thms in lean_specs:
        raw = lpath.read_text()
        lean_loc[variant] = len(raw.splitlines())
        script = raw + "\n" + "\n".join(f"#print axioms {t}" for t in thms) + "\n"
        res = subprocess.run(["lean", "--stdin"], input=script, text=True, capture_output=True)
        if res.returncode != 0 or "sorryAx" in res.stdout:
            failures += 1
            print(f"FAIL [{variant}] Lean proof {lpath.name}:")
            print(res.stdout)
            print(res.stderr)
        else:
            print(f"PASS [{variant}] {lpath.name} ({lean_loc[variant]} LOC, {len(thms)} theorems, 0 sorry)")

    loc_a = len((ROOT / "checker_a.py").read_text().splitlines())
    loc_b = len((ROOT / "checker_b.py").read_text().splitlines())
    tot_a_tok = sum(v["tokens"] for v in metrics["A"].values())
    tot_a_ann = sum(v["annotations"] for v in metrics["A"].values())
    tot_b_tok = sum(v["tokens"] for v in metrics["B"].values())
    tot_b_ann = sum(v["annotations"] for v in metrics["B"].values())
    print("\n=== SUMMARY METRICS ===")
    print(f"Checker LOC:   Variant A = {loc_a}, Variant B = {loc_b}")
    print(f"Lean 4 LOC:    Variant A = {lean_loc['A']}, Variant B = {lean_loc['B']}")
    print(f"Workload Size: Variant A = {tot_a_tok} tokens ({tot_a_ann} safety annotations)")
    print(f"Workload Size: Variant B = {tot_b_tok} tokens ({tot_b_ann} safety annotations)")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
