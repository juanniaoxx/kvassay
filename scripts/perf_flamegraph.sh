#!/usr/bin/env bash
# Linux-only sampling helper: run a real load while perf records the server,
# then emit perf.data / perf.script and optionally an SVG FlameGraph.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
: "${PERF_SECONDS:=15}"
: "${PORT:=6380}"
: "${RATE:=20000}"
: "${CONNS:=8}"
: "${PIPELINE:=16}"
: "${PERF_OUT_DIR:=$ROOT/benchmarks/results/flamegraph}"
: "${FLAMEGRAPH_DIR:=}"

command -v perf >/dev/null 2>&1 || {
  echo "perf not found (Linux only)" >&2
  exit 1
}
for binary in "$ROOT/build/kvcore-server" "$ROOT/build/kvcore-loadgen"; do
  [ -x "$binary" ] || {
    echo "missing $binary; run scripts/build.sh first" >&2
    exit 1
  }
done

mkdir -p "$PERF_OUT_DIR"
DATA_DIR="$(mktemp -d)"
SERVER_PID=""
PERF_PID=""
cleanup() {
  [ -n "$PERF_PID" ] && kill -INT "$PERF_PID" 2>/dev/null || true
  [ -n "$SERVER_PID" ] && kill -TERM "$SERVER_PID" 2>/dev/null || true
  [ -n "$PERF_PID" ] && wait "$PERF_PID" 2>/dev/null || true
  [ -n "$SERVER_PID" ] && wait "$SERVER_PID" 2>/dev/null || true
  rm -rf "$DATA_DIR"
}
trap cleanup EXIT

"$ROOT/build/kvcore-server" --host 127.0.0.1 --port "$PORT" --dir "$DATA_DIR" \
  >"$PERF_OUT_DIR/server.out" 2>"$PERF_OUT_DIR/server.err" &
SERVER_PID=$!
for _ in $(seq 1 100); do
  if grep -q 'listening on' "$PERF_OUT_DIR/server.err" 2>/dev/null; then
    break
  fi
  if ! kill -0 "$SERVER_PID" 2>/dev/null; then
    cat "$PERF_OUT_DIR/server.err" >&2
    exit 1
  fi
  sleep 0.05
done

perf record -F 999 -g -p "$SERVER_PID" -o "$PERF_OUT_DIR/perf.data" &
PERF_PID=$!
sleep 0.3
"$ROOT/build/kvcore-loadgen" --host 127.0.0.1 --port "$PORT" \
  --connections "$CONNS" --pipeline "$PIPELINE" --rate "$RATE" \
  --duration-ms "$((PERF_SECONDS * 1000))" \
  >"$PERF_OUT_DIR/loadgen.json"
kill -INT "$PERF_PID" 2>/dev/null || true
wait "$PERF_PID" 2>/dev/null || true
PERF_PID=""

perf script -i "$PERF_OUT_DIR/perf.data" >"$PERF_OUT_DIR/perf.script"
if [ -n "$FLAMEGRAPH_DIR" ] &&
   [ -x "$FLAMEGRAPH_DIR/stackcollapse-perf.pl" ] &&
   [ -x "$FLAMEGRAPH_DIR/flamegraph.pl" ]; then
  "$FLAMEGRAPH_DIR/stackcollapse-perf.pl" "$PERF_OUT_DIR/perf.script" \
    >"$PERF_OUT_DIR/perf.folded"
  "$FLAMEGRAPH_DIR/flamegraph.pl" "$PERF_OUT_DIR/perf.folded" \
    >"$PERF_OUT_DIR/flamegraph.svg"
  echo "wrote $PERF_OUT_DIR/flamegraph.svg"
else
  echo "wrote $PERF_OUT_DIR/perf.data and perf.script"
  echo "set FLAMEGRAPH_DIR to a FlameGraph checkout to also generate an SVG"
fi
