#include "MaoTL/network/packet.hpp"
#include "MaoTL/network/reader.hpp"
#include "MaoTL/network/sender.hpp"
#include "MaoTL/network/socket_concepts.hpp"
#include "test_suites.hpp"
#include <algorithm>
#include <asio/generic/stream_protocol.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/ip/udp.hpp>
#include <asio/local/stream_protocol.hpp>
#include <barrier>
#include <cassert>
#include <iostream>
#include <ranges>
#include <thread>
#include <vector>

using maotl::network::stream_socket;

static_assert(stream_socket<asio::ip::tcp::socket>);
static_assert(stream_socket<asio::generic::stream_protocol::socket>);
static_assert(stream_socket<asio::ip::tcp::socket::rebind_executor<
                  asio::io_context::executor_type>::other>);
#if defined(ASIO_HAS_LOCAL_SOCKETS)
static_assert(stream_socket<asio::local::stream_protocol::socket>);
#endif

static_assert(!stream_socket<asio::ip::udp::socket>);
static_assert(!stream_socket<asio::ip::tcp::acceptor>);
static_assert(!stream_socket<const asio::ip::tcp::socket>);
static_assert(!stream_socket<int>);

namespace {
  using namespace maotl::network;
  constexpr auto capacity = block_manager::block_size;
  constexpr auto per_pool = block_manager::blocks_per_pool;

  static_assert(!std::copy_constructible<block_handle>);
  static_assert(!std::copy_constructible<packet>);
  static_assert(std::is_nothrow_move_constructible_v<packet>);
  static_assert(std::ranges::forward_range<packet>);
  static_assert(std::ranges::forward_range<const packet>);
  static_assert(std::same_as<std::ranges::range_reference_t<const packet>,
                             std::span<const std::byte>>);

  void pool_reuse() {
    auto manager = block_manager::create();
    std::vector<block_handle> blocks;
    block_id previous;
    for (std::size_t i = 0; i < per_pool; ++i) {
      blocks.push_back(manager->allocate(previous));
      previous = blocks.back().id();
      assert(previous.pool == 0 && previous.index == i);
    }
    auto *address = blocks[0].bytes().data();
    auto extra = manager->allocate(previous);
    assert(extra.id().pool == 1 && extra.id().index == 0);
    assert(blocks[0].bytes().data() == address);
    blocks[5].reset();
    blocks[70].reset();
    auto right = manager->allocate({0, 10});
    auto wrapped = manager->allocate(right.id());
    assert(right.id().index == 70 && wrapped.id().index == 5);
    right = std::move(wrapped);
    assert(!wrapped && wrapped.bytes().empty());
    auto recycled = manager->allocate(right.id());
    assert(recycled.id().index == 70 && manager->pool_count() == 2);
  }

  void shared_boundaries() {
    auto manager = block_manager::create();
    packet_allocator writer(manager);
    auto empty = writer.allocate(0);
    assert(empty.begin() == empty.end() && manager->pool_count() == 0);

    auto prefix = writer.allocate(1000);
    auto incoming = writer.allocate(9000);
    auto middle = writer.allocate(32);
    auto outgoing = writer.allocate(capacity);
    assert(prefix.first_block() == incoming.first_block());
    assert(incoming.offset() == 1000 && middle.offset() == 1808);
    assert(middle.first_block() == outgoing.first_block());
    assert(outgoing.offset() == 1840);
    writer.reset();

    std::vector<std::size_t> sizes;
    for (auto part : incoming) {
      sizes.push_back(part.size());
      std::ranges::fill(part, std::byte{1});
    }
    assert((sizes == std::vector<std::size_t>{3096, 4096, 1808}));
    for (auto part : outgoing)
      std::ranges::fill(part, std::byte{2});
    auto saved = outgoing.begin();
    auto moved = std::move(outgoing);
    assert(outgoing.empty() && moved.size_bytes() == capacity);
    prefix = std::move(incoming);
    assert(incoming.empty());
    prefix = {};
    auto reused = manager->allocate({});
    assert(reused.id().index == 0);
    auto second = manager->allocate(reused.id());
    assert(second.id().index == 1);
    auto after = manager->allocate(second.id());
    assert(after.id().index == 4);
    assert((*++saved).size() == 1840);
    for (auto part : std::as_const(moved))
      assert(
          std::ranges::all_of(part, [](auto b) { return b == std::byte{2}; }));
    moved = {};
    auto last = manager->allocate(second.id());
    assert(last.id().index == 3);
    middle = {};
    auto shared = manager->allocate(second.id());
    assert(shared.id().index == 2);
  }

