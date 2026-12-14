import io
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


ROOT = Path(__file__).resolve().parents[1]


def inspect(cli, env, path, success=True):
    p = subprocess.run([*cli, "inspect", "--json", str(path)], env=env, capture_output=True,
                       text=True, timeout=90)
    assert p.stdout.strip(), (p.returncode, p.stderr)
    data = json.loads(p.stdout)
    assert data["ok"] == success and p.returncode == int(not success), (p.stderr, data)
    return data


def check_cli(cli, env, root):
    data = inspect(cli, env, ROOT / "examples/v06a_closures.rain")
    syms = {x["name"]: x for x in data["symbols"]}
    assert syms["fold_list"]["signature"].startswith("fn fold_list[T](")
    refs = {x["name"]: x for x in data["references"]}
    assert refs["cmp_desc_int"]["def_col"] == 4
    assert refs["fold_list"]["def_line"] == syms["fold_list"]["line"]
    assert Path(refs["sort_by"]["def_file"]).name == "sort.rain"
    assert refs["sort_by"]["def_col"] == 8
    data = inspect(cli, env, ROOT / "examples/http_slice.rain")
    sig = next(x["signature"] for x in data["symbols"] if x["name"] == "parse_request")
    assert "parse_request[r](buf: read[r] Bytes)" in sig
    data = inspect(cli, env, ROOT / "examples/ffi_demo/app.rain")
    assert any(x["name"] == "rain_native_crc32" for x in data["symbols"])
    data = inspect(cli, env, ROOT / "examples/boc_bank.rain")
    assert sum(x["name"] == "transfer_one" for x in data["references"]) == 3
    source = root / "demo.rain"
    args = ", ".join(f"argument_with_a_long_name_{i}: Int" for i in range(22))
    sig = f"fn wide({args}) -> Int"
    source.write_text(f"module Demo\n{sig} {{ return argument_with_a_long_name_0 }}\n"
                      "fn helper() -> Int { return 1 }\n"
                      "fn run(helper: fn() -> Int) -> Int { return helper() }\n"
                      "fn unapplied[T](helper: fn() -> Int, x: T) -> Int { return helper() }\n"
                      "fn leaf() -> Int { return 4 }\n"
                      "fn generic[T](x: T) -> Int { return leaf() }\n"
                      "fn entry() -> Int { return generic(42) }\n")
    data = inspect(cli, env, source)
    assert next(x["signature"] for x in data["symbols"] if x["name"] == "wide") == sig
    assert not any(x["name"] == "helper" for x in data["references"])
    assert any(x["name"] == "leaf" and x["line"] == 7 for x in data["references"])
    source.write_text("module Demo\nimport Library\nfn main() -> Int { return Library.read_it() }\n")
    lib = root / "library.rain"
    lib.write_text("module Library\npub fn read_it(")
    data = inspect(cli, env, source, False)
    assert data["file"] == str(lib) and data["diagnostics"]
    lib.write_text("module Library\nimport Demo\nfn private() -> Int { return 3 }\n")
    assert "cyclic" in inspect(cli, env, source, False)["diagnostics"][0]["message"]


def stdio(cli, env, messages):
    stream = io.BytesIO()
    for msg in messages:
        data = json.dumps({"jsonrpc": "2.0", **msg}).encode()
        stream.write(f"Content-Length: {len(data)}\r\n\r\n".encode() + data)
    p = subprocess.run([*cli, "lsp"], input=stream.getvalue(), env=env, capture_output=True,
                       timeout=120)
    assert p.returncode == 0, p.stderr
    parts = io.BytesIO(p.stdout)
    received = []
    while hdr := parts.readline():
        length = int(hdr.decode().split(":")[1])
        assert parts.readline() == b"\r\n"
        received.append(json.loads(parts.read(length)))
    return received


def event(method, uri, text=None, version=1):
    doc = {"uri": uri}
    params = {"textDocument": doc}
    if method == "didOpen":
        doc.update(languageId="rain", version=version, text=text)
    elif method == "didChange":
        doc["version"] = version
        params["contentChanges"] = [{"text": text}]
    return {"method": "textDocument/" + method, "params": params}


def request(method, idx, uri, line=0, char=0):
    return {"method": "textDocument/" + method, "id": idx,
            "params": {"textDocument": {"uri": uri}, "position": {"line": line, "character": char}}}


