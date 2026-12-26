import errno
import hashlib
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import tempfile


RAIN = Path(__file__).resolve().parents[1] / "bin" / "rain"
BOOTSTRAP = r"""set -eu
[ "$1" = --out ]
if [ -n "${TEST_HELPER:-}" ]; then
    cp "$TEST_HELPER" "$4"
fi
printf '%s\n' "${RAIN_CC:-default}" >> "$TEST_LOG"
cat > "$2" <<EOF
#!/bin/sh
printf '%s\n' "$(cat "$TEST_ROOT/cli/a.rain")" "\$RAIN_HOME" "\$@"
EOF
chmod +x "$2"
"""


def check_launcher(root, path, helper=None):
    checkout = root / "source tree"
    for directory in ("bin", "src", "runtime", "std", "cli", "scripts"):
        (checkout / directory).mkdir(parents=True)
    shutil.copy2(RAIN, checkout / "bin/rain")
    (checkout / "scripts/bootstrap.sh").write_text(BOOTSTRAP)
    (checkout / "scripts/checkout.c").write_text("fixture")
    for name in ("src/a.c", "src/a.h", "runtime/b.c", "runtime/b.h", "std/c.rain"):
        (checkout / name).write_text(name)
    a, b = checkout / "cli/a.rain", checkout / "cli/b.rain"
    a.write_text("ab")
    b.write_text("c")
    (root / "alias").symlink_to("source tree/bin/rain")
    launcher = root / "rain command"
    launcher.symlink_to(root / "alias")
    log = root / "builds"
    env = dict(os.environ, PATH=path, RAIN_BOOTSTRAP_CACHE=str(root / "boot cache"),
               TEST_LOG=str(log), TEST_ROOT=str(checkout), TEST_HELPER=str(helper or ""))
    for key in ("RAIN_BOOTSTRAP_BIN", "RAIN_BOOTSTRAP_CC", "RAIN_HOME"):
        env.pop(key, None)

    def run(marker, builds, **overrides):
        result = subprocess.run(
            [launcher, "check", "two words"], cwd=root, env=dict(env, **overrides),
            text=True, capture_output=True, timeout=15,
        )
        assert result.returncode == 0, result
        home = overrides.get("RAIN_HOME", str(checkout))
        assert result.stdout.splitlines() == [marker, home, "check", "two words"], result
        assert len(log.read_text().splitlines()) == builds, log.read_text()

    run("ab", 1)
    snap = root / "boot cache/toolchain/checkout-v1"
    if helper:
        raw = snap.read_bytes()
        tools = root / "no digest"
        tools.mkdir()
        (tools / "readlink").symlink_to(shutil.which("readlink"))
        run("ab", 1, PATH=str(tools))
        for damaged in (raw[:-1], raw + b"x", b"x" * 64 + raw[64:]):
            snap.write_bytes(damaged)
            run("ab", 1)
            assert snap.read_bytes() == raw
    run("ab", 1)
    stamp = a.stat()
    a.write_text("xy")
    os.utime(a, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
    run("xy", 2)
    a.write_text("x")
    b.write_text("yc")
    run("x", 3)
    b.rename(checkout / "cli/d.rain")
    run("x", 4)
    b.write_text("")
    run("x", 5)
    b.unlink()
    run("x", 5)
    run("x", 6, RAIN_BOOTSTRAP_CC="other compiler")
    assert log.read_text().splitlines()[-1] == "other compiler"
    override = root / "custom rain"
    override.write_text('#!/bin/sh\nprintf "%s\\n" override "$RAIN_HOME" "$@"\n')
    override.chmod(0o755)
    run("override", 6, RAIN_BOOTSTRAP_BIN=str(override), RAIN_HOME=str(root / "other"))


def check_output(run, src, cached):
    out = src.parent / "my binary"
    data = cached.read_bytes()

    def publish():
        result = run("build", "--release", src, "-o", out, timeout=30)
        assert result.stdout.strip() == f"BUILT {out}", result
        assert out.is_file() and not out.is_symlink() and not out.samefile(cached)
        info = out.stat()
        assert info.st_nlink == 1 and stat.S_IMODE(info.st_mode) == 0o755
        assert out.read_bytes() == data
        return info.st_ino, info.st_mtime_ns

    stamp = publish()
    assert publish() == stamp
    out.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
    os.utime(out, ns=(out.stat().st_atime_ns, stamp[1]))
    publish()
    for mode in (0o644, 0o700):
        out.chmod(mode)
        publish()
    peer = src.parent / "peer"
    os.link(out, peer)
    publish()
    assert not out.samefile(peer) and peer.read_bytes() == data
    out.unlink()
    out.symlink_to(peer)
    publish()
    assert peer.read_bytes() == data
    if hasattr(os, "setxattr"):
        attr = "user.rain_test"
        try:
            os.setxattr(out, attr, b"stale")
        except OSError as e:
            if e.errno not in (errno.ENOTSUP, errno.EPERM, errno.EACCES):
                raise
        else:
            publish()
            assert attr not in os.listxattr(out)
    out.unlink()
    os.mkfifo(out)
    publish()
    out.unlink()
    out.mkdir()
    run("build", "--release", src, "-o", out, rc=1)
    assert out.is_dir()


def check_interleaved(run, src, cached, meta):
    def newest():
        entries = json.loads(meta.read_bytes())
        return max(entries, key=lambda k: entries[k]["tick"])

    run("check", src)
    assert newest().startswith("toolchain/rainc-")
    run("build", "--release", src)
    assert newest() == str(cached.relative_to(meta.parent))
    good = src.read_text()
    src.write_text(good.replace("return 0", "return missing"))
    result = run("check", src, rc=1)
    assert "R301" in result.stderr and newest().startswith("toolchain/rainc-"), result
    src.write_text(good.replace("module Main", "module Main\nimport std.Utf8"))
    certs = src.parent / "certs.json"
    run("check", "--emit-certs", certs, src)
    assert any(c["module"] == "Utf8" for c in json.loads(certs.read_bytes()))
    run("check", src, RAIN_CACHE_MAX_BYTES="1")
    entries = json.loads(meta.read_bytes())
    assert not cached.exists() and any(k.endswith(".raini") for k in entries)
    assert any(k.startswith("toolchain/rainc-") for k in entries)
    assert all((meta.parent / k).is_file() for k in entries)


def check_native_cache(root):
    if not (shutil.which("sha256sum") or shutil.which("shasum")):
        return
    repo = RAIN.parents[1]
    paths = ("src/*.c", "src/*.h", "runtime/*.c", "runtime/*.h", "std/*.rain",
             "cli/*.rain", "scripts/bootstrap.sh", "scripts/checkout.c")
    manifest = b"".join(
        f"{hashlib.sha256(p.read_bytes()).hexdigest()}  {p.relative_to(repo)}\n".encode()
        for pattern in paths for p in sorted(repo.glob(pattern))
    ) + b"\ndefault\n"
    key = hashlib.sha256(manifest).hexdigest()
    boot = root / "bootstrap" / "toolchain"
    boot.mkdir(parents=True)
    native = boot / f"rain-{key}"
    shared = Path(os.getenv("RAIN_BOOTSTRAP_CACHE") or Path.home() / ".cache/rain")
    warm = shared / "toolchain" / native.name
    helper = boot / f"compare-{key}"
    warm_helper = warm.parent / helper.name
    if warm.is_file():
        shutil.copy2(warm, native)
        if warm_helper.is_file():
            shutil.copy2(warm_helper, helper)
    cache = root / "cache"
    env = dict(os.environ, RAIN_BOOTSTRAP_CACHE=str(boot.parent), RAIN_CACHE_DIR=str(cache))
    for name in ("RAIN_BOOTSTRAP_BIN", "RAIN_BOOTSTRAP_CC", "RAIN_HOME", "RAIN_CACHE_MAX_BYTES"):
        env.pop(name, None)
    src = root / "main.rain"
    src.write_text("module Main\nfn main() -> Int { return 0 }\n")

    def run(*args, rc=0, timeout=240, **overrides):
        result = subprocess.run(
            [RAIN, *args], cwd=root, env=dict(env, **overrides),
            text=True, capture_output=True, timeout=timeout,
        )
        assert result.returncode == rc, result
        return result

    def build(**overrides):
        result = run("build", "--release", src, **overrides)
        assert result.stdout.startswith("BUILT "), result
        return result.stdout.strip()

    expected = build()
    index = boot / f"inputs-{key}"
    assert index.read_bytes() == manifest
    if helper.exists():
        assert (boot / "checkout-v1").read_bytes().startswith(key.encode() + b"\n")
        check_launcher(root / "guard", os.environ["PATH"], helper)
    meta = cache / "lru.json"
    assert build() == expected
    last = meta.read_bytes()
    assert build() == expected
    assert meta.read_bytes() == last
    unused = cache / "bins" / ("1" * 24)
    unused.write_bytes(b"stale")
    entries = json.loads(last)
    entries[f"bins/{unused.name}"] = {"size": 5, "tick": 0}
    meta.write_text(json.dumps(entries))
    assert build(RAIN_CACHE_MAX_BYTES="1") == expected
    assert not unused.exists()
    assert build(RAIN_BOOTSTRAP_BIN=str(native)) == expected
    index.write_bytes(b"0" * 64 + manifest[64:])
    assert build() == expected
    assert len(list((cache / "toolchain").glob("rainc-*"))) == 1
    assert len(list((cache / "runtime").glob("librain_rt-*.a"))) == 1
    index.write_bytes(manifest)
    cached = Path(expected.removeprefix("BUILT "))
    check_output(run, src, cached)
    check_interleaved(run, src, cached, meta)


def main():
    with tempfile.TemporaryDirectory(prefix="rain-launch-") as tmp:
        root = Path(tmp).resolve()
        check_launcher(root / "default", os.environ["PATH"])
        tools = root / "tools"
        tools.mkdir()
        for tool in "cat chmod cksum env mkdir mktemp mv readlink sh".split():
            (tools / tool).symlink_to(shutil.which(tool))
        check_launcher(root / "fallback", str(tools))
        if shasum := shutil.which("shasum"):
            (tools / "shasum").symlink_to(shasum)
            if perl := shutil.which("perl"):
                (tools / "perl").symlink_to(perl)
            check_launcher(root / "shasum", str(tools))
        check_native_cache(root / "native")
    print("PASS [PR40 CLI] launcher, cache fallback, output publication and cache pinning")


if __name__ == "__main__":
    main()
