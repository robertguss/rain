import json
import os
import pathlib
import subprocess
import sys
import tempfile


ROOT = pathlib.Path(__file__).resolve().parents[1]
RAIN = ROOT / "tools" / "rain.py"
EXAMPLE = ROOT / "examples" / "v07c_signal_tls.rain"


def run(argv, env=None):
    return subprocess.run(argv, cwd=ROOT, env=env, text=True, capture_output=True, timeout=120)


def certificate(directory, name):
    cert = directory / f"{name}.pem"
    key = directory / f"{name}.key"
    config = directory / f"{name}.cnf"
    config.write_text(
        "[req]\n"
        "prompt = no\n"
        "distinguished_name = subject\n"
        "x509_extensions = extensions\n"
        "[subject]\n"
        f"CN = {name}\n"
        "[extensions]\n"
        "subjectAltName = DNS:localhost,IP:127.0.0.1\n"
        "basicConstraints = critical,CA:TRUE\n"
        "keyUsage = critical,digitalSignature,keyCertSign\n"
    )
    result = run(["openssl", "req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2",
                  "-config", str(config), "-out", str(cert), "-keyout", str(key)])
    assert result.returncode == 0, result.stderr
    return cert, key


def native_tls(directory, env):
    cert, key = certificate(directory, "rain")
    other_ca, other_key = certificate(directory, "other")
    example = directory / "tls-example"
    built = run([sys.executable, str(RAIN), "build", "--sanitize", str(EXAMPLE),
                 "-o", str(example)], env)
    assert built.returncode == 0, (built.stdout, built.stderr)
    material = {**env, "RAIN_TLS_CERT": str(cert), "RAIN_TLS_KEY": str(key),
                "RAIN_TLS_CA": str(cert)}
    positive = run([str(example)], material)
    assert positive.returncode == 0 and positive.stdout.strip() == "2", (
        positive.returncode, positive.stdout, positive.stderr
    )
    ip = run([str(example)], {**material, "RAIN_TLS_SERVER_NAME": "127.0.0.1"})
    assert ip.returncode == 0 and ip.stdout.strip() == "2", (ip.returncode, ip.stdout, ip.stderr)
    for wrong in ({"RAIN_TLS_SERVER_NAME": "wrong.invalid"}, {"RAIN_TLS_CA": str(other_ca)},
                  {"RAIN_TLS_KEY": str(other_key)}):
        result = run([str(example)], {**material, **wrong})
        assert result.returncode == 90 and not result.stdout.strip(), (
            wrong, result.returncode, result.stdout, result.stderr
        )


def simulate_tls(env):
    simulated = run([sys.executable, str(RAIN), "sim", "--sanitize", "--json",
                     "--jobs", "4", "--seeds", "50", "--rate", "15",
                     "--faults", "net,files,clock,oom,sched,crash", str(EXAMPLE)], env)
    assert simulated.returncode == 0, (simulated.stdout, simulated.stderr)
    result = json.loads(simulated.stdout)
    assert result["passed"] == 50 and result["faults_injected"] > 0, result
    return result["faults_injected"]


def main():
    env = {**os.environ, "RAIN_CHECK_LEAKS": "1", "ASAN_OPTIONS": "detect_stack_use_after_return=1",
           "UBSAN_OPTIONS": "halt_on_error=1"}
    with tempfile.TemporaryDirectory(prefix="rain-v07c-tls-") as tmp:
        native_tls(pathlib.Path(tmp), env)
        faults = simulate_tls(env)
    print(f"PASS TLS 1.3 HTTPS, SIGINT/SIGTERM drain, peer checks and 50 VOPR seeds ({faults} faults)")


if __name__ == "__main__":
    main()
