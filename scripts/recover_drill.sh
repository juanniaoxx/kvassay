#!/usr/bin/env bash
# kill -9 演练：验证 group commit 窗口之外的数据不丢。
set -euo pipefail
cd "$(dirname "$0")/.."
: "${PORT:=6380}" "${KEYS:=100000}"
echo "TODO(P3): 写入 ${KEYS} 条 → kill -9 → 重启 → 统计实际丢失条数并打印 fsync 延迟分布"
