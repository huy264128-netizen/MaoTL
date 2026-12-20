# 排序与查找

[返回文档首页](README.md)

该模块围绕固定或动态长度的 `std::span` 提供原地稳定排序和返回下标的查找函数。接口支持 `constexpr`，具体常量求值仍取决于元素类型和比较器。

## 排序

| 接口 | 头文件 | 时间复杂度 |
| --- | --- | --- |
| `maotl::insertion_sort(data, compare = {})` | `MaoTL/algorithm/insert_sort.hpp` | 最坏 O(N²)，已排序时 O(N) |
| `maotl::stable_sort(data, compare = {})` | `MaoTL/algorithm/stable_sort.hpp` | O(N log N)，固定初始块大小 |
| `maotl::stable_sort<UseCmov>(data, compare = {})` | 同上 | 同上 |

排序操作接受可写 span，返回 void。比较器默认 `std::less<>`，要满足严格弱序。等价元素保持输入中的相对顺序。插入排序要求相应的移动构造和移动赋值；归并排序还会使用辅助缓冲区。固定长度超过初始块大小时使用局部 `std::array<T, N>`，要求元素可默认构造，动态长度则使用 `std::vector<T>`。

```cpp
#include <MaoTL/algorithm/insert_sort.hpp>
#include <MaoTL/algorithm/stable_sort.hpp>
#include <cassert>
#include <functional>
#include <span>
#include <vector>

int main() {
    int small[] = {3, 1, 2};
    maotl::insertion_sort(std::span{small});
    assert(small[0] == 1);

    std::vector<int> values{4, 1, 4, 2};
    maotl::stable_sort(std::span{values}, std::greater<>{});
    assert((values == std::vector{4, 4, 2, 1}));
}
```

稳定排序先进行分块插入排序，再在两个缓冲区之间逐轮归并。`UseCmov` 默认是 `true`，采用便于编译器生成条件移动的下标选择；`false` 采用普通分支。两种模式都支持有序段整段搬运。

| 编译宏 | 默认值 | 含义 |
| --- | --- | --- |
| `STABLE_SORT_MINIUM_BLOCK_SIZE` | 16 | 初始有序块大小，要求为二的幂 |
| `MAOTL_STABLE_SORT_MERGE_UNROLL_SIZE` | 16 | 归并内循环展开宽度，0 表示逐项检查 |

使用相关模板的编译单元应采用一致的宏配置。

## 二分提升查找

头文件为 `MaoTL/algorithm/bound.hpp`。

| 接口 | 默认升序下的返回值 |
| --- | --- |
| `maotl::lower_bound(data, value, compare = {})` | 首个 ≥ value 的下标 |
| `maotl::upper_bound(data, value, compare = {})` | 首个 > value 的下标 |

两者返回 `std::size_t`，找不到时返回 `data.size()`，空区间返回 0。输入需要按照比较器排序，或至少满足本次搜索的分区要求。自定义比较器允许降序查找。动态长度与固定长度都采用二进制提升，每步尝试设置答案的一个二进制位，复杂度为 O(log N)。

```cpp
#include <MaoTL/algorithm/bound.hpp>
#include <cassert>
#include <span>

int main() {
    const int data[] = {1, 3, 3, 5};
    assert(maotl::lower_bound(std::span{data}, 3) == 1);
    assert(maotl::upper_bound(std::span{data}, 3) == 3);
    assert(maotl::lower_bound(std::span{data}, 9) == 4);
}
```

源码见 [algorithm/](../include/MaoTL/algorithm/)，性能测量见[标准库对照报告](../benchmarks/STL_COMPARISON.md)。
