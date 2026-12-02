#!/usr/bin/env bash
# Build script for Links2 PSP. Plain make does the work; the ME core CMake build is left to the Makefile.
#
#   ./build.sh            build EBOOT.PBP (default flags)
#   ./build.sh all        debug-aid build + package LINKS_BROWSER_YYYYMMDD/ + build the PRX and run it through PSPLink
#   ./build.sh release    release build (no debug aids, logging off by default) + package LINKS_BROWSER_YYYYMMDD/, no PSPLink
#   ./build.sh clean      remove build output, LINKS_BROWSER_YYYYMMDD/ and dist/
set -Eeuo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
cd "$ROOT"
WHAT="${1:-psp}"
NAME="LINKS_BROWSER"
RELEASE=""
STAMP="$ROOT/.build_flags"

die() { echo "build.sh: $*" >&2; exit 1; }

# Find the PSP toolchain if it is not already on PATH.
if ! command -v psp-config >/dev/null 2>&1; then
    for d in "${PSPDEV:-}" "$HOME/pspdev" /usr/local/pspdev /opt/pspdev; do
        if [ -n "$d" ] && [ -x "$d/bin/psp-config" ]; then export PSPDEV="$d"; export PATH="$d/bin:$PATH"; break; fi
    done
fi

# $1 = DIAG_VERBOSE, $2 = PERF. Objects are dropped when these change, because make does not track them.
# The kirk and ME core builds are kept.
build_psp() {
    command -v psp-config >/dev/null 2>&1 || die "psp-config not found; install PSPDEV or set PSPDEV"
    local want="DIAG_VERBOSE=$1 PERF=$2"
    if [ -f "$STAMP" ] && [ "$(cat "$STAMP")" != "$want" ]; then
        find "$ROOT/src" -name '*.o' -delete
        rm -f "$ROOT"/Links2.elf "$ROOT"/Links2.prx "$ROOT"/EBOOT.PBP
    fi
    export DIAG_VERBOSE="$1" PERF="$2"
    make -C "$ROOT" EBOOT.PBP
    echo "$want" > "$STAMP"
}

# Release folder: the install tree itself. The PRX is for PSPLink only and never goes in here.
# Folder name: LINKS_BROWSER_YYYYMMDD, never longer than 31 characters. Older dated folders are deleted.
# $1 = "off" ships the config with logging turned off (release); anything else keeps the default (on).
package_release() {
    (( ${#NAME} + 9 <= 31 )) || die "release folder name would be longer than 31 characters"
    RELEASE="$ROOT/${NAME}_$(date +%Y%m%d)"
    local p="$RELEASE"
    rm -rf "$ROOT/$NAME" "$ROOT/${NAME}"_[0-9]*
    mkdir -p "$p/graphics" "$p/.links"
    cp -f EBOOT.PBP "$p/"
    cp -f graphics/*.png "$p/graphics/"
    cp -f html.cfg .links/bookmarks.html .links/font_data.bin .links/ca_bundle.der "$p/.links/"
    cp -f links.cfg "$p/.links/links.cfg"
    if [ "${1:-}" = off ]; then
        # src/psp_diag.c reads "logging 0" from .links/links.cfg before it creates links2.log.
        printf '\nlogging 0\n' >> "$p/.links/links.cfg"
    fi
    cp -f tools/release/README.md LICENSE THIRD_PARTY_NOTICES.md "$p/"
    echo "Release: $RELEASE"
}

case "$WHAT" in
    psp)     build_psp 0 1 ;;
    release) build_psp 0 0; package_release off ;;
    all)     build_psp 1 1; package_release
             DIAG_VERBOSE=1 PERF=1 "$ROOT/tools/psplink/run.sh" ;;
    clean)   make -C "$ROOT" clean clean-dist || true
             rm -rf "$ROOT/$NAME" "$ROOT/${NAME}"_[0-9]* "$STAMP" ;;
    *)       echo "usage: $0 [psp|all|release|clean]" >&2; exit 2 ;;
esac
