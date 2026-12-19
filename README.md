# MaoTL

MaoTL 是一个面向 C++26 的模板库，公开接口位于 `maotl` 命名空间。

- `maotl::list` 和 `maotl::index_list` 提供支持按下标访问和区间插删的分块序列。
- `maotl::fenwick::fenwick_tree` 提供树状数组。已有 `std::span` 时，可直接使用 `maotl::fenwick` 下的 `encode`、`decode`、`add` 和 `query` 等函数。
- `maotl::insertion_sort` 和 `maotl::stable_sort` 对 `std::span` 原地排序。`maotl::lower_bound` 和 `maotl::upper_bound` 返回查找结果的下标。
- `maotl::packer` 和 `maotl::unpacker` 负责二进制打包和解包。`maotl::packable` 用于自定义打包格式。
- `maotl::cmd_channel` 在一个发送线程和一个接收线程之间批量交接命令。发送端使用 `addto_buffer()` 和 `send_buffer()`，也可用 `make_cmd_struct()` 向公开的 `sender_buffer` 添加记录。接收端调用 `recieve_all()`。
- `maotl::class_wrapper` 提供基于反射的类包装，`maotl::thread_lock_wrapper` 为包装后的方法调用加锁。

- [原子位容器](docs/atomic-bitset.md)提供固定、动态长度位图和原子查找占位。
- [网络模块](docs/network.md)提供线程局部 Block 内存池、按块收发、自动封包和零拷贝拆包。

## 一些项目内的约定

命名空间一概使用`::maotl`

## 环境要求与构建

- **编译器**：需支持 C++26 静态反射（`std::meta`）与 `template for`（CMake 已为 GCC 配置 `-freflection`，为 Clang 配置 `-freflection-latest -fexpansion-statements`）
- **构建工具**：CMake >= 3.25

```bash
cmake -B build
cmake --build build
./build/MaoTL_test
```

在其他 CMake 项目中接入时，链接 `MaoTL::MaoTL` 即可。

## 已实现的功能与使用方式

### 1. `serde`：基于 C++26 静态反射的二进制序列化 / 反序列化

头文件：`MaoTL/serde/packer.hpp`、`MaoTL/serde/unpacker.hpp`

- **支持类型**：基本类型、枚举（`enum` / `enum class`）、`std::string`、`std::vector`（不支持 `std::vector<bool>`）、`std::span`（仅支持打包，解包时使用 `std::vector`）、任意嵌套结构体/类（包含私有成员，通过静态反射自动递归处理）。
- **自定义序列化**：若类型满足 `maotl::packable` 概念（提供 `pack()` 和 `static unpack(std::span<const std::byte>, std::size_t)`），将优先调用自定义实现。
- **限制**：编译期禁止包含任何指针类型。

```cpp
#include "MaoTL/serde/packer.hpp"
#include "MaoTL/serde/unpacker.hpp"
#include <cassert>
#include <string>
#include <vector>

struct Record {
  int id;
  std::string name;
  std::vector<double> scores;
  bool operator==(const Record &) const = default;
};

int main() {
  Record in{42, "mao", {98.5, 100.0}};

  // 序列化为 std::vector<std::byte>
  auto bytes = maotl::packer(in);

  // 反序列化，返回 {对象, 新的读取偏移量}
  auto [out, next_pos] = maotl::unpacker<Record>(bytes);
  assert(next_pos == bytes.size());
  assert(out == in);
}
```

连续打包多个对象时，可将返回的 `next_pos` 作为 `start` 参数依次传入 `maotl::unpacker<T>(bytes, start)`。

- 字符串、`vector` 和 `span` 使用 8 字节 `uint64_t` 长度前缀。
- `packer` 在长度超过 `uint64_t` 表示范围，或输出超过字节容器容量时抛出 `std::length_error`。
- `unpacker` 在起始偏移越界、输入截断或自定义解包返回的偏移超出 `[start, bytes.size()]` 时抛出 `std::out_of_range`。解包结果超过容器容量时抛出 `std::length_error`。零字节对象可从输入末尾解包。
- 自定义 `unpack` 负责检查自身的读操作。零字节编码的元素数量无法由剩余输入字节数约束，处理不可信输入时可由调用方施加资源限制。

