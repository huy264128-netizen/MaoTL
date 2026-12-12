#pragma once

#include <bit>
#include <cstddef>
#include <functional>
#include <span>
#include <utility>

namespace maotl {
  namespace detail {
    // 用二进制提升求满足 skip 的前缀长度。每一步尝试设置结果的一个二进制位。
    template <typename T, std::size_t N, typename Skip>
    constexpr std::size_t bound_index(std::span<T, N> data, Skip skip) {
      std::size_t result = 0;
      if constexpr (N == std::dynamic_extent) {
        const std::size_t n = data.size();
        for (std::size_t step = std::bit_floor(n); step != 0; step >>= 1) {
          // 先确认前缀还能延长 step 个元素，再比较延长后前缀的末元素。
          if (step <= n - result && skip(data[result + step - 1])) {
            result += step;
          }
        }
      } else {
        const auto probe = [&]<std::size_t Step>() {
          // 此前选中的步长都是 2 * Step 的倍数。若 N 的 Step 位为 1，
          // 即使 result 已取到不超过 N 的最大倍数，也仍有 Step 个位置。
          if constexpr ((N & Step) == 0) {
            if (Step > N - result) {
              return;
            }
          }
          if (skip(data[result + Step - 1])) {
            result += Step;
          }
        };
        // 展开从最高位到最低位的探测。N 为 0 时，展开序列为空。
        [&]<std::size_t... I>(std::index_sequence<I...>) {
          (probe.template operator()<(std::bit_floor(N) >> I)>(), ...);
        }(std::make_index_sequence<std::bit_width(N)>{});
      }
      return result;
    }
  } // namespace detail

  // 返回首个不排在 value 之前的元素下标，找不到时返回 data.size()。
  // 区间须按 compare 排好序，或至少满足本次查找所需的分区条件。
  template <typename T, std::size_t N, typename Value,
            typename Compare = std::less<>>
  [[nodiscard]] constexpr std::size_t
  lower_bound(std::span<T, N> data, const Value &value, Compare compare = {}) {
    return detail::bound_index(data, [&](const T &element) {
      return static_cast<bool>(std::invoke(compare, element, value));
    });
  }

  // 返回首个排在 value 之后的元素下标，找不到时返回 data.size()。
  // 区间须按 compare 排好序，或至少满足本次查找所需的分区条件。
  template <typename T, std::size_t N, typename Value,
            typename Compare = std::less<>>
  [[nodiscard]] constexpr std::size_t
  upper_bound(std::span<T, N> data, const Value &value, Compare compare = {}) {
    return detail::bound_index(data, [&](const T &element) {
      return !static_cast<bool>(std::invoke(compare, value, element));
    });
  }
} // namespace maotl
