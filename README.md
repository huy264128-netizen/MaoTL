# MaoTL
## 这是什么
基本上是一个我个人做着玩的基本上是模板库的东西,计划以C++26为主要支持目标,同时接口设计基本上以兼容STL为方向,当然起名风格不会对齐,大致包含的内容是一些STL没有实现但是实际应用比较有价值的算法/数据结构,还有一些其他的奇奇怪怪小功能,还有一些我自己一拍脑门想出来的一些有意思的主意,总之大约什么都有的样子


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

### 3. `core`：基础位运算工具

头文件：`MaoTL/core/lowbit.hpp`

- `maotl::lowbit(x)`：返回无符号整数最低位 `1` 对应的值（`constexpr`）。


### 4. `maotl::list` 动态序列

头文件为 `MaoTL/seq_container/list.hpp`。

`maotl::list<T>` 是我们已知最快的动态序列。

实现细节见[技术报告](docs/Fenix_BPlus_Tree_Technical_Report.md)。

### 5. 排序算法

两个函数都接受可写的 `std::span`，支持 `constexpr` 和自定义比较器，默认升序，并保留等价元素的原有顺序。

- `maotl::insertion_sort(data)` 定义于 `MaoTL/algorithm/insert_sort.hpp`，使用原地插入排序，适合短序列或基本有序的数据。
- `maotl::stable_sort(data)` 定义于 `MaoTL/algorithm/stable_sort.hpp`，先做分块插入排序，再用辅助缓冲区逐轮归并，适合较大的序列。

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

## 这个项目是怎么来的&&为什么叫这个名字

我是一个VibeCoding爱好者,但是我其实不大看得懂也没有多少精力看AI代码,一方面是AI代码很长,我只能粗略Review, 另一方面是我懒得看.但是VibeCoding 有一个巨大的缺陷,就是要钱,我Token烧完等限额的时间想要找点事情做. 然后你以为我接下来会说"于是就有了这个项目吗?" 不,是有了另一个项目的想法,但是需要奇奇怪怪的数据结构,我想,既然我都做出来这些数据结构了,不如单独拆分一份出来作为独立的模板库,于是就有了这个项目.当然这个项目依旧使用了大量的vibeCoding,不过显而易见的是这个项目的代码更短更可读,一方面也很节约token,另一方面也提高了我人为review的可能性

至于为什么叫这个名字,我一向在起名方面有些困难,我想模仿国内的一些二次元爱好者用喜欢的角色给自己的软件起名,但我想不出最喜欢的角色是哪个. 我想了想今年看的很开心的两个动画主角名字都带Mao,有兴趣的可以猜猜看
