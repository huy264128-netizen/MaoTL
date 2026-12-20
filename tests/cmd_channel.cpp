#include "test_suites.hpp"

#include "MaoTL/cmd_channel/cmd_channel.hpp"

#include <cassert>
#include <functional>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>

namespace cmd_channel_commands {
  struct Append {
    int value;
    void execcmd(std::vector<int> &out) { out.push_back(value); }
  };
  using AppendAlias = Append;

  struct Callback {
    std::function<void()> action;
    void execcmd(std::vector<int> &) { action(); }
  };

  struct MoveOnly {
    std::unique_ptr<int> value;
    std::shared_ptr<int> lifetime;
    void execcmd(std::vector<int> &out) { out.push_back(*value); }
  };
} // namespace cmd_channel_commands

void maotl_tests::cmd_channel() {
  using namespace cmd_channel_commands;
  using Channel =
      maotl::cmd_channel<^^cmd_channel_commands, std::vector<int> &>;
  static_assert(maotl::detail::get_cmd_type<^^cmd_channel_commands>(
                    maotl::detail::cmdid<^^cmd_channel_commands, Append>) ==
                ^^Append);

  std::vector<int> out;
  Channel channel;
  channel.send_buffer();
  auto failing_payload = std::make_shared<int>();
  std::weak_ptr<int> failed = failing_payload;
  channel.addto_buffer(Callback{[payload = std::move(failing_payload)] {
    throw std::runtime_error("command failed");
  }});
  AppendAlias first{0};
  channel.addto_buffer(first);
  channel.recieve_all(out);
  assert(out.empty());
  channel.send_buffer();
  for (int value : {1, 2, 3}) {
    channel.addto_buffer(Append{value});
    channel.send_buffer();
  }
  try {
    channel.recieve_all(out);
    assert(false);
  } catch (const std::runtime_error &) {
  }
  assert(failed.expired());
  assert(out.empty());

  // The first send fills the wrapped queue, and the second expands it.
  auto move_only = channel.bind<MoveOnly>();
  move_only(std::make_unique<int>(4), std::shared_ptr<int>{});
  channel.send_buffer();
  channel.addto_buffer(Append{5});
  channel.send_buffer();
  channel.recieve_all(out);
  assert((out == std::vector{0, 1, 2, 3, 4, 5}));

  std::weak_ptr<int> published, staged;
  {
    Channel pending;
    auto payload = std::make_shared<int>();
    published = payload;
    pending.addto_buffer(MoveOnly{{}, std::move(payload)});
    pending.send_buffer();
    payload = std::make_shared<int>();
    staged = payload;
    pending.addto_buffer(MoveOnly{{}, std::move(payload)});
    assert(!published.expired() && !staged.expired());
  }
  assert(published.expired() && staged.expired());

  constexpr auto append_id =
      maotl::detail::cmdid<^^cmd_channel_commands, Append>;
  channel.set_handler<Append>(append_id,
                              [](Append &command, std::vector<int> &values) {
                                values.push_back(-command.value);
                              });
  auto append = channel.bind<Append>();
  append(8);
  channel.send_buffer();
  channel.recieve_all(out);
  assert(out.back() == -8);

  struct Dynamic {
    int value;
    void execcmd(std::vector<int> &values) { values.push_back(value); }
  };
  constexpr std::size_t dynamic_id = 20;
  channel.register_command<Dynamic>(dynamic_id);
  auto dynamic = channel.bind<Dynamic>(dynamic_id);
  dynamic(9);
  channel.send_buffer();
  channel.recieve_all(out);
  assert(out.back() == 9);

  // Changing a queued ID's command type must never cast to the wrong type.
  dynamic(10);
  channel.send_buffer();
  channel.register_command<Append>(dynamic_id);
  try {
    channel.recieve_all(out);
    assert(false);
  } catch (const std::invalid_argument &) {
  }
  assert(out.back() == 9);
  assert(channel.unregister_command(dynamic_id));
  assert(!channel.unregister_command(dynamic_id));
  channel.addto_buffer(dynamic_id, Append{11});
  channel.send_buffer();
  try {
    channel.recieve_all(out);
    assert(false);
  } catch (const std::out_of_range &) {
  }
  std::cout << "[PASS] cmd_channel batching, FIFO, exceptions and ownership\n";
}
