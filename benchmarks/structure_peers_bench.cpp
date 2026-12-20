#include "MaoTL/core/object_pool.hpp"
#include "MaoTL/seq_container/fenwick_tree/func.hpp"
#include "MaoTL/seq_container/list.hpp"
#include <indivi/sparque.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <span>
#include <string_view>
#include <vector>

namespace {
  using Clock = std::chrono::steady_clock;
  using U32 = std::uint32_t;
  using U64 = std::uint64_t;
  constexpr std::size_t rounds = 4;
  constexpr std::size_t query_count = 65536;

  struct Random {
    U64 state = 42;
    U64 next() {
      auto x = (state += 0x9e3779b97f4a7c15ULL);
      x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
      x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
      return x ^ (x >> 31);
    }
  };

  void require(bool condition) {
    if (!condition) {
      std::fputs("Peer benchmark result mismatch\n", stderr);
      std::abort();
    }
  }

  void observe(auto value) { asm volatile("" : : "g"(value) : "memory"); }

  double elapsed(Clock::time_point start, std::size_t operations) {
    return std::chrono::duration<double, std::nano>(Clock::now() - start)
               .count() /
           operations;
  }

  struct Sample {
    double ns;
    U64 result;
  };

  template <std::size_t W, std::size_t V>
  void report(const char *group, std::size_t n, std::size_t bytes,
              const std::array<const char *, W> &workloads,
              const std::array<const char *, V> &implementations, auto run) {
    std::array<std::array<std::array<double, rounds>, W>, V> samples{};
    std::array<U64, W> reference{};
    for (std::size_t trial = 0; trial <= rounds; ++trial) {
      for (std::size_t offset = 0; offset < V; ++offset) {
        const auto version = (trial + offset) % V;
        auto batch = run(version);
        for (std::size_t w = 0; w < W; ++w) {
          if (trial == 0 && offset == 0)
            reference[w] = batch[w].result;
          require(reference[w] == batch[w].result);
          if (trial)
            samples[version][w][trial - 1] = batch[w].ns;
        }
      }
    }
    for (std::size_t w = 0; w < W; ++w) {
      for (std::size_t v = 0; v < V; ++v) {
        auto &times = samples[v][w];
        std::ranges::sort(times);
        std::printf("%s\t%zu\t%zu\t%s\t%s\t%.4f\t%llu\n", group, n, bytes,
                    workloads[w], implementations[v], (times[1] + times[2]) / 2,
                    static_cast<unsigned long long>(reference[w]));
      }
    }
    std::fflush(stdout);
  }

  template <std::size_t Chunk, std::size_t Fanout = 16, typename Index = U32>
  struct MaoSequence {
    maotl::list<U32, Chunk, Index, Fanout> values;
    void build(std::span<const U32> input) { values.bulk_load(input); }
    U32 get(U32 index) const { return values[index]; }
    void insert(U32 index, U32 value) { values.insert(value, index); }
    void erase(U32 index) { values.erase(index); }
  };

  template <std::size_t Chunk> struct SparqueSequence {
    indivi::sparque<U32, Chunk, 16> values;
    void build(std::span<const U32> input) {
      values.assign(input.begin(), input.end());
    }
    U32 get(U32 index) const { return values[index]; }
    void insert(U32 index, U32 value) {
      values.insert(values.nth(index), value);
    }
    void erase(U32 index) { values.erase(values.nth(index)); }
  };

  template <typename Seq> void verify_sequence() {
    Seq sequence;
    std::vector<U32> expected(4096);
    std::iota(expected.begin(), expected.end(), 0U);
    sequence.build(expected);
    Random random;
    for (U32 i = 0; i < 4096; ++i) {
      const auto index = U32(random.next() % (expected.size() + 1));
      sequence.insert(index, i);
      expected.insert(expected.begin() + index, i);
      const auto erase = U32(random.next() % expected.size());
      sequence.erase(erase);
      expected.erase(expected.begin() + erase);
    }
    require(std::ranges::equal(expected, sequence.values));
  }

