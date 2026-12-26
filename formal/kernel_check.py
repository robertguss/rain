from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
import pathlib
import re
import subprocess
import sys
from typing import Any, Callable, Dict, List, Tuple


ROOT = pathlib.Path(__file__).resolve().parent
CORE_FILE = ROOT / "RainCore.lean"
BASELINE_FILE = ROOT / "baseline.json"

FORBIDDEN_PATTERNS = [
    (r"\bsorry\b", "sorry"),
    (r"\badmit\b", "admit"),
    (r"\baxiom\b", "axiom"),
    (r"\bunsafe\b", "unsafe"),
    (r"#eval\b", "#eval"),
    (r"\brun_cmd\b", "run_cmd"),
    (r"\b(?:builtin_)?initialize\b", "initialize"),
    (r"\b(?:local\s+|scoped\s+)?attribute\s*\[", "attribute [...]"),
    (r"@\[[^\]]*\b(implemented_by|csimp|extern|app_unexpander|init)\b", "forbidden @[...]"),
    (r"\bimport\s+all\b", "import all"),
    (r"\bimport\s+Lean\b", "import Lean"),
    (r"\bset_option\b", "set_option"),
    (r"\bnotation\b", "notation"),
    (r"\bmacro\b", "macro"),
    (r"\bmacro_rules\b", "macro_rules"),
    (r"\bbuiltin_macro\b", "builtin_macro"),
    (r"\bdeclare_syntax_cat\b", "declare_syntax_cat"),
    (r"\belab_rules\b", "elab_rules"),
    (r"\belab\b", "elab"),
    (r"\bsyntax\b", "syntax"),
    (r"\bdelab\b", "delab"),
    (r"\bmutual\b", "mutual"),
    (r"\bpartial\b", "partial"),
    (r"\bopaque\b", "opaque"),
    (r"\binfixl?\b", "infix"),
    (r"\binfixr\b", "infixr"),
    (r"\bprefix\b", "prefix"),
    (r"\bpostfix\b", "postfix"),
]

ALLOWED_AXIOMS = {"propext"}

LOCKED_THEOREMS = [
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
    "RainCore.isolate_unwind_executes_lifo_reverse_alloc_order",
    "RainCore.isolate_well_typed_zero_live_leaks",
    "RainCore.luf_path_compression_preserves_affine_diff",
    "RainCore.robin_hood_backshift_preserves_lookup",
    "RainCore.atomic_rename_preserves_durable_snapshot",
    "RainCore.sso_move_drop_zero_leak",
    "RainCore.loop_break_preserves_lifo_cleanup",
    "RainCore.float_total_order_sound",
    "RainCore.non_escaping_closure_frame_sound",
    "RainCore.dir_cap_path_confinement",
    "RainCore.float_boundary_canon_equiv",
    "RainCore.mn_fiber_scope_join_no_dangling_borrow",
    "RainCore.closure_specialization_preserves_semantics",
    "RainCore.signal_self_pipe_wake_sound",
    "RainCore.wuffs_cert_arith_sound",
    "RainCore.wuffs_cert_width_and_index_sound",
    "RainCore.wuffs_cert_subslice_luf_sound",
    "RainCore.tagged_view_matches_probe",
    "RainCore.owned_nested_drop_frees_all_zero_leak",
    "RainCore.owned_defer_then_autodrop_idempotent",
    "RainCore.wuffs_cert_bounded_arith_sound",
    "RainCore.f32_canon_idempotent",
    "RainCore.f32_order_key_laws",
    "RainCore.fixed_array_bounds_sound",
]

STRUCTURAL_LEMMAS = {
    "RainCore.wrong_arena_handle_impossible",
    "RainCore.handler_discharges_net_effect",
    "RainCore.tombstone_sep_comm",
    "RainCore.frozen_arena_read_preserves_state",
    "RainCore.isolate_discharges_panic_effect",
}

CORE_THEOREMS = [t for t in LOCKED_THEOREMS if t not in STRUCTURAL_LEMMAS]

