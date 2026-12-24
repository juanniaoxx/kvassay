开发脚本：一条命令完成构建、单元/集成测试、压测、火焰图采样与 kill -9 恢复演练。

`linux_dev.sh` 是 macOS 宿主的入口（`build.sh` 等必须在 Linux 上跑）：它用 colima 起一台 Linux VM，
把仓库挂进容器，并转发 6379–6390 端口。设计说明见 [DEV_ENV](../docs/DEV_ENV.md)。

```bash
./scripts/build.sh                          # CMake configure + build
./scripts/run_bench.sh                      # one measured sample (JSON on stdout)
./scripts/bench_matrix.sh                   # E1-E5, see benchmarks/REPORT.md
KEYS=10000 ./scripts/recover_drill.sh       # SIGKILL + truncated-tail drill
```
