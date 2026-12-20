#include "MaoTL/algorithm/bound.hpp"
#include "MaoTL/algorithm/insert_sort.hpp"
#include "MaoTL/algorithm/stable_sort.hpp"
#include "MaoTL/core/element_operations.hpp"
#include "MaoTL/core/lowbit.hpp"
#include "MaoTL/core/object_pool.hpp"
#include "MaoTL/seq_container/fenwick_tree/func.hpp"
#include "MaoTL/seq_container/list.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <iterator>
#include <list>
#include <memory>
#include <memory_resource>
#include <numeric>
#include <random>
#include <span>
#include <string_view>
#include <type_traits>
#include <vector>

namespace {
  using Clock = std::chrono::steady_clock;
  using U32 = std::uint32_t;
  using U64 = std::uint64_t;

  void require(bool condition) {
    if (!condition) {
      std::fputs("Benchmark correctness check failed\n", stderr);
      std::abort();
    }
  }

  void observe(auto value) { asm volatile("" : : "g"(value) : "memory"); }

  double elapsed(Clock::time_point start, std::size_t operations) {
    return std::chrono::duration<double, std::nano>(Clock::now() - start)
               .count() /
           operations;
  }

  template <std::size_t V>
  void report(const char *group, const char *type, std::size_t n,
              const char *workload, const std::array<const char *, V> &names,
              auto sample) {
    constexpr std::size_t rounds = 6;
    std::array<std::array<double, rounds>, V> measurements{};
    for (std::size_t round = 0; round <= rounds; ++round) {
      for (std::size_t offset = 0; offset < V; ++offset) {
        const auto i = (round + offset) % V;
        const auto time = sample(i);
        if (round != 0)
          measurements[i][round - 1] = time;
      }
    }
    for (std::size_t i = 0; i < V; ++i) {
      auto &row = measurements[i];
      std::ranges::sort(row);
      std::printf("%s\t%s\t%zu\t%s\t%s\t%.4f\n", group, type, n, workload,
                  names[i], (row[2] + row[3]) / 2);
    }
    std::fflush(stdout);
  }

  constexpr std::array sort_patterns{"random",  "few_keys",      "sorted",
                                     "reverse", "nearly_sorted", "equal"};

  template <typename T> decltype(auto) key(T &value) {
    if constexpr (std::is_same_v<std::remove_cv_t<T>, int>)
      return value;
    else
      return (value.key);
  }

  struct Record {
    int key = 0;
    std::array<U32, 7> payload{};
    bool operator==(const Record &) const = default;
  };
  static_assert(sizeof(Record) == 32);

  struct ByKey {
    template <typename T> bool operator()(const T &a, const T &b) const {
      return key(a) < key(b);
    }
  };

