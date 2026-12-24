#!/usr/bin/env bash
# 一条命令完成配置 + 编译；默认 RelWithDebInfo 便于 perf 采样。
set -euo pipefail
cd "$(dirname "$0")/.."
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo "$@"
cmake --build build -j "$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