### 2. `fenwick`：0-indexed 树状数组（Fenwick Tree）

`maotl::fenwick` 支持单点更新、前缀和查询和按前缀和查找，接口均支持 `constexpr`。

包含 `MaoTL/seq_container/fenwick_tree/fenwick_tree.hpp` 后，可用 `maotl::fenwick::fenwick_tree<int, 4> tree{};` 创建全零的树，或用 `maotl::fenwick::fenwick_tree<int, 4> tree{std::span<const int, 4>{raw}};` 从含四个元素的数组 `raw` 建树。

已有可写的 `std::span` 时，可包含 `MaoTL/seq_container/fenwick_tree/func.hpp`，先调用 `maotl::fenwick::encode(data)` 原地建树，再用下表的自由函数操作。用完后调用 `maotl::fenwick::decode(data)` 原地还原成逐项存储的数组，保留期间的更新。表中自由函数均在 `maotl::fenwick` 下。

| 容器方法 | 自由函数 | 用途 |
| --- | --- | --- |
| `tree.add(value, i)` | `add(data, value, i)` | 给下标 `i` 的元素加上 `value` |
| `tree.set(value, i)` | `set(data, value, i)` | 将下标 `i` 的元素设为 `value` |
| `tree.get(i)` | `get(data, i)` | 读取下标 `i` 的元素值 |
| `tree.query(i)` | `query(data, i)` | 求闭区间 `[0, i]` 的和 |
| `tree.lower_bound(value)` | `lower_bound(data, value)` | 找到前缀和首次 `>= value` 的下标 |
| `tree.upper_bound(value)` | `upper_bound(data, value)` | 找到前缀和首次 `> value` 的下标 |

两种查找均要求元素非负，找不到时返回序列长度。`lower_bound_with_prefix(data, value)` 和 `upper_bound_with_prefix(data, value)` 还会返回匹配下标之前的元素之和，可用 `auto [index, prefix_sum] = maotl::fenwick::lower_bound_with_prefix(data, value);` 读取结果。找不到时，`prefix_sum` 是整个序列的和。

处理树状数组节点时，`next_node(i)` 返回向上更新时的下一个节点，`last_node(i)` 返回向前累加时的下一个节点。两者的下标类型为无符号整数。

基准测试见 `benchmarks/fenwick_bench.cpp`。

### 3. `maotl::list` 动态序列

头文件为 `MaoTL/seq_container/list.hpp`。

`maotl::list<T>` 是支持按下标访问和中间插删的分块动态序列。

实现细节见[技术报告](docs/Fenix_BPlus_Tree_Technical_Report.md)。

### 4. 排序算法

两个函数都接受可写的 `std::span`，支持 `constexpr` 和自定义比较器，默认升序，并保留等价元素的原有顺序。

- `maotl::insertion_sort(data)` 定义于 `MaoTL/algorithm/insert_sort.hpp`，使用原地插入排序，适合短序列或基本有序的数据。
- `maotl::stable_sort(data)` 定义于 `MaoTL/algorithm/stable_sort.hpp`，先做分块插入排序，再用辅助缓冲区逐轮归并，适合较大的序列。

`maotl::stable_sort<false>(data)` 在逐元素归并时使用普通分支。省略模板参数或显式传入 `true` 时，使用便于编译器生成条件移动指令的实现。两种模式都支持整段搬运快路径。

`MAOTL_STABLE_SORT_MERGE_UNROLL_SIZE` 控制归并内循环的分块展开宽度，默认值为 `16`，设为 `0` 可关闭分块展开。