def check_lsp(cli, env, root):
    app = root / "caller.rain"
    lib = root / "provider.rain"
    lib.write_text("module Provider\npub fn choice() -> Bool { return false }\n")
    first = "fn main() -> Int { _ = bytes_len(read \"é😀\") return Provider.choice() }"
    entry = f"module Caller\nimport Provider\n{first} // choice\n"
    app.write_text(entry)
    prefix = first.split("choice")[0]
    col = len(prefix.encode("utf-16-le")) // 2
    src = "module Provider\n\npub fn choice() -> Int { return 4 }\n"
    u, v = app.as_uri(), lib.as_uri()
    msgs = [
        {"method": "initialize", "id": 1, "params": {}},
        event("didOpen", u, entry), event("didOpen", v, src),
        request("definition", 2, u, 2, col), request("hover", 3, u, 2, col + 3),
        request("definition", 4, u, 2, col + 6), request("definition", 5, u, 2, 15),
        request("hover", 6, u, 2, col + 14), request("documentSymbol", 7, v),
        event("didChange", v, src + '"', 2), request("formatting", 8, v),
        event("didClose", v), {"method": "unknown", "id": 9},
        {"method": "shutdown", "id": 10}, {"method": "exit"},
    ]
    got = stdio(cli, env, msgs)
    replies = {r["id"]: r for r in got if "id" in r}
    assert replies[2]["result"] == {"uri": v, "range": {
        "start": {"line": 2, "character": 7}, "end": {"line": 2, "character": 13}}}, got
    assert "pub fn choice() -> Int" in replies[3]["result"]["contents"]["value"]
    assert all(replies[i]["result"] is None for i in (4, 5, 6))
    assert replies[7]["result"][0]["selectionRange"] == replies[2]["result"]["range"]
    assert replies[8]["result"] == [] and replies[9]["error"]["code"] == -32601
    diag = [r["params"] for r in got if r.get("method") == "textDocument/publishDiagnostics"]
    caller = [r["diagnostics"] for r in diag if r["uri"] == u]
    assert caller[0] and [] in caller and caller[-1], caller
    assert [r["diagnostics"] for r in diag if r["uri"] == v][-1] == []
    assert lib.read_text().endswith("Bool { return false }\n")
    return msgs[0], msgs[-2:]


def check_editor_errors(cli, env, root, init, stop):
    file = root / "errors.rain"
    uri = file.as_uri()
    prefix = 'fn main() -> Int { _ = bytes_len(read "é😀") return '
    body = "module Errors\n" + prefix + "missing() }\n"
    col = len(prefix.encode("utf-16-le")) // 2
    got = stdio(cli, env, [init, event("didOpen", uri, body), *stop])
    ds = next(x["params"]["diagnostics"] for x in got if "params" in x)
    assert any(d["range"]["start"] == {"line": 1, "character": col} for d in ds), ds
    large = "module Errors\n" + " " * (4 * 1024 * 1024) + "\nfn main() -> Int { return 0 }\n"
    got = stdio(cli, env, [init, event("didOpen", uri, large), *stop])
    assert next(x["params"]["diagnostics"] for x in got if "params" in x)
    git_url = (root / "local-checkout").as_uri()
    (root / "rain.toml").write_text(f'[dependencies]\nlib={{git="{git_url}",'
                                     'rev="0000000000000000000000000000000000000000"}\n')
    got = stdio(cli, env, [init, event("didOpen", uri, "fn main() -> Int { return 1 }\n"), *stop])
    ds = next(x["params"]["diagnostics"] for x in got if "params" in x)
    assert any("not cached" in d["message"] for d in ds), ds


def main():
    cli = sys.argv[1:] or [sys.executable, "-B", str(ROOT / "tools/rain.py")]
    with TemporaryDirectory(prefix="rain-pr5-lsp-") as tmp:
        root = Path(tmp).resolve()
        env = dict(
            os.environ,
            RAIN_CACHE_DIR=os.environ.get("RAIN_CACHE_DIR", str(root / "cache")),
            PYTHONDONTWRITEBYTECODE="1",
        )
        check_cli(cli, env, root)
        init, stop = check_lsp(cli, env, root)
        check_editor_errors(cli, env, root, init, stop)
    print("PASS [PR5 inspection, editor overlays, ranges, diagnostics, offline packages]")


if __name__ == "__main__":
    main()
