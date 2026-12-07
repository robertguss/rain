import os
import pathlib
import subprocess
import sys
import tempfile


ROOT = pathlib.Path(__file__).resolve().parents[1]
CLI = ROOT / "tools" / "rain.py"


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="rain-pkg-review-") as tmp:
        base = pathlib.Path(tmp)
        cache = base / "cache"
        app, middle, leaf = (base / n for n in ("app", 'with "spaces"', "leaf"))
        for directory in (app, middle, leaf):
            directory.mkdir()
        env = {**os.environ, "RAIN_CACHE_DIR": str(cache)}

        def rain(command: str, path: pathlib.Path, error: str = "") -> str:
            result = subprocess.run([sys.executable, "-B", CLI, command, path],
                                    capture_output=True, text=True, env=env)
            if error:
                assert result.returncode and error in result.stderr, result
            else:
                assert result.returncode == 0, result
            return result.stdout

        manifest = app / "rain.toml"
        manifest.write_text('[dependencies]\nmid = {path = \'../with "spaces"\'}\n')
        (middle / "rain.toml").write_text('[dependencies]\nleaf = {path = "../leaf"}\n')
        (leaf / "n.rain").write_text("module N\npub fn number() -> Int { return 4 }\n")
        (middle / "m.rain").write_text(
            "module M\nimport leaf.N\npub fn val() -> Int { return N.number() }\n"
        )
        entry = app / "main.rain"
        entry.write_text("module App\nimport mid.M\nfn main() -> Int { return M.val() }\n")
        rain("lock", app, "transitive dependencies must be locked")
        rain("lock", middle)
        rain("lock", app)
        lock = app / "rain.lock"
        pinned = lock.read_bytes()
        rain("lock", app)
        assert lock.read_bytes() == pinned
        rain("check", entry)
        (leaf / "n.rain").write_text("module N\npub fn number() -> Int { return 5 }\n")
        rain("check", entry, "lockfile integrity mismatch")
        manifest.write_text('[dependencies]\nmissing = {path = "../missing"}\n')
        rain("lock", app, "not found")
        manifest.write_text('[dependencies]\ninvalid = {directory = "../leaf"}\n')
        rain("lock", app, "invalid dependency")
        manifest.write_text('[dependencies]\nleaf = {path = "../leaf"}\n')
        rain("check", entry, "dependencies changed")
        env["RAIN_CACHE_MAX_BYTES"] = "128"
        pkgs = cache / "pkgs"
        pkgs.mkdir(exist_ok=True)
        old = pkgs / ("0" * 64)
        old.mkdir()
        (old / "module.rain").write_bytes(b"x" * 256)
        rain("lock", app)
        assert not old.exists()
    print("PASS [packages] transitive pins, TOML quoting, invalid manifests, cache cap")


if __name__ == "__main__":
    main()