MOD_PFX = r"(?:(?:private|protected|noncomputable|partial|opaque)\s+)*"
DECL_KWS = (
    r"(?:abbrev|inductive|structure|def|theorem|lemma|instance|class|axiom|namespace|section)"
)
TOP_DECL_RE = re.compile(rf"^{MOD_PFX}(abbrev|inductive|structure|def|theorem|end)\b")
DEF_HEAD_RE = re.compile(rf"^{MOD_PFX}(abbrev|inductive|structure|def)\s+([A-Za-z0-9_.]+)")
INDENT_DECL_RE = re.compile(rf"^\s+{MOD_PFX}{DECL_KWS}\b")
NS_LINE_RE = re.compile(r"^\s*(namespace|section|end)\b\s*(.*)$")


def normalize_ws(s: str) -> str:
    return " ".join(s.split())


def scan_forbidden(source: str) -> List[str]:
    hits: List[str] = []
    for pat, label in FORBIDDEN_PATTERNS:
        if re.search(pat, source):
            hits.append(label)
    return hits


def scan_structure(source: str) -> List[str]:
    errs: List[str] = []
    ns_opens = 0
    ns_closes = 0
    for idx, line in enumerate(source.splitlines(), start=1):
        if INDENT_DECL_RE.match(line):
            errs.append(f"line {idx}: indented declaration is forbidden: {line.strip()}")
        if re.match(r"^\s*@\[", line):
            errs.append(f"line {idx}: attribute-prefixed declaration is forbidden")
        m_ns = NS_LINE_RE.match(line)
        if m_ns:
            kw, rest = m_ns.group(1), m_ns.group(2).strip()
            if kw == "namespace" and rest == "RainCore" and not line[0].isspace():
                ns_opens += 1
            elif kw == "end" and rest == "RainCore" and not line[0].isspace():
                ns_closes += 1
            else:
                errs.append(f"line {idx}: forbidden namespace/section directive: {line.strip()}")
    if ns_opens != 1 or ns_closes != 1:
        errs.append(
            f"expected one RainCore namespace (open={ns_opens}, close={ns_closes})"
        )
    return errs


def extract_definitions(source: str) -> Tuple[Dict[str, str], List[str]]:
    defs: Dict[str, str] = {}
    dups: List[str] = []
    cur_key: str | None = None
    cur_buf: List[str] = []

    def flush() -> None:
        nonlocal cur_key, cur_buf
        if cur_key is not None:
            norm = normalize_ws(" ".join(cur_buf))
            digest = hashlib.sha256(norm.encode("utf-8")).hexdigest()
            if cur_key in defs:
                dups.append(cur_key)
            defs[cur_key] = digest
            cur_key = None
            cur_buf = []

    for line in source.splitlines():
        if TOP_DECL_RE.match(line):
            flush()
            m = DEF_HEAD_RE.match(line)
            if m:
                cur_key = f"{m.group(1)}:{m.group(2)}"
                cur_buf = [line]
        elif cur_key is not None:
            cur_buf.append(line)
    flush()
    return defs, dups


def query_lean_kernel(
    source: str, theorems: List[str]
) -> Tuple[int, Dict[str, str], Dict[str, List[str]], str]:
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
        "-Dlinter.unusedVariables=true",
        "--stdin",
    ]
    if os.getenv("RAIN_TEST_INNER_JOBS"):
        cmd.insert(1, "-j1")
    res = subprocess.run(cmd, input=script, text=True, capture_output=True, cwd=ROOT)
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


