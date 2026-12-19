#pragma once

#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace maotl::detail {
  using bit_word = std::uint64_t;
  inline constexpr std::size_t bits_per_word = 64;

  constexpr std::size_t word_count(std::size_t size) noexcept {
    return size / bits_per_word + (size % bits_per_word != 0);
  }

  constexpr bit_word bit_mask(std::size_t position) noexcept {
    return bit_word{1} << (position % bits_per_word);
  }

  constexpr bit_word low_mask(std::size_t count) noexcept {
    return count == bits_per_word ? ~bit_word{0} : (bit_word{1} << count) - 1;
  }

  constexpr bit_word tail_mask(std::size_t size) noexcept {
    return size % bits_per_word ? low_mask(size % bits_per_word) : ~bit_word{0};
  }

  // Copying a word takes an atomic snapshot, including during vector growth.
  struct atomic_bit_word {
    std::atomic<bit_word> value{0};

    atomic_bit_word() noexcept = default;
    atomic_bit_word(const atomic_bit_word &other) noexcept
        : value(other.value.load()) {}
    atomic_bit_word &operator=(const atomic_bit_word &other) noexcept {
      if (this != &other)
        value.store(other.value.load());
      return *this;
    }
  };

  enum class bit_search { zero, one, acquire };

  // Search [start, size). Only the successful claim is atomic across callers.
  template <bit_search mode, typename Storage>
  std::size_t search_bits(Storage &storage, std::size_t size,
                          std::size_t start) noexcept {
    if (start >= size)
      return size;

    auto mask = ~low_mask(start % bits_per_word);
    for (auto i = start / bits_per_word; i < storage.size(); ++i) {
      if (i + 1 == storage.size())
        mask &= tail_mask(size);
      auto &word = storage[i].value;
      auto current = word.load();
      for (;;) {
        const auto candidates =
            (mode == bit_search::one ? current : ~current) & mask;
        if (!candidates)
          break;
        const auto offset = std::countr_zero(candidates);
        if constexpr (mode == bit_search::acquire) {
          // A failed CAS refreshes current, so retry within this word.
          if (!word.compare_exchange_weak(current, current | bit_mask(offset)))
            continue;
        }
        return i * bits_per_word + offset;
      }
      mask = ~bit_word{0};
    }
    return size;
  }

  class atomic_bit_reference {
    std::atomic<bit_word> *word_;
    bit_word mask_;

  public:
    atomic_bit_reference(std::atomic<bit_word> &word, bit_word mask) noexcept
        : word_(&word), mask_(mask) {}

    operator bool() const noexcept { return (word_->load() & mask_) != 0; }
    bool operator~() const noexcept { return !static_cast<bool>(*this); }

    bool exchange(bool value) const noexcept {
      const auto old =
          value ? word_->fetch_or(mask_) : word_->fetch_and(~mask_);
      return (old & mask_) != 0;
    }

    atomic_bit_reference &operator=(bool value) noexcept {
      exchange(value);
      return *this;
    }

    const atomic_bit_reference &operator=(bool value) const noexcept {
      exchange(value);
      return *this;
    }

    atomic_bit_reference &
    operator=(const atomic_bit_reference &other) noexcept {
      return *this = static_cast<bool>(other);
    }

    const atomic_bit_reference &
    operator=(const atomic_bit_reference &other) const noexcept {
      return *this = static_cast<bool>(other);
    }

    atomic_bit_reference &flip() noexcept {
      word_->fetch_xor(mask_);
      return *this;
    }

    bool test_and_flip() const noexcept {
      return (word_->fetch_xor(mask_) & mask_) != 0;
    }

    friend void swap(atomic_bit_reference left,
                     atomic_bit_reference right) noexcept {
      const bool value = left;
      left = right;
      right = value;
    }
  };
} // namespace maotl::detail
