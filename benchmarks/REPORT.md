# kvassay 压测报告

采集日期：2026-12-24（UTC）。本报告的原始数据在 [results/raw.jsonl](results/raw.jsonl)，
每个配置 3 次独立运行的汇总在 [results/summary.md](results/summary.md)。

## 结论摘要

- **48 个样本，16 个配置，每配置 3 次；合计完成 22,104,000 个请求，0 个错误。**
- 64B SET、8 连接、pipeline=16、offered rate 100k/s：QPS 中位数 **99,994/s**，
  p50 **0.05ms**，p99 **1.44ms**，服务端 RSS 中位数 **22.9MiB**。
- 同一配置把 offered rate 提到 1M/s 后，实际吞吐中位数 **693,714/s**，
  p99 约 **1.32s**。这是 open-loop 下请求在客户端窗口排队造成的延迟，不是单次
  syscall 的服务时间。测试机是共享 VM，不能把这个数字当成裸机上限。
- 4KB value 的 p99 中位数从 64B 的 **1.51ms** 升到 **29.41ms**，吞吐仍约 49.3k/s；
  大 value 的成本主要落在尾延迟。
- group commit 间隔 0.5 / 2 / 10ms 时，3 秒内的 fsync 次数中位数分别为
  **4,632 / 1,450 / 297**，间隔参数按预期生效。
- 100ms TTL 的 0% / 50% / 100% 配置中，`expired_keys` 中位数分别为
  **0 / 2,777 / 6,000**，`DBSIZE` 中位数为 **6,000 / 3,223 / 0**
  （说明见 E5）。TTL 的惰性/抽样删除都是有界的，不保证立刻清空。

> 这不是生产容量承诺。测试在一个 4 vCPU 的 Colima VM 内，没有绑核、没有隔离
> CPU、没有与 Redis 做同机对照，也没有采集火焰图。

## 环境

| 项 | 值 |
| --- | --- |
| 宿主 | Apple M1，macOS 27.2.1，8 核 / 16GiB |
| 虚拟机 | Colima / vz，4 vCPU，8GiB，virtiofs |
| 客户机 | Ubuntu 24.04.5 LTS，Linux 6.8.0-117-generic aarch64 |
| 编译器 / 构建 | g++ 13.3.0，CMake 3.28.3，RelWithDebInfo |
| 分配器 | jemalloc 5.3.0（CMake 自动探测并链接） |
| 被测服务端 | git `04ce8c3`；其后只做压测工具、文档和等价格式化，不改变服务端逻辑 |
| 运行目录 | 每次新建容器内临时目录；server 与 loadgen 同机 |
| 压测参数 | 每次 3,000ms、预热宽限 200ms、重复 3 次；全部配置与原始值见 raw |

`run_bench.sh` 给每个样本启动新的服务进程与新的数据目录，避免上一个样本的数据、
背景过期任务或 WAL 状态污染结果。GET workload 的预填在计时窗口之前完成。除
E4 外，WAL 使用默认 `commit_batch=64`、`commit_interval_us=2000`；默认不限制
`maxmemory`（0），所以这些数字是无限 keyspace 下的吞吐/延迟对照，不是内存水位测试。

## 方法

1. loadgen 按 `start + n / rate` 为每个请求计算 `intended_at`，在单线程 epoll loop
   中维护连接和最多 `pipeline` 个在途请求。
2. 延迟定义为 **完成时刻 − intended_at**。如果请求因为在途窗口已满而晚发，它在
   队列中等待的时间也会进入 p99；这就是对 coordinated omission 的处理。
3. 计时窗口结束后仍会把已经排队的请求排空，再算 `completed / elapsed`。因此过载
   样本中的 QPS 是实际可持续吞吐，p99 里包含 backlog 排队时间。
4. 每个配置保留 3 个独立样本，报告使用中位数。服务端 RSS 来自 `/proc/<pid>/status`
   的 `VmRSS`，fsync/过期计数来自同进程的 `INFO`。
5. 原始字段名与单位：延迟为微秒，`meta.wal_bytes` 为字节，`meta.server_rss_kb` 为
   KiB；`summary.md` 已将延迟换算为毫秒、RSS 换算为 MiB。

## E1 · 连接数 × pipeline

固定 64B value、100k/s offered rate（最后两行提高 offered rate 以寻找饱和点）。

| 配置 | QPS 中位数 | p50 (ms) | p99 (ms) | p999 (ms) | RSS (MiB) |
| --- | ---: | ---: | ---: | ---: | ---: |
| c=1, p=1 | 36,022 | 2,613.15 | 5,277.05 | 5,321.80 | 22.7 |
| c=8, p=16 | 99,994 | 0.05 | 1.44 | 4.74 | 22.9 |
| c=64, p=64 | 99,998 | 0.05 | 2.52 | 12.92 | 23.3 |
| c=8, p=16, offer=500k | 499,965 | 0.10 | 26.78 | 27.67 | 23.9 |
| c=8, p=16, offer=1M | 693,714 | 735.86 | 1,315.40 | 1,323.77 | 23.6 |

**解读**

- 单连接单在途只能跟上约 36k/s，不能维持 100k/s 的 offered load；它的 p99 达到
  5.3 秒，是 open-loop 队列的真实体现（`elapsed_s` 约 8.2–8.7 秒，服务端没有丢失
  请求，也没有错误回复）。
- 8 连接 / pipeline 16 已能接住 100k/s；64 连接 / pipeline 64 并没有提高吞吐，
  反而让尾部略差。对这台 VM 上的单事件循环，继续堆连接数没有收益。
- 500k/s offered 仍能跟上；1M/s offered 超过容量，QPS 回落到约 694k/s，同时
  p50/p99 显示明显的输入队列堆积。**吞吐上限和尾延迟必须一起看**。

