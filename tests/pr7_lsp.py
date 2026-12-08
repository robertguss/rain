import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from pr5_lsp import ROOT, event, inspect, request, stdio

sys.path.insert(0, str(ROOT / "tools"))
import rain


def initialization(workspace):
    return {"method": "initialize", "id": 1, "params": {"rootUri": workspace.as_uri()}}


def replies(cli, env, messages):
    tail = [{"method": "shutdown", "id": 90}, {"method": "exit"}]
    return {msg["id"]: msg for msg in stdio(cli, env, [*messages, *tail]) if "id" in msg}


def check_compiler(cli, env, workspace):
    lib = workspace / "mod.rain"
    lib.write_text("module Mod\n\npub value struct Data { n: Int }\n"
                   "pub const LIMIT: Int = 7\npub enum Mode { Ending }\n"
                   "pub trait Count { fn count(a: read Self) -> Int }\n"
                   "\npub fn value_of() -> Int { return 8 }\n")
    app = workspace / "app.rain"
    app.write_text("module App\nimport Mod\nfn main() -> Int { return Mod.value_of() }\n")
    data = inspect(cli, env, app)
    imported = {item["name"]: item for item in data["imported_symbols"]}
    rows = {"Data": 3, "LIMIT": 4, "Mode": 5, "Count": 6, "value_of": 8}
    assert set(imported) == set(rows), data
    for name, line in rows.items():
        item = imported[name]
        assert (item["origin_module"], item["origin_file"], item["origin_line"]) == (
            "Mod", str(lib), line,
        ), item
    ref = data["references"][0]
    assert (ref["def_file"], ref["origin_file"], ref["origin_line"]) == (str(lib), str(lib), 8)
    rainc = rain.ensure_rainc(Path(env["RAIN_CACHE_DIR"]))
    iface = workspace / "mod.raini"
    subprocess.run([rainc, "iface", "--emit-lines", lib, "-o", iface], check=True, env=env)
    raw = json.loads(subprocess.check_output(
        [rainc, "inspect", "--json", "-I", iface, app], env=env, text=True
    ))
    origins = {item["name"]: (item["origin_file"], item["origin_line"])
               for item in raw["imported_symbols"]}
    assert origins == {name: (str(lib), line) for name, line in rows.items()}, raw
    subprocess.run([rainc, "iface", lib, "-o", iface], check=True, env=env)
    raw = json.loads(subprocess.check_output(
        [rainc, "inspect", "--json", "-I", iface, app], env=env, text=True
    ))
    assert all(item["origin_line"] is None and item["origin_file"] is None
               for item in raw["imported_symbols"]), raw


def check_editor(cli, env, workspace):
    left = workspace / "left.rain"
    right = workspace / "right.rain"
    dormant = workspace / "dormant.rain"
    app = workspace / "app.rain"
    left.write_text("module Left\npub fn choose() -> Int { return 1 }\n"
                    "fn secret() -> Int { return 0 }\n")
    right.write_text("module Right\n\npub fn choose() -> Int { return 2 }\n")
    dormant.write_text("module Dormant\npub fn chosen_by_workspace() -> Int { return 10 }\n")
    (workspace.parent / "outside.rain").write_text(
        "module Outside\npub fn not_chosen_here() -> Int { return 0 }\n"
    )
    body = "fn main() -> Int { _ = bytes_len(read \"é😀\") return Left.choose() +% Right.choose() }"
    text = "module App\nimport Left\nimport Right\nimport std.Http\n" + body + "\n"
    app.write_text(text)
    uri = app.as_uri()
    positions = [len(body[:body.index(prefix) + len(prefix)].encode("utf-16-le")) // 2
                 for prefix in ("Left.", "Right.")]
    overlay = "module Right\n\n\npub fn chooser() -> Int { return 2 }\n"
    incomplete = text.rsplit("\n", 2)[0] + "\nfn main() -> Int { return Http.\n"
    pos = len("fn main() -> Int { return Http.")
    messages = [
        initialization(workspace), event("didOpen", uri, text),
        request("definition", 2, uri, 4, positions[0]),
        request("definition", 3, uri, 4, positions[1]),
        request("completion", 4, uri, 4, positions[0]),
        {"method": "workspace/symbol", "id": 5, "params": {"query": "chosen"}},
        event("didOpen", right.as_uri(), overlay),
        request("completion", 6, uri, 4, positions[1]),
        event("didChange", uri, incomplete, 2),
        request("completion", 7, uri, 4, pos),
        event("didChange", uri, incomplete + "// Http.\n", 3),
        request("completion", 8, uri, 5, len("// Http.")),
        request("completion", 9, uri, 4, pos - 1),
        request("completion", 10, uri, 4, pos + 10),
    ]
    got = replies(cli, env, messages)
    caps = got[1]["result"]["capabilities"]
    assert caps["completionProvider"]["triggerCharacters"] == ["."]
    assert caps["workspaceSymbolProvider"]
    assert got[2]["result"]["uri"] == left.as_uri() and got[3]["result"]["uri"] == right.as_uri()
    assert got[3]["result"]["range"]["start"]["line"] == 2
    assert [x["label"] for x in got[4]["result"]] == ["choose"], got[4]
    ws = got[5]["result"]
    assert [x["location"]["uri"] for x in ws] == [dormant.as_uri()], ws
    assert [x["label"] for x in got[6]["result"]] == ["chooser"], got[6]
    assert {"parse_request", "request"} <= {x["label"] for x in got[7]["result"]}
    assert got[8]["result"] == got[9]["result"] == got[10]["result"] == []


