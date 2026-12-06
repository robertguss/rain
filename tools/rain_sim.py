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
) -> Tuple[bool, int, str, str, Dict[str, Any]]:
    env = os.environ.copy()
    env["RAIN_SIM_SEED"] = hex(seed)
    env["RAIN_SIM_FAULTS"] = faults
    env["RAIN_SIM_RATE"] = str(rate)
    if mask is not None:
        env["RAIN_SIM_FAULT_MASK"] = hex(mask)
    else:
        env.pop("RAIN_SIM_FAULT_MASK", None)
    try:
        res = subprocess.run(
            [str(bin_path)], text=True, capture_output=True, env=env, timeout=30
        )
    except subprocess.TimeoutExpired as exc:
        out_s = exc.stdout if isinstance(exc.stdout, str) else ""
        err_s = exc.stderr if isinstance(exc.stderr, str) else ""
        tr = parse_trace(err_s)
        tr["deadlock"] = True
        tr.setdefault("events", 0)
        tr.setdefault("faults", 0)
        tr.setdefault("mask", "0x0")
        tr.setdefault("fired", [])
        return False, -9, out_s, err_s, tr
    trace = parse_trace(res.stderr)
    ok = res.returncode == 0
    return ok, res.returncode, res.stdout, res.stderr, trace


def shrink_fault_mask(
    bin_path: pathlib.Path,
    seed: int,
    faults: str,
    rate: int,
    init_mask: int,
) -> Tuple[int, Dict[str, Any], int]:
    cur_mask = init_mask
    best_trace: Dict[str, Any] = {}
    steps = 0
    ok0, _, _, _, tr0 = run_sim_once(bin_path, seed, faults, rate, mask=cur_mask)
    steps += 1
    if ok0:
        return init_mask, tr0, steps
    best_trace = tr0
    changed = True
    while changed:
        changed = False
        nbits = cur_mask.bit_length()
        for bit in range(nbits):
            if (cur_mask & (1 << bit)) == 0:
                continue
            cand = cur_mask & ~(1 << bit)
            ok, _, _, _, tr = run_sim_once(bin_path, seed, faults, rate, mask=cand)
            steps += 1
            if not ok:
                cur_mask = cand
                best_trace = tr
                changed = True
                break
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
    }
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--seeds" and i + 1 < len(args):
            cfg["seeds"] = int(args[i + 1])
            i += 2
        elif a == "--seed" and i + 1 < len(args):
            cfg["seed"] = int(args[i + 1], 0)
            i += 2
        elif a == "--mask" and i + 1 < len(args):
            cfg["mask"] = int(args[i + 1], 0)
            i += 2
        elif a == "--faults" and i + 1 < len(args):
            cfg["faults"] = args[i + 1]
            i += 2
        elif a == "--rate" and i + 1 < len(args):
            cfg["rate"] = int(args[i + 1])
            i += 2
        elif a == "--jobs" and i + 1 < len(args):
            raw_j = args[i + 1]
            cfg["jobs"] = (os.cpu_count() or 1) if raw_j in ("0", "auto") else max(1, int(raw_j))
            i += 2
        elif a == "--mode" and i + 1 < len(args):
            cfg["mode"] = args[i + 1]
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
        else:
            cfg["file"] = args[i]
            i += 1
    return cfg


def main() -> int:
    from rain import build_rain_target, cache_root, ensure_rainc, strip_line_comments

    cfg = parse_cli(sys.argv[1:])
    if not cfg["file"]:
        print(
            "usage: rain sim [--seeds N] [--seed HEX] [--mask HEX] [--faults LIST] "
            "[--rate PCT] [--jobs N] [--mode auto|test|run] [--shrink] "
            "[--sanitize] [--json] FILE",
            file=sys.stderr,
        )
        return 2
    src_path = pathlib.Path(cfg["file"])
    if cfg["mode"] == "auto":
        has_tests = bool(TEST_DECL_RE.search(strip_line_comments(src_path.read_text())))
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
        sim=True,
    )

    if cfg["seed"] is not None:
        seed_list = [cfg["seed"]]
    else:
        base = 0x5241494E00000001
        seed_list = [base + idx for idx in range(cfg["seeds"])]

    passed = 0
    failed = 0
    total_events = 0
    total_faults = 0
    first_fail: Optional[Dict[str, Any]] = None
    shrunk_info: Optional[Dict[str, Any]] = None

    jobs = int(cfg["jobs"])
    results_by_idx: Dict[int, Tuple[int, bool, int, str, str, Dict[str, Any]]] = {}
    if jobs > 1 and len(seed_list) > 1:
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as pool:
            futs = [
                pool.submit(
                    run_sim_once, bin_path, s, cfg["faults"], cfg["rate"], cfg["mask"]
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
    else:
        for idx, s in enumerate(seed_list):
            ok, rc, out, err, trace = run_sim_once(
                bin_path, s, cfg["faults"], cfg["rate"], mask=cfg["mask"]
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
            if first_fail is None:
                first_fail = {
                    "seed": hex(s),
                    "rc": rc,
                    "deadlock": bool(trace.get("deadlock", False)),
                    "mask": trace.get("mask", "0x0"),
                    "fired": trace.get("fired", []),
                    "stdout": out.strip(),
                }
                if cfg["shrink"] and cfg["mask"] is None:
                    raw_mask = int(trace.get("mask", "0x0"), 0)
                    if raw_mask != 0:
                        min_mask, min_trace, shrink_steps = shrink_fault_mask(
                            bin_path, s, cfg["faults"], cfg["rate"], raw_mask
                        )
                        shrunk_info = {
                            "seed": hex(s),
                            "original_mask": hex(raw_mask),
                            "minimal_mask": hex(min_mask),
                            "minimal_fault_count": bin(min_mask).count("1"),
                            "shrink_steps": shrink_steps,
                            "fired": min_trace.get("fired", []),
                            "replay_cmd": (
                                f"rain sim --seed {hex(s)} --mask {hex(min_mask)} "
                                f"--faults {cfg['faults']} --rate {cfg['rate']} "
                                f"--mode {cfg['mode']} {cfg['file']}"
                            ),
                        }
            break

    report: Dict[str, Any] = {
        "ok": failed == 0,
        "file": str(cfg["file"]),
        "mode": cfg["mode"],
        "faults": cfg["faults"],
        "rate": cfg["rate"],
        "seeds_run": passed + failed,
        "passed": passed,
        "failed": failed,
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
        if shrunk_info:
            print(
                f"SHRUNK {shrunk_info['original_mask']} -> {shrunk_info['minimal_mask']} "
                f"({shrunk_info['minimal_fault_count']} fault(s) in "
                f"{shrunk_info['shrink_steps']} steps): {shrunk_info['replay_cmd']}"
            )
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
