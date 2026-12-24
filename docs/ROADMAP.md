# ROADMAP · 从空仓库到能跑

> 当前状态（2026-12）：P0–P4 已在主线完成并有测试/压测证据；P5 仍是可选实验，
> 不在当前实现范围内。下面保留原始任务分解，方便复现学习路径。

## 三条原则

1. 每个阶段结束，都要有一个**能跑、能看**的东西。不许“先把完美框架搭好再填代码”。
2. 学习目标只给问题和提示，不给答案。结论要自己从代码和数据里得出，不然面试时讲不深。
3. 每个阶段都能回答一个问题。答不上来就退回上一阶段，别带着病往前走。

| 阶段 | 做完是什么样 | 状态 |
| --- | --- | --- |
| P0 | 能接受 TCP 连接并回到 RESP 命令 | 已完成 |
| P1 | `redis-cli` 能用的 GET / SET / DEL | 已完成 |
| P2 | TTL + maxmemory + INFO | 已完成 |
| P3 | WAL + 崩溃恢复 | 已完成 |
| P4 | 压测报告 + 构建/测试证据 | 已完成（见 `benchmarks/REPORT.md`） |
| P5 | 分片实验分支（不合并） | 未做，可选 |

---

## P0 · 让服务器先回一个字节（≤ 1 天）

**做完的样子**：`./build/kvcore-server --port 6380` 能起来，用 `nc` 打字有回显。

**做之前先想清楚**：

- 看 `man 7 epoll` 的 Q&A：ET 模式下这次没把数据读干净，下一次还会通知你吗？
- `accept` 出来的 fd 如果不设 `O_NONBLOCK`，阻塞会发生在哪一行？
- 客户端突然断开时，`write` 会发生什么？`SIGPIPE` 的默认行为是什么？

**最小实现**：

- socket / bind / listen，`epoll_create1(EPOLL_CLOEXEC)`，注册 listen fd；
- `accept4(SOCK_NONBLOCK | SOCK_CLOEXEC)`，读 1 字节、写 1 字节；
- 不做缓冲、不做协议、不做连接管理。

**验证**：

```bash
./scripts/build.sh && ./build/kvcore-server --port 6380 &
printf 'a' | nc 127.0.0.1 6380          # 应该回显 a
ss -ltnp | grep 6380                    # 看到 LISTEN 和 backlog
strace -c -p "$(pgrep kvcore-server)"   # 系统调用应该只有 accept4/read/write/epoll_wait
```

客户端 Ctrl-C 之后，服务端不能崩，fd 也不能泄漏（`ls /proc/<pid>/fd | wc -l` 前后一样）。

**可选**：处理 `EPOLLRDHUP` 半关闭；忽略 `SIGPIPE`。

---

## P1 · 协议与单表（3–5 天）

**做完的样子**：`redis-cli -p 6380 ping / set / get / del` 全部能用。

**做之前先想清楚**：

- RESP 的 bulk string 是长度前缀。缓冲区里只到了半行长度时，解析器该返回什么？游标停在哪？
- 一次 `read` 进来 3 条完整命令加半条命令，怎么切才能不丢状态？
- 解析时为什么尽量用 `string_view` 指向缓冲区，而不是先 `substr` 成 `std::string`？悬垂风险在哪？

**最小实现**：

- `InputBuffer` + `RespDecoder`：能增量解析，不靠跨次状态；
- `Dict`：链地址 + 渐进式 rehash，写路径每次搬 `kRehashStep` 个桶；
- `OutputBuffer`：处理 `EAGAIN`（写不完的留着，下次继续）；
- `Server::dispatch`：用表来分发命令。

**验证**：

```bash
redis-cli -p 6380 set k v; redis-cli -p 6380 get k
```

单测覆盖：逐字节喂一条命令、一次喂 3 条、超长 bulk、非法前缀（见 `tests/unit/test_decoder.cpp`）。

**可选**：实现 `SCAN` 游标，专门测“rehash 扫描到一半时，既不重复也不遗漏”。

---

## P2 · 过期、淘汰与观测（3 天）

**做完的样子**：`EXPIRE` / `TTL` 生效；`maxmemory` 到顶后 RSS 会回落；`INFO` 有数。

