import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from pr27_phase2b_embeddable_c_lib import defined_global_symbols


RAIN = Path(__file__).resolve().parents[1] / "bin" / "rain"


def run(root, env, *args, source="", rc=0):
    result = subprocess.run(
        [RAIN, *args, "--json"], cwd=root, input=source, text=True, env=env,
        capture_output=True, timeout=180,
    )
    assert result.returncode == rc and result.stdout, (args, result)
    data = json.loads(result.stdout)
    assert data["ok"] is (rc == 0), (args, data)
    if rc:
        assert data["diagnostics"][0]["code"] == "R901", data
    return data


def check_imports_and_certs(root, env):
    src = root / "main.rain"
    code = "module Main\nimport Helper\nfn main() -> Int { return 0 }\n"
    src.write_text(code)
    stdin = ("check", "--stdin", "--virtual-path", "main.rain")
    run(root, env, *stdin, source=code, rc=1)
    run(root, env, "check", src, rc=1)
    (root / "helper.rain").write_text(
        "module Helper\npub fn inc(x: Int) -> Int {\n"
        "    if x < 100 { return x + 1 }\n    return x\n}\n"
    )
    run(root, env, *stdin, source=code)
    certs = root / "out" / "certs.json"
    run(root, env, "check", src, "--emit-certs", certs)
    assert json.loads(certs.read_text())
    failed = run(root, env, "check", src, "--emit-certs", src / "bad.json", rc=1)
    assert "certificates" in failed["error"], failed
    assert src.read_text() == code
    run(root, env, *stdin, "--emit-certs", certs, source=code, rc=2)
    run(root, env, "check", src, "--emit-certs", rc=2)
    run(root, env, "build", src, "--emit-certs", certs, rc=2)


def check_missing_certs(root, env):
    prefix = root / "toolchain"
    compiler = prefix / "libexec" / "rain" / "rainc"
    compiler.parent.mkdir(parents=True)
    compiler.write_text(
        '#!/bin/sh\n[ "$1" = check ] || exit 0\n'
        'while [ "$1" != --emit-certs ]; do shift || exit 1; done\n'
        'case "$2" in\n'
        '    */mod_*) [ "$TEST_FAILED_CERT" = dependency ] || echo "[]" > "$2" ;;\n'
        '    */entry.*) echo "{}" > "$2" ;;\n'
        'esac\n'
        'echo \'{"ok":true}\'\n'
    )
    compiler.chmod(0o755)
    certs = root / "out" / "certs.json"
    previous = certs.read_bytes()
    for stage in ["dependency", "entry"]:
        test_env = dict(env, RAIN_HOME=str(prefix), TEST_FAILED_CERT=stage)
        data = run(root, test_env, "check", "main.rain", "--emit-certs", certs, rc=1)
        assert ("dependency" in data["error"]) == (stage == "dependency"), data
        assert certs.read_bytes() == previous


def check_build_errors(root, env):
    run(root, env, "run", "missing.rain", rc=1)
    run(root, env, "build", "main.rain", "-o", "main.rain/app", rc=1)
    lib = root / "lib.rain"
    lib.write_text("module Lib\nexport fn answer() -> Int { return 42 }\n")
    archive = root / "out" / "libanswer.a"
    built = run(root, env, "build", "--lib", lib, "-o", archive)
    assert archive.read_bytes().startswith(b"!<arch>\n"), built
    assert "answer(" in Path(built["header"]).read_text(), built
    run(root, env, "build", "--lib", lib, "-o", "main.rain/lib.a", rc=1)
    (root / "lib.h").mkdir()
    failed = run(root, env, "build", "--lib", lib, "-o", "lib.a", rc=1)
    assert "header" in failed["error"], failed


def check_static_exports(root, env):
    work = root / "exports"
    work.mkdir()
    cc = work / "cc"
    cc.write_text('#!/bin/sh\nexec "$TEST_CC" -fcommon "$@"\n')
    cc.chmod(0o755)
    compiler_env = dict(env, RAIN_CC=str(cc), TEST_CC=env.get("RAIN_CC") or "clang")
    shim = work / "tiny.c"
    shim.write_text("int answer_offset;\nint c_answer(void) { return 42 + answer_offset; }\n")
    library = {
        "name": "tiny", "source": shim.name, "sha256": hashlib.sha256(shim.read_bytes()).hexdigest(),
        "symbols": ["c_answer", "answer_offset"],
    }
    (work / "rain.ffi.json").write_text(json.dumps({"libraries": [library]}))
    (work / "lib.rain").write_text(
        "module Lib\nextern fn c_answer() -> i32 with Ffi\n"
        "export fn answer() -> i32 {\n"
        "    handle Ffi with AuditedFfi {\n        return c_answer()\n    }\n}\n"
    )
    archive = work / "libanswer.a"
    run(work, compiler_env, "build", "--lib", "lib.rain", "-o", archive)
    symbols = defined_global_symbols(archive, shared=False)
    assert symbols == {"answer"}, symbols


def check_pkg_config(root, env):
    tool = root / "pkg-config"
    tool.write_text(
        '#!/bin/sh\nif [ "$1" = --modversion ]; then echo 1; '
        'else printf "%s\\n" "$TEST_FLAGS"; fi\n'
    )
    tool.chmod(0o755)
    sdk = root / "sdk v1"
    sdk.mkdir()
    manifest = root / "rain.ffi.json"
    manifest.write_text('{"pkg_config":["demo"],"libraries":[]}')
    build = ("build", "--ffi", manifest, "main.rain")
    for flag in ["-I" + str(sdk).replace(" ", "\\ "), f'-I"{sdk}"', f"-I '{sdk}'"]:
        run(root, dict(env, TEST_FLAGS=flag), *build)
    for flag in [f'-I"{sdk}', "-Iabc\\", "-I /missing-dir-for-rain"]:
        run(root, dict(env, TEST_FLAGS=flag), *build, rc=1)


def check_lld(root, env):
    linker = shutil.which("ld.lld")
    if sys.platform != "linux" or not linker:
        return
    driver = root / "lld"
    driver.write_text(
        '#!/bin/sh\n[ "${0##*/}" = ld.lld ] || exit 1\n'
        'echo used >> "$TEST_LOG"\nexec "$TEST_LLD" "$@"\n'
    )
    driver.chmod(0o755)
    (root / "ld.lld").symlink_to(driver)
    log = root / "driver.log"
    test_env = dict(env, TEST_LLD=linker, TEST_LOG=str(log), RAIN_NO_LLD="0")
    run(root, test_env, "build", "main.rain")
    assert len(log.read_text().splitlines()) >= 2


def main():
    with tempfile.TemporaryDirectory(prefix="rain-pr39-build-") as work:
        root = Path(work)
        env = dict(os.environ, RAIN_CHECK_LEAKS="1", PATH=f"{root}:{os.environ['PATH']}")
        env.setdefault("RAIN_CACHE_DIR", str(root / "cache"))
        check_imports_and_certs(root, env)
        check_missing_certs(root, env)
        check_build_errors(root, env)
        check_static_exports(root, env)
        check_pkg_config(root, env)
        check_lld(root, env)
    print("PASS [PR39 speculative checks, certificates, JSON errors, static exports, pkg-config, lld]")


if __name__ == "__main__":
    main()
