#pragma once

#include "MaoTL/collision/aabb2d.hpp"

#include <algorithm>
#include <cstddef>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace maotl {
  // Static tree over a snapshot of the input boxes.
  template <detail::vec2_scalar T> class BVH2D {
  public:
    using index_pair = std::pair<std::size_t, std::size_t>;

  private:
    struct Entry {
      AABB2D<T> bounds;
      std::size_t input_index;
    };

    struct Node {
      AABB2D<T> bounds;
      std::size_t input_index = 0;
      std::size_t left = 0;
      std::size_t right = 0; // Zero denotes a leaf. Children follow the root.
    };

    std::vector<Node> nodes_;

    std::size_t build(std::span<Entry> entries) {
      auto bounds = entries.front().bounds;
      for (const auto &entry : entries.subspan(1)) {
        bounds = bounds.merged(entry.bounds);
      }
      const auto index = nodes_.size();
      nodes_.push_back(Node{bounds});
      if (entries.size() == 1) {
        nodes_[index].input_index = entries.front().input_index;
        return index;
      }

      const auto min = bounds.min();
      const auto max = bounds.max();
      const bool split_x = static_cast<long double>(max.x) - min.x >=
                           static_cast<long double>(max.y) - min.y;
      const auto half = entries.size() / 2;
      auto middle = entries.begin() + static_cast<std::ptrdiff_t>(half);
      std::ranges::nth_element(entries, middle, [split_x](const Entry &a,
                                                          const Entry &b) {
        const auto ac = a.bounds.center();
        const auto bc = b.bounds.center();
        return split_x ? ac.x < bc.x : ac.y < bc.y;
      });
      const auto left = build(entries.first(half));
      const auto right = build(entries.subspan(half));
      nodes_[index].left = left;
      nodes_[index].right = right;
      return index;
    }

    void query(std::size_t index, const AABB2D<T> &bounds,
               std::vector<std::size_t> &hits) const {
      const auto &node = nodes_[index];
      if (!node.bounds.intersects(bounds)) {
        return;
      }
      if (node.right == 0) {
        hits.push_back(node.input_index);
        return;
      }
      query(node.left, bounds, hits);
      query(node.right, bounds, hits);
    }

    void collect_pairs(std::size_t i, const BVH2D &other, std::size_t j,
                       std::vector<index_pair> &hits) const {
      const auto &a = nodes_[i];
      const auto &b = other.nodes_[j];
      if (this == &other && i == j) {
        // A diagonal node pair only needs one of the two mirrored branches.
        if (a.right != 0) {
          collect_pairs(a.left, other, a.left, hits);
          collect_pairs(a.left, other, a.right, hits);
          collect_pairs(a.right, other, a.right, hits);
        }
        return;
      }
      if (!a.bounds.intersects(b.bounds)) {
        return;
      }
      if (a.right == 0 && b.right == 0) {
        if (this == &other && a.input_index > b.input_index) {
          hits.emplace_back(b.input_index, a.input_index);
        } else {
          hits.emplace_back(a.input_index, b.input_index);
        }
      } else if (a.right == 0) {
        collect_pairs(i, other, b.left, hits);
        collect_pairs(i, other, b.right, hits);
      } else if (b.right == 0) {
        collect_pairs(a.left, other, j, hits);
        collect_pairs(a.right, other, j, hits);
      } else {
        collect_pairs(a.left, other, b.left, hits);
        collect_pairs(a.left, other, b.right, hits);
        collect_pairs(a.right, other, b.left, hits);
        collect_pairs(a.right, other, b.right, hits);
      }
    }

  public:
    BVH2D() = default;

    explicit BVH2D(std::span<const AABB2D<T>> boxes) {
      if (boxes.empty()) {
        return;
      }
      if (boxes.size() > nodes_.max_size() ||
          boxes.size() - 1 > nodes_.max_size() - boxes.size()) {
        throw std::length_error("BVH2D: too many boxes");
      }
      nodes_.reserve(boxes.size() + (boxes.size() - 1));
      std::vector<Entry> entries;
      entries.reserve(boxes.size());
      for (std::size_t i = 0; i < boxes.size(); ++i) {
        entries.push_back({boxes[i], i});
      }
      build(entries);
    }

    void rebuild(std::span<const AABB2D<T>> boxes) {
      BVH2D next(boxes);
      nodes_.swap(next.nodes_);
    }

    [[nodiscard]] bool empty() const noexcept { return nodes_.empty(); }

    [[nodiscard]] std::size_t size() const noexcept {
      return nodes_.size() / 2 + nodes_.size() % 2;
    }

    // Return original input indices in unspecified order.
    [[nodiscard]] std::vector<std::size_t>
    query(const AABB2D<T> &bounds) const {
      std::vector<std::size_t> hits;
      if (!empty()) {
        query(0, bounds, hits);
      }
      return hits;
    }

    // Each pair indexes the original inputs of this tree and other, respectively.
    // Passing the same tree is equivalent to query_pairs(). Order is unspecified.
    [[nodiscard]] std::vector<index_pair> query_pairs(const BVH2D &other) const {
      std::vector<index_pair> hits;
      if (!empty() && !other.empty()) {
        collect_pairs(0, other, 0, hits);
      }
      return hits;
    }

    // Report each overlapping pair within this tree once, with first < second.
    [[nodiscard]] std::vector<index_pair> query_pairs() const {
      return query_pairs(*this);
    }
  };
} // namespace maotl
