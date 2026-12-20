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
#include <memory>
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

    template <typename Command, typename Handler, typename... Args>
    rpc_response execute_rpc(const rpc_request &request, Handler &handler,
                             Args &...args) {
      using Result = typename Command::result_type;
      static_assert(
          std::same_as<std::invoke_result_t<Handler &, Command &, Args &...>,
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
          std::invoke(handler, *command, args...);
          return {request.request_id, 0, {}};
        } else {
          return {request.request_id, 0,
                  packer(std::invoke(handler, *command, args...))};
        }
      } catch (...) {
        return {request.request_id,
                static_cast<std::uint64_t>(rpc_error_code::execution_failed),
                {}};
      }
    }

  } // namespace detail

  // Transport-independent RPC endpoint. Access an instance from one thread.
  // Both peers must agree on the command namespace and serde representation.
  template <std::meta::info ns, typename... Args> class rpc_channel {
    using Completion =
        std::function<void(const rpc_response *, std::exception_ptr)>;
    using Entry = std::function<rpc_response(const rpc_request &, Args &...)>;
    std::vector<Entry> dispatch_table_;
    std::map<std::uint64_t, Completion> pending_;
    std::uint64_t last_id_ = 0;

  public:
    rpc_channel() {
      static constexpr auto types = detail::command_types<ns>();
      constexpr auto count = types.size();
      dispatch_table_.reserve(count);
      std::uint64_t id = 0;
      template for (constexpr auto type : types) {
        using Command = [:type:];
        register_command<Command>(id++);
      }
    }

    // Register or replace a command at an agreed ID; sparse slots are disabled.
    template <typename Command> void register_command(std::uint64_t id) {
      set_handler<Command>(
          id, [](Command &command, Args &...args) -> decltype(auto) {
            return command.execcmd(args...);
          });
    }

    template <typename Command, typename Handler>
    void set_handler(std::uint64_t id, Handler handler) {
      if (id >= dispatch_table_.max_size())
        throw std::length_error("RPC command ID exceeds table capacity");
      Entry entry = [handler = std::move(handler)](const rpc_request &request,
                                                   Args &...args) mutable {
        return detail::execute_rpc<Command>(request, handler, args...);
      };
      if (id >= dispatch_table_.size())
        dispatch_table_.resize(static_cast<std::size_t>(id) + 1);
      dispatch_table_[id] = std::move(entry);
    }

    bool unregister_command(std::uint64_t id) {
      if (id >= dispatch_table_.size() || !dispatch_table_[id])
        return false;
      dispatch_table_[id] = {};
      return true;
    }

    template <typename Command> static consteval std::uint64_t command_id() {
      return detail::cmdid<ns, Command>;
    }

    // Bind an ID to a typed callable; the channel must outlive the callable.
    template <typename Command>
    [[nodiscard]] auto bind(std::uint64_t id = command_id<Command>()) & {
      return [this, id](auto &&...params) {
        return call(id, Command{std::forward<decltype(params)>(params)...});
      };
    }

    rpc_channel(const rpc_channel &) = delete;
    rpc_channel &operator=(const rpc_channel &) = delete;

    template <typename Command>
    [[nodiscard]] rpc_call<typename Command::result_type>
    call(const Command &command) {
      return call(detail::cmdid<ns, Command>, command);
    }

    template <typename Command>
    [[nodiscard]] rpc_call<typename Command::result_type>
    call(std::uint64_t command_id, const Command &command) {
      using Result = typename Command::result_type;
      if (last_id_ == std::numeric_limits<std::uint64_t>::max())
        throw std::overflow_error("RPC request ID exhausted");
      const auto id = ++last_id_;
      auto bytes = packer(rpc_request{id, command_id, packer(command)});
      auto promise = std::make_shared<std::promise<Result>>();
      auto future = promise->get_future();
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
            promise->set_value();
          } else {
            promise->set_value(detail::unpack_rpc<Result>(response->content));
          }
        } catch (...) {
          promise->set_exception(std::current_exception());
        }
      });
      return {id, std::move(bytes), std::move(future)};
    }

    [[nodiscard]] std::vector<std::byte>
    dispatch(std::span<const std::byte> bytes, Args... args) {
      const auto request = detail::unpack_rpc<rpc_request>(bytes);
      if (request.command_id >= dispatch_table_.size() ||
          !dispatch_table_[request.command_id])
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
