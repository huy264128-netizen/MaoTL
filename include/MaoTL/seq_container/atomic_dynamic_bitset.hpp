#pragma once

#include "MaoTL/seq_container/detail/atomic_bit_storage.hpp"
#include <algorithm>
#include <bit>
#include <cassert>
#include <compare>
#include <concepts>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>
#include <vector>

namespace maotl {
  // Bit access is atomic while the size and storage are stable.
  // Structural changes require external synchronization. Reacquire iterators
  // and references after resizing, inserting, erasing, swapping or moving.
  class atomic_dynamic_bitset {
    using word_type = detail::bit_word;
    static constexpr auto word_bits = detail::bits_per_word;
    std::vector<detail::atomic_bit_word> storage_;
    std::size_t size_ = 0;

    void trim() noexcept {
      if (size_ % word_bits)
        storage_.back().value.fetch_and(detail::tail_mask(size_));
    }

    void check(std::size_t pos) const {
      if (pos >= size_)
        throw std::out_of_range("atomic_dynamic_bitset position");
    }

    void check_growth(std::size_t count) const {
      if (count > max_size() - size_)
        throw std::length_error("atomic_dynamic_bitset size");
    }

  public:
    using value_type = bool;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    using reference = detail::atomic_bit_reference;
    using const_reference = bool;

    template <bool Const> class basic_iterator {
      using Owner = std::conditional_t<Const, const atomic_dynamic_bitset,
                                       atomic_dynamic_bitset>;
      Owner *owner_ = nullptr;
      std::ptrdiff_t pos_ = 0;

      friend class atomic_dynamic_bitset;
      template <bool> friend class basic_iterator;

      basic_iterator(Owner *owner, std::ptrdiff_t pos) noexcept
          : owner_(owner), pos_(pos) {}

    public:
      using iterator_category = std::random_access_iterator_tag;
      using iterator_concept = std::random_access_iterator_tag;
      using value_type = bool;
      using difference_type = std::ptrdiff_t;
      using reference =
          std::conditional_t<Const, bool, atomic_dynamic_bitset::reference>;
      using pointer = void;

      basic_iterator() noexcept = default;
      template <bool Other>
        requires(Const && !Other)
      basic_iterator(const basic_iterator<Other> &other) noexcept
          : owner_(other.owner_), pos_(other.pos_) {}

      reference operator*() const noexcept { return (*owner_)[pos_]; }
      reference operator[](difference_type n) const noexcept {
        return *(*this + n);
      }
      basic_iterator &operator++() noexcept {
        ++pos_;
        return *this;
      }
      basic_iterator operator++(int) noexcept {
        auto old = *this;
        ++*this;
        return old;
      }
      basic_iterator &operator--() noexcept {
        --pos_;
        return *this;
      }
      basic_iterator operator--(int) noexcept {
        auto old = *this;
        --*this;
        return old;
      }
      basic_iterator &operator+=(difference_type n) noexcept {
        pos_ += n;
        return *this;
      }
      basic_iterator &operator-=(difference_type n) noexcept {
        pos_ -= n;
        return *this;
      }

      friend basic_iterator operator+(basic_iterator it,
                                      difference_type n) noexcept {
        return it += n;
      }
      friend basic_iterator operator+(difference_type n,
                                      basic_iterator it) noexcept {
        return it += n;
      }
      friend basic_iterator operator-(basic_iterator it,
                                      difference_type n) noexcept {
        return it -= n;
      }

      template <bool Other>
      difference_type
      operator-(const basic_iterator<Other> &other) const noexcept {
        assert(owner_ == other.owner_);
        return pos_ - other.pos_;
      }
      template <bool Other>
      bool operator==(const basic_iterator<Other> &other) const noexcept {
        return owner_ == other.owner_ && pos_ == other.pos_;
      }
      template <bool Other>
      auto operator<=>(const basic_iterator<Other> &other) const noexcept {
        assert(owner_ == other.owner_);
        return pos_ <=> other.pos_;
      }
      friend bool iter_move(basic_iterator it) noexcept { return *it; }
    };

    using iterator = basic_iterator<false>;
    using const_iterator = basic_iterator<true>;
    using reverse_iterator = std::reverse_iterator<iterator>;
    using const_reverse_iterator = std::reverse_iterator<const_iterator>;

    atomic_dynamic_bitset() noexcept = default;
    explicit atomic_dynamic_bitset(size_type count, bool value = false) {
      resize(count, value);
    }
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    atomic_dynamic_bitset(It first, Sentinel last) {
      for (; first != last; ++first)
        push_back(static_cast<bool>(*first));
    }
    atomic_dynamic_bitset(std::initializer_list<bool> values)
        : atomic_dynamic_bitset(values.begin(), values.end()) {}

