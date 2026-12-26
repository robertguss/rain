#!/bin/sh
set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
REPO_ROOT=$(CDPATH= cd -- "$SCRIPT_DIR/.." && pwd -P)

CC_BIN="${RAIN_CC:-}"
OUT_BIN=""
RAINC_OUT=""
CHECKOUT_HELPER=""
PREFIX_DIR=""
OPT_FLAG="-O2"

while [ "$#" -gt 0 ]; do
    case "$1" in
        --cc)
            CC_BIN="$2"
            shift 2
            ;;
        --out)
            OUT_BIN="$2"
            shift 2
            ;;
        --checkout-helper)
            CHECKOUT_HELPER="$2"
            shift 2
            ;;
        --rainc-out)
            RAINC_OUT="$2"
            shift 2
            ;;
        --prefix)
            PREFIX_DIR="$2"
            OPT_FLAG="-O3"
            shift 2
            ;;
        --release)
            OPT_FLAG="-O3"
            shift 1
            ;;
        *)
            echo "usage: bootstrap.sh [--cc CC] [--out BIN] [--rainc-out BIN] [--checkout-helper BIN] [--prefix DIR] [--release]" >&2
            exit 2
            ;;
    esac
done

if [ -z "$CC_BIN" ]; then
    if [ "$(uname -s)" = "Darwin" ] && [ -x /usr/bin/clang ]; then
        CC_BIN=/usr/bin/clang
    else
        CC_BIN=clang
    fi
fi

if [ -z "$OUT_BIN" ] && [ -z "$PREFIX_DIR" ]; then
    echo "bootstrap.sh: specify --out BIN or --prefix DIR" >&2
    exit 2
fi

JOBS="${RAIN_JOBS:-}"
if [ -z "$JOBS" ]; then
    JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || printf '2')
    if [ "$JOBS" -gt 4 ]; then JOBS=4; fi
fi
case "$JOBS" in
    *[!0-9]*|0*|'') echo "bootstrap.sh: RAIN_JOBS must be a positive integer" >&2; exit 2 ;;
esac
if ! [ "$JOBS" -gt 0 ] 2>/dev/null; then
    echo "bootstrap.sh: invalid RAIN_JOBS" >&2
    exit 2
fi

TMP_DIR=$(mktemp -d "${TMPDIR:-/tmp}/rain-bootstrap-XXXXXX")
trap 'wait; rm -rf "$TMP_DIR"' EXIT INT TERM
PIDS=""

compile() {
    "$CC_BIN" "$@" &
    PIDS="$PIDS $!"
    set -- $PIDS
    if [ "$#" -ge "$JOBS" ]; then
        wait "$1"
        shift
        PIDS="$*"
    fi
}

finish_compiles() {
    for p in $PIDS; do
        wait "$p"
    done
    PIDS=""
}

mkdir -p "$TMP_DIR/src" "$TMP_DIR/rt" "$TMP_DIR/iface" "$TMP_DIR/c" "$TMP_DIR/obj"

SRC_C="base region lex parse trait mono builtin_reg builtins builtins_containers interval check_stmt closure check emit_rt emit_iface emit_map emit_json emit_c emit_hdr inspect main"
for f in $SRC_C; do
    compile -std=c17 "$OPT_FLAG" -Wall -Wextra -Werror \
        -c "$REPO_ROOT/src/$f.c" -o "$TMP_DIR/src/$f.o"
done
finish_compiles

set --
for f in $SRC_C; do
    set -- "$@" "$TMP_DIR/src/$f.o"
done
RAINC="$TMP_DIR/rainc"
"$CC_BIN" -std=c17 "$OPT_FLAG" -Wall -Wextra -Werror "$@" -lm -o "$RAINC"

RT_C="rain_rt_core rain_rt_float rain_rt_json rain_rt_cap rain_rt_cown rain_rt_fiber_ctx rain_rt_fiber rain_rt_sim rain_rt_sys rain_rt_os rain_rt_proc rain_rt_signal"
RT_REL_DEF=""
if [ "$OPT_FLAG" = "-O3" ]; then
    RT_REL_DEF="-DRAIN_RELEASE"
fi
for f in $RT_C; do
    compile -std=c17 "$OPT_FLAG" -fPIC -fno-math-errno -ffp-contract=off -Wall -Wextra \
        -Werror -Wno-unused-function $RT_REL_DEF -I"$REPO_ROOT/runtime" \
        -c "$REPO_ROOT/runtime/$f.c" -o "$TMP_DIR/rt/$f.o"
done
finish_compiles

set --
for f in $RT_C; do
    set -- "$@" "$TMP_DIR/rt/$f.o"
done
RT_ARC="$TMP_DIR/librain_rt.a"
ar rcs "$RT_ARC" "$@"

MOD_KEYS=""

