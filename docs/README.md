# MaoTL 文档

MaoTL 是一个面向 C++26 的模板库，公开接口位于 `maotl` 命名空间。动态反射的注册表与 C 接口由 MaoTL 库提供，其他模块主要通过头文件实现。

## 入门

- [构建、接入与测试](getting-started.md)

## API 与实现

| 模块 | 功能 |
| --- | --- |
| [动态序列 list](list.md) | 按下标访问、区间插删、分块遍历以及 Fenix B+ Tree 实现 |
| [原子位容器](atomic-bitset.md) | 固定和动态长度位集、原子读改写以及并发使用约定 |
| [网络内存管理](network.md) | 分块内存池、紧凑分配和跨块数据包遍历 |
| [Fenwick 树状数组](fenwick.md) | 原地编解码、单点更新、前缀和及按前缀和查找 |
| [排序与查找](algorithms.md) | 插入排序、稳定归并排序、二分提升查找 |
| [serde](serde.md) | 基于静态反射的二进制序列化与反序列化 |
| [二维碰撞检测](collision.md) | 向量、AABB、BVH、Polygon、扫掠、TOI 和圆形近似 |
| [动态反射](dynamic-reflection.md) | 运行时成员查询、调用、方法替换及 C 接口 |
| [类包装](class-wrapper.md) | 成员代理、调用钩子及方法锁 |
| [命令通道](cmd-channel.md) | 同进程单发送端、单接收端的批量命令交接 |
| [RPC 通道](rpc.md) | 静态反射、二进制请求及异步返回值 |
| [基础工具](core.md) | 对象池、元素搬运、最低位提取与类型选择 |

## 基准与源码

[性能测量和复现方式](performance.md) 汇总仓库中保存的测试环境、原始数据与基准入口。

- [公开头文件](../include/MaoTL/)
- [运行时实现](../src/)
- [功能测试](../tests/)
- [基准程序与数据](../benchmarks/)
