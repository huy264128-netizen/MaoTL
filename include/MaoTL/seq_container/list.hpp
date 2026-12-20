#pragma once
// Fenix B+ Tree (Fenwick-Indexed B+ Tree): 一种基于计数 B+ 树与 0-based
// 无分支树状数组的线性序列容器
#include "MaoTL/core/element_operations.hpp"
#include "MaoTL/core/object_pool.hpp"
#include "MaoTL/seq_container/bplus_tree/nodes.hpp"
#include "MaoTL/seq_container/fenwick_tree/func.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>
namespace maotl {
  using namespace bplustree;

  /// 动态序列，支持按下标访问、插入、删除以及双向遍历。
  /// 所有下标从 0 开始，区间统一使用半开形式 `[first, last)`。
  /// 调用者须满足各方法的下标和区间前置条件。调试版使用断言检查。
  ///
  /// 执行非空插入、删除、`clear()`、`bulk_load()` 或对容器赋值后，
  /// 请重新取得该容器的迭代器、元素引用、指针及分块 span。
  /// 移动容器后也应丢弃原容器的迭代器与视图。
  /// 仅修改元素值（例如通过 `operator[]` 或
  /// `write_range()`）可继续使用这些句柄。
  ///
  /// @tparam T 元素类型。节点使用预建数组存放元素，要求可默认构造。
  /// 按值插入和节点搬移还要求相应的移动操作，批量复制接口要求可复制赋值。
  /// @tparam LeafFanout 每个叶子的容量。至多 8 字节的平凡可复制类型默认
  /// 256，其他类型默认 128，以控制叶内移动开销。
  /// @tparam IndexType 存储下标、节点编号和子树计数的无符号类型。
  /// 选择能容纳序列总长度及节点编号的类型，节点编号还需避开保留的空节点哨兵。
  /// @tparam InternalFanout 每个内部节点的子节点容量。默认取叶容量和 64 的较小值。
  /// @code
  /// maotl::list<int> xs;
  /// xs.insert(0, {10, 20, 30});
  /// xs.insert(99, 1);  // {10, 99, 20, 30}
  /// xs.erase(2, 4);    // {10, 99}
  /// @endcode
  template <typename T,
            std::size_t LeafFanout =
                (sizeof(T) <= 8 && std::is_trivially_copyable_v<T>) ? 256 : 128,
            std::unsigned_integral IndexType = std::uint32_t,
            std::size_t InternalFanout = std::min<std::size_t>(LeafFanout, 64)>
  class list {
    static_assert(LeafFanout >= 2, "LeafFanout must be at least 2");
    static_assert(InternalFanout >= 2, "InternalFanout must be at least 2");
    static_assert(LeafFanout <= std::numeric_limits<IndexType>::max() / 2,
                  "LeafFanout is too large for IndexType");
    static_assert(InternalFanout <= std::numeric_limits<IndexType>::max() / 2,
                  "InternalFanout is too large for IndexType");

  public:
    using index_type = IndexType;

  private:
    static constexpr IndexType null_id = null_node_v<IndexType>;
    static constexpr IndexType leaf_merge_threshold =
        static_cast<IndexType>(LeafFanout * 3 / 10);
    static constexpr IndexType internal_merge_threshold =
        static_cast<IndexType>(InternalFanout * 3 / 10);
    using internal_node_t = internal_node<std::array<IndexType, InternalFanout>,
                                          InternalFanout, IndexType>;
    using leaf_node_t = leaf_node<T, LeafFanout, IndexType>;

    // 内部节点对象池：metadata 以 0-based 树状数组形式存储各子树元素总数
    object_pool<internal_node_t, IndexType> internal_pool;
    // 叶子节点对象池：存储实际元素及相邻叶子的双向链表索引
    object_pool<leaf_node_t, IndexType> leaf_pool;
    std::size_t height = 0;   // 树高（不含叶子层；0 表示 root 直接指向叶子）
    IndexType root = 0;       // 根节点在对应对象池中的下标
    IndexType first_leaf = 0; // 最左叶子节点下标，用于 O(1) begin()
    IndexType last_leaf = 0;  // 最右叶子节点下标，用于 O(1) --end()
#ifndef NDEBUG
    std::size_t generation =
        0; // 结构修改代数，用于 Debug 模式下检测失效迭代器（允许无符号回绕）
#endif