  template <typename T, std::size_t N, bool Insertion>
  void sort_cases(std::size_t n, const char *type) {
    using Sort = void (*)(std::span<T, N>);
    std::array<Sort, 3> sorts;
    std::array<const char *, 3> names;
    if constexpr (Insertion) {
      names = {"MaoTL insertion", "std::stable_sort", "std::sort"};
      sorts = {[](auto data) { maotl::insertion_sort(data, ByKey{}); },
               [](auto data) {
                 std::stable_sort(data.begin(), data.end(), ByKey{});
               },
               [](auto data) { std::sort(data.begin(), data.end(), ByKey{}); }};
    } else {
      names = {"MaoTL cmov", "MaoTL branch", "std::stable_sort"};
      sorts = {[](auto data) { maotl::stable_sort<true>(data, ByKey{}); },
               [](auto data) { maotl::stable_sort<false>(data, ByKey{}); },
               [](auto data) {
                 std::stable_sort(data.begin(), data.end(), ByKey{});
               }};
    }
    const auto count = std::max<std::size_t>(1, 32768 / n) * n;
    std::vector<T> seed(count), work(count), expected(count);
    std::mt19937 random(42);
    for (std::size_t pattern = 0; pattern < sort_patterns.size(); ++pattern) {
      for (std::size_t i = 0; i < count; ++i) {
        switch (pattern) {
        case 0:
          key(seed[i]) = int(random() & 0x7fffffff);
          break;
        case 1:
          key(seed[i]) = int(random() % 16);
          break;
        case 3:
          key(seed[i]) = int(n - i % n);
          break;
        case 5:
          key(seed[i]) = 7;
          break;
        default:
          key(seed[i]) = int(i % n);
          break;
        }
        if constexpr (std::is_same_v<T, Record>)
          seed[i].payload.fill(U32(i));
      }
      if (pattern == 4) {
        for (std::size_t block = 0; block < count; block += n) {
          for (std::size_t i = 0; i < std::max<std::size_t>(1, n / 100); ++i) {
            std::swap(seed[block + random() % n], seed[block + random() % n]);
          }
        }
      }
      expected = seed;
      for (std::size_t i = 0; i < count; i += n)
        std::stable_sort(expected.begin() + i, expected.begin() + i + n,
                         ByKey{});
      for (auto sort : sorts) {
        work = seed;
        for (std::size_t i = 0; i < count; i += n)
          sort(std::span<T, N>{work.data() + i, n});
        require(work == expected);
      }
      report(Insertion ? "insertion_sort" : "stable_sort", type, n,
             sort_patterns[pattern], names, [&](std::size_t version) {
               constexpr std::size_t repeats = 5;
               double time = 0;
               for (std::size_t r = 0; r < repeats; ++r) {
                 work = seed;
                 const auto start = Clock::now();
                 for (std::size_t i = 0; i < count; i += n)
                   sorts[version](std::span<T, N>{work.data() + i, n});
                 time += elapsed(start, count);
                 observe(work.data());
               }
               return time / repeats;
             });
    }
  }

  template <std::size_t N> void bound_cases(std::size_t n) {
    using Search = std::size_t (*)(std::span<const int, N>, int);
    constexpr std::array<Search, 2> lower{
        [](auto data, int value) { return maotl::lower_bound(data, value); },
        [](auto data, int value) -> std::size_t {
          return std::lower_bound(data.begin(), data.end(), value) -
                 data.begin();
        }};
    constexpr std::array<Search, 2> upper{
        [](auto data, int value) { return maotl::upper_bound(data, value); },
        [](auto data, int value) -> std::size_t {
          return std::upper_bound(data.begin(), data.end(), value) -
                 data.begin();
        }};
    const auto type = N == std::dynamic_extent ? "int dynamic" : "int fixed";
    for (bool is_upper : {false, true}) {
      const auto &search = is_upper ? upper : lower;
      std::mt19937 random(42);
      std::vector<int> values(n), keys(16384);
      for (std::size_t i = 0; i < n; ++i)
        values[i] = int(i / 3);
      const std::span<const int, N> data{values.data(), n};
      const int max = values.back();
      for (const auto *workload : {"uniform", "tail", "above"}) {
        for (auto &value : keys) {
          if (workload[0] == 'a')
            value = max + 1 + int(random() % 32);
          else if (workload[0] == 't')
            value = max - int(random() % (max / 8 + 1));
          else
            value = int(random() % (max + 3)) - 1;
        }
        for (const auto value : keys)
          require(search[0](data, value) == search[1](data, value));
        report(is_upper ? "upper_bound" : "lower_bound", type, n, workload,
               std::array{"MaoTL",
                          is_upper ? "std::upper_bound" : "std::lower_bound"},
               [&](std::size_t version) {
                 const auto start = Clock::now();
                 std::size_t total = 0;
                 for (int r = 0; r < 6; ++r)
                   for (const auto value : keys)
                     total += search[version](data, value);
                 observe(total);
                 return elapsed(start, keys.size() * 6);
               });
      }
    }
  }

  using MaoList = maotl::list<U32, 128, U32, 128>;

