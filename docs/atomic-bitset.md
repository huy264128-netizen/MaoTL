# 原子位容器

[返回项目首页](../README.md)

MaoTL 提供固定长度的 `atomic_bitset<N>` 和动态长度的 `atomic_dynamic_bitset`。两者使用 64 位原子整数压缩存储，每个存储字容纳 64 个布尔值，支持多线程共享位标记。

## 固定长度 `atomic_bitset<N>`

头文件为 [MaoTL/seq_container/atomic_bitset.hpp](../include/MaoTL/seq_container/atomic_bitset.hpp)。

模板参数 `N` 指定位数，允许为零。默认构造时所有位为零，也可以用整数或字符串构造。下标 0 对应最低位，字符串从最高位到最低位排列。

```cpp
#include <MaoTL/seq_container/atomic_bitset.hpp>
#include <cassert>

int main() {
    maotl::atomic_bitset<8> bits(5); // 00000101
    bits.set(7);
    bits[1] = true;
    assert(bits.count() == 4);
    assert(bits.to_string() == "10000111");

    auto shifted = bits >> 1;
    assert(shifted.to_ulong() == 67);
    bits &= maotl::atomic_bitset<8>("00001111");
    assert(bits.to_ullong() == 7);
}
```

### API

| 接口 | 行为 |
| --- | --- |
| `atomic_bitset()` | 创建全零位集 |
| `atomic_bitset(unsigned long long value)` | 使用整数的低位初始化 |
| `atomic_bitset(text, ...)` | 从字符串、字符串视图或字符数组初始化，支持自定义零和一的字符表示 |
| `size()` | 返回固定长度 N |
| `operator[](pos)` | 以代理引用读写位，const 对象返回 bool 值 |
| `test(pos)` | 带边界检查的读取 |
| `set(pos, value = true)` / `reset(pos)` / `flip(pos)` | 设置、清零或翻转单个位 |
| `set()` / `reset()` / `flip()` | 对所有有效位执行相应操作 |
| `count()` / `any()` / `none()` / `all()` | 统计置位数量或检查位状态 |
| `&` / `\|` / `^` / `~` / `&=` / `\|=` / `^=` | 位运算 |
| `<<` / `>>` / `<<=` / `>>=` | 逻辑移位，空出的位补零 |
| `==` / `!=` | 比较位集 |
| `to_string()` | 转换为字符串，可指定字符类型及零、一字符 |
| `to_ulong()` / `to_ullong()` | 转换为无符号整数，超出可表示范围时抛出 `std::overflow_error` |
| 流运算符 `<<` / `>>` | 以文本形式输出或读取位集 |

字符串构造时，指定的字符串位置超出范围会抛出 `std::out_of_range`，遇到无效字符会抛出 `std::invalid_argument`。移位数量大于或等于 N 时，结果为全零。

## 动态长度 `atomic_dynamic_bitset`

头文件为 [MaoTL/seq_container/atomic_dynamic_bitset.hpp](../include/MaoTL/seq_container/atomic_dynamic_bitset.hpp)。

动态容器的序列接口采用与 `std::vector<bool>` 一致的使用方式。默认构造为空序列，可指定初始长度、填充值、迭代器范围或初始化列表。包含正向和反向随机访问迭代器。

```cpp
#include <MaoTL/seq_container/atomic_dynamic_bitset.hpp>
#include <algorithm>
#include <cassert>

int main() {
    maotl::atomic_dynamic_bitset bits(64, false);
    bits.reserve(256);
    bits[0] = true;
    bits.push_back(true);
    bits.resize(128, false);
    assert(bits.size() == 128);
    assert(bits.count() == 2);

    bits.insert(bits.cbegin() + 1, true);
    bits.erase(bits.cbegin());
    std::ranges::sort(bits);
    assert(bits.count() == 2 && bits.back());
}
```

### API

| 接口 | 行为 |
| --- | --- |
| `atomic_dynamic_bitset()` | 创建空序列 |
| `atomic_dynamic_bitset(count, value = false)` | 创建指定长度并填充 |
| `atomic_dynamic_bitset(first, last)` / 初始化列表 | 从布尔值序列构造 |
| `size()` / `empty()` / `capacity()` / `max_size()` | 查询长度和容量，单位均为位 |
| `operator[]` / `at(pos)` / `front()` / `back()` | 访问元素，`at` 检查边界 |
| `begin()` / `end()` / `cbegin()` / `cend()` | 正向随机访问迭代器 |
| `rbegin()` / `rend()` / `crbegin()` / `crend()` | 反向迭代器 |
| `reserve(count)` / `shrink_to_fit()` | 管理存储容量 |
| `resize(count, value = false)` | 修改长度，新增位使用填充值，缩短时丢弃尾部位 |
| `push_back(value)` / `emplace_back(args...)` / `pop_back()` | 修改尾部 |
| `insert(position, ...)` / `emplace(position, args...)` | 在迭代器指定位置插入位 |
| `erase(position)` / `erase(first, last)` | 删除单个位或半开区间，返回后继位置 |
| `assign(...)` / `clear()` / `swap(other)` | 替换、清空或交换序列 |
| `==` / `<=>` | 相等比较和字典序比较 |
| `test` / `set` / `reset` / `flip` / `count` / `any` / `none` / `all` | 与固定长度位集相同的位操作和查询 |

