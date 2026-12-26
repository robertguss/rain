import os
from pathlib import Path
import subprocess
import tempfile


RAIN = Path(__file__).resolve().parents[1] / "bin" / "rain"


def run(cwd, *args, error=False, cache=None):
    env = dict(os.environ)
    if cache is not None:
        env["RAIN_CACHE_DIR"] = str(cache)
    result = subprocess.run(
        [RAIN, *args], cwd=cwd, env=env, capture_output=True, text=True, timeout=180,
    )
    assert result.returncode == int(error), result
    return result


def check_destinations(root):
    project = root / "project"
    (project / "subdir").mkdir(parents=True)
    (root / "link").symlink_to("project/subdir")
    for command in ("new", "init"):
        name = "app_" + command
        other = root / name
        (other / "src").mkdir(parents=True)
        (other / "rain.toml").write_text("existing manifest")
        (other / "src/main.rain").write_text("existing source")
        intended = project / name
        if command == "new":
            intended.mkdir()
        target = f"link/../{name}"
        run(root, command, target)
        assert (other / "rain.toml").read_text() == "existing manifest"
        assert (other / "src/main.rain").read_text() == "existing source"
        assert (intended / "rain.toml").is_file()
        assert (intended / "src/main.rain").is_file()
        run(root, command, target, error=True)

    scratch = root / "scratch"
    (scratch / "src").mkdir(parents=True)
    main = scratch / "src/main.rain"
    main.symlink_to("missing")
    run(root, "init", "scratch", error=True)
    assert main.is_symlink() and not main.exists() and not (scratch / "rain.toml").exists()
    main.unlink()
    ignore = scratch / ".gitignore"
    ignore.write_text("keep\n")
    if os.geteuid() != 0:
        scratch.chmod(0o300)
        try:
            failure = run(root, "new", "scratch", error=True)
            assert "cannot list" in failure.stderr, failure
        finally:
            scratch.chmod(0o700)
        assert not (scratch / "rain.toml").exists()
    run(root, "init", "scratch")
    assert ignore.read_text() == "keep\n"


def check_manifests(root):
    dep = root / "dep"
    (dep / "docs").mkdir(parents=True)
    (dep / "docs/readme.md").write_text("Documentation\n")
    (dep / "foo.rain").write_text("module Foo\npub fn answer() -> Int { return 42 }\n")
    app = root / "app"
    app.mkdir()
    src = app / "main.rain"
    src.write_text("module Main\nimport foo.Foo\nfn main() -> Int { return Foo.answer() }\n")
    manifest = app / "rain.toml"
    lock = app / "rain.lock"
    manifest.write_text('[dependencies]\nfoo = { path = "../dep" }\n')
    run(app, "lock")
    pin = lock.read_bytes()
    assert b'name = "foo"' in pin and b'sha256 = "' in pin
    (dep / "README.md").symlink_to("docs/readme.md")
    for table in (
        '["dependencies"]\nfoo = { path = "../dep" }',
        """[ 'dependencies' . "foo" ] # local\npath = '../dep'""",
        r'["\u0064ependencies".foo]' + '\npath = "../dep"',
    ):
        text = '["package"]\nname = "demo"\n' + table + "\n"
        manifest.write_bytes(text.replace("\n", "\r\n").encode())
        run(app, "lock")
        assert lock.read_bytes() == pin, table
        lock.write_bytes(pin.replace(b"[[package]]", b"[['package']]").replace(b"\n", b"\r\n"))
        run(app, "check", src)
    lock.write_bytes(pin)
    for name, target in (("other.rain", "foo.rain"), ("manual", "docs")):
        link = dep / name
        link.symlink_to(target)
        result = run(app, "lock", error=True)
        assert "symlink" in result.stderr and lock.read_bytes() == pin, result
        link.unlink()
    for bad in (
        '["dependencies]\nfoo = "../dep"',
        "[dependencies.foo]",
        "[dependencies..foo]",
        "[dependencies.foo.extra]",
        '[dependencies]\nfoo = "../dep"\n[dependencies.foo]\npath = "../dep"',
    ):
        manifest.write_text(bad + "\n")
        run(app, "lock", error=True)
        assert lock.read_bytes() == pin, bad


def check_relative_cache(root):
    run(root, "new", "proof")
    app = root / "proof"
    run(app, "check", "--emit-certs", "proof.json", "src/main.rain")
    result = run(app, "verify-certs", "--source", "src/main.rain", "proof.json", cache="./cache")
    assert "2/2" in result.stdout, result
    assert list((app / "cache").rglob("RainCore.olean"))


def main():
    with tempfile.TemporaryDirectory(prefix="rain-projects-") as tmp:
        root = Path(tmp)
        os.environ.setdefault("RAIN_CACHE_DIR", str(root / "cache"))
        check_destinations(root)
        check_manifests(root)
        check_relative_cache(root)
    print("PASS [pr39] scaffold destinations, TOML tables, CRLF, package symlinks, relative cache")


if __name__ == "__main__":
    main()
