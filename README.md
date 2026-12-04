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

命名空间：`maotl::fenwick`，全部函数与容器方法均支持 `constexpr`。

#### 底层原地算法（`MaoTL/seq_container/fenwick_tree/func.hpp`）

基于 `std::span<T, N>` 原地操作。`encode` / `decode` 对小尺寸静态 `span` 使用 `template for` 编译期展开，对大尺寸或动态 `span` 自动分块处理（可通过宏 `MAOTL_FENWICK_MAX_UNROLL_SIZE` 与 `MAOTL_FENWICK_ENCODE_BLOCK_SIZE` 调整，默认 `128` / `32`）；`lower_bound` / `upper_bound` 对静态 `span` 同样进行编译期展开。

- `encode(data)` / `decode(data)`：原地构建 / 还原树状数组
- `add(data, value, position)`：单点加
- `query(data, position)`：查询闭区间前缀和 `[0, position]`
- `get(data, position)`：获取单点原始值
- `set(data, value, position)`：单点赋值
- `lower_bound(data, value)`：树上倍增二分，返回前缀和 `>= value` 的最小下标（要求元素非负；不存在时返回 `data.size()`）
- `upper_bound(data, value)`：树上倍增二分，返回前缀和 `> value` 的最小下标（要求元素非负；不存在时返回 `data.size()`）
- `next_node(x)` / `last_node(x)`：0-indexed 节点跳转工具

#### 定长容器（`MaoTL/seq_container/fenwick_tree/fenwick_tree.hpp`）

- `maotl::fenwick::fenwick_tree<T, N>`：继承自 `std::array<T, N>` 的定长树状数组容器，支持默认零初始化或从 `std::span<const T, N>` 构造并自动建树，封装了 `get`、`set`、`query`、`add`、`lower_bound`、`upper_bound` 成员函数。

```cpp
#include "MaoTL/seq_container/fenwick_tree/fenwick_tree.hpp"
#include <array>
#include <cassert>
#include <span>

int main() {
  // 1. 使用定长容器 fenwick_tree<T, N>
  std::array<int, 5> raw{1, 2, 3, 4, 5};
  maotl::fenwick::fenwick_tree<int, 5> ft{std::span<const int, 5>{raw}};

  assert(ft.query(3) == 10);       // 1 + 2 + 3 + 4
  assert(ft.lower_bound(6) == 2);  // 前缀和 [1, 3, 6, 10, 15] 中首个 >= 6 的下标
  assert(ft.upper_bound(6) == 3);  // 首个 > 6 的下标

  ft.add(10, 2);                   // raw[2] += 10
  assert(ft.get(2) == 13);
  ft.set(0, 0);                    // raw[0] = 0

  // 2. 也可直接对任意 std::span 原地操作（encode / decode）
  std::span<int, 5> sp{raw};
  maotl::fenwick::encode(sp);
  maotl::fenwick::decode(sp);
}
```

基准测试见 `benchmarks/fenwick_bench.cpp`。

### 3. `core`：基础位运算工具

头文件：`MaoTL/core/lowbit.hpp`

- `maotl::lowbit(x)`：返回无符号整数最低位 `1` 对应的值（`constexpr`）。


### 4. `maotl::list` 动态序列

头文件为 `MaoTL/seq_container/list.hpp`。

`maotl::list<T>` 是我们已知最快的动态序列。

实现细节见[技术报告](docs/Fenix_BPlus_Tree_Technical_Report.md)。

## 这个项目是怎么来的&&为什么叫这个名字
我是一个VibeCoding爱好者,但是我其实不大看得懂也没有多少精力看AI代码,一方面是AI代码很长,我只能粗略Review, 另一方面是我懒得看.但是VibeCoding 有一个巨大的缺陷,就是要钱,我Token烧完等限额的时间想要找点事情做. 然后你以为我接下来会说"于是就有了这个项目吗?" 不,是有了另一个项目的想法,但是需要奇奇怪怪的数据结构,我想,既然我都做出来这些数据结构了,不如单独拆分一份出来作为独立的模板库,于是就有了这个项目.

至于为什么叫这个名字,我一向在起名方面有些困难,我想模仿国内的一些二次元爱好者用喜欢的角色给自己的软件起名,但我想不出最喜欢的角色是哪个. 我想了想今年看的两部动画,一个是MAO,一个是药屋少女的呢喃,主角都叫mao,然后这个库就叫这个了.
