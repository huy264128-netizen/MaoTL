#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <stdexcept>

namespace maotl::network {
  // The wire header is a single little-endian integer, including its own bytes.
  using packet_size_type = std::uint32_t;
  inline constexpr std::size_t packet_header_size = sizeof(packet_size_type);

  constexpr std::array<std::byte, packet_header_size>
  encode_packet_size(std::size_t size) {
    if (size < packet_header_size ||
        size > std::numeric_limits<packet_size_type>::max())
      throw std::length_error("invalid packet size");
    const auto value = static_cast<packet_size_type>(size);
    return {std::byte(value), std::byte(value >> 8), std::byte(value >> 16),
            std::byte(value >> 24)};
  }

  inline packet_size_type decode_packet_size(
      std::span<const std::byte, packet_header_size> header) noexcept {
#if defined(__GNUC__) || defined(__clang__)
    // Permit a single integer load at any byte offset within a block.
    using wire_uint32 [[gnu::aligned(1), gnu::may_alias]] = packet_size_type;
#else
    using wire_uint32 = packet_size_type;
#endif
    const auto size = *reinterpret_cast<const wire_uint32 *>(header.data());
    if constexpr (std::endian::native == std::endian::big)
      return std::byteswap(size);
    return size;
  }
} // namespace maotl::network
