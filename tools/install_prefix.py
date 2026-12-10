import argparse
import os
import pathlib
import shutil
import subprocess
import sys

sys.dont_write_bytecode = True

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parent

if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import rain

CLI_TOOLS = [
    "rain.py",
    "rain_init.py",
    "rain_doc.py",
    "rain_format.py",
    "rain_diff.py",
    "rain_lsp.py",
    "rain_mcp.py",
    "rain_pkg.py",
    "rain_sim.py",
]


def compile_rainc(cc: str, out_bin: pathlib.Path) -> None:
    out_bin.parent.mkdir(parents=True, exist_ok=True)
    tmp_bin = out_bin.with_suffix(f".{os.getpid()}.tmp")
    c_srcs = [str(REPO_ROOT / "src" / name) for name in rain.SRC_NAMES if name.endswith(".c")]
    cmd = [
        cc,
        "-std=c17",
        "-O3",
        "-Wall",
        "-Wextra",
        "-Werror",
        *c_srcs,
        "-lm",
        "-o",
        str(tmp_bin),
    ]
    res = subprocess.run(cmd, text=True, capture_output=True)
    if res.returncode != 0:
        tmp_bin.unlink(missing_ok=True)
        sys.stderr.write(res.stderr)
        raise SystemExit(res.returncode)
    tmp_bin.chmod(0o755)
    tmp_bin.replace(out_bin)


def install_prefix(prefix: pathlib.Path, cc: str) -> None:
    resolved = prefix.resolve()
    repo_res = REPO_ROOT.resolve()
    if resolved == repo_res or resolved.is_relative_to(repo_res):
        print(f"refusing to install inside repository checkout: {resolved}", file=sys.stderr)
        raise SystemExit(2)

    bin_dir = resolved / "bin"
    libexec_dir = resolved / "libexec" / "rain"
    share_dir = resolved / "share" / "rain"
    tools_dst = share_dir / "tools"
    std_dst = share_dir / "std"
    src_dst = share_dir / "src"
    runtime_dst = share_dir / "runtime"

    for d in (bin_dir, libexec_dir, tools_dst, std_dst, src_dst, runtime_dst):
        d.mkdir(parents=True, exist_ok=True)

    compile_rainc(cc, libexec_dir / "rainc")

    launcher_dst = bin_dir / "rain"
    shutil.copy2(REPO_ROOT / "bin" / "rain", launcher_dst)
    launcher_dst.chmod(0o755)

    for name in CLI_TOOLS:
        shutil.copy2(REPO_ROOT / "tools" / name, tools_dst / name)

    for std_file in sorted((REPO_ROOT / "std").glob("*.rain")):
        shutil.copy2(std_file, std_dst / std_file.name)

    for name in rain.SRC_NAMES:
        shutil.copy2(REPO_ROOT / "src" / name, src_dst / name)

    for name in rain.RUNTIME_NAMES:
        shutil.copy2(REPO_ROOT / "runtime" / name, runtime_dst / name)

    rain.build_runtime_archive_to(
        libexec_dir / "librain_rt_dev.a", runtime_dst, cc, release=False
    )
    rain.build_runtime_archive_to(
        libexec_dir / "librain_rt_rel.a", runtime_dst, cc, release=True
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Install relocatable Rain toolchain prefix")
    parser.add_argument("--prefix", required=True, help="Target install prefix directory")
    parser.add_argument("--cc", default=None, help="C17 compiler binary (default: clang)")
    args = parser.parse_args()
    cc = args.cc or rain.find_cc()
    prefix = pathlib.Path(args.prefix)
    install_prefix(prefix, cc)
    print(f"INSTALLED {prefix.resolve()}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
