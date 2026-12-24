# 压测计划（P4 填充）

固定：单核绑核（taskset）、value 64B、key 均匀分布、连接数 ∈ {1, 8, 64}、pipeline ∈ {1, 16, 64}。

| 实验 | 变量 | 要回答的问题 |
| --- | --- | --- |
| E1 | 连接数 × pipeline | 单核 QPS 上限在哪，瓶颈是 syscall 还是 dict |
| E2 | value 16B / 64B / 4KB | 拷贝与内存分配占比如何变化 |
| E3 | zipf vs uniform | 缓存局部性对 p99 的影响 |
| E4 | fsync 间隔 0.5/2/10ms | 吞吐与丢数据窗口的曲线 |
| E5 | 过期比例 0/50/100% | active expire 的 CPU 占比与 RSS 回落 |

> 所有延迟数据用 open-loop 定速发射，记录 intended_at，避免 coordinated omission。
