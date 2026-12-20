#pragma once
#include "MaoTL/network/detail/packet.hpp"

namespace maotl::network {
  // One writer per cursor. Independent cursors may share a manager.
  template <std::size_t BlockSize> class basic_packet_allocator {
    using manager_type = basic_block_manager<BlockSize>;
    using offset_type = typename manager_type::offset_type;
    static constexpr auto capacity = manager_type::block_size;
    std::shared_ptr<manager_type> manager_;
    typename manager_type::block_owner tail_;
    block_id previous_;
    offset_type offset_ = 0;

  public:
    basic_packet_allocator() : basic_packet_allocator(manager_type::local()) {}

    explicit basic_packet_allocator(std::shared_ptr<manager_type> manager)
        : manager_(std::move(manager)) {
      if (!manager_)
        throw std::invalid_argument(
            "basic_packet_allocator needs a block manager");
    }

    basic_packet_allocator(basic_packet_allocator &&) noexcept = default;
    basic_packet_allocator &operator=(basic_packet_allocator &&other) noexcept {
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

    [[nodiscard]] basic_packet<BlockSize> allocate(std::size_t length) {
      if (length == 0)
        return {};
      if (!manager_)
        throw std::logic_error("moved-from basic_packet_allocator");
      manager_->check_owner();
      constexpr auto pool_bytes = capacity * manager_type::blocks_per_pool;
      if ((length - 1) / pool_bytes > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("packet exceeds block id range");

      auto first = tail_ ? tail_->retain() : manager_->acquire(previous_);
      basic_packet<BlockSize> result(manager_, std::move(first), offset_,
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
        offset_ = static_cast<offset_type>(used);
      }
      return result;
    }
  };
  using packet_allocator = basic_packet_allocator<default_block_size>;
} // namespace maotl::network
