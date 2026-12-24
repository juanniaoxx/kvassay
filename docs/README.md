# kvassay 文档

项目入口、构建方式、命令表和压测结论在 [根 README](../README.md)。本目录保留设计取舍、
测试方法和开发过程中的笔记；它们用于解释代码为什么长这样，不替代 README 的使用说明。

## 设计与验证

- [WHY](WHY.md)：问题、非目标，以及做到什么算完成
- [ARCHITECTURE](ARCHITECTURE.md)：I/O、并发、存储、持久化等关键决定与重估条件
- [TESTING](TESTING.md)：单元/集成/恢复测试与压测方法
- [CODE_STYLE](CODE_STYLE.md)：C++20 命名、错误处理与格式约定
- [DEV_ENV](DEV_ENV.md)：macOS 宿主 + Linux 容器的开发环境
- [ROADMAP](ROADMAP.md)：P0–P5 的实现路径与当前状态

## 学习与面试笔记

- [INTERVIEW_MAP](INTERVIEW_MAP.md)：模块可能被追问的问题与对应代码
- [RESUME](RESUME.md)：个人项目表述笔记（不是项目状态说明）
- [P0 任务书](Note/P0.md) / [P0 复盘](Note/P0_Learn.md)：从零搭出 epoll 服务的记录
- [最小 epoll 示例](Note/epoll_demo.cpp)：独立小实验，不参与项目构建

## 术语

| 词 | 一句话 |
| --- | --- |
| KV | key-value，一个 key 对应一个 value |
| TTL | 一个 key 还能活多久，到时间就删掉 |
| 淘汰 | 内存到达水位后，挑一些 key 删除腾地方 |
| 持久化 / WAL | 把状态变更先记进日志，重启时重放 |
| RESP | Redis 客户端和服务端通信的协议 |
| p99 | 100 个请求按耗时从短到长排，第 99 个的耗时 |
| RSS | 进程实际占用的物理内存 |
| pipeline | 客户端不等回复，一次发送多条命令 |
| rehash | 哈希表扩容时搬桶；渐进式即分多步搬迁 |
| group commit | 攒一批写操作，只做一次 fdatasync |
| fd | 文件描述符 |
| ADR | 架构决策记录 |
