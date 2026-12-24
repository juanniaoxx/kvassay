# INTERVIEW_MAP · 面试会被问什么，答案在哪段代码里

用这张表准备面试：每一行是一个模块，列出可能被追问的点，以及你能指着哪段代码回答。

**道理很简单：指不出代码的，就是没做过。** 所以每一条都要能落到一个文件或一个符号上。

## 1. 模块对应的知识点和代码

| 模块 | 会被问到 | 代码在哪 |
| --- | --- | --- |
| 事件循环 | epoll LT 和 ET 的区别、`EAGAIN`、`EPOLLRDHUP`、惊群、为什么 ET 必须读到空 | `src/core/net/event_loop.cpp` 的 `poll_once()`；`include/kvcore/net/event_loop.hpp` |
| 连接管理 | 非阻塞写、半关闭、fd 泄漏、TIME_WAIT、`SIGPIPE` | `src/core/net/connection.cpp` 的 `on_readable()/on_writable()` |
| 输出缓冲 | TCP 粘包和半包、写缓冲上限和背压、`sendmsg` 分散写 | `src/core/net/buffer.cpp` 的 `OutputBuffer::write_remaining()` |
| 协议解析 | 增量解析、长度前缀、内存放大攻击、`string_view` 的生命周期 | `src/core/protocol/decoder.cpp` 的 `RespDecoder::next()`、`kMaxBulkLen` |
| 哈希表 | 负载因子、冲突怎么处理、渐进式 rehash、SCAN 游标、迭代器失效 | `src/core/storage/dict.cpp` 的 `rehash_step()`、`scan()`、`migrate_index_` |
| 过期 | 惰性删除和定时删除的区别、时钟回拨、单次扫描的 CPU 上限 | `src/core/storage/expire.cpp` 的 `active_expire_cycle()`、`kSampleSize` |
| 淘汰 | LRU / LFU、近似 LRU、采样命中率、内存水位 | `src/core/storage/evict.cpp` 的 `evict_if_needed()`、`kLruSample` |
| 持久化 | `fsync` 和 `fdatasync` 的区别、group commit、写放大、崩溃一致性 | `src/core/persistence/wal.cpp` 的 `append()`、`commit_loop()`、`committed_seq()` |
| 段管理 | 文件格式、CRC32、截断后恢复、compaction | `src/core/persistence/segment.cpp` 的 `roll()`、`replay_tail()`、`kRecordMagic` |
| 内存 | 分配器怎么选、RSS 和虚拟内存、碎片、jemalloc arena | `src/core/metrics/metrics.cpp` 的 `render()`；`scripts/perf_flamegraph.sh` |
| 并发 | 单线程模型、内存序、伪共享、MPSC 队列 | `ARCHITECTURE.md` 的 D2 / D3；P5 分支 `experiment/sharded` |
| 构建 | 静态库怎么拆、FetchContent、编译告警、LTO | `CMakeLists.txt`（`kvcore_core` / `kvcore_server`） |
| 测试 | 假时钟、跟标准答案对拍、skip 的含义 | `tests/unit/test_dict.cpp`、`tests/CMakeLists.txt` |
| 压测 | p99、coordinated omission、open-loop 和 closed-loop | `tests/bench/loadgen.cpp`、`tests/bench/bench_plan.md` |
| 性能分析 | `perf record`、火焰图、syscall 占比、cache miss | `scripts/perf_flamegraph.sh` |

## 2. 项目级的追问（大概率从简历直接问过来）

| 追问 | 回答的骨架 | 答案落在哪 |
| --- | --- | --- |
| 为什么用单线程？多核不是浪费吗？ | 先说结论：先要 p99 稳定；再给数据：单核 QPS 和 2/4/8 核的扩展比；再给反例：分片以后热点 key 的 p99 反而更差 | D2 / D3、P5 分支 |
| 为什么不用 fork 做快照？ | 句子：fork 的停顿随堆大小线性增长 → 数据：fork 耗时、COW 缺页数 → 反例：段滚动恢复更慢，但能接受 | D7 |
| 你的 QPS 是怎么测的？ | 句子：open-loop 定速 + 记录 `intended_at` → 数据：E1 矩阵 → 反例：closed-loop 会把 p99 压得好看 | `bench_plan.md`、`loadgen.cpp` |
| 掉电会丢多少？ | 句子：不超过一个 commit 窗口 → 数据：`kill -9` 后对账 → 边界：段文件的目录项也要 fsync | `wal.cpp`、`crash_recovery.sh` |
| 内存涨了怎么办？ | 句子：先过期，再淘汰，最后拒写 → 数据：RSS 和 key 数的关系 → 边界：删大 key 是 O(1) 还是 O(n) | `expire.cpp`、`evict.cpp` |
| 让你扩到多核，怎么改？ | 句子：`SO_REUSEPORT` + 分片 + MPSC → 代价：跨分片怎么保证语义 → 数据：P5 对照 | D3、`experiment/sharded` |

## 3. 回答的模板（三步，控制在 60 秒内）

1. **结论**：我选了 A，因为在这个场景下 B 的代价更高。
2. **数据**：在 X 条件下测得 A 是……，B 是……（没数据就说“这是待验证的假设”，别编）。
3. **边界**：如果条件变成 Y，我会重新考虑，触发条件是……。

## 4. 不要装懂的地方

- `io_uring` 的 SQE / CQE 细节：只调研过，代码里走的是 epoll，就直说“没落地”。
- 内核 `fsync` 在 ext4 上具体怎么实现（journal 提交、barrier）：只知道现象，不装懂。
- Raft / 一致性：不属于这个项目，直接说“那是另一个项目”。
- Redis 内部实现：只对照过策略，没有逐行读过 Redis 源码，别说过头。

## 5. 反问面试官的问题

- “你们线上缓存层的 p99 主要花在过期扫描还是网络栈？”——把话题拉回自己熟的领域。
- “这个岗位更看重单机性能优化，还是分布式一致性？”——听完再决定要不要展开 P5。
