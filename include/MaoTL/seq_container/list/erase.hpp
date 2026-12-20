#pragma once
#include "MaoTL/seq_container/list.hpp"
#include <ranges>

namespace maotl {
  // 递归删除子树 `node_id`（高度 `height`）内偏移为 `position` 的有效元素。
  // 回溯时更新权重并处理欠载。返回 `true` 表示调用方需要对当前子树做重平衡。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  bool list<T, LeafFanout, IndexType, InternalFanout>::erase(
      IndexType position, IndexType node_id, std::size_t height) {
    if (height > 1) {
      auto [selected_slot_id, prefix_sum] =
          maotl::fenwick::upper_bound_with_prefix<false>(
              std::span{internal_pool[node_id].metadata}, position);
      IndexType selected_node_id =
          internal_pool[node_id].children[selected_slot_id];
      if (erase(static_cast<IndexType>(position - prefix_sum),
                selected_node_id, height - 1)) {
        return rebalance_child<false>(node_id, selected_slot_id);
      }
      fenwick::add(std::span{internal_pool[node_id].metadata},
                   static_cast<IndexType>(-1), selected_slot_id);
      return false;
    } else if (height) {
      auto [selected_slot_id, prefix_sum] =
          maotl::fenwick::upper_bound_with_prefix<false>(
              std::span{internal_pool[node_id].metadata}, position);
      IndexType selected_node_id =
          internal_pool[node_id].children[selected_slot_id];
      if (erase(static_cast<IndexType>(position - prefix_sum),
                selected_node_id, 0)) {
        return rebalance_child<true>(node_id, selected_slot_id);
      }
      fenwick::add(std::span{internal_pool[node_id].metadata},
                   static_cast<IndexType>(-1), selected_slot_id);
      return false;
    } else {
      auto &leaf = leaf_pool[node_id];
      maotl::shift_elements_left(leaf.elements.data(),
                                 static_cast<std::size_t>(position) + 1,
                                 leaf.size - position - 1, 1);
      leaf.size--;
      if constexpr (!std::is_trivially_destructible_v<T>) {
        leaf.elements[leaf.size] = T{};
      }
      return leaf.size <= leaf_merge_threshold;
    }
  }

  // 递归回收节点 `node_id`（高度 `h`）以及全部后代，摘除对应的叶子链表片段。
  // 用于整棵子树被删除区间覆盖的场景。调用方负责清理父节点中的对应槽位。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::destroy_subtree(
      IndexType node_id, std::size_t h) {
    if (h == 0) {
      const IndexType prev_id = leaf_pool[node_id].prev;
      const IndexType next_id = leaf_pool[node_id].next;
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
      leaf_pool.deallocate(node_id);
      return;
    }
    const IndexType child_count = internal_pool[node_id].size;
    for (std::size_t i = 0; i < static_cast<std::size_t>(child_count); ++i) {
      destroy_subtree(internal_pool[node_id].children[i], h - 1);
    }
    internal_pool.deallocate(node_id);
  }

  // 子树回收后移除内部节点 `node_id` 的有效槽位 `slot_id`。
  // 后续子节点和权重前移一位，再重新编码权重索引。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::remove_single_child(
      IndexType node_id, std::size_t slot_id) {
    auto &node = internal_pool[node_id];
    fenwick::decode(std::span{node.metadata});
    const std::size_t move_n =
        static_cast<std::size_t>(node.size) - (slot_id + 1);
    if (move_n > 0) {
      std::memmove(node.children.data() + slot_id,
                   node.children.data() + slot_id + 1,
                   move_n * sizeof(IndexType));
      std::memmove(node.metadata.data() + slot_id,
                   node.metadata.data() + slot_id + 1,
                   move_n * sizeof(IndexType));
    }
    node.size--;
    node.metadata[node.size] = 0;
    fenwick::encode(std::span{node.metadata});
  }

  // 删除子树 `node_id`（高度 `h`）内的非空局部区间 `[first, last)`。
  // 要求 `last`
  // 不超过子树元素数。完整覆盖的子树直接回收，保留的边界子树按需重平衡。 返回
  // `true` 表示调用方需要对当前子树做重平衡。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  bool list<T, LeafFanout, IndexType, InternalFanout>::erase_range(
      IndexType first, IndexType last, IndexType node_id, std::size_t h) {
    assert(first < last);
    if (h == 0) {
      auto &leaf = leaf_pool[node_id];
      const IndexType removed = static_cast<IndexType>(last - first);
      maotl::shift_elements_left(leaf.elements.data(), last, leaf.size - last,
                                 removed);
      const IndexType old_size = leaf.size;
      leaf.size = static_cast<IndexType>(leaf.size - removed);
      if constexpr (!std::is_trivially_destructible_v<T>) {
        for (std::size_t i :
             std::views::iota(static_cast<std::size_t>(leaf.size),
                              static_cast<std::size_t>(old_size))) {
          leaf.elements[i] = T{};
        }
      }
      return leaf.size <= leaf_merge_threshold;
    }

    auto [start_slot, start_prefix] =
        maotl::fenwick::upper_bound_with_prefix<false>(
            std::span{internal_pool[node_id].metadata}, first);
    auto [end_slot, end_prefix] =
        maotl::fenwick::upper_bound_with_prefix<false>(
            std::span{internal_pool[node_id].metadata},
            static_cast<IndexType>(last - 1));

    const IndexType removed = static_cast<IndexType>(last - first);

    if (start_slot == end_slot) {
      const IndexType child_id = internal_pool[node_id].children[start_slot];
      const IndexType child_w = fenwick::get(
          std::span{internal_pool[node_id].metadata}, start_slot);
      if (removed == child_w) {
        destroy_subtree(child_id, h - 1);
        remove_single_child(node_id, start_slot);
        return internal_pool[node_id].size <= internal_merge_threshold;
      }
      const bool underflow = erase_range(
          static_cast<IndexType>(first - start_prefix),
          static_cast<IndexType>(last - start_prefix), child_id, h - 1);
      if (underflow) {
        return h == 1 ? rebalance_child<true>(node_id, start_slot)
                      : rebalance_child<false>(node_id, start_slot);
      }
      fenwick::add(std::span{internal_pool[node_id].metadata},
                   static_cast<IndexType>(-removed), start_slot);
      return false;
    }

    // 跨多个子节点：先解码当前节点权重以便一次性裁剪中间整棵子树
    fenwick::decode(std::span{internal_pool[node_id].metadata});

    const IndexType start_w = internal_pool[node_id].metadata[start_slot];
    const IndexType end_w = internal_pool[node_id].metadata[end_slot];
    const IndexType start_local =
        static_cast<IndexType>(first - start_prefix);
    const IndexType end_local = static_cast<IndexType>(last - end_prefix);

    const bool prune_start = (start_local == 0);
    const bool prune_end = (end_local == end_w);

    const IndexType start_child_id =
        internal_pool[node_id].children[start_slot];
    const IndexType end_child_id = internal_pool[node_id].children[end_slot];

    // 1. 处理左边界子节点
    if (prune_start) {
      destroy_subtree(start_child_id, h - 1);
    } else {
      erase_range(start_local, start_w, start_child_id, h - 1);
    }

    // 2. 整棵裁剪并回收所有完全覆盖的中间子树
    for (std::size_t s = start_slot + 1; s < end_slot; ++s) {
      destroy_subtree(internal_pool[node_id].children[s], h - 1);
    }

    // 3. 处理右边界子节点
    if (prune_end) {
      destroy_subtree(end_child_id, h - 1);
    } else {
      erase_range(0, end_local, end_child_id, h - 1);
    }

    // 4. 紧凑回填父节点的 children 与 metadata 并重新编码 Fenwick
    auto &node = internal_pool[node_id];
    const std::size_t first_removed =
        prune_start ? start_slot : start_slot + 1;
    const std::size_t first_kept_after = prune_end ? end_slot + 1 : end_slot;

    if (!prune_start) {
      node.metadata[start_slot] = start_local;
    }
    if (!prune_end) {
      node.metadata[end_slot] = static_cast<IndexType>(end_w - end_local);
    }

    const std::size_t tail_count =
        static_cast<std::size_t>(node.size) - first_kept_after;
    if (first_removed != first_kept_after) {
      if (tail_count > 0) {
        std::memmove(node.children.data() + first_removed,
                     node.children.data() + first_kept_after,
                     tail_count * sizeof(IndexType));
        std::memmove(node.metadata.data() + first_removed,
                     node.metadata.data() + first_kept_after,
                     tail_count * sizeof(IndexType));
      }
      const std::size_t new_size = first_removed + tail_count;
      std::memset(node.metadata.data() + new_size, 0,
                  (static_cast<std::size_t>(node.size) - new_size) *
                      sizeof(IndexType));
      node.size = static_cast<IndexType>(new_size);
    }
    fenwick::encode(std::span{node.metadata});

    // 5. 对保留下来的左/右边界子节点执行必要的重平衡
    const std::size_t left_check = start_slot;
    const std::size_t right_check = first_removed;
    if (!prune_start) {
      const IndexType before_sz = internal_pool[node_id].size;
      if (h == 1) {
        rebalance_if_needed<true>(node_id, left_check);
      } else {
        rebalance_if_needed<false>(node_id, left_check);
      }
      if (!prune_end) {
        const std::size_t delta =
            static_cast<std::size_t>(before_sz - internal_pool[node_id].size);
        if (right_check >= delta) {
          const std::size_t new_right = right_check - delta;
          if (new_right < internal_pool[node_id].size &&
              internal_pool[node_id].children[new_right] == end_child_id) {
            if (h == 1) {
              rebalance_if_needed<true>(node_id, new_right);
            } else {
              rebalance_if_needed<false>(node_id, new_right);
            }
          }
        }
      }
    } else if (!prune_end) {
      if (h == 1) {
        rebalance_if_needed<true>(node_id, right_check);
      } else {
        rebalance_if_needed<false>(node_id, right_check);
      }
    }

    return internal_pool[node_id].size <= internal_merge_threshold;
  }

  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void
  list<T, LeafFanout, IndexType, InternalFanout>::erase(IndexType position) {
    assert(position < size());
#ifndef NDEBUG
    ++generation;
#endif
    erase(position, root, height);
    while (height > 0 && internal_pool[root].size == 1) {
      IndexType old_root = root;
      root = internal_pool[old_root].children[0];
      internal_pool.deallocate(old_root);
      height--;
    }
  }

  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::erase(IndexType first,
                                                             IndexType last) {
    assert(first <= last && last <= size());
    if (first == last) {
      return;
    }
    const IndexType total = size();
    if (first == 0 && last == total) {
      clear();
      return;
    }
    if (last - first == 1) {
      erase(first);
      return;
    }
#ifndef NDEBUG
    ++generation;
#endif
    erase_range(first, last, root, height);
    while (height > 0 && internal_pool[root].size == 1) {
      IndexType old_root = root;
      root = internal_pool[old_root].children[0];
      internal_pool.deallocate(old_root);
      height--;
    }
  }
} // namespace maotl
