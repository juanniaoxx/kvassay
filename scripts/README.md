开发脚本：一条命令完成构建、压测、火焰图采样与 kill -9 恢复演练。

`linux_dev.sh` 是 macOS 宿主的入口（`build.sh` 等必须在 Linux 上跑）：它用 colima 起一台 Linux VM，
把仓库挂进容器，并转发 6379–6390 端口。设计说明见 [DEV_ENV](../doces/DEV_ENV.md)。
