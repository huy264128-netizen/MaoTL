#pragma once
#include <bit>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <ranges> // IWYU pragma: keep
#include <span>
#include <type_traits>
#ifndef MAOTL_FENWICK_MAX_UNROLL_SIZE
#define MAOTL_FENWICK_MAX_UNROLL_SIZE 128
#endif
#ifndef MAOTL_FENWICK_ENCODE_BLOCK_SIZE
#define MAOTL_FENWICK_ENCODE_BLOCK_SIZE 32
#endif

#if defined(__GNUC__) && !defined(__clang__)
#define MAOTL_FENWICK_NOVECTOR _Pragma("GCC novector")
#elif defined(__clang__)
#define MAOTL_FENWICK_NOVECTOR _Pragma("clang loop vectorize(disable)")
#else
#define MAOTL_FENWICK_NOVECTOR
#endif

static_assert(std::has_single_bit(std::size_t{MAOTL_FENWICK_MAX_UNROLL_SIZE}),
              "MAOTL_FENWICK_MAX_UNROLL_SIZE must be a power of two");
static_assert(std::has_single_bit(std::size_t{MAOTL_FENWICK_ENCODE_BLOCK_SIZE}),
              "MAOTL_FENWICK_ENCODE_BLOCK_SIZE must be a power of two");
static_assert(MAOTL_FENWICK_ENCODE_BLOCK_SIZE <= MAOTL_FENWICK_MAX_UNROLL_SIZE,
              "MAOTL_FENWICK_ENCODE_BLOCK_SIZE must not exceed "
              "MAOTL_FENWICK_MAX_UNROLL_SIZE");
