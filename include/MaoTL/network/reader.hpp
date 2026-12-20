#pragma once

#include "MaoTL/network/detail/stream_buffer.hpp"
#include "MaoTL/network/packet_header.hpp"
#include "MaoTL/network/socket_concepts.hpp"
#include <asio/redirect_error.hpp>
#include <deque>

namespace maotl::network {
  // A connection's incoming byte stream and completed packet queue.
  template <std::size_t BlockSize>
  class basic_reader : private detail::basic_stream_buffer<BlockSize> {
    using stream_buffer = detail::basic_stream_buffer<BlockSize>;
    std::deque<basic_packet<BlockSize>> packets_;
    std::size_t next_length_ = 0;

    void parse_ready() {
      while (!empty()) {
        if (next_length_ == 0) {
          if (size_bytes() < packet_header_size)
            return;
          const auto first = front();
          packet_size_type length;
          if (first.size() >= packet_header_size) {
            length =
                decode_packet_size(first.template first<packet_header_size>());
          } else {
            alignas(packet_size_type) std::array<std::byte, packet_header_size>
                header;
            peek(header);
            length = decode_packet_size(header);
          }
          if (length < packet_header_size)
            throw std::length_error("invalid packet size");
          next_length_ = length;
        }
        if (next_length_ > size_bytes())
          return;

        // Allocate queue storage before transferring any stream ownership.
        packets_.emplace_back();
        packets_.back() = std::move(*this->extract(next_length_));
        next_length_ = 0;
      }
    }

  public:
    using stream_buffer::empty;
    using stream_buffer::front;
    using stream_buffer::prepare;
    using stream_buffer::size_bytes;
    using stream_buffer::stream_buffer;

    void commit(std::size_t count) {
      stream_buffer::commit(count);
      parse_ready();
    }

    void clear() {
      stream_buffer::clear();
      packets_.clear();
      next_length_ = 0;
    }

    std::size_t packet_count() const noexcept { return packets_.size(); }

    [[nodiscard]] std::optional<basic_packet<BlockSize>> pop_packet() {
      this->check_owner();
      if (packets_.empty())
        return std::nullopt;
      auto result = std::move(packets_.front());
      packets_.pop_front();
      return result;
    }

    // Peek at a protocol header, including one that crosses a block boundary.
    bool peek(std::span<std::byte> output) const {
      if (output.size() > size_bytes())
        return false;
      if (output.empty())
        return true;
      this->visit([&](std::span<const std::byte> part) {
        const auto count = (std::min)(output.size(), part.size());
        std::copy_n(part.begin(), count, output.begin());
        output = output.subspan(count);
        return !output.empty();
      });
      return true;
    }

    template <stream_socket Socket>
    std::size_t read_some(Socket &socket, asio::error_code &error,
                          std::size_t limit = BlockSize) {
      auto input = prepare(limit);
      if (input.empty()) {
        error.clear();
        return 0;
      }
      std::size_t count;
      try {
        count = socket.read_some(
            asio::mutable_buffer(input.data(), input.size()), error);
      } catch (...) {
        stream_buffer::commit(0);
        throw;
      }
      commit(count);
      return count;
    }

    template <stream_socket Socket>
    asio::awaitable<std::size_t>
    async_read_some(Socket &socket, asio::error_code &error,
                    std::size_t limit = BlockSize) {
      auto input = prepare(limit);
      if (input.empty()) {
        error.clear();
        co_return 0;
      }
      std::size_t count;
      try {
        count = co_await socket.async_read_some(
            asio::mutable_buffer(input.data(), input.size()),
            asio::redirect_error(asio::use_awaitable, error));
      } catch (...) {
        stream_buffer::commit(0);
        throw;
      }
      commit(count);
      co_return count;
    }
  };
  using reader = basic_reader<default_block_size>;
} // namespace maotl::network
