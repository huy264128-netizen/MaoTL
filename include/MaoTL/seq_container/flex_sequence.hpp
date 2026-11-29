#pragma once
// Fenix B+ Tree (Fenwick-Indexed B+ Tree): 一种基于计数 B+ 树与 0-based 无分支树状数组的线性序列容器
#include "MaoTL/core/object_pool.hpp"
#include "MaoTL/seq_container/bplus_tree/nodes.hpp"
#include "MaoTL/seq_container/fenwick_tree/func.hpp"
#include <algorithm>
#include <array>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <ranges>
#include <span>
#include <type_traits>
#include <utility>
#include <vector>
namespace maotl {
using namespace bplustree;

// 基于计数 B+ 树与 0-based 树状数组（Fenwick Tree）的线性序列容器
// 支持按位置下标 O(log N) 随机访问与插入，以及均摊 O(1) 双向顺序遍历
// LeafFanout / InternalFanout 分别控制叶子与内部节点扇出（默认相同，支持异构调优）
// IndexType 控制节点下标、子树计数与偏移量的无符号整数类型（如 uint32_t 可将内部节点体积减半）
template <typename T, std::size_t LeafFanout = 128,
          std::unsigned_integral IndexType = std::size_t,
          std::size_t InternalFanout = LeafFanout>
class flex_sequence {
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
  using internal_node_t =
      internal_node<std::array<IndexType, InternalFanout>, InternalFanout,
                    IndexType>;
  using leaf_node_t = leaf_node<T, LeafFanout, IndexType>;

  // 叶子元素块搬移辅助：平凡可拷贝类型直接走 memmove/memcpy，非平凡类型走 std::move
  static void shift_elements_right(T *arr, std::size_t from, std::size_t count,
                                   std::size_t dist) {
    if (count == 0) {
      return;
    }
    if constexpr (std::is_trivially_copyable_v<T>) {
      std::memmove(arr + from + dist, arr + from, count * sizeof(T));
    } else {
      for (std::size_t i :
           std::views::iota(from, from + count) | std::views::reverse) {
        arr[i + dist] = std::move(arr[i]);
      }
    }
  }

  static void shift_elements_left(T *arr, std::size_t from, std::size_t count,
                                  std::size_t dist) {
    if (count == 0) {
      return;
    }
    if constexpr (std::is_trivially_copyable_v<T>) {
      std::memmove(arr + from - dist, arr + from, count * sizeof(T));
    } else {
      for (std::size_t i : std::views::iota(from, from + count)) {
        arr[i - dist] = std::move(arr[i]);
      }
    }
  }

  static void move_elements(T *dst, T *src, std::size_t count) {
    if (count == 0) {
      return;
    }
    if constexpr (std::is_trivially_copyable_v<T>) {
      std::memcpy(dst, src, count * sizeof(T));
    } else {
      for (std::size_t i : std::views::iota(std::size_t{0}, count)) {
        dst[i] = std::move(src[i]);
      }
    }
  }

  static void copy_elements(T *dst, const T *src, std::size_t count) {
    if (count == 0) {
      return;
    }
    if constexpr (std::is_trivially_copyable_v<T>) {
      std::memcpy(dst, src, count * sizeof(T));
    } else {
      std::copy_n(src, count, dst);
    }
  }

  // 定位全局下标 position 所在的 {leaf_id, offset}，复杂度 O(log N)
  std::pair<IndexType, IndexType> locate_leaf(IndexType position) const {
    assert(position < size());
    IndexType node_id = root;
    for (std::size_t h = height; h > 0; --h) {
      auto [slot, prefix_sum] = maotl::fenwick::upper_bound_with_prefix<false>(
          std::span{internal_pool[node_id].metadata}, position);
      position = static_cast<IndexType>(position - prefix_sum);
      node_id = internal_pool[node_id].children[slot];
    }
    return {node_id, position};
  }

