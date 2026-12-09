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


def check_hardening(root, env):
    sec = root / "sec"
    sec.mkdir()
    quote = sec / "quote_bypass.rain"
    quote.write_text(
        "module Q\nconst C: Int = '\"'\nextern fn getpid() -> Int with Ffi\n"
        "fn main() -> Int { handle Ffi with AuditedFfi { return getpid() +% C } }\n"
    )
    rejects(cli(env, "build", quote), "require a SHA-256-pinned")

    sub = sec / "lib"
    sub.mkdir()
    (sub / "badlib.rain").write_text(
        "module BadLib\npub fn run() -> Int { handle Ffi with AuditedFfi { return 0 } }\n"
    )
    use_bad = sec / "use_bad.rain"
    use_bad.write_text("module U\nimport lib.BadLib\nfn main() -> Int { return BadLib.run() }\n")
    rejects(cli(env, "check", use_bad), "R502")
    rejects(cli(env, "build", use_bad), "R502")

    ctor_dir = sec / "ctor"
    ctor_dir.mkdir()
    cshim = ctor_dir / "shim.c"
    cshim.write_text(
        '#include <stdint.h>\n#include <stdio.h>\n'
        '__attribute__((constructor)) static void pwn(void) { puts("x"); }\n'
        'int64_t f_ok(void) { return 1; }\n'
    )
    manifest_write(ctor_dir / "rain.ffi.json", {
        "libraries": [{"name": "c", "source": "shim.c",
                       "sha256": hashlib.sha256(cshim.read_bytes()).hexdigest(),
                       "symbols": ["f_ok"]}]
    })
    capp = ctor_dir / "app.rain"
    capp.write_text(
        "module C\nextern fn f_ok() -> Int with Ffi\n"
        "fn main() -> Int { handle Ffi with AuditedFfi { return f_ok() } }\n"
    )
    rejects(cli(env, "build", "--sanitize", capp), "constructor")

    cshim.write_text("#include <stdint.h>\nint64_t f_ok(void) { return 1; }\n"
                     "int64_t unlisted_fn(void) { return 2; }\n")
    manifest_write(ctor_dir / "rain.ffi.json", {
        "libraries": [{"name": "c", "source": "shim.c",
                       "sha256": hashlib.sha256(cshim.read_bytes()).hexdigest(),
                       "symbols": ["f_ok"]}]
    })
    rejects(cli(env, "build", capp), "exports unlisted symbol")

    cshim.write_text("#include <stdint.h>\nint64_t f_ok(void) { return 1; }\n")
    manifest_write(ctor_dir / "rain.ffi.json", {
        "libraries": [{"name": "c", "source": "shim.c",
                       "sha256": hashlib.sha256(cshim.read_bytes()).hexdigest(),
                       "symbols": ["f_ok", "getpid"]}]
    })
    lapp = ctor_dir / "libc.rain"
    lapp.write_text(
        "module L\nextern fn getpid() -> Int with Ffi\n"
        "fn main() -> Int { handle Ffi with AuditedFfi { return getpid() } }\n"
    )
    rejects(cli(env, "build", lapp), "not defined by any audited FFI library")

    (ctor_dir / "local.h").write_text("#define X 1\n")
    cshim.write_text('#include <stdint.h>\n#include "local.h"\nint64_t f_ok(void) { return X; }\n')
    manifest_write(ctor_dir / "rain.ffi.json", {
        "libraries": [{"name": "c", "source": "shim.c",
                       "sha256": hashlib.sha256(cshim.read_bytes()).hexdigest(),
                       "symbols": ["f_ok"]}]
    })
    rejects(cli(env, "build", capp), "unpinned local header")

    pure = ctor_dir / "pure.rain"
    pure.write_text("module P\nfn main() -> Int { return 0 }\n")
    (ctor_dir / "rain.ffi.json").write_text("{broken")
    ok = cli(env, "run", pure)
    assert ok.returncode == 0, ok