## E2 · value 大小

固定 c=8、p=16、50k/s offered、keyspace=10,000；64B 是 headline 配置。

| value | QPS 中位数 | p50 (ms) | p99 (ms) | RSS (MiB) |
| ---: | ---: | ---: | ---: | ---: |
| 16B | 49,999 | 0.18 | 1.73 | 6.3 |
| 64B | 49,999 | 0.09 | 1.51 | 6.7 |
| 4KB | 49,324 | 0.20 | 29.41 | 58.9 |

4KB 的吞吐仍接近 offered rate，但 p99 中位数升到 29ms，RSS 也从 6.7MiB 涨到
58.9MiB（10k 个 key × 4KB 的主体 + 结构开销）。这支持“大 value 的主要代价在
内存搬运/复制和尾延迟，而不是哈希表查找”的解释；本轮没有 `perf` 计数器，
所以不把原因进一步归到某个具体指令或 syscall。

## E3 · uniform 与 Zipf 访问

固定 GET、keyspace=10,000、c=8、p=16、100k/s offered；先用 SET 预填，再开始计时。

| 访问分布 | QPS 中位数 | p50 (ms) | p99 (ms) | p999 (ms) | RSS (MiB) |
| --- | ---: | ---: | ---: | ---: | ---: |
| uniform | 99,997 | 0.11 | 1.14 | 5.23 | 6.8 |
| zipf（s=1） | 99,997 | 0.11 | 0.71 | 3.82 | 6.8 |

Zipf 下 p99 更低（1.14 → 0.71ms），但差异只基于 3 个样本，且这个 keyset 只有
10k 个 key、没有同步读放大或网络竞争。它最多是一个值得继续验证的信号，不能
单独证明“真实热点分布一定更快”。

## E4 · group commit 间隔

固定 c=8、p=16、100k/s offered、64B SET；`commit_batch` 设得很大，使间隔触发
先于批量触发。表中 fsync 次数是 3 秒窗口内的中位数。

| commit interval | QPS 中位数 | p99 (ms) | fsync 次数中位数 | fsync 最大耗时中位数 (ms) |
| ---: | ---: | ---: | ---: | ---: |
| 500us | 99,999 | 2.44 | 4,632 | 13.27 |
| 2ms | 99,999 | 4.70 | 1,450 | 10.65 |
| 10ms | 98,632 | 7.55 | 297 | 6.55 |

间隔从 0.5ms 调到 10ms，fsync 次数按数量级下降；在 100k/s 的 offered load 下
吞吐没有明显下降，p99 中位数上升（2.44 → 7.55ms）。这也说明调大间隔会扩大
崩溃时尚未 fdatasync 的窗口：**用更多丢数据窗口换更少 I/O，而不是免费的吞吐**。

## E5 · TTL 比例

固定 c=8、p=16、2k/s offered、keyspace=6,000、`PX 100`、`ttl_fraction` 为 0 / 0.5 / 1；
运行结束后再等 1 秒给主动过期周期收尾。`expired_keys` 和 `DBSIZE` 取 INFO 值。

| TTL 比例 | QPS 中位数 | p99 (ms) | expired_keys 中位数 | DBSIZE 中位数 | RSS (MiB) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 0% | 1,999 | 1.72 | 0 | 6,000 | 5.6 |
| 50% | 1,973 | 5.05 | 2,777 | 3,223 | 5.0 |
| 100% | 2,000 | 1.84 | 6,000 | 0 | 4.6 |

50% 配置中仍看到约 223 个已过期但尚未被抽样删掉的 key：当过期 key 的采样比例
低于 25% 阈值时，主动周期会提前停止；这是有界 CPU 的取舍。访问这些 key 时惰性
路径会删除它们，但 `DBSIZE` 在这之前仍可能计入它们。100% 配置最终 `DBSIZE=0`，
RSS 也没有回到基线（内存分配器不保证把空闲页马上归还给 OS）。

## 重复性、限制与后续

- 单次样本在 VM 上会出现调度抖动，例如 E1 c=8/p=16 的一次 p99 为 65.94ms，而
  中位数是 1.44ms；E2 的 4KB 单次 p99 最高 64.94ms。报告保留原始样本而不是只报
  最好的一次，所有结论使用中位数。
- 没有固定 CPU 核、没有关闭宿主服务，也没有把 loadgen 放到独立机器；因此绝对
  QPS 只代表这套环境。适合比较同一环境下的相对变化，不适合写进生产 SLA。
- 本轮没有 Redis 对照、没有火焰图采集、没有 `perf stat` 的 cache-miss/syscall
  指标。`scripts/perf_flamegraph.sh` 提供了 Linux 上的采样入口，环境支持时可补。
- 这些实验没有覆盖 `maxmemory` 淘汰、故障注入和长时间稳定性；崩溃恢复由
  `tests/integration/crash_recovery.sh` 与 CTest 单独覆盖（SIGKILL + 截断段尾）。

## 复现

在 Linux 容器（或 Linux 宿主）中，从仓库根目录执行：

```bash
./scripts/build.sh
REPETITIONS=3 DURATION_MS=3000 ./scripts/bench_matrix.sh \
  > benchmarks/results/raw.jsonl
python3 scripts/summarize_bench.py benchmarks/results/raw.jsonl \
  > benchmarks/results/summary.md
```

macOS + Colima 的项目环境入口：

```bash
./scripts/linux_dev.sh up
./scripts/linux_dev.sh build
docker exec -i kvcore-dev bash -lc \
  'cd /src && REPETITIONS=3 DURATION_MS=3000 ./scripts/bench_matrix.sh' \
  > benchmarks/results/raw.jsonl
```
