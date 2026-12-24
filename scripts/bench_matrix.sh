#!/usr/bin/env bash
# Reproduce the experiments documented in benchmarks/REPORT.md. Run it inside
# the Linux development container (or on any Linux machine with redis-cli):
#
#   REPETITIONS=3 DURATION_MS=3000 ./scripts/bench_matrix.sh \
#     > benchmarks/results/raw.jsonl
#
# Set EXPERIMENTS="E1 E3" to run a subset. Results go to stdout as JSON Lines;
# progress goes to stderr.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BENCH="$ROOT/scripts/run_bench.sh"
: "${REPETITIONS:=3}"
: "${DURATION_MS:=3000}"
: "${SETTLE_MS:=0.2}"
: "${PORT:=6380}"
: "${EXPERIMENTS:=E1 E2 E3 E4 E5}"

BASE_ENV=(
  "REPETITIONS=$REPETITIONS"
  "PORT=$PORT"
  "DURATION_MS=$DURATION_MS"
  "SETTLE_MS=$SETTLE_MS"
  "RATE=100000"
  "CONNS=8"
  "PIPELINE=16"
  "VALUE_SIZE=64"
  "KEYSPACE=100000"
  "WORKLOAD=set"
  "DISTRIBUTION=uniform"
  "ZIPF_SKEW=1.0"
  "TTL_MS=0"
  "TTL_FRACTION=1.0"
  "COMMIT_BATCH=64"
  "COMMIT_INTERVAL_US=2000"
  "SEGMENT_BYTES=67108864"
  "MAXMEMORY=0"
)

should_run() {
  local wanted="$1"
  for experiment in $EXPERIMENTS; do
    if [ "$experiment" = "$wanted" ]; then
      return 0
    fi
  done
  return 1
}

run_case() {
  local label="$1"
  shift
  env "${BASE_ENV[@]}" "LABEL=$label" "$@" "$BENCH"
}

# E1: connection count x pipeline depth. The first three cases run at the same
# offered load. The two saturation probes raise the offered rate for the
# 8-connection / pipeline-16 configuration until the server stops keeping up.
if should_run E1; then
  run_case E1-c1-p1       CONNS=1 PIPELINE=1
  run_case E1-c8-p16      CONNS=8 PIPELINE=16
  run_case E1-c64-p64     CONNS=64 PIPELINE=64
  run_case E1-c8-p16-r500k CONNS=8 PIPELINE=16 RATE=500000
  run_case E1-c8-p16-r1m   CONNS=8 PIPELINE=16 RATE=1000000
fi

# E2: value size. A common 50k offered load keeps the 64B and 4KB cases close
# enough to compare client-observed latency instead of comparing only queues.
if should_run E2; then
  run_case E2-value16   RATE=50000 VALUE_SIZE=16 KEYSPACE=10000
  run_case E2-value64   RATE=50000 VALUE_SIZE=64 KEYSPACE=10000
  run_case E2-value4096 RATE=50000 VALUE_SIZE=4096 KEYSPACE=10000
fi

# E3: uniform vs Zipf key access on a pre-populated read-only keyset.
if should_run E3; then
  run_case E3-uniform RATE=100000 WORKLOAD=get KEYSPACE=10000
  run_case E3-zipf    RATE=100000 WORKLOAD=get KEYSPACE=10000 DISTRIBUTION=zipf
fi

# E4: group-commit interval. A huge commit_batch prevents the batch trigger
# from masking the interval under test.
if should_run E4; then
  run_case E4-fsync-500us  COMMIT_BATCH=1000000 COMMIT_INTERVAL_US=500
  run_case E4-fsync-2ms    COMMIT_BATCH=1000000 COMMIT_INTERVAL_US=2000
  run_case E4-fsync-10ms   COMMIT_BATCH=1000000 COMMIT_INTERVAL_US=10000
fi

# E5: 0%, 50% and 100% of keys get a 100ms TTL. At 2k requests/s the active
# expiry budget can keep up; the one-second settle lets the sampling cycles
# converge before INFO/DBSIZE are sampled. Sampling stops below its 25%
# threshold, so a few logically expired keys can remain in DBSIZE.
if should_run E5; then
  run_case E5-ttl-0   RATE=2000 KEYSPACE=6000 TTL_MS=0   TTL_FRACTION=0.0 SETTLE_MS=1.0
  run_case E5-ttl-50  RATE=2000 KEYSPACE=6000 TTL_MS=100 TTL_FRACTION=0.5 SETTLE_MS=1.0
  run_case E5-ttl-100 RATE=2000 KEYSPACE=6000 TTL_MS=100 TTL_FRACTION=1.0 SETTLE_MS=1.0
fi
