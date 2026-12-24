#!/usr/bin/env bash
# Run the real SIGKILL + truncated-tail drill against build/kvcore-server.
# KEYS defaults to 100000; pass a smaller value for a quick local check.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
: "${KEYS:=100000}"

if [ ! -x "$ROOT/build/kvcore-server" ]; then
  echo "missing $ROOT/build/kvcore-server; run scripts/build.sh first" >&2
  exit 1
fi
export KEYS
exec bash "$ROOT/tests/integration/crash_recovery.sh" "$ROOT/build/kvcore-server"
