#pragma once

#include "MaoTL/algorithm/insert_sort.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <functional>
#include <iterator>
#include <ranges> // IWYU pragma: keep
#include <span>
#include <utility>
#include <vector>

#ifndef STABLE_SORT_MINIUM_BLOCK_SIZE
#define STABLE_SORT_MINIUM_BLOCK_SIZE 16
#endif

#ifndef MAOTL_STABLE_SORT_MERGE_UNROLL_SIZE
#define MAOTL_STABLE_SORT_MERGE_UNROLL_SIZE 16
#endif

namespace maotl {
namespace detail {
template <bool HasRightRun = true, typename T, std::size_t N, typename Compare>
constexpr void stable_sort_merge(std::span<T, N> dest, T *source,
                                 std::size_t left_size, Compare &compare) {
  std::size_t lp = 0;
  std::size_t rp = left_size;
  const std::size_t right = dest.size();
  constexpr std::size_t max_unrolled_merge = 32;

  if constexpr (N == std::dynamic_extent || N > max_unrolled_merge) {
    const auto write = [&](std::size_t i) {
      // 相等时先取左块，保留元素的原始顺序。
      if (std::invoke(compare, std::as_const(source[rp]),
                      std::as_const(source[lp]))) {
        dest[i] = std::move(source[rp++]);
      } else {
        dest[i] = std::move(source[lp++]);
      }
    };

    std::size_t i = 0;
    constexpr std::size_t width = MAOTL_STABLE_SORT_MERGE_UNROLL_SIZE;
    if constexpr (width != 0) {
      // 每一侧都够一整段，段内就能直接比较，无需逐次检查边界。
      while (left_size - lp >= width && right - rp >= width) {
        template for (constexpr std::size_t offset :
                      std::views::iota(std::size_t{0}, width)) {
          write(i + offset);
        }
        i += width;
      }
    }
    while (lp < left_size && rp < right) {
      write(i++);
    }
    if (lp < left_size) {
      std::move(source + lp, source + left_size, dest.data() + i);
    } else {
      std::move(source + rp, source + right, dest.data() + i);
    }
  } else {
    template for (constexpr std::size_t i :
                  std::views::iota(std::size_t{0}, N)) {
      if constexpr (!HasRightRun) {
        dest[i] = std::move(source[i]);
      } else if (rp == right ||
                 (lp < left_size &&
                  !std::invoke(compare, std::as_const(source[rp]),
                               std::as_const(source[lp])))) {
        dest[i] = std::move(source[lp++]);
      } else {
        dest[i] = std::move(source[rp++]);
      }
    }
  }
}
} // namespace detail

template <typename T, typename Compare = std::less<>, std::size_t N>
constexpr void stable_sort(std::span<T, N> data, Compare compare = {}) {
  constexpr std::size_t B = STABLE_SORT_MINIUM_BLOCK_SIZE;
  static_assert(std::has_single_bit(B));

  if constexpr (N == std::dynamic_extent) {
    const std::size_t n = data.size();
    if (n <= B) {
      insertion_sort(data, std::ref(compare));
      return;
    }

    const std::size_t full_blocks = n / B;
    for (std::size_t i = 0; i < full_blocks; ++i) {
      insertion_sort(data.subspan(i * B).template first<B>(),
                     std::ref(compare));
    }
    if (const std::size_t tail = n % B; tail > 1) {
      insertion_sort(data.last(tail), std::ref(compare));
    }

    std::vector<T> buffer(std::make_move_iterator(data.begin()),
                          std::make_move_iterator(data.end()));
    T *source = buffer.data();
    T *target = data.data();
    const std::size_t passes = std::bit_width((n - 1) / B);
    for (std::size_t pass = 0; pass < passes; ++pass) {
      const std::size_t step = B << pass;
      for (std::size_t left = 0; left < n;) {
        const std::size_t mid = left + std::min(step, n - left);
        const std::size_t right = mid + std::min(step, n - mid);
        detail::stable_sort_merge(std::span<T>{target + left, right - left},
                                  source + left, mid - left, compare);
        left = right;
      }
      std::swap(source, target);
    }
    if (source != data.data()) {
      std::move(source, source + n, data.data());
    }
  } else if constexpr (N <= B) {
    insertion_sort(data, std::ref(compare));
  } else {
    constexpr std::size_t full_blocks = N / B;
    for (std::size_t i = 0; i < full_blocks; ++i) {
      insertion_sort(data.subspan(i * B).template first<B>(),
                     std::ref(compare));
    }
    if constexpr (constexpr std::size_t tail = N % B; tail > 1) {
      insertion_sort(data.template last<tail>(), std::ref(compare));
    }

    std::array<T, N> buffer;
    T *source = data.data();
    T *target = buffer.data();
    constexpr std::size_t passes = std::bit_width((N - 1) / B);
    template for (constexpr std::size_t pass :
                  std::views::iota(std::size_t{0}, passes)) {
      constexpr std::size_t step = B << pass;
      constexpr std::size_t pairs = (N - 1) / step / 2 + 1;
      template for (constexpr std::size_t pair :
                    std::views::iota(std::size_t{0}, pairs)) {
        constexpr std::size_t left = pair * step * 2;
        constexpr std::size_t mid = left + std::min(step, N - left);
        constexpr std::size_t right = mid + std::min(step, N - mid);
        detail::stable_sort_merge<(mid < right)>(
            std::span<T, right - left>{target + left, right - left},
            source + left, mid - left, compare);
      }
      std::swap(source, target);
    }
    if constexpr (passes % 2 != 0) {
      std::move(source, source + N, data.data());
    }
  }
}
} // namespace maotl
