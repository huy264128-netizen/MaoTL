#pragma once
#include "MaoTL/seq_container/fenwick_tree/func.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <span>

namespace maotl::fenwick {

  template <typename T, std::size_t N>
  class fenwick_tree final : public std::array<T, N> {
    using Base = std::array<T, N>;

    constexpr auto view() noexcept { return std::span<T, N>{*this}; }

    constexpr auto view() const noexcept {
      return std::span<const T, N>{*this};
    }

  public:
    constexpr fenwick_tree() : Base{} {}

    constexpr explicit fenwick_tree(std::span<const T, N> raw_data) {
      std::ranges::copy(raw_data, this->begin());
      ::maotl::fenwick::encode(view());
    }

    constexpr T get(std::size_t position) const noexcept {
      return ::maotl::fenwick::get(view(), position);
    }

    constexpr void set(T value, std::size_t position) noexcept {
      ::maotl::fenwick::set(view(), value, position);
    }

    constexpr T query(std::size_t position) const noexcept {
      return ::maotl::fenwick::query(view(), position);
    }

    constexpr void add(T value, std::size_t position) noexcept {
      ::maotl::fenwick::add(view(), value, position);
    }

    constexpr std::size_t lower_bound(T value) const noexcept {
      return ::maotl::fenwick::lower_bound(view(), value);
    }

    constexpr std::size_t upper_bound(T value) const noexcept {
      return ::maotl::fenwick::upper_bound(view(), value);
    }
  };

} // namespace maotl::fenwick
