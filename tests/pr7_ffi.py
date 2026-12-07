import copy
import hashlib
import json
import os
import pathlib
import subprocess
import sys
import tempfile


ROOT = pathlib.Path(__file__).resolve().parents[1]
CLI = [sys.executable, "-B", str(ROOT / "tools" / "rain.py")]

APP = """module App

import kit.Kit

fn main() -> Int {
    handle Ffi with AuditedFfi {
        let major = Kit.major()
        print_int(major)
        return major -% 3
    }
}
"""

KIT = """module Kit

extern fn rain_test_openssl_major() -> Int with Ffi

pub fn major() -> Int with Ffi {
    return rain_test_openssl_major()
}
"""

SHIM = """#include <stdint.h>
#include <openssl/ssl.h>

int64_t rain_test_openssl_major(void) {
    SSL_CTX *ctx = SSL_CTX_new(TLS_method());
    if (ctx == NULL) return 0;
    int ok = SSL_CTX_set_min_proto_version(ctx, TLS1_3_VERSION);
    SSL_CTX_free(ctx);
    return ok ? OPENSSL_version_major() : 0;
}

int64_t rain_test_ffi_aux(void) { return 0; }
"""


def cli(env, *args):
    return subprocess.run(CLI + [str(arg) for arg in args], env=env, capture_output=True,
                          text=True, timeout=120)


def rejects(result, reason):
    assert result.returncode != 0 and reason in result.stderr, result
    assert "Traceback" not in result.stderr, result.stderr


def manifest_write(path, spec):
    path.write_text(json.dumps(spec))


def check_pkg_output(root, env, app, manifest, spec):
    pkgdir = root / "packages"
    pkgdir.mkdir()
    pkg_env = dict(env, PKG_CONFIG_PATH=str(pkgdir))
    spec = dict(spec, pkg_config=["rain-ffi-probe"])
    manifest_write(manifest, spec)
    pc = pkgdir / "rain-ffi-probe.pc"
    head = "Name: rain-ffi-probe\nDescription: Rain FFI test metadata\nVersion: 1.0\n"
    pc.write_text(head + "Libs: -lssl -lcrypto -lunaudited\n")
    rejects(cli(pkg_env, "build", app), "unlisted system library")
    pc.write_text(head + "Libs: -lssl -lcrypto\nCflags: -DRAIN_PROBE=1\n")
    rejects(cli(pkg_env, "build", app), "unsupported pkg-config flag")
    pc.write_text(head + "Libs: -Lrelative -lssl -lcrypto\n")
    rejects(cli(pkg_env, "build", app), "absolute directory")


def check_pkg_cache(root, env, app, manifest, spec):
    paths = root / "external"
    paths.mkdir()
    pkg_env = dict(env, PKG_CONFIG_PATH=str(paths))
    pc = paths / "rain-ffi-cache.pc"
    shim = manifest.parent / "shim.c"
    shim.write_text("#include <rain_test_bias.h>\n#include <stdint.h>\n"
                    "int64_t probe_native(void);\n"
                    "int64_t rain_test_openssl_major(void) { return probe_native() + BIAS; }\n")
    spec = copy.deepcopy(spec)
    spec["pkg_config"] = ["rain-ffi-cache"]
    spec["system_libs"] = ["rain_probe_native"]
    spec["libraries"][0]["sha256"] = hashlib.sha256(shim.read_bytes()).hexdigest()
    manifest_write(manifest, spec)
    app.write_text(APP.replace("return major -% 3", "return 0"))

    cc = os.environ.get("RAIN_CC", "clang")
    for index in (1, 2):
        directory = paths / f"variant-{index}"
        directory.mkdir()
        (directory / "rain_test_bias.h").write_text(f"#define BIAS {index}\n")
        native = directory / "native.c"
        native.write_text("#include <stdint.h>\n"
                          f"int64_t probe_native(void) {{ return {10 * index}; }}\n")
        obj = directory / "native.o"
        arc = directory / "librain_probe_native.a"
        subprocess.run([cc, "-c", native, "-o", obj], check=True)
        subprocess.run(["ar", "rcs", arc, obj], check=True)

    for inc, lib, expected in ((1, 1, "11"), (2, 1, "12"), (2, 2, "22")):
        pc.write_text("Name: rain-ffi-cache\nDescription: Rain FFI flags cache test\nVersion: 1\n"
                      f"Cflags: -I{paths}/variant-{inc}\n"
                      f"Libs: -L{paths}/variant-{lib} -lrain_probe_native\n")
        result = cli(pkg_env, "run", "--sanitize", app)
        assert result.returncode == 0 and result.stdout.strip() == expected, result


