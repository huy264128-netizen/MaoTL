#pragma once
#include "MaoTL/seq_container/list.hpp"

namespace maotl {
  // 在以 `node_id` 为根、高度为 `h` 的子树内批量插入 `values`。
  // `position`
  // 为从子树开头计数的偏移，允许等于子树元素数。调用方提供非空的独立输入。
  // 更新原节点并按从左到右的顺序返回新右兄弟编号，供父节点回插。空结果表示无需回插。
  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  std::vector<IndexType>
  list<T, LeafFanout, IndexType, InternalFanout>::insert_range(
      std::span<const T> values, IndexType position, IndexType node_id,
      std::size_t h) {
    const std::size_t k = values.size();
    if (h == 0) {
      const std::size_t old_sz = leaf_pool[node_id].size;
      const std::size_t total = old_sz + k;
      if (total <= LeafFanout) {
        auto &leaf = leaf_pool[node_id];
        maotl::shift_elements_right(leaf.elements.data(), position,
                                    old_sz - position, k);
        maotl::copy_elements(leaf.elements.data() + position, values.data(),
                             k);
        leaf.size = static_cast<IndexType>(total);
        return {};
      }

      // 均分至 num_leaves 个叶子，确保所有叶子均满足 > leaf_merge_threshold
      // 且 <= LeafFanout
      const std::size_t num_leaves = (total + LeafFanout - 1) / LeafFanout;
      const std::size_t suffix_len = old_sz - position;
      std::vector<T> suffix(suffix_len);
      if (suffix_len > 0) {
        maotl::move_elements(suffix.data(),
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

      // 按顺序流式写入 [prefix(0..position), values(0..k),
      // suffix(0..suffix_len)]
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
        maotl::move_elements(
            prefix_overflow.data(),
            leaf_pool[node_id].elements.data() + first_target, ov);
      }

      auto fill_leaf = [&](IndexType lid, std::size_t target,
                           std::size_t already) {
        auto &leaf = leaf_pool[lid];
        std::size_t dst_off = already;
        if (pref_ov_idx < prefix_overflow.size() && dst_off < target) {
          const std::size_t take = std::min(
              target - dst_off, prefix_overflow.size() - pref_ov_idx);
          maotl::move_elements(leaf.elements.data() + dst_off,
                               prefix_overflow.data() + pref_ov_idx, take);
          pref_ov_idx += take;
          dst_off += take;
        }
        if (val_idx < k && dst_off < target) {
          const std::size_t take = std::min(target - dst_off, k - val_idx);
          maotl::copy_elements(leaf.elements.data() + dst_off,
                               values.data() + val_idx, take);
          val_idx += take;
          dst_off += take;
        }
        if (suf_idx < suffix_len && dst_off < target) {
          const std::size_t take =
              std::min(target - dst_off, suffix_len - suf_idx);
          maotl::move_elements(leaf.elements.data() + dst_off,
                               suffix.data() + suf_idx, take);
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
        node.metadata[selected_slot_id + 1 + i] =
            child_weight(new_children[i]);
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

  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::insert(
      IndexType position, std::span<const T> values) {
    assert(position <= size());
    assert(values.size() <=
           static_cast<IndexType>(std::numeric_limits<IndexType>::max() - size()));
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

  template <typename T, std::size_t LeafFanout,
            std::unsigned_integral IndexType, std::size_t InternalFanout>
  void list<T, LeafFanout, IndexType, InternalFanout>::bulk_load(
      std::span<const T> values) {
    assert(values.size() <= std::numeric_limits<IndexType>::max());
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
      maotl::copy_elements(leaf.elements.data(), values.data() + offset,
                           chunk);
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
} // namespace maotl
