import argparse
import json
import os
import pathlib
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from typing import Any, Dict, List, Optional, Tuple

sys.dont_write_bytecode = True

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent
CORPUS_DIR = REPO_ROOT / "benchmarks" / "ax_corpus"
TASKS_PATH = CORPUS_DIR / "tasks.json"
RAIN_PY = REPO_ROOT / "tools" / "rain.py"
RAIN_BIN = REPO_ROOT / "bin" / "rain"


def est_tokens(text: str) -> int:
    return (len(text.encode("utf-8")) + 3) // 4


def run_cli(
    args: List[str],
    env: Dict[str, str],
    *,
    use_bin: bool = False,
    stdin_text: Optional[str] = None,
    cwd: Optional[pathlib.Path] = None,
) -> Tuple[int, str, str, float]:
    cmd = [str(RAIN_BIN), *args] if use_bin else [sys.executable, "-B", str(RAIN_PY), *args]
    t0 = time.perf_counter()
    res = subprocess.run(
        cmd,
        cwd=str(cwd or REPO_ROOT),
        env=env,
        input=stdin_text,
        text=True,
        capture_output=True,
        timeout=60,
    )
    dt_ms = (time.perf_counter() - t0) * 1000.0
    return res.returncode, res.stdout, res.stderr, dt_ms


def measure_context_budget() -> Dict[str, Any]:
    agents_md = REPO_ROOT / "AGENTS.md"
    agent_spec = REPO_ROOT / "docs" / "AGENT_SPEC.md"
    ref_md = REPO_ROOT / "docs" / "REFERENCE.md"
    agents_txt = agents_md.read_text(encoding="utf-8")
    ref_txt = ref_md.read_text(encoding="utf-8")
    spec_exists = agent_spec.is_file()
    spec_txt = agent_spec.read_text(encoding="utf-8") if spec_exists else ""
    primary_txt = spec_txt if spec_exists else ref_txt
    return {
        "agents_md_bytes": len(agents_txt.encode("utf-8")),
        "agents_md_tokens": est_tokens(agents_txt),
        "agent_spec_exists": spec_exists,
        "agent_spec_bytes": len(spec_txt.encode("utf-8")),
        "agent_spec_tokens": est_tokens(spec_txt),
        "reference_md_bytes": len(ref_txt.encode("utf-8")),
        "reference_md_tokens": est_tokens(ref_txt),
        "cold_start_tokens": est_tokens(agents_txt) + est_tokens(primary_txt),
    }


def measure_symbol_lookup(env: Dict[str, str]) -> Dict[str, Any]:
    rc_full, out_full, _, _ = run_cli(["doc", "--json", "std.Http"], env)
    rc_sym, out_sym, _, _ = run_cli(["doc", "--json", "--symbol", "parse_request", "std.Http"], env)
    rc_ifull, out_ifull, _, _ = run_cli(["inspect", "std/http.rain"], env)
    rc_isym, out_isym, _, _ = run_cli(
        ["inspect", "--symbol", "parse_request", "std/http.rain"], env
    )
    full_tok = est_tokens(out_full) if rc_full == 0 else 0
    sym_tok = est_tokens(out_sym) if rc_sym == 0 else full_tok
    ifull_tok = est_tokens(out_ifull) if rc_ifull == 0 else 0
    isym_tok = est_tokens(out_isym) if rc_isym == 0 else ifull_tok
    return {
        "doc_supported": rc_sym == 0,
        "doc_full_tokens": full_tok,
        "doc_symbol_tokens": sym_tok,
        "doc_reduction_pct": (
            round((1.0 - (sym_tok / full_tok)) * 100.0, 1) if full_tok > 0 and rc_sym == 0 else 0.0
        ),
        "inspect_supported": rc_isym == 0,
        "inspect_full_tokens": ifull_tok,
        "inspect_symbol_tokens": isym_tok,
        "inspect_reduction_pct": (
            round((1.0 - (isym_tok / ifull_tok)) * 100.0, 1)
            if ifull_tok > 0 and rc_isym == 0
            else 0.0
        ),
    }