def main():
    with tempfile.TemporaryDirectory(prefix="rain-v07-ffi-") as tmp:
        root = pathlib.Path(tmp)
        env = dict(os.environ, RAIN_CHECK_LEAKS="1", UBSAN_OPTIONS="halt_on_error=1")
        env.setdefault("RAIN_CACHE_DIR", str(root / "cache"))
        kit = root / "kit"
        kit.mkdir()
        app = root / "app.rain"
        app.write_text(APP)
        (kit / "kit.rain").write_text(KIT)
        shim = kit / "shim.c"
        shim.write_text(SHIM)
        manifest = kit / "rain.ffi.json"
        spec = {
            "libraries": [{"name": "probe", "source": "shim.c",
                           "sha256": hashlib.sha256(shim.read_bytes()).hexdigest(),
                           "symbols": ["rain_test_openssl_major", "rain_test_ffi_aux"]}],
            "pkg_config": ["openssl"],
            "system_libs": ["ssl", "crypto"],
        }
        manifest_write(manifest, spec)
        direct = cli(env, "run", "--sanitize", "--ffi", manifest, app)
        assert direct.returncode == 0 and direct.stdout.strip() == "3", direct
        auto = cli(env, "run", "--sanitize", app)
        assert auto.returncode == 0 and auto.stdout.strip() == "3", auto
        sim = cli(env, "sim", "--sanitize", "--seeds", "3", "--json", app)
        assert sim.returncode == 0 and json.loads(sim.stdout)["passed"] == 3, sim

        shim.write_text(SHIM + "\n")
        rejects(cli(env, "build", app), "FFI SHA-256 mismatch")
        shim.write_text(SHIM)
        (kit / "kit.rain").write_text(KIT + "extern fn rain_unlisted() -> Int with Ffi\n")
        rejects(cli(env, "build", app), "not audited/pinned")
        (kit / "kit.rain").write_text(KIT)

        for field, value in (("pkg_config", ["--static"]), ("pkg_config", ["./openssl.pc"]),
                             ("pkg_config", "openssl"), ("system_libs", ["ssl;none"])):
            manifest_write(manifest, dict(spec, **{field: value}))
            rejects(cli(env, "build", app), field)
        bad_name = copy.deepcopy(spec)
        bad_name["libraries"][0]["name"] = "../probe"
        manifest_write(manifest, bad_name)
        rejects(cli(env, "build", app), "FFI library name")
        check_pkg_output(root, env, app, manifest, spec)

        manifest_write(manifest, spec)
        other = root / "extra"
        other.mkdir()
        (other / "extra.rain").write_text(
            "module Extra\nextern fn rain_test_ffi_aux() -> Int with Ffi\n"
            "pub fn auxiliary() -> Int with Ffi { return rain_test_ffi_aux() }\n"
        )
        manifest_write(other / "rain.ffi.json", {"libraries": []})
        both = APP.replace("import kit.Kit", "import kit.Kit\nimport extra.Extra")
        app.write_text(both.replace("Kit.major()", "Kit.major() +% Extra.auxiliary()"))
        rejects(cli(env, "build", app), "multiple FFI manifests")
        explicit = cli(env, "sim", "--ffi", manifest, "--seeds", "1", "--json", app)
        assert explicit.returncode == 0 and json.loads(explicit.stdout)["passed"] == 1, explicit
        check_pkg_cache(root, env, app, manifest, spec)
    print("PASS v0.7 FFI manifest OpenSSL compile, linking, discovery, and validation")


if __name__ == "__main__":
    main()
