# 构建、接入与测试

[返回文档首页](README.md)

## 环境要求

- 支持 C++26 静态反射（`std::meta`）和展开语句（`template for`）的编译器及标准库。
- CMake 3.25 及以上，并满足当前 CMake 对 `cxx_std_26` 的支持要求。
- 当前开发和示例验证环境采用 GCC 16.2.1。

项目的 [CMakeLists.txt](../CMakeLists.txt) 为 GCC 启用 `-freflection`，为 Clang 启用 `-freflection-latest` 和 `-fexpansion-statements`。编译器及标准库仍需实际支持所用反射特性。

CMake 通过 `FetchContent` 下载 standalone Asio 1.38.2，并配置线程依赖。首次配置需要访问下载地址。已有 Asio 源码时，可使用 `-DFETCHCONTENT_SOURCE_DIR_ASIO=/path/to/asio` 指定本地源码目录，该目录应包含 `include/asio.hpp`。

## 构建与运行

从仓库根目录执行以下命令。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
./build/MaoTL_test
```

功能测试使用 `assert` 验证结果，Debug 构建保留这些检查。执行成功时末尾输出 `All tests passed!`。

## 接入其他 CMake 项目

将 MaoTL 放在项目的子目录中，然后链接其别名目标。目标会传递头文件目录、C++26 标准设置、反射编译选项及 standalone Asio 的头文件、编译定义和线程依赖。

```cmake
add_subdirectory(MaoTL)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE MaoTL::MaoTL)
```

对于只使用头文件模块的临时程序，可以在 MaoTL 根目录直接编译。

```bash
g++ -std=c++26 -freflection -Iinclude /tmp/example.cpp -o /tmp/example
/tmp/example
```

使用动态反射注册表或 C 接口时需要链接构建出的 MaoTL 库。例如使用默认静态库构建时，可以把 `build/libMaoTL.a` 加到编译命令中。

## 目录结构

| 路径 | 内容 |
| --- | --- |
| `include/MaoTL/` | 公开头文件和模板实现 |
| `src/` | 动态反射注册表、C 接口等编译单元 |
| `tests/` | 按模块独立编译的功能测试，由 `main.cpp` 汇总运行 |
| `benchmarks/` | 独立基准程序、测试结果与性能分析 |
| `docs/` | 项目使用文档 |

接口通常使用从零开始的下标。序列区间采用半开区间 `[first, last)`，Fenwick 查询 `query(i)` 求闭区间 `[0, i]` 的前缀和。调用方需要满足每个模块的参数与生命周期约束。

修改现有模块后，运行完整 `MaoTL_test`。涉及算法性能时参见[基准文档](performance.md)。