  auto nth(auto &sequence, std::size_t i) {
    if constexpr (requires { sequence.begin() + i; }) {
      return sequence.begin() + i;
    } else {
      if (i <= sequence.size() / 2)
        return std::next(sequence.begin(), i);
      return std::prev(sequence.end(), sequence.size() - i);
    }
  }

  void append(auto &sequence, U32 value) {
    if constexpr (std::is_same_v<std::remove_cvref_t<decltype(sequence)>,
                                 MaoList>)
      sequence.insert(value, U32(sequence.size()));
    else
      sequence.push_back(value);
  }

  template <typename Seq> Seq make_sequence(std::span<const U32> data) {
    if constexpr (std::is_same_v<Seq, MaoList>) {
      Seq sequence;
      sequence.bulk_load(data);
      return sequence;
    } else {
      return Seq(data.begin(), data.end());
    }
  }

  void list_cases(std::size_t n) {
    std::vector<U32> data(n);
    std::iota(data.begin(), data.end(), U32{0});
    std::mt19937 random(42);
    std::vector<std::size_t> positions(1024);
    for (auto &i : positions)
      i = random() % n;
    auto range_positions = positions;
    for (auto &i : range_positions)
      i %= n - 63;
    constexpr std::array names{"MaoTL list", "std::vector", "std::deque",
                               "std::list"};
    for (const auto *workload :
         {"bulk", "append", "read", "edit", "read_range64", "write_range64",
          "scan", "reverse_scan"}) {
      const std::string_view kind = workload;
      auto sample = [&]<typename Seq>() -> double {
        if (kind == "bulk") {
          const auto start = Clock::now();
          const auto values = make_sequence<Seq>(data);
          observe(&values);
          const auto time = elapsed(start, n);
          require(std::ranges::equal(data, values));
          return time;
        }
        if (kind == "append") {
          Seq values;
          const auto start = Clock::now();
          for (auto item : data)
            append(values, item);
          observe(&values);
          const auto time = elapsed(start, n);
          require(std::ranges::equal(data, values));
          return time;
        }
        auto values = make_sequence<Seq>(data);
        if (kind == "read") {
          const auto start = Clock::now();
          U64 sum = 0;
          for (auto i : positions) {
            if constexpr (requires { values[i]; })
              sum += values[i];
            else
              sum += *nth(values, i);
          }
          observe(sum);
          const auto time = elapsed(start, positions.size());
          require(sum ==
                  std::accumulate(positions.begin(), positions.end(), U64{0}));
          return time;
        }
        if (kind == "edit") {
          const auto start = Clock::now();
          for (auto i : positions) {
            if constexpr (std::is_same_v<Seq, MaoList>) {
              values.erase(U32(i));
              values.insert(U32(i), U32(i));
            } else {
              const auto next = values.erase(nth(values, i));
              values.insert(next, U32(i));
            }
          }
          observe(&values);
          const auto time = elapsed(start, positions.size());
          require(std::ranges::equal(data, values));
          return time;
        }
        if (kind == "read_range64" || kind == "write_range64") {
          std::array<U32, 64> block{};
          auto expected = data;
          if (kind == "write_range64") {
            block.fill(U32(n));
            for (auto i : range_positions)
              std::copy(block.begin(), block.end(), expected.begin() + i);
          }
          const auto start = Clock::now();
          for (auto i : range_positions) {
            if (kind == "read_range64") {
              if constexpr (std::is_same_v<Seq, MaoList>)
                values.read_range(U32(i), std::span{block});
              else
                std::copy_n(nth(values, i), block.size(), block.begin());
              observe(block.data());
            } else if constexpr (std::is_same_v<Seq, MaoList>) {
              values.write_range(U32(i), std::span{block});
            } else {
              std::copy(block.begin(), block.end(), nth(values, i));
            }
          }
          observe(&values);
          const auto time = elapsed(start, positions.size());
          if (kind == "read_range64") {
            require(std::equal(block.begin(), block.end(),
                               data.begin() + range_positions.back()));
          } else {
            require(std::ranges::equal(expected, values));
          }
          return time;
        }
        U64 sum = 0;
        const auto start = Clock::now();
        for (int r = 0; r < 12; ++r) {
          if (kind == "scan") {
            for (auto value : values)
              sum += value;
          } else {
            for (auto it = values.rbegin(); it != values.rend(); ++it)
              sum += *it;
          }
          observe(&values);
        }
        observe(sum);
        const auto time = elapsed(start, 12 * n);
        require(sum == 12 * std::accumulate(data.begin(), data.end(), U64{0}));
        return time;
      };
      report("sequence", "uint32", n, workload, names,
             [&](std::size_t version) {
               switch (version) {
               case 0:
                 return sample.template operator()<MaoList>();
               case 1:
                 return sample.template operator()<std::vector<U32>>();
               case 2:
                 return sample.template operator()<std::deque<U32>>();
               default:
                 return sample.template operator()<std::list<U32>>();
               }
             });
    }
    const auto values = make_sequence<MaoList>(data);
    report("sequence", "uint32", n, "scan", std::array{"MaoTL chunks"},
           [&](std::size_t) {
             U64 sum = 0;
             const auto start = Clock::now();
             for (int r = 0; r < 12; ++r) {
               values.for_each_chunk([&](std::span<const U32> chunk) {
                 for (auto value : chunk)
                   sum += value;
               });
               observe(&values);
             }
             observe(sum);
             const auto time = elapsed(start, 12 * n);
             require(sum ==
                     12 * std::accumulate(data.begin(), data.end(), U64{0}));
             return time;
           });
  }