    atomic_dynamic_bitset(const atomic_dynamic_bitset &) = default;
    atomic_dynamic_bitset(atomic_dynamic_bitset &&other) noexcept
        : storage_(std::move(other.storage_)),
          size_(std::exchange(other.size_, 0)) {
      other.storage_.clear();
    }
    atomic_dynamic_bitset &operator=(const atomic_dynamic_bitset &other) {
      if (this != &other) {
        atomic_dynamic_bitset copy(other);
        swap(copy);
      }
      return *this;
    }
    atomic_dynamic_bitset &operator=(atomic_dynamic_bitset &&other) noexcept {
      if (this != &other) {
        storage_ = std::move(other.storage_);
        size_ = std::exchange(other.size_, 0);
        other.storage_.clear();
      }
      return *this;
    }

    atomic_dynamic_bitset &operator=(std::initializer_list<bool> values) {
      assign(values);
      return *this;
    }

    size_type size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }
    size_type max_size() const noexcept {
      constexpr auto bit_limit =
          static_cast<size_type>(std::numeric_limits<difference_type>::max());
      return (std::min)(storage_.max_size(), bit_limit / word_bits) * word_bits;
    }
    size_type capacity() const noexcept {
      return (std::min)(storage_.capacity(), max_size() / word_bits) *
             word_bits;
    }

    reference operator[](size_type pos) noexcept {
      assert(pos < size_);
      return {storage_[pos / word_bits].value, detail::bit_mask(pos)};
    }
    bool operator[](size_type pos) const noexcept {
      assert(pos < size_);
      return (storage_[pos / word_bits].value.load() & detail::bit_mask(pos)) !=
             0;
    }
    reference at(size_type pos) {
      check(pos);
      return (*this)[pos];
    }
    bool at(size_type pos) const {
      check(pos);
      return (*this)[pos];
    }
    reference front() noexcept { return (*this)[0]; }
    bool front() const noexcept { return (*this)[0]; }
    reference back() noexcept { return (*this)[size_ - 1]; }
    bool back() const noexcept { return (*this)[size_ - 1]; }

    iterator begin() noexcept { return {this, 0}; }
    const_iterator begin() const noexcept { return {this, 0}; }
    const_iterator cbegin() const noexcept { return begin(); }
    iterator end() noexcept {
      return {this, static_cast<difference_type>(size_)};
    }
    const_iterator end() const noexcept {
      return {this, static_cast<difference_type>(size_)};
    }
    const_iterator cend() const noexcept { return end(); }
    reverse_iterator rbegin() noexcept { return reverse_iterator(end()); }
    const_reverse_iterator rbegin() const noexcept {
      return const_reverse_iterator(end());
    }
    const_reverse_iterator crbegin() const noexcept { return rbegin(); }
    reverse_iterator rend() noexcept { return reverse_iterator(begin()); }
    const_reverse_iterator rend() const noexcept {
      return const_reverse_iterator(begin());
    }
    const_reverse_iterator crend() const noexcept { return rend(); }

    void reserve(size_type count) {
      if (count > max_size())
        throw std::length_error("atomic_dynamic_bitset reserve");
      storage_.reserve(detail::word_count(count));
    }
    void shrink_to_fit() { storage_.shrink_to_fit(); }
    void clear() noexcept {
      storage_.clear();
      size_ = 0;
    }

    void resize(size_type count, bool value = false) {
      if (count > max_size())
        throw std::length_error("atomic_dynamic_bitset resize");
      const auto old_size = size_;
      storage_.resize(detail::word_count(count));
      size_ = count;
      // Padding is kept zero, so growing with false needs no extra writes.
      if (value && count > old_size) {
        const auto first = old_size / word_bits;
        storage_[first].value.fetch_or(~detail::low_mask(old_size % word_bits));
        for (auto i = first + 1; i < storage_.size(); ++i)
          storage_[i].value.store(~word_type{0});
      }
      if (count < old_size || (value && count > old_size))
        trim();
    }

    void push_back(bool value) {
      check_growth(1);
      resize(size_ + 1, value);
    }
    void pop_back() noexcept {
      assert(!empty());
      resize(size_ - 1);
    }
    template <typename... Args>
      requires std::constructible_from<bool, Args...>
    reference emplace_back(Args &&...args) {
      push_back(bool(std::forward<Args>(args)...));
      return back();
    }

    void assign(size_type count, bool value) {
      atomic_dynamic_bitset replacement(count, value);
      swap(replacement);
    }
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    void assign(It first, Sentinel last) {
      atomic_dynamic_bitset replacement(first, last);
      swap(replacement);
    }
    void assign(std::initializer_list<bool> values) {
      assign(values.begin(), values.end());
    }

