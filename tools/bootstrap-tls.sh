#!/bin/sh
# Verify the pinned wolfSSL source archive bundled with Links2, unpack it once,
# then build the PSP static library. No network access or download fallback exists.
set -eu

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
VERSION=5.9.4-stable
ARCHIVE="$ROOT/third_party/sources/wolfssl-$VERSION.tar.gz"
SRC="$ROOT/third_party/wolfssl-$VERSION"
LIB="$ROOT/third_party/build/wolfssl/lib/libwolfssl.a"
OPTS="$ROOT/third_party/build/wolfssl/include/wolfssl/options.h"
CLOCK_HOOK_MARKER="$ROOT/third_party/build/wolfssl/.links2-clock-hook-version"
CLOCK_HOOK_VERSION=rtc-utc-xtime-v1
SHA256=c43a29013d2f1a83e56a5f14030ae37215828753fe89d0ed34449eb50bf6445d

# Reuse only a completed build made with this exact XTIME hook version and PSP options.
if [ -f "$LIB" ] && [ -f "$OPTS" ] && \
   [ -f "$CLOCK_HOOK_MARKER" ] && \
   [ "$(cat "$CLOCK_HOOK_MARKER")" = "$CLOCK_HOOK_VERSION" ] && \
   grep -q '^#define CUSTOM_RAND_GENERATE_SEED links2_tls_seed' "$OPTS" && \
   grep -q '^#define NO_FILESYSTEM' "$OPTS" && \
   grep -q '^#define SINGLE_THREADED' "$OPTS" && \
   grep -q '^#define SIZEOF_LONG 4$' "$OPTS" && \
   grep -q '^#define SIZEOF_LONG_LONG 8$' "$OPTS" && \
   grep -q '^#define HAVE_SNI$' "$OPTS" && \
   grep -q '^#define HAVE_ALPN$' "$OPTS" && \
   grep -q '^#define HAVE_TLS_EXTENSIONS$' "$OPTS" && \
   grep -q '^#define WC_RSA_PSS$' "$OPTS"; then
    echo "Using cached PSP wolfSSL $VERSION."
    exit 0
fi

mkdir -p "$(dirname "$ARCHIVE")" "$(dirname "$SRC")"
if [ ! -f "$ARCHIVE" ]; then
    echo "Bundled wolfSSL source archive is missing: $ARCHIVE" >&2
    echo "This is a packaging error. This build will not download dependencies." >&2
    exit 1
fi

# Verify the curated, build-pruned archive before extracting or compiling it.
if command -v sha256sum >/dev/null 2>&1; then
    ACTUAL=$(sha256sum "$ARCHIVE" | awk '{print $1}')
elif command -v shasum >/dev/null 2>&1; then
    ACTUAL=$(shasum -a 256 "$ARCHIVE" | awk '{print $1}')
else
    echo "Need sha256sum or shasum to verify the wolfSSL source archive." >&2
    exit 1
fi
if [ "$ACTUAL" != "$SHA256" ]; then
    echo "wolfSSL source archive SHA-256 mismatch; refusing to build." >&2
    echo "Expected: $SHA256" >&2
    echo "Actual:   $ACTUAL" >&2
    rm -f "$ARCHIVE"
    exit 1
fi

if [ ! -f "$SRC/CMakeLists.txt" ]; then
    rm -rf "$SRC"
    tar -xzf "$ARCHIVE" -C "$(dirname "$SRC")"
    if [ ! -f "$SRC/CMakeLists.txt" ]; then
        echo "Unexpected archive layout; expected $SRC/CMakeLists.txt" >&2
        exit 1
    fi
fi

"$ROOT/tools/build-wolfssl"
printf '%s\n' "$CLOCK_HOOK_VERSION" > "$CLOCK_HOOK_MARKER"
