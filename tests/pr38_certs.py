import json
import pathlib
import re
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import rain

PROGRAM = """module SwapCert

fn guarded(xs: inout List(Int), i: Int) -> Unit {
    if list_len(read xs) >= 2 and i >= 0 and i < list_len(read xs) {
        if i == 0 {
            _ = list_swap(inout xs, i, 1)
        }
        _ = list_swap(inout xs, 0, i)
        list_clear(inout xs)
        _ = list_swap(inout xs, i, 1)
    }
}

fn conditional(xs: inout List(Int), i: Int) -> Unit {
    if list_len(read xs) >= 2 {
        if i >= 0 and i < list_len(read xs) {
            _ = list_swap(inout xs, i, 1)
        }
    }
}

fn offsets(xs: inout List(Int), i: Int) -> Unit {
    if i >= 0 and i < 1000 {
        let upper = i + 2
        if upper <= list_len(read xs) {
            _ = list_swap(inout xs, i, upper - 1)
        }
    }
}

fn checked(xs: inout List(Int), ys: read List(Int)) -> Result(Unit, Int) {
    if list_len(read xs) >= 2 and list_len(read ys) > 0 {
        return list_swap(inout xs, 0, ys[0])
    }
    return err(1)
}

fn main() -> Int {
    return 0
}
"""


def verify(src, certs):
    return subprocess.run(
        [sys.executable, "-B", ROOT / "formal/check_certs.py", "--source", src, certs],
        cwd=ROOT, capture_output=True, text=True, timeout=90,
    )


def main():
    with tempfile.TemporaryDirectory(prefix="rain-swap-certs-") as td:
        src = pathlib.Path(td) / "swap.rain"
        src.write_text(PROGRAM)
        out = src.with_suffix(".c")
        certs = src.with_suffix(".json")
        cc = rain.ensure_rainc(rain.cache_root())
        subprocess.run([cc, "emit-c", "--mode", "main", src, "-o", out], check=True)
        calls = re.findall(r"^    .*?rain_list_(c?swap(?:_u)?)_Int\(", out.read_text(), re.M)
        assert calls == ["cswap_u", "swap_u", "swap", "swap_u", "swap_u", "swap"], calls
        subprocess.run([cc, "check", "--emit-certs", certs, src], check=True)
        data = json.loads(certs.read_text())
        indices = [c for c in data if c["kind"] == "index_bounds"]
        swaps = [c for c in indices if "swap_peer" in c]
        assert len(swaps) == 2 * sum(name.endswith("_u") for name in calls)
        assert len({(c["line"], c["col"]) for c in swaps}) == len(swaps)
        assert [c["fn"] for c in indices if "swap_peer" not in c] == ["checked"]
        assert swaps[0]["witness_mode"] == "rel_direct"
        assert swaps[0]["prov"]["guard_line"] == swaps[0]["line"] - 2
        assert swaps[0]["i_hi"] > 0
        assert swaps[4]["prov"]["guard_line"] == swaps[4]["line"] - 1
        assert swaps[6]["witness_mode"] == "luf_rel" and swaps[6]["luf_edges"]
        assert swaps[7]["expr_offset"] == -1
        result = verify(src, certs)
        assert result.returncode == 0, (result.stdout, result.stderr)
        certs.write_text(json.dumps([c for c in data if c is not swaps[0]]))
        bad = verify(src, certs)
        assert bad.returncode != 0 and "missing paired" in bad.stderr, bad
        swaps[1]["i_hi"] = swaps[1]["len_lo"]
        certs.write_text(json.dumps(data))
        bad = verify(src, certs)
        assert bad.returncode != 0 and "FAIL cert" in bad.stderr, bad
        print("PASS [pr38] swap and cswap bounds, fallback, guard provenance and tamper checks")


if __name__ == "__main__":
    main()
