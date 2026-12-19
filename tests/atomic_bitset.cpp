#include "MaoTL/seq_container/atomic_bitset.hpp"
#include "MaoTL/seq_container/atomic_dynamic_bitset.hpp"
#include "test_suites.hpp"
#include <algorithm>
#include <barrier>
#include <cassert>
#include <iostream>
#include <random>
#include <sstream>
#include <thread>
#include <vector>

namespace {
  using maotl::atomic_bitset;
  using maotl::atomic_dynamic_bitset;

  static_assert(std::random_access_iterator<atomic_dynamic_bitset::iterator>);
  static_assert(
      std::random_access_iterator<atomic_dynamic_bitset::const_iterator>);
  static_assert(std::sortable<atomic_dynamic_bitset::iterator>);

  void fixed_bits() {
    atomic_bitset<0> empty;
    assert(empty.all() && empty.none() && empty.count() == 0);
    assert(empty.to_string().empty() && empty.to_ullong() == 0);

    atomic_bitset<137> bits;
    std::bitset<137> expected;
    std::mt19937 rng(42);
    for (int step = 0; step < 1000; ++step) {
      const auto pos = rng() % bits.size();
      bits.flip(pos);
      expected.flip(pos);
      assert(bits.to_string() == expected.to_string());
      const auto shift = rng() % 150;
      assert((bits << shift).to_string() == (expected << shift).to_string());
      assert((bits >> shift).to_string() == (expected >> shift).to_string());
      assert((~bits).to_string() == (~expected).to_string());
    }
    auto other = bits;
    other.flip();
    assert((bits | other).all());
    assert((bits & other).none());
    assert((bits ^ other).all());
    bits ^= bits;
    assert(bits.none());
    bits.set();
    assert(bits.count() == bits.size());
    assert(bits.test_and_reset(64));
    assert(!bits.test_and_set(64));
    assert(bits.test_and_flip(64));

    atomic_bitset<5> small("10110");
    assert(small.to_ulong() == 22 && small.to_string() == "10110");
    std::stringstream stream;
    stream << small;
    atomic_bitset<5> restored;
    stream >> restored;
    assert(restored == small);
    atomic_bitset<70> high;
    high.set(69);
    bool overflow = false;
    try {
      (void)high.to_ullong();
    } catch (const std::overflow_error &) {
      overflow = true;
    }
    assert(overflow);
  }

  void dynamic_bits() {
    atomic_dynamic_bitset bits;
    std::vector<bool> expected;
    std::mt19937 rng(43);

    for (int step = 0; step < 1200; ++step) {
      const bool value = (rng() & 1) != 0;
      switch (rng() % 6) {
      case 0:
        bits.push_back(value);
        expected.push_back(value);
        break;
      case 1: {
        const auto size = rng() % 200;
        bits.resize(size, value);
        expected.resize(size, value);
        break;
      }
      case 2: {
        const auto pos = rng() % (bits.size() + 1);
        const auto count = rng() % 10;
        bits.insert(bits.cbegin() + pos, count, value);
        expected.insert(expected.cbegin() + pos, count, value);
        break;
      }
      case 3:
        if (!bits.empty()) {
          const auto first = rng() % bits.size();
          const auto last = first + rng() % (bits.size() - first + 1);
          bits.erase(bits.cbegin() + first, bits.cbegin() + last);
          expected.erase(expected.cbegin() + first, expected.cbegin() + last);
        }
        break;
      case 4:
        bits.flip();
        expected.flip();
        break;
      default:
        if (!bits.empty()) {
          bits.pop_back();
          expected.pop_back();
        }
        break;
      }
      assert(bits.size() == expected.size());
      assert(std::ranges::equal(bits, expected));
      assert(bits.count() ==
             static_cast<std::size_t>(std::ranges::count(expected, true)));
    }
    bits.assign({true, false, true});
    bits.insert(bits.cbegin() + 1, bits.cbegin(), bits.cend());
    assert(
        (bits == atomic_dynamic_bitset{true, true, false, true, false, true}));
    std::ranges::sort(bits);
    assert(
        (bits == atomic_dynamic_bitset{false, false, true, true, true, true}));
    auto copy = bits;
    copy[0] = true;
    assert(!bits[0]);
    auto moved = std::move(copy);
    assert(copy.empty() && moved.front());
    bits.reserve(300);
    assert(bits.capacity() >= 300);
    bits.resize(193, true);
    bits.resize(65);
    bits.resize(193, false);
    assert(bits.count() == 63);
  }

  template <typename Bits> void search_bits(Bits &bits) {
    const auto &view = bits;
    const auto end = bits.size();
    assert(view.find_first_one() == end);
    assert(bits.try_acquire(end) == end);
    assert(bits.try_acquire(end + 1) == end);
    for (auto start = end; start > 0; --start) {
      const auto pos = start - 1;
      assert(view.find_first_zero(pos) == pos);
      assert(view.find_first_one(pos) == start);
      const auto claimed = bits.try_acquire(pos);
      assert(claimed == pos);
      assert(view.find_first_zero(pos) == end);
    }
    assert(bits.try_acquire() == end);
    if (end > 1) {
      bits.reset(0);
      bits.reset(end - 1);
      const auto claimed = bits.try_acquire(1);
      assert(claimed == end - 1 && view.find_first_zero() == 0);
    }
    bits.reset();
  }

  template <typename Bits> void shared_words(Bits &bits) {
    {
      std::vector<std::jthread> threads;
      for (std::size_t i = 0; i < 8; ++i)
        threads.emplace_back([&, i] {
          for (int repeat = 0; repeat < 1001; ++repeat)
            for (std::size_t pos = i; pos < bits.size(); pos += 8)
              bits.flip(pos);
        });
    }
    assert(bits.all());
    bits.reset();
    std::atomic<int> winners{0};
    {
      std::vector<std::jthread> threads;
      for (int i = 0; i < 8; ++i)
        threads.emplace_back([&] {
          if (!bits.test_and_set(0))
            ++winners;
        });
    }
    assert(winners == 1 && bits.count() == 1);

    bits.reset();
    std::vector<std::atomic<int>> claims(bits.size());
    std::barrier ready(8);
    {
      std::vector<std::jthread> threads;
      for (int i = 0; i < 8; ++i)
        threads.emplace_back([&] {
          ready.arrive_and_wait();
          for (;;) {
            const auto pos = bits.try_acquire();
            if (pos == bits.size())
              break;
            ++claims.at(pos);
          }
        });
    }
    assert(bits.all());
    for (const auto &count : claims)
      assert(count == 1);
  }
} // namespace

void maotl_tests::atomic_bits() {
  fixed_bits();
  dynamic_bits();
  atomic_bitset<137> fixed;
  atomic_dynamic_bitset dynamic;
  search_bits(fixed);
  for (auto size : {0, 1, 64, 65, 128, 137}) {
    dynamic.resize(size);
    search_bits(dynamic);
  }
  shared_words(fixed);
  shared_words(dynamic);
  std::cout << "[PASS] atomic bitsets and concurrent bit operations\n";
}
