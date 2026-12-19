# 网络内存分配基准

测试对象为 [block_manager](../include/MaoTL/network/block_manager.hpp) 和 [packet_allocator](../include/MaoTL/network/packet.hpp)。每个分配线程使用自己的线程局部 Manager。下表为 7 轮总吞吐中位数，单位为百万次/秒。测量包含分配和释放，包内容读写与网络 I/O 在测量范围之外。

## 同线程分配与释放

每次操作先分配新对象，再替换环形数组中的旧对象。常规组每线程保留 128 个 Block。碎片组每线程在一个 Pool 内随机固定 224 块，再轮换 24 块，平均占用率为 96.875%。原始数据另含每线程只保留 1 块的场景。

| 分配线程 | 常规从头找 | 常规就近回绕 | 碎片从头找 | 碎片就近回绕 |
|---:|---:|---:|---:|---:|
| 1 | 29.49 | 27.68 | 29.38 | 28.72 |
| 4 | 115.20 | 110.05 | 116.96 | 114.61 |
| 8 | 231.92 | 219.29 | 233.66 | 226.37 |

每线程保留 128 个包。`packed` 延续使用尾块，`fresh` 每次分配后调用 `writer.reset()` 放弃剩余空间，计时包含这次操作。紧凑从头找对照组将首块与后继块的搜索起点均改为零，单独编译运行。

| 字节 | 分配线程 | 紧凑从头找 | 紧凑就近回绕 | 每包新块 |
|---:|---:|---:|---:|---:|
| 64 | 1 | 29.89 | 30.31 | 18.47 |
| 64 | 4 | 120.67 | 121.13 | 73.59 |
| 64 | 8 | 240.31 | 240.27 | 146.31 |
| 1500 | 1 | 22.01 | 22.16 | 18.48 |
| 1500 | 4 | 88.22 | 88.36 | 73.55 |
| 1500 | 8 | 175.65 | 174.49 | 145.67 |
| 9000 | 1 | 10.49 | 10.79 | 10.22 |
| 9000 | 4 | 42.00 | 43.20 | 40.79 |
| 9000 | 8 | 83.76 | 85.35 | 81.33 |

## 跨线程回收

`remote` 使用一个分配线程和一个回收线程。两组缓冲区交替交接，每批 128 个包，计时包括线程同步。分配与回收可以重叠执行，吞吐反映整条流水线。9000 字节组各轮的 Pool 数为 2 至 3 个。

| 字节 | 单线程紧凑分配与释放 | 跨线程批量回收 |
|---:|---:|---:|
| 64 | 30.31 | 22.87 |
| 1500 | 22.16 | 19.07 |
| 9000 | 10.79 | 15.08 |

## 复现

AMD Ryzen AI 9 HX 370，GCC 16.2.1，Linux。线程依次固定在 CPU 4 至 11，同一 L3 的不同物理核心。每个分配线程预热 2048 次。单个分配线程时每轮 131072 次，4 和 8 个分配线程时每轮合计 524288 次。通过屏障同步起止，轮内随机调整策略顺序。TSV 的 `ns_per_op` 为总耗时除以所有线程完成的操作数，多线程下表示总吞吐的倒数。

[基准代码](network_alloc_bench.cpp) · [逐轮数据](network_alloc.tsv) · [Packet 从头查找对照](network_packet_first.tsv)

```bash
g++ -O3 -DNDEBUG -march=native -std=c++26 -pthread -Iinclude benchmarks/network_alloc_bench.cpp -o /tmp/network_alloc
/tmp/network_alloc 4 > benchmarks/network_alloc.tsv

overlay=$(mktemp -d)
mkdir -p "$overlay/MaoTL/network"
sed -e 's/manager_->acquire(previous_)/manager_->acquire({})/' \
    -e 's/manager_->acquire(last->id)/manager_->acquire({})/' \
    include/MaoTL/network/packet.hpp > "$overlay/MaoTL/network/packet.hpp"
g++ -O3 -DNDEBUG -march=native -std=c++26 -pthread -I"$overlay" -Iinclude benchmarks/network_alloc_bench.cpp -o /tmp/network_first
/tmp/network_first 4 | awk 'NR==1 || $1 ~ /^packet_/ && $3 == "packed"' > benchmarks/network_packet_first.tsv
```

省略运行参数时由系统调度线程。其他机器可根据实际物理核心编号调整起始 CPU。
