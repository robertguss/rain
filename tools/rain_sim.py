import concurrent.futures
import json
import os
import pathlib
import re
import subprocess
import sys
from typing import Any, Dict, List, Optional, Tuple

sys.dont_write_bytecode = True

TEST_DECL_RE = re.compile(r'^\s*test\s+"', re.MULTILINE)
VALID_FAULTS = {"net", "files", "clock", "oom", "sched", "crash", "all", "none"}


def strip_rain_strings_and_comments(text: str) -> str:
    out: List[str] = []
    i = 0
    n = len(text)
    in_str = False
    in_chr = False
    while i < n:
        c = text[i]
        if c == "\n":
            in_str = False
            in_chr = False
            out.append(c)
            i += 1
        elif in_str:
            if c == "\\" and i + 1 < n:
                i += 2
            elif c == '"':
                in_str = False
                out.append('"')
                i += 1
            else:
                i += 1
        elif in_chr:
            if c == "\\" and i + 1 < n:
                i += 2
            elif c == "'":
                in_chr = False
                i += 1
            else:
                i += 1
        elif c == '"':
            in_str = True
            out.append('"')
            i += 1
        elif c == "'":
            in_chr = True
            i += 1
        elif c == "/" and i + 1 < n and text[i + 1] == "/":
            while i < n and text[i] != "\n":
                i += 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def parse_trace(stderr_text: str) -> Dict[str, Any]:
    for line in reversed(stderr_text.splitlines()):
        if line.startswith("RAIN_SIM_TRACE:"):
            try:
                return json.loads(line[len("RAIN_SIM_TRACE:"):])
            except json.JSONDecodeError:
                return {}
    return {}


def run_sim_once(
    bin_path: pathlib.Path,
    seed: int,
    faults: str,
    rate: int,
    mask: Optional[int] = None,
    max_events: Optional[int] = None,
    max_file_bytes: Optional[int] = None,
) -> Tuple[bool, int, str, str, Dict[str, Any]]:
    env = os.environ.copy()
    env["RAIN_SIM_SEED"] = hex(seed)
    env["RAIN_SIM_FAULTS"] = faults
    env["RAIN_SIM_RATE"] = str(rate)
    if mask is not None:
        env["RAIN_SIM_FAULT_MASK"] = hex(mask)
    else:
        env.pop("RAIN_SIM_FAULT_MASK", None)
    if max_events is not None:
        env["RAIN_SIM_MAX_EVENTS"] = str(max_events)
    else:
        env.pop("RAIN_SIM_MAX_EVENTS", None)
    if max_file_bytes is not None:
        env["RAIN_SIM_MAX_FILE_BYTES"] = str(max_file_bytes)
    else:
        env.pop("RAIN_SIM_MAX_FILE_BYTES", None)
    try:
        res = subprocess.run(
            [str(bin_path)], text=True, capture_output=True, env=env, timeout=30
        )
    except subprocess.TimeoutExpired as exc:
        out_s = (
            exc.stdout.decode("utf-8", errors="replace")
            if isinstance(exc.stdout, bytes)
            else (exc.stdout if isinstance(exc.stdout, str) else "")
        )
        err_s = (
            exc.stderr.decode("utf-8", errors="replace")
            if isinstance(exc.stderr, bytes)
            else (exc.stderr if isinstance(exc.stderr, str) else "")
        )
        tr = parse_trace(err_s)
        tr["deadlock"] = True
        tr.setdefault("events", 0)
        tr.setdefault("faults", 0)
        tr.setdefault("mask", "0x0")
        tr.setdefault("fired", [])
        return False, -9, out_s, err_s, tr
    trace = parse_trace(res.stderr)
    overflow = bool(trace.get("overflow", False)) or res.returncode == 98
    if overflow:
        trace["overflow"] = True
    ok = res.returncode == 0 and not overflow
    return ok, res.returncode, res.stdout, res.stderr, trace


def failure_signature(
    rc: int, trace: Dict[str, Any], stdout: str, stderr: str
) -> Tuple[int, bool, bool, str]:
    deadlock = bool(trace.get("deadlock", False))
    overflow = bool(trace.get("overflow", False)) or rc == 98
    sig_line = ""
    for ln in stderr.splitlines():
        s = ln.strip()
        if "RAIN_PANIC" in s or "FAIL" in s or "AddressSanitizer" in s:
            sig_line = s
            break
    if not sig_line and stdout.strip():
        try:
            tj = json.loads(stdout)
            if isinstance(tj, dict) and isinstance(tj.get("tests"), list):
                fails = [
                    f"{t.get('name', '')}:{t.get('line', 0)}:{t.get('code', 0)}"
                    for t in tj["tests"]
                    if isinstance(t, dict) and not t.get("ok", True)
                ]
                sig_line = ",".join(fails)
        except json.JSONDecodeError:
            pass
    return rc, deadlock, overflow, sig_line


