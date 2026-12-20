#pragma once

#include "MaoTL/cmd_channel/cmd_info_array.hpp"
#include "MaoTL/serde/packer.hpp"
#include "MaoTL/serde/unpacker.hpp"
#include <concepts>
#include <cstdint>
#include <functional>
#include <future>
#include <limits>
#include <map>
#include <optional>

namespace maotl {
  enum class rpc_error_code : std::uint64_t {
    success = 0,
    unknown_command = 1,
    invalid_arguments = 2,
    execution_failed = 3
  };

  struct rpc_request {
    std::uint64_t request_id;
    std::uint64_t command_id;
    std::vector<std::byte> content;
  };

  struct rpc_response {
    std::uint64_t request_id;
    std::uint64_t error_code;
    std::vector<std::byte> content;
  };

  class rpc_error : public std::runtime_error {
    std::uint64_t code_;

  public:
    explicit rpc_error(std::uint64_t code)
        : std::runtime_error("remote RPC failed"), code_(code) {}
    std::uint64_t code() const noexcept { return code_; }
  };

  template <typename Result> struct rpc_call {
    std::uint64_t request_id;
    std::vector<std::byte> bytes;
    std::future<Result> result;
  };

  namespace detail {
    template <typename T> T unpack_rpc(std::span<const std::byte> bytes) {
      auto [value, end] = unpacker<T>(bytes);
      if (end != bytes.size())
        throw std::invalid_argument("trailing bytes in RPC message");
      return std::move(value);
    }

    template <typename Command, typename... Args>
    rpc_response execute_rpc(const rpc_request &request, Args &...args) {
      using Result = typename Command::result_type;
      static_assert(
          std::same_as<decltype(std::declval<Command &>().execcmd(args...)),
                       Result>);
      static_assert(!std::is_reference_v<Result>);

      std::optional<Command> command;
      try {
        command.emplace(unpack_rpc<Command>(request.content));
      } catch (...) {
        return {request.request_id,
                static_cast<std::uint64_t>(rpc_error_code::invalid_arguments),
                {}};
      }
      try {
        if constexpr (std::is_void_v<Result>) {
          command->execcmd(args...);
          return {request.request_id, 0, {}};
        } else {
          return {request.request_id, 0, packer(command->execcmd(args...))};
        }
      } catch (...) {
        return {request.request_id,
                static_cast<std::uint64_t>(rpc_error_code::execution_failed),
                {}};
      }
    }

    template <std::meta::info ns, typename... Args>
    consteval auto rpc_dispatch_table() {
      static constexpr auto types = command_types<ns>();
      using Entry = rpc_response (*)(const rpc_request &, Args &...);
      std::array<Entry, types.size()> table{};
      std::size_t index = 0;
      template for (constexpr auto type : types) {
        using Command = [:type:];
        table[index++] = &execute_rpc<Command, Args...>;
      }
      return table;
    }
  } // namespace detail

  // Transport-independent RPC endpoint. Access an instance from one thread.
  // Both peers must agree on the command namespace and serde representation.
  template <std::meta::info ns, typename... Args> class rpc_channel {
    using Completion =
        std::move_only_function<void(const rpc_response *, std::exception_ptr)>;
    std::map<std::uint64_t, Completion> pending_;
    std::uint64_t last_id_ = 0;
    static constexpr auto dispatch_table_ =
        detail::rpc_dispatch_table<ns, Args...>();

  public:
    rpc_channel() = default;
    rpc_channel(const rpc_channel &) = delete;
    rpc_channel &operator=(const rpc_channel &) = delete;

    template <typename Command>
    [[nodiscard]] rpc_call<typename Command::result_type>
    call(const Command &command) {
      using Result = typename Command::result_type;
      if (last_id_ == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("RPC request ID exhausted");
      const auto id = ++last_id_;
      auto bytes =
          packer(rpc_request{id, detail::cmdid<ns, Command>, packer(command)});
      std::promise<Result> promise;
      auto future = promise.get_future();
      pending_.emplace(id, [promise = std::move(promise)](
                               const rpc_response *response,
                               std::exception_ptr error) mutable {
        try {
          if (error)
            std::rethrow_exception(error);
          if (response->error_code != 0)
            throw rpc_error(response->error_code);
          if constexpr (std::is_void_v<Result>) {
            if (!response->content.empty())
              throw std::invalid_argument("unexpected RPC result");
            promise.set_value();
          } else {
            promise.set_value(detail::unpack_rpc<Result>(response->content));
          }
        } catch (...) {
          promise.set_exception(std::current_exception());
        }
      });
      return {id, std::move(bytes), std::move(future)};
    }

    [[nodiscard]] static std::vector<std::byte>
    dispatch(std::span<const std::byte> bytes, Args... args) {
      const auto request = detail::unpack_rpc<rpc_request>(bytes);
      if (request.command_id >= dispatch_table_.size())
        return packer(rpc_response{
            request.request_id,
            static_cast<std::uint64_t>(rpc_error_code::unknown_command),
            {}});
      return packer(dispatch_table_[request.command_id](request, args...));
    }

    // Returns false for an unknown or already completed request.
    bool receive(std::span<const std::byte> bytes) {
      const auto response = detail::unpack_rpc<rpc_response>(bytes);
      auto pending = pending_.extract(response.request_id);
      if (pending.empty())
        return false;
      pending.mapped()(&response, {});
      return true;
    }

    bool cancel(std::uint64_t id, std::exception_ptr error) {
      if (!error)
        throw std::invalid_argument("RPC cancellation requires an exception");
      auto pending = pending_.extract(id);
      if (pending.empty())
        return false;
      pending.mapped()(nullptr, std::move(error));
      return true;
    }
  };
} // namespace maotl
