#!/usr/bin/env bash
# Build Links2 and launch the resulting unencrypted PRX through PSPLINK/USB.
# The PSP must already be running PSPLINK and waiting for the PC connection.
set -Eeuo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd -P)"
PORT="${PSPLINK_PORT:-10000}"
USB_ATTACH=1
SUDO_USB="${USBHOSTFS_SUDO:-0}"

say()  { printf '\033[1;34m[psplink]\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m[warn]\033[0m %s\n' "$*" >&2; }
die()  { printf '\033[1;31m[error]\033[0m %s\n' "$*" >&2; exit 1; }

usage() {
    cat <<USAGE
Usage: $0 [--port PORT] [--no-usb-attach] [--sudo-usb]

Build Links2, connect to PSPLINK, launch Links2.prx automatically, then leave
an interactive pspsh shell open. The PSP must already be running PSPLINK.

Options:
  --port PORT       PSPLINK/usbhostfs port (default: 10000; or PSPLINK_PORT)
  --no-usb-attach   Skip the WSL usbipd attach check (USB already visible)
  --sudo-usb        Run usbhostfs_pc through sudo (permissions fallback)
  -h, --help        Show this help

Examples:
  ./psplink-run.sh
  PSPLINK_PORT=10001 ./psplink-run.sh
USAGE
}

