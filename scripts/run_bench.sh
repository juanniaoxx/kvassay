#!/usr/bin/env bash
# Run one or more reproducible benchmark samples against a fresh server.
#
# Output: one JSON object per line on stdout. Each object contains the exact
# load-generator summary plus server CPU, RSS and INFO counters. Progress and
# diagnostics go to stderr so callers can redirect stdout to a .jsonl file.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SERVER="$ROOT/build/kvcore-server"
LOADGEN="$ROOT/build/kvcore-loadgen"

for binary in "$SERVER" "$LOADGEN"; do
  if [ ! -x "$binary" ]; then
    echo "missing $binary; run scripts/build.sh first" >&2
    exit 1
  fi
done
if ! command -v redis-cli >/dev/null 2>&1; then
  echo "redis-cli is required to collect INFO counters" >&2
  exit 1
fi

: "${PORT:=6380}"
: "${REPETITIONS:=1}"
: "${DURATION_MS:=5000}"
: "${CONNS:=8}"
: "${PIPELINE:=16}"
: "${RATE:=30000}"
: "${VALUE_SIZE:=64}"
: "${KEYSPACE:=100000}"
: "${WORKLOAD:=set}"
: "${DISTRIBUTION:=uniform}"
: "${ZIPF_SKEW:=1.0}"
: "${TTL_MS:=0}"
: "${TTL_FRACTION:=1.0}"
: "${COMMIT_BATCH:=64}"
: "${COMMIT_INTERVAL_US:=2000}"
: "${SEGMENT_BYTES:=67108864}"
: "${MAXMEMORY:=0}"
: "${LABEL:=manual}"
: "${SETTLE_MS:=0.2}"

SERVER_PID=""
DATA_DIR=""
cleanup() {
  if [ -n "$SERVER_PID" ] && kill -0 "$SERVER_PID" 2>/dev/null; then
    kill -TERM "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  if [ -n "$DATA_DIR" ]; then
    rm -rf "$DATA_DIR"
  fi
}
trap cleanup EXIT

read_cpu_ticks() {
  awk '{print $14, $15}' "/proc/$1/stat" 2>/dev/null || echo "0 0"
}

rss_kb() {
  awk '/^VmRSS:/ {print $2}' "/proc/$1/status" 2>/dev/null || echo 0
}

info_field() {
  local info="$1" key="$2"
  printf '%s\n' "$info" | awk -F: -v wanted="$key" '
    $1 == wanted { gsub("\r", "", $2); gsub(/^ +| +$/, "", $2); print $2; exit }
  '
}

commit="$(git -C "$ROOT" -c safe.directory='*' rev-parse --short HEAD 2>/dev/null || echo unknown)"
uname_value="$(uname -srm)"
cpu_count="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 1)"