  void sequence_cases(std::size_t n) {
    std::vector<U32> seed(n);
    std::iota(seed.begin(), seed.end(), U32{0});
    Random random;
    std::vector<U32> positions(query_count), insertions(query_count),
        local(query_count);
    for (std::size_t i = 0; i < query_count; ++i) {
      positions[i] = U32(random.next() % n);
      insertions[i] = U32(random.next() % (n + i + 1));
      local[i] = U32((i % 4 + 1) * (n / 5) + random.next() % 64);
    }
    const auto run = [&]<typename Seq>() {
      std::array<Sample, 6> result{};
      Seq sequence;
      auto start = Clock::now();
      sequence.build(seed);
      observe(&sequence);
      result[0] = {elapsed(start, n), sequence.values.size()};
      U64 sum = 0;
      start = Clock::now();
      for (auto index : positions)
        sum += sequence.get(index);
      observe(sum);
      result[1] = {elapsed(start, positions.size()), sum};
      const auto edit = [&](std::span<const U32> indices) {
        const auto begin = Clock::now();
        for (auto index : indices) {
          sequence.erase(index);
          sequence.insert(index, index);
        }
        observe(&sequence);
        return Sample{elapsed(begin, indices.size()), sequence.values.size()};
      };
      result[2] = edit(positions);
      result[3] = edit(local);
      start = Clock::now();
      for (U32 i = 0; i < insertions.size(); ++i)
        sequence.insert(insertions[i], i);
      observe(&sequence);
      result[4] = {elapsed(start, insertions.size()), sequence.values.size()};
      sum = 0;
      start = Clock::now();
      for (auto value : sequence.values)
        sum += value;
      observe(sum);
      result[5] = {elapsed(start, n + insertions.size()), sum};
      require(sum ==
              U64(n) * (n - 1) / 2 + U64(query_count) * (query_count - 1) / 2);
      return result;
    };
    // Keep the historical default (128/128, size_t) and its TSV label.
    report("list", n, sizeof(U32),
           std::array{"build", "read", "edit", "local_edit", "insert", "scan"},
           std::array{"MaoTL leaf128 node16", "Sparque leaf128 node16",
                      "MaoTL leaf256 node16", "Sparque leaf256 node16",
                      "MaoTL default", "MaoTL leaf256 node256"},
           [&](std::size_t version) {
             switch (version) {
             case 0:
               return run.template operator()<MaoSequence<128>>();
             case 1:
               return run.template operator()<SparqueSequence<128>>();
             case 2:
               return run.template operator()<MaoSequence<256>>();
             case 3:
               return run.template operator()<SparqueSequence<256>>();
             case 4:
               return run
                   .template operator()<MaoSequence<128, 128, std::size_t>>();
             default:
               return run.template operator()<MaoSequence<256, 256>>();
             }
           });
  }

  void fenwick_cases(std::size_t n) {
    namespace fenwick = maotl::fenwick;
    Random random;
    std::vector<std::int32_t> input(n);
    for (auto &value : input)
      value = std::int32_t(random.next() % 16);
    const auto total =
        std::accumulate(input.begin(), input.end(), std::int32_t{0});
    std::vector<std::size_t> positions(query_count), queries(query_count);
    std::vector<std::int32_t> keys(query_count);
    for (std::size_t i = 0; i < query_count; ++i) {
      positions[i] = random.next() % n;
      queries[i] = random.next() % n;
      keys[i] = std::int32_t(random.next() % (U64(total) + 1));
    }
    report("fenwick", n, sizeof(std::int32_t),
           std::array{"build", "sum", "lower", "upper", "add_and_sum"},
           std::array{"MaoTL"}, [&](std::size_t) {
             std::array<Sample, 5> result{};
             auto work = input;
             std::span tree{work};
             auto start = Clock::now();
             fenwick::encode(tree);
             observe(tree.data());
             result[0] = {elapsed(start, n), U64(fenwick::query(tree, n - 1))};
             require(result[0].result == U64(total));
             U64 sum = 0;
             start = Clock::now();
             for (auto i : positions)
               sum += fenwick::query(tree, i);
             observe(sum);
             result[1] = {elapsed(start, positions.size()), sum};
             sum = 0;
             start = Clock::now();
             for (auto key : keys)
               sum += fenwick::lower_bound(tree, key);
             observe(sum);
             result[2] = {elapsed(start, keys.size()), sum};
             sum = 0;
             start = Clock::now();
             for (auto key : keys)
               sum += fenwick::upper_bound(tree, key);
             observe(sum);
             result[3] = {elapsed(start, keys.size()), sum};
             sum = 0;
             start = Clock::now();
             for (std::size_t i = 0; i < positions.size(); ++i) {
               fenwick::add(tree, 1, positions[i]);
               sum += fenwick::query(tree, queries[i]);
             }
             observe(sum);
             result[4] = {elapsed(start, positions.size()), sum};
             return result;
           });
  }