def shrink_fault_mask(
    bin_path: pathlib.Path,
    seed: int,
    faults: str,
    rate: int,
    init_mask: int,
    max_events: Optional[int] = None,
    max_file_bytes: Optional[int] = None,
) -> Tuple[int, Dict[str, Any], int]:
    cur_mask = init_mask
    best_trace: Dict[str, Any] = {}
    steps = 0
    ok0, rc0, out0, err0, tr0 = run_sim_once(
        bin_path, seed, faults, rate, mask=cur_mask,
        max_events=max_events, max_file_bytes=max_file_bytes,
    )
    steps += 1
    if ok0:
        return init_mask, tr0, steps
    sig0 = failure_signature(rc0, tr0, out0, err0)
    best_trace = tr0
    ok_z, rc_z, out_z, err_z, tr_z = run_sim_once(
        bin_path, seed, faults, rate, mask=0,
        max_events=max_events, max_file_bytes=max_file_bytes,
    )
    steps += 1
    if not ok_z and failure_signature(rc_z, tr_z, out_z, err_z) == sig0:
        return 0, tr_z, steps
    bits = [b for b in range(cur_mask.bit_length()) if (cur_mask & (1 << b)) != 0]
    n = 2
    while len(bits) > 1:
        chunk_size = max(1, (len(bits) + n - 1) // n)
        reduced = False
        for start in range(0, len(bits), chunk_size):
            subset = bits[start : start + chunk_size]
            if len(subset) == len(bits):
                continue
            cand = 0
            for b in subset:
                cand |= 1 << b
            ok, rc, out, err, tr = run_sim_once(
                bin_path, seed, faults, rate, mask=cand,
                max_events=max_events, max_file_bytes=max_file_bytes,
            )
            steps += 1
            if not ok and failure_signature(rc, tr, out, err) == sig0:
                bits = subset
                cur_mask = cand
                best_trace = tr
                n = 2
                reduced = True
                break
        if reduced:
            continue
        for start in range(0, len(bits), chunk_size):
            comp = bits[:start] + bits[start + chunk_size :]
            if not comp:
                continue
            cand = 0
            for b in comp:
                cand |= 1 << b
            ok, rc, out, err, tr = run_sim_once(
                bin_path, seed, faults, rate, mask=cand,
                max_events=max_events, max_file_bytes=max_file_bytes,
            )
            steps += 1
            if not ok and failure_signature(rc, tr, out, err) == sig0:
                bits = comp
                cur_mask = cand
                best_trace = tr
                n = max(n - 1, 2)
                reduced = True
                break
        if not reduced:
            if n >= len(bits):
                break
            n = min(len(bits), n * 2)
    return cur_mask, best_trace, steps


def parse_cli(args: List[str]) -> Dict[str, Any]:
    cfg: Dict[str, Any] = {
        "seeds": 50,
        "seed": None,
        "mask": None,
        "faults": "net,files,clock,oom,sched,crash",
        "rate": 20,
        "jobs": 1,
        "mode": "auto",
        "shrink": False,
        "sanitize": False,
        "as_json": False,
        "file": None,
        "ffi_manifest": None,
        "max_events": None,
        "max_file_bytes": None,
    }
    val_flags = (
        "--seeds", "--seed", "--mask", "--faults", "--rate", "--jobs",
        "--mode", "--ffi", "--max-events", "--max-file-bytes",
    )
    i = 0
    while i < len(args):
        a = args[i]
        if a in val_flags:
            if i + 1 >= len(args):
                raise ValueError(f"missing value for {a}")
            val = args[i + 1]
            if a == "--seeds":
                cfg["seeds"] = int(val)
            elif a == "--seed":
                cfg["seed"] = int(val, 0)
            elif a == "--mask":
                cfg["mask"] = int(val, 0)
            elif a == "--faults":
                cfg["faults"] = val
            elif a == "--rate":
                cfg["rate"] = int(val)
            elif a == "--max-events":
                cfg["max_events"] = int(val, 0)
            elif a == "--max-file-bytes":
                cfg["max_file_bytes"] = int(val, 0)
            elif a == "--jobs":
                if val in ("0", "auto"):
                    cfg["jobs"] = os.cpu_count() or 1
                else:
                    jv = int(val)
                    if jv < 0:
                        raise ValueError("--jobs must be >= 0 or 'auto'")
                    cfg["jobs"] = jv
            elif a == "--mode":
                if val not in ("auto", "test", "run", "bin"):
                    raise ValueError(f"invalid --mode '{val}' (use auto|test|run|bin)")
                cfg["mode"] = val
            elif a == "--ffi":
                cfg["ffi_manifest"] = pathlib.Path(val)
            i += 2
        elif a == "--shrink":
            cfg["shrink"] = True
            i += 1
        elif a == "--sanitize":
            cfg["sanitize"] = True
            i += 1
        elif a == "--json":
            cfg["as_json"] = True
            i += 1
        elif a.startswith("--"):
            raise ValueError(f"unknown flag: {a}")
        else:
            cfg["file"] = a
            i += 1
    if cfg["seeds"] <= 0:
        raise ValueError("--seeds must be >= 1")
    if cfg["rate"] < 0 or cfg["rate"] > 100:
        raise ValueError("--rate must be between 0 and 100")
    if cfg["max_events"] is not None and not (64 <= cfg["max_events"] <= 262144):
        raise ValueError("--max-events must be between 64 and 262144")
    if cfg["max_file_bytes"] is not None and not (1024 <= cfg["max_file_bytes"] <= 268435456):
        raise ValueError("--max-file-bytes must be between 1024 and 268435456")
    raw_faults = [tok.strip() for tok in cfg["faults"].split(",") if tok.strip()]
    if not raw_faults:
        raise ValueError("--faults cannot be empty")
    bad_faults = [tok for tok in raw_faults if tok not in VALID_FAULTS]
    if bad_faults:
        raise ValueError(f"unknown --faults token(s): {bad_faults} (valid: {sorted(VALID_FAULTS)})")
    return cfg


def extract_stderr_snippet(err_text: str) -> str:
    kept = [
        ln for ln in err_text.splitlines() if ln.strip() and not ln.startswith("RAIN_SIM_TRACE:")
    ]
    joined = "\n".join(kept).strip()
    return joined[:500]


def main() -> int:
    from rain import build_rain_target, cache_root, default_project_entry, ensure_rainc

    want_json = "--json" in sys.argv[1:]
    try:
        cfg = parse_cli(sys.argv[1:])
    except ValueError as exc:
        if want_json:
            print(json.dumps({"ok": False, "error": f"rain sim error: {exc}"}))
        else:
            print(f"rain sim error: {exc}", file=sys.stderr)
        return 2
    if not cfg["file"]:
        entry = default_project_entry()
        if entry is not None:
            cfg["file"] = str(entry)
    if not cfg["file"]:
        msg = (
            "usage: rain sim [--seeds N] [--seed HEX] [--mask HEX] [--faults LIST] "
            "[--rate PCT] [--max-events N] [--max-file-bytes N] [--jobs N] "
            "[--mode auto|test|run|bin] [--shrink] [--sanitize] [--json] "
            "[--ffi MANIFEST] FILE"
        )
        if cfg["as_json"]:
            print(json.dumps({"ok": False, "error": msg}))
        else:
            print(msg, file=sys.stderr)
        return 2
    src_path = pathlib.Path(cfg["file"])
    if not src_path.is_file():
        msg = f"rain sim: file not found: {src_path}"
        if cfg["as_json"]:
            print(json.dumps({"ok": False, "error": msg}))
        else:
            print(msg, file=sys.stderr)
        return 1
    if cfg["mode"] == "auto":
        has_tests = bool(TEST_DECL_RE.search(strip_rain_strings_and_comments(src_path.read_text())))
        entry_mode = "test" if has_tests else "bin"
    elif cfg["mode"] == "test":
        entry_mode = "test"
    else:
        entry_mode = "bin"
    cfg["mode"] = "test" if entry_mode == "test" else "bin"
    root = cache_root()
    rainc = ensure_rainc(root, sanitize=cfg["sanitize"])
    bin_path = build_rain_target(
        rainc,
        root,
        src_path,
        entry_mode,
        release=False,
        sanitize=cfg["sanitize"],
        ffi_manifest=cfg["ffi_manifest"],
        sim=True,
    )

    if cfg["seed"] is not None:
        seed_list = [cfg["seed"]]
    else:
        base = 0x5241494E00000001
        seed_list = [base + idx for idx in range(cfg["seeds"])]

    passed = 0
    failed = 0
    overflows = 0
    total_events = 0
    total_faults = 0
    first_fail: Optional[Dict[str, Any]] = None
    shrunk_info: Optional[Dict[str, Any]] = None

    jobs = int(cfg["jobs"])
    results_by_idx: Dict[int, Tuple[int, bool, int, str, str, Dict[str, Any]]] = {}
    if jobs > 1 and len(seed_list) > 1:
        pool = concurrent.futures.ThreadPoolExecutor(max_workers=jobs)
        try:
            futs = [
                pool.submit(
                    run_sim_once, bin_path, s, cfg["faults"], cfg["rate"], cfg["mask"],
                    cfg["max_events"], cfg["max_file_bytes"],
                )
                for s in seed_list
            ]
            for idx, (s, fut) in enumerate(zip(seed_list, futs)):
                ok, rc, out, err, trace = fut.result()
                results_by_idx[idx] = (s, ok, rc, out, err, trace)
                if not ok:
                    for rem in futs[idx + 1 :]:
                        rem.cancel()
                    break
        finally:
            pool.shutdown(wait=False, cancel_futures=True)
    else:
        for idx, s in enumerate(seed_list):
            ok, rc, out, err, trace = run_sim_once(
                bin_path, s, cfg["faults"], cfg["rate"], mask=cfg["mask"],
                max_events=cfg["max_events"], max_file_bytes=cfg["max_file_bytes"],
            )
            results_by_idx[idx] = (s, ok, rc, out, err, trace)
            if not ok:
                break

    for idx in sorted(results_by_idx):
        s, ok, rc, out, err, trace = results_by_idx[idx]
        total_events += int(trace.get("events", 0))
        total_faults += int(trace.get("faults", 0))
        if ok:
            passed += 1
        else:
            failed += 1
            is_overflow = bool(trace.get("overflow", False)) or rc == 98
            if is_overflow:
                overflows += 1
            if first_fail is None:
                first_fail = {
                    "seed": hex(s),
                    "rc": rc,
                    "deadlock": bool(trace.get("deadlock", False)),
                    "overflow": is_overflow,
                    "mask": trace.get("mask", "0x0"),
                    "fired": trace.get("fired", []),
                    "stdout": out.strip(),
                    "stderr": extract_stderr_snippet(err),
                }
                if cfg["shrink"] and cfg["mask"] is None and not is_overflow:
                    raw_mask = int(trace.get("mask", "0x0"), 0)
                    if raw_mask != 0:
                        min_mask, min_trace, shrink_steps = shrink_fault_mask(
                            bin_path, s, cfg["faults"], cfg["rate"], raw_mask,
                            max_events=cfg["max_events"], max_file_bytes=cfg["max_file_bytes"],
                        )
                        extra_lim = ""
                        if cfg["max_events"] is not None:
                            extra_lim += f" --max-events {cfg['max_events']}"
                        if cfg["max_file_bytes"] is not None:
                            extra_lim += f" --max-file-bytes {cfg['max_file_bytes']}"
                        shrunk_info = {
                            "seed": hex(s),
                            "original_mask": hex(raw_mask),
                            "minimal_mask": hex(min_mask),
                            "minimal_fault_count": bin(min_mask).count("1"),
                            "shrink_steps": shrink_steps,
                            "fired": min_trace.get("fired", []),
                            "replay_cmd": (
                                f"rain sim --seed {hex(s)} --mask {hex(min_mask)} "
                                f"--faults {cfg['faults']} --rate {cfg['rate']}"
                                f"{extra_lim} --mode {cfg['mode']}"
                                + (f" --ffi {cfg['ffi_manifest']}" if cfg["ffi_manifest"] else "")
                                + f" {cfg['file']}"
                            ),
                        }
            break

    report: Dict[str, Any] = {
        "ok": failed == 0,
        "file": str(cfg["file"]),
        "mode": cfg["mode"],
        "faults": cfg["faults"],
        "rate": cfg["rate"],
        "max_events": cfg["max_events"] if cfg["max_events"] is not None else 4096,
        "max_file_bytes": cfg["max_file_bytes"] if cfg["max_file_bytes"] is not None else 65536,
        "seeds_run": passed + failed,
        "passed": passed,
        "failed": failed,
        "overflows": overflows,
        "events_observed": total_events,
        "faults_injected": total_faults,
        "first_failure": first_fail,
        "shrunk": shrunk_info,
    }
    if cfg["as_json"]:
        print(json.dumps(report))
    else:
        status = "PASS" if report["ok"] else "FAIL"
        print(
            f"{status} [rain sim] {cfg['file']}: {passed}/{passed + failed} seeds passed "
            f"(events={total_events}, faults_injected={total_faults})"
        )
        if first_fail and first_fail.get("deadlock"):
            print(
                f"DEADLOCK DETECTED on seed {first_fail['seed']} (rc={first_fail['rc']})"
            )
        if first_fail and first_fail.get("overflow"):
            print(
                f"SIM EVENT OVERFLOW on seed {first_fail['seed']} (rc={first_fail['rc']})"
            )
        if first_fail and first_fail.get("stderr"):
            print(f"STDERR ({first_fail['seed']}): {first_fail['stderr']}")
        if shrunk_info:
            print(
                f"SHRUNK {shrunk_info['original_mask']} -> {shrunk_info['minimal_mask']} "
                f"({shrunk_info['minimal_fault_count']} fault(s) in "
                f"{shrunk_info['shrink_steps']} steps): {shrunk_info['replay_cmd']}"
            )
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
