import json
import pathlib
import re
import subprocess
import sys
from typing import Dict, List, Tuple


ROOT = pathlib.Path(__file__).resolve().parent
CORE_FILE = ROOT / "RainCore.lean"
BASELINE_FILE = ROOT / "baseline.json"

FORBIDDEN_PATTERNS = [
    (r"\bsorry\b", "sorry"),
    (r"\badmit\b", "admit"),
    (r"\baxiom\b", "axiom"),
    (r"\bunsafe\b", "unsafe"),
    (r"@\[implemented_by", "@[implemented_by]"),
    (r"@\[csimp", "@[csimp]"),
    (r"@\[extern", "@[extern]"),
    (r"\bimport\s+all\b", "import all"),
    (r"\bset_option\b", "set_option"),
]

ALLOWED_AXIOMS = {"propext"}


def normalize_ws(s: str) -> str:
    return " ".join(s.split())


def scan_forbidden(source: str) -> List[str]:
    hits: List[str] = []
    for pat, label in FORBIDDEN_PATTERNS:
        if re.search(pat, source):
            hits.append(label)
    return hits


def query_lean_kernel(source: str, theorems: List[str]) -> Tuple[int, Dict[str, str], Dict[str, List[str]], str]:
    probes: List[str] = []
    for t in theorems:
        probes.append(f"#check @{t}")
        probes.append(f"#print axioms {t}")
    script = source + "\n" + "\n".join(probes) + "\n"
    cmd = [
        "lean",
        "-DwarningAsError=true",
        "-DautoImplicit=false",
        "-Dwarn.sorry=true",
        "--stdin",
    ]
    res = subprocess.run(cmd, input=script, text=True, capture_output=True)
    if res.returncode != 0:
        return res.returncode, {}, {}, (res.stdout + "\n" + res.stderr).strip()

    sigs: Dict[str, str] = {}
    axioms: Dict[str, List[str]] = {}
    lines = res.stdout.splitlines()
    cur_sig_thm = None
    cur_sig_buf: List[str] = []

    def flush_sig() -> None:
        nonlocal cur_sig_thm, cur_sig_buf
        if cur_sig_thm is not None:
            sigs[cur_sig_thm] = normalize_ws(" ".join(cur_sig_buf))
            cur_sig_thm = None
            cur_sig_buf = []

    for line in lines:
        m_no_ax = re.match(r"^'([^']+)' does not depend on any axioms$", line)
        m_ax = re.match(r"^'([^']+)' depends on axioms: \[(.*)\]$", line)
        m_sig = re.match(r"^@?([A-Za-z0-9_.]+) : (.*)$", line)
        if m_no_ax:
            flush_sig()
            axioms[m_no_ax.group(1)] = []
        elif m_ax:
            flush_sig()
            raw = m_ax.group(2).strip()
            axioms[m_ax.group(1)] = [a.strip() for a in raw.split(",") if a.strip()]
        elif m_sig:
            flush_sig()
            cur_sig_thm = m_sig.group(1)
            cur_sig_buf = [m_sig.group(2)]
        elif cur_sig_thm is not None and line.strip():
            cur_sig_buf.append(line.strip())
    flush_sig()
    return 0, sigs, axioms, ""


def audit_source(source: str, baseline: Dict[str, str]) -> List[str]:
    errs: List[str] = []
    forbidden = scan_forbidden(source)
    if forbidden:
        errs.append(f"forbidden constructs detected: {forbidden}")
    theorems = list(baseline.keys())
    rc, sigs, axioms, raw_err = query_lean_kernel(source, theorems)
    if rc != 0:
        errs.append(f"lean kernel failed (exit {rc}): {raw_err}")
        return errs
    for t, expected_sig in baseline.items():
        got_sig = sigs.get(t)
        if got_sig is None:
            errs.append(f"missing locked theorem '{t}'")
        elif got_sig != normalize_ws(expected_sig):
            errs.append(f"signature drift on '{t}':\n  expected: {normalize_ws(expected_sig)}\n  got:      {got_sig}")
        got_ax = axioms.get(t)
        if got_ax is None:
            errs.append(f"missing axiom report for '{t}'")
        else:
            bad = [a for a in got_ax if a not in ALLOWED_AXIOMS]
            if bad:
                errs.append(f"disallowed axiom(s) in '{t}': {bad}")
    return errs


def main() -> int:
    source = CORE_FILE.read_text()
    if "--write-baseline" in sys.argv:
        theorems = [
            "RainCore.region_pop_preserves_outer_values",
            "RainCore.arena_mutation_preserves_handle_validity",
            "RainCore.wrong_arena_handle_impossible",
            "RainCore.borrow_pop_restores_linear_free",
            "RainCore.panic_free_never_traps",
            "RainCore.handler_discharges_net_effect",
            "RainCore.boc_always_has_unblocked_behaviour",
            "RainCore.tombstone_sep_comm",
            "RainCore.stale_handle_fails_after_remove_and_reuse",
            "RainCore.multistep_preserves_effect_safety",
            "RainCore.panic_free_multistep_progress",
            "RainCore.oracle_sound_and_complete",
            "RainCore.canonical_lock_order_acyclic",
            "RainCore.serialized_boc_transfers_linearizable",
            "RainCore.monotonic_arena_lookup_always_live",
            "RainCore.frozen_arena_read_preserves_state",
            "RainCore.version_bump_prevents_lost_wakeup",
            "RainCore.isolate_discharges_panic_effect",
            "RainCore.isolate_trap_discharges_linear_and_preserves_outer",
            "RainCore.storage_width_write_preserves_value",
        ]
        rc, sigs, axioms, err = query_lean_kernel(source, theorems)
        if rc != 0 or len(sigs) != len(theorems):
            print("FAIL generating baseline:", err, f"got {len(sigs)}/{len(theorems)}")
            return 1
        BASELINE_FILE.write_text(json.dumps(sigs, indent=2) + "\n")
        print(f"Wrote baseline with {len(sigs)}/{len(theorems)} locked theorems")
        return 0

    baseline = json.loads(BASELINE_FILE.read_text())
    errs = audit_source(source, baseline)
    if errs:
        print("FAIL [KernelCheck]:")
        for e in errs:
            print(" ", e)
        return 1
    print(f"PASS [KernelCheck] {len(baseline)}/{len(baseline)} locked theorems verified (0 sorry, constructive/propext only)")

    if "--test-tamper" in sys.argv:
        tampered_weak = source.replace(
            "out ≠ .trapped := by",
            "True := by trivial\n\ntheorem unused_orig {r : EffectRow} {e : Expr} {out : Outcome} (ht : HasEffect r e) (hnp : r.panic = false) (heval : Eval e out) : out ≠ .trapped := by",
        )
        t_errs = audit_source(tampered_weak, baseline)
        if not t_errs:
            print("FAIL [TamperTest] weakened theorem signature was NOT caught")
            return 1
        print("PASS [TamperTest] weakened theorem signature caught by baseline lock")

        tampered_sorry = source + "\ntheorem sneaky : False := by sorry\n"
        s_errs = audit_source(tampered_sorry, baseline)
        if not s_errs:
            print("FAIL [TamperTest] sorry injection was NOT caught")
            return 1
        print("PASS [TamperTest] sorry injection caught by KernelCheck")

    return 0


if __name__ == "__main__":
    sys.exit(main())
