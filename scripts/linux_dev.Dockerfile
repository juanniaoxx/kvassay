# kvcore 开发镜像：只提供"能编译、能跑、能调"的最小工具链。
# 由 scripts/linux_dev.sh 构建，不参与生产构建。
FROM ubuntu:24.04

ENV DEBIAN_FRONTEND=noninteractive

# build-essential/cmake/git : 构建
# libjemalloc-dev          : D10 的内存分配器，缺失时 CMake 会自动降级
# pkg-config               : CMake 用 pkg_check_modules 找 jemalloc
# strace/gdb                : P0 的 syscall 对账与崩溃栈
# iproute2 (ss) / lsof      : 判断"到底有没有进程在监听"——宿主侧的 nc 会被端口转发骗
# redis-tools              : P1 起用 redis-cli 直连验证协议
# netcat-openbsd           : P0 的 nc 回显验证
RUN apt-get update && apt-get install -y --no-install-recommends \
        build-essential \
        ca-certificates \
        cmake \
        git \
        gdb \
        iproute2 \
        libjemalloc-dev \
        lsof \
        netcat-openbsd \
        pkg-config \
        redis-tools \
        strace \
    && rm -rf /var/lib/apt/lists/*

# 构建产物由 linux_dev.sh 挂在 /src/build（named volume），
# 避免外置盘的 I/O 拖慢编译、也避免污染宿主的 build/。
WORKDIR /src
