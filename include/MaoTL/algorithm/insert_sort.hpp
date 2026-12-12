#pragma once

#include <cstddef>
#include <functional>
#include <ranges> // IWYU pragma: keep
#include <span>
#include <utility>

namespace maotl {
  template <typename T, typename Compare = std::less<>, std::size_t N>
  constexpr void insertion_sort(std::span<T, N> data, Compare compare = {}) {
    const auto insert = [&](std::size_t i) {
      auto key = std::move(data[i]);
      auto j = i;
      while (j != 0 && std::invoke(compare, key, data[j - 1])) {
        data[j] = std::move(data[j - 1]);
        --j;
      }
      data[j] = std::move(key);
    };

    if constexpr (N == std::dynamic_extent) {
      for (std::size_t i = 1; i < data.size(); ++i) {
        insert(i);
      }
    } else if constexpr (N > 1) {
      template for (constexpr std::size_t i :
                    std::views::iota(std::size_t{1}, N)) {
        insert(i);
      }
    }
  }
} // namespace maotl