  void fenwick_cases(std::size_t n) {
    namespace fenwick = maotl::fenwick;
    std::mt19937 random(42);
    std::vector<U64> input(n);
    for (auto &value : input)
      value = random() % 16;
    auto tree = input;
    auto prefix = input;
    std::partial_sum(prefix.begin(), prefix.end(), prefix.begin());
    fenwick::encode(std::span{tree});
    std::vector<std::size_t> positions(4096);
    std::vector<U64> keys(4096);
    for (auto &i : positions)
      i = random() % n;
    for (auto &value : keys)
      value = random() % (prefix.back() + 1);
    for (const auto *operation : {"encode", "decode", "query", "get", "lower",
                                  "upper", "update_query"}) {
      const std::string_view kind = operation;
      const char *baseline = kind == "encode"   ? "std::partial_sum"
                             : kind == "decode" ? "std::adjacent_difference"
                             : kind == "lower"  ? "std::lower_bound on prefix"
                             : kind == "upper"  ? "std::upper_bound on prefix"
                                                : "std::vector prefix";
      std::array<U64, 2> sums{};
      report(
          "fenwick", "uint64", n, operation,
          std::array{"MaoTL Fenwick", baseline}, [&](std::size_t version) {
            const bool mao = version == 0;
            if (kind == "encode" || kind == "decode") {
              double time = 0;
              for (int trial = 0; trial < 12; ++trial) {
                auto working = kind == "encode" ? input : (mao ? tree : prefix);
                const auto start = Clock::now();
                if (kind == "encode") {
                  if (mao)
                    fenwick::encode(std::span{working});
                  else
                    std::partial_sum(working.begin(), working.end(),
                                     working.begin());
                } else if (mao) {
                  fenwick::decode(std::span{working});
                } else {
                  std::adjacent_difference(working.begin(), working.end(),
                                           working.begin());
                }
                observe(working.data());
                time += elapsed(start, n);
                require(working ==
                        (kind == "encode" ? (mao ? tree : prefix) : input));
              }
              return time / 12;
            }
            auto work = mao ? tree : prefix;
            const std::span view{work};
            U64 sum = 0;
            const auto start = Clock::now();
            if (kind == "query") {
              for (auto i : positions)
                sum += mao ? fenwick::query(view, i) : work[i];
            } else if (kind == "get") {
              for (auto i : positions)
                sum += mao ? fenwick::get(view, i)
                           : work[i] - (i == 0 ? 0 : work[i - 1]);
            } else if (kind == "lower") {
              for (auto value : keys)
                sum += mao ? fenwick::lower_bound(view, value)
                           : std::lower_bound(work.begin(), work.end(), value) -
                                 work.begin();
            } else if (kind == "upper") {
              for (auto value : keys)
                sum += mao ? fenwick::upper_bound(view, value)
                           : std::upper_bound(work.begin(), work.end(), value) -
                                 work.begin();
            } else {
              for (std::size_t k = 0; k < positions.size(); ++k) {
                const auto i = positions[k];
                const auto j = positions[positions.size() - 1 - k];
                if (mao) {
                  fenwick::add(view, U64{1}, i);
                  sum += fenwick::query(view, j);
                } else {
                  for (std::size_t p = i; p < n; ++p)
                    ++work[p];
                  sum += work[j];
                }
              }
            }
            observe(sum);
            const auto time = elapsed(start, positions.size());
            sums[version] = sum;
            return time;
          });
      require(sums[0] == sums[1]);
    }
  }

