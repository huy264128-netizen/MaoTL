#pragma once
#include "MaoTL/seq_container/list.hpp"
#include <memory>

namespace maotl {
  // 双向迭代器实现：沿叶子节点的双向链表均摊 O(1) 遍历，IsConst
  // 控制是否为只读迭代器
  template <typename T, std::size_t LeafFanout, std::unsigned_integral IndexType,
            std::size_t InternalFanout>
  template <bool IsConst>
  class list<T, LeafFanout, IndexType, InternalFanout>::iterator_impl {
    friend class list;
    friend class iterator_impl<!IsConst>;

    // 指向所属容器的指针类型（const 或非 const）
    using seq_ptr = std::conditional_t<IsConst, const list *, list *>;

    seq_ptr seq = nullptr; // 所属 list 容器指针（默认构造时为空）
    IndexType leaf_id =
        null_id;          // 当前所在叶子节点下标（null_id 表示尾后 end()）
    IndexType offset = 0; // 当前元素在叶子节点 elements 数组中的偏移
#ifndef NDEBUG
    std::size_t generation = 0; // 创建时的容器代数，用于检测失效迭代器
#endif

    // 在解引用、移动或比较前检查迭代器已绑定，且调试版代数与容器相符。
    // 具体操作仍需检查当前位置是否允许解引用或移动。
    void assert_valid() const noexcept {
      assert(seq != nullptr);
      assert(generation == seq->generation);
    }

    // 由容器创建迭代器并记录调试版代数。对元素位置传入叶子编号及叶内偏移，
    // 对尾后位置传入 `null_id` 和偏移 0。
    iterator_impl(seq_ptr s, IndexType leaf, IndexType off) noexcept
        : seq(s), leaf_id(leaf), offset(off)
#ifndef NDEBUG
          ,
          generation(s ? s->generation : 0)
#endif
    {
    }

  public:
    using iterator_category =
        std::bidirectional_iterator_tag; // 传统迭代器类别标签
    using iterator_concept =
        std::bidirectional_iterator_tag;    // C++20 范围迭代器概念标签
    using value_type = T;                   // 元素值类型
    using difference_type = std::ptrdiff_t; // 迭代器差值类型
    using pointer =
        std::conditional_t<IsConst, const T *, T *>; // 元素指针类型
    using reference =
        std::conditional_t<IsConst, const T &, T &>; // 元素引用类型

    /// 构造未绑定容器的迭代器，例如 `list<int>::iterator it{};`。
    /// 可赋值为 `xs.begin()` 后再用于遍历。两个默认构造的同类型迭代器相等。
    iterator_impl() = default;

    /// 将可变迭代器转换为指向同一位置的只读迭代器。
    /// 例如 `list<int>::const_iterator it =
    /// xs.begin();`。转换沿用源迭代器的有效期。
    template <bool OtherConst>
      requires(IsConst && !OtherConst)
    iterator_impl(const iterator_impl<OtherConst> &other) noexcept
        : seq(other.seq), leaf_id(other.leaf_id), offset(other.offset)
#ifndef NDEBUG
          ,
          generation(other.generation)
#endif
    {
    }

    /// 返回当前位置的元素引用。要求迭代器有效且指向元素。
    /// 例如 `*xs.begin() = 42;` 修改非空序列的首元素。只读迭代器返回 `const
    /// T&`。
    reference operator*() const noexcept {
      assert_valid();
      assert(leaf_id != null_id);
      return seq->leaf_pool[leaf_id].elements[offset];
    }

    /// 返回当前元素的地址，适用于 `it->member`。
    /// 前置条件同 `operator*()`，指针的有效期与元素引用相同。
    pointer operator->() const noexcept { return std::addressof(**this); }

    /// 将有效且指向元素的迭代器移到下一位置，返回迭代器自身。
    /// 递增尾元素的迭代器得到 `end()`。例如 `++it;`。
    iterator_impl &operator++() noexcept {
      assert_valid();
      assert(leaf_id != null_id);
      ++offset;
      if (offset == seq->leaf_pool[leaf_id].size) {
        leaf_id = seq->leaf_pool[leaf_id].next;
        offset = 0;
      }
      return *this;
    }

    /// 将迭代器移到下一位置并返回移动前的副本，前置条件同前置递增。
    /// 例如 `auto value = *it++;` 读取当前位置后继续遍历。
    iterator_impl operator++(int) noexcept {
      iterator_impl tmp = *this;
      ++(*this);
      return tmp;
    }

    /// 将迭代器移到前一位置并返回迭代器自身。
    /// 要求迭代器有效且位于首元素之后。`auto it = xs.end(); --it;`
    /// 可在非空序列上取得尾元素的迭代器。
    iterator_impl &operator--() noexcept {
      assert_valid();
      if (leaf_id == null_id) {
        leaf_id = seq->last_leaf;
        assert(seq->leaf_pool[leaf_id].size > 0);
        offset = static_cast<IndexType>(seq->leaf_pool[leaf_id].size - 1);
      } else if (offset > 0) {
        --offset;
      } else {
        leaf_id = seq->leaf_pool[leaf_id].prev;
        assert(leaf_id != null_id);
        offset = static_cast<IndexType>(seq->leaf_pool[leaf_id].size - 1);
      }
      return *this;
    }

    /// 将迭代器移到前一位置并返回移动前的副本，前置条件同前置递减。
    /// 例如 `auto old = it--;` 保留原位置并回退一步。
    iterator_impl operator--(int) noexcept {
      iterator_impl tmp = *this;
      --(*this);
      return tmp;
    }

    /// 比较迭代器所绑定的容器和位置，支持与只读迭代器混合比较。
    /// 已绑定容器的参数必须有效。例如 `it != xs.cend()` 可用作遍历条件。
    template <bool OtherConst>
    bool operator==(const iterator_impl<OtherConst> &other) const noexcept {
      if (seq != nullptr) {
        assert_valid();
      }
      if (other.seq != nullptr) {
        other.assert_valid();
      }
      return seq == other.seq && leaf_id == other.leaf_id &&
             offset == other.offset;
    }
  };
} // namespace maotl
