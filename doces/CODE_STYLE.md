# CODE_STYLE · C++20 代码写法约定

这一页写的是这个项目里代码怎么命名、怎么注释、格式怎么排。写代码时对着查就行。

## 0. 基线

- **语言**：C++20（`-std=c++20`，不开编译器扩展）。
- **参考**：C++ Core Guidelines 的写法，排版沿用 Google Style 的习惯。
- **有一处故意和 Google 不同**：函数名用 `snake_case`，不用 `CamelCase`。标准库也是 snake_case，这样不会在“业务代码的手感”和“标准库的手感”之间来回切。
- **不主动用**：RTTI（`dynamic_cast` / `typeid`）、拿异常当控制流、裸 `new/delete`。

## 1. 命名

| 什么 | 规则 | 例子 |
| --- | --- | --- |
| 类型 / 类 / struct / enum | 大驼峰 | `EventLoop` `RespDecoder` `WalOptions` |
| 函数 / 方法 | 小写加下划线 | `write_remaining()` `active_expire_cycle()` |
| 局部变量 / 参数 | 小写加下划线 | `pending_bytes` `read_pos` |
| 成员变量 | 小写加下划线，末尾多一个 `_` | `epoll_fd_` `input_` `migrate_index_` |
| 常量 / constexpr | `k` + 大驼峰 | `kMaxBulkLen` `kRehashStep` |
| 枚举值 | `k` + 大驼峰 | `StatusCode::kNotFound` `Verb::kGet` |
| 宏 | 全大写下划线 | `KVCORE_HAVE_JEMALLOC` |
| 命名空间 | 全小写 | `kvcore::persistence` |
| 文件名 | 小写加下划线 | `output_buffer.cpp` `test_decoder.cpp` |

缩写当成一个词：`fd`、`id`、`crc` 全小写。写 `listen_fd_`，不要写 `listenFD_`。

## 2. 注释

- **public 接口**：用 `/** ... */` 加 `@brief`，需要时写 `@param` `@return` `@note`。`include/kvcore/` 下面每个声明都要有。
- **函数内部**：用 `//` 只写“为什么这么做”，不写“这行在干什么”。
- **禁止**：`// i++` 这种复述。`// TODO` 必须带阶段号，比如 `// [TODO: 需在实现阶段补充] P3 段尾截断分支`。

```cpp
/// @brief 追加写缓冲；内核发送队列满时，剩下的字节留在这里。
/// @note 只能在 EventLoop 线程调用，非线程安全。
class OutputBuffer {
 public:
  /// @return EAGAIN 也返回 kOk，只有真错误才返回错误码。
  Status flush(int fd);

  // 用下标而不是 erase(0, n)：避免每次写回都 memmove 整个缓冲区。
  std::size_t write_pos_ = 0;
};
```

## 3. 格式（clang-format）

根目录的 `.clang-format` 基于 Google 风格，改了几项，理由如下：

| 配置项 | 值 | 为什么 |
| --- | --- | --- |
| `ColumnLimit` | 100 | 终端分屏放得下，又不至于老折行 |
| `IndentWidth` | 4 | 4 个空格比 2 个空格容易数清嵌套 |
| `AccessModifierOffset` | -4 | `public:` 和 `class` 对齐 |
| `PointerAlignment` | Left | `int* p`，和类型绑在一起，符合 C++ 习惯 |
| `IncludeBlocks` | Regroup | 让 clang-format 强制分组排序，不靠人手工排 |
| `SortIncludes` | CaseSensitive | 大小写敏感排序，结果稳定 |
| `AllowShortFunctionsOnASingleLine` | Empty | 只允许空函数写一行，不把 `if (x) return;` 挤成一行 |
| `NamespaceIndentation` | None | 命名空间里的内容不缩进，少占右边空间 |
| `SeparateDefinitionBlocks` | Always | 函数之间强制空一行 |

推荐：编辑保存时跑一下 `clang-format -i`；CI 用 `clang-format --dry-run --Werror` 拦下不合规的提交。

