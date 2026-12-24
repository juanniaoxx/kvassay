# kvcore

一个单机内存 KV 存储（C++20）。过期、淘汰、持久化这三块都做成可以替换的实现，用同一套压测工具比较每种做法的 p99、RSS 和丢数据条数。

> 不是把 Redis 的命令再写一遍。这里每个设计选择，都要能拿数据回答“为什么”。

## 现在到哪一步了

骨架阶段：目录、接口、文档、构建系统都有了，实现按 `doces/ROADMAP.md` 一步一步往上填。

## 快速开始

Linux 宿主（或者你已经在 Linux 容器里）：

```bash
./scripts/build.sh                 # 配置 + 编译
./build/kvcore-server --port 6380  # 启动
redis-cli -p 6380 ping            # 验证（P1 起可用）
```

macOS 宿主：事件循环用的是 epoll（见 `ARCHITECTURE.md` 的 D1），macOS 没有它，**编不过也跑不起来**，要走 Linux 容器：

```bash
./scripts/linux_dev.sh up                              # colima + 镜像 + 容器，多跑几次也没事
./scripts/linux_dev.sh build                           # 容器内编译
./scripts/linux_dev.sh run --port 6380                 # 容器内启动
redis-cli -p 6380 ping                                # 6379–6390 已映射到宿主，可以直接连
```

详见 [DEV_ENV](doces/DEV_ENV.md)：宿主和容器怎么分工、外置盘怎么挂、P0 的验收清单和已知的坑。

## 目录

| 目录 | 放什么 |
| --- | --- |
| `include/kvcore/` | 对外暴露的头文件 |
| `src/core/` | 核心库：net / protocol / storage / persistence / metrics |
| `src/server/` | 服务层：命令分发、组件组装、启动参数 |
| `tests/` | 单元测试、端到端测试、压测工具和计划 |
| `scripts/` | 构建、压测、火焰图、崩溃恢复演练 |

## 文档

设计文档都在 `doces/` 里：

- [文档总览](doces/README.md)
- [WHY](doces/WHY.md)：为什么做，解决什么问题，不做什么
- [ARCHITECTURE](doces/ARCHITECTURE.md)：13 个关键决定，以及什么时候该重新考虑
- [ROADMAP](doces/ROADMAP.md)：P0 到 P5，每个阶段做什么
- [CODE_STYLE](doces/CODE_STYLE.md)：C++20 的写法约定
- [TESTING](doces/TESTING.md)：测什么、不测什么、怎么压
- [INTERVIEW_MAP](doces/INTERVIEW_MAP.md)：每个模块会被问什么，代码在哪
- [DEV_ENV](doces/DEV_ENV.md)：macOS 上的 Linux 容器环境
- [RESUME](doces/RESUME.md)：简历怎么写、每个数字从哪来
- [P0 任务书](doces/Note/P0.md)：词汇表、任务清单、验收命令、症状对照表
- [P0 复盘](doces/Note/P0_Learn.md)：P0 做完后的学习记录和调试过程

## 依赖

第三方代码不进 `src/`：gtest 用 FetchContent 拉取，jemalloc / liburing 用 `find_package` 可选接入；缺了也能编译，只在 `INFO` 里标出来。
