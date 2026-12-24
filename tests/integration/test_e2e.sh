#!/usr/bin/env bash
# End-to-end: start a real server, exercise RESP commands through redis-cli,
# and cover half-packet framing plus concurrent clients.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=common.sh
source "$here/common.sh"
require_tools

SERVER="${1:?server binary path is required}"
DATA_DIR="$(mktemp -d)"
cleanup() {
  stop_server KILL
  if [ -n "$SERVER_LOG" ]; then
    rm -f "$SERVER_LOG" "$SERVER_LOG.out" "$SERVER_LOG.err"
  fi
  if [ -n "$DATA_DIR" ]; then
    rm -rf "$DATA_DIR"
  fi
}
trap cleanup EXIT

start_server "$SERVER" "$DATA_DIR" --commit-batch 4 --commit-interval-us 1000

assert_eq "$(cli PING)" "PONG" "PING"
assert_eq "$(cli SET session alpha)" "OK" "SET"
assert_eq "$(cli GET session)" "alpha" "GET"
assert_eq "$(cli EXISTS session missing)" "1" "EXISTS"
assert_eq "$(cli INCR visits)" "1" "INCR first"
assert_eq "$(cli INCR visits)" "2" "INCR second"
assert_eq "$(cli GET visits)" "2" "INCR persisted value"

assert_contains "$(cli SET not-an-int value >/dev/null; cli INCR not-an-int)" "ERR" "INCR rejects non-integers"

assert_eq "$(cli SET short-lived value EX 1)" "OK" "SET EX"
ttl="$(cli TTL short-lived)"
[[ "$ttl" =~ ^[0-9]+$ ]] || fail "TTL should be an integer, got '$ttl'"
sleep 1.2
assert_eq "$(cli EXISTS short-lived)" "0" "lazy expiry after TTL"

assert_eq "$(cli SET permanent value)" "OK" "SET permanent"
assert_eq "$(cli TTL permanent)" "-1" "TTL without expiry"
assert_eq "$(cli TTL absent)" "-2" "TTL missing key"
assert_eq "$(cli EXPIRE permanent 30)" "1" "EXPIRE"
assert_eq "$(cli TTL permanent)" "30" "TTL after EXPIRE"

assert_eq "$(cli DEL session permanent missing)" "2" "DEL returns removed count"
assert_eq "$(cli EXISTS session permanent)" "0" "DEL removed keys"

for i in $(seq 1 120); do
  cli SET "scan:$i" "v$i" >/dev/null
done
scan_output="$(cli SCAN 0 COUNT 1000)"
assert_contains "$scan_output" "scan:1" "SCAN returned keys"
assert_contains "$(cli SCAN 0 MATCH 'scan:12?' COUNT 1000)" "scan:120" "SCAN MATCH"

info="$(cli INFO)"
assert_contains "$info" "used_memory_rss:" "INFO RSS"
assert_contains "$info" "fsync_count:" "INFO WAL counters"
assert_contains "$info" "total_commands_processed:" "INFO command count"

# Redis clients use RESP bulk arrays; verify that a frame split across two TCP
# writes is not treated as a complete command.
exec 3<>"/dev/tcp/127.0.0.1/$PORT"
printf '*1\r\n$4\r\nPING\r' >&3
sleep 0.15
if IFS= read -r -t 0.2 _ <&3; then
  fail "server replied to an incomplete RESP frame"
fi
printf '\n' >&3
IFS= read -r -t 2 response <&3 || fail "no reply after completing the half packet"
assert_eq "${response%$'\r'}" "+PONG" "half-packet PING"

# Three commands in one write must produce three replies, in order.
printf '*1\r\n$4\r\nPING\r\n*1\r\n$4\r\nPING\r\n*1\r\n$4\r\nPING\r\n' >&3
for _ in 1 2 3; do
  IFS= read -r -t 2 response <&3 || fail "missing pipeline reply"
  assert_eq "${response%$'\r'}" "+PONG" "pipeline PING"
done
exec 3>&-

# Eight clients concurrently write disjoint keys; no response may be dropped.
pids=()
for client in $(seq 1 8); do
  (
    for item in $(seq 1 25); do
      cli SET "concurrent:$client:$item" "$item" >/dev/null
    done
  ) &
  pids+=("$!")
done
for pid in "${pids[@]}"; do
  wait "$pid"
done
for client in 1 8; do
  for item in 1 25; do
    assert_eq "$(cli GET "concurrent:$client:$item")" "$item" "concurrent value"
  done
done

kill -0 "$SERVER_PID" || fail "server died during the end-to-end test"
echo "integration/e2e: ok"
