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

void maotl_tests::rpc() {
  using Channel = maotl::rpc_channel<^^rpc_commands, int &>;
  using namespace rpc_commands;
  Channel client;
  int total = 0;
  auto first = client.call(Add{7});
  auto second = client.call(Add{3});
  auto first_reply = Channel::dispatch(first.bytes, total);
  auto second_reply = Channel::dispatch(second.bytes, total);
  assert(client.receive(second_reply));
  assert(client.receive(first_reply));
  assert(second.result.get() == 10 && first.result.get() == 7);
  assert(!client.receive(first_reply));

  auto clear = client.call(Clear{});
  assert(client.receive(Channel::dispatch(clear.bytes, total)));
  clear.result.get();
  assert(total == 0);

  auto fail = client.call(Fail{});
  assert(client.receive(Channel::dispatch(fail.bytes, total)));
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
  assert(client.receive(Channel::dispatch(maotl::packer(request), total)));
  try {
    malformed.result.get();
    assert(false);
  } catch (const maotl::rpc_error &error) {
    assert(error.code() == 2);
  }

  auto unknown = client.call(Add{2});
  request.request_id = unknown.request_id;
  request.command_id = std::numeric_limits<std::uint64_t>::max();
  assert(client.receive(Channel::dispatch(maotl::packer(request), total)));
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
  assert(!client.receive(Channel::dispatch(cancelled.bytes, total)));

  auto invalid = first_reply;
  invalid.push_back(std::byte{});
  try {
    client.receive(invalid);
    assert(false);
  } catch (const std::invalid_argument &) {
  }
}