def check_package(cli, env, workspace):
    app_dir, package = workspace / "app", workspace / "provider"
    app_dir.mkdir()
    package.mkdir()
    app = app_dir / "entry.rain"
    target = package / "operations.rain"
    target.write_text("module Operations\n\npub fn run() -> Int { return 3 }\n")
    (app_dir / "rain.toml").write_text('[dependencies]\nprovider = "../provider"\n')
    text = "module Entry\nimport provider.Operations\nfn main() -> Int { return Operations.run() }\n"
    app.write_text(text)
    subprocess.run([*cli, "lock", str(app_dir)], env=env, check=True, capture_output=True, timeout=90)
    uri = app.as_uri()
    col = len("fn main() -> Int { return Operations.")
    got = replies(cli, env, [initialization(app_dir), event("didOpen", uri, text),
                             request("definition", 2, uri, 2, col),
                             request("hover", 3, uri, 2, col),
                             request("completion", 4, uri, 2, col),
                             {"method": "workspace/symbol", "id": 5,
                              "params": {"query": "Operations.run"}}])
    assert got[2]["result"]["uri"] == target.as_uri()
    assert got[2]["result"]["range"]["start"]["line"] == 2
    assert "pub fn run() -> Int" in got[3]["result"]["contents"]["value"]
    assert [x["label"] for x in got[4]["result"]] == ["run"]
    assert [x["location"]["uri"] for x in got[5]["result"]] == [target.as_uri()]
    target.write_text(target.read_text() + "\n")
    failed = inspect(cli, env, app, False)
    assert any("lockfile integrity mismatch" in d["message"] for d in failed["diagnostics"])
    got = replies(cli, env, [initialization(app_dir), event("didOpen", uri, text),
                             request("definition", 2, uri, 2, col),
                             request("completion", 3, uri, 2, col)])
    assert got[2]["result"] is None and got[3]["result"] == []


def check_std(cli, env, workspace):
    expected = {"Http": "parse_request", "Url": "parse", "Base64": "decode_url",
                "Log": "write_event", "Sort": "sort_by"}
    messages = [initialization(workspace)]
    for idx, module in enumerate(expected, 2):
        uri = (workspace / f"{module.lower()}.rain").as_uri()
        prefix = f"fn main() -> Unit {{ _ = {module}."
        source = f"module Completion\nimport std.{module}\n{prefix}\n"
        messages += [event("didOpen", uri, source), request("completion", idx, uri, 2, len(prefix))]
    got = replies(cli, env, messages)
    for idx, (module, symbol) in enumerate(expected.items(), 2):
        assert symbol in {item["label"] for item in got[idx]["result"]}, (module, got[idx])


def check_security_and_walkers(cli, env, workspace):
    lib = workspace / "lib.rain"
    app = workspace / "app.rain"
    lib.write_text("module Lib\npub fn ok_fn() -> Int { return 1 }\n")
    app_txt = (
        "module App\nimport Lib\nlinear struct Tok { x: Int }\n"
        "fn drop_tok(t: take Tok) -> Unit { let Tok { x: _ } = t }\n"
        "const BASE: Int = 7\nconst DERIVED: Int = BASE +% 1\n"
        "fn main() -> Int {\n"
        "    with t = (Tok { x: DERIVED }) {\n"
        "        let t2 = Tok { x: Lib.ok_fn() }\n"
        "        defer drop_tok(take t2)\n"
        "    } close drop_tok(take t)\n"
        "    return 0\n}\n"
    )
    app.write_text(app_txt)
    info = inspect(cli, env, app)
    refs = [r["name"] for r in info["references"]]
    assert "BASE" in refs and "DERIVED" in refs and refs.count("drop_tok") == 2, refs
    got = replies(cli, env, [
        initialization(workspace),
        {"method": "textDocument/formatting", "id": 2,
         "params": {"textDocument": {"uri": "file:///etc/passwd"}}},
        {"method": "textDocument/hover", "id": 3,
         "params": {"textDocument": {"uri": "file:///etc/passwd"},
                    "position": {"line": 0, "character": 0}}},
        {"method": "workspace/symbol", "id": 4, "params": {"query": None}},
        {"method": "textDocument/hover", "id": 5,
         "params": {"textDocument": None, "position": None}},
        event("didOpen", app.as_uri(), app_txt),
        event("didOpen", lib.as_uri(), "module Lib\npub fn broken( {\n"),
        request("completion", 6, app.as_uri(), 8, len("        let t2 = Tok { x: Lib.")),
    ])
    assert got[2]["result"] == [] and got[3]["result"] is None, (got[2], got[3])
    assert isinstance(got[4]["result"], list) and got[5]["result"] is None, (got[4], got[5])
    assert [c["label"] for c in got[6]["result"]] == ["ok_fn"], got[6]


def main():
    cli = [sys.executable, "-B", str(ROOT / "tools/rain.py")]
    with TemporaryDirectory(prefix="rain-pr7-lsp-") as tmp:
        root = Path(tmp).resolve()
        env = dict(os.environ, RAIN_CACHE_DIR=os.getenv("RAIN_CACHE_DIR", str(root / "cache")),
                   PYTHONDONTWRITEBYTECODE="1")
        for name, verify in [("compiler", check_compiler), ("editor", check_editor),
                             ("package", check_package), ("std", check_std),
                             ("hardening", check_security_and_walkers)]:
            workspace = root / name
            workspace.mkdir()
            verify(cli, env, workspace)
    print("PASS [v0.7 imported source maps, qualified LSP completion, and workspace symbols]")


if __name__ == "__main__":
    main()
