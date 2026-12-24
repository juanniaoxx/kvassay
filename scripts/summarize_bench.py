#!/usr/bin/env python3
"""Summarize benchmarks/results/raw.jsonl (one JSON object per sample).

Only the Python standard library is required. The report uses medians because
the VM under test is not isolated from the host scheduler.
"""

from __future__ import annotations

import argparse
import collections
import json
import statistics
from pathlib import Path


def median(values: list[float]) -> float:
    return statistics.median(values) if values else 0.0


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "path",
        nargs="?",
        default=str(Path(__file__).resolve().parent.parent / "benchmarks/results/raw.jsonl"),
    )
    parser.add_argument("--json", action="store_true", help="emit machine-readable summaries")
    args = parser.parse_args()

    rows = [json.loads(line) for line in Path(args.path).read_text().splitlines() if line.strip()]
    groups: dict[str, list[dict]] = collections.OrderedDict()
    for row in rows:
        groups.setdefault(row["label"], []).append(row)

    summaries = []
    for label, samples in groups.items():
        load = [sample["loadgen"] for sample in samples]
        meta = [sample["meta"] for sample in samples]
        summaries.append(
            {
                "label": label,
                "reps": len(samples),
                "offered_rate": median([item["offered_rate"] for item in load]),
                "connections": load[0]["connections"],
                "pipeline": load[0]["pipeline"],
                "completed": median([item["completed"] for item in load]),
                "errors": sum(item["errors"] for item in load),
                "qps_median": median([item["qps"] for item in load]),
                "qps_min": min(item["qps"] for item in load),
                "qps_max": max(item["qps"] for item in load),
                "p50_ms": median([item["latency_us"]["p50"] for item in load]) / 1000.0,
                "p99_ms": median([item["latency_us"]["p99"] for item in load]) / 1000.0,
                "p999_ms": median([item["latency_us"]["p999"] for item in load]) / 1000.0,
                "rss_mb": median([item["server_rss_kb"] for item in meta]) / 1024.0,
                "fsync_count": median([item["fsync_count"] for item in meta]),
                "fsync_max_ms": median([item["fsync_max_us"] for item in meta]) / 1000.0,
                "expired_keys": median([item["expired_keys"] for item in meta]),
                "dbsize": median([item["dbsize"] for item in meta]),
            }
        )

    if args.json:
        print(json.dumps(summaries, indent=2))
        return 0

    header = (
        "| Label | Reps | Conns | Pipeline | Offered/s | QPS median | "
        "p50 ms | p99 ms | p999 ms | RSS MB | Errors |"
    )
    print(header)
    print("| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |")
    for item in summaries:
        print(
            f"| {item['label']} | {item['reps']} | {item['connections']} | {item['pipeline']} | "
            f"{item['offered_rate']:,.0f} | {item['qps_median']:,.0f} | "
            f"{item['p50_ms']:.2f} | {item['p99_ms']:.2f} | {item['p999_ms']:.2f} | "
            f"{item['rss_mb']:.1f} | {item['errors']} |"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