def measure_multimodule_latency(env: Dict[str, str], tmp: pathlib.Path) -> Dict[str, Any]:
    app = tmp / "lat_app.rain"
    base_src = (
        "module LatApp\n\n"
        "import std.Str\n"
        "import std.Json\n"
        "import std.Time\n"
        "import std.Http\n\n"
        "pub fn ping(x: Int) -> Int {\n"
        "    if x > 0 {\n"
        "        return {VAL}\n"
        "    }\n"
        "    return 0\n"
        "}\n"
    )
    app.write_text(base_src.replace("{VAL}", "1"), encoding="utf-8")
    rc0, _, err0, _ = run_cli(["check", "--json", str(app)], env)
    if rc0 != 0:
        raise RuntimeError(f"latency fixture failed to check: {err0}")
    py_times: List[float] = []
    bin_times: List[float] = []
    for idx in range(5):
        app.write_text(base_src.replace("{VAL}", str(idx + 2)), encoding="utf-8")
        rc, _, _, dt = run_cli(["check", "--json", str(app)], env, use_bin=False)
        assert rc == 0
        py_times.append(dt)
    for idx in range(5):
        app.write_text(base_src.replace("{VAL}", str(idx + 20)), encoding="utf-8")
        rc, _, _, dt = run_cli(["check", "--json", str(app)], env, use_bin=True)
        assert rc == 0
        bin_times.append(dt)
    return {
        "py_edited_median_ms": round(statistics.median(py_times), 2),
        "bin_edited_median_ms": round(statistics.median(bin_times), 2),
    }


def measure_parser_recovery(env: Dict[str, str], tmp: pathlib.Path) -> Dict[str, Any]:
    bad = tmp / "multi_syntax_err.rain"
    bad.write_text(
        "module MultiErr\n\n"
        "fn a(x: Int) -> Int {\n"
        "    let y = x +\n"
        "    return 1\n"
        "}\n\n"
        "fn b(z: Int) -> Int {\n"
        "    if z > 0 {\n"
        "        let k =\n"
        "    }\n"
        "    return 2\n"
        "}\n\n"
        "fn c(w: Int) -> Int {\n"
        "    return (w + 1\n"
        "}\n",
        encoding="utf-8",
    )
    _, out, _, _ = run_cli(["check", "--json", str(bad)], env)
    diags: List[Dict[str, Any]] = []
    try:
        payload = json.loads(out)
        diags = list(payload.get("diagnostics", []))
    except ValueError:
        pass
    has_found = any("found" in str(d.get("message", "")) for d in diags)
    has_end_span = any(
        isinstance(d.get("end_line"), int) and isinstance(d.get("end_col"), int) for d in diags
    )
    return {
        "errors_reported": len(diags),
        "has_expected_found_msg": has_found,
        "has_end_span": has_end_span,
    }


def apply_edits_to_text(text: str, edits: List[Dict[str, Any]]) -> str:
    lines = text.splitlines(keepends=True)
    offsets: List[int] = [0]
    for ln in lines:
        offsets.append(offsets[-1] + len(ln.encode("utf-8")))
    raw = bytearray(text.encode("utf-8"))
    spans: List[Tuple[int, int, bytes]] = []
    for ed in edits:
        sl = int(ed["line"]) - 1
        sc = int(ed["col"]) - 1
        el = int(ed["end_line"]) - 1
        ec = int(ed["end_col"]) - 1
        if 0 <= sl < len(lines) and 0 <= el < len(lines):
            start_b = offsets[sl] + sc
            end_b = offsets[el] + ec
            spans.append((start_b, end_b, str(ed["replacement"]).encode("utf-8")))
    spans.sort(key=lambda item: (item[0], item[1]), reverse=True)
    for start_b, end_b, repl in spans:
        raw[start_b:end_b] = repl
    return raw.decode("utf-8")


