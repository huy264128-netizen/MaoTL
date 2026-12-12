#pragma once

#include "MaoTL/algorithm/insert_sort.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <functional>
#include <iterator>
#include <ranges> // IWYU pragma: keep
#include <span>
#include <utility>
#include <vector>

// 初始有序块的元素数。每块先做插入排序，块大小必须是 2 的幂。
#ifndef STABLE_SORT_MINIUM_BLOCK_SIZE
#define STABLE_SORT_MINIUM_BLOCK_SIZE 16
#endif

// 一次边界检查后连续归并的元素数。设为 0 时逐元素检查边界。
#ifndef MAOTL_STABLE_SORT_MERGE_UNROLL_SIZE
#define MAOTL_STABLE_SORT_MERGE_UNROLL_SIZE 16
#endif

namespace maotl {
  namespace detail {
    // 将两个相邻的有序段稳定归并到 dest。
    // source 的前 dest.size() 个元素由两段相邻的有序序列组成，
    // 左段长 left_size，右段占其余位置。任一段可以为空。
    // dest 与源范围互不重叠，并且已经含有可被移动赋值的对象。
    template <bool UseCmov, typename T, typename Compare>
    constexpr void stable_sort_merge(std::span<T> dest, T *source,
                                     std::size_t left_size, Compare &compare) {
      // 两个游标分别指向各段下一个尚未搬出的元素。
      std::size_t lp = 0;
      std::size_t rp = left_size;
      const std::size_t right = dest.size();

      // 任一段为空时可以直接搬运。两段都非空时，只需比较右段首元素
      // 和左段尾元素。若右首无需排在左尾之前，两段顺序已经衔接。
      // 边界元素等价时也可以整段搬运，左段仍保留在右段之前。
      if (right == 0) {
        return;
      }
      if (left_size == 0 || left_size == right ||
          !static_cast<bool>(
              std::invoke(compare, std::as_const(source[left_size]),
                          std::as_const(source[left_size - 1])))) {
        std::move(source, source + right, dest.data());
        return;
      }

      // 每次写入只移动选中的元素，并推进对应游标。
      const auto write = [&](std::size_t i, bool take_right) {
        if constexpr (UseCmov) {
          // 掩码为全 1 时取右下标，为全 0 时取左下标。
          // 这种写法便于 GCC 在展开后生成条件移动，具体指令由编译器决定。
          const std::size_t mask = std::size_t{0} - take_right;
          const std::size_t next = (lp & ~mask) | (rp & mask);
          lp += !take_right;
          rp += take_right;
          dest[i] = std::move(source[next]);
        } else if (take_right) {
          dest[i] = std::move(source[rp++]);
        } else {
          dest[i] = std::move(source[lp++]);
        }
      };

      // 比较两段的当前元素，并将排在前面的一个写入 dest[i]。
      const auto write_next = [&](std::size_t i) {
        // 仅当右首严格排在左首之前才取右段。等价时取左段以保持稳定性。
        const bool take_right = static_cast<bool>(std::invoke(
            compare, std::as_const(source[rp]), std::as_const(source[lp])));
        write(i, take_right);
      };

      std::size_t i = 0;
      constexpr std::size_t width = MAOTL_STABLE_SORT_MERGE_UNROLL_SIZE;
      if constexpr (width != 0) {
        // 一批最多从同一侧取 width 个元素。只要两侧起初都至少剩
        // width 个元素，整批就可以共用这一次边界检查。
        while (left_size - lp >= width && right - rp >= width) {
          template for (constexpr std::size_t offset :
                        std::views::iota(std::size_t{0}, width)) {
            write_next(i + offset);
          }
          i += width;
        }
      }
      // 有一侧凑不满一批时，逐个归并，直至任一侧耗尽。
      while (lp < left_size && rp < right) {
        write_next(i++);
      }
      // 剩余元素本身已有序，连续移动到输出的未写入区间。
      if (lp < left_size) {
        std::move(source + lp, source + left_size, dest.data() + i);
      } else {
        std::move(source + rp, source + right, dest.data() + i);
      }
    }