def audit_source(source: str, baseline: Dict[str, Any]) -> List[str]:
    errs: List[str] = []
    forbidden = scan_forbidden(source)
    if forbidden:
        errs.append(f"forbidden constructs detected: {forbidden}")
    errs.extend(scan_structure(source))
    expected_theorems: Dict[str, str] = baseline.get("theorems", {})
    expected_defs: Dict[str, str] = baseline.get("definitions", {})
    if not expected_theorems or not expected_defs:
        errs.append("baseline missing locked theorems or definitions")
        return errs
    if set(expected_theorems.keys()) != set(LOCKED_THEOREMS):
        errs.append("baseline theorem set does not match LOCKED_THEOREMS")
    got_defs, dup_defs = extract_definitions(source)
    if dup_defs:
        errs.append(f"duplicate top-level definitions detected: {dup_defs}")
    for dkey, want_hash in expected_defs.items():
        got_hash = got_defs.get(dkey)
        if got_hash is None:
            errs.append(f"missing locked definition '{dkey}'")
        elif got_hash != want_hash:
            errs.append(f"definition drift on '{dkey}': expected {want_hash}, got {got_hash}")

    theorems = list(expected_theorems.keys())
    rc, sigs, axioms, raw_err = query_lean_kernel(source, theorems)
    if rc != 0:
        errs.append(f"lean kernel failed (exit {rc}): {raw_err}")
        return errs
    for t, expected_sig in expected_theorems.items():
        got_sig = sigs.get(t)
        if got_sig is None:
            errs.append(f"missing locked theorem '{t}'")
        elif got_sig != normalize_ws(expected_sig):
            errs.append(
                f"signature drift on '{t}':\n"
                f"  expected: {normalize_ws(expected_sig)}\n"
                f"  got:      {got_sig}"
            )
        got_ax = axioms.get(t)
        if got_ax is None:
            errs.append(f"missing axiom report for '{t}'")
        else:
            bad = [a for a in got_ax if a not in ALLOWED_AXIOMS]
            if bad:
                errs.append(f"disallowed axiom(s) in '{t}': {bad}")
    return errs