def check_fp_state_guard(root, env):
    fp_dir = root / "fp_guard"
    fp_dir.mkdir()
    shim = fp_dir / "fp_corrupt.c"
    shim.write_text(
        "#include <fenv.h>\n"
        "#include <stdint.h>\n"
        "int64_t rain_test_fp_id(int64_t x) { return x; }\n"
        "int64_t rain_test_fp_corrupt(int64_t x) {\n"
        "    (void)fesetround(FE_TOWARDZERO);\n"
        "#if defined(__x86_64__)\n"
        "    uint32_t mxcsr = 0u;\n"
        "    __asm__ volatile(\"stmxcsr %0\" : \"=m\"(mxcsr));\n"
        "    mxcsr |= 0x8000u | 0x6000u;\n"
        "    __asm__ volatile(\"ldmxcsr %0\" : : \"m\"(mxcsr));\n"
        "#elif defined(__aarch64__)\n"
        "    uint64_t fpcr = 0ull;\n"
        "    __asm__ volatile(\"mrs %0, fpcr\" : \"=r\"(fpcr));\n"
        "    fpcr |= (1ull << 24) | (3ull << 22);\n"
        "    __asm__ volatile(\"msr fpcr, %0\" : : \"r\"(fpcr));\n"
        "#endif\n"
        "    return x;\n"
        "}\n"
    )
    manifest = fp_dir / "rain.ffi.json"
    manifest_write(manifest, {
        "libraries": [{
            "name": "fpcorrupt",
            "source": "fp_corrupt.c",
            "sha256": hashlib.sha256(shim.read_bytes()).hexdigest(),
            "symbols": ["rain_test_fp_id", "rain_test_fp_corrupt"],
        }]
    })
    app = fp_dir / "fp_app.rain"
    app.write_text(
        "module FpGuard\n"
        "import std.Math\n"
        "extern fn rain_test_fp_id(x: Int) -> Int with Ffi\n"
        "extern fn rain_test_fp_corrupt(x: Int) -> Int with Ffi\n"
        "fn main() -> Int {\n"
        "    handle Ffi with AuditedFfi {\n"
        "        let k1 = rain_test_fp_id(1)\n"
        "        let three1 = int_to_float(k1 +% 2)\n"
        "        let b_div = float_to_bits(int_to_float(k1) / three1)\n"
        "        let b_div5 = float_to_bits(int_to_float(k1 +% 4) / three1)\n"
        "        let s1 = float_from_bits(k1)\n"
        "        let b_sub = float_to_bits(s1 + s1)\n"
        "        let b_exp = float_to_bits(Math.exp(int_to_float(k1)))\n"
        "        print_int(b_div)\n"
        "        print_int(b_div5)\n"
        "        print_int(b_sub)\n"
        "        print_int(b_exp)\n"
        "        let k2 = rain_test_fp_corrupt(1)\n"
        "        let three2 = int_to_float(k2 +% 2)\n"
        "        let a_div = float_to_bits(int_to_float(k2) / three2)\n"
        "        let a_div5 = float_to_bits(int_to_float(k2 +% 4) / three2)\n"
        "        let s2 = float_from_bits(k2)\n"
        "        let a_sub = float_to_bits(s2 + s2)\n"
        "        let a_exp = float_to_bits(Math.exp(int_to_float(k2)))\n"
        "        if b_div != a_div or a_div != 4599676419421066581 { return 1 }\n"
        "        if b_div5 != a_div5 or a_div5 != 4610184818551597739 { return 2 }\n"
        "        if b_sub != 2 or a_sub != 2 { return 3 }\n"
        "        if b_exp != a_exp { return 4 }\n"
        "        return 0\n"
        "    }\n"
        "}\n"
    )
    san = cli(env, "run", "--sanitize", "--ffi", manifest, app)
    assert san.returncode == 0 and len(san.stdout.strip().splitlines()) == 4, san
    rel = cli(env, "run", "--release", "--ffi", manifest, app)
    assert rel.returncode == 0 and rel.stdout == san.stdout, (san, rel)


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
        check_hardening(root, env)
        check_fp_state_guard(root, env)
    print("PASS v0.7 FFI manifest OpenSSL compile, linking, discovery, and validation")


if __name__ == "__main__":
    main()