    // 将全局下标 `position` 映射为 `{leaf_id, offset}`，要求 `position <
    // size()`。 用于在叶子级操作时只做一次树查找。固定扇出时复杂度为 O(log N)。
    std::pair<IndexType, IndexType> locate_leaf(IndexType position) const {
      assert(position < size());
      IndexType node_id = root;
      for (std::size_t h = height; h > 0; --h) {
        auto [slot, prefix_sum] =
            maotl::fenwick::upper_bound_with_prefix<false>(
                std::span{internal_pool[node_id].metadata}, position);
        position = static_cast<IndexType>(position - prefix_sum);
        node_id = internal_pool[node_id].children[slot];
      }
      return {node_id, position};
    }

    // 查询内部池中非空节点 `index` 的子树元素总数。
    // 取最后一个有效子节点槽位的 Fenwick 前缀和。
    IndexType get_internal_weight(IndexType index) const {
      return fenwick::query(
          std::span{internal_pool[index].metadata},
          static_cast<std::size_t>(internal_pool[index].size) - 1);
    }

    IndexType split_internal_node(IndexType index);
    void insert_child_into_nonfull(IndexType node_id, std::size_t slot_id,
                                   IndexType left_weight,
                                   IndexType new_child_id,
                                   IndexType right_weight);
    IndexType handle_child_split(IndexType node_id,
                                 std::size_t selected_slot_id,
                                 IndexType left_weight, IndexType new_child_id,
                                 IndexType right_weight);
    IndexType insert(T object, IndexType position, IndexType node_id,
                     std::size_t height);
    std::vector<IndexType> insert_range(std::span<const T> values,
                                        IndexType position, IndexType node_id,
                                        std::size_t h);

    void remove_child_after_merge(IndexType node_id, std::size_t left_slot,
                                  IndexType new_left_weight);
    void update_two_weights(IndexType node_id, std::size_t left_slot,
                            IndexType left_weight, IndexType right_weight);
    void merge_leaf_nodes(IndexType left_id, IndexType right_id);
    void borrow_leaf_from_left(IndexType left_id, IndexType right_id);
    void borrow_leaf_from_right(IndexType left_id, IndexType right_id);
    void merge_internal_nodes(IndexType left_id, IndexType right_id);
    void borrow_internal_from_left(IndexType left_id, IndexType right_id);
    void borrow_internal_from_right(IndexType left_id, IndexType right_id);
    template <bool ChildIsLeaf>
    bool rebalance_child(IndexType node_id, std::size_t slot_id);
    template <bool ChildIsLeaf>
    void rebalance_if_needed(IndexType node_id, std::size_t slot_id);

    bool erase(IndexType position, IndexType node_id, std::size_t height);
    void destroy_subtree(IndexType node_id, std::size_t h);
    void remove_single_child(IndexType node_id, std::size_t slot_id);
    bool erase_range(IndexType first, IndexType last, IndexType node_id,
                     std::size_t h);

  public:
    template <bool IsConst> class iterator_impl;

    using iterator = iterator_impl<false>;      // 可变正向双向迭代器
    using const_iterator = iterator_impl<true>; // 只读正向双向迭代器
    using reverse_iterator = std::reverse_iterator<iterator>; // 可变反向迭代器
    using const_reverse_iterator =
        std::reverse_iterator<const_iterator>; // 只读反向迭代器

    /// 构造一个空序列，`size() == 0` 且 `begin() == end()`。
    /// 例如 `maotl::list<int> xs;`，随后可调用 `xs.insert(0, {1, 2});`。
    list() {
      root = leaf_pool.allocate(leaf_node_t{});
      first_leaf = root;
      last_leaf = root;
    }

