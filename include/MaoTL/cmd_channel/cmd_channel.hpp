#pragma once
#include "MaoTL/cmd_channel/cmd_info_array.hpp"
#include "MaoTL/cmd_channel/execcmd.hpp"
#include <algorithm>
#include <concepts>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <meta>
#include <mutex>
#include <stdexcept>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

namespace maotl {
  // In-process channel with one sender and one receiver. Use the same complete
  // command namespace in every translation unit. Both ends must finish before
  // the channel is destroyed.
  template <std::meta::info ns, typename... Args> class cmd_channel {
    using cmd_payload = std::unique_ptr<void, void (*)(void *) noexcept>;

  public:
    struct cmd_struct {
      std::size_t id;
      cmd_payload content;
      const std::type_info *type = nullptr;
    };

  private:
    struct entry {
      const std::type_info *type = nullptr;
      std::function<void(void *, Args &...)> execute;
    };
    std::vector<entry> execcmds;

    std::vector<cmd_struct> *circle_queue = nullptr;
    std::vector<cmd_struct> receiver_buffer;
    std::size_t receiver_pos = 0;

    // head 是下一次读取位置，tail 是下一次写入位置。
    std::size_t head = 0, tail = 0;
    std::size_t total_size = 0; // 队列总槽位数
    std::size_t queue_size = 0; // 已占用槽位数
    std::mutex queue_mutex;

    // The sender holds queue_mutex while replacing the ring and its indices.
    void expand_queue() {
      constexpr auto max_slots =
          std::numeric_limits<std::size_t>::max() / sizeof(*circle_queue);
      if (total_size > max_slots / 2) {
        throw std::length_error("cmd_channel queue capacity overflow");
      }

      const auto new_size = total_size == 0 ? 1 : total_size * 2;
      auto *expanded = new std::vector<cmd_struct>[new_size];
      if (queue_size != 0) {
        const auto first_count = std::min(queue_size, total_size - head);
        std::move(circle_queue + head, circle_queue + head + first_count,
                  expanded);
        std::move(circle_queue, circle_queue + (queue_size - first_count),
                  expanded + first_count);
      }

      delete[] circle_queue;
      circle_queue = expanded;
      total_size = new_size;
      head = 0;
      tail = queue_size;
    }

  public:
    // Staging buffer owned and accessed by the sender.
    std::vector<cmd_struct> sender_buffer;

    cmd_channel() {
      static constexpr auto types = detail::command_types<ns>();
      constexpr auto count = types.size();
      execcmds.reserve(count);
      std::size_t id = 0;
      template for (constexpr auto type : types) {
        using Command = [:type:];
        register_command<Command>(id++);
      }
    }

    // Registration belongs to the receiver, between recieve_all calls.
    template <typename Command> void register_command(std::size_t id) {
      set_handler<Command>(id, [](Command &command, Args &...args) {
        command.execcmd(args...);
      });
    }

    template <typename Command, typename Handler>
    void set_handler(std::size_t id, Handler handler) {
      if (id >= execcmds.max_size())
        throw std::length_error("command ID exceeds table capacity");
      entry value{
          &typeid(Command),
          [handler = std::move(handler)](void *command, Args &...args) mutable {
            std::invoke(handler, *static_cast<Command *>(command), args...);
          }};
      if (id >= execcmds.size())
        execcmds.resize(id + 1);
      execcmds[id] = std::move(value);
    }

    bool unregister_command(std::size_t id) {
      if (id >= execcmds.size() || !execcmds[id].execute)
        return false;
      execcmds[id] = {};
      return true;
    }

    template <typename Command> static consteval std::size_t command_id() {
      return detail::cmdid<ns, Command>;
    }

    // Bind an ID to a typed callable that stages a command on the sender.
    template <typename Command>
    [[nodiscard]] auto bind(std::size_t id = command_id<Command>()) & {
      return [this, id](auto &&...params) {
        addto_buffer(id, Command{std::forward<decltype(params)>(params)...});
      };
    }

    cmd_channel(const cmd_channel &) = delete;
    cmd_channel &operator=(const cmd_channel &) = delete;
    ~cmd_channel() { delete[] circle_queue; }

    template <typename T>
      requires detail::is_command<std::remove_cvref_t<T>, Args...> &&
               std::constructible_from<std::remove_cvref_t<T>, T>
    [[nodiscard]] static cmd_struct make_cmd_struct(T &&cmd) {
      using Command = std::remove_cvref_t<T>;
      return make_cmd_struct(detail::cmdid<ns, Command>, std::forward<T>(cmd));
    }

    template <typename T>
      requires std::constructible_from<std::remove_cvref_t<T>, T>
    [[nodiscard]] static cmd_struct make_cmd_struct(std::size_t id, T &&cmd) {
      using Command = std::remove_cvref_t<T>;
      return {id,
              cmd_payload(new Command(std::forward<T>(cmd)),
                          [](void *ptr) noexcept {
                            delete static_cast<Command *>(ptr);
                          }),
              &typeid(Command)};
    }

    template <typename T>
      requires detail::is_command<std::remove_cvref_t<T>, Args...> &&
               std::constructible_from<std::remove_cvref_t<T>, T>
    void addto_buffer(T &&cmd) {
      sender_buffer.push_back(make_cmd_struct(std::forward<T>(cmd)));
    }

    template <typename T>
      requires std::constructible_from<std::remove_cvref_t<T>, T>
    void addto_buffer(std::size_t id, T &&cmd) {
      sender_buffer.push_back(make_cmd_struct(id, std::forward<T>(cmd)));
    }

    // Called by the sender, along with addto_buffer.
    void send_buffer() {
      if (sender_buffer.empty()) {
        return;
      }
      std::lock_guard lock(queue_mutex);
      if (queue_size == total_size) {
        expand_queue();
      }
      sender_buffer.swap(circle_queue[tail]);
      tail = (tail + 1) % total_size;
      ++queue_size;
    }

    // Called by the receiver without re-entry. Each command gets the receiver's
    // context as lvalues. If a command throws, the next call resumes with the
    // following command.
    void recieve_all(Args... args) {
      while (true) {
        if (receiver_pos == receiver_buffer.size()) {
          // Return the drained buffer's capacity to the ring slot for reuse.
          receiver_buffer.clear();
          receiver_pos = 0;
          std::lock_guard lock(queue_mutex);
          if (queue_size == 0) {
            return;
          }
          receiver_buffer.swap(circle_queue[head]);
          head = (head + 1) % total_size;
          --queue_size;
        }
        while (receiver_pos < receiver_buffer.size()) {
          auto cmd = std::move(receiver_buffer[receiver_pos++]);
          if (cmd.id >= execcmds.size() || !execcmds[cmd.id].execute)
            throw std::out_of_range("unknown command ID");
          const auto &entry = execcmds[cmd.id];
          if (!cmd.type || *entry.type != *cmd.type)
            throw std::invalid_argument("command type does not match ID");
          entry.execute(cmd.content.get(), args...);
        }
      }
    }
  };
} // namespace maotl