  void packet_lifetime() {
    packet p;
    std::weak_ptr<block_manager> weak;
    {
      auto manager = block_manager::create();
      weak = manager;
      packet_allocator writer(manager);
      p = writer.allocate(capacity * (per_pool + 1));
      assert(manager->pool_count() == 2);
    }
    // The packet is the only strong owner even with 256 live links.
    assert(weak.use_count() == 1);
    assert(std::ranges::distance(p) == per_pool + 1);
    p = {};
    assert(weak.expired());

    block_handle handle;
    {
      auto manager = block_manager::create();
      weak = manager;
      handle = manager->allocate();
    }
    assert(weak.use_count() == 1 && handle.bytes().size() == capacity);
    handle = block_manager::create()->allocate();
    assert(weak.expired());

    auto manager = block_manager::create();
    weak = manager;
    packet_allocator writer(std::move(manager));
    auto partial = writer.allocate(1);
    partial = {};
    assert(weak.use_count() == 1);
    writer = packet_allocator(block_manager::create());
    assert(weak.expired());
  }

  void concurrent_packets() {
    auto manager = block_manager::create();
    packet_allocator writer(manager);
    // Each adjacent pair shares a boundary block. Releasing one must never
    // follow the outgoing link of its neighbour.
    auto prefix = writer.allocate(1);
    std::vector<packet> packets;
    for (std::size_t i = 0; i < per_pool - 1; ++i) {
      auto p = writer.allocate(capacity);
      for (auto part : p)
        std::ranges::fill(part, std::byte(i));
      packets.push_back(std::move(p));
    }
    writer.reset();
    prefix = {};
    {
      std::barrier ready(4);
      std::vector<std::jthread> threads;
      for (std::size_t t = 0; t < 4; ++t)
        threads.emplace_back([&, t] {
          ready.arrive_and_wait();
          for (auto i = t; i < packets.size(); i += 4) {
            for (auto part : packets[i])
              assert(std::ranges::all_of(
                  part, [i](auto b) { return b == std::byte(i); }));
            packets[i] = {};
          }
        });
    }
    auto entire_pool = writer.allocate(capacity * per_pool);
    assert(manager->pool_count() == 1);
  }

  void thread_ownership() {
    auto manager = block_manager::local();
    packet_allocator writer;
    auto first = writer.allocate(1);
    std::jthread foreign([&] {
      assert(block_manager::local() != manager);
      try {
        auto invalid = manager->allocate();
        assert(false);
      } catch (const std::logic_error &) {
      }
      // Allocating from an existing tail must enforce the same contract.
      try {
        auto invalid = writer.allocate(1);
        assert(false);
      } catch (const std::logic_error &) {
      }
    });
    foreign.join();
    auto second = writer.allocate(1);
    assert(second.offset() == 1);

    std::weak_ptr<block_manager> weak;
    packet received;
    std::jthread producer([&] {
      weak = block_manager::local();
      packet_allocator local;
      received = local.allocate(capacity + 1);
      (*received.begin())[0] = std::byte{42};
    });
    producer.join();
    assert(weak.use_count() == 1);
    assert((*received.begin())[0] == std::byte{42});
    received = {};
    assert(weak.expired());
  }

  void remote_reuse() {
    auto manager = block_manager::create();
    std::vector<block_handle> blocks;
    for (std::size_t i = 0; i < 3 * per_pool; ++i)
      blocks.push_back(manager->allocate());

    // Pool zero is cached as full, and the cursor is in pool two.
    auto freed = blocks[17].id();
    std::jthread consumer([&] { blocks[17].reset(); });
    consumer.join();
    blocks[17] = manager->allocate();
    assert(blocks[17].id() == freed && manager->pool_count() == 3);

    // Force directory growth while several threads return old blocks.
    constexpr std::size_t workers = 4;
    std::barrier ready(workers + 1);
    std::vector<std::jthread> threads;
    for (std::size_t t = 0; t < workers; ++t)
      threads.emplace_back([&, t] {
        ready.arrive_and_wait();
        for (auto i = t; i < blocks.size(); i += workers)
          blocks[i].reset();
      });
    std::vector<block_handle> held;
    ready.arrive_and_wait();
    for (std::size_t i = 0; i < 5 * per_pool; ++i)
      held.push_back(manager->allocate());
    threads.clear();
    const auto pools = manager->pool_count();
    while (held.size() < pools * per_pool)
      held.push_back(manager->allocate());
    assert(manager->pool_count() == pools);
    std::vector<bool> seen(held.size());
    for (auto &item : held) {
      auto id = item.id();
      auto index = id.pool * per_pool + id.index;
      assert(!seen.at(index));
      seen[index] = true;
    }
  }