将数组或 `std::vector` 包成 `std::span` 后传入。两个函数都返回 `void`，排序结果写回原序列。第二个参数可省略，也可以传入比较器，比较器返回 `true` 表示第一个元素应排在第二个之前。

```cpp
#include "MaoTL/algorithm/insert_sort.hpp"
#include "MaoTL/algorithm/stable_sort.hpp"
#include <functional>
#include <span>
#include <vector>

int main() {
  int small[]{3, 1, 2};
  maotl::insertion_sort(std::span{small});              // 1, 2, 3

  std::vector<int> values{4, 1, 4, 2};
  maotl::stable_sort(std::span{values}, std::greater<>{}); // 4, 4, 2, 1
}
```

### 5. 二分查找

`MaoTL/algorithm/bound.hpp` 提供 `maotl::lower_bound(data, value)` 和 `maotl::upper_bound(data, value)`。两者接受固定或动态长度的 `std::span`，用二进制提升返回从 0 开始的下标，找不到时返回 `data.size()`。

默认按升序查找，分别返回首个大于等于 `value` 和首个严格大于 `value` 的元素下标。也可以传入第三个参数指定比较器，区间应按同一比较器排序。

### 6. `cmd_channel` 单对单批次命令通道

`maotl::cmd_channel` 用于在同一进程内把命令从一个发送线程交给一个接收线程。它用 C++26 静态反射从指定命名空间生成命令分发表。命令类型提供 `execcmd(...)`，接收线程可以通过 `recieve_all(args...)` 为这一轮执行传入本地上下文。同一个通道在各翻译单元中应看到同一组完整的命令类型定义。[头文件](include/MaoTL/cmd_channel/cmd_channel.hpp)

- 发送端用 `addto_buffer(cmd)` 暂存命令，再用 `send_buffer()` 整批发布。也可以用静态 `make_cmd_struct(cmd)` 构造持有命令的记录，直接放入公开的 `sender_buffer`。
- 接收端调用 `recieve_all(args...)`，按发布顺序取批次并在锁外逐条执行，队列为空时返回。命令抛异常时，异常传给调用方，本条命令被释放，下次调用会从下一条继续。
- `sender_buffer` 由发送端独自访问。两端结束对通道的调用后再销毁通道。

```cpp
#include "MaoTL/cmd_channel/cmd_channel.hpp"
#include <cassert>
#include <thread>

namespace commands {
  struct Add {
    int value;
    void execcmd(int &total) { total += value; }
  };
}

int main() {
  using Channel = maotl::cmd_channel<^^commands, int &>;
  Channel channel;
  channel.addto_buffer(commands::Add{2});
  channel.sender_buffer.push_back(Channel::make_cmd_struct(commands::Add{3}));
  channel.send_buffer();

  int total = 0;
  std::jthread receiver([&] { channel.recieve_all(total); });
  receiver.join();
  assert(total == 5);
}
```

## 这个项目是怎么来的&&为什么叫这个名字

我是一个VibeCoding爱好者,但是我其实不大看得懂也没有多少精力看AI代码,一方面是AI代码很长,我只能粗略Review, 另一方面是我懒得看.但是VibeCoding 有一个巨大的缺陷,就是要钱,我Token烧完等限额的时间想要找点事情做. 然后你以为我接下来会说"于是就有了这个项目吗?" 不,是有了另一个项目的想法,但是需要奇奇怪怪的数据结构,我想,既然我都做出来这些数据结构了,不如单独拆分一份出来作为独立的模板库,于是就有了这个项目.当然这个项目依旧使用了大量的vibeCoding,不过显而易见的是这个项目的代码更短更可读,一方面也很节约token,另一方面也提高了我人为review的可能性

至于为什么叫这个名字,我一向在起名方面有些困难,我想模仿国内的一些二次元爱好者用喜欢的角色给自己的软件起名,但我想不出最喜欢的角色是哪个. 我想了想今年看的很开心的两个动画主角名字都带Mao,有兴趣的可以猜猜看
