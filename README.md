# kvassay

**一个用 C++20 写成的单机内存 KV 存储：能跑、能恢复、能用数据解释取舍。**

[![CI](https://github.com/juanniaoxx/kvassay/actions/workflows/ci.yml/badge.svg)](https://github.com/juanniaoxx/kvassay/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C.svg)](https://en.cppreference.com/w/cpp/20)

仓库地址：[github.com/juanniaoxx/kvassay](https://github.com/juanniaoxx/kvassay)

kvassay 把几个通常藏在“缓存服务”内部的选择拆开实现：RESP 子集与增量解析、
Linux epoll ET 事件循环、链地址哈希表与渐进式 rehash、惰性/抽样过期、近似 LRU、
WAL group commit 和崩溃恢复。它们共享同一套压测工具，性能结论保留在
[benchmarks/REPORT.md](benchmarks/REPORT.md) 中。

> 这是一个测量驱动的学习项目，不是生产级 Redis 替代品。目标是在单机上把
> **正确的边界、可恢复的日志和可复现的数字** 做扎实。仓库名是 kvassay；
> 为保留早期设计文档，代码命名空间、库名与二进制仍使用 `kvcore` 前缀。

## 特性

- **可直接用 `redis-cli`**：支持 PING、GET、SET、DEL、EXISTS、EXPIRE、TTL、INCR、
  SCAN、DBSIZE、INFO、ECHO；支持 pipeline 和 Redis RESP 数组。
- **单线程事件循环 + 非阻塞 I/O**：epoll ET、accept loop、输入/输出缓冲，正确处理
  半包、粘包、`EAGAIN` 和 `EPOLLRDHUP`。
- **有界限的存储策略**：哈希表每步迁移 8 个桶；过期采用惰性删除 + 100ms 抽样；
  `--maxmemory` 超限时按 5 个样本做近似 LRU 淘汰。
- **可恢复的 WAL**：记录格式 `magic | len | crc32 | payload`，后台线程按 64 条或
  2ms 做 fdatasync；段文件滚动、目录 fsync、半条记录/坏 CRC 的尾部恢复都有测试。
- **可复现的验证**：40 个单元测试 + 2 个真实进程集成场景；48 个压测样本完整入库。

## 架构

```text
 redis-cli / kvcore-loadgen
             │ RESP over TCP
             ▼
        Acceptor (accept4, EPOLLET)
             │
             ▼
        Connection ── InputBuffer ── RespDecoder
             │                          │
             └────────── Server::dispatch ◄────────┘
                            │
                 ┌──────────┼──────────────┐
                 ▼          ▼              ▼
              Dict ── Expirer         LruEvictor
                │          (100ms cron, sample 5/20)
                │
                └── 归一化写命令 → Wal::append（pending queue）
                                      │
                          commit thread: write → fdatasync → roll
                                      │
                               CRC WAL segments
                                      │
                        SegmentManager::replay_tail
```

详细取舍和“什么时候应当重估”见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。

## 快速开始

### Linux 宿主

需要支持 C++20 的编译器、CMake ≥ 3.24、Git、测试用的 `redis-cli` 和 `nc`。
Ubuntu 24.04 上：

```bash
sudo apt-get install -y build-essential cmake git redis-tools netcat-openbsd
# 可选：jemalloc；缺少时 CMake 会自动退回默认分配器
sudo apt-get install -y libjemalloc-dev

git clone https://github.com/juanniaoxx/kvassay.git
cd kvassay
./scripts/build.sh
./build/kvcore-server --port 6380 --dir ./kvcore-data
```

另开一个终端：

```bash
redis-cli -p 6380 ping
# PONG
redis-cli -p 6380 set session:42 hello EX 60
redis-cli -p 6380 get session:42
redis-cli -p 6380 ttl session:42
redis-cli -p 6380 info | head
```

事件循环使用 Linux epoll，所以服务端本身不在 macOS 上编译。macOS 请走 Linux
开发容器：

```bash
./scripts/linux_dev.sh up
./scripts/linux_dev.sh build
./scripts/linux_dev.sh test
./scripts/linux_dev.sh run --port 6380
```

### 构建与测试

```bash
./scripts/build.sh                    # CMake RelWithDebInfo + build
./scripts/linux_dev.sh test           # macOS 容器内
# 或 Linux 上：
ctest --test-dir build --output-on-failure
```

CMake 默认 `KVCORE_BUILD_TESTS=ON` 并用 FetchContent 拉取 GoogleTest；没有网络时
可以 `-DKVCORE_BUILD_TESTS=OFF` 只构建 server 和库。当前 CTest 共 **42/42** 通过：
40 个单元用例和 2 个真实进程集成场景（含 SIGKILL + 段尾截断恢复）。

## 支持的命令

| 命令 | 说明 |
| --- | --- |
| `PING [message]` | 无参数返回 `PONG`，有参数返回该 bulk string |
| `SET key value [EX seconds \| PX milliseconds] [NX \| XX]` | 覆盖写；设置绝对过期时刻并写入 WAL；`NX`/`XX` 为 Redis 语义 |
| `GET key` | 命中返回 bulk string，不存在/已过期返回 nil |
| `DEL key [key ...]` | 返回实际删除的 live key 数 |
| `EXISTS key [key ...]` | 返回 live 出现次数；重复 key 会重复计数 |
| `EXPIRE key seconds` | 设置 TTL；`seconds <= 0` 立即删除；返回 1/0 |
| `TTL key` | 返回剩余秒数；不存在 `-2`，无过期 `-1` |
| `INCR key` | 有符号 64 位整数加一；保留原 TTL，溢出/非整数返回错误 |
| `SCAN cursor [MATCH pattern] [COUNT n]` | 游标遍历；MATCH 支持 `*`、`?`；不保证并发扩容时无重复 |
| `DBSIZE` | 当前字典中的 key 数（可能包含尚未被主动抽样删除的逻辑过期 key） |
| `INFO [section]` | 返回服务器、内存、keyspace 指标；section 参数当前忽略 |
| `ECHO message` | 返回原样 bulk string；兼容 `redis-cli --pipe` 的结束哨兵 |

错误统一返回 Redis 错误回复。命令名大小写不敏感；参数和协议帧见
[src/core/protocol/decoder.cpp](src/core/protocol/decoder.cpp)。

## 启动选项

| 选项 | 默认 | 说明 |
| --- | --- | --- |
| `--host ADDR` | `127.0.0.1` | IPv4 绑定地址 |
| `--port PORT` | `6380` | 监听端口；`0` 让内核分配并打印实际端口 |
| `--maxmemory BYTES` | `4294967296` | 字典估算内存水位；`0` 表示不限制；不是 RSS 硬上限 |
| `--dir PATH` | `./kvcore-data` | WAL 段目录 |
| `--no-persistence` | 关闭 | 纯内存模式，不写 WAL |
| `--segment-bytes BYTES` | `67108864` | 单段滚动阈值（64MiB） |
| `--commit-batch N` | `64` | 攒够 N 条记录触发一次提交 |
| `--commit-interval-us N` | `2000` | 最长 group commit 等待（微秒） |
| `--help` / `-h` | — | 用法 |

## 过期、淘汰与持久化语义

### TTL

- 访问路径（GET/DEL/EXISTS/EXPIRE/TTL 等）先做惰性过期检查，过期 key 不返回。
- 事件循环每 100ms 跑一次有界主动采样：每轮最多采 20 个，过期比例超过 25%
  才继续，一轮最多 16 次。**不保证所有逻辑过期 key 立刻消失**。
- SET 等写命令把过期时刻换算为 Unix 毫秒后写入 WAL；进程重启后按墙钟重新
  换算为单调时钟，因此 TTL 不会因为重启而从 0 重新计时。

### 内存水位

- `--maxmemory` 比较的是字典节点、字符串和桶数组的**估算值**
  （`Dict::estimated_memory_bytes`），不是进程 RSS。
- 超限时每次采样 5 个 key，淘汰 `last_access_ms` 最小的路径，直到降到水位或表为空。
- `INFO` 的 `used_memory_rss` 来自 `/proc/self/status`，用于和估算值区分；
  jemalloc 不会保证删除后立刻把页还给 OS。

### WAL 与崩溃恢复

- 一次写请求先应用/归一化为 SET/DEL 记录并追加到 WAL，再改内存表并回复。
- WAL 由独立提交线程写入并 fdatasync：默认 64 条或 2ms 触发一次。日志满了
  会按 `--segment-bytes` 滚动并 fsync 目录项。
- 启动时按段编号重放全部完整记录；如果最后一条记录被截断或 CRC 错误，
  会停在最后一个完整记录并截断损坏尾部。当前**没有快照/compaction**，
  恢复成本随历史全部段增长。
- 写响应的确认不等价于已经落到磁盘：进程被 SIGKILL 时，最多可能丢掉当前尚未
  提交的 group commit 窗口。提交之后的数据由
  [crash_recovery.sh](tests/integration/crash_recovery.sh) 验证可恢复。
- `SegmentManager` 负责段的创建与重放；正在运行的 `Wal` 自己负责写入时的滚动。

## 压测

工具是仓库内的 [kvcore-loadgen](tests/bench/loadgen.cpp)：单线程 epoll、open-loop
定速发射，记录每个请求的 `intended_at`，用“完成时刻 − 计划时刻”计算延迟。
这样当服务端卡住、请求在客户端窗口排队时，延迟不会从统计里静默消失。

| 实验（中位数，3 次重复） | 结果 |
| --- | --- |
| 64B SET，c=8，p=16，offered 100k/s | **99,994 QPS**，p50 0.05ms，p99 1.44ms，RSS 22.9MiB |
| 同配置 offered 500k / 1M | 499,965 / 693,714 QPS；1M 时 p99 1.32s（输入队列） |
| GET，100k/s，uniform vs Zipf | 99,997 QPS；p99 1.14ms vs 0.71ms |
| group commit 0.5 / 2 / 10ms 的 fsync 次数（3s） | 4,632 / 1,450 / 297 |
| TTL 0% / 50% / 100%，2k/s，PX 100 | expired_keys 0 / 2,777 / 6,000；DBSIZE 6,000 / 3,223 / 0 |

完整环境、E1–E5 表格、样本波动和边界见
[benchmarks/REPORT.md](benchmarks/REPORT.md)；原始 48 个样本在
[benchmarks/results/raw.jsonl](benchmarks/results/raw.jsonl)。复现：

```bash
./scripts/build.sh
REPETITIONS=3 DURATION_MS=3000 ./scripts/bench_matrix.sh \
  > benchmarks/results/raw.jsonl
python3 scripts/summarize_bench.py benchmarks/results/raw.jsonl
```

压测在 Apple M1 上的 4 vCPU Colima VM（Ubuntu 24.04，g++ 13.3，jemalloc 5.3）
采集，没有绑核、没有 Redis 同机对照，也没有火焰图结果。应把数字当作同环境下的
相对证据，而不是生产 SLA。

## 项目结构

```text
include/kvcore/         公共接口：base / net / protocol / storage / persistence / metrics / server
src/core/               核心库实现：事件循环、缓冲、RESP、字典、过期/淘汰、WAL、段、指标
src/server/             命令分发、组件组装、CLI
tests/unit/             gtest 单测（假时钟、内存 InputBuffer、临时目录真文件）
tests/integration/      真实进程 e2e + SIGKILL + 截断尾段恢复
tests/bench/            loadgen 源码与实验计划
benchmarks/             压测报告、原始数据、汇总
scripts/                构建、容器、压测、恢复演练、perf 采样入口
docs/                   架构、测试、代码风格、路线图和开发笔记
```

## 验证过的边界与已知限制

- **只支持 Linux**：依赖 epoll/accept4；macOS 通过容器运行。
- **不是完整 Redis**：没有事务、Lua、发布订阅、复制、集群、ACL、TLS、持久化
  RDB/AOF；`SCAN` 的 MATCH 只实现基本 `*`/`?` 通配。
- **单事件循环**：业务状态没有锁、不会利用多核；WAL 有独立提交线程。
  1M offered rate 下吞吐约 694k/s 同时 p99 明显恶化（见报告）。
- **内存上限是估算水位**，可能因分配器碎片与主动过期采样而偏离 RSS；
  WAL 异步队列当前没有背压，磁盘长期停顿时 pending 队列会增长。
- **没有 compaction/快照**：旧 WAL 段全部保留，恢复重放时间随历史增长；
  尚未实现断电/文件系统故障注入或生产级运维集成。
- **进程信号**：`Server::stop()` 提供了进程内的停止路径；CLI 进程收到
  SIGINT/SIGTERM 时走操作系统默认终止，不代表一次优雅 shutdown。

## 进一步阅读

- [文档总览](docs/README.md)
- [为什么做这个项目](docs/WHY.md)
- [架构取舍与重估条件](docs/ARCHITECTURE.md)
- [测试与压测方法](docs/TESTING.md)
- [开发环境（macOS 容器）](docs/DEV_ENV.md)
- [压测报告](benchmarks/REPORT.md)
- [贡献指南](CONTRIBUTING.md) · [安全策略](SECURITY.md) · [MIT License](LICENSE)

欢迎提 issue 或 pull request。提交前请运行完整 CTest；如果改动涉及性能或恢复，
把原始证据一起提交到 `benchmarks/results/` 或 `tests/`，并说明你换来了什么、
付出了什么。
