#pragma once
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>
namespace maotl {
  namespace detail {
    using serde_length_type = std::uint64_t;
  }

  template <typename T>
  concept packable =
      requires(const T t, std::span<const std::byte> data, std::size_t start) {
        { t.pack() } -> std::same_as<std::vector<std::byte>>;
        { T::unpack(data, start) } -> std::same_as<std::pair<T, std::size_t>>;
      };

  template <typename T> inline constexpr bool is_std_vector_v = false;

  template <typename T, typename Alloc>
  inline constexpr bool is_std_vector_v<std::vector<T, Alloc>> = true;

  template <typename T> inline constexpr bool is_std_span_v = false;

  template <typename T, std::size_t Extent>
  inline constexpr bool is_std_span_v<std::span<T, Extent>> = true;
} // namespace maotl
