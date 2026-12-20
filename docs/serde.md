# serde 二进制序列化

[返回文档首页](README.md)

serde 使用 C++26 静态反射将对象打包成字节序列，并按相同类型从字节序列重建对象。

## 基本接口

头文件为 `MaoTL/serde/packer.hpp` 和 `MaoTL/serde/unpacker.hpp`。

```cpp
template <typename T>
std::vector<std::byte> packer(const T& obj);

template <typename T>
std::pair<std::remove_cvref_t<T>, std::size_t>
unpacker(std::span<const std::byte> rawdata, std::size_t start = 0);
```

`unpacker` 返回解包对象和新的读取偏移量。多个对象可以依次打包到同一缓冲区，再使用上一条记录返回的偏移量读取下一条。

```cpp
#include <MaoTL/serde/packer.hpp>
#include <MaoTL/serde/unpacker.hpp>
#include <cassert>
#include <string>
#include <vector>

struct Record {
    int id;
    std::string name;
    std::vector<double> scores;
    bool operator==(const Record&) const = default;
};

int main() {
    Record in{42, "mao", {98.5, 100.0}};
    auto bytes = maotl::packer(in);
    bytes.append_range(maotl::packer(7));

    auto [out, next] = maotl::unpacker<Record>(bytes);
    auto [tail, end] = maotl::unpacker<int>(bytes, next);
    assert(out == in && tail == 7 && end == bytes.size());
}
```

## 支持类型与编码

| 类型 | 格式 |
| --- | --- |
| 基本类型和枚举 | `sizeof(T)` 个原生对象表示的字节 |
| `std::string` | 8 字节 `uint64_t` 字节数，随后为字符字节 |
| `std::vector<T>` | 8 字节 `uint64_t` 元素数，随后逐项编码 |
| `std::span<T, N>` | 与相同元素的 vector 编码一致，支持打包 |
| 满足 `packable` 的类型 | 类型自行定义格式 |
| 可递归访问的结构体或类 | 按反射取得的非静态成员顺序逐项打包 |

vector 和 span 的基本类型、枚举元素使用连续字节复制。结构体自动分支可以访问私有成员，解包要求能默认构造目标并赋值相应成员。类的基类子对象和静态成员并未加入自动编码序列，如需保存这些数据可使用自定义格式。

直接遇到指针、成员指针或 `nullptr_t` 类型时，自动打包与解包会触发静态断言。`std::vector<bool>` 也受到静态断言限制。span 是非拥有视图，解包目标使用拥有数据的 `std::vector<T>`。

编码使用原生端序、类型宽度和浮点对象表示，适合同一数据约定下的往返。读取方需要知道数据对应的类型及成员顺序。跨平台传输或格式演进时，应由应用定义自己的编码与版本约定。

## 自定义格式

`MaoTL/serde/packconcepts.hpp` 定义 `maotl::packable`。类型需要提供以下两个接口，其返回类型必须匹配概念。

- `std::vector<std::byte> pack() const`
- `static std::pair<T, std::size_t> unpack(std::span<const std::byte>, std::size_t start)`

```cpp
#include <MaoTL/serde/packer.hpp>
#include <MaoTL/serde/unpacker.hpp>
#include <cassert>

struct Score {
    int value;

    std::vector<std::byte> pack() const {
        return maotl::packer(value);
    }

    static std::pair<Score, std::size_t>
    unpack(std::span<const std::byte> data, std::size_t start) {
        auto [value, next] = maotl::unpacker<int>(data, start);
        return {Score{value}, next};
    }
};

int main() {
    static_assert(maotl::packable<Score>);
    auto bytes = maotl::packer(Score{100});
    auto [score, next] = maotl::unpacker<Score>(bytes);
    assert(score.value == 100 && next == bytes.size());
}
```

## 边界与错误

- 长度超过 `uint64_t` 表示范围或输出容器容量时抛出 `std::length_error`。
- 解包会检查起始偏移、固定长度数据的剩余字节数，以及自定义解包返回的偏移是否处在 `[start, rawdata.size()]` 内。违规时抛出 `std::out_of_range`。
- 解包结果超过容器容量时抛出 `std::length_error`。
- 空容器仍保存长度前缀。零字节编码的对象可以从输入末尾读取。
- 自定义解包负责内部读取检查。调用方须保证原生对象表示有效，并按使用场景限制输入规模，尤其是零字节元素的声明数量以及递归深度。

源码见 [serde/](../include/MaoTL/serde/)。示例和边界测试位于 [tests/serde.cpp](../tests/serde.cpp)。
