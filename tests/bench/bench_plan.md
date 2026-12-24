# 压测计划

工具是 `build/kvcore-loadgen`；默认使用 64B value、uniform 分布、8 连接、
pipeline=16。每次实验给新服务进程与临时数据目录，避免内存和 WAL 状态串味。
每个配置重复 3 次，报告取中位数；原始样本包含所有 3 次。

## 公共方法

- loadgen 按 `start + n / rate` 计算每个请求的 `intended_at`，而不是“收到回复
  才发下一条”。延迟是完成时刻减去 `intended_at`，包含在途窗口排队的部分。
- 每个连接最多保留 `pipeline` 个在途请求；超过窗口的排队不会被丢掉。
- 计时窗口结束后把已发出的请求排空；QPS = completed / elapsed。过载样本中的
  p99 很大，这是排队，不是单次处理的 CPU 时间。
- GET 的预填在计时窗口外；SET 在全新 keyspace 上覆盖写，keyspace 默认 100k。
- `--maxmemory 0` 表示不淘汰；本轮只测吞吐/延迟，不把结果当成内存上限验证。

## E1 · 连接数 × pipeline

固定 64B SET、offered 100k/s，比较 `(c=1,p=1)`、`(c=8,p=16)`、`(c=64,p=64)`。
再用 c=8/p=16 提到 offered 500k 和 1M，观察何时进入过载以及实际吞吐。

回答：单事件循环下，连接数和在途窗口怎样影响吞吐与尾延迟；单连接为何会被
open-loop 队列拖到秒级；容量不足时 p99 和 QPS 会分别怎么表现。

## E2 · value 大小

固定 c=8/p=16、offered 50k/s、keyspace=10k，比较 value=16B、64B、4KB。

回答：大 value 的内存搬运/复制成本如何在吞吐、p99 与 RSS 上体现。

## E3 · uniform 与 Zipf

固定 GET、c=8/p=16、offered 100k/s、keyspace=10k，比较 uniform 与 Zipf(s=1)。

回答：热点访问是否改变缓存局部性带来的尾延迟；样本量是否足以支持结论。

## E4 · group commit 间隔

固定 c=8/p=16、100k offered、64B SET；把 `commit_batch` 调大，单独比较
`commit_interval_us` = 500 / 2000 / 10000。记录 `INFO` 的 fsync 次数与最慢耗时。

回答：调大提交窗口能省多少次 fsync、QPS/p99 变化多少、崩溃时多丢多少。

## E5 · TTL 比例

固定 c=8/p=16、offered 2k/s、keyspace=6,000、PX 100ms，`ttl_fraction` =
0 / 0.5 / 1。运行结束后等 1 秒再采 `INFO` 与 `DBSIZE`。

回答：有限 CPU 的抽样过期在 0/50/100% key 过期时的删除计数、RSS 和
`DBSIZE` 滞后。低于 25% 采样命中阈值时主动周期会停止；DBSIZE 可能仍包含
逻辑过期但未删除的 key。

## 运行和输出

```bash
./scripts/build.sh
REPETITIONS=3 DURATION_MS=3000 ./scripts/bench_matrix.sh \
  > benchmarks/results/raw.jsonl
python3 scripts/summarize_bench.py benchmarks/results/raw.jsonl \
  > benchmarks/results/summary.md
```

最终结果、机器环境和误差讨论在 [benchmarks/REPORT.md](../../benchmarks/REPORT.md)。