容量按 64 位存储字分配，因此 `reserve(n)` 后实际容量可能大于 n。超出 `max_size()` 的容量请求会抛出 `std::length_error`。

## 原子操作与代理引用

两种容器均提供以下搜索和原子读改写接口。搜索返回下标，其余操作返回修改前的位值。

| 接口 | 行为 |
| --- | --- |
| `find_first_zero(start = 0)` | 查找首个零位，返回下标 |
| `find_first_one(start = 0)` | 查找首个置位，返回下标 |
| `try_acquire(start = 0)` | 查找零位并通过 CAS 将其置为 1，返回成功占用的下标 |
| `test_and_set(pos, value = true)` | 写入 value 并返回旧值 |
| `test_and_reset(pos)` | 清零并返回旧值 |
| `test_and_flip(pos)` | 翻转并返回旧值 |
| `bits[pos].exchange(value)` | 通过代理引用写入并返回旧值 |
| `bits[pos].test_and_flip()` | 通过代理引用翻转并返回旧值 |

`test()` 和带下标的成员修改操作检查边界，越界时抛出 `std::out_of_range`。`operator[]` 要求下标有效，Debug 构建使用断言检查。对于非 const 对象，元素访问返回代理引用，`auto ref = bits[pos]` 仍引用该位，`bool value = bits[pos]` 才是读取时的布尔值。

三个搜索接口都按 64 位存储字扫描 `[start, size())`。没有匹配项或 `start >= size()` 时返回 `size()`。调用方可以在失败后从 0 重试以实现回绕。用完后通过 `reset(pos)` 释放占用位。

并发调用 `try_acquire` 时，同一位在释放前只会被成功占用一次。跨字扫描期间其他线程可能释放已扫描的位，因此返回 `size()` 时仍可能有空位。

## 并发使用约定

- 在长度、底层存储和对象生命周期稳定时，同一位或不同位的读取、赋值、`test_and_set` 和 `test_and_flip` 均可并发执行。同一个 64 位存储字中，不同位的原子读改写会保留其他位的更新。
- 原子操作使用默认的 `std::memory_order_seq_cst`。当前接口没有自定义内存序参数，是否无锁由平台的 `std::atomic<std::uint64_t>` 实现决定。
- 整容器的 `count()`、比较、复制、移位和批量写入按存储字分别进行。跨字读取可能观察到不同时间的状态，整组修改可以与其他位操作交错。需要一致快照或整体更新时，调用方应同步相关访问。
- 动态容器的 `reserve`、`resize`、`insert`、`erase`、`push_back`、`pop_back`、`clear`、`shrink_to_fit`、赋值和交换等结构操作需要外部同步。结构修改后重新取得迭代器和代理引用。
- 通过多个操作组成的逻辑仍需要相应同步。例如先 `test(pos)` 再 `set(pos)` 会留下竞争窗口，竞争同一个标记时应使用 `test_and_set(pos)`。

下面的程序预先分配位集，再让多个线程更新同一个存储字里的不同位，并通过一次原子读改写竞争同一个标记。

```cpp
#include <MaoTL/seq_container/atomic_dynamic_bitset.hpp>
#include <atomic>
#include <cassert>
#include <thread>
#include <vector>

int main() {
    maotl::atomic_dynamic_bitset bits(64);
    std::atomic<int> winners{0};
    {
        std::vector<std::jthread> workers;
        for (std::size_t i = 0; i < 8; ++i) {
            workers.emplace_back([&, i] {
                bits.set(i + 1);
                if (!bits.test_and_set(0))
                    ++winners;
            });
        }
    }
    assert(bits.count() == 9);
    assert(winners.load() == 1);
}
```

## 复杂度和接口范围

单个位操作为 O(1)，统计、整组位运算和移位为 O(⌈N/64⌉)。字符串转换为 O(N)。动态容器尾部追加具有摊销 O(1) 复杂度，中间插入和删除需要移动其后的位，复杂度与受影响的位数成正比。

当前实现覆盖 `std::bitset` 和 `std::vector<bool>` 的常用运行时接口。两个容器暂未提供 `std::hash` 特化，动态容器使用内部默认分配器，尚未提供自定义 allocator 与 C++23 的范围修改接口。
