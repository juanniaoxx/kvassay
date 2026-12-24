#!/usr/bin/env bash
# kvcore Linux 开发容器入口（macOS 宿主专用）。
#
# 为什么需要它：事件循环是 epoll ET（ARCHITECTURE.md 的 D1），macOS 只有 kqueue，
# net/ 与 server/ 在宿主上编不过、跑不起来。所以逻辑层可以在 macOS 原生写单测，
# 网络层与压测必须在 Linux 容器里跑。设计说明见 doces/DEV_ENV.md。
#
# 用法：
#   ./scripts/linux_dev.sh up                # 启动 colima + 构建镜像 + 创建容器
#   ./scripts/linux_dev.sh shell             # 进容器
#   ./scripts/linux_dev.sh build             # 容器内执行 scripts/build.sh
#   ./scripts/linux_dev.sh test              # 容器内执行 ctest
#   ./scripts/linux_dev.sh run --port 6380   # 容器内启动 kvcore-server
#   ./scripts/linux_dev.sh doctor            # 环境自检
#   ./scripts/linux_dev.sh rebuild           # 改了 Dockerfile 后重建镜像+容器
#   ./scripts/linux_dev.sh down              # 删容器（保留镜像与 colima VM）
#
# 全部可通过环境变量覆盖：KVCORE_IMAGE / KVCORE_CONTAINER / KVCORE_BUILD_VOLUME。
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
IMAGE="${KVCORE_IMAGE:-kvcore-dev:24.04}"
CONTAINER="${KVCORE_CONTAINER:-kvcore-dev}"
BUILD_VOLUME="${KVCORE_BUILD_VOLUME:-kvcore-build}"

die() { echo "错误: $*" >&2; exit 1; }
info() { echo "==> $*"; }

require_cmd() {
  command -v "$1" >/dev/null 2>&1 || die "缺少 $1，先执行: brew install colima docker"
}

# docker CLI 指向哪个 daemon 由 context 决定；colima 启动后会注册 colima context。
ensure_docker() {
  require_cmd docker
  if docker info >/dev/null 2>&1; then
    return 0
  fi
  require_cmd colima
  if ! colima status >/dev/null 2>&1; then
    info "colima 未运行，启动中（首次会下载 VM 镜像，几分钟）..."
    colima start --cpu 4 --memory 8 --disk 40
  fi
  docker context use colima >/dev/null 2>&1 || true
  docker info >/dev/null 2>&1 || die "docker 仍连不上 daemon，执行 ./scripts/linux_dev.sh doctor 看细节"
}

ensure_image() {
  local force="${1:-0}"
  if [ "$force" -eq 0 ] && docker image inspect "$IMAGE" >/dev/null 2>&1; then
    return 0
  fi
  info "构建开发镜像 $IMAGE ..."
  docker build -f "$REPO_ROOT/scripts/linux_dev.Dockerfile" -t "$IMAGE" "$REPO_ROOT/scripts"
}

# 宿主仓库 → 容器 /src。构建产物放进 named volume，避免外置盘的 I/O 拖慢编译。
ensure_container() {
  if docker inspect "$CONTAINER" >/dev/null 2>&1; then
    docker start "$CONTAINER" >/dev/null 2>&1 || true
    return 0
  fi
  info "创建容器 $CONTAINER ..."
  docker run -d --name "$CONTAINER" \
    --cap-add=SYS_PTRACE \
    --ulimit nofile=1048576:1048576 \
    -p 6379-6390:6379-6390 \
    -v "$REPO_ROOT":/src \
    -v "$BUILD_VOLUME":/src/build \
    -w /src \
    "$IMAGE" sleep infinity >/dev/null

  # 外置盘 /Volumes/* 默认不在 colima 的挂载列表里，进来会是空目录。
  if ! docker exec "$CONTAINER" test -f /src/CMakeLists.txt; then
    docker rm -f "$CONTAINER" >/dev/null 2>&1 || true
    die "宿主目录没有挂进容器（/src 为空）。仓库在外置盘时需先配置 colima 挂载，见 doces/DEV_ENV.md 的「外置盘挂载」一节。"
  fi
}

# 有 TTY 才加 -t，否则 docker 会报 "the input device is not a TTY"（CI/脚本调用）。
in_container() {
  if [ -t 0 ] && [ -t 1 ]; then
    docker exec -it "$CONTAINER" bash -lc "$*"
  else
    docker exec -i "$CONTAINER" bash -lc "$*"
  fi
}

cmd_doctor() {
  echo "--- 宿主 ---"
  sw_vers 2>/dev/null | sed 's/^/  /' || true
  echo "  repo: $REPO_ROOT"
  command -v colima >/dev/null && echo "  colima: $(colima version 2>/dev/null | head -1)" || echo "  colima: 未安装"
  command -v docker >/dev/null && echo "  docker: $(docker --version)" || echo "  docker: 未安装"
  colima status 2>&1 | sed 's/^/  /' || true

  echo "--- 容器 ---"
  if ! docker info >/dev/null 2>&1; then
    echo "  daemon: 连不上（先 ./scripts/linux_dev.sh up）"
    return 0
  fi
  docker inspect "$CONTAINER" >/dev/null 2>&1 \
    && echo "  容器: 存在（$(docker inspect -f '{{.State.Status}}' "$CONTAINER")）" \
    || echo "  容器: 不存在"
  docker exec "$CONTAINER" sh -c 'uname -sm; cmake --version | head -1; g++ --version | head -1' 2>/dev/null | sed 's/^/  /' || true
  echo "--- Linux 能力探测 ---"
  docker exec "$CONTAINER" sh -c '
    printf "  epoll: ";      test -f /usr/include/aarch64-linux-gnu/sys/epoll.h && echo yes || echo no
    printf "  accept4: ";    grep -qr "accept4" /usr/include/aarch64-linux-gnu/sys/socket.h && echo yes || echo no
    printf "  /src ok: ";    test -f /src/CMakeLists.txt && echo yes || echo no
    printf "  pagesize: ";   getconf PAGESIZE
  ' 2>/dev/null || true
}

cmd_up() {
  ensure_docker
  ensure_image
  ensure_container
  info "就绪。进容器: ./scripts/linux_dev.sh shell"
  info "冒烟验证: ./scripts/linux_dev.sh build && ./scripts/linux_dev.sh run --port 6380"
}

case "${1:-}" in
  up)     cmd_up ;;
  rebuild) ensure_docker; docker rm -f "$CONTAINER" >/dev/null 2>&1 || true; ensure_image 1; ensure_container
          info "镜像与容器已按 Dockerfile 重建" ;;
  shell)  ensure_docker; ensure_image; ensure_container; in_container 'exec bash' ;;
  build)  ensure_docker; ensure_container; in_container './scripts/build.sh' ;;
  test)   ensure_docker; ensure_container; in_container 'ctest --test-dir build --output-on-failure' ;;
  run)    ensure_docker; ensure_container; shift; in_container "./build/kvcore-server $*" ;;
  doctor) cmd_doctor ;;
  down)   docker rm -f "$CONTAINER" >/dev/null 2>&1 && info "已删除容器 $CONTAINER" || info "容器不存在" ;;
  *)
    sed -n '2,20p' "$0" | sed 's/^# \{0,1\}//'
    exit 1
    ;;
esac