## 4. 静态检查（clang-tidy）

打开 `bugprone-*`、`modernize-*`、`performance-*`、`readability-*`，另外显式关掉三条会制造噪音的规则：

- `modernize-use-trailing-return-type`：和 snake_case 的风格冲突；
- `readability-magic-numbers`：协议里到处是 `2`、`3`、`1000`，关掉更实际；
- `bugprone-easily-swappable-parameters`：`int fd, int flags` 这种签名本来就没法避免。

命名规则用 `readability-identifier-naming.*` 写死在配置里（`ClassCase: CamelCase`、`FunctionCase: lower_case`、`MemberSuffix: '_'`），这样规范不只是文档里的一句话。头文件过滤：`HeaderFilterRegex: '^(include|src|tests)/.*'`。

## 5. 头文件顺序

五个块，块之间空一行，块内按字典序排：

```cpp
#include "kvcore/net/buffer.hpp"   // 1. 对应的头文件

#include <sys/epoll.h>             // 2. C 系统头
#include <unistd.h>

#include <cstddef>                 // 3. C++ 标准库
#include <string_view>

#include <gtest/gtest.h>           // 4. 第三方库

#include "kvcore/base/status.hpp"  // 5. 本项目的其他头文件
```

为什么这么排：对应头文件放第一个，一编译就能发现它有没有自包含；系统头和标准库放前面，避免第三方宏污染本项目的符号。

## 6. 坏代码 vs 好代码

**坏**（命名不对、按值拷贝、注释在复述、头文件顺序乱、该写的注释没写）：

```cpp
#include <string>
#include "buffer.hpp"

class outbuf {
public:
  int write(std::string data);  // 返回 -1 表示失败
private:
  std::string buf;
  int fd;
};
```

**好**（同一条链上的规则都做到了）：

```cpp
#include "kvcore/net/buffer.hpp"  // 对应头文件

#include <cstddef>
#include <string_view>

namespace kvcore::net {

/// 非阻塞写缓冲：EAGAIN 时保留剩余字节，等 EPOLLOUT 续写。
class OutputBuffer {
 public:
  void append(std::string_view bytes);
  /// @return EAGAIN 也算成功；只有真错误才返回错误码。
  Status flush(int fd);

  [[nodiscard]] std::size_t write_remaining() const noexcept;

 private:
  std::string buf_;
  std::size_t write_pos_ = 0;  // 用下标而非 erase，避免每次写回都 memmove
};

}  // namespace kvcore::net
```

改了哪些地方：`outbuf` → `OutputBuffer`；`std::string` 按值传 → `std::string_view`；`int` 返回值 → `Status`；`fd` 成员 → 改成参数传进来；多余的注释删掉，只留“为什么用下标”；头文件顺序和命名空间注释补齐。

## 7. 这个项目特有的约定

1. **fd 必须交给 RAII 管**：`listen_fd_`、`active_fd_` 在析构里关闭。进程退出前不能漏 fd（P0 的验收项）。
2. **`string_view` 不要存成成员**：它只在函数调用期间有效。不能存进 `Entry`，也不能跨两次 `read` 用，缓冲区一扩容它就悬空了。
3. **错误走返回值**：构造函数没法返回 `Status`，就用 `static Status create(..., std::unique_ptr<T>*)` 这种工厂函数。
4. **热路径上不要做这些**：`std::string` 拼接、`std::endl`、同步日志、`std::function` 捕获大对象这类隐式分配。
5. **单线程的假设要写出来**：`// EventLoop thread only`。P5 分支改成多线程后，这些注释就是检查点。
6. **整数**：网络和文件格式一律用定宽类型（`std::uint32_t`），字节序转换集中在 `persistence/` 一处。

## 8. 提交前检查清单

- [ ] `clang-format --dry-run --Werror` 通过
- [ ] `clang-tidy` 没有新增告警
- [ ] `ctest` 全绿（有 skip 的用例必须写明原因）
- [ ] 新增的 public 声明有 Doxygen 注释
- [ ] 新增的 `[TODO]` 带了阶段号
