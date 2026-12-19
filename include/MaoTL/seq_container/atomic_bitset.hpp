#pragma once

#include "MaoTL/seq_container/detail/atomic_bit_storage.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <bitset>
#include <cassert>
#include <istream>
#include <limits>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace maotl {
  // Concurrent bit access is atomic. Operations covering several words
  // consist of separate atomic operations.
  template <std::size_t N> class atomic_bitset {
    using word_type = detail::bit_word;
    static constexpr auto word_bits = detail::bits_per_word;
    static constexpr auto words = detail::word_count(N);
    std::array<detail::atomic_bit_word, words> storage_{};

    void trim() noexcept {
      if constexpr (words != 0)
        storage_.back().value.fetch_and(detail::tail_mask(N));
    }

    static void check(std::size_t pos) {
      if (pos >= N)
        throw std::out_of_range("atomic_bitset position");
    }

    template <typename UInt> UInt to_integer() const {
      UInt result = 0;
      for (std::size_t i = 0; i < words; ++i) {
        auto word = storage_[i].value.load();
        if (word == 0)
          continue;
        constexpr auto digits = std::numeric_limits<UInt>::digits;
        if (i * word_bits >= digits)
          throw std::overflow_error("atomic_bitset integer overflow");
        if (word > (std::numeric_limits<UInt>::max() >> (i * word_bits)))
          throw std::overflow_error("atomic_bitset integer overflow");
        result |= static_cast<UInt>(word) << (i * word_bits);
      }
      return result;
    }

  public:
    using reference = detail::atomic_bit_reference;

    atomic_bitset() noexcept = default;
    atomic_bitset(unsigned long long value) noexcept {
      if constexpr (words != 0) {
        storage_[0].value.store(static_cast<word_type>(value));
        trim();
      }
    }

    template <typename Char, typename Traits>
    explicit atomic_bitset(std::basic_string_view<Char, Traits> text,
                           std::size_t pos = 0,
                           std::size_t count = std::string_view::npos,
                           Char zero = Char('0'), Char one = Char('1')) {
      auto part = text.substr(pos, count);
      const auto length = (std::min)(N, part.size());
      for (std::size_t i = 0; i < part.size(); ++i) {
        const auto ch = part[i];
        if (Traits::eq(ch, zero))
          continue;
        if (!Traits::eq(ch, one))
          throw std::invalid_argument("atomic_bitset invalid character");
        if (i < length)
          (*this)[length - 1 - i] = true;
      }
    }

    template <typename Char, typename Traits, typename Alloc>
    explicit atomic_bitset(const std::basic_string<Char, Traits, Alloc> &text,
                           std::size_t pos = 0,
                           std::size_t count = std::string_view::npos,
                           Char zero = Char('0'), Char one = Char('1'))
        : atomic_bitset(std::basic_string_view<Char, Traits>(text), pos, count,
                        zero, one) {}

    template <typename Char>
    explicit atomic_bitset(const Char *text,
                           std::size_t count = std::string_view::npos,
                           Char zero = Char('0'), Char one = Char('1'))
        : atomic_bitset(count == std::string_view::npos
                            ? std::basic_string_view<Char>(text)
                            : std::basic_string_view<Char>(text, count),
                        0, count, zero, one) {}

    static constexpr std::size_t size() noexcept { return N; }

    reference operator[](std::size_t pos) noexcept {
      assert(pos < N);
      return {storage_[pos / word_bits].value, detail::bit_mask(pos)};
    }
    bool operator[](std::size_t pos) const noexcept {
      assert(pos < N);
      return (storage_[pos / word_bits].value.load() & detail::bit_mask(pos)) !=
             0;
    }

    bool test(std::size_t pos) const {
      check(pos);
      return (*this)[pos];
    }

    // Search from start inclusively, returning size() on failure.
    std::size_t find_first_zero(std::size_t start = 0) const noexcept {
      return detail::search_bits<detail::bit_search::zero>(storage_, size(),
                                                           start);
    }
    std::size_t find_first_one(std::size_t start = 0) const noexcept {
      return detail::search_bits<detail::bit_search::one>(storage_, size(),
                                                          start);
    }
    [[nodiscard]] std::size_t try_acquire(std::size_t start = 0) noexcept {
      return detail::search_bits<detail::bit_search::acquire>(storage_, size(),
                                                              start);
    }

    bool test_and_set(std::size_t pos, bool value = true) {
      check(pos);
      return (*this)[pos].exchange(value);
    }

    bool test_and_reset(std::size_t pos) { return test_and_set(pos, false); }

    bool test_and_flip(std::size_t pos) {
      check(pos);
      return (*this)[pos].test_and_flip();
    }

    atomic_bitset &set(std::size_t pos, bool value = true) {
      test_and_set(pos, value);
      return *this;
    }
    atomic_bitset &reset(std::size_t pos) { return set(pos, false); }
    atomic_bitset &flip(std::size_t pos) {
      test_and_flip(pos);
      return *this;
    }

    atomic_bitset &set() noexcept {
      for (std::size_t i = 0; i < words; ++i)
        storage_[i].value.store(i + 1 == words ? detail::tail_mask(N)
                                               : ~word_type{0});
      return *this;
    }
    atomic_bitset &reset() noexcept {
      for (auto &word : storage_)
        word.value.store(0);
      return *this;
    }
    atomic_bitset &flip() noexcept {
      for (std::size_t i = 0; i < words; ++i)
        storage_[i].value.fetch_xor(i + 1 == words ? detail::tail_mask(N)
                                                   : ~word_type{0});
      return *this;
    }

    std::size_t count() const noexcept {
      std::size_t result = 0;
      for (const auto &word : storage_)
        result += std::popcount(word.value.load());
      return result;
    }
    bool any() const noexcept {
      for (const auto &word : storage_)
        if (word.value.load())
          return true;
      return false;
    }
    bool none() const noexcept { return !any(); }
    bool all() const noexcept { return count() == N; }

    atomic_bitset &operator&=(const atomic_bitset &other) noexcept {
      if (this == &other)
        return *this;
      for (std::size_t i = 0; i < words; ++i)
        storage_[i].value.fetch_and(other.storage_[i].value.load());
      return *this;
    }
    atomic_bitset &operator|=(const atomic_bitset &other) noexcept {
      if (this == &other)
        return *this;
      for (std::size_t i = 0; i < words; ++i)
        storage_[i].value.fetch_or(other.storage_[i].value.load());
      return *this;
    }
    atomic_bitset &operator^=(const atomic_bitset &other) noexcept {
      if (this == &other)
        return reset();
      for (std::size_t i = 0; i < words; ++i)
        storage_[i].value.fetch_xor(other.storage_[i].value.load());
      return *this;
    }

    atomic_bitset &operator<<=(std::size_t shift) noexcept {
      if (shift >= N)
        return reset();
      if (shift == 0)
        return *this;
      const auto whole = shift / word_bits;
      const auto part = shift % word_bits;
      for (std::size_t i = words; i-- > 0;) {
        word_type value = 0;
        if (i >= whole) {
          value = storage_[i - whole].value.load() << part;
          if (part && i > whole)
            value |= storage_[i - whole - 1].value.load() >> (word_bits - part);
        }
        if (i + 1 == words)
          value &= detail::tail_mask(N);
        storage_[i].value.store(value);
      }
      return *this;
    }

    atomic_bitset &operator>>=(std::size_t shift) noexcept {
      if (shift >= N)
        return reset();
      if (shift == 0)
        return *this;
      const auto whole = shift / word_bits;
      const auto part = shift % word_bits;
      for (std::size_t i = 0; i < words; ++i) {
        word_type value = 0;
        if (i < words - whole) {
          value = storage_[i + whole].value.load() >> part;
          if (part && i + whole + 1 < words)
            value |= storage_[i + whole + 1].value.load() << (word_bits - part);
        }
        storage_[i].value.store(value);
      }
      return *this;
    }

    atomic_bitset operator~() const noexcept {
      auto result = *this;
      result.flip();
      return result;
    }
    atomic_bitset operator<<(std::size_t shift) const noexcept {
      auto result = *this;
      result <<= shift;
      return result;
    }
    atomic_bitset operator>>(std::size_t shift) const noexcept {
      auto result = *this;
      result >>= shift;
      return result;
    }

    friend atomic_bitset operator&(atomic_bitset left,
                                   const atomic_bitset &right) noexcept {
      return left &= right;
    }
    friend atomic_bitset operator|(atomic_bitset left,
                                   const atomic_bitset &right) noexcept {
      return left |= right;
    }
    friend atomic_bitset operator^(atomic_bitset left,
                                   const atomic_bitset &right) noexcept {
      return left ^= right;
    }
    friend bool operator==(const atomic_bitset &left,
                           const atomic_bitset &right) noexcept {
      if (&left == &right)
        return true;
      for (std::size_t i = 0; i < words; ++i)
        if (left.storage_[i].value.load() != right.storage_[i].value.load())
          return false;
      return true;
    }

    unsigned long to_ulong() const { return to_integer<unsigned long>(); }
    unsigned long long to_ullong() const {
      return to_integer<unsigned long long>();
    }

    template <typename Char = char, typename Traits = std::char_traits<Char>,
              typename Alloc = std::allocator<Char>>
    std::basic_string<Char, Traits, Alloc>
    to_string(Char zero = Char('0'), Char one = Char('1')) const {
      std::basic_string<Char, Traits, Alloc> result(N, zero);
      for (std::size_t i = 0; i < words; ++i) {
        auto value = storage_[i].value.load();
        while (value) {
          auto offset = std::countr_zero(value);
          result[N - 1 - (i * word_bits + offset)] = one;
          value &= value - 1;
        }
      }
      return result;
    }

    template <typename Char, typename Traits>
    friend std::basic_ostream<Char, Traits> &
    operator<<(std::basic_ostream<Char, Traits> &out,
               const atomic_bitset &bits) {
      return out << std::bitset<N>(bits.to_string());
    }

    template <typename Char, typename Traits>
    friend std::basic_istream<Char, Traits> &
    operator>>(std::basic_istream<Char, Traits> &in, atomic_bitset &bits) {
      std::bitset<N> snapshot(bits.to_string());
      in >> snapshot;
      if (!in.fail())
        bits = atomic_bitset(snapshot.to_string());
      return in;
    }
  };
} // namespace maotl
