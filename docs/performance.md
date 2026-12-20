# 性能测量与复现

[返回文档首页](README.md)

项目的基准程序与历史实测结果保存在 [benchmarks/](../benchmarks/)。报告中的耗时适用于对应的代码版本、编译器、硬件、数据规模和访问负载。复现时建议使用报告注明的参数、预热与重复测量方式。

| 报告 | 覆盖范围 |
| --- | --- |
| [标准库性能对照](../benchmarks/STL_COMPARISON.md) | 排序、查找、list、Fenwick、对象池、元素搬运和 lowbit |
| [同类数据结构对照](../benchmarks/STRUCTURE_PEERS.md) | list 与 Sparque、Fenwick 与 gevg/bit、对象池与等价存储 |
| [list 性能分析](../benchmarks/PERFORMANCE_REPORT.md) | Fenix B+ Tree 的遍历、缓存影响与大规模测量 |
| [list 基准对照](../benchmarks/README.md) | SIMD 计数 B+ 树、TieredVector、AVL、Treap、红黑树及消融实验 |

原始数据见 [标准库对照 TSV](../benchmarks/stl_comparison.tsv) 和 [数据结构对照 TSV](../benchmarks/structure_peers.tsv)。

## Fenix 扇出测试

[参数选型](list.md#参数选型) · [基准源码](../benchmarks/fenix_fanout_bench.cpp) · [完整数据](../benchmarks/fenix_fanout.tsv)

在 Ryzen AI 9 HX 370 的逻辑 CPU 4 上用 GCC 16.2.1 测了 65 个初始长度，每个长度比较 28 种配置。元素是 `uint32_t`，叶容量 L 从 16 到 1,024，内部扇出 I 从 4 到 512。默认配置为 `256/64` 配 32 位索引。另测了 `128/128` 配 64 位 `size_t` 作为对照，其余组合均使用 32 位索引。每个长度用相同的随机下标测试各配置，预热一轮，再打乱配置顺序测五轮，分项取中位数。

```bash
g++ -O3 -DNDEBUG -std=c++26 -freflection -Iinclude \
    benchmarks/fenix_fanout_bench.cpp -o /tmp/maotl-fanout-bench
taskset -c 4 /tmp/maotl-fanout-bench > /tmp/maotl-fanout.tsv
```

- **随机读**在 `bulk_load` 构建的顺序整数上按下标读取 65,536 次并累加。耗时是整批的平均吞吐成本，单次依赖读取的延迟可能更高。
- **随机编辑**按相同下标删掉元素，再在原位置插回原值，共 65,536 对，按每对计时。序列长度保持为 N。
- **随机插入**重新批量建树，每棵树从 N 增长到 N + K，K 取 `clamp(floor(N / 8), 1, 65536)`。每次从当前全部合法插入位置中均匀抽取一个。每批至少 64 次插入，每轮至少 8,192 次，短序列用多棵独立的树凑足操作数。计时包含分裂和对象池扩容，建树、生成下标与校验均在计时区间外。
- TSV 中的 `height` 为刚建树时的树高，`growth` 为 K。每轮核对读取累加和、编辑后的完整序列、插入后的长度及各配置间的顺序哈希。旧版[同类对照](../benchmarks/STRUCTURE_PEERS.md)在编辑后的树上固定执行 65,536 次随机插入，两组插入耗时应分别比较。

### 跨过一片叶子的容量

每行比较同一配置在相邻长度下的耗时，单位为 ns。读和编辑跨过 L 时，树高从 0 变成 1。插入则在 N + K 首次超过 L 时触发根叶分裂，所以对应的起始长度更小。

| L/I | 读和编辑的 N | 随机读 | 随机编辑 | 插入起始 N | 随机插入 |
| --- | --- | --- | --- | --- | --- |
| 128/128（64 位） | 128 → 129 | 0.61 → 5.58 | 21.9 → 62.6 | 114 → 115 | 15.6 → 22.1 |
| 256/16 | 256 → 257 | 0.57 → 3.01 | 27.6 → 55.9 | 228 → 229 | 18.5 → 21.7 |
| 256/64（默认） | 256 → 257 | 0.70 → 4.61 | 27.8 → 69.5 | 228 → 229 | 18.4 → 22.8 |
| 512/16 | 512 → 513 | 0.61 → 2.96 | 33.9 → 63.1 | 455 → 456 | 20.4 → 22.4 |
| 1024/16 | 1,024 → 1,025 | 0.76 → 2.96 | 47.8 → 77.4 | 911 → 912 | 26.9 → 28.6 |

例如初始长度为 128 时，新增 16 个元素会让 `128/128` 配 64 位索引的树在第一次插入时分裂，平均每次 45.7 ns。默认的 `256/64` 用一片叶子就能装下全部 144 个元素，平均每次 15.6 ns。

## 其他基准

从仓库根目录编译基准程序，使用优化构建。下列命令以支持反射的 GCC 为例。

```bash
g++ -std=c++26 -freflection -O3 -DNDEBUG -Iinclude \
    benchmarks/stl_bench.cpp -o /tmp/maotl-stl-bench
/tmp/maotl-stl-bench
```

```bash
g++ -std=c++26 -freflection -O3 -DNDEBUG -march=native -Iinclude \
    benchmarks/list_bench.cpp -o /tmp/maotl-list-bench
/tmp/maotl-list-bench
```

list 对照程序中的 SIMD 参照实现使用 AVX2 指令，运行环境需要支持相应指令集。`-march=native` 也使编译器可以按本机架构优化。

Fenwick 的独立基准位于 [fenwick_bench.cpp](../benchmarks/fenwick_bench.cpp)。同类结构对照的源码、依赖和完整复现命令见[同类数据结构报告](../benchmarks/STRUCTURE_PEERS.md)。

本页将 API 和算法复杂度与历史实测记录关联。进行新的优化比较时，应对相同数据类型、操作语义、规模和负载测量，并记录所用参数。
