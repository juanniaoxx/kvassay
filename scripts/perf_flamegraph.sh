#!/usr/bin/env bash
# Linux only：perf record → FlameGraph。
set -euo pipefail
cd "$(dirname "$0")/.."
command -v perf >/dev/null || { echo "perf not found (Linux only)"; exit 1; }
PERF_SECONDS="${PERF_SECONDS:-30}"
perf record -F 999 -g -- ./build/kvcore-server --port 6380 &
PERF_PID=$!
sleep "$PERF_SECONDS"
kill -INT "$PERF_PID" 2>/dev/null || true
wait "$PERF_PID" 2>/dev/null || true
perf script > /tmp/kvcore.perf
echo "perf.data -> /tmp/kvcore.perf；用 FlameGraph/stackcollapse-perf.pl 生成 SVG"