    /// 返回首元素的可变双向迭代器，空序列返回 `end()`。
    /// 例如 `for (auto it = xs.begin(); it != xs.end(); ++it) { ++*it; }`。
    iterator begin() noexcept {
      if (empty()) {
        return end();
      }
      return iterator(this, first_leaf, 0);
    }

    /// 返回尾后可变迭代器，作为正向遍历的终点。
    /// 尾后位置不可解引用或递增。容器非空时可递减该迭代器以访问尾元素。
    iterator end() noexcept { return iterator(this, null_id, 0); }

    /// 返回首元素的只读双向迭代器，空序列返回 `end()`。
    /// 例如通过 `const auto& view = xs;` 调用 `view.begin()` 读取首元素。
    const_iterator begin() const noexcept {
      if (empty()) {
        return end();
      }
      return const_iterator(this, first_leaf, 0);
    }

    /// 返回尾后只读迭代器，供 `const` 容器的正向遍历比较。
    /// 例如 `it != view.end()`。递减前要求容器非空。
    const_iterator end() const noexcept {
      return const_iterator(this, null_id, 0);
    }

    /// 从任意容器对象显式取得只读首迭代器，空序列返回 `cend()`。
    /// 与 `cend()` 配对，例如 `std::find(xs.cbegin(), xs.cend(), 42)`。
    const_iterator cbegin() const noexcept { return begin(); }

    /// 从任意容器对象显式取得只读尾后迭代器。
    /// 用于比较遍历是否结束。访问最后一个元素前须确认非空并先递减迭代器。
    const_iterator cend() const noexcept { return end(); }

    /// 从尾元素开始反向遍历，可通过解引用修改元素，空序列返回 `rend()`。
    /// 例如 `for (auto it = xs.rbegin(); it != xs.rend(); ++it) { ++*it; }`。
    reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }

    /// 返回首元素之前的可变反向迭代器，作为反向遍历终点。
    /// 反向遍历递增迭代器，抵达 `rend()` 时结束。该位置不可解引用。
    reverse_iterator rend() noexcept { return reverse_iterator(begin()); }

    /// 返回指向尾元素的只读反向迭代器，空序列返回 `rend()`。
    /// 例如通过 `const auto& view = xs;` 调用 `view.rbegin()`。
    const_reverse_iterator rbegin() const noexcept {
      return const_reverse_iterator(end());
    }

    /// 返回首元素之前的只读反向迭代器。
    /// 可用 `it != view.rend()` 判断反向遍历是否继续。该位置不可解引用。
    const_reverse_iterator rend() const noexcept {
      return const_reverse_iterator(begin());
    }

    /// 从任意容器对象显式取得指向尾元素的只读反向迭代器。
    /// 与 `crend()` 配对使用，空序列返回 `crend()`。
    const_reverse_iterator crbegin() const noexcept { return rbegin(); }

    /// 从任意容器对象显式取得首元素之前的只读反向迭代器。
    /// 用 `xs.crbegin() == xs.crend()`
    /// 可判断反向范围是否为空。该位置不可解引用。
    const_reverse_iterator crend() const noexcept { return rend(); }

    /// 按序为每个非空叶子调用 `fn(std::span<T>)`。空序列调用零次。
    /// 每块内存连续，可原地修改元素。回调期间禁止对本容器做结构修改。
    /// 遍历 B 个叶子需要 O(B)，另计回调开销。
    /// 例如 `xs.for_each_chunk([](std::span<int> part) { for (int& x : part)
    /// ++x; });`。
    template <typename Fn> void for_each_chunk(Fn &&fn) {
      if (empty()) {
        return;
      }
      for (IndexType id = first_leaf; id != null_id; id = leaf_pool[id].next) {
        auto &leaf = leaf_pool[id];
        fn(std::span<T>(leaf.elements.data(), leaf.size));
      }
    }