  void lowbit_case() {
    std::mt19937_64 random(42);
    std::vector<U64> data(65536);
    for (auto &value : data)
      value = random() & (~U64{0} << (random() % 64));
    for (std::size_t i = 0; i < data.size(); i += 64)
      data[i] = 0;
    const auto stl = [](U64 value) {
      return value == 0 ? U64{0} : U64{1} << std::countr_zero(value);
    };
    for (auto value : data)
      require(maotl::lowbit(value) == stl(value));
    report("lowbit", "uint64", data.size(), "random",
           std::array{"MaoTL lowbit", "std::countr_zero and shift"},
           [&](std::size_t version) {
             U64 sum = 0;
             const auto start = Clock::now();
             for (int round = 0; round < 16; ++round) {
               if (version == 0) {
                 for (auto value : data)
                   sum += maotl::lowbit(value);
               } else {
                 for (auto value : data)
                   sum += stl(value);
               }
               observe(data.data());
             }
             observe(sum);
             return elapsed(start, data.size() * 16);
           });
  }

  void element_cases(std::size_t n) {
    using Operation = void (*)(U32 *, U32 *, std::size_t);
    constexpr std::array<std::array<Operation, 2>, 4> variants{
        {{[](U32 *out, U32 *in, std::size_t count) {
            maotl::copy_elements(out, in, count);
          },
          [](U32 *out, U32 *in, std::size_t count) {
            std::copy_n(in, count, out);
          }},
         {[](U32 *out, U32 *in, std::size_t count) {
            maotl::move_elements(out, in, count);
          },
          [](U32 *out, U32 *in, std::size_t count) {
            std::move(in, in + count, out);
          }},
         {[](U32 *out, U32 *, std::size_t count) {
            maotl::shift_elements_left(out, 1, count, 1);
          },
          [](U32 *out, U32 *, std::size_t count) {
            std::move(out + 1, out + count + 1, out);
          }},
         {[](U32 *out, U32 *, std::size_t count) {
            maotl::shift_elements_right(out, 0, count, 1);
          },
          [](U32 *out, U32 *, std::size_t count) {
            std::move_backward(out, out + count, out + count + 1);
          }}}};
    constexpr std::array operations{"copy", "move", "shift_left",
                                    "shift_right"};
    constexpr std::array standard{"std::copy_n", "std::move", "std::move",
                                  "std::move_backward"};
    const std::size_t chunks = std::max<std::size_t>(1, 65536 / n);
    std::vector<U32> input(chunks * (n + 1)), expected(input.size());
    std::iota(input.begin(), input.end(), U32{1});
    for (std::size_t i = 0; i < operations.size(); ++i) {
      auto initial = input;
      if (i < 2)
        std::ranges::fill(initial, U32{0});
      expected = initial;
      for (std::size_t chunk = 0; chunk < chunks; ++chunk) {
        const auto offset = chunk * (n + 1);
        variants[i][1](expected.data() + offset, input.data() + offset, n);
      }
      report("elements", "uint32", n, operations[i],
             std::array{"MaoTL", standard[i]}, [&](std::size_t version) {
               double time = 0;
               for (int rep = 0; rep < 16; ++rep) {
                 auto output = initial;
                 const auto start = Clock::now();
                 for (std::size_t chunk = 0; chunk < chunks; ++chunk) {
                   const auto offset = chunk * (n + 1);
                   variants[i][version](output.data() + offset,
                                        input.data() + offset, n);
                 }
                 observe(output.data());
                 time += elapsed(start, chunks * n);
                 require(output == expected);
               }
               return time / 16;
             });
    }
  }

