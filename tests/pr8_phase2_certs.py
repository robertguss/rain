from concurrent.futures import ThreadPoolExecutor
import copy
import json
import pathlib
import subprocess
import sys
import tempfile
from typing import Any, Dict, List


REPO = pathlib.Path(__file__).resolve().parent.parent
RAIN = REPO / "tools" / "rain.py"
CHECK_CERTS = REPO / "formal" / "check_certs.py"

CORPUS = [
    "examples/wuffs_bounds.rain",
    "std/sort.rain",
    "std/http.rain",
    "std/base64.rain",
    "examples/workloads/telemetry_node.rain",
    "examples/workloads/edge_proxy.rain",
]

SYNTHETIC_LUF_RAIN = """module LufCertMultiHop

wire(be) struct SmallHdr {
    tag: u16,
    flags: u8,
    pad: u8,
    seq: u32
}

fn multi_hop_luf[r](buf: Slice(r), base: Int) -> Int {
    if base >= 0 and base <= 100000 {
        let mid = base + 4
        let top = mid + 4
        if top <= slice_len(buf) {
            let hdr = wire_view(SmallHdr, buf[base .. top])
            let b0 = buf[base]
            let b4 = buf[mid]
            let span = top - base
            let h = SmallHdr { tag: hdr.tag, flags: hdr.flags, pad: 0, seq: hdr.seq }
            return i64(h.tag) + i64(h.flags) + b0 + b4 + span
        }
    }
    return 0
}

fn main() -> Int {
    let s = str_slice("ABCDEFGH")
    return multi_hop_luf(s, 0)
}
"""


def run_emit_only(src: pathlib.Path, out_json: pathlib.Path) -> List[Dict[str, Any]]:
    r = subprocess.run(
        [sys.executable, "-B", str(RAIN), "check", "--emit-certs", str(out_json), str(src)],
        cwd=REPO,
        text=True,
        capture_output=True,
    )
    assert r.returncode == 0, f"rain check --emit-certs failed on {src}:\n{r.stdout}\n{r.stderr}"
    certs = json.loads(out_json.read_text(encoding="utf-8"))
    assert isinstance(certs, list) and len(certs) > 0, f"no certificates emitted for {src}"
    return certs


def run_verify_certs(certs_json: pathlib.Path, label: str) -> None:
    v = subprocess.run(
        [sys.executable, "-B", str(CHECK_CERTS), str(certs_json)],
        cwd=REPO,
        text=True,
        capture_output=True,
    )
    assert v.returncode == 0, f"Lean check_certs failed on {label}:\n{v.stdout}\n{v.stderr}"


def assert_tamper_rejected(
    tmp: pathlib.Path, name: str, base_cert: Dict[str, Any], mutated: Dict[str, Any]
) -> None:
    good_p = tmp / f"good_{name}.json"
    bad_p = tmp / f"bad_{name}.json"
    good_p.write_text(json.dumps([base_cert]), encoding="utf-8")
    bad_p.write_text(json.dumps([mutated]), encoding="utf-8")
    rg = subprocess.run(
        [sys.executable, "-B", str(CHECK_CERTS), str(good_p)],
        cwd=REPO,
        text=True,
        capture_output=True,
    )
    assert rg.returncode == 0, f"baseline cert for tamper '{name}' failed:\n{rg.stderr}"
    rb = subprocess.run(
        [sys.executable, "-B", str(CHECK_CERTS), str(bad_p)],
        cwd=REPO,
        text=True,
        capture_output=True,
    )
    assert rb.returncode != 0, f"tamper '{name}' was NOT rejected by RainCore.WuffsCert.check"


