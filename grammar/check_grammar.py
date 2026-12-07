import pathlib
import shutil
import subprocess
import sys


ROOT = pathlib.Path(__file__).resolve().parent
BUILD = pathlib.Path("/tmp/rain-grammar-build")


def find_bison() -> str:
    hb = pathlib.Path("/opt/homebrew/opt/bison/bin/bison")
    if hb.is_file():
        return str(hb)
    found = shutil.which("bison")
    if not found:
        raise RuntimeError("GNU Bison 3.8+ not found")
    return found


def main() -> int:
    if BUILD.exists():
        shutil.rmtree(BUILD)
    BUILD.mkdir(parents=True, exist_ok=True)
    bison = find_bison()
    tab_c = BUILD / "rain.tab.c"
    tab_h = BUILD / "rain.tab.h"
    bin_path = BUILD / "rain_grammar"

    b_cmd = [
        bison,
        "-Werror",
        "-Wcounterexamples",
        f"--header={tab_h}",
        "-o",
        str(tab_c),
        str(ROOT / "rain.y"),
    ]
    bres = subprocess.run(b_cmd, text=True, capture_output=True)
    if bres.returncode != 0:
        print("FAIL [Bison LR(1)]:")
        print(bres.stdout)
        print(bres.stderr)
        return 1
    print("PASS [Bison LR(1)] 0 shift/reduce, 0 reduce/reduce conflicts")

    c_cmd = [
        "clang",
        "-std=c17",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-I",
        str(BUILD),
        str(tab_c),
        str(ROOT / "lex.c"),
        "-o",
        str(bin_path),
    ]
    cres = subprocess.run(c_cmd, text=True, capture_output=True)
    if cres.returncode != 0:
        print("FAIL [C17 compile]:", cres.stderr)
        return 1
    print("PASS [C17 compile] clean under -Wall -Wextra -Werror")

    failures = 0
    accept_dir = ROOT / "fixtures" / "accept"
    reject_dir = ROOT / "fixtures" / "reject"
    for p in sorted(accept_dir.glob("*.rain")):
        r = subprocess.run([str(bin_path), str(p)], text=True, capture_output=True)
        if r.returncode != 0:
            failures += 1
            print(f"FAIL accept/{p.name}: {r.stderr.strip()}")
        else:
            print(f"PASS accept/{p.name}")
    for sub in ("examples", "stage1", "std"):
        sub_dir = ROOT.parent / sub
        if sub_dir.is_dir():
            for p in sorted(sub_dir.rglob("*.rain")):
                rel = p.relative_to(sub_dir).as_posix()
                r = subprocess.run([str(bin_path), str(p)], text=True, capture_output=True)
                if r.returncode != 0:
                    failures += 1
                    print(f"FAIL {sub}/{rel}: {r.stderr.strip()}")
                else:
                    print(f"PASS {sub}/{rel}")
    for p in sorted(reject_dir.glob("*.rain")):
        r = subprocess.run([str(bin_path), str(p)], text=True, capture_output=True)
        if r.returncode == 0:
            failures += 1
            print(f"FAIL reject/{p.name}: unexpectedly accepted")
        else:
            print(f"PASS reject/{p.name} ({r.stderr.strip().splitlines()[0]})")
    inline_rejects = [
        ("method_call_expr", "module T\nfn main() -> Int { let x = 1\n return x.foo(2) }\n"),
        ("upper_call_expr", "module T\nfn main() -> Int { return Foo(1) }\n"),
        ("postfix_dot_upper", "module T\nfn main() -> Int { let x = 1\n return x.Bar }\n"),
        ("empty_module", "module Empty\n"),
        (
            "try_non_call_stmt",
            "module T\nfn main() -> Result(Int, Int) { try -1\n return ok(0) }\n",
        ),
        ("bad_str_escape", "module T\nfn main() -> Int { let s = \"a\\qb\"\n return 0 }\n"),
    ]
    for rname, rsrc in inline_rejects:
        rp = BUILD / f"{rname}.rain"
        rp.write_text(rsrc)
        r = subprocess.run([str(bin_path), str(rp)], text=True, capture_output=True)
        if r.returncode == 0:
            failures += 1
            print(f"FAIL inline_reject/{rname}: unexpectedly accepted")
        else:
            print(f"PASS inline_reject/{rname}")
    shutil.rmtree(BUILD, ignore_errors=True)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