**做之前先想清楚**：

- 抽样过期的期望复杂度是多少？采样里过期比例超过 25% 时，为什么要再跑一轮？
- 每 key 一个 `timerfd`，在 1000 万 key 时会多花多少内存、多少个 fd？
- 采样 5 个做 LRU，命中率会掉多少？怎么用实验估这个损失？

**最小实现**：

- `Expirer`：惰性删除 + 每 100ms 一轮主动抽样；
- `LruEvictor`：超过 `maxmemory` 时采样 5 个，淘汰最久没访问的那个；
- `Metrics` + `INFO`；cron 定时器挂在 `EventLoop::run_after` 上。

**验证**：

- 给 1000 个 key 设 TTL，看 `TTL` 倒计时和 `DBSIZE` 回落；
- 灌 100 万个 key，把 `maxmemory` 调到一半，看 RSS 和 `evicted_keys`；
- 让 80% 的 key 集中过期，用 `perf top` 看 `active_expire_cycle` 占多少 CPU。

**可选**：把采样数做成配置，跑 5 / 10 / 20 的命中率曲线。

---

## P3 · 持久化与恢复（5–7 天）

**做完的样子**：`kill -9` 之后重启，group commit 窗口以外的数据一条不少。

**做之前先想清楚**：

- `fdatasync` 返回成功了，目录项就安全了吗？新建段文件时什么时候要 `fsync` 目录？
- 段文件尾部被截断一半，恢复时应该信长度字段还是 CRC32？
- group commit 批次越大，吞吐越高、能丢的数据窗口也越大。你的 SLA 允许多大？

**最小实现**：

- 记录格式：`magic | len | crc32 | payload`；
- 主线程把记录 `write` 进 `pending_`，提交线程按 64 条或 2ms 做一次 `fdatasync`；
- 段滚动（默认 64MB）+ `replay_tail`：按编号重放全部完整记录；compaction/
  snapshot 尚未实现，因此不能只重放尾段。

**验证**：

```bash
# 写 10w 条 → kill -9 → 重启 → 用 redis-cli 对账
./scripts/recover_drill.sh
# 人为截断最后一个段文件，应该能恢复到最后一条完整记录
truncate -s -7 <segment>
```

记录 `fsync` 延迟直方图（P4 要用）。

**可选**：只读段的后台合并（compaction），并测写放大。

---

## P4 · 压测、剖析与结论（3 天）

**做完的样子**：一份能复现的压测报告 + 火焰图 + 把“重新评估记录”填上。

**做之前先想清楚**：

- p99 和 pipeline 深度是什么关系？为什么 pipeline 越深，p99 越“好看”？
- coordinated omission 是怎么让压测结果偏乐观的？open-loop 怎么修？
- 怎么证明瓶颈在 syscall 而不是哈希表？`perf stat` 的哪个计数器能说明问题？

**最小实现**：

- `tests/bench/loadgen`：open-loop 定速发请求，记录 `intended_at`；
- 跑 `tests/bench/bench_plan.md` 里的 E1–E5；
- `scripts/perf_flamegraph.sh` 采火焰图。

**验证**：同一个实验重复 3 次，QPS 波动 < 5%；火焰图上的热点和你的猜测一致。

**可选**：和 `redis-benchmark` 用同样的参数比一比，写清楚差别从哪来。

---

## P5 · 分片实验分支（可选，不合并）

**做完的样子**：`experiment/sharded` 分支上有一组对照数据，结论写进文档，主线保持单线程。

**做之前先想清楚**：

- 多分片时，哪些字段会落在同一个 cache line 上，产生伪共享？
- 跨分片的 `MGET` 怎么保证语义？两阶段提交的代价是多少？
- MPSC 队列的背压（生产比消费快时怎么办）怎么传回网络线程？

**最小实现**：`SO_REUSEPORT` 多 Reactor + 每分片独立的 `Dict` + MPSC 投递。

**验证**：2 / 4 / 8 核的扩展比；热点 key 下的 p99 抖动；和单线程版本的对照表。

**出口**：数据写进 `ARCHITECTURE.md` 的 D2 重估条件，分支归档，不合并。
