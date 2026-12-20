# 二维碰撞检测

[返回文档首页](README.md) · [源码](../include/MaoTL/collision/)

碰撞模块提供二维向量、轴对齐包围盒、静态包围体层次结构、简单多边形及平移运动的连续碰撞检测。类型位于 `maotl` 命名空间。坐标模板参数接受非 cv 限定的整数或浮点数，排除 bool。

## vec2

头文件为 [vec2.hpp](../include/MaoTL/collision/vec2.hpp)。`vec2<T>` 是具有公开 `x`、`y` 成员的聚合类型，默认值为 `{0, 0}`。

| 运算 | 语义 |
| --- | --- |
| `a + b`、`a - b`、`+=`、`-=` | 向量加减 |
| `-a` | 向量取负，仅适用于非无符号分量 |
| `a * s`、`s * a`、`a / s`、`*=`、`/=` | 标量缩放 |
| `a.dot(b)` | 点积 |
| `a.cross(b)`、`a * b` | 二维叉积 `a.x*b.y - a.y*b.x`，返回标量 |
| `a.perpendicular()` | 逆时针旋转九十度，得到 `{-y, x}`，仅适用于非无符号分量 |
| `a.length_squared()` | 长度平方，使用点积 |
| `a.length()` | 欧氏长度，使用 hypot |
| `a.normalized()` | 单位向量 |
| `a == b` | 同类型分量相等比较 |

非修改运算遵循 C++ 内建数值提升规则。复合加减接受同类型向量，整数分量的复合缩放要求标量是整数。整数的长度与归一化使用 double，浮点分量使用自身类型。除以零、归一化零向量或非有限向量抛出 `std::domain_error`。整数算术需要调用方保证数值范围适合所用类型。

## AABB2D

头文件为 [aabb2d.hpp](../include/MaoTL/collision/aabb2d.hpp)。

`AABB2D<T>{min, max}` 的两个参数分别表示各坐标轴的最小、最大角点。要求每个分量满足 min ≤ max，浮点角点有限，零宽或零高的包围盒有效。默认构造为原点处的点盒。

| 接口 | 含义 |
| --- | --- |
| `min()`、`max()` | 返回两个角点的副本 |
| `center()` | 中心点，整数坐标按 `std::midpoint` 取整 |
| `contains(point)` / `contains(box)` | 点或盒子是否完全包含在内 |
| `intersects(box)` | 两个闭区间盒子是否相交，边界接触计为相交 |
| `merged(box)` | 覆盖两盒的最小轴对齐盒 |
| `swept(delta)` | 覆盖原盒沿完整位移 delta 平移时的最小轴对齐盒 |
| `operator==` | 比较两角点 |

构造参数无效时抛出 `std::invalid_argument`，扫掠位移使坐标超出范围时抛出 `std::overflow_error`。所有上述盒子操作为 O(1)。

斜向运动中扫掠 AABB 可能覆盖额外区域，因此可用于筛选候选碰撞对象，准确的平移首次接触时刻使用下文的 `gettoi`。

## BVH2D

头文件为 [bvh2d.hpp](../include/MaoTL/collision/bvh2d.hpp)。

`BVH2D<T>` 根据一组 `AABB2D<T>` 的快照创建静态二叉层次结构。构建时计算节点包围盒，沿较长轴按子盒中心的位置中位划分。查询时跳过与查询盒不相交的整棵子树。

| 接口 | 含义 |
| --- | --- |
| `BVH2D()` | 构造空树 |
| `BVH2D(span<const AABB2D<T>> boxes)` | 根据输入盒子构建 |
| `rebuild(boxes)` | 用新的快照重建 |
| `size()`、`empty()` | 原始盒子数量及是否为空 |
| `query(box)` | 返回与查询盒相交的原始输入下标，顺序未指定 |
| `a.query_pairs(b)` | 返回相交的下标对 `(i, j)`，分别对应 a 和 b 的原始输入 |
| `a.query_pairs()` 或 `a.query_pairs(a)` | 查询同一棵树内的相交对，每对只返回一次，满足 `i < j` |

平均构建时间为 O(N log N)，空间为 O(N)。非空树包含 2N − 1 个节点。单盒查询耗时取决于访问节点数，最坏 O(N)。几何体变化后需要通过 `rebuild` 更新快照。

`query_pairs` 返回 `std::vector<std::pair<std::size_t, std::size_t>>`，配对顺序未指定。边界接触计为相交。两棵独立的树即使用同一批盒子构建，也保留所有跨树配对，包括下标相同的项。任一棵树为空时返回空数组。

```cpp
#include <MaoTL/collision/bvh2d.hpp>
#include <cassert>
#include <vector>

int main() {
    using Box = maotl::AABB2D<double>;
    std::vector<Box> boxes{
        {{0, 0}, {1, 1}},
        {{4, 0}, {5, 1}},
        {{0, 4}, {1, 5}}
    };
    maotl::BVH2D<double> tree(boxes);
    auto candidates = tree.query(boxes[0].swept({4, 0}));
    assert(candidates.size() == 2);

    std::vector<Box> sweeps{
        boxes[0].swept({4, 0}), boxes[2].swept({0, -4})
    };
    maotl::BVH2D<double> moving(sweeps);
    auto pairs = moving.query_pairs(tree);
    assert(pairs.size() == 4);
    for (auto [i, j] : pairs)
        assert(sweeps[i].intersects(boxes[j]));

    auto self = moving.query_pairs();
    assert(self.size() == 1 && self[0].first == 0 && self[0].second == 1);
}
```