    /// 按序为每个非空叶子调用 `fn(std::span<const T>)`。空序列调用零次。
    /// 回调期间禁止对本容器做结构修改。块边界由树的叶子分布决定。
    /// 例如 `view.for_each_chunk([&](std::span<const int> part) { count +=
    /// part.size(); });`。
    template <typename Fn> void for_each_chunk(Fn &&fn) const {
      if (empty()) {
        return;
      }
      for (IndexType id = first_leaf; id != null_id; id = leaf_pool[id].next) {
        const auto &leaf = leaf_pool[id];
        fn(std::span<const T>(leaf.elements.data(), leaf.size));
      }
    }

    /// 按序为区间内的连续切片调用 `fn(std::span<T>)`，切片可原地修改。
    /// 要求 `first <= last <=
    /// size()`。空区间调用零次，首尾切片可能只覆盖叶子的一部分。
    /// 回调期间禁止对本容器做结构修改。
    /// 固定扇出时定位和遍历 B 个切片需要 O(log N + B)，另计回调开销。
    /// 例如 `xs.for_each_chunk(1, 3, update);` 将下标 1、2 处的元素分块交给
    /// `update`。
    template <typename Fn>
    void for_each_chunk(IndexType first, IndexType last, Fn &&fn) {
      assert(first <= last && last <= size());
      if (first == last) {
        return;
      }
      auto [leaf_id, off] = locate_leaf(first);
      IndexType remaining = static_cast<IndexType>(last - first);
      while (remaining > 0) {
        auto &leaf = leaf_pool[leaf_id];
        const IndexType take = std::min<IndexType>(
            remaining, static_cast<IndexType>(leaf.size - off));
        fn(std::span<T>(leaf.elements.data() + off, take));
        remaining = static_cast<IndexType>(remaining - take);
        leaf_id = leaf.next;
        off = 0;
      }
    }

    /// 按序为区间内的连续切片调用 `fn(std::span<const T>)`。
    /// 要求 `first <= last <= size()`。空区间调用零次，回调期间禁止结构修改。
    /// 复杂度同可变区间重载。
    /// 例如 `view.for_each_chunk(0, 2, consume);` 将前两个元素分块交给
    /// `consume`。
    template <typename Fn>
    void for_each_chunk(IndexType first, IndexType last, Fn &&fn) const {
      assert(first <= last && last <= size());
      if (first == last) {
        return;
      }
      auto [leaf_id, off] = locate_leaf(first);
      IndexType remaining = static_cast<IndexType>(last - first);
      while (remaining > 0) {
        const auto &leaf = leaf_pool[leaf_id];
        const IndexType take = std::min<IndexType>(
            remaining, static_cast<IndexType>(leaf.size - off));
        fn(std::span<const T>(leaf.elements.data() + off, take));
        remaining = static_cast<IndexType>(remaining - take);
        leaf_id = leaf.next;
        off = 0;
      }
    }

    /// 依原序复制从 `first` 起的 `out.size()` 个元素到调用方提供的缓冲区。
    /// 要求 `first <= size()` 且 `out.size() <= size() -
    /// first`。缓冲区与容器存储须不重叠。 例如 `int out[2]; xs.read_range(1,
    /// std::span{out});` 读取下标 1 和 2 的元素。 空缓冲区允许 `first ==
    /// size()`。复制 K 个元素需要 O(log N + K)。
    void read_range(IndexType first, std::span<T> out) const {
      assert(out.size() <= static_cast<std::size_t>(size() - first));
      if (out.empty()) {
        return;
      }
      std::size_t dst_off = 0;
      for_each_chunk(first, static_cast<IndexType>(first + out.size()),
                     [&](std::span<const T> chunk) {
                       maotl::copy_elements(out.data() + dst_off, chunk.data(),
                                            chunk.size());
                       dst_off += chunk.size();
                     });
    }

