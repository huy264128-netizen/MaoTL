#pragma once
#include "MaoTL/seq_container/list.hpp"
#include <ranges>

namespace maotl {
  // 合并一对子节点后，清理父节点 `node_id` 的槽位和计数。
  // `left_slot` 为合并后保留的左槽，`new_left_weight` 为合并后的元素数。
  // 移除紧随其后的右槽。右子节点的回收由合并操作完成。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::remove_child_after_merge(
      IndexType node_id, std::size_t left_slot, IndexType new_left_weight) {
    auto &node = internal_pool[node_id];
    fenwick::decode(std::span{node.metadata});
    node.metadata[left_slot] = new_left_weight;
    const std::size_t move_n =
        static_cast<std::size_t>(node.size) - (left_slot + 2);
    if (move_n > 0) {
      std::memmove(node.children.data() + left_slot + 1,
                   node.children.data() + left_slot + 2,
                   move_n * sizeof(IndexType));
      std::memmove(node.metadata.data() + left_slot + 1,
                   node.metadata.data() + left_slot + 2,
                   move_n * sizeof(IndexType));
    }
    node.size--;
    node.metadata[node.size] = 0;
    fenwick::encode(std::span{node.metadata});
  }

  // 在借位后同步父节点 `node_id` 中相邻子树的计数。
  // 从 `left_slot` 起分别写入左右子树调整后的 `left_weight` 和
  // `right_weight`。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::update_two_weights(
      IndexType node_id, std::size_t left_slot, IndexType left_weight,
      IndexType right_weight) {
    auto &meta = internal_pool[node_id].metadata;
    fenwick::set(std::span{meta}, left_weight, left_slot);
    fenwick::set(std::span{meta}, right_weight, left_slot + 1);
  }

  // 将相邻右叶子 `right_id` 的元素顺序追加到左叶子 `left_id`。
  // 要求两叶子的元素数之和不超过叶子容量。更新叶子链表并将右叶子归还对象池，
  // 调用方随后移除父节点的右槽并更新左槽权重。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::merge_leaf_nodes(
      IndexType left_id, IndexType right_id) {
    auto &left = leaf_pool[left_id];
    auto &right = leaf_pool[right_id];
    maotl::move_elements(left.elements.data() + left.size,
                         right.elements.data(), right.size);
    left.size = static_cast<IndexType>(left.size + right.size);

    IndexType next_id = right.next;
    left.next = next_id;
    if (next_id != null_id) {
      leaf_pool[next_id].prev = left_id;
    } else {
      last_leaf = left_id;
    }
    leaf_pool.deallocate(right_id);
  }

  // 重新分配一对相邻叶子的元素。要求左侧至少比右侧多两个元素。
  // 将数量差的一半从左叶子末尾移到右叶子开头，由调用方同步父节点权重。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::borrow_leaf_from_left(
      IndexType left_id, IndexType right_id) {
    auto &left = leaf_pool[left_id];
    auto &right = leaf_pool[right_id];
    const IndexType move_count =
        static_cast<IndexType>((left.size - right.size) / 2);
    assert(move_count > 0);

    maotl::shift_elements_right(right.elements.data(), 0, right.size,
                                move_count);
    const std::size_t src_begin = left.size - move_count;
    maotl::move_elements(right.elements.data(),
                         left.elements.data() + src_begin, move_count);
    if constexpr (!std::is_trivially_destructible_v<T>) {
      for (std::size_t i :
           std::views::iota(src_begin, static_cast<std::size_t>(left.size))) {
        left.elements[i] = T{};
      }
    }
    left.size = static_cast<IndexType>(left.size - move_count);
    right.size = static_cast<IndexType>(right.size + move_count);
  }

  // 重新分配一对相邻叶子的元素。要求右侧至少比左侧多两个元素。
  // 将数量差的一半从右叶子开头移到左叶子末尾，由调用方同步父节点权重。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::borrow_leaf_from_right(
      IndexType left_id, IndexType right_id) {
    auto &left = leaf_pool[left_id];
    auto &right = leaf_pool[right_id];
    const IndexType move_count =
        static_cast<IndexType>((right.size - left.size) / 2);
    assert(move_count > 0);

    maotl::move_elements(left.elements.data() + left.size,
                         right.elements.data(), move_count);
    const std::size_t remain = right.size - move_count;
    maotl::shift_elements_left(right.elements.data(), move_count, remain,
                               move_count);
    if constexpr (!std::is_trivially_destructible_v<T>) {
      for (std::size_t i :
           std::views::iota(remain, static_cast<std::size_t>(right.size))) {
        right.elements[i] = T{};
      }
    }
    left.size = static_cast<IndexType>(left.size + move_count);
    right.size = static_cast<IndexType>(right.size - move_count);
  }

  // 将相邻右内部节点的子节点和权重追加到左内部节点，并回收右内部节点。
  // 要求合并后的子节点数不超过内部节点容量。调用方随后更新父节点的槽位和权重。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::merge_internal_nodes(
      IndexType left_id, IndexType right_id) {
    auto &left = internal_pool[left_id];
    auto &right = internal_pool[right_id];

    fenwick::decode(std::span{left.metadata});
    fenwick::decode(std::span{right.metadata});

    std::memcpy(left.metadata.data() + left.size, right.metadata.data(),
                right.size * sizeof(IndexType));
    std::memcpy(left.children.data() + left.size, right.children.data(),
                right.size * sizeof(IndexType));
    left.size = static_cast<IndexType>(left.size + right.size);

    fenwick::encode(std::span{left.metadata});
    internal_pool.deallocate(right_id);
  }

  // 在两个相邻内部节点间借位。要求左侧至少比右侧多两个子节点。
  // 将数量差的一半连同权重从左侧末尾移到右侧开头，再由调用方同步父节点权重。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void
  list<T, LeafFanout, IndexType, InternalFanout>::borrow_internal_from_left(
      IndexType left_id, IndexType right_id) {
    auto &left = internal_pool[left_id];
    auto &right = internal_pool[right_id];
    const IndexType move_count =
        static_cast<IndexType>((left.size - right.size) / 2);
    assert(move_count > 0);

    fenwick::decode(std::span{left.metadata});
    fenwick::decode(std::span{right.metadata});

    std::memmove(right.metadata.data() + move_count, right.metadata.data(),
                 right.size * sizeof(IndexType));
    std::memmove(right.children.data() + move_count, right.children.data(),
                 right.size * sizeof(IndexType));

    const std::size_t src_begin = left.size - move_count;
    std::memcpy(right.metadata.data(), left.metadata.data() + src_begin,
                move_count * sizeof(IndexType));
    std::memcpy(right.children.data(), left.children.data() + src_begin,
                move_count * sizeof(IndexType));
    std::memset(left.metadata.data() + src_begin, 0,
                move_count * sizeof(IndexType));

    left.size = static_cast<IndexType>(left.size - move_count);
    right.size = static_cast<IndexType>(right.size + move_count);

    fenwick::encode(std::span{left.metadata});
    fenwick::encode(std::span{right.metadata});
  }

  // 在两个相邻内部节点间借位。要求右侧至少比左侧多两个子节点。
  // 将数量差的一半连同权重从右侧开头移到左侧末尾，再由调用方同步父节点权重。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void
  list<T, LeafFanout, IndexType, InternalFanout>::borrow_internal_from_right(
      IndexType left_id, IndexType right_id) {
    auto &left = internal_pool[left_id];
    auto &right = internal_pool[right_id];
    const IndexType move_count =
        static_cast<IndexType>((right.size - left.size) / 2);
    assert(move_count > 0);

    fenwick::decode(std::span{left.metadata});
    fenwick::decode(std::span{right.metadata});

    std::memcpy(left.metadata.data() + left.size, right.metadata.data(),
                move_count * sizeof(IndexType));
    std::memcpy(left.children.data() + left.size, right.children.data(),
                move_count * sizeof(IndexType));

    const std::size_t remain = right.size - move_count;
    std::memmove(right.metadata.data(), right.metadata.data() + move_count,
                 remain * sizeof(IndexType));
    std::memmove(right.children.data(), right.children.data() + move_count,
                 remain * sizeof(IndexType));
    std::memset(right.metadata.data() + remain, 0,
                move_count * sizeof(IndexType));

    left.size = static_cast<IndexType>(left.size + move_count);
    right.size = static_cast<IndexType>(right.size - move_count);

    fenwick::encode(std::span{left.metadata});
    fenwick::encode(std::span{right.metadata});
  }

  // 处理内部节点 `node_id` 中 `slot_id` 处的欠载子节点。
  // `ChildIsLeaf` 指明子节点来自叶子池还是内部池。优先合并，其次借位，
  // 同时同步父节点计数。合并导致父节点欠载时返回 `true`，供上一层重平衡。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  template <bool ChildIsLeaf>
  bool list<T, LeafFanout, IndexType, InternalFanout>::rebalance_child(
      IndexType node_id, std::size_t slot_id) {
    constexpr std::size_t child_cap =
        ChildIsLeaf ? LeafFanout : InternalFanout;
    auto &parent = internal_pool[node_id];
    const IndexType child_id = parent.children[slot_id];

    auto child_size = [&](IndexType id) -> IndexType {
      if constexpr (ChildIsLeaf) {
        return leaf_pool[id].size;
      } else {
        return internal_pool[id].size;
      }
    };
    auto child_weight = [&](IndexType id) -> IndexType {
      if constexpr (ChildIsLeaf) {
        return leaf_pool[id].size;
      } else {
        return get_internal_weight(id);
      }
    };

    if (parent.size == 1) {
      if (child_size(child_id) == 0) {
        if constexpr (ChildIsLeaf) {
          const IndexType prev_id = leaf_pool[child_id].prev;
          const IndexType next_id = leaf_pool[child_id].next;
          if (prev_id != null_id) {
            leaf_pool[prev_id].next = next_id;
          } else {
            first_leaf = next_id;
          }
          if (next_id != null_id) {
            leaf_pool[next_id].prev = prev_id;
          } else {
            last_leaf = prev_id;
          }
          leaf_pool.deallocate(child_id);
        } else {
          internal_pool.deallocate(child_id);
        }
        parent.size = 0;
        std::memset(parent.metadata.data(), 0,
                    InternalFanout * sizeof(IndexType));
        return true;
      }
      fenwick::set(std::span{parent.metadata}, child_weight(child_id), 0);
      return false;
    }

    const IndexType cur_size = child_size(child_id);
    const bool has_left = slot_id > 0;
    const bool has_right = slot_id + 1 < parent.size;

    // 1. 优先尝试与左兄弟合并
    if (has_left) {
      const IndexType left_id = parent.children[slot_id - 1];
      if (static_cast<std::size_t>(child_size(left_id)) + cur_size <=
          child_cap) {
        if constexpr (ChildIsLeaf) {
          merge_leaf_nodes(left_id, child_id);
        } else {
          merge_internal_nodes(left_id, child_id);
        }
        remove_child_after_merge(node_id, slot_id - 1, child_weight(left_id));
        return internal_pool[node_id].size <= internal_merge_threshold;
      }
    }

    // 2. 尝试与右兄弟合并
    if (has_right) {
      const IndexType right_id = parent.children[slot_id + 1];
      if (static_cast<std::size_t>(cur_size) + child_size(right_id) <=
          child_cap) {
        if constexpr (ChildIsLeaf) {
          merge_leaf_nodes(child_id, right_id);
        } else {
          merge_internal_nodes(child_id, right_id);
        }
        remove_child_after_merge(node_id, slot_id, child_weight(child_id));
        return internal_pool[node_id].size <= internal_merge_threshold;
      }
    }

    // 3. 两侧均不可合并时，向兄弟借位重分布（两节点均恢复至高于对应阈值）
    if (has_left) {
      const IndexType left_id = parent.children[slot_id - 1];
      if constexpr (ChildIsLeaf) {
        borrow_leaf_from_left(left_id, child_id);
      } else {
        borrow_internal_from_left(left_id, child_id);
      }
      update_two_weights(node_id, slot_id - 1, child_weight(left_id),
                         child_weight(child_id));
    } else {
      const IndexType right_id = parent.children[slot_id + 1];
      if constexpr (ChildIsLeaf) {
        borrow_leaf_from_right(child_id, right_id);
      } else {
        borrow_internal_from_right(child_id, right_id);
      }
      update_two_weights(node_id, slot_id, child_weight(child_id),
                         child_weight(right_id));
    }
    return false;
  }

  // 区间删除后检查父节点 `node_id` 在 `slot_id` 处保留的边界子节点。
  // 按 `ChildIsLeaf`
  // 选择节点池和欠载阈值。若发生合并，继续检查合并结果所在槽位，
  // 直到该位置无需重平衡或父节点只剩一个子节点。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  template <bool ChildIsLeaf>
  void list<T, LeafFanout, IndexType, InternalFanout>::rebalance_if_needed(
      IndexType node_id, std::size_t slot_id) {
    constexpr IndexType thresh =
        ChildIsLeaf ? leaf_merge_threshold : internal_merge_threshold;
    auto csize = [&](IndexType cid) -> IndexType {
      if constexpr (ChildIsLeaf) {
        return leaf_pool[cid].size;
      } else {
        return internal_pool[cid].size;
      }
    };
    while (internal_pool[node_id].size >= 2 &&
           slot_id < internal_pool[node_id].size &&
           csize(internal_pool[node_id].children[slot_id]) <= thresh) {
      const IndexType before_sz = internal_pool[node_id].size;
      rebalance_child<ChildIsLeaf>(node_id, slot_id);
      if (internal_pool[node_id].size < before_sz && slot_id > 0 &&
          slot_id >= internal_pool[node_id].size) {
        --slot_id;
      }
      // 若与左兄弟合并，合并结果落在 slot_id - 1；若与右兄弟合并，落在
      // slot_id
      if (internal_pool[node_id].size < before_sz && slot_id > 0 &&
          csize(internal_pool[node_id].children[slot_id - 1]) <= thresh) {
        --slot_id;
      }
    }
  }
} // namespace maotl
