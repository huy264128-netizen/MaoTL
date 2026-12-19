// Build with -O3 -DNDEBUG -march=native -std=c++26 -pthread -Iinclude.
// Run /tmp/network_alloc [first_cpu] > benchmarks/network_alloc.tsv
#include "MaoTL/network/packet.hpp"
#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <thread>
#include <vector>
#ifdef __linux__
#include <sched.h>
#endif

namespace {
  using namespace maotl::network;
  using clock_type = std::chrono::steady_clock;
  constexpr int rounds = 7;
  constexpr auto per_pool = block_manager::blocks_per_pool;
  constexpr std::size_t warmup = 2048;

  enum class strategy { first, next, packed, fresh, remote };
  constexpr std::array names{"first", "next", "packed", "fresh", "remote"};

  struct workload {
    const char *name;
    std::size_t live;
    std::size_t pinned;
    std::size_t packet_bytes;
  };

  void require(bool ok) {
    if (!ok) {
      std::fputs("Network allocation benchmark check failed\n", stderr);
      std::abort();
    }
  }

  void pin(int cpu) {
#ifdef __linux__
    require(cpu >= 0 && cpu < CPU_SETSIZE);
    cpu_set_t cpus;
    CPU_ZERO(&cpus);
    CPU_SET(cpu, &cpus);
    require(sched_setaffinity(0, sizeof(cpus), &cpus) == 0);
#else
    (void)cpu;
    require(false);
#endif
  }

  // Prepare identical capacity per worker. Keep a random subset of each
  // pool occupied for the fragmented workload, independent of search order.
  void prepare(block_manager &manager, std::size_t pinned,
               std::vector<block_handle> &background) {
    std::vector<block_handle> blocks;
    block_id previous;
    for (std::size_t i = 0; i < per_pool; ++i) {
      blocks.push_back(manager.allocate(previous));
      previous = blocks.back().id();
      require(previous.pool * per_pool + previous.index == i);
    }
    std::mt19937 random(42);
    std::shuffle(blocks.begin(), blocks.end(), random);
    for (std::size_t j = 0; j < pinned; ++j)
      background.push_back(std::move(blocks[j]));
  }

  struct sample {
    double ns;
    std::size_t pools;
    std::size_t operations;
  };

  sample measure(workload work, strategy policy, int workers, int first_cpu) {
    std::vector<std::size_t> pool_counts(workers);
    const std::size_t total = workers == 1 ? 131072 : 524288;
    const auto iterations = total / workers;
    clock_type::time_point start, finish;
    std::barrier ready(workers, [&]() noexcept { start = clock_type::now(); });
    std::barrier done(workers, [&]() noexcept { finish = clock_type::now(); });
    std::vector<std::jthread> threads;
    for (int worker = 0; worker < workers; ++worker) {
      threads.emplace_back([&, worker] {
        if (first_cpu >= 0)
          pin(first_cpu + worker);
        auto manager = block_manager::local();
        std::vector<block_handle> background;
        if (!work.packet_bytes)
          prepare(*manager, work.pinned, background);
        auto run = [&](auto step) {
          for (std::size_t i = 0; i < warmup; ++i)
            step(i);
          ready.arrive_and_wait();
          for (std::size_t i = warmup; i < warmup + iterations; ++i)
            step(i);
          done.arrive_and_wait();
        };
        if (work.packet_bytes) {
          packet_allocator writer(manager);
          std::vector<packet> ring(work.live);
          run([&](std::size_t i) {
            ring[i % work.live] = writer.allocate(work.packet_bytes);
            if (policy == strategy::fresh)
              writer.reset();
          });
          for (auto &p : ring) {
            std::size_t bytes = 0;
            for (auto part : p)
              bytes += part.size();
            require(bytes == work.packet_bytes);
          }
        } else {
          std::vector<block_handle> ring(work.live);
          run([&](std::size_t i) {
            auto &slot = ring[i % work.live];
            if (policy == strategy::first)
              slot = manager->allocate({});
            else
              slot = manager->allocate();
          });
          for (auto &item : ring)
            require(bool(item));
        }
        pool_counts[worker] = manager->pool_count();
      });
    }
    threads.clear();
    std::size_t pools = 0;
    for (auto count : pool_counts)
      pools += count;
    if (!work.packet_bytes)
      require(pools == static_cast<std::size_t>(workers));
    return {std::chrono::duration<double, std::nano>(finish - start).count() /
                total,
            pools, total};
  }
  // One producer and one consumer alternate two batches. At each barrier
  // the producer hands off a filled batch and receives an empty one.
  sample measure_remote(workload work, int first_cpu) {
    constexpr std::size_t batch = 128;
    constexpr std::size_t total = 131072;
    std::array<std::array<packet, batch>, 2> buffers;
    std::barrier handoff(2);
    std::jthread consumer([&] {
      if (first_cpu >= 0)
        pin(first_cpu + 1);
      for (std::size_t i = 0; i < (total + warmup) / batch; ++i) {
        handoff.arrive_and_wait();
        for (auto &p : buffers[i % 2])
          p = {};
      }
      handoff.arrive_and_wait();
    });
    sample result{};
    std::jthread producer([&] {
      if (first_cpu >= 0)
        pin(first_cpu);
      packet_allocator writer;
      clock_type::time_point start;
      for (std::size_t i = 0; i < (total + warmup) / batch; ++i) {
        if (i == warmup / batch)
          start = clock_type::now();
        for (auto &p : buffers[i % 2])
          p = writer.allocate(work.packet_bytes);
        handoff.arrive_and_wait();
      }
      handoff.arrive_and_wait();
      auto elapsed = clock_type::now() - start;
      result = {std::chrono::duration<double, std::nano>(elapsed).count() /
                    total,
                block_manager::local()->pool_count(), total};
    });
    producer.join();
    consumer.join();
    return result;
  }
} // namespace

int main(int argc, char **argv) {
  const int first_cpu = argc > 1 ? std::stoi(argv[1]) : -1;
  std::puts(
      "workload\tthreads\tstrategy\tround\tns_per_op\tMops_s\tpools\tops");
  std::mt19937 random(123);
  for (auto work :
       {workload{"block_1", 1, 0, 0}, workload{"block_128", 128, 0, 0},
        workload{"fragmented", 24, 224, 0}, workload{"packet_64", 128, 0, 64},
        workload{"packet_1500", 128, 0, 1500},
        workload{"packet_9000", 128, 0, 9000}}) {
    for (int workers : {1, 2, 4, 8}) {
      std::vector<strategy> policies;
      if (workers == 2) {
        if (!work.packet_bytes)
          continue;
        policies = {strategy::remote};
      } else if (work.packet_bytes)
        policies = {strategy::packed, strategy::fresh};
      else
        policies = {strategy::first, strategy::next};
      for (int round = 1; round <= rounds; ++round) {
        std::shuffle(policies.begin(), policies.end(), random);
        for (auto policy : policies) {
          auto result = policy == strategy::remote
                            ? measure_remote(work, first_cpu)
                            : measure(work, policy, workers, first_cpu);
          std::printf("%s\t%d\t%s\t%d\t%.3f\t%.4f\t%zu\t%zu\n", work.name,
                      workers, names[static_cast<int>(policy)], round,
                      result.ns, 1000 / result.ns, result.pools,
                      result.operations);
        }
        std::fflush(stdout);
      }
    }
  }
}