for rep in $(seq 1 "$REPETITIONS"); do
  port=$((PORT + rep - 1))
  DATA_DIR="$(mktemp -d)"
  log="$(mktemp)"
  loadgen_file="$(mktemp)"

  echo "bench ${LABEL} rep ${rep}/${REPETITIONS}: port=${port} conns=${CONNS} pipeline=${PIPELINE} rate=${RATE} duration_ms=${DURATION_MS}" >&2
  "$SERVER" --host 127.0.0.1 --port "$port" --dir "$DATA_DIR" \
    --maxmemory "$MAXMEMORY" --segment-bytes "$SEGMENT_BYTES" \
    --commit-batch "$COMMIT_BATCH" --commit-interval-us "$COMMIT_INTERVAL_US" \
    >"$log.out" 2>"$log.err" &
  SERVER_PID=$!

  ready=0
  for _ in $(seq 1 100); do
    if grep -q 'listening on' "$log.err" 2>/dev/null; then
      ready=1
      break
    fi
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
      break
    fi
    sleep 0.05
  done
  if [ "$ready" -ne 1 ]; then
    cat "$log.err" >&2 || true
    rm -rf "$DATA_DIR" "$log" "$log.out" "$log.err" "$loadgen_file"
    DATA_DIR=""
    exit 1
  fi

  read -r cpu_user_before cpu_sys_before <<<"$(read_cpu_ticks "$SERVER_PID")"
  loadgen_args=(
    --host 127.0.0.1 --port "$port"
    --connections "$CONNS" --pipeline "$PIPELINE"
    --rate "$RATE" --duration-ms "$DURATION_MS"
    --value-size "$VALUE_SIZE" --keyspace "$KEYSPACE"
    --workload "$WORKLOAD" --distribution "$DISTRIBUTION"
    --zipf-skew "$ZIPF_SKEW" --ttl-ms "$TTL_MS" --ttl-fraction "$TTL_FRACTION"
  )
  if ! "$LOADGEN" "${loadgen_args[@]}" >"$loadgen_file"; then
    cat "$loadgen_file" >&2 || true
    exit 1
  fi

  # Let the background group commit finish and INFO copy its counters.
  sleep "$SETTLE_MS"
  info="$(redis-cli --raw -p "$port" INFO)"
  dbsize="$(redis-cli --raw -p "$port" DBSIZE)"
  read -r cpu_user_after cpu_sys_after <<<"$(read_cpu_ticks "$SERVER_PID")"
  rss="$(rss_kb "$SERVER_PID")"
  fsync_count="$(info_field "$info" fsync_count)"; fsync_count="${fsync_count:-0}"
  fsync_max_us="$(info_field "$info" fsync_max_us)"; fsync_max_us="${fsync_max_us:-0}"
  fsync_slow_count="$(info_field "$info" fsync_slow_count)"; fsync_slow_count="${fsync_slow_count:-0}"
  wal_bytes="$(info_field "$info" wal_bytes)"; wal_bytes="${wal_bytes:-0}"
  expired_keys="$(info_field "$info" expired_keys)"; expired_keys="${expired_keys:-0}"
  evicted_keys="$(info_field "$info" evicted_keys)"; evicted_keys="${evicted_keys:-0}"
  info_rss="$(info_field "$info" used_memory_rss)"; info_rss="${info_rss:-0}"

  printf '{"label":"%s","rep":%s,"meta":{"git_commit":"%s","uname":"%s","cpu_count":%s,"server_rss_kb":%s,"info_used_memory_rss":%s,"server_cpu_user_ticks":%s,"server_cpu_sys_ticks":%s,"fsync_count":%s,"fsync_max_us":%s,"fsync_slow_count":%s,"wal_bytes":%s,"expired_keys":%s,"evicted_keys":%s,"dbsize":%s,"workload":"%s","value_size":%s,"keyspace":%s,"distribution":"%s","zipf_skew":%s,"commit_batch":%s,"commit_interval_us":%s,"segment_bytes":%s,"maxmemory":%s,"ttl_ms":%s,"ttl_fraction":%s},"loadgen":%s}\n' \
    "$LABEL" "$rep" "$commit" "$uname_value" "$cpu_count" "$rss" "$info_rss" \
    "$((cpu_user_after - cpu_user_before))" "$((cpu_sys_after - cpu_sys_before))" \
    "$fsync_count" "$fsync_max_us" "$fsync_slow_count" "$wal_bytes" \
    "$expired_keys" "$evicted_keys" "$dbsize" "$WORKLOAD" "$VALUE_SIZE" "$KEYSPACE" \
    "$DISTRIBUTION" "$ZIPF_SKEW" "$COMMIT_BATCH" "$COMMIT_INTERVAL_US" \
    "$SEGMENT_BYTES" "$MAXMEMORY" "$TTL_MS" "$TTL_FRACTION" "$(cat "$loadgen_file")"

  if kill -0 "$SERVER_PID" 2>/dev/null; then
    kill -TERM "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  SERVER_PID=""
  rm -rf "$DATA_DIR" "$log" "$log.out" "$log.err" "$loadgen_file"
  DATA_DIR=""
done