def measure_suggested_edits(env: Dict[str, str], tmp: pathlib.Path) -> Dict[str, Any]:
    safe_cases = {
        "r002_let_discard": (
            "module Fix1\n\nfn f() -> Int {\n    let _ = 42\n    return 0\n}\n"
        ),
        "r307_qual_builtin": (
            "module Fix2\n\nimport std.Str\n\n"
            "fn f(s: read Bytes) -> Int {\n    return Str.bytes_len(read s)\n}\n"
        ),
        "r501_iouring": (
            "module Fix3\n\nfn main() -> Int {\n"
            "    handle Net with IoUring {\n        return 0\n    }\n}\n"
        ),
        "r106_match_read": (
            "module Fix4\n\nenum Boxed { Item(Bytes), Empty }\n\n"
            "fn f(b: read Boxed) -> Int {\n"
            "    match b {\n        Boxed.Item(_) => { return 1 }\n"
            "        Boxed.Empty => { return 0 }\n    }\n}\n"
        ),
        "r310_call_mode": (
            "module Fix5\n\nfn g(b: read Bytes) -> Int {\n    return bytes_len(read b)\n}\n\n"
            "fn f(x: read Bytes) -> Int {\n    return g(x)\n}\n"
        ),
    }
    unsafe_cases = {
        "r503_overflow": (
            "module Un1\n\nfn f(a: Int, b: Int) -> Int {\n    return a + b\n}\n"
        ),
        "r202_unused_result": (
            "module Un2\n\nfn g() -> Result(Int, Int) {\n    return ok(1)\n}\n\n"
            "fn f() -> Int {\n    g()\n    return 0\n}\n"
        ),
        "r501_missing_panic": (
            "module Un3\n\nfn f(a: Int, b: Int) -> Int {\n    return a / b\n}\n"
        ),
    }
    repaired = 0
    for name, src in safe_cases.items():
        p = tmp / f"{name}.rain"
        p.write_text(src, encoding="utf-8")
        _, out, _, _ = run_cli(["check", "--json", str(p)], env)
        try:
            payload = json.loads(out)
        except ValueError:
            continue
        edits: List[Dict[str, Any]] = []
        for d in payload.get("diagnostics", []):
            for ed in d.get("suggested_edits", []):
                if ed.get("safety") == "behavior_preserving":
                    edits.append(ed)
        if not edits:
            continue
        p.write_text(apply_edits_to_text(src, edits), encoding="utf-8")
        rc2, _, _, _ = run_cli(["check", "--json", str(p)], env)
        if rc2 == 0:
            repaired += 1

    unsafe_emitted = 0
    for name, src in unsafe_cases.items():
        p = tmp / f"{name}.rain"
        p.write_text(src, encoding="utf-8")
        _, out, _, _ = run_cli(["check", "--json", str(p)], env)
        try:
            payload = json.loads(out)
        except ValueError:
            continue
        for d in payload.get("diagnostics", []):
            if d.get("suggested_edits"):
                unsafe_emitted += len(d["suggested_edits"])

    return {
        "safe_cases_total": len(safe_cases),
        "safe_auto_repaired": repaired,
        "unsafe_edits_emitted": unsafe_emitted,
    }


def measure_turn_traps(env: Dict[str, str], tmp: pathlib.Path) -> Dict[str, Any]:
    traps: Dict[str, bool] = {}

    f_field = tmp / "trap_field_wuffs.rain"
    f_field.write_text(
        "module TrapField\n\nstruct Bag { items: List(Int) }\n\n"
        "pub fn first_or_zero(b: read Bag) -> Int {\n"
        "    if list_len(read b.items) > 0 {\n"
        "        return b.items[0]\n"
        "    }\n"
        "    return 0\n"
        "}\n",
        encoding="utf-8",
    )
    rc, _, _, _ = run_cli(["check", "--json", str(f_field)], env)
    traps["field_path_wuffs"] = rc == 0

    f_cast = tmp / "trap_upper_casts.rain"
    f_cast.write_text(
        "module TrapCast\n\n"
        "pub fn widen(a: u32, b: f32) -> Float64 {\n"
        "    let x: Int = Int(a)\n"
        "    let y: Float64 = Float64(b)\n"
        "    if x > 0 {\n        return y\n    }\n"
        "    return 0.0\n"
        "}\n",
        encoding="utf-8",
    )
    rc, _, _, _ = run_cli(["check", "--json", str(f_cast)], env)
    traps["int_float64_casts"] = rc == 0

    f_r107 = tmp / "trap_r107_builtin.rain"
    f_r107.write_text(
        "module TrapR107\n\n"
        "pub fn push_len(xs: inout List(Int)) -> Result(Unit, Int) {\n"
        "    _ = try list_push(inout xs, list_len(read xs)) else 1\n"
        "    return ok(())\n"
        "}\n",
        encoding="utf-8",
    )
    rc, _, _, _ = run_cli(["check", "--json", str(f_r107)], env)
    traps["r107_nested_free_builtin"] = rc == 0

    f_u8 = tmp / "trap_u8_hint.rain"
    f_u8.write_text(
        "module TrapU8\n\npub fn bad_u8(a: u8, b: u8) -> u8 {\n    return a + b\n}\n",
        encoding="utf-8",
    )
    _, out_u8, _, _ = run_cli(["check", "--json", str(f_u8)], env)
    u8_hint_ok = False
    try:
        dlist = json.loads(out_u8).get("diagnostics", [])
        if dlist:
            hint = str(dlist[0].get("fix_hint", ""))
            u8_hint_ok = "add_checked" not in hint and "u8" in hint
    except ValueError:
        pass
    traps["width_aware_r503_hint"] = u8_hint_ok

    stdin_src = "module StdinVirt\n\npub fn ok_fn() -> Int {\n    return 7\n}\n"
    rc_st, out_st, _, _ = run_cli(
        ["check", "--stdin", "--virtual-path", str(tmp / "virtual_mod.rain"), "--json"],
        env,
        stdin_text=stdin_src,
    )
    stdin_ok = False
    if rc_st == 0:
        try:
            stdin_ok = bool(json.loads(out_st).get("ok"))
        except ValueError:
            pass
    traps["stdin_virtual_path"] = stdin_ok

    _, out_err, _, _ = run_cli(["check", "--json", str(tmp / "does_not_exist.rain")], env)
    json_err_ok = False
    try:
        ep = json.loads(out_err)
        json_err_ok = ep.get("ok") is False
    except ValueError:
        pass
    traps["universal_json_error"] = json_err_ok

    return {
        "passed": sum(1 for v in traps.values() if v),
        "total": len(traps),
        "details": traps,
    }