def run_tamper_tests(source: str, baseline: Dict[str, Any]) -> int:
    def check_simple(mutated: str, fail_msg: str, pass_msg: str) -> Tuple[bool, str]:
        if mutated == source or not audit_source(mutated, baseline):
            return False, fail_msg
        return True, pass_msg

    def check_mutation(
        old: str,
        new: str,
        drift_prefix: str | None,
        missing_msg: str,
        drift_msg: str,
        kernel_msg: str,
        pass_msg: str,
    ) -> Tuple[bool, str]:
        if source.count(old) != 1:
            return False, missing_msg
        errors = audit_source(source.replace(old, new), baseline)
        if drift_prefix is not None and not any(e.startswith(drift_prefix) for e in errors):
            return False, drift_msg
        if not any(e.startswith("lean kernel failed") for e in errors):
            return False, kernel_msg
        return True, pass_msg

    tampered_weak = source.replace(
        "out ≠ .trapped := by",
        "True := by trivial\n\ntheorem unused_orig {r : EffectRow} {e : Expr} {out : Outcome} "
        "(ht : HasEffect r e) (hnp : r.panic = false) (heval : Eval e out) : out ≠ .trapped := by",
    )
    decoy = source.replace(
        "def SignalMask.empty : SignalMask :=",
        "namespace Decoy\n def SignalMask.empty : SignalMask :=\n  ⟨true, true, true⟩\nend Decoy\n"
        "def SignalMask.empty : SignalMask :=",
        1,
    )
    cases: List[Callable[[], Tuple[bool, str]]] = [
        lambda: check_simple(
            tampered_weak,
            "FAIL [TamperTest] weakened theorem signature was NOT caught",
            "PASS [TamperTest] weakened theorem signature caught by baseline lock",
        ),
        lambda: check_simple(
            source + "\ntheorem sneaky : False := by sorry\n",
            "FAIL [TamperTest] sorry injection was NOT caught",
            "PASS [TamperTest] sorry injection caught by KernelCheck",
        ),
        lambda: check_simple(
            source.replace("else s l", "else none", 1),
            "FAIL [TamperTest] definition mutation was NOT caught",
            "PASS [TamperTest] core definition mutation caught by SHA-256 definition lock",
        ),
        lambda: check_mutation(
            "store := (dst.drop s).2",
            "store := s",
            "definition drift on 'def:SsoBytes.overwrite'",
            "FAIL [TamperTest] missing or ambiguous mutation site in SsoBytes.overwrite",
            "FAIL [TamperTest] missing baseline lock on SsoBytes.overwrite",
            "FAIL [TamperTest] proof still accepted leaking SsoBytes.overwrite",
            "PASS [TamperTest] proof and definition lock rejected leaking SsoBytes.overwrite",
        ),
        lambda: check_mutation(
            "a.dst.ownedLocs ++ a.src.ownedLocs",
            "a.src.ownedLocs",
            "definition drift on 'def:SsoAssignment.unwind'",
            "FAIL [TamperTest] missing or ambiguous mutation site in SsoAssignment.unwind",
            "FAIL [TamperTest] missing baseline lock on SsoAssignment.unwind",
            "FAIL [TamperTest] proof still accepted leaking SsoAssignment.unwind",
            "PASS [TamperTest] proof and definition lock rejected leaking SsoAssignment.unwind",
        ),
        lambda: check_mutation(
            "(empty : s.pending = 0)",
            "(empty : True)",
            "definition drift on 'inductive:FiberScopeStep'",
            "FAIL [TamperTest] missing or ambiguous fiber join guard",
            "FAIL [TamperTest] missing baseline lock on fiber scope transitions",
            "FAIL [TamperTest] proof still accepted a premature fiber join",
            "PASS [TamperTest] proof and definition lock rejected a premature fiber join",
        ),
        lambda: check_mutation(
            "| some target => .direct target",
            "| some target => .direct { target with captures := target.captures + 1 }",
            "definition drift on 'def:CallbackRoute.specialize'",
            "FAIL [TamperTest] missing or ambiguous callback specialization branch",
            "FAIL [TamperTest] missing definition lock on callback specialization",
            "FAIL [TamperTest] proof accepted altered callback captures",
            "PASS [TamperTest] proof and definition lock rejected altered callback captures",
        ),
        lambda: check_mutation(
            "bytes := min capacity (s.bytes + 1)",
            "bytes := s.bytes",
            "definition drift on 'inductive:SignalPipeStep'",
            "FAIL [TamperTest] missing or ambiguous signal-pipe notification",
            "FAIL [TamperTest] missing definition lock on signal-pipe transitions",
            "FAIL [TamperTest] proof accepted a missing signal-pipe notification",
            "PASS [TamperTest] proof and definition lock rejected a dropped signal notification",
        ),
        lambda: check_mutation(
            "writers := if (s.pending.clear sig).any then s.writers + 1 else s.writers",
            "writers := s.writers",
            "definition drift on 'inductive:SignalPipeStep'",
            "FAIL [TamperTest] missing or ambiguous multi-signal re-ring",
            "FAIL [TamperTest] missing definition lock on multi-signal re-ring",
            "FAIL [TamperTest] proof accepted dropped multi-signal re-ring",
            "PASS [TamperTest] proof and definition lock rejected dropped multi-signal re-ring",
        ),
        lambda: check_mutation(
            "(empty : s.pending.any = false)",
            "(empty : True)",
            None,
            "FAIL [TamperTest] missing or ambiguous signal pollEmpty guard",
            "",
            "FAIL [TamperTest] proof accepted unguarded pollEmpty",
            "PASS [TamperTest] proof rejected unguarded signal pollEmpty",
        ),
        lambda: check_simple(
            decoy,
            "FAIL [TamperTest] namespace Decoy + indented shadow was NOT caught",
            "PASS [TamperTest] namespace Decoy + indented shadow bypass caught by KernelCheck",
        ),
        lambda: check_simple(
            source + '\nnotation "spoof_sig" => True\n',
            "FAIL [TamperTest] notation spoofing was NOT caught",
            "PASS [TamperTest] notation/macro spoofing caught by KernelCheck",
        ),
        lambda: check_simple(
            source + "\n#eval IO.Process.exit 0\n",
            "FAIL [TamperTest] #eval injection was NOT caught",
            "PASS [TamperTest] #eval injection caught by KernelCheck",
        ),
        lambda: check_simple(
            source + "\n@[inline, implemented_by id] def sneak (x : Nat) := x\n",
            "FAIL [TamperTest] compound @[..., implemented_by] was NOT caught",
            "PASS [TamperTest] compound attribute bypass caught by KernelCheck",
        ),
    ]
    mutations = [
        (
            "rhTaggedView",
            "tag slot.key = tag key ∧ slot.key = key then some slot",
            "tag slot.key = tag key then some slot",
            "accepted a tag collision without key equality",
        ),
        (
            "checkArith",
            "fitsI64Bool (aHi + bHi)",
            "true",
            "weakened checkArith upper bound",
        ),
        (
            "checkSubslice",
            "decide (0 ≤ sLo ∧ sLo ≤ sHi ∧ eLo ≤ eHi ∧ 0 ≤ needLen)",
            "decide (sLo ≤ sHi ∧ eLo ≤ eHi ∧ 0 ≤ needLen)",
            "dropped 0 <= start guard in checkSubslice",
        ),
        (
            "lufChainSum",
            "| e :: rest => e.delta + lufChainSum rest",
            "| e :: rest => -e.delta + lufChainSum rest",
            "flipped LUF edge delta in lufChainSum",
        ),
        (
            "checkBoundedArith",
            "fitsBoundsBool (aHi + bHi) wLo wHi",
            "true",
            "weakened checkBoundedArith upper bound",
        ),
        (
            "dropOwnedTree",
            "| [], cur => cur.freeLoc buf",
            "| [], cur => cur",
            "leaked container buffer in dropOwnedTree",
        ),
    ]
    for dname, old, new, label in mutations:
        cases.append(
            lambda d=dname, o=old, n=new, lb=label: check_mutation(
                o,
                n,
                f"definition drift on 'def:{d}'",
                f"FAIL [TamperTest] missing or ambiguous mutation site in {d}",
                f"FAIL [TamperTest] missing definition lock on {d}",
                f"FAIL [TamperTest] proof still accepted {lb}",
                f"PASS [TamperTest] proof and definition lock rejected {lb}",
            )
        )

    env_jobs = os.environ.get("RAIN_LEAN_JOBS")
    workers = int(env_jobs) if env_jobs and env_jobs.isdigit() else (os.cpu_count() or 4)
    workers = max(1, min(8, workers))
    with ThreadPoolExecutor(max_workers=workers) as pool:
        results = list(pool.map(lambda fn: fn(), cases))
    rc = 0
    for ok, msg in results:
        print(msg)
        if not ok:
            rc = 1
    return rc


