#pragma once

#include "MaoTL/network/block_manager.hpp"
#include <algorithm>
#include <iterator>
#include <type_traits>

namespace maotl::network {
  // Each crossed boundary contributes one reference to the next block.
  // The final block's outgoing link belongs to a different packet.
  class packet {
    friend class packet_allocator;
    friend class detail::stream_buffer;
    static constexpr auto capacity = block_manager::block_size;

    std::shared_ptr<block_manager> manager_;
    block_manager::block_owner first_;
    std::size_t length_ = 0;
    std::uint16_t offset_ = 0;

    packet(std::shared_ptr<block_manager> manager,
           block_manager::block_owner first, std::uint16_t offset,
           std::size_t length) noexcept
        : manager_(std::move(manager)), first_(std::move(first)),
          length_(length), offset_(offset) {}

    void release() noexcept {
      auto available = capacity - offset_;
      while (length_ > available) {
        auto next = std::move(first_->next);
        first_ = std::move(next);
        length_ -= available;
        available = capacity;
      }
      first_.reset();
      length_ = 0;
      offset_ = 0;
    }

  public:
    packet() = default;
    packet(const packet &) = delete;
    packet &operator=(const packet &) = delete;
    packet(packet &&other) noexcept
        : manager_(std::move(other.manager_)), first_(std::move(other.first_)),
          length_(std::exchange(other.length_, 0)),
          offset_(std::exchange(other.offset_, 0)) {}
    packet &operator=(packet &&other) noexcept {
      if (this != &other) {
        release();
        manager_ = std::move(other.manager_);
        first_ = std::move(other.first_);
        length_ = std::exchange(other.length_, 0);
        offset_ = std::exchange(other.offset_, 0);
      }
      return *this;
    }
    ~packet() { release(); }

    std::size_t size_bytes() const noexcept { return length_; }
    bool empty() const noexcept { return length_ == 0; }
    block_id first_block() const noexcept {
      return first_ ? first_->id : block_id{};
    }
    std::size_t offset() const noexcept { return offset_; }

    template <bool Const> class segment_iterator {
      friend class packet;
      using byte_type = std::conditional_t<Const, const std::byte, std::byte>;
      block_manager::block *block_ = nullptr;
      std::size_t remaining_ = 0;
      std::size_t offset_ = 0;

      explicit segment_iterator(const packet &source)
          : block_(source.first_.get()), remaining_(source.length_),
            offset_(source.offset_) {}

    public:
      using iterator_concept = std::forward_iterator_tag;
      using iterator_category = std::input_iterator_tag;
      using value_type = std::span<byte_type>;
      using difference_type = std::ptrdiff_t;

      segment_iterator() = default;

      value_type operator*() const noexcept {
        return {block_->data.data() + offset_,
                (std::min)(remaining_, capacity - offset_)};
      }

      segment_iterator &operator++() {
        remaining_ -= (**this).size();
        if (remaining_)
          block_ = block_->next.get();
        else
          block_ = nullptr;
        offset_ = 0;
        return *this;
      }
      segment_iterator operator++(int) {
        auto old = *this;
        ++*this;
        return old;
      }

      bool operator==(const segment_iterator &other) const noexcept {
        return block_ == other.block_ && remaining_ == other.remaining_ &&
               offset_ == other.offset_;
      }
    };

    using iterator = segment_iterator<false>;
    using const_iterator = segment_iterator<true>;

    iterator begin() { return iterator(*this); }
    iterator end() noexcept { return {}; }
    const_iterator begin() const { return const_iterator(*this); }
    const_iterator end() const noexcept { return {}; }
  };

  // One writer per cursor. Independent cursors may share a manager.
  class packet_allocator {
    static constexpr auto capacity = block_manager::block_size;
    std::shared_ptr<block_manager> manager_;
    block_manager::block_owner tail_;
    block_id previous_;
    std::uint16_t offset_ = 0;

  public:
    packet_allocator() : packet_allocator(block_manager::local()) {}

    explicit packet_allocator(std::shared_ptr<block_manager> manager)
        : manager_(std::move(manager)) {
      if (!manager_)
        throw std::invalid_argument("packet_allocator needs a block manager");
    }

    packet_allocator(packet_allocator &&) noexcept = default;
    packet_allocator &operator=(packet_allocator &&other) noexcept {
      if (this != &other) {
        tail_ = std::move(other.tail_);
        manager_ = std::move(other.manager_);
        previous_ = other.previous_;
        offset_ = other.offset_;
      }
      return *this;
    }

    // Return unused tail space to the pool once its last packet is gone.
    void reset() noexcept {
      tail_.reset();
      offset_ = 0;
    }

    [[nodiscard]] packet allocate(std::size_t length) {
      if (length == 0)
        return {};
      if (!manager_)
        throw std::logic_error("moved-from packet_allocator");
      manager_->check_owner();
      constexpr auto pool_bytes = capacity * block_manager::blocks_per_pool;
      if ((length - 1) / pool_bytes > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("packet exceeds block id range");

      auto first = tail_ ? tail_->retain() : manager_->acquire(previous_);
      packet result(manager_, std::move(first), offset_,
                    (std::min)(length, capacity - offset_));
      auto *last = result.first_.get();
      auto used = offset_ + result.length_;

      // Grow the owned prefix incrementally so a failed allocation unwinds
      // exactly the links already installed, leaving the cursor unchanged.
      while (result.length_ < length) {
        assert(!last->next);
        last->next = manager_->acquire(last->id);
        last = last->next.get();
        used = (std::min)(length - result.length_, capacity);
        result.length_ += used;
      }

      previous_ = last->id;
      if (used == capacity) {
        reset();
      } else {
        if (last != tail_.get())
          tail_ = last->retain();
        offset_ = static_cast<std::uint16_t>(used);
      }
      return result;
    }
  };
} // namespace maotl::network
