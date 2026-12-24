# kvcore 文档

代码在 [kvcore](https://github.com/juanniaoxx/CS-Learn/tree/main/Code/kvcore)。

**想先弄明白这个项目是什么：**

- [WHY](WHY.md)：为什么要做，解决什么问题，不做什么
- [ARCHITECTURE](ARCHITECTURE.md)：关键选择、放弃的备选方案和代价
- [ROADMAP](ROADMAP.md)：P0 到 P5 每个阶段要做什么
- [CODE_STYLE](CODE_STYLE.md)：C++20 的写法约定
- [TESTING](TESTING.md)：测什么、怎么测、怎么压
- [INTERVIEW_MAP](INTERVIEW_MAP.md)：每个模块会被问什么、对应哪段代码
- [DEV_ENV](DEV_ENV.md)：macOS 上的 Linux 容器环境怎么搭
- [RESUME](RESUME.md)：简历怎么写，每个数字从哪来

**动手做的时候看：**

- [Note/P0.md](Note/P0.md)：P0 的任务书，按 T1 到 T4 一步步做
- [Note/P0_Learn.md](Note/P0_Learn.md)：P0 做完后的复盘和调试记录
- [Note/epoll_demo.cpp](Note/epoll_demo.cpp)：35 行的 epoll 最小实验，不参与项目构建

## 术语小抄

看不懂缩写的时候，先回这里找。

| 词 | 一句话 |
| --- | --- |
| KV | key-value，一个 key 对应一个 value |
| TTL | 一个 key 还能活多久，到时间就删掉 |
| 淘汰 | 内存满了，挑一些 key 删掉腾地方 |
| 持久化 / WAL | 把写操作先记进磁盘日志；重启后把日志重放一遍，数据就回来了 |
| RESP | Redis 客户端和服务端说话用的协议格式 |
| p99 | 100 个请求按耗时从短到长排，第 99 个的耗时。99% 的请求都比它快 |
| RSS | 进程实际占着的物理内存 |
| pipeline | 客户端不等回复，一口气发多条命令 |
| rehash | 哈希表扩容时把旧桶里的 key 搬到新桶；渐进式就是分几次搬，不一次卡死 |
| group commit | 攒一批写操作，只做一次 fsync；快，但一次意外会多丢一点数据 |
| fsync / fdatasync | 让内核把数据真的写到磁盘上 |
| fd | 文件描述符，一个整数，代表一个打开的文件或连接 |
| ADR | 架构决策记录。一条决定 + 为什么这么选 + 什么情况下要重看 |
| fork / COW | fork 是复制一份进程；COW 是写时复制，两边先共用内存，谁先改谁才复制 |