def main() -> int:
    source = CORE_FILE.read_text()
    if "--write-baseline" in sys.argv:
        defs, dups = extract_definitions(source)
        if dups:
            print("FAIL generating baseline: duplicate defs", dups)
            return 1
        rc, sigs, _, err = query_lean_kernel(source, LOCKED_THEOREMS)
        if rc != 0 or len(sigs) != len(LOCKED_THEOREMS):
            print("FAIL generating baseline:", err, f"got {len(sigs)}/{len(LOCKED_THEOREMS)}")
            return 1
        payload = {"theorems": sigs, "definitions": defs}
        BASELINE_FILE.write_text(json.dumps(payload, indent=2) + "\n")
        print(
            f"Wrote baseline with {len(sigs)}/{len(LOCKED_THEOREMS)} locked theorems "
            f"and {len(defs)} locked definitions"
        )
        return 0

    baseline = json.loads(BASELINE_FILE.read_text())
    errs = audit_source(source, baseline)
    if errs:
        print("FAIL [KernelCheck]:")
        for e in errs:
            print(" ", e)
        return 1
    nt = len(baseline["theorems"])
    nd = len(baseline["definitions"])
    if len(CORE_THEOREMS) + len(STRUCTURAL_LEMMAS) != len(LOCKED_THEOREMS):
        print("FAIL [KernelCheck]: theorem classification partition mismatch")
        return 1
    if set(CORE_THEOREMS) | STRUCTURAL_LEMMAS != set(LOCKED_THEOREMS):
        print("FAIL [KernelCheck]: theorem classification coverage mismatch")
        return 1
    print(
        f"PASS [KernelCheck] {nt}/{nt} locked theorems "
        f"({len(CORE_THEOREMS)} core proofs + {len(STRUCTURAL_LEMMAS)} structural lemmas) "
        f"+ {nd}/{nd} locked definitions verified (0 sorry, constructive/propext only)"
    )

    if "--test-tamper" in sys.argv:
        return run_tamper_tests(source, baseline)
    return 0


if __name__ == "__main__":
    sys.exit(main())
