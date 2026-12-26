import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True

REPO_ROOT = pathlib.Path(__file__).resolve().parent.parent


def main() -> int:
    tmp = pathlib.Path(tempfile.mkdtemp(prefix="rain-docs-test-"))
    try:
        cmd = [sys.executable, "-B", str(REPO_ROOT / "site" / "build.py"),
               "--out", str(tmp), "--check"]
        res = subprocess.run(cmd, cwd=REPO_ROOT, text=True, capture_output=True)
        if res.returncode != 0:
            raise AssertionError(f"rain_docs failed:\n{res.stdout}\n{res.stderr}")

        for rel in (
            ".nojekyll",
            "index.html",
            "stdlib.html",
            "workloads.html",
            "docs/reference.html",
            "docs/agent_spec.html",
            "docs/charter.html",
            "docs/strategic_roadmap.html",
            "docs/roadmap.html",
            "docs/style.html",
            "docs/readme.html",
            "docs/quickstart.html",
            "assets/site.css",
            "assets/site.js",
            "search-index.json",
        ):
            assert (tmp / rel).is_file(), f"missing generated file: {rel}"

        for removed in ("zed.html", "compare", "research", "spikes"):
            assert not (tmp / removed).exists(), f"stale archive path still generated: {removed}"

        std_html = (tmp / "stdlib.html").read_text()
        for mod in ("Base64", "Cli", "Crypto", "Fmt", "Http", "Json",
                    "Log", "Math", "Path", "Rand", "Regex", "Sort",
                    "Str", "Time", "Url", "Utf8"):
            assert f"import std.{mod}" in std_html, f"missing std.{mod} in stdlib.html"

        wl_html = (tmp / "workloads.html").read_text()
        for wl in ("edge_proxy", "http_gateway", "telemetry_node", "resp_db", "raft_lite"):
            assert wl in wl_html, f"missing workload {wl} in workloads.html"

        roadmap_html = (tmp / "docs" / "roadmap.html").read_text()
        assert "Phase 0" in roadmap_html
        assert "Phase 4" in roadmap_html

        home_html = (tmp / "index.html").read_text()
        locks = json.loads((REPO_ROOT / "formal/baseline.json").read_text())
        assert f"{len(locks['theorems'])} locked Lean theorems" in home_html
        assert f"{len(locks['definitions'])} locked defs" in home_html
        assert "20 tamper checks" in home_html
        assert "docs/strategic_roadmap.html" in home_html
        assert "docs/agent_spec.html" in home_html
        as_res = subprocess.run(
            [sys.executable, "-B", str(REPO_ROOT / "tools" / "build_agent_spec.py"), "--check"],
            cwd=REPO_ROOT,
            text=True,
            capture_output=True,
        )
        assert as_res.returncode == 0, f"agent_spec check failed:\n{as_res.stdout}\n{as_res.stderr}"

        bad_cmd = [sys.executable, "-B", str(REPO_ROOT / "site" / "build.py"),
                   "--out", str(REPO_ROOT / "bad_out")]
        bad_res = subprocess.run(bad_cmd, cwd=REPO_ROOT, text=True, capture_output=True)
        assert bad_res.returncode != 0, "expected rain_docs to reject in-repo --out"
        assert not (REPO_ROOT / "bad_out").exists(), "in-repo --out created directory"

        items = json.loads((tmp / "search-index.json").read_text())
        urls = {item["url"].split("#", 1)[0] for item in items}
        for u in urls:
            assert (tmp / u).is_file(), f"search index points to missing page: {u}"

        qs_md = (REPO_ROOT / "docs" / "QUICKSTART.md").read_text(encoding="utf-8")
        rain_blocks = re.findall(r"```rain\n(.*?)```", qs_md, re.DOTALL)
        assert len(rain_blocks) >= 1, "expected at least one ```rain block in docs/QUICKSTART.md"
        qs_file = tmp / "quickstart_demo.rain"
        qs_file.write_text(rain_blocks[0], encoding="utf-8")
        cache = pathlib.Path(os.getenv("RAIN_CACHE_DIR") or tmp / "cache").absolute()
        qs_env = dict(os.environ, RAIN_CACHE_DIR=str(cache), RAIN_CHECK_LEAKS="1")
        cli = [str(REPO_ROOT / "bin" / "rain")]
        f_res = subprocess.run(
            cli + ["format", "--check", "--forbid-comments", str(qs_file)],
            cwd=REPO_ROOT,
            env=qs_env,
            text=True,
            capture_output=True,
        )
        assert f_res.returncode == 0, (
            f"QUICKSTART snippet format failed:\n{f_res.stdout}\n{f_res.stderr}"
        )
        t_res = subprocess.run(
            cli + ["test", "--sanitize", str(qs_file)],
            cwd=REPO_ROOT,
            env=qs_env,
            text=True,
            capture_output=True,
        )
        assert t_res.returncode == 0 and "1 passed, 0 failed" in t_res.stdout, (
            f"QUICKSTART snippet test failed:\n{t_res.stdout}\n{t_res.stderr}"
        )
        r_res = subprocess.run(
            cli + ["run", str(qs_file), "--", "9090"],
            cwd=REPO_ROOT,
            env=qs_env,
            text=True,
            capture_output=True,
        )
        assert r_res.returncode == 0 and r_res.stdout.strip() == "9090", (
            f"QUICKSTART snippet run failed:\n{r_res.stdout}\n{r_res.stderr}"
        )

        print(
            f"PASS [test_docs_site] verified build, stdlib, workloads, quickstart snippet, "
            f"search ({len(items)} items)"
        )
        return 0
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
