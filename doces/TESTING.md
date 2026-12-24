# TESTING · 测什么、怎么测、怎么压

## 0. 原则

- 不追覆盖率数字，追“挂了能不能一眼看出是哪个模块”。
- **不 mock 文件系统，也不 mock socket**：`fsync` 的语义、`EAGAIN` 的行为本身就是要测的东西，mock 掉等于测了个假的。
- 每个阶段结束就把当阶段的测试补上，不要攒到最后一起补。

## 1. 单元测试（必须测）

| 模块 | 必须测到什么 | 怎么测 |
| --- | --- | --- |
| `protocol/decoder` | 逐字节喂（半包）、一次喂 3 条（粘包）、超长 bulk、负数长度、非法前缀、空参数 | 直接用内存里的 `InputBuffer` 构造输入，不碰 socket |
| `storage/dict` | 覆盖写、删不存在的 key、rehash 进行中 `get/erase/scan`、负载因子边界、扩容前后 key 集合一致 | 用 `std::map` 当标准答案来对拍 |
| `storage/expire` | 用 `FakeClock` 拨时间，测 TTL 边界前后 1ms、过期后 `get` 返回 `nullopt`、主动过期删掉的比例 | 假时钟，不 `sleep` |
| `storage/evict` | 采样真的能采到“最久没访问”的、`maxmemory` 边界、淘汰后 `size()` 会降 | 假时钟 + 固定的 key 集合 |
| `persistence/wal` | 记录 round-trip、CRC 被改坏、尾部截断一半、`committed_seq` 只增不减 | 临时目录 + 真的文件 |
| `persistence/segment` | `roll` 之后 `replay_tail` 能读全、合并前后 key 集合一致 | 临时目录 + `std::map` 对拍 |

关键设计：`Clock` 是一个接口（`include/kvcore/base/clock.hpp`），过期和淘汰的测试都用 `FakeClock` 拨表，不许出现 `sleep(1)` 这种慢测试。

## 2. 明确不测（以及为什么）

| 不测 | 原因 |
| --- | --- |
| epoll 的内核行为 | 这是内核承诺的事，交给集成测试覆盖，不 mock 系统调用 |
| jemalloc 内部实现 | 第三方代码。只对账 RSS 和 `stats` 的总量 |
| 段合并的性能 | 属于压测的范围，单测只验证正确性 |
| 多线程竞争 | P5 之前没有多线程。有了再加 TSan |

## 3. 集成测试

起一个真的进程，用 `redis-cli` 当客户端，验“端到端”的行为，不验某个函数的返回值。

| 场景 | 怎么做 | 期望 |
| --- | --- | --- |
| 基本读写 | `redis-cli set/get/del` | 返回值和 `redis-cli` 一样 |
| 半包 | `printf 'GET k\r' \| nc` 分两次发 | 第二段到了才返回，不提前报错 |
| 并发 | 8 个 `redis-cli` 同时写不同的 key | 全部成功，`DBSIZE` 对得上 |
| 崩溃恢复 | 写 N 条 → `kill -9` → 重启 | 丢的数据不超过一个 group commit 窗口 |
| 段尾截断 | `truncate -s -7` 最后一个段 | 能恢复到最后一条完整记录，不崩 |

`tests/integration/*.sh` 由 CTest 驱动。骨架阶段直接返回 77，表示 skip。

## 4. 压测

**工具**：自己写的 `tests/bench/loadgen` 为主，`redis-benchmark` 用同样的参数做对照，为辅。自己写的原因是：标准工具默认是 closed-loop（发完一个再发下一个），会把 p99 压得过于好看。

| 指标 | 怎么采 | 回答什么问题 |
| --- | --- | --- |
| QPS | 完成的请求数 / 墙钟时间 | 吞吐上限 |
| p50 / p99 / p999 | 客户端自己的直方图 | 尾延迟稳不稳 |
| RSS | `/proc/<pid>/status` | 内存是不是随 key 数线性涨 |
| CPU user/sys | `/proc/<pid>/stat` | 瓶颈在用户态还是系统调用 |
| fsync p99 | WAL 里埋点 | 掉电会丢多少，窗口可不可控 |
| expire CPU 占比 | `perf top` 采样 | 抽样过期会不会失控 |
| 丢数据条数 | 恢复后对账 | group commit 窗口达没达标 |

**coordinated omission**：loadgen 按固定速率发请求（open-loop），记下 `intended_at` 和 `actual_at`，延迟按 `actual - intended` 算。这样服务端卡住时被拖后的请求也会被算进 p99，不会漏掉。

实验矩阵在 `tests/bench/bench_plan.md`（E1–E5）。

## 5. 测试替身（fake）怎么用

- **时钟**：用 `Clock` 接口注入 `FakeClock`。这是唯一允许“假”的依赖。
- **文件系统**：不 mock。用临时目录 + 真的 `fsync`，因为崩溃恢复本来就是核心测试点。
- **端口**：传 `--port 0` 让内核分配，测试里读回实际端口，避免 CI 端口冲突。
- **随机性**：`sample_keys` 的种子要能注入，失败用例才能复现。

## 6. CI 建议

| Job | 做什么 |
| --- | --- |
| build | `-Wall -Wextra -Werror`，gcc 和 clang 各跑一次 |
| unit | `ctest -R unit`，Release 和 Debug 两档 |
| sanitize | Debug + ASan/UBSan 跑单测；TSan 只在 P5 分支打开 |
| integration | `ctest -R integration`，Linux runner（需要 epoll） |
| format | `clang-format --dry-run --Werror` |

## 7. 待补

- 待定：P3 的断电容错测试要不要引入 `dm-flakey` / `libeatmydata` 来模拟写丢失。
- 待补：压测的基线数字（QPS / p99 / RSS），P4 回填到本文和 `WHY.md`。