  void block_streams() {
    auto manager = block_manager::create();
    sender output(manager);
    reader input(manager);
    constexpr std::array lengths{capacity - 3, std::size_t{5},
                                 std::size_t{9000}, packet_header_size};
    constexpr auto total = lengths[0] + lengths[1] + lengths[2] + lengths[3];
    std::vector<std::byte> expected(total);
    for (std::size_t i = 0; i < total; ++i)
      expected[i] = std::byte(i % 251);
    std::size_t offset = 0;
    for (auto length : lengths) {
      auto header = encode_packet_size(length);
      std::ranges::copy(header, expected.begin() + offset);
      offset += length;
    }

    // The sender frames each span immediately, including an empty payload.
    offset = 0;
    for (auto length : lengths) {
      auto begin = expected.begin() + offset + packet_header_size;
      std::vector<std::byte> payload(begin, expected.begin() + offset + length);
      output.enqueue(payload);
      offset += length;
      std::ranges::fill(payload, std::byte{0});
    }
    std::array<asio::const_buffer, 8> storage;
    auto buffers = output.buffers(storage);
    assert(buffers.size() == 4);
    assert(buffers[0].size() == capacity && buffers[1].size() == capacity &&
           buffers[2].size() == capacity &&
           buffers[3].size() == total - 3 * capacity);
    assert(!input.pop_packet());
    const std::byte *first_address = nullptr;

    // Simulate short socket writes and reads of different sizes. The output
    // is consumed once per write, possibly crossing a block boundary.
    while (!output.empty()) {
      std::size_t sent = 0;
      for (auto buffer : output.buffers(storage)) {
        auto *data = static_cast<const std::byte *>(buffer.data());
        auto remaining = (std::min)(buffer.size(), 5000 - sent);
        while (remaining != 0) {
          auto destination =
              input.prepare((std::min)(remaining, std::size_t{503}));
          if (!first_address)
            first_address = destination.data();
          std::copy_n(data, destination.size(), destination.data());
          input.commit(destination.size());
          data += destination.size();
          remaining -= destination.size();
          sent += destination.size();
        }
      }
      output.consume(sent);
    }
    assert(input.empty() && input.packet_count() == lengths.size());
    std::vector<packet> packets;
    packets.push_back(std::move(*input.pop_packet()));
    assert((*packets.front().begin()).data() == first_address);

    for (std::size_t i = 1; i < lengths.size(); ++i)
      packets.push_back(std::move(*input.pop_packet()));
    assert(input.empty() && !input.pop_packet());
    input.clear();
    output.clear();

    // The reader is free to detach its cursor while packets are delivered
    // and destroyed independently on other threads.
    std::jthread worker([&] {
      std::size_t pos = 0;
      for (std::size_t i = 0; i < packets.size(); ++i) {
        auto &p = packets[i];
        assert(p.size_bytes() == lengths[i]);
        for (auto bytes : p) {
          assert(
              std::equal(bytes.begin(), bytes.end(), expected.begin() + pos));
          pos += bytes.size();
        }
      }
      assert(pos == total);
      packets[1] = {};
      packets[3] = {};
      packets[0] = {};
      packets[2] = {};
    });
    worker.join();
    auto reused = manager->allocate();
    assert(manager->pool_count() == 1);
  }

