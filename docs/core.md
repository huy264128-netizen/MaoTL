# 基础工具

[返回文档首页](README.md) · [源码](../include/MaoTL/core/)

## object_pool

头文件为 `MaoTL/core/object_pool.hpp`。

`object_pool<T, IndexType = std::size_t>` 使用一块 vector 保存对象，使用一个空闲索引表管理可复用槽位。

| API | 含义 |
| --- | --- |
| `allocate(T object)` | 移动对象到新槽位或空闲槽位，返回索引 |
| `deallocate(index)` | 将索引加入空闲列表 |
| `operator[](index)` | 获取实际对象的可变或只读引用 |
| `index_type` | 索引类型别名 |

新槽位追加的分配为均摊 O(1)，回收与复用使用空闲表，槽位访问 O(1)，另计对象操作与内存分配成本。

槽位可能因底层 vector 扩容而移动，索引在其他对象分配时保持位置语义。调用方需要保证索引有效且没有重复回收，池中槽位数量必须能由 IndexType 表示。被回收的槽位仍拥有已构造的 T，其资源在复用槽位或销毁池时处理。引用、指针和已回收索引的生命周期由调用方管理。

```cpp
#include <MaoTL/core/object_pool.hpp>
#include <cassert>
#include <string>

int main() {
    maotl::object_pool<std::string> pool;
    auto id = pool.allocate("old");
    assert(pool[id] == "old");
    pool.deallocate(id);
    auto reused = pool.allocate("new");
    assert(reused == id && pool[reused] == "new");
}
```

## 元素搬运

头文件为 `MaoTL/core/element_operations.hpp`。这些函数在已构造的数组内操作，对平凡可拷贝类型使用 memmove 或 memcpy，其他类型使用移动或复制赋值。

| API | 含义 |
| --- | --- |
| `shift_elements_right(arr, from, count, dist)` | 将 `[from, from+count)` 右移 dist 个槽位 |
| `shift_elements_left(arr, from, count, dist)` | 同一区间左移 dist 个槽位，要求 dist ≤ from |
| `move_elements(dst, src, count)` | 转移 count 个对象到目标区间 |
| `copy_elements(dst, src, count)` | 复制 count 个对象到目标区间 |

两种移位支持源与目的重叠，源和目的区间均须处在已构造的数组内。move/copy 要求区间互不重叠，且所有目标对象已构造。count 为零时直接返回。调用方根据需要覆盖移动后腾出的槽位。

## lowbit

头文件为 `MaoTL/core/lowbit.hpp`。`maotl::lowbit(x)` 返回无符号整数最低置位的权值，0 返回 0。支持 constexpr。

## 类型选择 usetype_if

头文件为 `MaoTL/core/usetype_if.hpp`。

`maotl::usetype_if<T1, T2, use_t1>` 是类型选择别名，使用 C++26 静态反射拼接类型。条件为 true 时选择 T1，否则选择 T2。

```cpp
#include <MaoTL/core/lowbit.hpp>
#include <MaoTL/core/usetype_if.hpp>
#include <type_traits>

int main() {
    static_assert(maotl::lowbit(12u) == 4u);
    static_assert(maotl::lowbit(0u) == 0u);
    static_assert(std::is_same_v<maotl::usetype_if<int, double, true>, int>);
    static_assert(std::is_same_v<maotl::usetype_if<int, double, false>, double>);
}
```