  template <typename T> class VectorPool {
    std::vector<T> values;
    std::vector<U32> free_slots;

  public:
    U32 allocate(T value) {
      if (!free_slots.empty()) {
        const auto i = free_slots.back();
        free_slots.pop_back();
        values[i] = value;
        return i;
      }
      const auto i = U32(values.size());
      values.push_back(value);
      return i;
    }
    void deallocate(U32 i) { free_slots.push_back(i); }
    const T &operator[](U32 i) const { return values[i]; }
  };

  template <std::size_t Bytes> void pool_cases(std::size_t n) {
    using Object = std::array<U64, Bytes / sizeof(U64)>;
    static_assert(sizeof(Object) == Bytes);
    constexpr int repeats = 8;
    std::vector<U32> order(n);
    std::iota(order.begin(), order.end(), U32{0});
    Random random;
    for (std::size_t i = n; i > 1; --i)
      std::swap(order[i - 1], order[random.next() % i]);
    const auto run = [&]<typename Pool>() {
      Pool pool;
      std::vector<U32> handles(n);
      Object value{};
      auto start = Clock::now();
      for (std::size_t i = 0; i < n; ++i) {
        value.fill(i);
        handles[i] = pool.allocate(value);
      }
      observe(&pool);
      const auto cold = elapsed(start, n);
      require(pool[handles.back()].back() == n - 1);

      U64 sum = 0;
      start = Clock::now();
      for (int round = 0; round < repeats; ++round) {
        for (auto index : order)
          sum += pool[handles[index]].back();
        observe(&pool);
      }
      observe(sum);
      const auto lookup = elapsed(start, n * repeats);
      const auto reference = U64(n) * (n - 1) / 2 * repeats;
      require(sum == reference);

      sum = 0;
      start = Clock::now();
      for (int round = 0; round < repeats; ++round) {
        for (auto index : order) {
          pool.deallocate(handles[index]);
          value.fill(index);
          handles[index] = pool.allocate(value);
          sum += pool[handles[index]].back();
        }
        observe(&pool);
      }
      observe(sum);
      const auto reuse = elapsed(start, n * repeats);
      require(sum == reference);
      return std::array{Sample{cold, n}, Sample{lookup, sum},
                        Sample{reuse, sum}};
    };
    report(
        "pool", n, Bytes, std::array{"cold_grow", "lookup", "reuse"},
        std::array{"MaoTL", "Vector freelist"}, [&](std::size_t version) {
          if (version == 0)
            return run.template operator()<maotl::object_pool<Object, U32>>();
          return run.template operator()<VectorPool<Object>>();
        });
  }
} // namespace

int main(int argc, char **argv) {
  const std::string_view selected = argc > 1 ? argv[1] : "all";
  if (selected != "all" && selected != "list" && selected != "fenwick" &&
      selected != "pool") {
    std::fputs("Expected all, list, fenwick, or pool\n", stderr);
    return 1;
  }
  std::puts("group\tn\tbytes\tworkload\timplementation\tns\tchecksum");
  if (selected == "all" || selected == "list") {
    verify_sequence<MaoSequence<128>>();
    verify_sequence<MaoSequence<256>>();
    verify_sequence<MaoSequence<128, 128, std::size_t>>();
    verify_sequence<MaoSequence<256, 256>>();
    verify_sequence<SparqueSequence<128>>();
    verify_sequence<SparqueSequence<256>>();
    for (std::size_t n : {500000, 10000000, 100000000})
      sequence_cases(n);
  }
  if (selected == "all" || selected == "fenwick")
    for (std::size_t n : {4096, 1048576, 16777216, 100000000})
      fenwick_cases(n);
  if (selected == "all" || selected == "pool") {
    for (std::size_t n : {8192, 65536, 262144}) {
      pool_cases<8>(n);
      pool_cases<32>(n);
      pool_cases<128>(n);
    }
  }
}
