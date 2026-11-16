#!/usr/bin/env bash
# Build Links2 as a PSPLink-loadable PRX, stage it on host0:/, launch it,
# and follow the app's links2.log from the PC.
#
# Install this file as tools/psplink/run.sh in the Links2 source tree.
#
#   tools/psplink/run.sh               build, stage, launch, follow links2.log
#   tools/psplink/run.sh --build-only  build and stage only
#   PSPLINK_PORT=10000 JOBS=2 USBHOSTFS_SUDO=0 (environment overrides)
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
ROOT="$(cd -- "$SCRIPT_DIR/../.." && pwd -P)"
APP="Links2"
MODE="${1:---push}"
PORT="${PSPLINK_PORT:-10000}"
HOST_DIR="$ROOT/dist/psplink"
RUNTIME_DIR="$ROOT/dist/Links2"
APP_LOG="$HOST_DIR/links2.log"

say()  { printf '\033[1;34m[psplink]\033[0m %s\n' "$*"; }
warn() { printf '\033[1;33m[warn]\033[0m %s\n' "$*" >&2; }
die()  { printf '\033[1;31m[error]\033[0m %s\n' "$*" >&2; exit 1; }

# WSL2 USB/IP helper; it is already part of tools/psplink/ in this project.
# shellcheck source=tools/psplink/wsl-usb.sh
source "$SCRIPT_DIR/wsl-usb.sh"

case "$MODE" in
  --push|--build-only) ;;
  *) die "Usage: $0 [--push|--build-only]" ;;
esac

[[ "$PORT" =~ ^[0-9]{1,5}$ ]] && (( PORT >= 1 && PORT <= 65535 )) || die "Invalid PSPLINK_PORT: $PORT"

# Resolve PSPDEV without requiring the user to export it.
if [[ -z "${PSPDEV:-}" ]]; then
  for candidate in "${HOME:-}/pspdev" "/home/${USER:-}/pspdev" "/usr/local/pspdev" "/opt/pspdev"; do
    if [[ -n "$candidate" && -x "$candidate/bin/psp-gcc" ]]; then
      PSPDEV="$candidate"
      break
    fi
  done
fi
if [[ -z "${PSPDEV:-}" ]]; then
  PSP_TOOL="$(command -v psp-gcc || command -v psp-config || true)"
  if [[ -n "$PSP_TOOL" ]]; then
    PSPDEV="$(cd -- "$(dirname -- "$PSP_TOOL")/.." && pwd -P)"
  fi
fi
if [[ -n "${PSPDEV:-}" && -d "$PSPDEV" ]]; then
  PSPDEV="$(cd -- "$PSPDEV" && pwd -P)"
  export PSPDEV
  export PATH="$PSPDEV/bin:$PATH"
else
  die "Could not find PSPDEV. Looked for \$HOME/pspdev, /home/\$USER/pspdev, /usr/local/pspdev and /opt/pspdev. Set PSPDEV explicitly if installed elsewhere."
fi

for tool in make psp-gcc psp-config psp-prxgen psp-fixup-imports; do
  command -v "$tool" >/dev/null 2>&1 || die "$tool not found. Check PSPDEV=$PSPDEV and PATH."
done

say "Building $APP and its EBOOT/PRX outputs"
make -C "$ROOT" -j"$(nproc)" all

BUILT_PRX="$ROOT/$APP.prx"
BUILT_ELF="$ROOT/$APP.elf"
[[ -s "$BUILT_PRX" ]] || die "$BUILT_PRX was not produced. Check the PSPSDK build output above."
[[ -d "$RUNTIME_DIR" ]] || die "Runtime asset directory $RUNTIME_DIR was not produced by 'make all'."

# host0:/ maps to HOST_DIR. Copy the built runtime tree without overwriting
# existing .links settings/bookmarks or diagnostic logs from previous runs.
mkdir -p "$HOST_DIR"
cp -an "$RUNTIME_DIR/." "$HOST_DIR/"
# Font and CA assets are managed runtime resources, not user preferences;
# always refresh them even though cp -an preserves existing .links settings.
cp -f "$RUNTIME_DIR/.links/font_data.bin" "$HOST_DIR/.links/font_data.bin"
cp -f "$RUNTIME_DIR/.links/ca_bundle.der" "$HOST_DIR/.links/ca_bundle.der"
cp "$BUILT_PRX" "$HOST_DIR/$APP.prx"
# Keep the unstripped ELF beside the PRX for symbolizing PSPLink crash dumps.
if [[ -s "$BUILT_ELF" ]]; then cp "$BUILT_ELF" "$HOST_DIR/$APP.elf"; fi
mkdir -p "$HOST_DIR/cache" "$HOST_DIR/.links" "$HOST_DIR/graphics"

