#!/usr/bin/env bash
# Convenience entrypoint for the build-and-run PSPLINK workflow.
set -Eeuo pipefail
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
exec "$SCRIPT_DIR/tools/psplink/run.sh" "$@"
