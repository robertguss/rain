import hashlib
import json
import pathlib
import re
import subprocess
import sys
from typing import Any, Dict, List, Tuple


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
    "RainCore.swiss_ctrl_group_lookup_and_view_sound",
]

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
    tampered_weak = source.replace(
        "out ≠ .trapped := by",
        "True := by trivial\n\ntheorem unused_orig {r : EffectRow} {e : Expr} {out : Outcome} "
        "(ht : HasEffect r e) (hnp : r.panic = false) (heval : Eval e out) : out ≠ .trapped := by",
    )
    if not audit_source(tampered_weak, baseline):
        print("FAIL [TamperTest] weakened theorem signature was NOT caught")
        return 1
    print("PASS [TamperTest] weakened theorem signature caught by baseline lock")

    tampered_sorry = source + "\ntheorem sneaky : False := by sorry\n"
    if not audit_source(tampered_sorry, baseline):
        print("FAIL [TamperTest] sorry injection was NOT caught")
        return 1
    print("PASS [TamperTest] sorry injection caught by KernelCheck")

    tampered_def = source.replace("else s l", "else none", 1)
    if tampered_def == source or not audit_source(tampered_def, baseline):
        print("FAIL [TamperTest] definition mutation was NOT caught")
        return 1
    print("PASS [TamperTest] core definition mutation caught by SHA-256 definition lock")

    sso_mutations = [
        ("SsoBytes.overwrite", "store := (dst.drop s).2", "store := s"),
        ("SsoAssignment.unwind", "a.dst.ownedLocs ++ a.src.ownedLocs", "a.src.ownedLocs"),
    ]
    for name, old, new in sso_mutations:
        if source.count(old) != 1:
            print(f"FAIL [TamperTest] missing or ambiguous mutation site in {name}")
            return 1
        errors = audit_source(source.replace(old, new), baseline)
        drift = f"definition drift on 'def:{name}'"
        if not any(e.startswith(drift) for e in errors):
            print(f"FAIL [TamperTest] missing baseline lock on {name}")
            return 1
        if not any(e.startswith("lean kernel failed") for e in errors):
            print(f"FAIL [TamperTest] proof still accepted leaking {name}")
            return 1
        print(f"PASS [TamperTest] proof and definition lock rejected leaking {name}")

    join_guard = "(empty : s.pending = 0)"
    if source.count(join_guard) != 1:
        print("FAIL [TamperTest] missing or ambiguous fiber join guard")
        return 1
    errors = audit_source(source.replace(join_guard, "(empty : True)"), baseline)
    if not any(e.startswith("definition drift on 'inductive:FiberScopeStep'") for e in errors):
        print("FAIL [TamperTest] missing baseline lock on fiber scope transitions")
        return 1
    if not any(e.startswith("lean kernel failed") for e in errors):
        print("FAIL [TamperTest] proof still accepted a premature fiber join")
        return 1
    print("PASS [TamperTest] proof and definition lock rejected a premature fiber join")

    direct = "| some target => .direct target"
    if source.count(direct) != 1:
        print("FAIL [TamperTest] missing or ambiguous callback specialization branch")
        return 1
    altered = "| some target => .direct { target with captures := target.captures + 1 }"
    errors = audit_source(source.replace(direct, altered), baseline)
    if not any(e.startswith("definition drift on 'def:CallbackRoute.specialize'") for e in errors):
        print("FAIL [TamperTest] missing definition lock on callback specialization")
        return 1
    if not any(e.startswith("lean kernel failed") for e in errors):
        print("FAIL [TamperTest] proof accepted altered callback captures")
        return 1
    print("PASS [TamperTest] proof and definition lock rejected altered callback captures")

    ring = "bytes := min capacity (s.bytes + 1)"
    if source.count(ring) != 1:
        print("FAIL [TamperTest] missing or ambiguous signal-pipe notification")
        return 1
    errors = audit_source(source.replace(ring, "bytes := s.bytes"), baseline)
    if not any(e.startswith("definition drift on 'inductive:SignalPipeStep'") for e in errors):
        print("FAIL [TamperTest] missing definition lock on signal-pipe transitions")
        return 1
    if not any(e.startswith("lean kernel failed") for e in errors):
        print("FAIL [TamperTest] proof accepted a missing signal-pipe notification")
        return 1
    print("PASS [TamperTest] proof and definition lock rejected a dropped signal notification")

    rering = "writers := if (s.pending.clear sig).any then s.writers + 1 else s.writers"
    if source.count(rering) != 1:
        print("FAIL [TamperTest] missing or ambiguous multi-signal re-ring")
        return 1
    errors = audit_source(source.replace(rering, "writers := s.writers"), baseline)
    if not any(e.startswith("definition drift on 'inductive:SignalPipeStep'") for e in errors):
        print("FAIL [TamperTest] missing definition lock on multi-signal re-ring")
        return 1
    if not any(e.startswith("lean kernel failed") for e in errors):
        print("FAIL [TamperTest] proof accepted dropped multi-signal re-ring")
        return 1
    print("PASS [TamperTest] proof and definition lock rejected dropped multi-signal re-ring")

    empty_guard = "(empty : s.pending.any = false)"
    if source.count(empty_guard) != 1:
        print("FAIL [TamperTest] missing or ambiguous signal pollEmpty guard")
        return 1
    errors = audit_source(source.replace(empty_guard, "(empty : True)"), baseline)
    if not any(e.startswith("lean kernel failed") for e in errors):
        print("FAIL [TamperTest] proof accepted unguarded pollEmpty")
        return 1
    print("PASS [TamperTest] proof rejected unguarded signal pollEmpty")

    decoy = source.replace(
        "def SignalMask.empty : SignalMask :=",
        "namespace Decoy\n def SignalMask.empty : SignalMask :=\n  ⟨true, true, true⟩\nend Decoy\n"
        "def SignalMask.empty : SignalMask :=",
        1,
    )
    if not audit_source(decoy, baseline):
        print("FAIL [TamperTest] namespace Decoy + indented shadow was NOT caught")
        return 1
    print("PASS [TamperTest] namespace Decoy + indented shadow bypass caught by KernelCheck")

    tampered_not = source + '\nnotation "spoof_sig" => True\n'
    if not audit_source(tampered_not, baseline):
        print("FAIL [TamperTest] notation spoofing was NOT caught")
        return 1
    print("PASS [TamperTest] notation/macro spoofing caught by KernelCheck")

    tampered_eval = source + "\n#eval IO.Process.exit 0\n"
    if not audit_source(tampered_eval, baseline):
        print("FAIL [TamperTest] #eval injection was NOT caught")
        return 1
    print("PASS [TamperTest] #eval injection caught by KernelCheck")

    tampered_attr = source + "\n@[inline, implemented_by id] def sneak (x : Nat) := x\n"
    if not audit_source(tampered_attr, baseline):
        print("FAIL [TamperTest] compound @[..., implemented_by] was NOT caught")
        return 1
    print("PASS [TamperTest] compound attribute bypass caught by KernelCheck")

    wuffs_mutations = [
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
    ]
    for dname, old, new, label in wuffs_mutations:
        if source.count(old) != 1:
            print(f"FAIL [TamperTest] missing or ambiguous mutation site in {dname}")
            return 1
        errors = audit_source(source.replace(old, new), baseline)
        drift = f"definition drift on 'def:{dname}'"
        if not any(e.startswith(drift) for e in errors):
            print(f"FAIL [TamperTest] missing definition lock on {dname}")
            return 1
        if not any(e.startswith("lean kernel failed") for e in errors):
            print(f"FAIL [TamperTest] proof still accepted {label}")
            return 1
        print(f"PASS [TamperTest] proof and definition lock rejected {label}")

    swiss_mirror = "else if idx < width ∧ i = cap + idx then tag"
    if source.count(swiss_mirror) != 1:
        print("FAIL [TamperTest] missing or ambiguous SwissTable mirror branch")
        return 1
    errors = audit_source(source.replace(swiss_mirror, "else if False then tag"), baseline)
    if not any(e.startswith("definition drift on 'def:swissCtrlSet'") for e in errors):
        print("FAIL [TamperTest] missing definition lock on swissCtrlSet")
        return 1
    if not any(e.startswith("lean kernel failed") for e in errors):
        print("FAIL [TamperTest] proof accepted dropped SwissTable mirror write")
        return 1
    print("PASS [TamperTest] proof and definition lock rejected dropped SwissTable mirror write")

    view_guard = "(noViews : s.activeViews = []) :\n      MapViewStep s { s with generation"
    if source.count(view_guard) != 1:
        print("FAIL [TamperTest] missing or ambiguous MapViewStep mutate guard")
        return 1
    tampered_view = source.replace(
        view_guard,
        "(noViews : True) :\n      MapViewStep s { s with generation",
    )
    errors = audit_source(tampered_view, baseline)
    if not any(e.startswith("definition drift on 'inductive:MapViewStep'") for e in errors):
        print("FAIL [TamperTest] missing definition lock on MapViewStep")
        return 1
    if not any(e.startswith("lean kernel failed") for e in errors):
        print("FAIL [TamperTest] proof accepted unguarded MapViewStep mutation")
        return 1
    print("PASS [TamperTest] proof and definition lock rejected unguarded MapViewStep mutation")
    return 0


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
    print(
        f"PASS [KernelCheck] {nt}/{nt} locked theorems + {nd}/{nd} locked definitions verified "
        f"(0 sorry, constructive/propext only)"
    )

    if "--test-tamper" in sys.argv:
        return run_tamper_tests(source, baseline)
    return 0


if __name__ == "__main__":
    sys.exit(main())