    /// 将半开区间复制到独立的 `std::vector<T>`，要求 `first <= last <=
    /// size()`。 例如 `auto saved = xs.read_range(1, 3);` 复制下标 1、2
    /// 处的元素。 空区间返回空向量。复制 K 个元素需要 O(log N + K)。
    std::vector<T> read_range(IndexType first, IndexType last) const {
      assert(first <= last && last <= size());
      std::vector<T> result(static_cast<std::size_t>(last - first));
      read_range(first, std::span<T>{result});
      return result;
    }

    /// 用 `values` 依次覆盖从 `first` 起的同等数量元素，保留长度和现有迭代器。
    /// 要求 `first <= size()` 且 `values.size() <= size() -
    /// first`，输入与容器存储须不重叠。 例如 `const int patch[]{7, 8};
    /// xs.write_range(1, std::span{patch});`。 空输入允许 `first ==
    /// size()`。复制 K 个元素需要 O(log N + K)。
    void write_range(IndexType first, std::span<const T> values) {
      assert(values.size() <= static_cast<std::size_t>(size() - first));
      if (values.empty()) {
        return;
      }
      std::size_t src_off = 0;
      for_each_chunk(first, static_cast<IndexType>(first + values.size()),
                     [&](std::span<T> chunk) {
                       maotl::copy_elements(
                           chunk.data(), values.data() + src_off, chunk.size());
                       src_off += chunk.size();
                     });
    }

    /// 使用花括号提供覆盖值，例如 `xs.write_range(1, {7, 8});`。
    /// 示例更新下标 1、2
    /// 处的元素，要求至少有三个元素。保留序列长度和现有迭代器。
    /// 前置条件和复杂度同 span 重载。
    void write_range(IndexType first, std::initializer_list<T> values) {
      write_range(first, std::span<const T>{values.begin(), values.size()});
    }

    /// 返回当前元素数，类型为 `index_type`。固定内部扇出时复杂度为 O(1)。
    /// 可用 `xs.size()` 指定尾部插入位置，或作为半开区间的排除端点。
    IndexType size() const {
      if (height == 0) {
        return leaf_pool[root].size;
      }
      return get_internal_weight(root);
    }

    /// 元素数为零时返回 `true`，复杂度同 `size()`。
    /// 例如 `if (!xs.empty()) { use(xs[0]); }` 先检查再访问首元素。
    bool empty() const { return size() == 0; }

    /// 返回根到叶子的边数，O(1)。空序列和根即叶子的序列均返回 0。
    /// 可在批量构建或更新后调用 `xs.tree_height()` 检查树的层数。
    std::size_t tree_height() const noexcept { return height; }

    /// 移除全部元素并将树高重置为 0。所有已有迭代器、元素引用及视图失效。
    /// 例如 `xs.clear(); xs.insert(0, {1, 2});` 可从空序列重新开始。
    void clear() {
#ifndef NDEBUG
      ++generation;
#endif
      internal_pool = object_pool<internal_node_t, IndexType>{};
      leaf_pool = object_pool<leaf_node_t, IndexType>{};
      height = 0;
      root = leaf_pool.allocate(leaf_node_t{});
      first_leaf = root;
      last_leaf = root;
    }

    /// 按 `values` 的原始顺序复制元素，自底向上构建新树并替换整个序列。
    /// 输入应来自独立缓冲区。空输入清空序列，原迭代器、元素引用及视图均失效。
    /// 例如 `const int data[]{3, 1, 2}; xs.bulk_load(std::span{data});`
    /// 得到 `{3, 1, 2}`。固定扇出时，构建 N 个元素需要 O(N)，另需释放旧树。
    void bulk_load(std::span<const T> values);

    /// 移除下标 `position` 的元素，要求 `position < size()`。
    /// 后续元素下标减 1，其相对顺序保留。原迭代器、元素引用及视图失效。
    /// 例如 `xs.erase(0);` 删除非空序列的首元素。固定扇出时复杂度为 O(log N)。
    void erase(IndexType position);