  void pool_case() {
    constexpr std::size_t n = 8192;
    constexpr int repeats = 32;
    report("pool", "uint64", n, "warm_reuse",
           std::array{"MaoTL object_pool",
                      "std::pmr::unsynchronized_pool_resource"},
           [](std::size_t version) {
             const U64 expected = U64{repeats} * n * (n - 1) / 2;
             U64 sum = 0;
             double time;
             if (version == 0) {
               maotl::object_pool<U64> pool;
               std::vector<std::size_t> handles(n);
               for (auto &handle : handles)
                 handle = pool.allocate(0);
               for (auto handle : handles)
                 pool.deallocate(handle);
               const auto start = Clock::now();
               for (int repeat = 0; repeat < repeats; ++repeat) {
                 for (std::size_t i = 0; i < n; ++i)
                   handles[i] = pool.allocate(i);
                 for (auto handle : handles)
                   sum += pool[handle];
                 for (auto handle : handles)
                   pool.deallocate(handle);
                 observe(&pool);
               }
               observe(sum);
               time = elapsed(start, n * repeats);
             } else {
               std::pmr::unsynchronized_pool_resource resource;
               std::pmr::polymorphic_allocator<U64> pool{&resource};
               std::vector<U64 *> handles(n);
               for (auto &handle : handles)
                 handle = pool.allocate(1);
               for (auto handle : handles)
                 pool.deallocate(handle, 1);
               const auto start = Clock::now();
               for (int repeat = 0; repeat < repeats; ++repeat) {
                 for (std::size_t i = 0; i < n; ++i) {
                   handles[i] = pool.allocate(1);
                   std::construct_at(handles[i], i);
                 }
                 for (auto handle : handles)
                   sum += *handle;
                 for (auto handle : handles) {
                   std::destroy_at(handle);
                   pool.deallocate(handle, 1);
                 }
                 observe(&resource);
               }
               observe(sum);
               time = elapsed(start, n * repeats);
             }
             require(sum == expected);
             return time;
           });
  }
} // namespace

int main() {
  std::puts("group\ttype\tn\tworkload\timplementation\tns");
  constexpr auto dynamic = std::dynamic_extent;
  for (auto n : {8, 16, 32, 64})
    sort_cases<int, dynamic, true>(n, "int dynamic");
  sort_cases<int, 16, true>(16, "int fixed");
  sort_cases<int, 32, true>(32, "int fixed");
  for (auto n : {32, 256, 4096, 16384, 262144})
    sort_cases<int, dynamic, false>(n, "int dynamic");
  sort_cases<int, 32, false>(32, "int fixed");
  sort_cases<int, 256, false>(256, "int fixed");
  for (auto n : {256, 16384, 262144})
    sort_cases<Record, dynamic, false>(n, "record32 dynamic");
  for (auto n : {32, 33, 1000, 1024, 1536, 65536, 1048576})
    bound_cases<dynamic>(n);
  bound_cases<32>(32);
  bound_cases<33>(33);
  bound_cases<1000>(1000);
  bound_cases<1024>(1024);
  bound_cases<1536>(1536);
  bound_cases<65536>(65536);
  bound_cases<1048576>(1048576);
  for (auto n : {8192, 65536}) {
    list_cases(n);
    fenwick_cases(n);
  }
  lowbit_case();
  for (auto n : {16, 1024, 65536})
    element_cases(n);
  pool_case();
}
