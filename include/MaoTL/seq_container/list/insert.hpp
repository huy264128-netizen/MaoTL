#pragma once
#include "MaoTL/seq_container/list.hpp"

namespace maotl {
  // 分裂内部池中已满的节点 `index`。保留左半部，重建两侧的权重索引。
  // 返回新右兄弟节点的编号，调用方负责在父节点中登记新兄弟及更新权重。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  IndexType list<T, LeafFanout, IndexType, InternalFanout>::split_internal_node(
      IndexType index) {
    IndexType new_node = internal_pool.allocate(internal_node_t{});
    constexpr IndexType old_size = static_cast<IndexType>(InternalFanout / 2);
    constexpr IndexType new_size =
        static_cast<IndexType>(InternalFanout - old_size);
    auto &left = internal_pool[index].metadata;
    auto &right = internal_pool[new_node].metadata;

    maotl::fenwick::decode(std::span{left});

    std::memcpy(right.data(), left.data() + old_size,
                new_size * sizeof(IndexType));

    std::memset(left.data() + old_size, 0, new_size * sizeof(IndexType));

    std::memset(right.data() + new_size, 0, old_size * sizeof(IndexType));

    maotl::fenwick::encode(std::span{left});
    maotl::fenwick::encode(std::span{right});
    std::memcpy(internal_pool[new_node].children.data(),
                internal_pool[index].children.data() + old_size,
                new_size * sizeof(IndexType));
    internal_pool[new_node].size = new_size;
    internal_pool[index].size = old_size;
    return new_node;
  }

  // 在仍有空槽的内部节点 `node_id` 中登记一次子节点分裂。
  // `slot_id` 指向保留的左子节点。将其权重更新为 `left_weight`，
  // 再在右侧插入编号为 `new_child_id`、权重为 `right_weight` 的子节点。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void
  list<T, LeafFanout, IndexType, InternalFanout>::insert_child_into_nonfull(
      IndexType node_id, std::size_t slot_id, IndexType left_weight,
      IndexType new_child_id, IndexType right_weight) {
    auto &node = internal_pool[node_id];
    fenwick::decode(std::span{node.metadata});
    const std::size_t move_n =
        static_cast<std::size_t>(node.size) - (slot_id + 1);
    if (move_n > 0) {
      std::memmove(node.children.data() + slot_id + 2,
                   node.children.data() + slot_id + 1,
                   move_n * sizeof(IndexType));
      std::memmove(node.metadata.data() + slot_id + 2,
                   node.metadata.data() + slot_id + 1,
                   move_n * sizeof(IndexType));
    }
    node.metadata[slot_id] = left_weight;
    node.metadata[slot_id + 1] = right_weight;
    node.children[slot_id + 1] = new_child_id;
    node.size++;
    fenwick::encode(std::span{node.metadata});
  }

  // 将分裂产生的新右子节点及左右权重回填到父节点 `node_id`。
  // `selected_slot_id` 指向原子节点。若父节点也需分裂，返回其新右兄弟编号，
  // 由上一层登记。返回 `null_id` 表示本层已吸收分裂。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  IndexType list<T, LeafFanout, IndexType, InternalFanout>::handle_child_split(
      IndexType node_id, std::size_t selected_slot_id, IndexType left_weight,
      IndexType new_child_id, IndexType right_weight) {
    if (internal_pool[node_id].size == InternalFanout) {
      constexpr std::size_t old_size = InternalFanout / 2;
      IndexType right_node = split_internal_node(node_id);
      if (selected_slot_id < old_size) {
        insert_child_into_nonfull(node_id, selected_slot_id, left_weight,
                                  new_child_id, right_weight);
      } else {
        insert_child_into_nonfull(right_node, selected_slot_id - old_size,
                                  left_weight, new_child_id, right_weight);
      }
      return right_node;
    }
    insert_child_into_nonfull(node_id, selected_slot_id, left_weight,
                              new_child_id, right_weight);
    return null_id;
  }

  // 向以 `node_id` 为根、高度为 `height` 的子树插入 `object`。
  // `position` 是子树内的插入偏移，允许等于子树元素数。返回新右兄弟编号，
  // 供上一层登记。返回 `null_id` 表示本层无需新增兄弟。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  IndexType list<T, LeafFanout, IndexType, InternalFanout>::insert(
      T object, IndexType position, IndexType node_id, std::size_t height) {
    if (height > 1) {
      // 当前层与子层均为内部节点
      auto [selected_slot_id, prefix_sum] =
          maotl::fenwick::lower_bound_with_prefix<false>(
              std::span{internal_pool[node_id].metadata}, position);
      IndexType selected_node_id =
          internal_pool[node_id].children[selected_slot_id];
      IndexType new_node = insert(
          std::move(object), static_cast<IndexType>(position - prefix_sum),
          selected_node_id, height - 1);
      if (new_node != null_id) {
        return handle_child_split(node_id, selected_slot_id,
                                  get_internal_weight(selected_node_id),
                                  new_node, get_internal_weight(new_node));
      }
      fenwick::add(std::span{internal_pool[node_id].metadata}, IndexType{1},
                   selected_slot_id);
      return null_id;
    } else if (height) {
      // 当前层为最底内部节点（height == 1），子节点为叶子节点
      auto [selected_slot_id, prefix_sum] =
          maotl::fenwick::lower_bound_with_prefix<false>(
              std::span{internal_pool[node_id].metadata}, position);
      IndexType selected_node_id =
          internal_pool[node_id].children[selected_slot_id];
      IndexType new_node = insert(
          std::move(object), static_cast<IndexType>(position - prefix_sum),
          selected_node_id, 0);
      if (new_node != null_id) {
        return handle_child_split(node_id, selected_slot_id,
                                  leaf_pool[selected_node_id].size, new_node,
                                  leaf_pool[new_node].size);
      }
      fenwick::add(std::span{internal_pool[node_id].metadata}, IndexType{1},
                   selected_slot_id);
      return null_id;
    } else {
      // 当前层为叶子节点（height ==
      // 0）：满则分裂并维护叶子双向链表，未满则直接移位插入
      if (leaf_pool[node_id].size == LeafFanout) {
        IndexType new_leaf_id = leaf_pool.allocate(leaf_node_t{});
        auto &left = leaf_pool[node_id];
        auto &right = leaf_pool[new_leaf_id];

        IndexType old_next = left.next;
        right.prev = node_id;
        right.next = old_next;
        left.next = new_leaf_id;
        if (old_next != null_id) {
          leaf_pool[old_next].prev = new_leaf_id;
        } else {
          last_leaf = new_leaf_id;
          if (position == LeafFanout) {
            // 右边界尾插直开新叶：保持左叶 100% 满载，避免顺序追加退化为 50%
            // 填充
            right.elements[0] = std::move(object);
            right.size = 1;
            return new_leaf_id;
          }
        }

        constexpr IndexType old_size = static_cast<IndexType>(LeafFanout / 2);
        constexpr IndexType new_size =
            static_cast<IndexType>(LeafFanout - old_size);
        maotl::move_elements(right.elements.data(),
                             left.elements.data() + old_size, new_size);
        left.size = old_size;
        right.size = new_size;

        if (position <= old_size) {
          maotl::shift_elements_right(left.elements.data(), position,
                                      left.size - position, 1);
          left.elements[position] = std::move(object);
          left.size++;
        } else {
          IndexType local_pos = static_cast<IndexType>(position - old_size);
          maotl::shift_elements_right(right.elements.data(), local_pos,
                                      right.size - local_pos, 1);
          right.elements[local_pos] = std::move(object);
          right.size++;
        }
        return new_leaf_id;
      }

      auto &leaf = leaf_pool[node_id];
      maotl::shift_elements_right(leaf.elements.data(), position,
                                  leaf.size - position, 1);
      leaf.elements[position] = std::move(object);
      leaf.size++;
      return null_id;
    }
  }

  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void
  list<T, LeafFanout, IndexType, InternalFanout>::insert(T object,
                                                         IndexType position) {
    assert(position <= size());
    assert(size() < std::numeric_limits<IndexType>::max());
#ifndef NDEBUG
    ++generation;
#endif
    IndexType new_node = insert(std::move(object), position, root, height);
    if (new_node != null_id) {
      IndexType left_weight =
          height == 0 ? leaf_pool[root].size : get_internal_weight(root);
      IndexType right_weight = height == 0 ? leaf_pool[new_node].size
                                           : get_internal_weight(new_node);
      IndexType new_root = internal_pool.allocate(internal_node_t{});
      auto &root_node = internal_pool[new_root];
      root_node.size = 2;
      root_node.children[0] = root;
      root_node.children[1] = new_node;
      root_node.metadata[0] = left_weight;
      root_node.metadata[1] = right_weight;
      fenwick::encode(std::span{root_node.metadata});
      root = new_root;
      height++;
    }
  }
} // namespace maotl
