#pragma once
#include <concepts>
namespace maotl {
  template <std::unsigned_integral T>
  [[nodiscard]] constexpr T lowbit(T x) noexcept {
    return static_cast<T>(x & -x);
  }
} // namespace maotl