  void prepared_boundary() {
    auto manager = block_manager::create();
    reader input(manager);
    auto first = input.prepare();
    std::ranges::fill(first, std::byte{42});
    std::ranges::copy(encode_packet_size(capacity), first.begin());
    input.commit(first.size());

    // A read is in progress in the next block while the preceding packet
    // is popped from the queue at the exact block boundary.
    auto pending = input.prepare(8);
    auto whole = input.pop_packet();
    assert(whole && input.empty());
    assert((*whole->begin()).data() == first.data());
    std::ranges::fill(pending, std::byte{7});
    std::ranges::copy(encode_packet_size(5), pending.begin());
    input.commit(3);
    assert(input.packet_count() == 0 && input.size_bytes() == 3);
    auto rest = input.prepare(2);
    assert(rest.data() == pending.data() + 3);
    rest[0] = encode_packet_size(5).back();
    rest[1] = std::byte{7};
    input.commit(2);
    auto partial = input.pop_packet();
    assert(partial && (*partial->begin()).data() == pending.data());
    auto next = input.prepare(1);
    assert(next.data() == pending.data() + 5);
    input.commit(0);
    input.clear();
    assert(whole->size_bytes() == capacity && partial->size_bytes() == 5);
    whole.reset();
    partial.reset();

    // Destroy an unread stream, including its last, partial block.
    {
      reader unread(manager);
      for (int i = 0; i < 3; ++i) {
        auto bytes = unread.prepare();
        if (i == 0)
          std::ranges::copy(encode_packet_size(capacity * 4), bytes.begin());
        unread.commit(i == 2 ? 1 : bytes.size());
      }
      assert(unread.packet_count() == 0);
    }
    std::vector<block_handle> held;
    for (std::size_t i = 0; i < per_pool; ++i)
      held.push_back(manager->allocate());
    assert(manager->pool_count() == 1);
  }

  void stream_remote_release() {
    auto manager = block_manager::create();
    reader input(manager);
    auto append = [&](std::size_t length, std::byte value) {
      auto header = encode_packet_size(length);
      std::size_t copied = 0;
      while (length) {
        auto part = input.prepare(length);
        std::ranges::fill(part, value);
        const auto count = (std::min)(part.size(), header.size() - copied);
        std::copy_n(header.begin() + copied, count, part.begin());
        copied += count;
        input.commit(part.size());
        length -= part.size();
      }
    };
    append(capacity + 1, std::byte{1});
    auto first = input.pop_packet();
    assert(first && input.empty());
    std::barrier ready(2);
    std::jthread consumer([&] {
      ready.arrive_and_wait();
      std::size_t skip = packet_header_size;
      for (auto part : *first) {
        const auto count = (std::min)(skip, part.size());
        skip -= count;
        part = part.subspan(count);
        assert(std::ranges::all_of(part,
                                   [](auto b) { return b == std::byte{1}; }));
      }
      first.reset();
    });

    // The incoming stream continues into the same last block while the
    // previous packet's reference to it is being released remotely.
    ready.arrive_and_wait();
    append(capacity + 2, std::byte{2});
    auto second = input.pop_packet();
    assert(second && input.empty());
    consumer.join();
    std::size_t skip = packet_header_size;
    for (auto part : *second) {
      const auto count = (std::min)(skip, part.size());
      skip -= count;
      part = part.subspan(count);
      assert(
          std::ranges::all_of(part, [](auto b) { return b == std::byte{2}; }));
    }
  }

  template <std::size_t SendSize, std::size_t ReceiveSize>
  void variable_block_streams() {
    std::shared_ptr<basic_block_manager<SendSize>> send_manager =
        basic_block_manager<SendSize>::create();
    std::shared_ptr<basic_block_manager<ReceiveSize>> receive_manager =
        basic_block_manager<ReceiveSize>::create();
    basic_sender<SendSize> output(send_manager);
    basic_reader<ReceiveSize> input(receive_manager);
    basic_block_handle<ReceiveSize> block = receive_manager->allocate();
    assert(block.bytes().size() == ReceiveSize);
    block.reset();

    const std::array lengths{ReceiveSize - 2 - packet_header_size,
                             ReceiveSize + 7, std::size_t{0}};
    for (std::size_t length : lengths) {
      std::vector<std::byte> payload(length, std::byte{42});
      output.enqueue(payload);
    }
    std::array<asio::const_buffer, 64> storage;
    while (!output.empty()) {
      std::size_t sent = 0;
      for (asio::const_buffer buffer : output.buffers(storage)) {
        std::size_t remaining = buffer.size();
        const std::byte *data = static_cast<const std::byte *>(buffer.data());
        while (remaining != 0) {
          std::span<std::byte> destination =
              input.prepare((std::min)(remaining, std::size_t{8191}));
          std::copy_n(data, destination.size(), destination.data());
          input.commit(destination.size());
          data += destination.size();
          remaining -= destination.size();
          sent += destination.size();
        }
      }
      output.consume(sent);
    }
    assert(input.packet_count() == lengths.size());
    for (std::size_t length : lengths) {
      std::optional<basic_packet<ReceiveSize>> packet = input.pop_packet();
      assert(packet && packet->size_bytes() == length + packet_header_size);
      std::size_t skipped = 0;
      for (std::span<std::byte> segment : *packet) {
        std::size_t header =
            (std::min)(segment.size(), packet_header_size - skipped);
        skipped += header;
        assert(std::ranges::all_of(segment.subspan(header), [](std::byte byte) {
          return byte == std::byte{42};
        }));
      }
    }
    assert(input.empty() && !input.pop_packet());
  }