def main() -> int:
    total_certs = 0
    class_totals: Dict[str, int] = {}
    luf_total = 0
    all_certs_by_file: Dict[str, List[Dict[str, Any]]] = {}

    with tempfile.TemporaryDirectory(prefix="rain-certs-") as td:
        tmp = pathlib.Path(td)
        all_corpus_certs: List[Dict[str, Any]] = []
        for rel in CORPUS:
            src = REPO / rel
            out_json = tmp / (src.stem + ".certs.json")
            certs = run_emit_only(src, out_json)
            all_certs_by_file[rel] = certs
            all_corpus_certs.extend(certs)
            total_certs += len(certs)
            for c in certs:
                assert isinstance(c.get("module"), str) and c["module"], (
                    f"missing module metadata on cert in {rel}: {c}"
                )
                k = c["kind"]
                class_totals[k] = class_totals.get(k, 0) + 1
                if c.get("luf_edges") or c.get("hi_luf_edges"):
                    luf_total += 1

        edge_mods = {c["module"] for c in all_certs_by_file["examples/workloads/edge_proxy.rain"]}
        assert "EdgeProxy" in edge_mods and len(edge_mods) >= 5, (
            f"expected multi-module certs for edge_proxy.rain, got {sorted(edge_mods)}"
        )
        telem_mods = {
            c["module"] for c in all_certs_by_file["examples/workloads/telemetry_node.rain"]
        }
        assert "TelemetryNode" in telem_mods and len(telem_mods) >= 3, (
            f"expected multi-module certs for telemetry_node.rain, got {sorted(telem_mods)}"
        )

        synth_src = tmp / "luf_multihop.rain"
        synth_src.write_text(SYNTHETIC_LUF_RAIN, encoding="utf-8")
        synth_certs = run_emit_only(synth_src, tmp / "luf_multihop.certs.json")
        combined_json = tmp / "combined.certs.json"
        combined_json.write_text(
            json.dumps(all_corpus_certs + synth_certs), encoding="utf-8"
        )
        run_verify_certs(combined_json, "corpus + luf_multihop")
        assert any(
            c["kind"] == "index_bounds"
            and c.get("witness_mode") == "luf_rel"
            and len(c.get("luf_edges", [])) >= 2
            for c in synth_certs
        ), f"expected multi-hop index_bounds luf_rel cert in synthetic test: {synth_certs}"
        assert any(
            c["kind"] == "subslice_bounds"
            and c.get("need_len", 0) == 8
            and c.get("ord_mode") == "luf"
            and len(c.get("luf_edges", [])) > 0
            for c in synth_certs
        ), f"expected subslice_bounds wire_view LUF cert in synthetic test: {synth_certs}"

        required = {"arith_safe", "width_fits", "index_bounds", "subslice_bounds"}
        missing = required - set(class_totals.keys())
        assert not missing, f"missing emitted cert classes: {missing} (got {class_totals})"
        assert luf_total > 0, "expected at least one emitted LUF certificate in corpus"

        wuffs_certs = all_certs_by_file["examples/wuffs_bounds.rain"]
        telem_certs = all_certs_by_file["examples/workloads/telemetry_node.rain"]

        arith_c = next(c for c in wuffs_certs if c["kind"] == "arith_safe" and c["op"] == "add")
        bad_arith = copy.deepcopy(arith_c)
        bad_arith["a_hi"] = 9223372036854775807
        width_c = next(c for c in telem_certs if c["kind"] == "width_fits")
        bad_width = copy.deepcopy(width_c)
        bad_width["v_hi"] = bad_width["w_hi"] + 1

        idx_c = next(
            c
            for c in wuffs_certs
            if c["kind"] == "index_bounds" and c["witness_mode"] == "rel_direct"
        )
        bad_idx_lo = copy.deepcopy(idx_c)
        bad_idx_lo["i_lo"] = -1

        bad_idx_rel = copy.deepcopy(idx_c)
        bad_idx_rel["rel_offset"] = bad_idx_rel["expr_offset"]

        luf_sub = next(
            c
            for c in telem_certs
            if c["kind"] == "subslice_bounds"
            and c.get("need_len", 0) > 0
            and len(c.get("luf_edges", [])) > 0
        )
        bad_sub_lo = copy.deepcopy(luf_sub)
        bad_sub_lo["s_lo"] = -1

        bad_luf_delta = copy.deepcopy(luf_sub)
        bad_luf_delta["luf_edges"][0]["delta"] = -bad_luf_delta["luf_edges"][0]["delta"]

        bad_luf_link = copy.deepcopy(luf_sub)
        bad_luf_link["luf_edges"][0]["lhs"] = "tampered#999"

        bad_need = copy.deepcopy(luf_sub)
        bad_need["need_len"] = bad_need["luf_edges"][0]["delta"] + 1

        tamper_cases = [
            ("arith_overflow", arith_c, bad_arith),
            ("width_exceeds", width_c, bad_width),
            ("index_neg_lo", idx_c, bad_idx_lo),
            ("index_bad_rel", idx_c, bad_idx_rel),
            ("subslice_neg_start", luf_sub, bad_sub_lo),
            ("luf_flipped_delta", luf_sub, bad_luf_delta),
            ("luf_broken_chain", luf_sub, bad_luf_link),
            ("wire_view_need_exceeds", luf_sub, bad_need),
        ]
        with ThreadPoolExecutor(max_workers=4) as pool:
            futs = [
                pool.submit(assert_tamper_rejected, tmp, nm, base, bad)
                for nm, base, bad in tamper_cases
            ]
            for fut in futs:
                fut.result()

    summary = ", ".join(f"{k}={v}" for k, v in sorted(class_totals.items()))
    print(
        f"PASS [v0.8b Wuffs/LUF Lean certs] {total_certs}/{total_certs} multi-module corpus certs "
        f"({summary}, luf={luf_total}, edge_mods={len(edge_mods)}) + multi-hop LUF + "
        f"8 negative JSON tampers rejected"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
