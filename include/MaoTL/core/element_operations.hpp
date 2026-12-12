#pragma once
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <ranges>
#include <type_traits>
#include <utility>

namespace maotl {
  /// 将数组 `arr` 中的 `[from, from + count)` 右移 `dist` 个槽位。
  /// 源和目标范围均须落在已构造的数组内，可以重叠。
  /// 调用方可在移动后为腾出的槽位重新赋值。
  /// `count == 0` 或 `dist == 0` 时直接返回。
  template <typename T>
  void shift_elements_right(T *arr, std::size_t from, std::size_t count,
                            std::size_t dist) {
    if (count == 0 || dist == 0) {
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

  /// 将数组 `arr` 中的 `[from, from + count)` 左移 `dist` 个槽位。
  /// 要求 `dist <= from` 且两个范围在已构造的数组内。源和目标范围可重叠。
  /// `count == 0` 或 `dist == 0` 时直接返回。
  template <typename T>
  void shift_elements_left(T *arr, std::size_t from, std::size_t count,
                           std::size_t dist) {
    if (count == 0 || dist == 0) {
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

  /// 将 `src` 的前 `count` 个元素转移到 `dst`。两个范围须互不重叠。
  /// 源和目标槽位均须已构造。非平凡类型通过移动赋值转移。
  /// `count == 0` 时直接返回。
  template <typename T> void move_elements(T *dst, T *src, std::size_t count) {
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

  /// 将 `src` 的前 `count` 个元素复制到 `dst`。两个范围须互不重叠。
  /// 源和目标槽位均须已构造。`count == 0` 时直接返回。
  template <typename T>
  void copy_elements(T *dst, const T *src, std::size_t count) {
    if (count == 0) {
      return;
    }
    if constexpr (std::is_trivially_copyable_v<T>) {
      std::memcpy(dst, src, count * sizeof(T));
    } else {
      std::copy_n(src, count, dst);
    }
  }
} // namespace maotl