  // 递归在子树 node_id（高度 h）的局部位置 position 处批量插入 values
  // 若当前节点发生一次或多次分裂，按从左到右顺序返回所有新生成的右兄弟节点下标
  std::vector<IndexType> insert_range(std::span<const T> values,
                                      IndexType position, IndexType node_id,
                                      std::size_t h) {
    const std::size_t k = values.size();
    if (h == 0) {
      const std::size_t old_sz = leaf_pool[node_id].size;
      const std::size_t total = old_sz + k;
      if (total <= LeafFanout) {
        auto &leaf = leaf_pool[node_id];
        shift_elements_right(leaf.elements.data(), position, old_sz - position,
                             k);
        copy_elements(leaf.elements.data() + position, values.data(), k);
        leaf.size = static_cast<IndexType>(total);
        return {};
      }

      // 均分至 num_leaves 个叶子，确保所有叶子均满足 > leaf_merge_threshold 且 <= LeafFanout
      const std::size_t num_leaves = (total + LeafFanout - 1) / LeafFanout;
      const std::size_t suffix_len = old_sz - position;
      std::vector<T> suffix(suffix_len);
      if (suffix_len > 0) {
        move_elements(suffix.data(),
                      leaf_pool[node_id].elements.data() + position,
                      suffix_len);
      }

      const IndexType old_next = leaf_pool[node_id].next;
      std::vector<IndexType> new_leaves;
      new_leaves.reserve(num_leaves - 1);
      for (std::size_t i = 1; i < num_leaves; ++i) {
        new_leaves.push_back(leaf_pool.allocate(leaf_node_t{}));
      }

      // 维护双向叶子链表
      IndexType prev_id = node_id;
      for (IndexType nid : new_leaves) {
        leaf_pool[prev_id].next = nid;
        leaf_pool[nid].prev = prev_id;
        prev_id = nid;
      }
      leaf_pool[prev_id].next = old_next;
      if (old_next != null_id) {
        leaf_pool[old_next].prev = prev_id;
      } else {
        last_leaf = prev_id;
      }

      // 按顺序流式写入 [prefix(0..position), values(0..k), suffix(0..suffix_len)]
      const std::size_t base_sz = total / num_leaves;
      const std::size_t extra = total % num_leaves;
      std::size_t val_idx = 0;
      std::size_t suf_idx = 0;

      // 若第一个叶子目标容量小于原前缀长度，先把溢出的前缀后段暂存
      std::vector<T> prefix_overflow;
      const std::size_t first_target = base_sz + (0 < extra ? 1 : 0);
      std::size_t pref_ov_idx = 0;
      if (position > first_target) {
        const std::size_t ov = position - first_target;
        prefix_overflow.resize(ov);
        move_elements(prefix_overflow.data(),
                      leaf_pool[node_id].elements.data() + first_target, ov);
      }

      auto fill_leaf = [&](IndexType lid, std::size_t target,
                           std::size_t already) {
        auto &leaf = leaf_pool[lid];
        std::size_t dst_off = already;
        if (pref_ov_idx < prefix_overflow.size() && dst_off < target) {
          const std::size_t take =
              std::min(target - dst_off, prefix_overflow.size() - pref_ov_idx);
          move_elements(leaf.elements.data() + dst_off,
                        prefix_overflow.data() + pref_ov_idx, take);
          pref_ov_idx += take;
          dst_off += take;
        }
        if (val_idx < k && dst_off < target) {
          const std::size_t take = std::min(target - dst_off, k - val_idx);
          copy_elements(leaf.elements.data() + dst_off, values.data() + val_idx,
                        take);
          val_idx += take;
          dst_off += take;
        }
        if (suf_idx < suffix_len && dst_off < target) {
          const std::size_t take =
              std::min(target - dst_off, suffix_len - suf_idx);
          move_elements(leaf.elements.data() + dst_off, suffix.data() + suf_idx,
                        take);
          suf_idx += take;
          dst_off += take;
        }
        if constexpr (!std::is_trivially_destructible_v<T>) {
          if (lid == node_id && target < old_sz) {
            for (std::size_t i = target; i < old_sz; ++i) {
              leaf.elements[i] = T{};
            }
          }
        }
        leaf.size = static_cast<IndexType>(target);
      };

      fill_leaf(node_id, first_target,
                std::min<std::size_t>(position, first_target));
      for (std::size_t i = 1; i < num_leaves; ++i) {
        const std::size_t target = base_sz + (i < extra ? 1 : 0);
        fill_leaf(new_leaves[i - 1], target, 0);
      }
      return new_leaves;
    }

    auto [selected_slot_id, prefix_sum] =
        maotl::fenwick::lower_bound_with_prefix<false>(
            std::span{internal_pool[node_id].metadata}, position);
    const IndexType selected_node_id =
        internal_pool[node_id].children[selected_slot_id];
    std::vector<IndexType> new_children =
        insert_range(values, static_cast<IndexType>(position - prefix_sum),
                     selected_node_id, h - 1);

    if (new_children.empty()) {
      fenwick::add(std::span{internal_pool[node_id].metadata},
                   static_cast<IndexType>(k), selected_slot_id);
      return {};
    }

    auto child_weight = [&](IndexType cid) -> IndexType {
      return (h == 1) ? leaf_pool[cid].size : get_internal_weight(cid);
    };

    const std::size_t old_sz = internal_pool[node_id].size;
    const std::size_t m = new_children.size();
    const std::size_t total_c = old_sz + m;

    fenwick::decode(std::span{internal_pool[node_id].metadata});

    if (total_c <= InternalFanout) {
      auto &node = internal_pool[node_id];
      const std::size_t tail = old_sz - (selected_slot_id + 1);
      if (tail > 0) {
        std::memmove(node.children.data() + selected_slot_id + 1 + m,
                     node.children.data() + selected_slot_id + 1,
                     tail * sizeof(IndexType));
        std::memmove(node.metadata.data() + selected_slot_id + 1 + m,
                     node.metadata.data() + selected_slot_id + 1,
                     tail * sizeof(IndexType));
      }
      node.metadata[selected_slot_id] = child_weight(selected_node_id);
      for (std::size_t i = 0; i < m; ++i) {
        node.children[selected_slot_id + 1 + i] = new_children[i];
        node.metadata[selected_slot_id + 1 + i] = child_weight(new_children[i]);
      }
      node.size = static_cast<IndexType>(total_c);
      fenwick::encode(std::span{node.metadata});
      return {};
    }

    // 组合全部子节点与权重并均分到 num_nodes 个内部节点
    std::vector<IndexType> all_children(total_c);
    std::vector<IndexType> all_weights(total_c);
    {
      const auto &node = internal_pool[node_id];
      if (selected_slot_id > 0) {
        std::memcpy(all_children.data(), node.children.data(),
                    selected_slot_id * sizeof(IndexType));
        std::memcpy(all_weights.data(), node.metadata.data(),
                    selected_slot_id * sizeof(IndexType));
      }
      all_children[selected_slot_id] = selected_node_id;
      all_weights[selected_slot_id] = child_weight(selected_node_id);
      for (std::size_t i = 0; i < m; ++i) {
        all_children[selected_slot_id + 1 + i] = new_children[i];
        all_weights[selected_slot_id + 1 + i] = child_weight(new_children[i]);
      }
      const std::size_t tail = old_sz - (selected_slot_id + 1);
      if (tail > 0) {
        std::memcpy(all_children.data() + selected_slot_id + 1 + m,
                    node.children.data() + selected_slot_id + 1,
                    tail * sizeof(IndexType));
        std::memcpy(all_weights.data() + selected_slot_id + 1 + m,
                    node.metadata.data() + selected_slot_id + 1,
                    tail * sizeof(IndexType));
      }
    }

    const std::size_t num_nodes =
        (total_c + InternalFanout - 1) / InternalFanout;
    std::vector<IndexType> new_internals;
    new_internals.reserve(num_nodes - 1);
    for (std::size_t i = 1; i < num_nodes; ++i) {
      new_internals.push_back(internal_pool.allocate(internal_node_t{}));
    }

    const std::size_t base_sz = total_c / num_nodes;
    const std::size_t extra = total_c % num_nodes;
    std::size_t src_off = 0;
    for (std::size_t i = 0; i < num_nodes; ++i) {
      const IndexType nid = (i == 0) ? node_id : new_internals[i - 1];
      const std::size_t cnt = base_sz + (i < extra ? 1 : 0);
      auto &n = internal_pool[nid];
      std::memcpy(n.children.data(), all_children.data() + src_off,
                  cnt * sizeof(IndexType));
      std::memcpy(n.metadata.data(), all_weights.data() + src_off,
                  cnt * sizeof(IndexType));
      std::memset(n.metadata.data() + cnt, 0,
                  (InternalFanout - cnt) * sizeof(IndexType));
      n.size = static_cast<IndexType>(cnt);
      fenwick::encode(std::span{n.metadata});
      src_off += cnt;
    }
    return new_internals;
  }