build_rain_mod() {
    mod_path="$1"
    mod_key="$2"
    set --
    for key in $MOD_KEYS; do
        set -- "$@" -I "$TMP_DIR/iface/$key.raini"
    done
    if [ "$mod_key" = main ]; then
        mode=bin
    else
        mode=obj
        "$RAINC" iface --forbid-comments "$@" "$mod_path" -o "$TMP_DIR/iface/$mod_key.raini"
    fi
    "$RAINC" emit-c --mode "$mode" --forbid-comments "$@" "$mod_path" -o "$TMP_DIR/c/$mod_key.c"
    compile -std=c17 "$OPT_FLAG" -fPIC -fno-math-errno -ffp-contract=off -Wall -Wextra \
        -Werror -Wno-unused-function -Wno-unused-variable -Wno-unused-but-set-variable \
        $RT_REL_DEF -I"$REPO_ROOT/runtime" -c "$TMP_DIR/c/$mod_key.c" -o "$TMP_DIR/obj/$mod_key.o"
    MOD_KEYS="$MOD_KEYS $mod_key"
}

build_rain_mod "$REPO_ROOT/std/utf8.rain" "std_utf8"
build_rain_mod "$REPO_ROOT/std/str.rain" "std_str"
build_rain_mod "$REPO_ROOT/std/path.rain" "std_path"
build_rain_mod "$REPO_ROOT/std/crypto.rain" "std_crypto"
build_rain_mod "$REPO_ROOT/std/json.rain" "std_json"
build_rain_mod "$REPO_ROOT/std/sort.rain" "std_sort"
build_rain_mod "$REPO_ROOT/std/fmt.rain" "std_fmt"

build_rain_mod "$REPO_ROOT/cli/cli_version.rain" "cli_version"
build_rain_mod "$REPO_ROOT/cli/cli_util.rain" "cli_util"
build_rain_mod "$REPO_ROOT/cli/cli_toml.rain" "cli_toml"
build_rain_mod "$REPO_ROOT/cli/cli_layout.rain" "cli_layout"
build_rain_mod "$REPO_ROOT/cli/cli_init.rain" "cli_init"
build_rain_mod "$REPO_ROOT/cli/cli_cache.rain" "cli_cache"
build_rain_mod "$REPO_ROOT/cli/cli_pkg.rain" "cli_pkg"
build_rain_mod "$REPO_ROOT/cli/cli_graph.rain" "cli_graph"
build_rain_mod "$REPO_ROOT/cli/cli_ffi.rain" "cli_ffi"
build_rain_mod "$REPO_ROOT/cli/cli_build.rain" "cli_build"
build_rain_mod "$REPO_ROOT/cli/cli_format.rain" "cli_format"
build_rain_mod "$REPO_ROOT/cli/cli_inspect.rain" "cli_inspect"
build_rain_mod "$REPO_ROOT/cli/cli_doc.rain" "cli_doc"
build_rain_mod "$REPO_ROOT/cli/cli_diff.rain" "cli_diff"
build_rain_mod "$REPO_ROOT/cli/cli_sim.rain" "cli_sim"
build_rain_mod "$REPO_ROOT/cli/cli_certs.rain" "cli_certs"
build_rain_mod "$REPO_ROOT/cli/cli_audit.rain" "cli_audit"
build_rain_mod "$REPO_ROOT/cli/cli_lsp.rain" "cli_lsp"
build_rain_mod "$REPO_ROOT/cli/cli_mcp.rain" "cli_mcp"
build_rain_mod "$REPO_ROOT/cli/cli_install.rain" "cli_install"

build_rain_mod "$REPO_ROOT/cli/main.rain" main
finish_compiles

RAIN_BIN="$TMP_DIR/rain"
set --
for key in $MOD_KEYS; do
    set -- "$@" "$TMP_DIR/obj/$key.o"
done
"$CC_BIN" -std=c17 "$OPT_FLAG" "$@" "$RT_ARC" -lpthread -lm -o "$RAIN_BIN"

if [ -n "$RAINC_OUT" ]; then
    mkdir -p "$(dirname -- "$RAINC_OUT")"
    cp "$RAINC" "$RAINC_OUT.tmp.$$"
    chmod 755 "$RAINC_OUT.tmp.$$"
    mv "$RAINC_OUT.tmp.$$" "$RAINC_OUT"
fi

if [ -n "$CHECKOUT_HELPER" ]; then
    case "$(uname -s)" in
        Darwin) STRIP_UNUSED=-Wl,-dead_strip ;;
        *) STRIP_UNUSED=-Wl,--gc-sections ;;
    esac
    if "$CC_BIN" -std=c17 -O2 -Wall -Wextra -Werror -ffunction-sections "$STRIP_UNUSED" \
        -I"$REPO_ROOT/src" "$REPO_ROOT/src/base.c" "$REPO_ROOT/scripts/checkout.c" \
        -o "$TMP_DIR/checkout"; then
        cp "$TMP_DIR/checkout" "$CHECKOUT_HELPER.tmp.$$"
        chmod 755 "$CHECKOUT_HELPER.tmp.$$"
        mv "$CHECKOUT_HELPER.tmp.$$" "$CHECKOUT_HELPER"
    fi
fi

if [ -n "$OUT_BIN" ]; then
    mkdir -p "$(dirname -- "$OUT_BIN")"
    cp "$RAIN_BIN" "$OUT_BIN.tmp.$$"
    chmod 755 "$OUT_BIN.tmp.$$"
    mv "$OUT_BIN.tmp.$$" "$OUT_BIN"
fi

if [ -n "$PREFIX_DIR" ]; then
    RAIN_HOME="$REPO_ROOT" "$RAIN_BIN" install --prefix "$PREFIX_DIR" --cc "$CC_BIN"
fi
