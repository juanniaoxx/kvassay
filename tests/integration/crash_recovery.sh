#!/usr/bin/env bash
# Crash recovery: write many keys with real pipelined RESP, SIGKILL the server,
# restart, and verify that committed records survive. Then cut seven bytes from
# the last segment and verify that recovery keeps every complete record.
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=common.sh
source "$here/common.sh"
require_tools

SERVER="${1:?server binary path is required}"
KEYS="${KEYS:-2000}"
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

write_keys() {
  local count="$1"
  {
    for i in $(seq 1 "$count"); do
      local key="crash:$i"
      local value="value:$i"
      printf '*3\r\n$3\r\nSET\r\n$%s\r\n%s\r\n$%s\r\n%s\r\n' \
        "${#key}" "$key" "${#value}" "$value"
    done
  } | redis-cli --raw -p "$PORT" --pipe >/dev/null
}

start_server "$SERVER" "$DATA_DIR" --commit-batch 1 --commit-interval-us 500
write_keys "$KEYS"
assert_eq "$(cli DBSIZE)" "$KEYS" "DBSIZE before crash"
# Give the background committer time to fdatasync the last record. The server
# has already acknowledged every pipelined write by this point.
sleep 0.5

stop_server KILL
start_server "$SERVER" "$DATA_DIR" --commit-batch 1 --commit-interval-us 500
assert_eq "$(cli DBSIZE)" "$KEYS" "DBSIZE after SIGKILL recovery"
assert_eq "$(cli GET "crash:$KEYS")" "value:$KEYS" "last recovered value"
assert_eq "$(cli GET "crash:1")" "value:1" "first recovered value"

stop_server TERM
last_segment="$(ls "$DATA_DIR"/wal-*.log | sort | tail -1)"
[ -n "$last_segment" ] || fail "no WAL segment found"
truncate -s -7 "$last_segment"

start_server "$SERVER" "$DATA_DIR" --commit-batch 1 --commit-interval-us 500
recovered="$(cli DBSIZE)"
assert_eq "$recovered" "$((KEYS - 1))" "truncated tail drops only the incomplete record"
cli SET after-repair ok >/dev/null
sleep 0.3

stop_server KILL
start_server "$SERVER" "$DATA_DIR" --commit-batch 1 --commit-interval-us 500
assert_eq "$(cli GET after-repair)" "ok" "write works after tail repair"
assert_eq "$(cli DBSIZE)" "$KEYS" "repaired tail accepts new records"
echo "integration/crash_recovery: ok (${KEYS} keys)"