while (($#)); do
    case "$1" in
        --port)
            (($# >= 2)) || die "--port requires a value"
            PORT="$2"
            shift 2
            ;;
        --no-usb-attach)
            USB_ATTACH=0
            shift
            ;;
        --sudo-usb)
            SUDO_USB=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            die "Unknown option: $1 (use --help)"
            ;;
    esac
done

[[ "$PORT" =~ ^[0-9]{1,5}$ ]] && (( PORT >= 1 && PORT <= 65535 )) || die "Invalid TCP port: $PORT"
command -v nproc >/dev/null 2>&1 || die "nproc is required (install coreutils)."
command -v make >/dev/null 2>&1 || die "make is required."
command -v timeout >/dev/null 2>&1 || die "timeout is required (install coreutils)."

# Locate PSPDEV and ensure its host-side tools are discoverable.
if [[ -z "${PSPDEV:-}" ]]; then
    for candidate in "${HOME:-}/pspdev" "/usr/local/pspdev" "/opt/pspdev"; do
        if [[ -x "$candidate/bin/usbhostfs_pc" && -x "$candidate/bin/pspsh" ]]; then
            PSPDEV="$candidate"
            break
        fi
    done
fi
if [[ -n "${PSPDEV:-}" && -d "$PSPDEV/bin" ]]; then
    export PSPDEV
    export PATH="$PSPDEV/bin:$PATH"
fi

USBHOSTFS="$(command -v usbhostfs_pc || true)"
PSPSH="$(command -v pspsh || true)"
[[ -n "$USBHOSTFS" ]] || die "usbhostfs_pc not found. Install the PSPDEV PSPLINK PC tools or add \$PSPDEV/bin to PATH."
[[ -n "$PSPSH" ]] || die "pspsh not found. Install the PSPDEV PSPLINK PC tools or add \$PSPDEV/bin to PATH."

# Build both the normal EBOOT and the unencrypted PRX PSPLINK loads.
say "Building Links2 with $(nproc) parallel jobs..."
make -C "$ROOT" -j"$(nproc)" all
PRX_PATH="$ROOT/Links2.prx"
[[ -s "$PRX_PATH" ]] || die "Build finished but $PRX_PATH was not produced. Check BUILD_PRX=1 in the Makefile and the PSPSDK output above."

# WSL2 USB/IP attachment. The PowerShell helper only asks for UAC on the
# first-ever bind; later attaches are unelevated and persistent binding lasts
# across Windows reboots.
if (( USB_ATTACH )); then
    # shellcheck source=tools/psplink/wsl-usb.sh
    source "$SCRIPT_DIR/wsl-usb.sh"
    if is_wsl; then
        ensure_wsl_psp_attached
    else
        say "Not running under WSL; skipping Windows usbipd attach."
    fi
fi

SUDO=()
if [[ "$SUDO_USB" == "1" || "$SUDO_USB" == "true" || "$SUDO_USB" == "yes" ]]; then
    command -v sudo >/dev/null 2>&1 || die "--sudo-usb requested but sudo is not installed."
    sudo -v
    SUDO=(sudo)
elif [[ "$SUDO_USB" != "0" && "$SUDO_USB" != "false" && "$SUDO_USB" != "no" ]]; then
    die "USBHOSTFS_SUDO must be 0 or 1 (default is 0; use --sudo-usb if device permissions require it)."
fi

HOSTFS_LOG="${TMPDIR:-/tmp}/psplink-usbhostfs-${PORT}-$$.log"
HOSTFS_PID=""
cleanup() {
    local status=$?
    trap - EXIT INT TERM
    if [[ -n "$HOSTFS_PID" ]] && kill -0 "$HOSTFS_PID" 2>/dev/null; then
        say "Stopping usbhostfs_pc..."
        kill "$HOSTFS_PID" 2>/dev/null || true
        wait "$HOSTFS_PID" 2>/dev/null || true
    fi
    rm -f -- "$HOSTFS_LOG"
    exit "$status"
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

say "PSP host mapping: host0:/ -> $ROOT"
if ((${#SUDO[@]})); then
    say "Starting usbhostfs_pc on port $PORT with sudo..."
else
    say "Starting usbhostfs_pc on port $PORT without sudo..."
fi
(
    cd -- "$ROOT"
    exec "${SUDO[@]}" "$USBHOSTFS" -v -b "$PORT"
) >"$HOSTFS_LOG" 2>&1 &
HOSTFS_PID=$!

say "Waiting for PSPLINK on the PSP..."
CONNECTED=0
for ((attempt = 1; attempt <= 60; attempt++)); do
    if ! kill -0 "$HOSTFS_PID" 2>/dev/null; then
        cat "$HOSTFS_LOG" >&2 || true
        die "usbhostfs_pc exited before PSPLINK connected."
    fi
    if timeout 2 "$PSPSH" -p "$PORT" -e "modlist" >/dev/null 2>&1; then
        CONNECTED=1
        break
    fi
    sleep 1
done
if (( ! CONNECTED )); then
    cat "$HOSTFS_LOG" >&2 || true
    if grep -qiE 'permission denied|access denied|LIBUSB_ERROR_ACCESS|could not open.*device' "$HOSTFS_LOG"; then
        die "USB access was denied. Install the one-time udev rule with 'sudo $ROOT/tools/psplink/install-udev-rule.sh', reconnect the PSP, and rerun. As a temporary workaround, use --sudo-usb."
    fi
    die "PSPLINK did not answer on port $PORT. Make sure the PSP is running PSPLINK, its USB cable is connected, and WSL USB passthrough is active."
fi

say "Connected. Launching $PRX_PATH on the PSP..."
set +e
LOAD_OUTPUT="$(timeout 45 "$PSPSH" -p "$PORT" -e "./Links2.prx" 2>&1)"
LOAD_STATUS=$?
set -e
printf '%s\n' "$LOAD_OUTPUT"
if (( LOAD_STATUS != 0 )) || grep -qiE '(^|[^[:alpha:]])(error|failed|failure)([^[:alpha:]]|$)' <<<"$LOAD_OUTPUT"; then
    "$PSPSH" -p "$PORT" -e "modlist" 2>&1 || true
    die "PSPLINK failed to launch Links2.prx (pspsh exit $LOAD_STATUS)."
fi

say "Links2 launch command sent. Opening the interactive PSPLINK shell."
say "The PSP should now be running Links2; use the shell for diagnostics or press Ctrl-C to stop the host connection."
"$PSPSH" -p "$PORT"
