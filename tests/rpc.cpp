#include "MaoTL/rpc/rpc_channel.hpp"
#include "test_suites.hpp"

#include <cassert>
#include <string>

namespace rpc_commands {
  struct Add {
    using result_type = int;
    int value;
    int execcmd(int &total) { return total += value; }
  };

  struct Clear {
    using result_type = void;
    void execcmd(int &total) { total = 0; }
  };

  struct Fail {
    using result_type = std::string;
    result_type execcmd(int &) { throw std::runtime_error("failure"); }
  };
} // namespace rpc_commands

struct Multiply {
  using result_type = int;
  int value;
  int execcmd(int &total) { return total *= value; }
};

void maotl_tests::rpc() {
  using Channel = maotl::rpc_channel<^^rpc_commands, int &>;
  using namespace rpc_commands;
  Channel client;
  Channel server;
  int total = 0;
  auto add = client.bind<Add>();
  auto first = add(7);
  auto second = add(3);
  auto first_reply = server.dispatch(first.bytes, total);
  auto second_reply = server.dispatch(second.bytes, total);
  assert(client.receive(second_reply));
  assert(client.receive(first_reply));
  assert(second.result.get() == 10 && first.result.get() == 7);
  assert(!client.receive(first_reply));

  auto clear_command = client.bind<Clear>();
  auto clear = clear_command();
  assert(client.receive(server.dispatch(clear.bytes, total)));
  clear.result.get();
  assert(total == 0);

  auto fail = client.call(Fail{});
  assert(client.receive(server.dispatch(fail.bytes, total)));
  try {
    fail.result.get();
    assert(false);
  } catch (const maotl::rpc_error &error) {
    assert(error.code() == 3);
  }

  auto malformed = client.call(Add{2});
  auto [request, end] = maotl::unpacker<maotl::rpc_request>(malformed.bytes);
  assert(end == malformed.bytes.size());
  request.content.clear();
  assert(client.receive(server.dispatch(maotl::packer(request), total)));
  try {
    malformed.result.get();
    assert(false);
  } catch (const maotl::rpc_error &error) {
    assert(error.code() == 2);
  }

  auto unknown = client.call(Add{2});
  request.request_id = unknown.request_id;
  request.command_id = std::numeric_limits<std::uint64_t>::max();
  assert(client.receive(server.dispatch(maotl::packer(request), total)));
  try {
    unknown.result.get();
    assert(false);
  } catch (const maotl::rpc_error &error) {
    assert(error.code() == 1);
  }

  auto cancelled = client.call(Add{4});
  assert(client.cancel(cancelled.request_id,
                       std::make_exception_ptr(std::runtime_error("closed"))));
  try {
    cancelled.result.get();
    assert(false);
  } catch (const std::runtime_error &) {
  }
  assert(!client.receive(server.dispatch(cancelled.bytes, total)));

  auto invalid = first_reply;
  invalid.push_back(std::byte{});
  try {
    client.receive(invalid);
    assert(false);
  } catch (const std::invalid_argument &) {
  }
  // Runtime changes are local to each endpoint.
  constexpr auto add_id = maotl::detail::cmdid<^^rpc_commands, Add>;
  server.set_handler<Add>(
      add_id, [](Add &command, int &value) { return value -= command.value; });
  total = 10;
  auto replaced = client.call(Add{3});
  assert(client.receive(server.dispatch(replaced.bytes, total)));
  assert(replaced.result.get() == 7);
  Channel other;
  auto original = client.call(Add{3});
  assert(client.receive(other.dispatch(original.bytes, total)));
  assert(original.result.get() == 10);

  constexpr std::uint64_t dynamic_id = 20;
  server.register_command<Multiply>(dynamic_id);
  auto multiply = client.bind<Multiply>(dynamic_id);
  auto dynamic = multiply(4);
  assert(client.receive(server.dispatch(dynamic.bytes, total)));
  assert(dynamic.result.get() == 40);
  assert(server.unregister_command(dynamic_id));
  assert(!server.unregister_command(dynamic_id));
  auto disabled = multiply(2);
  assert(client.receive(server.dispatch(disabled.bytes, total)));
  try {
    disabled.result.get();
    assert(false);
  } catch (const maotl::rpc_error &error) {
    assert(error.code() == 1);
  }
}