  // 内部节点对象池：metadata 以 0-based 树状数组形式存储各子树元素总数
  object_pool<internal_node_t, IndexType> internal_pool;
  // 叶子节点对象池：存储实际元素及相邻叶子的双向链表索引
  object_pool<leaf_node_t, IndexType> leaf_pool;
  std::size_t height = 0;  // 树高（不含叶子层；0 表示 root 直接指向叶子）
  IndexType root = 0;      // 根节点在对应对象池中的下标
  IndexType first_leaf = 0; // 最左叶子节点下标，用于 O(1) begin()
  IndexType last_leaf = 0;  // 最右叶子节点下标，用于 O(1) --end()
#ifndef NDEBUG
  std::size_t generation =
      0; // 结构修改代数，用于 Debug 模式下检测失效迭代器（允许无符号回绕）
#endif

  // 将已满的内部节点 index
  // 一分为二，后半部分迁移至新分配的右兄弟节点并返回其下标
  IndexType split_internal_node(IndexType index) {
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

  // 查询内部节点 index 所覆盖子树的元素总数
  IndexType get_internal_weight(IndexType index) const {
    return fenwick::query(std::span{internal_pool[index].metadata},
                          static_cast<std::size_t>(internal_pool[index].size) -
                              1);
  }

  // 在未满的内部节点 node_id 中，更新 slot_id 权重为 left_weight，并在其后插入
  // (new_child_id, right_weight)
  void insert_child_into_nonfull(IndexType node_id, std::size_t slot_id,
                                 IndexType left_weight, IndexType new_child_id,
                                 IndexType right_weight) {
    auto &node = internal_pool[node_id];
    fenwick::decode(std::span{node.metadata});
    const std::size_t move_n = static_cast<std::size_t>(node.size) - (slot_id + 1);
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

  // 处理子节点分裂后向父节点 node_id 回插新子节点；若 node_id
  // 已满则先分裂再插入，返回新右兄弟或 null_id
  IndexType handle_child_split(IndexType node_id, std::size_t selected_slot_id,
                               IndexType left_weight, IndexType new_child_id,
                               IndexType right_weight) {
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

  // 递归在以 node_id 为根、高度为 height 的子树中于局部偏移 position 处插入
  // object 若当前节点发生分裂，返回新生成的右兄弟节点下标，否则返回 null_id
  // 不建议直接存很大的 object（按值传入是有意为之，大对象建议搭配 object_pool
  // 存索引）
  IndexType insert(T object, IndexType position, IndexType node_id,
                   std::size_t height) {
    if (height > 1) {
      // 当前层与子层均为内部节点
      auto [selected_slot_id, prefix_sum] =
          maotl::fenwick::lower_bound_with_prefix<false>(
              std::span{internal_pool[node_id].metadata}, position);
      IndexType selected_node_id =
          internal_pool[node_id].children[selected_slot_id];
      IndexType new_node = insert(std::move(object),
                                  static_cast<IndexType>(position - prefix_sum),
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
      IndexType new_node =
          insert(std::move(object),
                 static_cast<IndexType>(position - prefix_sum),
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
            // 右边界尾插直开新叶：保持左叶 100% 满载，避免顺序追加退化为 50% 填充
            right.elements[0] = std::move(object);
            right.size = 1;
            return new_leaf_id;
          }
        }

        constexpr IndexType old_size = static_cast<IndexType>(LeafFanout / 2);
        constexpr IndexType new_size =
            static_cast<IndexType>(LeafFanout - old_size);
        move_elements(right.elements.data(), left.elements.data() + old_size,
                      new_size);
        left.size = old_size;
        right.size = new_size;

        if (position <= old_size) {
          shift_elements_right(left.elements.data(), position,
                               left.size - position, 1);
          left.elements[position] = std::move(object);
          left.size++;
        } else {
          IndexType local_pos = static_cast<IndexType>(position - old_size);
          shift_elements_right(right.elements.data(), local_pos,
                               right.size - local_pos, 1);
          right.elements[local_pos] = std::move(object);
          right.size++;
        }
        return new_leaf_id;
      }

      auto &leaf = leaf_pool[node_id];
      shift_elements_right(leaf.elements.data(), position, leaf.size - position,
                           1);
      leaf.elements[position] = std::move(object);
      leaf.size++;
      return null_id;
    }
  }

  // 子节点合并后，从父节点 node_id 中更新 left_slot 权重并移除其右侧已被合并的子节点
  void remove_child_after_merge(IndexType node_id, std::size_t left_slot,
                                IndexType new_left_weight) {
    auto &node = internal_pool[node_id];
    fenwick::decode(std::span{node.metadata});
    node.metadata[left_slot] = new_left_weight;
    const std::size_t move_n = static_cast<std::size_t>(node.size) - (left_slot + 2);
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

  // 子节点借位（重分布）后，同步更新父节点中相邻两个槽位的子树权重
  void update_two_weights(IndexType node_id, std::size_t left_slot,
                          IndexType left_weight, IndexType right_weight) {
    auto &meta = internal_pool[node_id].metadata;
    fenwick::set(std::span{meta}, left_weight, left_slot);
    fenwick::set(std::span{meta}, right_weight, left_slot + 1);
  }

  // 将右叶子 right_id 合并入左叶子 left_id，维护叶子双向链表并回收 right_id
  void merge_leaf_nodes(IndexType left_id, IndexType right_id) {
    auto &left = leaf_pool[left_id];
    auto &right = leaf_pool[right_id];
    move_elements(left.elements.data() + left.size, right.elements.data(),
                  right.size);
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

  // 从左叶子向右侧欠载叶子借入一半差额元素，平衡两叶子负载
  void borrow_leaf_from_left(IndexType left_id, IndexType right_id) {
    auto &left = leaf_pool[left_id];
    auto &right = leaf_pool[right_id];
    const IndexType move_count =
        static_cast<IndexType>((left.size - right.size) / 2);
    assert(move_count > 0);

    shift_elements_right(right.elements.data(), 0, right.size, move_count);
    const std::size_t src_begin = left.size - move_count;
    move_elements(right.elements.data(), left.elements.data() + src_begin,
                  move_count);
    if constexpr (!std::is_trivially_destructible_v<T>) {
      for (std::size_t i :
           std::views::iota(src_begin, static_cast<std::size_t>(left.size))) {
        left.elements[i] = T{};
      }
    }
    left.size = static_cast<IndexType>(left.size - move_count);
    right.size = static_cast<IndexType>(right.size + move_count);
  }

  // 从右叶子向左侧欠载叶子借入一半差额元素，平衡两叶子负载
  void borrow_leaf_from_right(IndexType left_id, IndexType right_id) {
    auto &left = leaf_pool[left_id];
    auto &right = leaf_pool[right_id];
    const IndexType move_count =
        static_cast<IndexType>((right.size - left.size) / 2);
    assert(move_count > 0);

    move_elements(left.elements.data() + left.size, right.elements.data(),
                  move_count);
    const std::size_t remain = right.size - move_count;
    shift_elements_left(right.elements.data(), move_count, remain, move_count);
    if constexpr (!std::is_trivially_destructible_v<T>) {
      for (std::size_t i :
           std::views::iota(remain, static_cast<std::size_t>(right.size))) {
        right.elements[i] = T{};
      }
    }
    left.size = static_cast<IndexType>(left.size + move_count);
    right.size = static_cast<IndexType>(right.size - move_count);
  }

  // 将右内部节点 right_id 合并入左内部节点 left_id 并回收 right_id
  void merge_internal_nodes(IndexType left_id, IndexType right_id) {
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

  // 从左内部节点向右侧欠载内部节点借入一半差额子节点，平衡两节点负载
  void borrow_internal_from_left(IndexType left_id, IndexType right_id) {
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

  // 从右内部节点向左侧欠载内部节点借入一半差额子节点，平衡两节点负载
  void borrow_internal_from_right(IndexType left_id, IndexType right_id) {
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

  // 处理父节点 node_id 中槽位 slot_id 的欠载子节点（优先与相邻兄弟合并，否则向兄弟借位重分布）
  // 若父节点因合并子节点而自身欠载，返回 true
  template <bool ChildIsLeaf>
  bool rebalance_child(IndexType node_id, std::size_t slot_id) {
    constexpr std::size_t child_cap = ChildIsLeaf ? LeafFanout : InternalFanout;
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

  // 递归删除以 node_id 为根、高度为 height 的子树中局部偏移 position 处的元素
  // 若当前节点删除后进入欠载状态（size <= 对应阈值），返回 true 交由父节点重平衡
  bool erase(IndexType position, IndexType node_id, std::size_t height) {
    if (height > 1) {
      auto [selected_slot_id, prefix_sum] =
          maotl::fenwick::upper_bound_with_prefix<false>(
              std::span{internal_pool[node_id].metadata}, position);
      IndexType selected_node_id =
          internal_pool[node_id].children[selected_slot_id];
      if (erase(static_cast<IndexType>(position - prefix_sum), selected_node_id,
                height - 1)) {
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
      if (erase(static_cast<IndexType>(position - prefix_sum), selected_node_id,
                0)) {
        return rebalance_child<true>(node_id, selected_slot_id);
      }
      fenwick::add(std::span{internal_pool[node_id].metadata},
                   static_cast<IndexType>(-1), selected_slot_id);
      return false;
    } else {
      auto &leaf = leaf_pool[node_id];
      shift_elements_left(leaf.elements.data(),
                          static_cast<std::size_t>(position) + 1,
                          leaf.size - position - 1, 1);
      leaf.size--;
      if constexpr (!std::is_trivially_destructible_v<T>) {
        leaf.elements[leaf.size] = T{};
      }
      return leaf.size <= leaf_merge_threshold;
    }
  }

  // 整棵子树递归销毁并回收到对象池，同时摘除其中所有叶子节点的双向链表连接
  void destroy_subtree(IndexType node_id, std::size_t h) {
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

  // 从内部节点 node_id 中直接移除指定槽位 slot_id（用于整棵子树被区间删除裁剪后）
  void remove_single_child(IndexType node_id, std::size_t slot_id) {
    auto &node = internal_pool[node_id];
    fenwick::decode(std::span{node.metadata});
    const std::size_t move_n = static_cast<std::size_t>(node.size) - (slot_id + 1);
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

  // 递归删除子树 node_id（高度 h）内的半开区间 [first, last)
  // 完整覆盖的中间子树直接整棵裁剪回收，仅对左右边界路径做重平衡
  template <bool ChildIsLeaf>
  void rebalance_if_needed(IndexType node_id, std::size_t slot_id) {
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
      // 若与左兄弟合并，合并结果落在 slot_id - 1；若与右兄弟合并，落在 slot_id
      if (internal_pool[node_id].size < before_sz && slot_id > 0 &&
          csize(internal_pool[node_id].children[slot_id - 1]) <= thresh) {
        --slot_id;
      }
    }
  }

  bool erase_range(IndexType first, IndexType last, IndexType node_id,
                   std::size_t h) {
    assert(first < last);
    if (h == 0) {
      auto &leaf = leaf_pool[node_id];
      const IndexType removed = static_cast<IndexType>(last - first);
      shift_elements_left(leaf.elements.data(), last, leaf.size - last,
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

    auto [start_slot, start_prefix] = maotl::fenwick::upper_bound_with_prefix<false>(
        std::span{internal_pool[node_id].metadata}, first);
    auto [end_slot, end_prefix] = maotl::fenwick::upper_bound_with_prefix<false>(
        std::span{internal_pool[node_id].metadata},
        static_cast<IndexType>(last - 1));

    const IndexType removed = static_cast<IndexType>(last - first);

    if (start_slot == end_slot) {
      const IndexType child_id = internal_pool[node_id].children[start_slot];
      const IndexType child_w =
          fenwick::get(std::span{internal_pool[node_id].metadata}, start_slot);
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
    const IndexType start_local = static_cast<IndexType>(first - start_prefix);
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
    const std::size_t first_removed = prune_start ? start_slot : start_slot + 1;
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

public:
  // 双向迭代器实现：沿叶子节点的双向链表均摊 O(1) 遍历，IsConst
  // 控制是否为只读迭代器
  template <bool IsConst> class iterator_impl {
    friend class flex_sequence;
    friend class iterator_impl<!IsConst>;

    // 指向所属容器的指针类型（const 或非 const）
    using seq_ptr =
        std::conditional_t<IsConst, const flex_sequence *, flex_sequence *>;

    seq_ptr seq = nullptr;   // 所属 flex_sequence 容器指针（默认构造时为空）
    IndexType leaf_id = null_id; // 当前所在叶子节点下标（null_id 表示尾后 end()）
    IndexType offset = 0;        // 当前元素在叶子节点 elements 数组中的偏移
#ifndef NDEBUG
    std::size_t generation = 0; // 创建时的容器代数，用于检测失效迭代器
#endif

    // 断言迭代器绑定了有效容器且未因容器结构修改而失效
    void assert_valid() const noexcept {
      assert(seq != nullptr);
      assert(generation == seq->generation);
    }

    // 内部构造函数：由 flex_sequence 的 begin()/end() 创建迭代器并记录当前代数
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
    using pointer = std::conditional_t<IsConst, const T *, T *>; // 元素指针类型
    using reference =
        std::conditional_t<IsConst, const T &, T &>; // 元素引用类型

    // 默认构造一个未绑定容器的空迭代器
    iterator_impl() = default;

    // 允许从非 const 迭代器隐式转换为 const 迭代器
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

    // 解引用，返回当前指向元素的引用
    reference operator*() const noexcept {
      assert_valid();
      assert(leaf_id != null_id);
      return seq->leaf_pool[leaf_id].elements[offset];
    }

    // 成员访问运算符，返回当前指向元素的地址
    pointer operator->() const noexcept { return std::addressof(**this); }

    // 前置递增：向后移动一个元素，到达叶子末尾时跳至下一个叶子（或 end()）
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

    // 后置递增：返回自增前的迭代器副本
    iterator_impl operator++(int) noexcept {
      iterator_impl tmp = *this;
      ++(*this);
      return tmp;
    }

    // 前置递减：向前移动一个元素；若处于 end()
    // 则回退至最后一个元素，到达叶子首部时跳至前一个叶子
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

    // 后置递减：返回自减前的迭代器副本
    iterator_impl operator--(int) noexcept {
      iterator_impl tmp = *this;
      --(*this);
      return tmp;
    }

    // 相等比较：支持 iterator 与 const_iterator
    // 混合比较，并在双方非空时校验代数有效性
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

  using iterator = iterator_impl<false>;      // 可变正向双向迭代器
  using const_iterator = iterator_impl<true>; // 只读正向双向迭代器
  using reverse_iterator = std::reverse_iterator<iterator>; // 可变反向迭代器
  using const_reverse_iterator =
      std::reverse_iterator<const_iterator>; // 只读反向迭代器

  // 默认构造函数：分配初始空叶子节点作为根及首尾叶子
  flex_sequence() {
    root = leaf_pool.allocate(leaf_node_t{});
    first_leaf = root;
    last_leaf = root;
  }

  // 返回指向首元素的可变迭代器；容器为空时返回 end()
  iterator begin() noexcept {
    if (empty()) {
      return end();
    }
    return iterator(this, first_leaf, 0);
  }

  // 返回尾后可变迭代器
  iterator end() noexcept { return iterator(this, null_id, 0); }

  // 返回指向首元素的只读迭代器；容器为空时返回 end()
  const_iterator begin() const noexcept {
    if (empty()) {
      return end();
    }
    return const_iterator(this, first_leaf, 0);
  }

  // 返回尾后只读迭代器
  const_iterator end() const noexcept {
    return const_iterator(this, null_id, 0);
  }

  // 返回指向首元素的只读迭代器
  const_iterator cbegin() const noexcept { return begin(); }

  // 返回尾后只读迭代器
  const_iterator cend() const noexcept { return end(); }

  // 返回指向尾元素的可变反向迭代器
  reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }

  // 返回首前可变反向迭代器
  reverse_iterator rend() noexcept { return reverse_iterator(begin()); }

  // 返回指向尾元素的只读反向迭代器
  const_reverse_iterator rbegin() const noexcept {
    return const_reverse_iterator(end());
  }

  // 返回首前只读反向迭代器
  const_reverse_iterator rend() const noexcept {
    return const_reverse_iterator(begin());
  }

  // 返回指向尾元素的只读反向迭代器
  const_reverse_iterator crbegin() const noexcept { return rbegin(); }

  // 返回首前只读反向迭代器
  const_reverse_iterator crend() const noexcept { return rend(); }

  // 按叶子分块遍历（可变 span），暴露连续内存切片以支持编译器 SIMD 自动向量化
  template <typename Fn> void for_each_chunk(Fn &&fn) {
    if (empty()) {
      return;
    }
    for (IndexType id = first_leaf; id != null_id; id = leaf_pool[id].next) {
      auto &leaf = leaf_pool[id];
      fn(std::span<T>(leaf.elements.data(), leaf.size));
    }
  }

  // 按叶子分块遍历（只读 span），暴露连续内存切片以支持编译器 SIMD 自动向量化
  template <typename Fn> void for_each_chunk(Fn &&fn) const {
    if (empty()) {
      return;
    }
    for (IndexType id = first_leaf; id != null_id; id = leaf_pool[id].next) {
      const auto &leaf = leaf_pool[id];
      fn(std::span<const T>(leaf.elements.data(), leaf.size));
    }
  }

  // 按叶子分块遍历半开区间 [first, last)（可变 span），复杂度 O(log N + K)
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
      const IndexType take =
          std::min<IndexType>(remaining, static_cast<IndexType>(leaf.size - off));
      fn(std::span<T>(leaf.elements.data() + off, take));
      remaining = static_cast<IndexType>(remaining - take);
      leaf_id = leaf.next;
      off = 0;
    }
  }

  // 按叶子分块遍历半开区间 [first, last)（只读 span），复杂度 O(log N + K)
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
      const IndexType take =
          std::min<IndexType>(remaining, static_cast<IndexType>(leaf.size - off));
      fn(std::span<const T>(leaf.elements.data() + off, take));
      remaining = static_cast<IndexType>(remaining - take);
      leaf_id = leaf.next;
      off = 0;
    }
  }

  // 区间读：将 [first, first + out.size()) 拷贝至调用方缓冲区 out，复杂度 O(log N + K)
  void read_range(IndexType first, std::span<T> out) const {
    assert(out.size() <= static_cast<std::size_t>(size() - first));
    if (out.empty()) {
      return;
    }
    std::size_t dst_off = 0;
    for_each_chunk(
        first, static_cast<IndexType>(first + out.size()),
        [&](std::span<const T> chunk) {
          copy_elements(out.data() + dst_off, chunk.data(), chunk.size());
          dst_off += chunk.size();
        });
  }

  // 区间读：以 std::vector<T> 返回半开区间 [first, last) 的元素副本，复杂度 O(log N + K)
  std::vector<T> read_range(IndexType first, IndexType last) const {
    assert(first <= last && last <= size());
    std::vector<T> result(static_cast<std::size_t>(last - first));
    read_range(first, std::span<T>{result});
    return result;
  }

  // 区间写：将 values 连续覆盖写入 [first, first + values.size())，不改变树结构，复杂度 O(log N + K)
  void write_range(IndexType first, std::span<const T> values) {
    assert(values.size() <= static_cast<std::size_t>(size() - first));
    if (values.empty()) {
      return;
    }
    std::size_t src_off = 0;
    for_each_chunk(
        first, static_cast<IndexType>(first + values.size()),
        [&](std::span<T> chunk) {
          copy_elements(chunk.data(), values.data() + src_off, chunk.size());
          src_off += chunk.size();
        });
  }

  // 区间写：支持初始化列表重载
  void write_range(IndexType first, std::initializer_list<T> values) {
    write_range(first, std::span<const T>{values.begin(), values.size()});
  }

  // 返回当前序列中的元素总数
  IndexType size() const {
    if (height == 0) {
      return leaf_pool[root].size;
    }
    return get_internal_weight(root);
  }

  // 判断序列是否为空
  bool empty() const { return size() == 0; }

  // 返回当前树高（不含叶子层；0 表示仅存在单个根叶子节点）
  std::size_t tree_height() const noexcept { return height; }

  // 清空整个序列，重置对象池与树高为 0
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

  // O(N) 自底向上满载构建（100% 叶子与内部节点填充率，最大化 L3 缓存效率与顺序构建速度）
  void bulk_load(std::span<const T> values) {
#ifndef NDEBUG
    ++generation;
#endif
    internal_pool = object_pool<internal_node_t, IndexType>{};
    leaf_pool = object_pool<leaf_node_t, IndexType>{};
    height = 0;

    if (values.empty()) {
      root = leaf_pool.allocate(leaf_node_t{});
      first_leaf = root;
      last_leaf = root;
      return;
    }

    const std::size_t n = values.size();
    const std::size_t num_leaves = (n + LeafFanout - 1) / LeafFanout;
    std::vector<IndexType> curr_ids(num_leaves);
    std::vector<IndexType> curr_weights(num_leaves);

    IndexType prev_leaf = null_id;
    std::size_t offset = 0;
    for (std::size_t i = 0; i < num_leaves; ++i) {
      const std::size_t chunk = std::min<std::size_t>(LeafFanout, n - offset);
      IndexType lid = leaf_pool.allocate(leaf_node_t{});
      auto &leaf = leaf_pool[lid];
      copy_elements(leaf.elements.data(), values.data() + offset, chunk);
      leaf.size = static_cast<IndexType>(chunk);
      leaf.prev = prev_leaf;
      leaf.next = null_id;
      if (prev_leaf != null_id) {
        leaf_pool[prev_leaf].next = lid;
      } else {
        first_leaf = lid;
      }
      prev_leaf = lid;
      curr_ids[i] = lid;
      curr_weights[i] = static_cast<IndexType>(chunk);
      offset += chunk;
    }
    last_leaf = prev_leaf;

    while (curr_ids.size() > 1) {
      const std::size_t num_parents =
          (curr_ids.size() + InternalFanout - 1) / InternalFanout;
      std::vector<IndexType> next_ids(num_parents);
      std::vector<IndexType> next_weights(num_parents);

      std::size_t c_off = 0;
      for (std::size_t i = 0; i < num_parents; ++i) {
        const std::size_t cnt =
            std::min<std::size_t>(InternalFanout, curr_ids.size() - c_off);
        IndexType pid = internal_pool.allocate(internal_node_t{});
        auto &node = internal_pool[pid];
        node.size = static_cast<IndexType>(cnt);
        IndexType sum = 0;
        for (std::size_t j = 0; j < cnt; ++j) {
          node.children[j] = curr_ids[c_off + j];
          node.metadata[j] = curr_weights[c_off + j];
          sum = static_cast<IndexType>(sum + curr_weights[c_off + j]);
        }
        fenwick::encode(std::span{node.metadata});
        next_ids[i] = pid;
        next_weights[i] = sum;
        c_off += cnt;
      }
      curr_ids = std::move(next_ids);
      curr_weights = std::move(next_weights);
      ++height;
    }
    root = curr_ids[0];
  }

  // 删除下标 position（0 <= position < size()）处的单个元素，并在欠载时触发合并/借位与根坍缩
  void erase(IndexType position) {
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

  // 删除半开区间 [first, last)（0 <= first <= last <= size()）内的所有元素
  // 整棵被覆盖的中间子树直接裁剪回收，复杂度 O(log N + LeafFanout + K / LeafFanout)
  void erase(IndexType first, IndexType last) {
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

  // 从下标 position 起连续删除 count 个元素（等价于 erase(position, position + count)）
  void erase_count(IndexType position, IndexType count) {
    assert(position <= size() && count <= size() - position);
    erase(position, static_cast<IndexType>(position + count));
  }

  // 在下标 position（0 <= position <=
  // size()）处插入元素；若根节点分裂则新建根并增加树高
  void insert(T object, IndexType position) {
    assert(position <= size());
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

  // 区间插入：在下标 position（0 <= position <= size()）处批量插入 values
  // 叶子与内部节点均分分裂并自底向上建层，复杂度 O(log N + LeafFanout + K)
  void insert(IndexType position, std::span<const T> values) {
    assert(position <= size());
    if (values.empty()) {
      return;
    }
    if (values.size() == 1) {
      insert(values[0], position);
      return;
    }
#ifndef NDEBUG
    ++generation;
#endif
    std::vector<IndexType> siblings =
        insert_range(values, position, root, height);
    while (!siblings.empty()) {
      std::vector<IndexType> all_nodes;
      all_nodes.reserve(1 + siblings.size());
      all_nodes.push_back(root);
      all_nodes.insert(all_nodes.end(), siblings.begin(), siblings.end());

      const std::size_t total_c = all_nodes.size();
      const std::size_t num_parents =
          (total_c + InternalFanout - 1) / InternalFanout;
      const std::size_t base_sz = total_c / num_parents;
      const std::size_t extra = total_c % num_parents;

      std::vector<IndexType> parents;
      parents.reserve(num_parents);
      std::size_t src_off = 0;
      for (std::size_t i = 0; i < num_parents; ++i) {
        const std::size_t cnt = base_sz + (i < extra ? 1 : 0);
        const IndexType pid = internal_pool.allocate(internal_node_t{});
        auto &pnode = internal_pool[pid];
        pnode.size = static_cast<IndexType>(cnt);
        for (std::size_t j = 0; j < cnt; ++j) {
          const IndexType cid = all_nodes[src_off + j];
          pnode.children[j] = cid;
          pnode.metadata[j] =
              (height == 0) ? leaf_pool[cid].size : get_internal_weight(cid);
        }
        fenwick::encode(std::span{pnode.metadata});
        parents.push_back(pid);
        src_off += cnt;
      }

      root = parents[0];
      height++;
      siblings.assign(parents.begin() + 1, parents.end());
    }
  }

  // 区间插入：支持初始化列表重载
  void insert(IndexType position, std::initializer_list<T> values) {
    insert(position, std::span<const T>{values.begin(), values.size()});
  }

  // 按位置下标 O(log N) 随机访问元素（可变引用）
  T &operator[](IndexType position) {
    assert(position < size());
    IndexType node_id = root;
    for (std::size_t h = height; h > 0; --h) {
      auto [slot, prefix_sum] = maotl::fenwick::upper_bound_with_prefix<false>(
          std::span{internal_pool[node_id].metadata}, position);
      position = static_cast<IndexType>(position - prefix_sum);
      node_id = internal_pool[node_id].children[slot];
    }
    return leaf_pool[node_id].elements[position];
  }

  // 按位置下标 O(log N) 随机访问元素（只读引用）
  const T &operator[](IndexType position) const {
    assert(position < size());
    IndexType node_id = root;
    for (std::size_t h = height; h > 0; --h) {
      auto [slot, prefix_sum] = maotl::fenwick::upper_bound_with_prefix<false>(
          std::span{internal_pool[node_id].metadata}, position);
      position = static_cast<IndexType>(position - prefix_sum);
      node_id = internal_pool[node_id].children[slot];
    }
    return leaf_pool[node_id].elements[position];
  }
};

// 常用的索引序列特化（用于配合 object_pool 存储对象下标，默认扇出 128）
using index_flex_sequence = flex_sequence<std::size_t, 128, std::size_t>;
} // namespace maotl