  void large_block_offsets_and_refs() {
    constexpr std::size_t size = 131072;
    auto manager = basic_block_manager<size>::create();
    basic_packet_allocator<size> writer(manager);
    auto prefix = writer.allocate(70000);
    auto crossed = writer.allocate(size);
    assert(crossed.offset() == 70000);
    assert((*crossed.begin()).size() == size - 70000);
    assert((*std::next(crossed.begin())).size() == 70000);
    auto next = writer.allocate(1);
    assert(next.offset() == 70000);

    constexpr std::size_t reference_size = 65536;
    auto reference_manager = basic_block_manager<reference_size>::create();
    basic_packet_allocator<reference_size> small(reference_manager);
    std::vector<basic_packet<reference_size>> packets;
    packets.reserve(reference_size);
    for (std::size_t i = 0; i < reference_size; ++i) {
      packets.push_back(small.allocate(1));
      assert(packets.back().offset() == i);
      assert(packets.back().first_block() == packets.front().first_block());
    }
    std::jthread receiver([&] { packets.clear(); });
    receiver.join();
    auto reused = reference_manager->allocate({});
    assert(reused.id().index == 0);
  }

  void automatic_packet_queue() {
    constexpr std::array little_endian{std::byte{4}, std::byte{3}, std::byte{2},
                                       std::byte{1}};
    static_assert(encode_packet_size(0x01020304) == little_endian);
    alignas(packet_size_type) std::array<std::byte, packet_header_size + 1>
        unaligned{};
    std::ranges::copy(little_endian, unaligned.begin() + 1);
    assert(decode_packet_size(std::span(unaligned).subspan<1>()) == 0x01020304);
    reader input(block_manager::create());
    auto bytes = input.prepare(10);
    auto empty_header = encode_packet_size(packet_header_size);
    auto next_header = encode_packet_size(8);
    std::ranges::copy(empty_header, bytes.begin());
    std::ranges::copy(empty_header, bytes.begin() + packet_header_size);
    std::copy_n(next_header.begin(), 2, bytes.begin() + 8);
    input.commit(bytes.size());
    assert(input.packet_count() == 2 && input.size_bytes() == 2);
    auto first = input.pop_packet();
    auto second = input.pop_packet();
    assert(first && second && first->size_bytes() == packet_header_size &&
           second->size_bytes() == packet_header_size);
    assert(!input.pop_packet());

    auto rest = input.prepare(6);
    std::copy_n(next_header.begin() + 2, 2, rest.begin());
    std::ranges::fill(rest.subspan(2), std::byte{42});
    input.commit(rest.size());
    auto third = input.pop_packet();
    assert(third && third->size_bytes() == 8 && input.empty());

    auto bad = input.prepare(packet_header_size);
    std::ranges::fill(bad, std::byte{0});
    try {
      input.commit(bad.size());
      assert(false);
    } catch (const std::length_error &) {
    }
    assert(input.packet_count() == 0);
    input.clear();
    assert(input.empty());
  }
} // namespace

void maotl_tests::network() {
  pool_reuse();
  shared_boundaries();
  packet_lifetime();
  concurrent_packets();
  thread_ownership();
  remote_reuse();
  block_streams();
  prepared_boundary();
  stream_remote_release();
  automatic_packet_queue();
  variable_block_streams<4096, 65536>();
  variable_block_streams<65536, 4096>();
  variable_block_streams<16384, 131072>();
  large_block_offsets_and_refs();
  std::cout << "[PASS] network block pools and segmented packets\n";
}
