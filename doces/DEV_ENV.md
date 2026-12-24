# DEV_ENV · 开发环境（macOS 宿主 + Linux 容器）

先说结论：**在 Mac 上只做两件事：改代码、跑纯逻辑单测。所有跟网络、进程、压测有关的，都在 Linux 容器里做。**
这不是绕远路。epoll 是 Linux 才有的（见 `ARCHITECTURE.md` 的 D1），这个项目也明确不做跨平台抽象。

## 0. 现在的状况（2026-11-25 实测）

| 检查项 | 结果 |
| --- | --- |
| colima 虚拟机 | macOS 26.5.2 / arm64 / vz 虚拟化 / virtiofs / 4 CPU / 8 GiB |
| 容器里的系统 | Ubuntu 24.04.4 aarch64；`getconf PAGESIZE` = 4096 |
| `epoll` / `accept4` | 头文件和调用都能用（`doctor` 会打印出来） |
| 外置盘挂载 | `/Volumes/MAC Extern` 挂到了容器的 `/src` |
| `./scripts/linux_dev.sh build` | 全量编译通过（包括 FetchContent 拉 googletest） |
| `./scripts/linux_dev.sh test` | 6 个用例按预期 Skip（还在骨架阶段） |
| `run --port 6380` | 能启动，但没有输出：`Server::start()` 还没注册 accept 回调，进程会停在 `epoll_wait` 等着。按 Ctrl-C 退出（P0 之前的正常状态） |
| 验收工具 | `ss` / `lsof` / `gdb` / `strace` / `pgrep` / `redis-cli` 都有 |

**开始 P0 之前，这张表要全绿。** 哪项不对就先修环境，否则你会把环境的问题错怪到自己的代码上。

## 1. 为什么一定要在 Linux 上跑

| 项目依赖 | Linux | macOS | 影响 |
| --- | --- | --- | --- |
| `epoll`（D1） | ✅ | ❌ 只有 kqueue | `EventLoop` 要整层重写 |
| `accept4(SOCK_NONBLOCK \| SOCK_CLOEXEC)` | ✅ | ❌ 没有 `accept4` | 只能 `accept` 再调两次 `fcntl` |
| `EPOLLRDHUP`（半关闭） | ✅ | ❌ | 判断断连的方式不一样 |
| ET 语义（必须读到 `EAGAIN`） | ✅ | kqueue 的 `EV_CLEAR` 只是有点像 | 面试时讲的东西直接对不上 |
| `fsync` / `fdatasync`（D7） | ✅ | ✅ | 持久化层两边都能跑 |
| `clock_gettime(CLOCK_MONOTONIC)` | ✅ | ✅ | `SteadyClock` 两边都能跑 |

**不要在 macOS 上补一条 kqueue 分支。** 三个理由：

1. 违背 `WHY.md` 里“不做跨平台抽象”的边界，平白多一倍工作量；
2. 面试时你讲的就变成“我做了跨平台”，而不是“我为什么选 ET、边界在哪”，把最值钱的东西丢了；
3. 两套 IO 路径 = 两套 bug、两套压测结果，P4 的数字就没有可比性了。

## 2. 宿主和容器，各干各的

| 层 | 代码 | Mac 上能跑吗 | 说明 |
| --- | --- | --- | --- |
| `base/` | `Status` `Clock` | ✅ | 纯 C++ |
| `storage/` | `Dict` `Expirer` `LruEvictor` | ✅ | 算法都在这，在 Mac 上调最快 |
| `protocol/` | `RespDecoder` | ✅ | 纯 C++，重点看 `string_view` 的生命周期 |
| `persistence/` | `Wal` `SegmentManager` | ✅ | POSIX 文件 API 两边都有 |
| `net/` | `EventLoop` `Acceptor` `Connection` | ❌ | epoll 专用，只能在容器里跑 |
| `server/` | 组装和分发 | ❌ | 依赖 `net/` |
| `tests/bench` + 火焰图 | loadgen | ⚠️ | 容器里能跑功能；`perf` 的情况见第 7 节 |

只想在 Mac 上跑单测的话：

```bash
cmake -S . -B build-mac -DKVCORE_BUILD_TESTS=ON
cmake --build build-mac -j8
ctest --test-dir build-mac --output-on-failure
```

`build-mac/` 没在 `.gitignore` 里，别把它提交了（顺手加一行更好）。

## 3. 一次性安装（已经做过，这里留个复现步骤）

```bash
brew install colima docker        # colima 0.10.3 / lima 2.3.0 / docker CLI 29.10.0
colima start --cpus 4 --memory 8 --disk 40 \
             --mount "$HOME:w" --mount "/Volumes/MAC Extern:w"
```