双树遍历从两棵树的根开始。节点包围盒不相交时，直接跳过两棵子树间的全部组合。两侧都是内部节点时检查四对子节点，只有一侧是内部节点时只展开这一侧。到达相交的叶子对才输出下标。同树遍历遇到相同节点时只检查左左、左右、右右三种组合，跳过叶子自身。

设两棵树分别有 N、M 个盒子，命中 K 对。耗时与访问的节点对数成正比，最坏 O(NM)，递归栈占 O(log N + log M)，结果数组占 O(K)。若所有盒子都相交，跨树会返回 NM 对，同树会返回 N(N − 1)/2 对。用扫掠盒查询时，这些配对是候选项，可继续用 `gettoi` 检查实际接触。

## Polygon

头文件为 [polygon.hpp](../include/MaoTL/collision/polygon.hpp)。

`Polygon<T>` 从 span 或 initializer_list 复制一圈按边界顺序排列的顶点，支持顺时针与逆时针绕序。可传入重复的闭合顶点，构造时会剔除最后一个重复的首点。调用方须提供至少三个有效顶点，确保环简单且非退化。点包含与面积计算支持凹多边形，扫掠和 TOI 要求凸多边形。

| 接口 | 含义 | 复杂度 |
| --- | --- | --- |
| `vertices()` | 只读顶点 span，生命周期随 Polygon | O(1) |
| `bounds()` | 缓存的最小包围盒 | O(1) |
| `signed_area()` | 有符号面积，笛卡尔坐标下逆时针为正 | O(N) |
| `area()` | 面积绝对值 | O(N) |
| `contains(point)` | 点是否位于内部或边界 | O(N) |
| `swept(delta)` | 凸多边形沿完整位移平移扫过的区域 | O(N) |

面积使用三角形叉积求和，点包含使用射线奇偶规则并先检查包围盒。几何谓词使用 long double 算术。

`swept` 的结果为原多边形与平移后多边形的凸包。沿位移方向找到两条支撑线对应的切点后，保留一段边界、平移另一段边界并连接，处理重复和共线顶点。结果保持原绕序，首顶点可能变化，额外空间 O(N)。零位移返回原对象的副本。

## 连续碰撞检测 gettoi

头文件为 [gettoi.hpp](../include/MaoTL/collision/gettoi.hpp)，包含 AABB 与 Polygon 定义。

```cpp
maotl::gettoi(a, b, delta_a, delta_b);
```

提供两个同类形状的重载，分别接收两个 AABB 或两个凸 Polygon，允许坐标和位移向量使用不同数值类型。两个位移表示同一时间段内的完整平移，`delta_b` 默认零向量。

返回 `std::optional<long double>`，有值时为首次接触的时间比例 t，范围为 [0, 1]。

- 初始重叠或接触返回 0，包括随后向外移开的情形。
- 整段运动没有碰撞返回 `std::nullopt`。
- 恰好在终点接触返回 1。
- 相对位移必须有限，否则抛出 `std::invalid_argument`，几何投影超出计算范围时可能抛出 `std::overflow_error`。

```cpp
#include <MaoTL/collision/gettoi.hpp>
#include <cassert>

int main() {
    maotl::Polygon<double> a{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    maotl::Polygon<double> b{{4, 0}, {5, 0}, {5, 1}, {4, 1}};

    auto toi = maotl::gettoi(a, b, {2, 0}, {-4, 0});
    assert(toi && *toi == 0.5L);
}
```

设相对位移 d = delta_a − delta_b，将 B 视为静止。AABB 重载对两个坐标轴确定重叠时间区间，复杂度 O(1)。

凸多边形重载将碰撞条件写为 -td ∈ A − B，其中 A − B = {a − b | a ∈ A, b ∈ B} 是 Minkowski 差。按极角归并 A 与 -B 的边，对每条生成的边立即进行线段裁剪。设 Minkowski 差当前边的起点为 p、边向量为 e，接触时刻须满足

$$
p \times e - t(e \times d) \geq 0
$$

每个约束更新进入时间或退出时间，区间为空时提前退出。遍历结束后的进入时间即为 TOI。整个算法为 O(N + M) 时间、O(1) 额外空间。当前模型适用于固定朝向的线性平移，结果包含首次接触时间比例。

## makecircle

`makecircle(radius, center = {})` 位于 `polygon.hpp`，以圆心和正半径生成内接正多边形。圆心默认原点，结果使用共同浮点类型（整数参数至少提升为 double）。

顶点数量随半径 r 按对数增长，至少为八且为四的倍数。

$$
n = 4\max(2, \lceil 2\log_2(1+r)\rceil)
$$

| 半径 | 顶点数 |
| ---: | ---: |
| 1 | 8 |
| 10 | 28 |
| 100 | 56 |
| 1000 | 80 |

顶点以正 x 轴为起点逆时针排列，包含四个轴向极点。实现计算一个象限的顶点并通过对称性生成其余象限，时间与空间均为 O(n)。

```cpp
#include <MaoTL/collision/polygon.hpp>
#include <cassert>

int main() {
    auto circle = maotl::makecircle(10.0, maotl::vec2{20.0, 30.0});
    assert(circle.vertices().size() == 28);
    assert(circle.contains({20, 30}));
}
```

半径必须为有限正数，圆心有限。输入无效或精度导致相邻顶点重合时抛出 `std::invalid_argument`，坐标范围溢出时抛出 `std::overflow_error`。多边形是圆的内接近似，边中心到理想圆周的最大径向偏差为 r(1 − cos(π/n))，误差随半径及顶点数变化。
