#!/usr/bin/env bash
# Shared helpers for the real-process integration tests.
set -euo pipefail

SERVER_PID=""
PORT=""
SERVER_LOG=""

fail() {
  echo "FAIL: $*" >&2
  exit 1
}

require_tools() {
  command -v redis-cli >/dev/null 2>&1 || {
    echo "redis-cli not found; skipping integration test" >&2
    exit 77
  }
  command -v nc >/dev/null 2>&1 || {
    echo "nc not found; skipping integration test" >&2
    exit 77
  }
}

start_server() {
  local server_bin="$1"
  local data_dir="$2"
  shift 2
  SERVER_LOG="$(mktemp)"
  "$server_bin" --host 127.0.0.1 --port 0 --dir "$data_dir" "$@" >"$SERVER_LOG.out" 2>"$SERVER_LOG.err" &
  SERVER_PID=$!
  for _ in $(seq 1 100); do
    if grep -q 'listening on' "$SERVER_LOG.err" 2>/dev/null; then
      break
    fi
    if ! kill -0 "$SERVER_PID" 2>/dev/null; then
      cat "$SERVER_LOG.err" >&2 || true
      fail "server exited before it started listening"
    fi
    sleep 0.05
  done
  grep -q 'listening on' "$SERVER_LOG.err" || {
    cat "$SERVER_LOG.err" >&2 || true
    fail "server did not report a listening port"
  }
  PORT="$(sed -nE 's/.*listening on [^:]+:([0-9]+).*/\1/p' "$SERVER_LOG.err" | head -1)"
  [ -n "$PORT" ] || fail "could not parse listening port"
}

cli() {
  redis-cli --raw -p "$PORT" "$@"
}

stop_server() {
  if [ -n "$SERVER_PID" ] && kill -0 "$SERVER_PID" 2>/dev/null; then
    kill -"${1:-TERM}" "$SERVER_PID" 2>/dev/null || true
    wait "$SERVER_PID" 2>/dev/null || true
  fi
  SERVER_PID=""
}

assert_eq() {
  local actual="$1"
  local expected="$2"
  local context="${3:-value}"
  [ "$actual" = "$expected" ] || fail "$context: expected '$expected', got '$actual'"
}

assert_contains() {
  local haystack="$1"
  local needle="$2"
  local context="${3:-output}"
  [[ "$haystack" == *"$needle"* ]] || fail "$context: missing '$needle'"
}