    // 逐轮合并已有的有序块，并将最终结果写回 data。
    // 调用时 data.size() > B，source 已按 B 个元素分块排好序，
    // 最后一块可以较短。
    // source 和 target 分别指向两块各有 data.size() 个对象的缓冲区，
    // 其中一块是 data 本身。固定和动态长度共用这里的归并轮次。
    template <std::size_t B, bool UseCmov, typename T, typename Compare>
    constexpr void stable_sort_merge_passes(std::span<T> data, T *source,
                                            T *target, Compare &compare) {
      const std::size_t n = data.size();
      // (n - 1) / B 等于初始块数减一。其位宽给出合并成一块所需的轮数。
      const std::size_t passes = std::bit_width((n - 1) / B);
      for (std::size_t pass = 0; pass < passes; ++pass) {
        // 每轮把相邻的两个有序段合成一个，下一轮的段长翻倍。
        const std::size_t step = B << pass;
        for (std::size_t left = 0; left < n;) {
          // 用剩余长度限制两段的终点，末尾的右段可以较短或为空。
          const std::size_t mid = left + std::min(step, n - left);
          const std::size_t right = mid + std::min(step, n - mid);
          stable_sort_merge<UseCmov>(std::span<T>{target + left, right - left},
                                     source + left, mid - left, compare);
          left = right;
        }
        // 刚写入的缓冲区成为下一轮的源。
        std::swap(source, target);
      }
      // 最终结果可能已经在调用方的 span 内，只有落在辅助缓冲区才搬回。
      if (source != data.data()) {
        std::move(source, source + n, data.data());
      }
    }

    // 负责完整排序流程，先做分块插入排序，再准备缓冲区并启动归并。
    template <bool UseCmov, typename T, typename Compare, std::size_t N>
    constexpr void stable_sort_impl(std::span<T, N> data, Compare &compare) {
      constexpr std::size_t B = STABLE_SORT_MINIUM_BLOCK_SIZE;
      static_assert(std::has_single_bit(B));

      // 能装进一个块的输入由插入排序直接完成，无需辅助缓冲区。
      if constexpr (N == std::dynamic_extent) {
        const std::size_t n = data.size();
        if (n <= B) {
          insertion_sort(data, std::ref(compare));
          return;
        }

        // 即使总长度在运行时确定，每个完整块也用固定长度的插入排序。
        const std::size_t full_blocks = n / B;
        for (std::size_t i = 0; i < full_blocks; ++i) {
          insertion_sort(data.subspan(i * B).template first<B>(),
                         std::ref(compare));
        }
        if (const std::size_t tail = n % B; tail > 1) {
          insertion_sort(data.last(tail), std::ref(compare));
        }

        // 动态长度先把有序块移动构造到 vector，第一轮写回原序列。
        std::vector<T> buffer(std::make_move_iterator(data.begin()),
                              std::make_move_iterator(data.end()));
        stable_sort_merge_passes<B, UseCmov>(data, buffer.data(), data.data(),
                                             compare);
      } else if constexpr (N <= B) {
        insertion_sort(data, std::ref(compare));
      } else {
        constexpr std::size_t full_blocks = N / B;
        for (std::size_t i = 0; i < full_blocks; ++i) {
          insertion_sort(data.subspan(i * B).template first<B>(),
                         std::ref(compare));
        }
        // 固定长度的尾块大小也已知，可以走固定长度的插入排序。
        if constexpr (constexpr std::size_t tail = N % B; tail > 1) {
          insertion_sort(data.template last<tail>(), std::ref(compare));
        }

        // 固定长度使用局部数组作为辅助缓冲区。元素须可默认构造，
        // 第一轮从原序列移动赋值到数组。
        std::array<T, N> buffer;
        stable_sort_merge_passes<B, UseCmov>(std::span<T>{data}, data.data(),
                                             buffer.data(), compare);
      }
    }
  } // namespace detail

  // 带显式归并模式的公开入口，将稳定排序结果写回 data。
  // compare 表示第一个实参是否应排在
  // 第二个之前，并须满足严格弱序。等价元素保持原有的相对顺序。
  // UseCmov 为 true 时使用便于生成条件移动的下标选择，false 时使用普通分支。
  template <bool UseCmov, typename T, typename Compare = std::less<>,
            std::size_t N>
  constexpr void stable_sort(std::span<T, N> data, Compare compare = {}) {
    detail::stable_sort_impl<UseCmov>(data, compare);
  }

  // 默认归并模式的公开入口，使用与 stable_sort<true> 相同的实现。
  template <typename T, typename Compare = std::less<>, std::size_t N>
  constexpr void stable_sort(std::span<T, N> data, Compare compare = {}) {
    detail::stable_sort_impl<true>(data, compare);
  }
} // namespace maotl
