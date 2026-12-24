# 做完 P0 之后，能学到什么

按老办法，拿到一个项目应该先装环境。现在有 AI，把项目丢给它说一句“帮我装一下环境”，就可以玩会儿手机了。所以这一步跳过。

## 1. 从读 `main` 开始

不管怎样，先想办法把项目跑起来：

```bash
# 终端 A：启动服务器
./scripts/linux_dev.sh run --host 0.0.0.0 --port 6380

# 终端 B：进容器
docker exec -it kvcore-dev bash
```

跑起来之后，大概率是一脸懵：不知道程序在干什么、算不算跑对了。读 P0 的指导，第一步就是读 `event_loop.cpp`，但它一上来就让你读文件，有点突然。这时候可以先看看程序现在卡在哪——用 gdb 跟一下调用栈：

```bash
gdb -p $(pgrep kvcore-server) -batch -ex "bt"
```

这条命令在做什么：

- 临时连到 `kvcore-server` 这个进程，打印当前线程的调用栈，然后自动退出。
- `-p` 是 attach 到指定的 PID。
- `$(pgrep kvcore-server)` 会先执行 `pgrep kvcore-server`，把查到的 PID 填到命令里。
- `-batch` 是批处理模式，执行完命令就退出，不进入交互界面。
- `-ex "bt"` 就是执行 `bt`（backtrace，回溯调用栈）。

执行之后能看到类似这样的东西：

```bash
root@3e6bd9f8fc82:/src# gdb -p $(pgrep kvcore-server) -batch -ex "bt"
[Thread debugging using libthread_db enabled]
Using host libthread_db library "/lib/aarch64-linux-gnu/libthread_db.so.1".
0x0000fe6bae5ebe20 in epoll_pwait () from /lib/aarch64-linux-gnu/libc.so.6
#0  0x0000fe6bae5ebe20 in epoll_pwait () from /lib/aarch64-linux-gnu/libc.so.6
#1  0x0000ca081e3e2910 in kvcore::net::EventLoop::poll_once (this=this@entry=0xfffff1266da8, timeout_ms=timeout_ms@entry=-1) at /src/src/core/net/event_loop.cpp:82
#2  0x0000ca081e3e2b64 in kvcore::net::EventLoop::run (this=this@entry=0xfffff1266da8) at /src/src/core/net/event_loop.cpp:62
#3  0x0000ca081e3e1ed4 in kvcore::Server::run (this=this@entry=0xfffff1266d30) at /src/src/server/server.cpp:30
#4  0x0000ca081e3e1754 in main (argc=5, argv=<optimized out>) at /src/src/server/main.cpp:46
[Inferior 1 (process 6428) detached]
```

![gdb 里的调用栈](images/P0-1.svg)

可以看到，进程停在 `epoll_pwait()`。顺着调用栈往上一看，它在 `event_loop.cpp` 里：

```cpp
const int n = ::epoll_wait(epoll_fd_, events, kMaxEvents, static_cast<int>(timeout_ms));
```

这就和 P0 说的“先读 `event_loop.cpp`”对上了。顺手查了一下，`epoll_wait()` 是 Linux 下 epoll 的核心系统调用。那 epoll 又是什么？

### epoll 是什么

参考：[深入理解 epoll 模型（特别详细）](https://zhuanlan.zhihu.com/p/427512269)

**一句话：epoll 是 Linux 内核提供的一种 I/O 多路复用机制。** 一个线程要同时等很多个连接，它替你盯着；哪个有数据了，就叫醒你。

在 epoll 之前，大家用 `select` 和 `poll`，主要问题有三个：

1. **并发上限低**。`select` 用一个位图（BitMap）存 fd，受 `FD_SETSIZE` 限制（一般是 1024），上万连接就不行了。
2. **每次都把整张表过一遍**，复杂度 O(N)。连接多的时候，大部分 fd 都没事，白看。
3. **反复拷贝**。每次调用 `select` 都要把整个 fd 集合从用户态拷到内核态，返回时再拷回来，开销很大。

epoll 的做法是把“哪些 fd 要盯”和“哪些已经就绪”分开管：

- 用 `epoll_ctl` 注册一次关注的 fd，不用每次调用都传一遍；
- 内核只把已经就绪的那几个 fd 交回来，不用把所有 fd 都扫一遍；
- 能盯的 fd 数量只受系统 `nofile` 限制，不受 1024 的限制。

> 注意：网上有些文章说 epoll 靠 `mmap` 共享内核和用户空间的内存，这不准确（现代实现不是这样）。你就记“内核维护就绪列表，返回时只交出就绪的 fd”就行。

epoll 的三个系统调用：

1. **`epoll_create1()`**：建一张“登记表”，返回这个表对应的 fd。
2. **`epoll_ctl()`**：往表里加、改、删一个 fd。
3. **`epoll_wait()`**：睡觉，等事件；有 fd 就绪或者超时就返回。

### 两种触发方式

- **LT（Level Triggered，水平触发）**：默认模式。只要 fd 上还有没读完的数据，`epoll_wait` 就会一直通知你。写起来简单，不容易漏。
- **ET（Edge Triggered，边缘触发）**：只在状态变化的那一下通知一次。用 ET 必须配非阻塞 IO，而且**一次要把数据读到 `EAGAIN`**，否则剩下的数据可能永远不再通知你。

一句话：**epoll 是“事件驱动”的，不是“轮询”的。** 你把 fd 交给它，然后去睡；有事件它再叫你。

![select 和 epoll 的流程对比](images/P0-2-Select.svg)
![epoll 的流程](images/P0-3-epoll.svg)

### 自己跑一个最小例子

`Note/epoll_demo.cpp` 里有一个 35 行的实验：往一根 `pipe` 里写一个字节，看 `epoll_wait` 怎么被叫醒。

```bash
g++ -std=c++20 -o /tmp/epoll_demo doces/Note/epoll_demo.cpp && /tmp/epoll_demo
```

它会走五步：

1. `epoll_create1` 建登记表；
2. `epoll_ctl` 把管子的读端登记进去；
3. 第一次 `epoll_wait`，等 1 秒，没人来，返回 0（超时不是错误）；
4. 往管子的写端写 `'A'`；
5. 第二次 `epoll_wait` 被叫醒，告诉你 fd 可读；它只负责叫醒你，数据要自己 `read` 出来。

跑一遍，比看十遍文字管用。
