#pragma once

#include "MaoTL/network/detail/stream_buffer.hpp"
#include "MaoTL/network/packet_header.hpp"
#include "MaoTL/network/socket_concepts.hpp"
#include <asio/redirect_error.hpp>

namespace maotl::network {
  // A connection's outgoing byte stream. Only committed bytes are sent.
  template <std::size_t BlockSize>
  class basic_sender : private detail::basic_stream_buffer<BlockSize> {
    using stream_buffer = detail::basic_stream_buffer<BlockSize>;
    bool writing_ = false;

    struct write_guard {
      bool &writing;
      explicit write_guard(bool &active) : writing(active) {
        if (writing)
          throw std::logic_error("sender already has a pending write");
        writing = true;
      }
      ~write_guard() { writing = false; }
    };

  public:
    static constexpr std::size_t max_buffers = 64;

    using stream_buffer::empty;
    using stream_buffer::front;
    using stream_buffer::size_bytes;
    using stream_buffer::stream_buffer;

    // One payload becomes one framed packet in the outgoing byte stream.
    void enqueue(std::span<const std::byte> payload) {
      if (payload.size() >
          std::numeric_limits<packet_size_type>::max() - packet_header_size)
        throw std::length_error("invalid packet size");
      const auto header =
          encode_packet_size(packet_header_size + payload.size());
      this->append(header, payload);
    }

    // Each descriptor covers the valid bytes of exactly one block.
    std::span<asio::const_buffer>
    buffers(std::span<asio::const_buffer> output) const {
      std::size_t count = 0;
      this->visit([&](std::span<const std::byte> part) {
        if (count == output.size())
          return false;
        output[count++] = asio::const_buffer(part.data(), part.size());
        return count < output.size();
      });
      return output.first(count);
    }

    void consume(std::size_t count) {
      if (writing_)
        throw std::logic_error("sender has a pending write");
      stream_buffer::consume(count);
    }

    void clear() {
      if (writing_)
        throw std::logic_error("sender has a pending write");
      stream_buffer::clear();
    }

    template <stream_socket Socket>
    std::size_t write_some(Socket &socket, asio::error_code &error) {
      this->check_owner();
      write_guard guard(writing_);
      if (empty()) {
        error.clear();
        return 0;
      }
      std::array<asio::const_buffer, max_buffers> output;
      const auto count = socket.write_some(buffers(output), error);
      stream_buffer::consume(count);
      return count;
    }

    template <stream_socket Socket>
    asio::awaitable<std::size_t> async_write_some(Socket &socket,
                                                  asio::error_code &error) {
      this->check_owner();
      write_guard guard(writing_);
      if (empty()) {
        error.clear();
        co_return 0;
      }
      std::array<asio::const_buffer, max_buffers> output;
      const auto count = co_await socket.async_write_some(
          buffers(output), asio::redirect_error(asio::use_awaitable, error));
      stream_buffer::consume(count);
      co_return count;
    }
  };
  using sender = basic_sender<default_block_size>;
} // namespace maotl::network