    iterator insert(const_iterator position, size_type count, bool value) {
      assert(position.owner_ == this && position.pos_ >= 0 &&
             static_cast<size_type>(position.pos_) <= size_);
      const auto pos = static_cast<size_type>(position.pos_);
      if (count == 0)
        return begin() + position.pos_;
      check_growth(count);
      const auto old_size = size_;
      resize(old_size + count);
      for (auto i = old_size; i > pos; --i)
        (*this)[i + count - 1] = static_cast<bool>((*this)[i - 1]);
      for (auto i = pos; i < pos + count; ++i)
        (*this)[i] = value;
      return begin() + position.pos_;
    }
    iterator insert(const_iterator position, bool value) {
      return insert(position, 1, value);
    }
    template <std::input_iterator It, std::sentinel_for<It> Sentinel>
    iterator insert(const_iterator position, It first, Sentinel last) {
      // Stage the range so input iterators and self-insertion remain valid.
      atomic_dynamic_bitset values(first, last);
      auto result = insert(position, values.size(), false);
      std::copy(values.cbegin(), values.cend(), result);
      return result;
    }
    iterator insert(const_iterator position,
                    std::initializer_list<bool> values) {
      return insert(position, values.begin(), values.end());
    }
    template <typename... Args>
      requires std::constructible_from<bool, Args...>
    iterator emplace(const_iterator position, Args &&...args) {
      return insert(position, bool(std::forward<Args>(args)...));
    }

    iterator erase(const_iterator first, const_iterator last) {
      assert(first.owner_ == this && last.owner_ == this && first.pos_ >= 0 &&
             first.pos_ <= last.pos_ &&
             static_cast<size_type>(last.pos_) <= size_);
      const auto pos = static_cast<size_type>(first.pos_);
      const auto count = static_cast<size_type>(last - first);
      if (count == 0)
        return begin() + first.pos_;
      for (auto i = pos; i < size_ - count; ++i)
        (*this)[i] = static_cast<bool>((*this)[i + count]);
      resize(size_ - count);
      return begin() + first.pos_;
    }
    iterator erase(const_iterator position) {
      return erase(position, position + 1);
    }

    void swap(atomic_dynamic_bitset &other) noexcept {
      storage_.swap(other.storage_);
      std::swap(size_, other.size_);
    }
    static void swap(reference left, reference right) noexcept {
      const bool value = left;
      left = right;
      right = value;
    }
    friend void swap(atomic_dynamic_bitset &left,
                     atomic_dynamic_bitset &right) noexcept {
      left.swap(right);
    }

    bool test(size_type pos) const { return at(pos); }
    // Search from start inclusively, returning size() on failure.
    size_type find_first_zero(size_type start = 0) const noexcept {
      return detail::search_bits<detail::bit_search::zero>(storage_, size(),
                                                           start);
    }
    size_type find_first_one(size_type start = 0) const noexcept {
      return detail::search_bits<detail::bit_search::one>(storage_, size(),
                                                          start);
    }
    [[nodiscard]] size_type try_acquire(size_type start = 0) noexcept {
      return detail::search_bits<detail::bit_search::acquire>(storage_, size(),
                                                              start);
    }

    bool test_and_set(size_type pos, bool value = true) {
      return at(pos).exchange(value);
    }
    bool test_and_reset(size_type pos) { return test_and_set(pos, false); }
    bool test_and_flip(size_type pos) { return at(pos).test_and_flip(); }

    atomic_dynamic_bitset &set(size_type pos, bool value = true) {
      test_and_set(pos, value);
      return *this;
    }
    atomic_dynamic_bitset &reset(size_type pos) { return set(pos, false); }
    atomic_dynamic_bitset &flip(size_type pos) {
      test_and_flip(pos);
      return *this;
    }
    atomic_dynamic_bitset &set() noexcept {
      for (size_type i = 0; i < storage_.size(); ++i)
        storage_[i].value.store(i + 1 == storage_.size()
                                    ? detail::tail_mask(size_)
                                    : ~word_type{0});
      return *this;
    }
    atomic_dynamic_bitset &reset() noexcept {
      for (auto &word : storage_)
        word.value.store(0);
      return *this;
    }
    atomic_dynamic_bitset &flip() noexcept {
      for (size_type i = 0; i < storage_.size(); ++i)
        storage_[i].value.fetch_xor(i + 1 == storage_.size()
                                        ? detail::tail_mask(size_)
                                        : ~word_type{0});
      return *this;
    }
    size_type count() const noexcept {
      size_type result = 0;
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
    bool all() const noexcept { return count() == size_; }

    friend bool operator==(const atomic_dynamic_bitset &left,
                           const atomic_dynamic_bitset &right) noexcept {
      if (&left == &right)
        return true;
      if (left.size_ != right.size_)
        return false;
      for (size_type i = 0; i < left.storage_.size(); ++i)
        if (left.storage_[i].value.load() != right.storage_[i].value.load())
          return false;
      return true;
    }
    friend auto operator<=>(const atomic_dynamic_bitset &left,
                            const atomic_dynamic_bitset &right) noexcept {
      return std::lexicographical_compare_three_way(left.begin(), left.end(),
                                                    right.begin(), right.end());
    }
  };
} // namespace maotl
