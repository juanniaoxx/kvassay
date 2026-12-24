#!/usr/bin/env bash
# 压测入口：参数矩阵见 tests/bench/bench_plan.md。
set -euo pipefail
cd "$(dirname "$0")/.."
: "${PORT:=6380}" "${CONNS:=8}" "${PIPELINE:=16}" "${DURATION:=30}"
./build/kvcore-server --port "$PORT" &
SERVER_PID=$!
trap 'kill "$SERVER_PID" 2>/dev/null || true' EXIT
sleep 0.5
# [TODO] P4：替换为 kvcore-loadgen，输出 QPS/p50/p99/p999/RSS/fsync 分布。
echo "TODO: run loadgen against 127.0.0.1:${PORT} (conns=${CONNS}, pipeline=${PIPELINE}, ${DURATION}s)"
