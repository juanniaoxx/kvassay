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

`tests/integration/*.sh` 由 CTest 驱动，启动真实 `kvcore-server` 并用
`redis-cli` / `nc` 对账。缺少 `redis-cli` 或 `nc` 时返回 77 表示跳过；CI 和
开发容器会安装这两个工具。`crash_recovery.sh` 还会 SIGKILL、重启、截断段尾，
再验证恢复后继续写入。

## 4. 压测

**工具**：自己写的 `tests/bench/loadgen` 为主，`redis-benchmark` 用同样的参数做对照，为辅。自己写的原因是：标准工具默认是 closed-loop（发完一个再发下一个），会把 p99 压得过于好看。

| 指标 | 怎么采 | 回答什么问题 |
| --- | --- | --- |
| QPS | 完成的请求数 / 墙钟时间 | 吞吐上限 |
| p50 / p99 / p999 | 客户端自己的直方图 | 尾延迟稳不稳 |
| RSS | `/proc/<pid>/status` | 内存是不是随 key 数线性涨 |
| CPU user/sys | `/proc/<pid>/stat` | 瓶颈在用户态还是系统调用 |
| fsync 次数 / 最慢耗时 | WAL 里计时并输出到 `INFO` | 提交窗口是否按预期触发 |
| 过期效果 | `expired_keys`、`DBSIZE`、RSS | 主动过期是否跟得上、内存是否回落 |
| 丢数据条数 | 恢复后对账 | group commit 窗口达没达标 |

**coordinated omission**：loadgen 按固定速率发请求（open-loop），记下 `intended_at` 和 `actual_at`，延迟按 `actual - intended` 算。这样服务端卡住时被拖后的请求也会被算进 p99，不会漏掉。

实验矩阵在 `tests/bench/bench_plan.md`（E1–E5）。

## 5. 测试替身（fake）怎么用

- **时钟**：用 `Clock` 接口注入 `FakeClock`。这是唯一允许“假”的依赖。
- **文件系统**：不 mock。用临时目录 + 真的 `fsync`，因为崩溃恢复本来就是核心测试点。
- **端口**：传 `--port 0` 让内核分配，测试里读回实际端口，避免 CI 端口冲突。
- **随机性**：`sample_keys` 的种子要能注入，失败用例才能复现。

## 6. CI

| Job | 做什么 |
| --- | --- |
| `build-and-test` (gcc) | Ubuntu 24.04：配置、编译、跑全部 CTest（含两个集成场景） |
| `build-and-test` (clang) | 同上，用 clang++ 编译以提前发现编译器差异 |

CI 定义在 `.github/workflows/ci.yml`，不运行耗时压测。ASan/UBSan 与
`clang-format --dry-run --Werror` 可在本地按 `CODE_STYLE.md` 执行，目前未接入
工作流。

## 7. 当前证据与边界

- 压测原始数据、环境、各配置中位数和结论见
  [benchmarks/REPORT.md](../benchmarks/REPORT.md)；
- `crash_recovery.sh` 覆盖进程被 SIGKILL 后的恢复，以及最后一条记录被截断
  时的恢复；它不能替代断电/文件系统故障注入，本仓库不使用 `dm-flakey`；
- 火焰图采样脚本 `scripts/perf_flamegraph.sh` 已提供，但本次容器内的
  perf 采样结果没有纳入仓库（虚拟机内的 perf 事件受环境限制）。