国内网络要给 Docker 配镜像加速，不然 `docker pull` 会直接超时。写进 `~/.colima/default/colima.yaml`，再 `colima restart`：

```yaml
docker:
  registry-mirrors:
    - https://docker.m.daocloud.io
    - https://docker.1ms.run
    - https://docker.1panel.live
```

第二个 `--mount` 是**仓库放在外置盘时必须加的**，见第 5 节。`colima start` 第一次会下约 1GB 的 Ubuntu 镜像到 `~/Library/Caches/colima/caches`。慢或者超时都是网络问题，重新跑一次就行（支持断点续传）。

## 4. 日常用的命令

```bash
./scripts/linux_dev.sh up                 # 启动 VM + 构建镜像 + 创建容器（多跑几次也没事）
./scripts/linux_dev.sh shell              # 进容器，随便玩
./scripts/linux_dev.sh build              # 在容器里跑 ./scripts/build.sh
./scripts/linux_dev.sh test               # 在容器里跑 ctest
./scripts/linux_dev.sh run --port 6380    # 在容器里启动服务
./scripts/linux_dev.sh doctor             # 环境体检（版本 / 挂载 / 页大小 / epoll）
./scripts/linux_dev.sh down               # 删容器（镜像和 VM 保留）
```

容器里装了：`build-essential`、`cmake`、`git`、`gdb`、`strace`、`libjemalloc-dev`、`redis-tools`、`netcat-openbsd`。

两个故意这么做的设计：

- **`build/` 放在 named volume（`kvcore-build`）里，不在外置盘上。** 编译会产生几千个文件，经由 virtiofs 写到外置盘会慢得让人怀疑人生；放在 VM 磁盘里最快。代价是 Mac 上看不到 `build/` 里的产物，压测数据要从容器里拷出来。
- **6379–6390 端口已经映射到宿主。** P1 之后可以直接在 Mac 上 `redis-cli -p 6380` 连容器里的服务，这就是“redis-cli 能直连”的验证方式。

## 5. 外置盘挂载（最容易踩的坑）

colima 默认只挂 `$HOME`。这个仓库在 `/Volumes/MAC Extern/...` 下，**不配 `--mount` 的话，容器里的 `/src` 是空目录**，cmake 会报找不到 `CMakeLists.txt`。

`linux_dev.sh up` 会自动检查这一情况并直接报错，不会让你对着空目录发呆。

要改挂载范围：编辑 `~/.colima/default/colima.yaml` 的 `mounts:`，然后 `colima stop && colima start`（挂载改了要重启 VM）：

```yaml
mounts:
  - location: ~
    writable: true
  - location: "/Volumes/MAC Extern"
    writable: true
```

路径里有空格没关系，YAML 加引号就行。

## 6. P0 验收清单（**必须在容器里做**）

### 6.1 先记住这个假信号

colima 把 6379–6390 **整段**转发到了宿主（宿主上 `LISTEN` 的是 `ssh` 进程，不是你的服务）。所以：

```bash
nc -z -v 127.0.0.1 6380   # → "succeeded!"，exit=0
nc -z -v 127.0.0.1 6381   # → 也会 "succeeded!"，可容器里根本没有这个服务
```

**在宿主上得到的“端口连上了”都是假的**，它只能说明转发器活着。P0 的验收必须在容器里做。

### 6.2 三步验收（在容器里，按顺序）

```bash
# 1) 进程还在不在
pgrep -a kvcore-server

# 2) 端口在不在（这一步骗不了人）
ss -ltn | grep :6380
# 期望：LISTEN 0 128 0.0.0.0:6380 0.0.0.0:*

# 3) 数据通不通（容器内直连，不经过转发）
printf 'a' | nc -w 1 127.0.0.1 6380
# 期望：输出 a
```

三条都过了，再用宿主的 `redis-cli -p 6380 ping` 验证转发链路。**顺序不能反**：先证明服务活着，再谈网络通不通。

### 6.3 用 strace 对账

```bash
strace -c -p "$(pgrep kvcore-server)"
```

期望：**只有 `accept4` / `read` / `write` / `epoll_wait` / `epoll_ctl`**。出现 `select`、`poll` 说明 IO 模型跑偏了；出现 `futex` 说明你偷偷开了线程（P0–P4 都是单线程）。

客户端 Ctrl-C 之后服务端不能崩，`ls /proc/<pid>/fd | wc -l` 前后要一样（检查 fd 有没有泄漏）。

## 7. 已知的差异和坑

