// epoll 最小实验：不属于 kvcore 项目代码，不参与 CMake。
// 用 35 行把“登记 → 睡觉 → 被叫醒 → 自己读数据”跑一遍。
//
// 编译运行（Linux；在 kvcore 项目根目录执行）：
//   g++ -std=c++20 -o /tmp/epoll_demo doces/Note/epoll_demo.cpp && /tmp/epoll_demo
//
// 预期输出：
//   登记完成：关注 fd=4
//   第1次 wait：返回 0  （0 = 超时，没人来，不是错误）
//   往管子写了 1 字节
//   第2次 wait：返回 1，被叫醒的是 fd=4（events=0x1，0x1 就是 EPOLLIN）
//   把数据读出来：1 字节，内容是 'A'
#include <sys/epoll.h>
#include <unistd.h>

#include <cstdio>

int main() {
  // ① 建表：epoll_create1 返回这张"登记表"的编号（一个 fd）。
  //    EPOLL_CLOEXEC 的意思是：fork+exec 时别把这个 fd 漏给子进程。
  const int efd = ::epoll_create1(EPOLL_CLOEXEC);

  // 造一根管子：pipe(p) 之后 p[0] 只能读、p[1] 只能写。
  // 用它代替 socket，是为了让这个例子跟网络完全无关。
  int p[2];
  if (::pipe(p) != 0) {
    return 1;
  }

  // ② 登记：告诉内核"p[0] 一旦可读，就把我弄醒"。
  //    ev.data.fd 是"到时候告诉我这是哪个 fd"，等价于在你自己的小本本上记一笔。
  epoll_event ev{};
  ev.events = EPOLLIN;  // 我关心的是"可读"
  ev.data.fd = p[0];
  if (::epoll_ctl(efd, EPOLL_CTL_ADD, p[0], &ev) != 0) {
    return 1;
  }
  std::printf("登记完成：关注 fd=%d\n", p[0]);

  // ③ 睡觉：timeout=1000 毫秒。此时进程 CPU 为 0，内核在替我们盯着。
  epoll_event out[4]{};  // 内核把"谁有事"写进这个数组
  int n = ::epoll_wait(efd, out, 4, 1000);
  std::printf("第1次 wait：返回 %d  （0 = 超时，没人来，不是错误）\n", n);

  // 制造一个"事件"：往管子写 1 字节。
  const char msg = 'A';
  (void)!::write(p[1], &msg, 1);
  std::printf("往管子写了 1 字节\n");

  // ④ 被叫醒：返回值是"有几个 fd 就绪"，out[0] 就是第一个就绪的 fd。
  n = ::epoll_wait(efd, out, 4, 1000);
  std::printf("第2次 wait：返回 %d，被叫醒的是 fd=%d（events=0x%x，0x1 就是 EPOLLIN）\n",
              n, out[0].data.fd, static_cast<unsigned>(out[0].events));

  // ⑤ 关键：epoll 只负责"叫你"，不负责"帮你搬数据"。数据要你自己 read。
  char buf[8]{};
  const ssize_t r = ::read(p[0], buf, sizeof(buf));
  std::printf("把数据读出来：%zd 字节，内容是 '%c'\n", r, buf[0]);
  return 0;
}