    /// 移除半开区间 `[first, last)`，要求 `first <= last <= size()`。
    /// 例如 `xs.erase(1, 3);` 删除下标 1、2 处的元素，后续元素向前补齐。
    /// 空区间无需修改容器。非空删除使原迭代器、元素引用及视图失效。
    /// 完整覆盖的子树可整棵回收，边界子树按需重平衡。
    void erase(IndexType first, IndexType last);

    /// 从 `position` 起删除 `count` 个元素，等价于 `erase(position, position +
    /// count)`。 要求 `position <= size()` 且 `count <= size() - position`。
    /// 例如 `xs.erase_count(1, 2);` 删除下标 1、2 处的元素。
    /// 删除零个元素无需修改容器，非空删除使原迭代器、元素引用及视图失效。
    void erase_count(IndexType position, IndexType count) {
      assert(position <= size() && count <= size() - position);
      erase(position, static_cast<IndexType>(position + count));
    }

    /// 按值接收 `object` 并在下标 `position` 处插入，要求 `position <=
    /// size()`。 例如 `xs.insert(42, 0);` 插入到开头，`xs.insert(42,
    /// xs.size());` 追加到尾部。 插入点原有元素及其后续元素下标加
    /// 1。原迭代器、元素引用及视图失效。 固定扇出时复杂度为 O(log N)。
    void insert(T object, IndexType position);

    /// 将 `values` 按原序复制到下标 `position`，其后的原有元素随之右移。
    /// 要求 `position <= size()`，输入须来自独立缓冲区。传入 `size()`
    /// 可追加整段。 例如 `const int data[]{7, 8}; xs.insert(0,
    /// std::span{data});`。
    /// 空输入无需修改容器，非空插入使原迭代器、元素引用及视图失效。
    void insert(IndexType position, std::span<const T> values);

    /// 使用花括号提供一组插入值。例如 `xs.insert(1, {7, 8});`
    /// 将 7、8 插入到下标 1。原序列仅有一个元素时，这次调用将追加到尾部。
    /// 位置前置条件、空输入行为和失效规则同 span 重载。
    void insert(IndexType position, std::initializer_list<T> values) {
      insert(position, std::span<const T>{values.begin(), values.size()});
    }

    /// 返回下标 `position` 处的可变引用，要求 `position < size()`。
    /// 例如 `xs[0] = 42;` 修改非空序列的首元素。固定扇出时访问为 O(log N)。
    T &operator[](IndexType position) {
      assert(position < size());
      IndexType node_id = root;
      for (std::size_t h = height; h > 0; --h) {
        auto [slot, prefix_sum] =
            maotl::fenwick::upper_bound_with_prefix<false>(
                std::span{internal_pool[node_id].metadata}, position);
        position = static_cast<IndexType>(position - prefix_sum);
        node_id = internal_pool[node_id].children[slot];
      }
      return leaf_pool[node_id].elements[position];
    }

    /// 返回下标 `position` 处的只读引用，要求 `position < size()`。
    /// 例如 `const auto& view = xs; const int& first = view[0];`。
    /// 固定扇出时访问为 O(log N)，引用遵循容器的结构修改失效规则。
    const T &operator[](IndexType position) const {
      assert(position < size());
      IndexType node_id = root;
      for (std::size_t h = height; h > 0; --h) {
        auto [slot, prefix_sum] =
            maotl::fenwick::upper_bound_with_prefix<false>(
                std::span{internal_pool[node_id].metadata}, position);
        position = static_cast<IndexType>(position - prefix_sum);
        node_id = internal_pool[node_id].children[slot];
      }
      return leaf_pool[node_id].elements[position];
    }
  };

  // 保存 size_t 对象下标，序列自身的索引使用 list 的默认类型。
  using index_list = list<std::size_t>;
} // namespace maotl

#include "MaoTL/seq_container/list/iterator.hpp"
#include "MaoTL/seq_container/list/insert.hpp"
#include "MaoTL/seq_container/list/bulk_insert.hpp"
#include "MaoTL/seq_container/list/rebalance.hpp" // IWYU pragma: keep
#include "MaoTL/seq_container/list/erase.hpp"
