import json
import os
from pathlib import Path
import select
import subprocess
from tempfile import TemporaryDirectory

import _rain_test_util as rain
from pr5_lsp import event, request, stdio


def session(env, root, *messages):
    init = {"method": "initialize", "id": 1, "params": {"rootUri": root.as_uri()}}
    stop = [{"method": "shutdown", "id": 99}, {"method": "exit"}]
    return stdio([str(rain.RAIN_BIN)], env, [init, *messages, *stop])


def check_offline_references(env, root):
    nested = root / "nested"
    nested.mkdir()
    app = root / "app.rain"
    app.write_text("module App\npub fn choose() -> Int { return 1 }\n")
    (root / "client.rain").write_text(
        "module Client\nimport App\nfn main() -> Int { return App.choose() }\n"
    )
    (nested / "other.rain").write_text("module Other\npub fn choose() -> Int { return 2 }\n")
    (nested / "rain.toml").write_text(
        f'[dependencies]\nlib = {{ git = "{(root / "uncached").as_uri()}", rev = "{"0" * 40}" }}\n'
    )
    stub = root / "git"
    stub.write_text('#!/bin/sh\necho "$@" >> "$GIT_LOG"\nexit 1\n')
    stub.chmod(0o755)
    log = root / "git.log"
    env = dict(env, PATH=str(root) + os.pathsep + env["PATH"], GIT_LOG=str(log))
    env.pop("RAIN_PKG_OFFLINE", None)
    uri = app.as_uri()
    got = session(env, root, event("didOpen", uri, app.read_text()), request("references", 2, uri, 1, 8))
    refs = next(m["result"] for m in got if m.get("id") == 2)
    assert {r["uri"] for r in refs} == {uri, (root / "client.rain").as_uri()}, got
    assert not log.exists(), log.read_text()


def check_missing_import(env, root):
    app = (root / "app.rain").as_uri()
    helper = (root / "helpers.rain").as_uri()
    body = "fn main() -> Int { return Helpers.choose() }"
    source = "module App\nimport Helpers\n" + body + "\n"
    lib = "module Helpers\npub fn choose() -> Int { return 7 }\n"
    got = session(
        env, root, event("didOpen", app, source), event("didOpen", helper, lib),
        request("definition", 2, app, 2, body.index("choose")), event("didClose", helper),
    )
    ds = [m["params"]["diagnostics"] for m in got if m.get("params", {}).get("uri") == app]
    assert len(ds) == 3 and ds[0][0]["code"] == ds[2][0]["code"] == "R901", got
    assert ds[1] == [], got
    assert next(m["result"] for m in got if m.get("id") == 2)["uri"] == helper, got
    assert not (root / "helpers.rain").exists()


def check_workspace_cache(env, root):
    path = root / "widget.rain"
    with subprocess.Popen([str(rain.RAIN_BIN), "lsp"], env=env, stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE) as proc:
        def rpc(idx, method, params):
            msg = {"jsonrpc": "2.0", "id": idx, "method": method, "params": params}
            data = json.dumps(msg).encode()
            proc.stdin.write(f"Content-Length: {len(data)}\r\n\r\n".encode() + data)
            proc.stdin.flush()
            assert select.select([proc.stdout], [], [], 30)[0], method
            header = proc.stdout.readline()
            size = int(header.split(b":")[1])
            assert proc.stdout.readline() == b"\r\n"
            reply = json.loads(proc.stdout.read(size))
            assert reply["id"] == idx, reply
            return reply["result"]

        rpc(1, "initialize", {"rootUri": root.as_uri()})
        for idx, name in enumerate(("old_name", "new_name", "new_name"), 2):
            path.write_text(f"module Widget\npub fn {name}() -> Int {{ return 1 }}\n")
            os.utime(path, (1700000000, 1700000000))
            items = rpc(idx, "workspace/symbol", {"query": "Widget."})
            assert [it["name"] for it in items] == [name], items
        rpc(5, "shutdown", {})
        proc.stdin.close()
        assert proc.wait(timeout=10) == 0


def check_format_utf8(env, root):
    path = root / "demo.rain"
    for source in (b"module  Demo\n// \xff\n", b'module  Demo\nconst S: Bytes = "\xff"\n'):
        path.write_bytes(source)
        for write in (False, True):
            flags = ["--write"] if write else []
            proc = rain.run_rain("format", "--json", *flags, path, env=env)
            assert proc.returncode == 1, proc
            payload = json.loads(proc.stdout)
            assert not payload["ok"] and "UTF-8" in payload["error"], payload
            reply = rain.mcp_call("rain_format", {"path": str(path), "write": write}, env)
            payload = json.loads(reply["content"][0]["text"])
            assert reply["isError"] and not payload["ok"] and "UTF-8" in payload["error"], reply
            assert path.read_bytes() == source
    path.write_text("module  Demo\n// café\n", encoding="utf-8")
    reply = rain.mcp_call("rain_format", {"path": str(path), "write": True}, env)
    assert not reply["isError"] and "café" in path.read_text(encoding="utf-8"), reply
    assert rain.run_rain("format", "--check", path, env=env).returncode == 0


def main():
    with TemporaryDirectory(prefix="rain-pr39-editor-") as tmp:
        root = Path(tmp).resolve()
        env = dict(os.environ, RAIN_CACHE_DIR=os.getenv("RAIN_CACHE_DIR", str(root / "cache")))
        for check in (check_offline_references, check_missing_import, check_workspace_cache,
                      check_format_utf8):
            workspace = root / check.__name__
            workspace.mkdir()
            check(env, workspace)
    print("PASS [PR39 offline references, editor invalidation and UTF-8 formatting]")


if __name__ == "__main__":
    main()
