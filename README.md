# MaoTL

MaoTL 是一个面向 C++26 的模板库，公开接口位于 `maotl` 命名空间。

## 模块

| 模块 | 功能 |
| --- | --- |
| [list](docs/list.md) | 基于 Fenix B+ Tree 的分块动态序列、区间插删和遍历 |
| [原子位容器](docs/atomic-bitset.md) | 固定和动态长度位集、单 bit 原子操作 |
| [网络内存管理](docs/network.md) | 分块内存池、紧凑分配和跨块数据包遍历 |
| [Fenwick](docs/fenwick.md) | 零基树状数组、前缀和及按前缀和查找 |
| [排序与查找](docs/algorithms.md) | 插入排序、稳定排序、上下界查找 |
| [serde](docs/serde.md) | 基于静态反射的二进制打包与解包 |
| [二维碰撞检测](docs/collision.md) | vec2、AABB、BVH、Polygon、扫掠和连续碰撞 |
| [动态反射](docs/dynamic-reflection.md) | 运行时成员查询、调用和方法替换 |
| [类包装](docs/class-wrapper.md) | 成员代理、调用钩子和方法锁 |
| [命令通道](docs/cmd-channel.md) | 同进程单发送端、单接收端的批量命令 |
| [RPC 通道](docs/rpc.md) | 静态反射、二进制请求及异步返回值 |
| [基础工具](docs/core.md) | 对象池、元素搬运和类型工具 |

完整的使用指南与实现说明见[文档首页](docs/README.md)。性能测量与复现方式见[基准文档](docs/performance.md)。

## 环境要求与构建

需要支持 C++26 静态反射及 `template for` 的编译器和标准库。项目通过 CMake 配置相应的编译选项。

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
./build/MaoTL_test
```

在其他 CMake 项目中接入时，可链接 `MaoTL::MaoTL`。更多说明见[构建、接入与测试](docs/getting-started.md)。

## 这个项目是怎么来的&&为什么叫这个名字

我是一个VibeCoding爱好者,但是我其实不大看得懂也没有多少精力看AI代码,一方面是AI代码很长,我只能粗略Review, 另一方面是我懒得看.但是VibeCoding 有一个巨大的缺陷,就是要钱,我Token烧完等限额的时间想要找点事情做. 然后你以为我接下来会说"于是就有了这个项目吗?" 不,是有了另一个项目的想法,但是需要奇奇怪怪的数据结构,我想,既然我都做出来这些数据结构了,不如单独拆分一份出来作为独立的模板库,于是就有了这个项目.当然这个项目依旧使用了大量的vibeCoding,不过显而易见的是这个项目的代码更短更可读,一方面也很节约token,另一方面也提高了我人为review的可能性

至于为什么叫这个名字,我一向在起名方面有些困难,我想模仿国内的一些二次元爱好者用喜欢的角色给自己的软件起名,但我想不出最喜欢的角色是哪个. 我想了想今年看的很开心的两个动画主角名字都带Mao,有兴趣的可以猜猜看

## 许可证

本项目采用 [MIT License](LICENSE) 开源。
