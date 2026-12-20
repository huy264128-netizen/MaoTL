# 动态反射

[返回文档首页](README.md) · [公开接口源码](../include/MaoTL/dynamic_reflection/reflectable.hpp)

`maotl::reflectable<T>` 持有一个 `T`，并将成员绑定到包装对象。普通字段可用 `obj.field` 访问，方法和可调用字段可用 `obj.member(args...)` 调用。运行时也可以按类名、成员名和签名查找入口。

## 接入

C++ 项目使用支持静态反射的 C++26 编译器，包含 `<MaoTL/dynamic_reflection/reflectable.hpp>`，并链接 `MaoTL`。C 调用方包含 `<MaoTL/dynamic_reflection/reflectable.h>` 并链接同一个库。

## 注册、枚举和查询类

实例化包装对象或使用 `Wrapper::reflection_info` 会触发该特化的注册。默认名称来自编译器反射给出的类型名。第二个模板参数可指定一个供调用方使用的名称，`Wrapper::class_name` 返回实际注册名。不同特化使用同一个名称时触发 `assert`。定义 `NDEBUG` 后，冲突名称会从列表中排除，按该名称查询返回空指针。

### C++ 用法

下面的程序用自定义名称注册 `Counter`，再通过反射调用 `read()`。

```cpp
#include <MaoTL/dynamic_reflection/reflectable.hpp>
#include <iostream>

struct Counter {
    int value = 0;
    int read() const { return value; }
};

int main() {
    using CounterView = maotl::reflectable<Counter, "app.counter">;
    CounterView counter;
    counter.value = 42;

    for (auto name : maotl::get_reflectable_names())
        std::cout << name << '\n';

    const auto *info = maotl::get_reflectable_info("app.counter");
    if (!info)
        return 1;

    for (const auto *entry : info->find("read")) {
        if (auto read = entry->target<int(const Counter &)>())
            return read(counter.wrapped_object()) == 42 ? 0 : 1;
    }
    return 1;
}
```

| API | 返回值 |
| --- | --- |
| `maotl::get_reflectable_names()` | 按名称排序的快照，类型为 `std::vector<std::string_view>`。字符串由注册表持有。 |
| `maotl::get_reflectable_info(name)` | 对应的 `const dynamic_reflection_info*`。没有可查询的名称时返回 `nullptr`。 |
| `maotl::find_reflectable(name)` | `get_reflectable_info(name)` 的兼容入口。 |

### C 用法

C 端通过不透明指针使用 C++ 端注册好的类型。先用 `maotl_get_reflectable_names(NULL, 0)` 获取数量，再提供数组接收名称。该函数始终返回调用当时的总数，最多写入 `capacity` 项。若返回值超过容量，可以扩大数组后重试。名称按字典顺序写入，字符串由注册表持有。

```c
#include <MaoTL/dynamic_reflection/reflectable.h>
#include <stdio.h>

void print_reflectables(void) {
    const char *names[16];
    size_t total = maotl_get_reflectable_names(names, 16);
    size_t written = total < 16 ? total : 16;

    for (size_t i = 0; i < written; ++i) {
        if (maotl_get_reflectable_info(names[i]))
            puts(names[i]);
    }
}
```

`maotl_get_reflectable_info(name)` 在名称为空指针、未注册或有冲突时返回 `NULL`。`maotl_find_reflectable(name)` 是兼容入口。每次枚举和查询单独同步，若期间有新注册或重名冲突，两次调用可能看到不同结果。

## 查找成员和字段

反射表公开 `non_static_methods`、`static_methods`、`non_static_fields` 和 `static_fields`。同名成员可以通过 `info->find(name)` 一次取出，再用 `entry->target<Signature>()` 匹配签名。找不到名称时返回空范围，签名不匹配时返回空指针。

| 成员 | 对应入口签名示例 |
| --- | --- |
| `int Counter::read() const` | `int(const Counter &)` |
| `static int twice(int)` | `int(int)` |
| `int Counter::value` | `int &(Counter &)` |
| `static Fp callback` | `Fp &()` |

字段入口返回实际字段的引用。函数指针字段可以通过 `accessor() = replacement` 修改。实例字段需要传入接收对象。重载方法通过反射表按签名调用。

## 替换与恢复方法

C++ 可调用 `info->replace_method<Signature>(name, replacement)` 和 `info->restore_method<Signature>(name)`，用签名区分重载。C 接口按方法名匹配，要求名称唯一。

| C API | 行为 |
| --- | --- |
| `maotl_get_method_slot(name, info)` | 返回当前函数指针的存储地址，可转换为 `Fp *`。 |
| `maotl_replace_method(name, info, replacement)` | 安装新实现。 |
| `maotl_replace_method_with_previous(name, info, replacement, previous)` | 安装前将当前实现写入调用方提供的 `Fp` 变量。 |
| `maotl_restore_method(name, info)` | 一次恢复到最初实现。已是原实现时返回 `false`。 |

安装和恢复会影响同一底层类型的所有包装实例和已经缓存的反射入口。通过 `wrapped_object()` 直接调用原对象的方法时，仍会执行原方法。传给 C 接口的 `void *` 必须来自签名及调用约定匹配的函数指针，平台需支持这两种指针的往返转换。

替换函数要转调上一层时，应调用 `with_previous` 写入的函数指针。直接调用当前槽位会再次进入当前替换函数。每一层使用独立的变量，并让变量和函数在所有使用它们的调用结束前保持有效。并发读取槽位或前序指针时，C++ 使用 `std::atomic_ref`，槽位写入通过替换和恢复接口完成。

## 可选包装

`MaoTL/dynamic_reflection/optional_reflectable.hpp` 提供类型别名
`maotl::optional_reflectable<T, Name, allow_dynamic_reflect>`。条件为 true 时选取 `reflectable<T, Name>`，条件为 false 时选取原类型 T。适合由编译期配置决定是否启用动态反射。

## 实现结构

| 文件 | 职责 |
| --- | --- |
| [reflectable.hpp](../include/MaoTL/dynamic_reflection/reflectable.hpp) | 包装对象、成员绑定与类注册入口 |
| [reflection_info.hpp](../include/MaoTL/dynamic_reflection/reflection_info.hpp) | 单个成员的反射记录、类级反射表、名称索引 |
| [detail/generator.hpp](../include/MaoTL/dynamic_reflection/detail/generator.hpp) | 编译期筛选成员，生成包装成员和四种反射表 |
| [detail/dispatch.hpp](../include/MaoTL/dynamic_reflection/detail/dispatch.hpp) | 生成类型化访问函数、方法分发槽位及调用代理 |
| [reflectable.h](../include/MaoTL/dynamic_reflection/reflectable.h) | C 语言接口声明 |
| [dynamic_reflection.cpp](../src/dynamic_reflection.cpp) | 运行时注册表与 C 接口实现 |

`dynamic_reflection_entry` 描述单个方法或字段。公开的 `name` 保存成员名，`type` 保存访问入口指针的 RTTI 类型，`target<Signature>()` 根据签名返回函数指针。方法记录还保存用于替换、恢复及查询当前实现槽位的内部入口。`dynamic_reflection_info` 保存整个类的成员表与同名分组索引。

包装对象持有底层 T，`wrapped_object()` 返回该对象的引用。复制与移动构造会重新绑定新对象的成员。复制与移动赋值更新已绑定的底层对象。字段引用、方法代理及其目标对象需遵循普通 C++ 生命周期规则。

运行时测试见 [tests/dynamic_reflection.cpp](../tests/dynamic_reflection.cpp)。
