#include "MaoTL/seq_container/fenwick_tree/func.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <ranges>
#include <span>
#include <vector>

namespace {

  using ValueType = std::uint64_t;
  using Clock = std::chrono::steady_clock;

  inline void clobber_memory(void *ptr) {
    asm volatile("" : "+r"(ptr) : : "memory");
  }

  // 完全经典的 next_node 实现（静态与动态各一份）
  template <typename T, std::size_t N>
  [[gnu::noinline]] void classic_encode(std::span<T, N> data) {
    for (std::size_t i : std::views::iota(std::size_t{0}, data.size())) {
      std::size_t j = maotl::fenwick::next_node(i);
      if (j < data.size()) {
        data[j] += data[i];
      }
    }
  }

  template <typename T, std::size_t N>
  [[gnu::noinline]] void classic_decode(std::span<T, N> data) {
    for (std::size_t i :
         std::views::iota(std::size_t{0}, data.size()) | std::views::reverse) {
      std::size_t j = maotl::fenwick::next_node(i);
      if (j < data.size()) {
        data[j] -= data[i];
      }
    }
  }

  template <typename Fn> double measure_ns(Fn &&fn, std::size_t n) {
    std::size_t iters =
        std::max<std::size_t>(10, 2'000'000 / std::max<std::size_t>(n, 1));
    std::size_t warmup = std::max<std::size_t>(5, iters / 4);
    for (std::size_t i = 0; i < warmup; ++i) {
      fn();
    }
    auto t0 = Clock::now();
    for (std::size_t i = 0; i < iters; ++i) {
      fn();
    }
    double dt =
        std::chrono::duration<double, std::nano>(Clock::now() - t0).count();
    if (dt > 0.0) {
      iters = static_cast<std::size_t>(
          std::clamp(iters * (10'000'000.0 / dt), 10.0, 100'000'000.0));
    }

    constexpr int kSamples = 7;
    std::array<double, kSamples> samples{};
    for (int k = 0; k < kSamples; ++k) {
      auto a = Clock::now();
      for (std::size_t i = 0; i < iters; ++i) {
        fn();
      }
      auto b = Clock::now();
      samples[k] = std::chrono::duration<double, std::nano>(b - a).count() /
                   static_cast<double>(iters);
    }
    std::sort(samples.begin(), samples.end());
    return samples[kSamples / 2];
  }

  template <std::size_t N> void bench_size() {
    std::vector<ValueType> buf(N);
    std::iota(buf.begin(), buf.end(), ValueType{1});

    // 正确性校验
    {
      auto r = buf, a = buf, b = buf;
      classic_encode(std::span<ValueType>{r});
      maotl::fenwick::encode(std::span<ValueType>{a});
      maotl::fenwick::encode(std::span<ValueType, N>{b.data(), N});
      assert(a == r && b == r);
      classic_decode(std::span<ValueType>{r});
      maotl::fenwick::decode(std::span<ValueType>{a});
      maotl::fenwick::decode(std::span<ValueType, N>{b.data(), N});
      assert(r == buf && a == buf && b == buf);
    }

    std::size_t dn = N;
    asm volatile("" : "+r"(dn));
    std::span<ValueType> spd{buf.data(), dn};
    std::span<ValueType, N> sps{buf.data(), N};

    double ec_dyn = measure_ns(
        [&] {
          classic_encode(spd);
          clobber_memory(buf.data());
        },
        N);
    double ec_sta = measure_ns(
        [&] {
          classic_encode(sps);
          clobber_memory(buf.data());
        },
        N);
    double em_dyn = measure_ns(
        [&] {
          maotl::fenwick::encode(spd);
          clobber_memory(buf.data());
        },
        N);
    double em_sta = measure_ns(
        [&] {
          maotl::fenwick::encode(sps);
          clobber_memory(buf.data());
        },
        N);

    double dc_dyn = measure_ns(
        [&] {
          classic_decode(spd);
          clobber_memory(buf.data());
        },
        N);
    double dc_sta = measure_ns(
        [&] {
          classic_decode(sps);
          clobber_memory(buf.data());
        },
        N);
    double dm_dyn = measure_ns(
        [&] {
          maotl::fenwick::decode(spd);
          clobber_memory(buf.data());
        },
        N);
    double dm_sta = measure_ns(
        [&] {
          maotl::fenwick::decode(sps);
          clobber_memory(buf.data());
        },
        N);

    std::cout << N << "," << ec_dyn << "," << em_dyn << "," << ec_sta << ","
              << em_sta << "," << dc_dyn << "," << dm_dyn << "," << dc_sta
              << "," << dm_sta << "\n";
  }

} // namespace

int main() {
  bench_size<4>();
  bench_size<8>();
  bench_size<16>();
  bench_size<24>();
  bench_size<32>();
  bench_size<64>();
  bench_size<100>();
  bench_size<128>();
  bench_size<256>();
  bench_size<1000>();
  bench_size<1024>();
  bench_size<4096>();
  bench_size<16384>();
  bench_size<65536>();
  bench_size<262144>();
  bench_size<1048576>();
  return 0;
}
