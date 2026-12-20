#pragma once

#include "MaoTL/network/block_manager.hpp"
#include <algorithm>
#include <iterator>
#include <type_traits>

namespace maotl::network {
  // Each crossed boundary contributes one reference to the next block.
  // The final block's outgoing link belongs to a different packet.
  template <std::size_t BlockSize> class basic_packet {
    friend class basic_packet_allocator<BlockSize>;
    friend class detail::basic_stream_buffer<BlockSize>;
    using manager_type = basic_block_manager<BlockSize>;
    using offset_type = typename manager_type::offset_type;
    static constexpr auto capacity = manager_type::block_size;

    std::shared_ptr<manager_type> manager_;
    typename manager_type::block_owner first_;
    std::size_t length_ = 0;
    offset_type offset_ = 0;

    basic_packet(std::shared_ptr<manager_type> manager,
                 typename manager_type::block_owner first, offset_type offset,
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
    basic_packet() = default;
    basic_packet(const basic_packet &) = delete;
    basic_packet &operator=(const basic_packet &) = delete;
    basic_packet(basic_packet &&other) noexcept
        : manager_(std::move(other.manager_)), first_(std::move(other.first_)),
          length_(std::exchange(other.length_, 0)),
          offset_(std::exchange(other.offset_, 0)) {}
    basic_packet &operator=(basic_packet &&other) noexcept {
      if (this != &other) {
        release();
        manager_ = std::move(other.manager_);
        first_ = std::move(other.first_);
        length_ = std::exchange(other.length_, 0);
        offset_ = std::exchange(other.offset_, 0);
      }
      return *this;
    }
    ~basic_packet() { release(); }

    std::size_t size_bytes() const noexcept { return length_; }
    bool empty() const noexcept { return length_ == 0; }
    block_id first_block() const noexcept {
      return first_ ? first_->id : block_id{};
    }
    std::size_t offset() const noexcept { return offset_; }

    template <bool Const> class segment_iterator {
      friend class basic_packet;
      using byte_type = std::conditional_t<Const, const std::byte, std::byte>;
      typename manager_type::block *block_ = nullptr;
      std::size_t remaining_ = 0;
      std::size_t offset_ = 0;

      explicit segment_iterator(const basic_packet &source)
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

  using packet = basic_packet<default_block_size>;
} // namespace maotl::network
