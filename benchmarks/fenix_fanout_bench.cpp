#include "MaoTL/seq_container/list.hpp"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <numeric>
#include <random>
#include <vector>

namespace {
  using U32 = std::uint32_t;
  using U64 = std::uint64_t;
  using Clock = std::chrono::steady_clock;
  constexpr U32 queries = 65536;
  constexpr int rounds = 5;

  struct Input {
    std::vector<U32> seed, positions, insertions;
    U32 growth, batch;
    U64 expected_sum = 0;

    explicit Input(U32 n) : seed(n), positions(queries) {
      std::iota(seed.begin(), seed.end(), 0U);
      std::mt19937_64 random(42);
      for (auto &i : positions) {
        i = random() % n;
        expected_sum += i;
      }

      // 短序列分批计时，避免单棵树在测量中长到下一个规模。
      growth = std::clamp(n / 8, 1U, queries);
      batch = (64 + growth - 1) / growth;
      const U32 per_batch = batch * growth;
      insertions.resize((8192 + per_batch - 1) / per_batch * per_batch);
      for (U32 i = 0; i < insertions.size(); ++i)
        insertions[i] = random() % (n + i % growth + 1);
    }
  };

  void require(bool condition) {
    if (!condition) {
      std::fputs("Fenix benchmark result mismatch\n", stderr);
      std::abort();
    }
  }

  double measure(auto run) {
    auto start = Clock::now();
    run();
    return std::chrono::duration<double, std::nano>(Clock::now() - start)
        .count();
  }

  struct Sample {
    double read, edit, insert;
    std::size_t height;
    U64 hash;
  };

  template <typename List> Sample run(const Input &input) {
    List tree;
    tree.bulk_load(input.seed);
    const auto height = tree.tree_height();
    U64 sum = 0;
    const double read = measure([&] {
      for (auto i : input.positions)
        sum += tree[i];
      asm volatile("" : : "g"(sum) : "memory");
    });
    require(sum == input.expected_sum);

    const double edit = measure([&] {
      for (auto i : input.positions) {
        tree.erase(i);
        tree.insert(i, i);
      }
      asm volatile("" : : "g"(&tree) : "memory");
    });
    require(std::ranges::equal(tree, input.seed));

    double insert = 0;
    U64 hash = 0;
    std::vector<List> trees(input.batch);
    U32 cursor = 0;
    while (cursor < input.insertions.size()) {
      for (auto &seq : trees)
        seq.bulk_load(input.seed);
      insert += measure([&] {
        for (auto &seq : trees) {
          for (U32 i = 0; i < input.growth; ++i) {
            seq.insert(static_cast<U32>(input.seed.size()) + i,
                       input.insertions[cursor++]);
          }
        }
        asm volatile("" : : "g"(trees.data()) : "memory");
      });
      // 在计时区间外核对长度和内容顺序。
      for (const auto &seq : trees) {
        require(seq.size() == input.seed.size() + input.growth);
        for (auto value : seq)
          hash = hash * 1000003 + value;
      }
    }
    return {read / queries, edit / queries, insert / input.insertions.size(),
            height, hash};
  }

  struct Config {
    std::size_t leaf, internal, index_bits;
    Sample (*test)(const Input &);
  };

  template <std::size_t L, std::size_t I, typename Index = U32>
  constexpr Config config{L, I, sizeof(Index) * 8,
                          run<maotl::list<U32, L, Index, I>>};

  constexpr std::array configs{
      config<16, 16>,   config<32, 16>,   config<64, 8>,
      config<64, 16>,   config<64, 64>,   config<64, 256>,
      config<128, 4>,   config<128, 8>,   config<128, 16>,
      config<128, 64>,  config<128, 128>, config<128, 128, std::size_t>,
      config<256, 4>,   config<256, 8>,   config<256, 16>,
      config<256, 64>,  config<256, 256>, config<512, 4>,
      config<512, 8>,   config<512, 16>,  config<512, 64>,
      config<512, 256>, config<512, 512>, config<1024, 4>,
      config<1024, 8>,  config<1024, 16>, config<1024, 64>,
      config<1024, 256>};

  void benchmark(U32 n) {
    const Input input(n);
    std::array<std::array<Sample, rounds>, configs.size()> data{};
    U64 reference = 0;
    std::array<std::size_t, configs.size()> order;
    std::iota(order.begin(), order.end(), 0);
    std::mt19937 random(42);
    for (int trial = 0; trial <= rounds; ++trial) {
      std::shuffle(order.begin(), order.end(), random);
      for (auto i : order) {
        auto sample = configs[i].test(input);
        if (!trial && i == order.front())
          reference = sample.hash;
        require(reference == sample.hash);
        if (trial)
          data[i][trial - 1] = sample;
      }
    }
    for (std::size_t i = 0; i < configs.size(); ++i) {
      auto c = configs[i];
      auto median = [&](auto field) {
        std::array<double, rounds> times;
        for (int trial = 0; trial < rounds; ++trial)
          times[trial] = data[i][trial].*field;
        std::ranges::sort(times);
        return times[rounds / 2];
      };
      std::printf("%u\t%zu\t%zu\t%zu\t%zu\t%u\t%.4f\t%.4f\t%.4f\t%llu\n", n,
                  c.leaf, c.internal, c.index_bits, data[i][0].height,
                  input.growth, median(&Sample::read), median(&Sample::edit),
                  median(&Sample::insert),
                  static_cast<unsigned long long>(reference));
    }
    std::fflush(stdout);
  }
} // namespace

int main() {
  std::puts("n\tleaf\tinternal\tindex_bits\theight\tgrowth\t"
            "read_ns\tedit_ns\tinsert_ns\thash");
  for (auto n :
       {1,       4,      8,      15,     16,      17,      24,      31,
        32,      33,     48,     63,     64,      65,      96,      114,
        115,     127,    128,    129,    192,     228,     229,     255,
        256,     257,    384,    455,    456,     511,     512,     513,
        768,     911,    912,    1023,   1024,    1025,    1536,    2048,
        2049,    3072,   4096,   4097,   8192,    8193,    10000,   16384,
        16385,   32768,  32769,  65536,  65537,   100000,  131072,  131073,
        262144,  262145, 500000, 750000, 1000000, 2000000, 3000000, 5000000,
        10000000})
    benchmark(n);
}
