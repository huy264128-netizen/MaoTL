# Fenix B+ Tree 技术报告：基于无分支 0-based 树状数组增强 B+ 树的高性能动态序列容器

> **算法名称**：**Fenix B+ Tree**（**Fen**wick-**I**nde**x**ed B+ Tree）  
> **代码仓库**：[github.com/huy264128-netizen/MaoTL](https://github.com/huy264128-netizen/MaoTL)  
> **参考实现**：`maotl::flex_sequence`（C++26 Header-Only，见 [flex_sequence.hpp](https://github.com/huy264128-netizen/MaoTL/blob/master/include/MaoTL/seq_container/flex_sequence.hpp) 与 [func.hpp](https://github.com/huy264128-netizen/MaoTL/blob/master/include/MaoTL/seq_container/fenwick_tree/func.hpp)）  
> **基准代码**：[benchmarks/flex_sequence_bench.cpp](https://github.com/huy264128-netizen/MaoTL/blob/master/benchmarks/flex_sequence_bench.cpp)

---

## 摘要

动态序列维护（Dynamic List Indexing）要求数据结构同时支持**任意位置插入/删除**、**按位置下标随机访问**以及**高速顺序遍历**。传统连续数组（`std::vector` / `std::deque`）在中间修改时退化为 $O(N)$；传统指针式平衡二叉搜索树（AVL / Treap / 红黑树）虽为 $O(\log N)$，但高树高与指针跳转在现代 CPU 上导致严重的缓存未命中与 3×~5× 内存膨胀；而现有计数 B+ 树（Counted B+ Tree / Rope）在工程上普遍采用内部节点线性扫描，受限于 $O(B)$ 节点内路由。

本文提出并实现了 **Fenix B+ Tree**（参考容器 `maotl::flex_sequence`）：一种在**纯标准可移植标量 C++26** 下，将 **0-based 树状数组（Fenwick Tree）**、**2 的幂无分支 `cmov` 倍增单遍路由**、**对象池连续内存布局**、**模板化紧凑索引（`IndexType`）**、**30% 滞回合并阈值**与**分块 `span` 遍历**深度融合的计数 B+ 树结构。

在 AMD Ryzen AI 9 HX 370（Zen 5，24 MB L3）上的实测表明：
- **对比二叉平衡树（50 万规模）**：随机读 **`16.3 ns`**，比对象池 AVL 快 **17.8×**、比 GCC `__gnu_pbds` 顺序统计红黑树快 **40×**；随机删插 **`47.0 ns`**，快 **6.8× ~ 12.1×**。
- **对比手写 AVX2 两级 SIMD 计数 B+ 树**：在纯标量、零 SIMD 指令依赖的前提下，50 万规模随机读 **`14.1 ns`**（反超 AVX2 **1.6× ~ 1.7×**），1 亿全随机建树仅 **30.0 秒**（`VmRSS = 568 MB`），1 亿随机读 **`108.0 ns`**（反超 AVX2 **36.8%**）。
- **极限可扩展性（10 亿 / 1 Billion 元素）**：单机仅占 **7.59 GB** 物理内存，树高维持 **`H = 3`**，任意位置删除+插入仅 **0.42 μs（`419.7 ns`）**，全量分块遍历 **`0.24 ns/elem`（16.50 GB/s）**。

---

## 1. 背景与问题定义

动态序列问题要求维护长度动态变化的序列 $A[0 \dots N-1]$，并高效支持：
1. `operator[](pos)`：按位置下标随机访问；
2. `insert(val, pos)` / `erase(pos)`：在任意下标插入或删除元素；
3. 顺序/反向遍历。

根据 Fredman & Saks（1989）及 Pătrașcu & Demaine（2004）的 cell-probe 下界，任何同时支持动态插删与按位置索引的数据结构存在 $\Omega\!\left(\frac{\log N}{\log\log N}\right)$ 的理论下界。在现代硬件上，性能瓶颈进一步由单纯的操作数演变为**缓存层级未命中（L1/L2/L3/DRAM）**与**分支预测失败（Branch Misprediction）**。

业界已有的计数 B+ 树（如 Counted B-Tree、Rust `ropey`/`crop`、Zed `SumTree`）普遍在内部节点中保存普通权重数组并线性扫描，其主流直觉是：*“节点扇出 $B \in [32, 256]$ 较小，在节点内维护树状数组开销过大，不如线性扫描快。”* 本文通过设计与实证推翻了这一直觉——朴素树状数组落后的根因并非 $B$ 太小，而是**分支误判与二次前缀和查询**；消除这两者后，纯标量无分支 Fenwick 在 $B = 128 \sim 512$ 区间不仅 2× 反超线性扫描，还能与手写 AVX2 SIMD 正面抗衡并在 L3 有效区间内胜出。

---

## 2. Fenix B+ Tree 核心原理与架构设计

### 2.1 整体内存布局与节点结构

```mermaid
flowchart TD
    Root["Internal Node (Root, H=2)<br/>size | metadata[0..B_I-1] (0-based BIT) | children[0..B_I-1]"]
    I0["Internal Node (L1)<br/>metadata: 0-based BIT"]
    I1["Internal Node (L1)<br/>metadata: 0-based BIT"]
    L0["Leaf 0<br/>prev | next | size | elements[0..B_L-1]"]
    L1["Leaf 1<br/>prev | next | size | elements[0..B_L-1]"]
    L2["Leaf 2<br/>prev | next | size | elements[0..B_L-1]"]

    Root --> I0
    Root --> I1
    I0 --> L0
    I0 --> L1
    I1 --> L2
    L0 <--> L1
    L1 <--> L2
```

核心结构定义在 [nodes.hpp](https://github.com/huy264128-netizen/MaoTL/blob/master/include/MaoTL/seq_container/bplus_tree/nodes.hpp) 与 [object_pool.hpp](https://github.com/huy264128-netizen/MaoTL/blob/master/include/MaoTL/core/object_pool.hpp)：
1. **双对象池连续存储**：内部节点与叶子节点分别存放在 `internal_pool` 与 `leaf_pool`（底层为 `std::vector` + `freelist`）中，用无符号整数下标 `IndexType` 替代 64 位原始指针。这彻底消除了堆分配器（`malloc`/jemalloc）的 size-class 对齐浪费与碎片化。
2. **模板化紧凑索引 `IndexType`**：当元素规模 $< 2^{32}-1$（约 42.9 亿）时，指定 `IndexType = uint32_t` 可将内部节点体积直接**减半**（例如 `B_I = 256` 从 `4104 B` 降至 `2052 B`），并将 Release 模式下迭代器体积从 `24 B` 压缩至 **`16 B`**（完全走双寄存器传参）。
3. **异构扇出解耦（`LeafFanout` / `InternalFanout`）**：允许叶子与内部节点采用不同扇出，兼顾大元素 `T` 的低叶子移位成本与低树高需求。
4. **首尾叶子直达指针**：维护 `first_leaf` 与 `last_leaf`，保证 `begin()` 与 `--end()` 均为 $O(1)$。

### 2.2 节点内 0-based Fenwick Tree 与 2 的幂无分支倍增

内部节点的 `metadata[0 .. B_I-1]` 逻辑上保存各子树的元素总数（未使用尾部槽位严格保持为 `0`），物理上以 **0-based Fenwick Tree** 编码存储（[func.hpp](https://github.com/huy264128-netizen/MaoTL/blob/master/include/MaoTL/seq_container/fenwick_tree/func.hpp)）：
- 向上更新步进：`next_node(x) = x | (x + 1)`
- 向下前缀查询：`last_node(x) = (x & (x + 1)) - 1`

#### 为什么朴素 Fenwick 会输给线性扫描？
朴素倍增写法在每一步使用条件分支：
```cpp
if (data[result + step - 1] + current_value < value) {
  result += step;
  current_value += data[result - 1];
}
```
在随机查询中，每个二进制位 `step` 的真假呈 50/50 不可预测分布，现代 CPU 每次分支预测失败冲刷流水线约耗 **12~18 周期（~4~5 ns）**；若外层再调用一次 `fenwick::query(..., slot - 1)` 计算子问题偏移，总开销高达 35~45 ns。

#### Fenix B+ Tree 的无分支单遍路由（`lower_bound_with_prefix` / `upper_bound_with_prefix`）
1. **利用 2 的幂扇出消除循环内越界检查**：当 `std::has_single_bit(B_I)` 成立（如 `128, 256, 512`）时，先用一次极少命中的前置判断拦截 `value` 超出总和的边界；随后从 `step = B_I / 2` 降到 `1`，每一步 `result + step - 1` 在数学上**严格小于 `B_I`**，循环内零越界检查。
2. **纯寄存器条件传送（`cmov` / `csel`）**：
   ```cpp
   template for (constexpr std::size_t i :
                 std::views::iota(std::size_t{0}, std::countr_zero(N)) |
                     std::views::reverse) {
     constexpr std::size_t step = std::size_t{1} << i;
     const Type cand = current_value + data[result + step - 1];
     const bool take = cand < value; // upper_bound 为 cand <= value
     result = take ? (result + step) : result;
     current_value = take ? cand : current_value;
   }
   ```
   借助 C++26 `template for` 编译期全展开，每步直接编译为无条件访存 + `cmp` + 两条 `cmov` 指令，**0 次条件跳转、0 次分支误判**，并直接返回 `{result, current_value}`，彻底消灭二次 `fenwick::query`。
3. **语义区分**：`insert` 使用 `lower_bound_with_prefix`（允许插入位置 `position == size()` 落到末尾）；`operator[]` 与 `erase` 使用 `upper_bound_with_prefix`（严格映射 `0 <= position < size()`）。

### 2.3 插入分裂与 30% 滞回重平衡策略

- **分裂**：当叶子或内部节点满载（`size == Fanout`）时对半分裂为 `⌊Fanout/2⌋` 与 `⌈Fanout/2⌉`，维护叶子双向链表并在父节点中 `decode -> 移位/更新权重 -> encode`；根节点分裂时分配新根并递增 `height`。
- **30% 滞回合并阈值（`merge_threshold = Fanout * 3 / 10`）**：
  - 传统 50% 阈值在反复交替插删时容易触发“分裂-合并震荡（thrashing）”；30% 阈值在分裂（50%）与欠载（30%）之间留出 20% 滞回缓冲带。
  - **优先合并**：若欠载节点与左/右兄弟之和 `<= Fanout`，直接合并并调用 `object_pool::deallocate` 回收右节点，父节点移除对应槽位并将尾部 `metadata` 置零以保持定长 Fenwick 不变式。
  - **均分借位**：若两侧兄弟均较满（无法合并），则从相邻兄弟借入 `(sib_size - cur_size) / 2` 个元素/子节点，使双边均回到 ~50%+，并用 $O(\log B)$ 的 `fenwick::set` 更新父节点相邻权重。
  - **根坍缩**：删除后若根内部节点只剩 1 个子节点，循环降高并回收旧根，清空后树高严格归零。
- **平凡类型块搬移**：对满足 `std::is_trivially_copyable_v<T>` 的元素类型，叶子内移位与分裂/合并搬移自动走 `std::memmove` / `std::memcpy`，非平凡类型走 `std::move` 并显式释放尾部残留对象。
- **整子树裁剪的区间删除（`erase(first, last)` / `erase_count(pos, count)` / `clear()`）**：
  - 删除半开区间 `[first, last)`（共 $K = \text{last} - \text{first}$ 个元素）时，通过两次无分支 `upper_bound_with_prefix` 定位左右边界槽位 `start_slot` 与 `end_slot`；
  - 对完全被覆盖的中间子树 `(start_slot, end_slot)` 直接整棵递归摘链并批量回收到 `object_pool`，无需逐元素触发单点删除；
  - 仅对至多两条边界路径做局部截断与重平衡，最后执行根坍缩，总复杂度为 $O\!\left(\log_2 N + B_L + \frac{K}{B_L}\right)$（全区间清空 `[0, size())` 直接走 `clear()` $O(1)$ 重置）。
- **均分建层的区间插入（`insert(pos, std::span<const T>)` / `insert(pos, initializer_list)`）**：
  - 在任意下标 `pos` 一次性批量插入 $K$ 个元素时，若目标叶子可容纳则直接移位拷贝并在父路径 `fenwick::add(K)`；
  - 若溢出叶子容量，则按最少所需叶子数 `ceil((old_size + K) / LeafFanout)` 均分数据流（保证所有新叶子严格高于 `leaf_merge_threshold`），并将多出的新叶子批量回插至父节点，必要时自底向上构建多层新根；
  - 对空容器直接调用即可作为 $O(K)$ 满载 `bulk_load` 使用，总复杂度为 $O(\log_2 N + B_L + K)$。

### 2.4 区间读写、分块遍历（`for_each_chunk`）与 Debug 代数保护

- **全量与区间分块遍历（`for_each_chunk`）**：支持全表 `for_each_chunk(fn)` 与半开区间 `for_each_chunk(first, last, fn)`（均含 `const` / 非 `const` 重载）。先通过 `locate_leaf(first)` $O(\log_2 N)$ 定位起点，再沿叶子链表逐块暴露连续 `std::span`，消除单元素迭代器的逐元素边界判断与间接寻址，使编译器可对内层循环自动启用 AVX2/AVX-512 向量化。
- **零结构修改的区间读写（`read_range` / `write_range`）**：基于 `for_each_chunk(first, last, ...)` 实现 `read_range(first, std::span<T>)`、`read_range(first, last)` 与 `write_range(first, std::span<const T>)`；平凡可拷贝类型直接按叶子块走 `std::memcpy`，复杂度 $O(\log_2 N + K)$，且 `write_range` 不改变树结构、不使现有迭代器失效。
- **零开销 Debug 失效检测**：在 `#ifndef NDEBUG` 下维护单调自增的 `generation` 代数，迭代器操作前通过 `assert_valid()` 捕获容器修改后的悬垂迭代器；Release 模式下字段与自增完全剔除，零时空开销。

---

## 3. 时间与空间复杂度分析

### 3.1 内部节点元数据方案的帕累托对比（单节点扇出 $B$）

| 节点内元数据方案（纯标量） | 路由查找 | 单点更新 | 元数据空间 | 硬件指令依赖 |
| :--- | :---: | :---: | :---: | :---: |
| 原始权重数组（线性扫描） | $O(B)$ | $O(1)$ | $1\times B$ | 无 |
| 前缀和数组（二分查找） | $O(\log B)$ | $O(B)$ | $1\times B$ | 无 |
| 两级分块和（$\sqrt{B}$ 或 SIMD $w$ 路） | $O(\sqrt{B})$ / $O(B/w)$ | $O(1)$ | $B + \text{extra}$ | 无 / 绑死 AVX2 |
| 节点内线段树 / Eytzinger 布局 | $O(\log B)$ | $O(\log B)$ | **$2\times B$** | 无 |
| **Fenix B+ Tree（0-based Fenwick）** | **$O(\log B)$** *(无分支)* | **$O(\log B)$** | **$1\times B$（零额外空间）** | **无（全平台通用）** |

> 0-based Fenwick 是唯一在**严格 $1\times B$ 空间**与**纯标量可移植**前提下，同时将节点内查找与更新压到 $O(\log B)$ 的方案。

### 3.2 整棵树复杂度对比（总元素数 $N$，扇出 $B$）

| 数据结构 | 随机读 `[]` | 随机插入 / 删除 | 区间读写（$K$ 个） | 区间插入（$K$ 个） | 区间删除（$K$ 个） | 稳态空间倍数（8B 元素） |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| `std::vector` / `std::deque` | $O(1)$ | $O(N)$ | $O(K)$ | $O(N + K)$ | $O(N)$ | $1.0\times \sim 2.0\times$ |
| 2 层 `TieredVector` | $O(1)$ | $O(\sqrt{N})$ | $O(K)$ | $O(K\sqrt{N})$ | $O(K + \sqrt{N})$ | $\approx 1.05\times$ |
| 平衡 BST（AVL / Treap / 红黑树） | $O(\log_2 N)$ | $O(\log_2 N)$ | $O(\log_2 N + K)$ | $O(\log_2 N + K)$ | $O(\log_2 N + K)$ | $3.5\times \sim 5.0\times$ |
| **Fenix B+ Tree** | **$O(\log_2 N)$** | **$O(\log_2 N + B)$** | **$O(\log_2 N + K)$** *(块拷贝)* | **$O(\log_2 N + B + K)$** | **$O\!\left(\log_2 N + B + \frac{K}{B}\right)$** | **$\approx 1.46\times \sim 1.51\times$** |

*(注：Fenix B+ Tree 的内部 `encode`/`decode` 仅在子节点分裂/合并时触发，每 ~`B/2` 次修改才执行一次，均摊仅 $O(1)$，实测占比 `< 0.5%`。)*

### 3.3 L3/DRAM 优势区闭式理论模型

设有效 L3 容量为 $\eta C_{\text{L3}}$（取 $\eta \approx 0.75$），平均填充率为 $\alpha$（顺序追加 $0.5$、随机插入 $\ln 2 \approx 0.693$、满载构建 $0.95$），索引字节数 $w_{\text{idx}} = \text{sizeof}(\text{IndexType})$。第 1 层内部节点总内存为：

$$M_{\text{int}}(N) \approx \frac{N}{\alpha^2 B_L B_I} \cdot (2 w_{\text{idx}} B_I) = \frac{2 w_{\text{idx}}}{\alpha^2 B_L} \cdot N$$

注意 $B_I$ 在上式中**精确约去**。令 $M_{\text{int}}(N) \le \eta C_{\text{L3}}$，得到内部节点常驻 L3（即 Fenix B+ Tree 相对两级 AVX2 SIMD 的绝对优势区）规模上界：

$$N_{\max} \approx \frac{\eta \alpha^2 B_L}{2 w_{\text{idx}}} \cdot C_{\text{L3}}$$

代入 $B_L = 512, w_{\text{idx}} = 4, \eta = 0.75$，不同硬件平台的优势区预测如下：

| 平台 | L3 容量 | 最差（顺序 50% 满） | 常态（随机 ~69% 满） | 满载（`bulk_load` ~95% 满） |
| :--- | :---: | :---: | :---: | :---: |
| 笔记本（Ryzen AI 9 HX 370） | 24 MB | ~3.0 亿 | ~5.8 亿 | ~10.8 亿 |
| 主流桌面（Ryzen 7 / Core i9） | 32~36 MB | ~4.0~4.5 亿 | ~7.7~8.6 亿 | ~14~16 亿 |
| 大缓存桌面（Ryzen 7 9800X3D） | 96 MB | ~12 亿 | ~23 亿 | ~43 亿 *(覆盖 `u32` 上限)* |
| 服务器（EPYC / Xeon） | 256~384 MB | ~32~48 亿 | ~61~92 亿 | 全程覆盖 |

---

## 4. 最新实验评测与微架构分析

### 4.1 测试环境
- **CPU**：AMD Ryzen AI 9 HX 370（Zen 5，48 KiB L1d/核，1 MiB L2/核，24 MiB L3，支持 AVX2/AVX-512）
- **内存**：30 GiB RAM
- **编译器**：GCC，`c++ -O3 -DNDEBUG -march=native -std=c++26 -freflection`

### 4.2 对比经典平衡树与标准容器（`N = 500,000`，`T = uint64_t`，`ns/op`）

| 数据结构 | 随机插入 | 随机读 `[]` | 随机删+插 | 顺序遍历 |
| :--- | :---: | :---: | :---: | :---: |
| **Fenix B+ Tree `<128>`** | 65.5 | **16.3** | **47.0** | 0.78 *(迭代器)* |
| `B+Tree<128>`（线性扫描，无 BIT） | **56.2** | 31.9 | — | **0.44** |
| `B+Tree<32>`（线性扫描，无 BIT） | 62.5 | 48.4 | — | 2.19 |
| `Pool Implicit AVL`（对象池严格平衡） | 302.7 | 289.5 | 318.7 | 14.08 |
| `Pool Implicit Treap`（对象池随机平衡） | 474.4 | 379.7 | 538.3 | 17.76 |
| `GCC __gnu_pbds RB-Tree`（顺序统计） | 497.8 | 652.5 | 568.3 | 118.85 |

> 在 50 万规模下，Fenix B+ Tree 相比对象池 AVL 随机读快 **17.8×**、随机删插快 **6.8×**；相比 GCC `pb_ds` 红黑树随机读快 **40×**、随机删插快 **12.1×**；相比同扇出线性扫描 B+ 树随机读快 **1.96×**。

### 4.3 正面硬刚 AVX2 两级 SIMD 计数 B+ 树与 Tiered Vector（`T = uint32_t`，`ns/op`）

#### `N = 500,000`（`R = 300k`, `Mix = 50k pairs`, `LocalEd = 50k pairs`）
| 容器 | 随机插入 | 随机读 `[]` | 随机删+插 | 局部热编辑 | 分块遍历 |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **Fenix B+ `<128, u32>`** | 53.7 | **14.1** | **40.0** | 25.9 | 0.17 |
| **Fenix B+ `<256, u32>`** | 57.3 | 15.2 | 47.7 | 35.2 | 0.15 |
| **Fenix B+ `<512, u32>`** | 57.1 | 16.4 | 54.8 | 39.0 | 0.14 |
| `SimdBPlus<128, AVX2>` | **45.1** | 24.0 | 41.9 | **20.5** | 0.29 |
| `SimdBPlus<256, AVX2>` | 47.0 | 22.4 | 42.2 | 23.7 | 0.30 |
| `SimdBPlus<512, AVX2>` | 50.0 | 22.4 | 47.7 | 29.3 | **0.09** |
| `TieredVector<B=1024>` | 167.6 | **1.1** | 405.3 | 272.6 | 0.46 |

#### `N = 10,000,000`（`R = 500k`, `Mix = 100k pairs`, `LocalEd = 100k pairs`）
| 容器 | 随机插入 | 随机读 `[]` | 随机删+插 | 局部热编辑 | 分块遍历 |
| :--- | :---: | :---: | :---: | :---: | :---: |
| **Fenix B+ `<128, u32>`** | 167.3 | 90.8 | 132.4 | 41.6 | 1.30 |
| **Fenix B+ `<256, u32>`** | 148.7 | 85.4 | 148.5 | 47.6 | 0.65 |
| **Fenix B+ `<512, u32>`** | 158.8 | **69.7** | **125.8** | 36.3 | 0.41 |
| `SimdBPlus<128, AVX2>` | 173.8 | 71.6 | 131.8 | 32.6 | 1.31 |
| `SimdBPlus<256, AVX2>` | **136.1** | 73.4 | 150.6 | 35.5 | 0.70 |
| `SimdBPlus<512, AVX2>` | 159.0 | 84.0 | 132.2 | **26.0** | 0.38 |
| `TieredVector<B=4096>` | 2405.8 | **7.2** | 1410.1 | 1258.3 | **0.33** |

### 4.4 多模式遍历深度评测（顺序构建 `Seq` vs 随机碎片化 `Rnd`，`ns/elem`）

| 规模（基线 `vector / deque`） | 配置 | `Seq:Chunk` | `Seq:Iter` | `Seq:Rev` | `Rnd:Chunk` | `Rnd:Iter` | `Rnd:Rev` |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **10 万** (`0.08 / 0.43`) | `u32, F=256` | **0.04** | 0.25 | 1.05 | 0.07 | 0.49 | 0.90 |
| **10 万** (`0.08 / 0.43`) | `u32, F=512` | **0.04** | 0.29 | 1.48 | **0.04** | 0.28 | 0.99 |
| **50 万** (`0.05 / 0.20`) | `u32, F=256` | **0.05** | 0.26 | 1.49 | 0.07 | 0.37 | 1.02 |
| **50 万** (`0.05 / 0.20`) | `u32, F=512` | **0.05** | 0.35 | 1.21 | **0.05** | 0.34 | 1.03 |
| **200 万** (`0.04 / 0.26`) | `u32, F=256` | 0.12 | 0.48 | 1.91 | **0.08** | 0.36 | 1.85 |
| **1000 万** (`0.08 / 0.23`) | `u32, F=128` | **0.18** | **0.27** | 1.32 | 1.33 | 1.88 | 2.95 |
| **1000 万** (`0.08 / 0.23`) | `u32, F=256` | 0.25 | 0.50 | **0.91** | 0.66 | 1.46 | 3.46 |
| **1000 万** (`0.08 / 0.23`) | `u32, F=512` | 0.24 | 1.07 | 1.96 | **0.38** | **1.04** | **2.51** |

- **L3 命中规模（$\le 50$ 万）**：`for_each_chunk` 无论顺序还是随机碎片化，均达到 **`0.04 ~ 0.07 ns/elem`**，追平裸 `std::vector` 并快于 `std::deque` **3~4×**。
- **DRAM 碎片化规模（1000 万）**：跨叶跳转受 DRAM 延迟主导，耗时严格服从 `~60 ns / avg_leaf_size`（`F=128/256/512` 分别为 `1.33 / 0.66 / 0.38 ns`）。

### 4.5 亿级（100M）与十亿级（1 Billion）极限实测（`F = 512, u32`）

| 规模与构建方式 | 实现 | 树高 `H` | `VmRSS` | 构建耗时 | 随机读 `[]` | 随机删+插 | 全量分块遍历 |
| :--- | :--- | :---: | :---: | :---: | :---: | :---: | :---: |
| **1 亿全随机插** | **Fenix B+ `<512>`** | 3 | 568.3 MB | **300.2 ns *(30.0 s)*** | **108.0 ns** | 205.7 ns | **0.38 ns/el** |
| **1 亿全随机插** | `SimdBPlus<512, AVX2>` | 3 | 544.6 MB | 308.2 ns *(30.8 s)* | 147.7 ns | **196.5 ns** | **0.38 ns/el** |
| **10 亿顺序建树** | Fenix B+ `<512>` | 3 | 7.59 GB | 46.6 ns *(46.6 s)* | 324.5 ns | 419.7 ns | 0.24 ns/el *(16.5 GB/s)* |
| **10 亿顺序建树** | **`SimdBPlus<512, AVX2>`** | 3 | 7.56 GB | **45.7 ns *(45.7 s)*** | **271.1 ns** | **307.8 ns** | **0.24 ns/el *(17.0 GB/s)*** |

**理论模型验证**：HX 370（24 MB L3）上，1 亿全随机（`< 5.8 亿`）时第 1 层内部节点约 3.2 MB 全在 L3 内，Fenix B+ Tree 随机读反超 AVX2 **36.8%**；10 亿顺序构建（`> 3.0 亿`）时第 1 层内部节点约 62.5 MB 溢出 L3 进入 DRAM，`SimdBPlus` 凭借 4 行连续 `block_sum` 缓存行优势实现反超，完美印证第 3.3 节模型。

### 4.6 关键优化消融归因

| 优化项 | 作用路径 | 实测收益 |
| :--- | :--- | :--- |
| 2 的幂无分支 `cmov` + 单遍 `with_prefix` | `operator[]` / `insert` / `erase` | 50 万随机读 `44.3 -> 16.3 ns`（**2.7×**） |
| `IndexType = uint32_t` 紧凑模板化 | 内部节点体积减半、Iter `24B -> 16B` | 千万级随机写提速 **~12%**，L3 优势区 **翻倍** |
| 平凡类型 `std::memmove` / `memcpy` | 叶子内移位与分裂/合并 | 千万级随机插入再提速 **18% ~ 28%** |
| `for_each_chunk` 分块 `span` 遍历 | 顺序扫描 | 触发 SIMD 自动向量化，提速 **2.6× ~ 4.0×** |
| 30% 滞回阈值 + 均分借位 | 删除重平衡 | 避免分裂/合并震荡，清空后树高严格归零 |

---

## 5. 参数选型指南与后续工作

- **中小规模（$\le 10^6$，通用默认）**：`flex_sequence<T, 128, uint32_t>` —— 写延迟最优、随机读 ~14 ns。
- **大规模（$10^6 \sim 10^8$）**：`flex_sequence<T, 256, uint32_t>`（8B 元素）或 `flex_sequence<uint32_t, 512, uint32_t>`（4B 索引），兼顾 2~3 层低树高与 ~1.46× 内存占用。
- **大元素类型（$\text{sizeof}(T) \ge 32\text{B}$）**：使用异构扇出（如 `LeafFanout = 64, InternalFanout = 256`）。
- **后续工作**：补齐 $O(N)$ 满载 `bulk_load`（进一步将 L3 优势区扩大 3.6×）、区间 `split` / `join`、以及基于 `perf stat` 的硬件性能计数器定量分析。