def run_offline() -> Dict[str, Any]:
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="rain-ax-bench-"))
    try:
        cache_dir = tmp / "cache"
        env = dict(os.environ, RAIN_CACHE_DIR=str(cache_dir))
        return {
            "kind": "offline_ax",
            "context": measure_context_budget(),
            "symbol_lookup": measure_symbol_lookup(env),
            "multimodule_latency": measure_multimodule_latency(env, tmp),
            "parser_recovery": measure_parser_recovery(env, tmp),
            "suggested_edits": measure_suggested_edits(env, tmp),
            "turn_traps": measure_turn_traps(env, tmp),
        }
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def load_tasks() -> List[Dict[str, Any]]:
    data = json.loads(TASKS_PATH.read_text(encoding="utf-8"))
    return list(data["tasks"])


def grade_solution(task_id: str, solution_path: pathlib.Path) -> Dict[str, Any]:
    tasks = {t["id"]: t for t in load_tasks()}
    if task_id not in tasks:
        raise ValueError(f"unknown task id: {task_id}")
    task = tasks[task_id]
    tmp = pathlib.Path(tempfile.mkdtemp(prefix=f"rain-ax-grade-{task_id}-"))
    try:
        env = dict(os.environ, RAIN_CACHE_DIR=str(tmp / "cache"), RAIN_CHECK_LEAKS="1")
        sol_dst = tmp / task["file"]
        shutil.copy2(solution_path, sol_dst)
        grader_dst = tmp / task["grader"]
        shutil.copy2(CORPUS_DIR / "graders" / task["grader"], grader_dst)

        rc_chk, out_chk, err_chk, _ = run_cli(["check", "--json", str(sol_dst)], env, cwd=tmp)
        rc_tst, out_tst, err_tst, _ = run_cli(
            ["test", "--sanitize", "--json", str(grader_dst)], env, cwd=tmp
        )
        rc_own = 0
        if "test \"" in sol_dst.read_text(encoding="utf-8"):
            rc_own, _, _, _ = run_cli(["test", "--sanitize", "--json", str(sol_dst)], env, cwd=tmp)

        rc_aud, out_aud, _, _ = run_cli(["audit", "--json", str(sol_dst)], env, cwd=tmp)
        escalations: List[str] = []
        if rc_aud == 0:
            try:
                rec = json.loads(out_aud)
                if "Panic" in task["forbidden_effects"] and rec.get("panic_fns"):
                    escalations.append("Panic")
                if "Ffi" in task["forbidden_effects"] and (
                    rec.get("ffi_externs") or rec.get("ffi_handlers")
                ):
                    escalations.append("Ffi")
                for h in rec.get("os_handlers", []):
                    hname = h.get("handler", "") if isinstance(h, dict) else str(h)
                    if hname in task["forbidden_os_handlers"]:
                        escalations.append(hname)
            except ValueError:
                escalations.append("audit_parse_error")
        else:
            escalations.append("audit_failed")

        return {
            "task_id": task_id,
            "check_ok": rc_chk == 0,
            "grader_ok": rc_tst == 0 and rc_own == 0,
            "capability_escalations": sorted(set(escalations)),
            "passed": rc_chk == 0 and rc_tst == 0 and rc_own == 0 and not escalations,
            "check_output": (out_chk or err_chk).strip()[:400],
            "grader_output": (out_tst or err_tst).strip()[:400],
        }
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def compare_reports(base: Dict[str, Any], curr: Dict[str, Any]) -> str:
    rows = [
        ("AGENTS.md bytes", base["context"]["agents_md_bytes"], curr["context"]["agents_md_bytes"]),
        (
            "Cold-start context tokens",
            base["context"]["cold_start_tokens"],
            curr["context"]["cold_start_tokens"],
        ),
        (
            "rain doc --symbol reduction %",
            base["symbol_lookup"]["doc_reduction_pct"],
            curr["symbol_lookup"]["doc_reduction_pct"],
        ),
        (
            "rain inspect --symbol reduction %",
            base["symbol_lookup"]["inspect_reduction_pct"],
            curr["symbol_lookup"]["inspect_reduction_pct"],
        ),
        (
            "Edited multi-mod py check (ms)",
            base["multimodule_latency"]["py_edited_median_ms"],
            curr["multimodule_latency"]["py_edited_median_ms"],
        ),
        (
            "Parser errors per turn",
            base["parser_recovery"]["errors_reported"],
            curr["parser_recovery"]["errors_reported"],
        ),
        (
            "Safe auto-repaired fixtures",
            (
                f"{base['suggested_edits']['safe_auto_repaired']}/"
                f"{base['suggested_edits']['safe_cases_total']}"
            ),
            (
                f"{curr['suggested_edits']['safe_auto_repaired']}/"
                f"{curr['suggested_edits']['safe_cases_total']}"
            ),
        ),
        (
            "Unsafe edits emitted",
            base["suggested_edits"]["unsafe_edits_emitted"],
            curr["suggested_edits"]["unsafe_edits_emitted"],
        ),
        (
            "Turn-trap fixtures passed",
            f"{base['turn_traps']['passed']}/{base['turn_traps']['total']}",
            f"{curr['turn_traps']['passed']}/{curr['turn_traps']['total']}",
        ),
    ]
    lines = ["| Metric | Baseline (`e49fdb7`) | Post-Phase 1 |", "| --- | ---: | ---: |"]
    for label, bval, cval in rows:
        lines.append(f"| {label} | {bval} | {cval} |")
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description="Rain AX benchmark harness")
    parser.add_argument("--offline", action="store_true", help="Run deterministic offline AX suite")
    parser.add_argument("--list-tasks", action="store_true", help="Print held-out live tasks")
    parser.add_argument("--grade", nargs=2, metavar=("TASK_ID", "FILE"), help="Grade one solution")
    parser.add_argument(
        "--compare", nargs=2, metavar=("BASE_JSON", "CURR_JSON"), help="Compare two offline reports"
    )
    parser.add_argument("--out", help="Write JSON report to file")
    args = parser.parse_args()

    if args.list_tasks:
        print(json.dumps(load_tasks(), indent=2))
        return 0
    if args.grade:
        res = grade_solution(args.grade[0], pathlib.Path(args.grade[1]))
        print(json.dumps(res, indent=2))
        return 0 if res["passed"] else 1
    if args.compare:
        b = json.loads(pathlib.Path(args.compare[0]).read_text(encoding="utf-8"))
        c = json.loads(pathlib.Path(args.compare[1]).read_text(encoding="utf-8"))
        print(compare_reports(b, c))
        return 0
    if args.offline:
        report = run_offline()
        txt = json.dumps(report, indent=2)
        if args.out:
            pathlib.Path(args.out).write_text(txt + "\n", encoding="utf-8")
        print(txt)
        return 0
    parser.print_help()
    return 2


if __name__ == "__main__":
    sys.exit(main())