| 坑 | 影响 | 怎么办 |
| --- | --- | --- |
| VM 里页大小是 4KB（实测 `getconf PAGESIZE` = 4096，跟 x86 一样） | 没有 | 宿主的 16KB 页不会进容器。**别信“Apple Silicon 一定 16K”的传言，自己 `getconf` 一下** |
| `perf` 在容器里不太可靠（VM 内核和 `linux-tools` 版本对不上） | P4 火焰图 | 用云主机或 UTM + Ubuntu 真机；或者先只跑 `loadgen` 的数字 |
| 容器里是 `root` | 容器里生成的文件，宿主看属主是 root | 只在容器里编译，不在容器里改源码、提交代码 |
| 外置盘走 virtiofs | 编译和 `git status` 会变慢 | `build/` 已放到 named volume；git 操作回宿主做 |
| 容器跟着 VM 一起停 | `docker: Error response ... not running` | `./scripts/linux_dev.sh up` 会自动 `docker start` |
| 容器时区是 UTC | 日志时间比宿主差 8 小时 | 看日志时自己算一下；不要为此改 `TZ`，省得影响对过期时间测试的理解 |

## 8. 出问题了怎么查

| 症状 | 原因 | 处理 |
| --- | --- | --- |
| 宿主 `nc 127.0.0.1:638x` 永远“连接成功” | 6379–6390 被 colima 整段转发，宿主上是 `ssh` 在 LISTEN | 判据改到容器里做：`pgrep` / `ss -ltn` / 容器内 `nc`，见第 6 节 |
| `Cannot connect to the Docker daemon` | context 没指向 colima | `docker context use colima`，或者 `./scripts/linux_dev.sh doctor` |
| `failed to resolve reference ... i/o timeout` | Docker Hub 被墙 | 按第 3 节配 `registry-mirrors`，然后 `colima restart` |
| `error getting credentials ... docker-credential-desktop` | `~/.docker/config.json` 里残留了 Docker Desktop 的 `credsStore` | 删掉这个字段（colima 不需要凭据助手）：`python3 -c "import json,pathlib;p=pathlib.Path.home()/'.docker/config.json';d=json.load(p.open());d.pop('credsStore',None);json.dump(d,p.open('w'),indent=2)"` |
| `error during image download ... connection timed out` | GitHub Releases 被墙或网络抖 | 重跑 `colima start`；还不行就挂代理再试 |
| `colima start` 卡在 `creating and starting` | 第一次在下镜像 | 正常，等；`du -sh ~/Library/Caches/colima/caches` 看进度 |
| 容器里 `/src` 是空的 | 外置盘没挂进 VM | 看第 5 节，或者运行 `./scripts/linux_dev.sh doctor` |
| `apt-get` 很慢 | 官方源慢 | 镜像里可以换成 `mirrors.tuna.tsinghua.edu.cn`（改 `scripts/linux_dev.Dockerfile` 后 `docker rmi kvcore-dev:24.04` 重建） |
| 磁盘满了 | VM 的 40G 磁盘被镜像和构建产物占满 | `docker system prune -af`；必要时 `colima delete` 重来 |

### 8.1 镜像下载很慢或超时（国内网络常见）

`colima start` 拉的镜像在 GitHub Releases 上，直连经常是 0 字节。colima 的缓存规则是：**文件名 = `sha256(镜像 URL)`**，文件在就跳过下载，而且不校验摘要。所以可以自己下载好放进去：

```bash
URL='https://github.com/abiosoft/colima-core/releases/download/v0.10.4/ubuntu-24.04-minimal-cloudimg-arm64-docker.raw.gz'
H=$(printf '%s' "$URL" | shasum -a 256 | cut -d' ' -f1)
C=~/Library/Caches/colima/caches

# 分 12 段并发下载（单连接会被限速到几十 KB/s，分段能到几 MB/s）
# 下完拼起来，校验 sha512 和 colima 内置的 images.txt 一致
gunzip -c "$C/$H" > "$C/$H.raw"    # qemu-img 存在时，缓存命中要求 .raw
colima start
```

两个坑：

- 单连接被限速时，**分段并发**比换镜像源管用（`gh-proxy.com` 短连接能到 800KB/s）；
- 本机装了 `qemu-img` 时，缓存命中检查的是 `<hash>.raw`（解压后的那个），不是 `<hash>`，所以必须解压一份。

## 9. 和 ROADMAP 的对应

| 阶段 | 在宿主上做 | 在容器里做 |
| --- | --- | --- |
| P0 回一个字节 | — | ✅ 全部 |
| P1 协议 + 单表 | Dict / Decoder 单测 | epoll 联调、`redis-cli` 验证 |
| P2 过期淘汰 | **Expirer / LruEvictor 单测（假时钟）** | `INFO`、观察 RSS |
| P3 WAL 恢复 | WAL 记录格式单测 | `kill -9` 演练、`truncate` 截断恢复 |
| P4 压测 | — | `loadgen`；火焰图看第 7 节 |

**一句话记住：写算法在宿主，跑网络在容器。** 两边用同一个源码目录，不用来回 `git push`。
