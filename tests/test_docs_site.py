import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent


def main() -> int:
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="rain-docs-test-"))
    try:
        cmd = [sys.executable, "-B", str(REPO_ROOT / "tools" / "rain_docs.py"),
               "--out", str(tmp), "--check"]
        res = subprocess.run(cmd, cwd=REPO_ROOT, text=True, capture_output=True)
        if res.returncode != 0:
            raise AssertionError(f"rain_docs failed:\n{res.stdout}\n{res.stderr}")

        for rel in (
            ".nojekyll",
            "index.html",
            "zed.html",
            "compare/index.html",
            "compare/rust.html",
            "compare/go.html",
            "compare/zig.html",
            "compare/c.html",
            "stdlib.html",
            "workloads.html",
            "docs/reference.html",
            "docs/charter.html",
            "docs/roadmap.html",
            "docs/style.html",
            "docs/readme.html",
            "research/15-v07-pressure-test.html",
            "research/18-v08-phase2-results.html",
            "research/19-v08-pressure-test.html",
            "spikes/index.html",
            "assets/site.css",
            "assets/site.js",
            "search-index.json",
        ):
            assert (tmp / rel).is_file(), f"missing generated file: {rel}"

        std_html = (tmp / "stdlib.html").read_text()
        for mod in ("Base64", "Cli", "Crypto", "Fmt", "Http", "Json",
                    "Log", "Math", "Path", "Sort", "Url", "Utf8"):
            assert f"import std.{mod}" in std_html, f"missing std.{mod} in stdlib.html"

        wl_html = (tmp / "workloads.html").read_text()
        for wl in ("edge_proxy", "http_gateway", "telemetry_node", "resp_db", "raft_lite"):
            assert wl in wl_html, f"missing workload {wl} in workloads.html"

        cmp_html = (tmp / "compare" / "rust.html").read_text()
        assert "Rain vs. Rust" in cmp_html
        assert "Where Rust Wins Decisively Today" in cmp_html

        home_html = (tmp / "index.html").read_text()
        locks = json.loads((REPO_ROOT / "formal/baseline.json").read_text())
        assert f"{len(locks['theorems'])} locked Lean theorems" in home_html
        assert f"{len(locks['definitions'])} locked defs" in home_html

        bad_cmd = [sys.executable, "-B", str(REPO_ROOT / "tools" / "rain_docs.py"),
                   "--out", str(REPO_ROOT / "bad_out")]
        bad_res = subprocess.run(bad_cmd, cwd=REPO_ROOT, text=True, capture_output=True)
        assert bad_res.returncode != 0, "expected rain_docs to reject in-repo --out"
        assert not (REPO_ROOT / "bad_out").exists(), "in-repo --out created directory"

        items = json.loads((tmp / "search-index.json").read_text())
        urls = {item["url"].split("#", 1)[0] for item in items}
        for u in urls:
            assert (tmp / u).is_file(), f"search index points to missing page: {u}"

        print(
            f"PASS [test_docs_site] verified build, stdlib, workloads, "
            f"search ({len(items)} items)"
        )
        return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
