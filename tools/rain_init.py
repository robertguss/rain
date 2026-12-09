import json
import pathlib
import re
import sys
from typing import List

sys.dont_write_bytecode = True

NAME_RE = re.compile(r"^[A-Za-z][A-Za-z0-9_-]{0,63}$")

MAIN_TEMPLATE = (
    "module Main\n"
    "\n"
    "pub fn add_bounded(a: Int, b: Int) -> Int {\n"
    "    if a >= 0 and a <= 1000000 and b >= 0 and b <= 1000000 {\n"
    "        return a + b\n"
    "    }\n"
    "    return 0\n"
    "}\n"
    "\n"
    "fn main() -> Int {\n"
    "    print_int(add_bounded(20, 22))\n"
    "    return 0\n"
    "}\n"
    "\n"
    'test "add_bounded" {\n'
    "    expect_eq(add_bounded(20, 22), 42)\n"
    "    expect_eq(add_bounded(-1, 5), 0)\n"
    "}\n"
)

GITIGNORE_TEMPLATE = "*.out\n.DS_Store\n"


def sanitize_pkg_name(raw: str) -> str:
    cleaned = re.sub(r"[^A-Za-z0-9_-]+", "_", raw).strip("_-")
    if not cleaned or not cleaned[0].isalpha():
        cleaned = "app_" + cleaned if cleaned else "rain_app"
    return cleaned[:64].lower()


def render_manifest(pkg_name: str) -> str:
    quoted = json.dumps(pkg_name)
    return (
        "[package]\n"
        f"name = {quoted}\n"
        'version = "0.1.0"\n'
        'src_dir = "src"\n'
        "\n"
        "[dependencies]\n"
    )


def write_project_files(target: pathlib.Path, pkg_name: str) -> None:
    src_dir = target / "src"
    src_dir.mkdir(parents=True, exist_ok=True)
    (target / "rain.toml").write_text(render_manifest(pkg_name), encoding="utf-8")
    (src_dir / "main.rain").write_text(MAIN_TEMPLATE, encoding="utf-8")
    gitignore = target / ".gitignore"
    if not gitignore.exists():
        gitignore.write_text(GITIGNORE_TEMPLATE, encoding="utf-8")


def cmd_new(args: List[str]) -> int:
    if len(args) != 1 or args[0].startswith("-"):
        print("usage: rain new <NAME>", file=sys.stderr)
        return 2
    target = pathlib.Path(args[0])
    pkg_name = target.name
    if not pkg_name or pkg_name in (".", "..") or not NAME_RE.fullmatch(pkg_name):
        print(
            f"invalid project name '{pkg_name}': use [A-Za-z][A-Za-z0-9_-]*",
            file=sys.stderr,
        )
        return 1
    if target.exists():
        if not target.is_dir() or any(target.iterdir()):
            print(f"destination already exists and is not empty: {target}", file=sys.stderr)
            return 1
    write_project_files(target, pkg_name.lower())
    print(f"CREATED {target}")
    return 0


def cmd_init(args: List[str]) -> int:
    if len(args) > 1 or (args and args[0].startswith("-")):
        print("usage: rain init [DIR]", file=sys.stderr)
        return 2
    target = pathlib.Path(args[0]) if args else pathlib.Path.cwd()
    if target.exists() and not target.is_dir():
        print(f"destination is not a directory: {target}", file=sys.stderr)
        return 1
    if (target / "rain.toml").exists() or (target / "src" / "main.rain").exists():
        print(f"Rain project already exists in {target}", file=sys.stderr)
        return 1
    pkg_name = sanitize_pkg_name(target.resolve().name)
    write_project_files(target, pkg_name)
    print(f"INITIALIZED {target}")
    return 0


def main(cmd: str, args: List[str]) -> int:
    if cmd == "new":
        return cmd_new(args)
    if cmd == "init":
        return cmd_init(args)
    print(f"unknown init command '{cmd}'", file=sys.stderr)
    return 2
