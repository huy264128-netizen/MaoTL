# Fenwick 树状数组

[返回文档首页](README.md) · [自由函数源码](../include/MaoTL/seq_container/fenwick_tree/func.hpp)

`maotl::fenwick` 在零基连续数组中保存树状数组，提供单点更新、前缀和、单点读取及按前缀和查找。支持固定长度和动态长度的 `std::span`。

## 固定长度容器

头文件为 `MaoTL/seq_container/fenwick_tree/fenwick_tree.hpp`。

`fenwick_tree<T, N>` 继承 `std::array<T, N>`。默认构造清零，也可传入 `std::span<const T, N>`，从原始元素构建树状数组。继承的数组接口直接访问 Fenwick 编码后的存储，按原始下标读写元素应使用 `get`、`set`。

```cpp
#include <MaoTL/seq_container/fenwick_tree/fenwick_tree.hpp>
#include <cassert>
#include <span>

int main() {
    int raw[] = {1, 2, 3, 4};
    maotl::fenwick::fenwick_tree<int, 4> tree{std::span{raw}};
    tree.add(2, 1);              // 逻辑数据为 {1, 4, 3, 4}
    assert(tree.get(1) == 4);
    assert(tree.query(2) == 8);
    assert(tree.lower_bound(5) == 1);
    assert(tree.upper_bound(5) == 2);
}
```

## 直接使用 span

包含 `MaoTL/seq_container/fenwick_tree/func.hpp`。用 `encode(data)` 原地转换为 Fenwick 布局，之后使用查询和更新接口。用 `decode(data)` 还原原始数组，保留编码期间的修改。

```cpp
#include <MaoTL/seq_container/fenwick_tree/func.hpp>
#include <cassert>
#include <span>

int main() {
    int raw[] = {2, 1, 4, 3};
    std::span data{raw};
    maotl::fenwick::encode(data);
    maotl::fenwick::add(data, 5, 2);
    auto [i, prefix] = maotl::fenwick::lower_bound_with_prefix(data, 7);
    assert(i == 2 && prefix == 3);
    maotl::fenwick::decode(data);
    assert(raw[2] == 9);
}
```

## API

自由函数位于 `maotl::fenwick` 命名空间。

| 容器接口 | 自由函数 | 行为 | 复杂度 |
| --- | --- | --- | --- |
| 构造 | `encode(data)` | 根据原始元素原地建树 | O(N) |
| — | `decode(data)` | 原地恢复逻辑元素 | O(N) |
| `add(value, i)` | `add(data, value, i)` | 给位置 i 增加 value | O(log N) |
| `set(value, i)` | `set(data, value, i)` | 赋值 | O(log N) |
| `get(i)` | `get(data, i)` | 读取原始元素 | O(log N) |
| `query(i)` | `query(data, i)` | 闭区间 `[0, i]` 的和 | O(log N) |
| `lower_bound(value)` | `lower_bound(data, value)` | 前缀和首次 ≥ value 的下标 | O(log N) |
| `upper_bound(value)` | `upper_bound(data, value)` | 前缀和首次 > value 的下标 | O(log N) |
| — | `lower_bound_with_prefix(data, value)` / `upper_bound_with_prefix(data, value)` | 返回 `{index, prefix_sum}` | O(log N) |

按前缀和查找要求逻辑元素非负，使前缀和单调。找不到匹配时返回 `data.size()`，带前缀和的结果中 `prefix_sum` 为整个序列的和。找到时 `prefix_sum` 为匹配位置之前元素的和。空序列查找返回 0。

单点操作要求 `i < data.size()`。元素类型需要支持所用加减及比较运算，调用方应保证相应数值范围可以容纳计算结果。无符号类型运算遵循 C++ 的模运算，查找仍要求前缀和单调。

带前缀和的查找可显式指定 `CheckBounds = false`。对于固定长度且长度为二的幂的数组，该选项跳过总和边界判断，调用方应确保结果下标严格小于长度，例如 [list](list.md) 内部的节点路由。

## 实现

零基节点的向上更新和向前查询规则为

```cpp
next_node(x) = x | (x + 1);
last_node(x) = (x & (x + 1)) - 1;
```

这两个自由函数接受无符号整数；`last_node(0)` 得到该类型最大值，作为查询结束时的哨兵。

查找采用二进制提升，同时更新下标与累积前缀值。固定长度且为二的幂时可以编译期展开，减少步骤中的边界判断。固定短数组的编解码也使用展开语句，动态或较长数组采用分块处理，具体生成指令取决于编译器。

| 编译宏 | 默认值 | 用途 |
| --- | --- | --- |
| `MAOTL_FENWICK_MAX_UNROLL_SIZE` | 128 | 固定长度编解码的最大展开规模 |
| `MAOTL_FENWICK_ENCODE_BLOCK_SIZE` | 32 | 大数组编解码的分块大小 |

两个值都必须为二的幂，分块大小不能超过展开上限。配置应在使用相关模板的各编译单元之间保持一致。