say "Staged $HOST_DIR (host0:/):"
ls -lh "$HOST_DIR/$APP.prx"
if [[ -s "$HOST_DIR/$APP.elf" ]]; then ls -lh "$HOST_DIR/$APP.elf"; fi

if [[ "$MODE" == "--build-only" ]]; then
  say "Build-only requested; staged output is $HOST_DIR"
  exit 0
fi

USBHOSTFS="$(command -v usbhostfs_pc || true)"
PSPSH="$(command -v pspsh || true)"
[[ -n "$USBHOSTFS" ]] || die "usbhostfs_pc not found in PSPDEV/bin or PATH."
[[ -n "$PSPSH" ]] || die "pspsh not found in PSPDEV/bin or PATH."
command -v timeout >/dev/null 2>&1 || die "timeout command not found."
command -v tail >/dev/null 2>&1 || die "tail command not found."

# On WSL2, attach the PSP from Windows through usbipd-win before usbhostfs.
if is_wsl; then ensure_wsl_psp_attached; fi

HOSTFS_LOG="$HOST_DIR/usbhostfs.log"
# psp_diag_init() opens links2.log with TRUNC at app startup, so follow from
# line 1 rather than using an append-only log offset from an earlier run.
touch "$APP_LOG"
: > "$APP_LOG"

SUDO=()
if [[ "$(uname -s)" == Linux && "${EUID:-$(id -u)}" -ne 0 && "${USBHOSTFS_SUDO:-1}" != 0 ]]; then
  command -v sudo >/dev/null 2>&1 || die "sudo is needed for USB access (or set USBHOSTFS_SUDO=0 when udev permissions allow it)."
  sudo -v
  SUDO=(sudo)
fi

say "Starting usbhostfs_pc on port $PORT (host0:/ = $HOST_DIR)"
( cd "$HOST_DIR" && exec "${SUDO[@]}" "$USBHOSTFS" -v -b "$PORT" ) >"$HOSTFS_LOG" 2>&1 &
HOSTFS_PID=$!
LOG_TAIL_PID=""
cleanup() {
  if [[ -n "$LOG_TAIL_PID" ]]; then
    kill "$LOG_TAIL_PID" 2>/dev/null || true
    wait "$LOG_TAIL_PID" 2>/dev/null || true
  fi
  kill "$HOSTFS_PID" 2>/dev/null || true
  wait "$HOSTFS_PID" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

say "Waiting for PSPLink on port $PORT; start PSPLink on the PSP and connect USB."
CONNECTED=0
for _ in $(seq 1 60); do
  if ! kill -0 "$HOSTFS_PID" 2>/dev/null; then
    cat "$HOSTFS_LOG" >&2 || true
    die "usbhostfs_pc exited before PSPLink connected."
  fi
  if timeout 3 "$PSPSH" -p "$PORT" -e "modlist" >/dev/null 2>&1; then
    CONNECTED=1
    break
  fi
  sleep 1
done
[[ "$CONNECTED" == 1 ]] || {
  cat "$HOSTFS_LOG" >&2 || true
  die "PSPLink did not answer on port $PORT. Check USB passthrough and the PSPLink app."
}

say "Loading $APP PRX through PSPLink: host0:/$APP.prx"
LOAD_OUTPUT="$("$PSPSH" -p "$PORT" -e "ldstart host0:/$APP.prx" 2>&1 || true)"
printf '%s\n' "$LOAD_OUTPUT"
if grep -qiE '(^|[^[:alpha:]])(error|fail(ed|ure)?)([^[:alpha:]]|$)' <<<"$LOAD_OUTPUT"; then
  "$PSPSH" -p "$PORT" -e "modlist" 2>&1 || true
  die "PSPLink reported a load failure. See the output above."
fi

say "$APP launch command sent. The PSP app writes diagnostics to host0:/links2.log."
say "Runtime files and persistent settings are in $HOST_DIR (.links/, graphics/, cache/)."
say "Following links2.log below. Leave this terminal open to keep hostfs available."
tail -n +1 -F "$APP_LOG" &
LOG_TAIL_PID=$!
while kill -0 "$HOSTFS_PID" 2>/dev/null; do sleep 1; done
