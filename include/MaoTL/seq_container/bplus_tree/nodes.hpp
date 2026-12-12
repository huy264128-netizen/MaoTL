#pragma once
#include <array>
#include <concepts>
#include <cstddef>
#include <limits>
namespace maotl::bplustree {
  template <std::unsigned_integral IndexType = std::size_t>
  inline constexpr IndexType null_node_v =
      std::numeric_limits<IndexType>::max();

  inline constexpr std::size_t null_node = null_node_v<std::size_t>;

  template <typename T, std::size_t N,
            std::unsigned_integral IndexType = std::size_t>
  struct leaf_node {
    IndexType prev = null_node_v<IndexType>;
    IndexType next = null_node_v<IndexType>;
    IndexType size = 0;
    std::array<T, N> elements;
  };

  template <typename Metadata, std::size_t N,
            std::unsigned_integral IndexType = std::size_t>
  struct internal_node {
    IndexType size = 0;
    Metadata metadata;
    std::array<IndexType, N> children;
  };
} // namespace maotl::bplustree