namespace maotl::fenwick {
template <std::unsigned_integral T>
[[nodiscard]] constexpr T next_node(T x) noexcept {
  return static_cast<T>(x | (x + 1));
}
template <std::unsigned_integral T>
[[nodiscard]] constexpr T last_node(T x) noexcept {
  return static_cast<T>((x & (x + 1)) - 1);
}
//
template <typename T, size_t N> constexpr void encode(std::span<T, N> data) {
  if constexpr (N != std::dynamic_extent &&
                N <= MAOTL_FENWICK_MAX_UNROLL_SIZE) {
    template for (constexpr size_t i : std::views::iota(std::size_t{0}, N)) {
      constexpr size_t j = next_node(i);
      if constexpr (j < N) {
        data[j] += data[i];
      }
    }
  } else {
    const std::size_t n = data.size();
    constexpr std::size_t B = MAOTL_FENWICK_ENCODE_BLOCK_SIZE;
    std::size_t b = 0;
    MAOTL_FENWICK_NOVECTOR
    for (; b + B <= n; b += B) {
      encode(std::span<T, B>(data.data() + b, B));
      const std::size_t tail = b + B - 1;
      const std::size_t parent = next_node(tail);
      if (parent < n) {
        data[parent] += data[tail];
      }
    }
    for (std::size_t i : std::views::iota(b, n)) {
      std::size_t j = next_node(i);
      if (j < n) {
        data[j] += data[i];
      }
    }
  }
}
//
template <typename T, size_t N> constexpr void decode(std::span<T, N> data) {
  if constexpr (N != std::dynamic_extent &&
                N <= MAOTL_FENWICK_MAX_UNROLL_SIZE) {
    template for (constexpr size_t i :
                  std::views::iota(std::size_t{0}, N) | std::views::reverse) {
      constexpr size_t j = next_node(i);
      if constexpr (j < N) {
        data[j] -= data[i];
      }
    }
  } else {
    const std::size_t n = data.size();
    constexpr std::size_t B = MAOTL_FENWICK_ENCODE_BLOCK_SIZE;
    const std::size_t b = n & ~std::size_t{B - 1};
    for (std::size_t i : std::views::iota(b, n) | std::views::reverse) {
      std::size_t j = next_node(i);
      if (j < n) {
        data[j] -= data[i];
      }
    }
    MAOTL_FENWICK_NOVECTOR
    for (std::size_t pos = b; pos > 0; pos -= B) {
      const std::size_t tail = pos - 1;
      const std::size_t parent = next_node(tail);
      if (parent < n) {
        data[parent] -= data[tail];
      }
      decode(std::span<T, B>(data.data() + (pos - B), B));
    }
  }
}
//
template <typename T, std::size_t N>
constexpr void add(std::span<T, N> data, std::type_identity_t<T> value,
                   std::size_t position) {
  assert(position < data.size());
  [[assume(position < data.size())]];

  do {
    data[position] += value;
    position = next_node(position);
  } while (position < data.size());
}
template <typename T, std::size_t N>
[[nodiscard]] constexpr auto query(std::span<T, N> data, std::size_t position)
    -> std::remove_cv_t<T> {
  assert(position < data.size());
  [[assume(position < data.size())]];

  std::remove_cv_t<T> result = data[position];
  while ((position = last_node(position)) != SIZE_MAX) {
    result += data[position];
  }
  return result;
}
template <typename T, std::size_t N>
[[nodiscard]] constexpr auto get(std::span<T, N> data, std::size_t position)
    -> std::remove_cv_t<T> {
  assert(position < data.size());
  [[assume(position < data.size())]];

  std::remove_cv_t<T> result = data[position];
  const auto end = last_node(position);

  for (--position; position != end; position = last_node(position)) {
    result -= data[position];
  }

  return result;
}
template <typename T, std::size_t N>
constexpr void set(std::span<T, N> data, std::type_identity_t<T> value,
                   std::size_t position) {
  assert(position < data.size());
  [[assume(position < data.size())]];
  const T delta = value - get(data, position);
  add(data, delta, position);
}
template <typename T, std::size_t N>
constexpr size_t lower_bound(std::span<T, N> data,
                             std::type_identity_t<T> value) {
  using Type = std::remove_cv_t<T>;
  size_t result = 0;
  Type current_value = 0;
  if constexpr (N == std::dynamic_extent) {
    for (std::size_t i :
         std::views::iota(std::size_t(0),
                          static_cast<size_t>(std::bit_width(data.size()))) |
             std::views::reverse) {
      const size_t step = std::size_t{1} << i;
      if (step + result > data.size())
        continue;
      if (data[result + step - 1] + current_value < value) {
        result += step;
        current_value += data[result - 1];
      }
    }
  } else {

    template for (constexpr std::size_t i :
                  std::views::iota(std::size_t(0),
                                   static_cast<size_t>(std::bit_width(N))) |
                      std::views::reverse) {

      constexpr size_t step = std::size_t{1} << i;
      if constexpr ((N & step) == 0) {
        if (result + step > N)
          continue;
      }
      if (step + result > data.size())
        continue;
      if (data[result + step - 1] + current_value < value) {
        result += step;
        current_value += data[result - 1];
      }
    }
  }
  return result;
}
template <typename T, std::size_t N>
constexpr size_t upper_bound(std::span<T, N> data,
                             std::type_identity_t<T> value) {
  using Type = std::remove_cv_t<T>;
  size_t result = 0;
  Type current_value = 0;
  if constexpr (N == std::dynamic_extent) {
    for (std::size_t i :
         std::views::iota(std::size_t(0),
                          static_cast<size_t>(std::bit_width(data.size()))) |
             std::views::reverse) {
      const size_t step = std::size_t{1} << i;
      if (step + result > data.size())
        continue;
      if (data[result + step - 1] + current_value <= value) {
        result += step;
        current_value += data[result - 1];
      }
    }
  } else {

    template for (constexpr std::size_t i :
                  std::views::iota(std::size_t(0),
                                   static_cast<size_t>(std::bit_width(N))) |
                      std::views::reverse) {

      constexpr size_t step = std::size_t{1} << i;
      if constexpr ((N & step) == 0) {
        if (result + step > N)
          continue;
      }
      if (step + result > data.size())
        continue;
      if (data[result + step - 1] + current_value <= value) {
        result += step;
        current_value += data[result - 1];
      }
    }
  }
  return result;
}
} // namespace maotl::fenwick
