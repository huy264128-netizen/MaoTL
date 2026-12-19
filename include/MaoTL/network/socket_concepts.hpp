#pragma once

#include <asio/any_io_executor.hpp>
#include <asio/buffer.hpp>
#include <asio/error_code.hpp>
#include <asio/use_awaitable.hpp>
#include <concepts>
#include <cstddef>

namespace maotl::network {
  // A byte-stream socket with the Asio synchronous and coroutine
  // interfaces. The endpoint type is supplied by the socket's protocol.
  template <typename T>
  concept stream_socket =
      requires(T &socket, const T &const_socket,
               const typename T::endpoint_type &endpoint,
               asio::mutable_buffer input, asio::const_buffer output,
               asio::error_code &error) {
        { socket.get_executor() } -> std::convertible_to<asio::any_io_executor>;
        { const_socket.is_open() } -> std::same_as<bool>;

        socket.connect(endpoint, error);
        {
          socket.async_connect(endpoint, asio::use_awaitable)
        } -> std::same_as<asio::awaitable<void>>;

        { socket.read_some(input, error) } -> std::same_as<std::size_t>;
        { socket.write_some(output, error) } -> std::same_as<std::size_t>;
        {
          socket.async_read_some(input, asio::use_awaitable)
        } -> std::same_as<asio::awaitable<std::size_t>>;
        {
          socket.async_write_some(output, asio::use_awaitable)
        } -> std::same_as<asio::awaitable<std::size_t>>;

        socket.cancel(error);
        socket.shutdown(T::shutdown_both, error);
        socket.close(error);
      };
} // namespace maotl::network
