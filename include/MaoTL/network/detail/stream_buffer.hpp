#pragma once

#include "MaoTL/network/packet.hpp"
#include <optional>

namespace maotl::network::detail {
  // A single-threaded byte stream. Links belong to the unread prefix until
  // they are transferred to a packet or detached during consumption.
  template <std::size_t BlockSize> class basic_stream_buffer {
    using manager_type = basic_block_manager<BlockSize>;
    using offset_type = typename manager_type::offset_type;
    static constexpr auto capacity = manager_type::block_size;

    std::shared_ptr<manager_type> manager_;
    typename manager_type::block_owner head_;
    typename manager_type::block *tail_ = nullptr;
    block_id previous_;
    std::size_t size_ = 0;
    std::size_t head_offset_ = 0;
    std::size_t tail_offset_ = 0;
    std::size_t prepared_ = 0;

    static void
    release_chain(typename manager_type::block_owner &head) noexcept {
      while (head) {
        auto next = std::move(head->next);
        head = std::move(next);
      }
    }

    void release_blocks() noexcept {
      release_chain(head_);
      tail_ = nullptr;
      size_ = head_offset_ = tail_offset_ = prepared_ = 0;
    }

  protected:
    void check_owner() const { manager_->check_owner(); }

    // Append a header and payload as one operation. If allocation fails, the
    // already published prefix remains intact and the new blocks are returned.
    void append(std::span<const std::byte> header,
                std::span<const std::byte> payload) {
      check_owner();
      const auto available = std::numeric_limits<std::size_t>::max() - size_;
      if (header.size() > available ||
          payload.size() > available - header.size())
        throw std::length_error("stream size overflow");
      if (prepared_ != 0)
        throw std::logic_error("stream already has prepared bytes");

      auto *old_tail = tail_;
      const auto old_offset = tail_offset_;
      const auto old_size = size_;
      const auto old_previous = previous_;
      try {
        while (!header.empty() || !payload.empty()) {
          auto destination = prepare(header.size() + payload.size());
          const auto header_bytes =
              (std::min)(header.size(), destination.size());
          if (header_bytes != 0)
            std::copy_n(header.data(), header_bytes, destination.data());
          header = header.subspan(header_bytes);

          const auto payload_bytes = destination.size() - header_bytes;
          if (payload_bytes != 0)
            std::copy_n(payload.data(), payload_bytes,
                        destination.data() + header_bytes);
          payload = payload.subspan(payload_bytes);
          commit(destination.size());
        }
      } catch (...) {
        release_chain(old_tail ? old_tail->next : head_);
        tail_ = old_tail;
        tail_offset_ = old_offset;
        size_ = old_size;
        previous_ = old_previous;
        prepared_ = 0;
        throw;
      }
    }

    template <typename Visitor> void visit(Visitor visitor) const {
      auto *block = head_.get();
      auto offset = head_offset_;
      for (auto remaining = size_; remaining != 0;) {
        const auto size = (std::min)(remaining, capacity - offset);
        if (!visitor(
                std::span<const std::byte>(block->data).subspan(offset, size)))
          break;
        remaining -= size;
        if (remaining != 0)
          block = block->next.get();
        offset = 0;
      }
    }

    // The last block can still contain unread bytes or a prepared input span.
    // Transfer only the links crossed by the packet.
    std::optional<basic_packet<BlockSize>> extract(std::size_t length) {
      manager_->check_owner();
      if (length > size_)
        return std::nullopt;
      if (length == 0)
        return basic_packet<BlockSize>{};

      auto *last = head_.get();
      auto remaining = length;
      auto offset = head_offset_;
      while (remaining > capacity - offset) {
        remaining -= capacity - offset;
        last = last->next.get();
        offset = 0;
      }
      const auto end = offset + remaining;

      auto first = std::move(head_);
      const auto start = head_offset_;
      if (end == capacity) {
        head_ = std::move(last->next);
        head_offset_ = 0;
        if (!head_) {
          tail_ = nullptr;
          tail_offset_ = 0;
        }
      } else {
        head_ = last->retain();
        head_offset_ = end;
      }
      size_ -= length;
      return basic_packet<BlockSize>(manager_, std::move(first),
                                     static_cast<offset_type>(start), length);
    }

  public:
    basic_stream_buffer() : basic_stream_buffer(manager_type::local()) {}
    explicit basic_stream_buffer(std::shared_ptr<manager_type> manager)
        : manager_(std::move(manager)) {
      if (!manager_)
        throw std::invalid_argument(
            "basic_stream_buffer needs a block manager");
      manager_->check_owner();
    }

    basic_stream_buffer(const basic_stream_buffer &) = delete;
    basic_stream_buffer &operator=(const basic_stream_buffer &) = delete;
    ~basic_stream_buffer() { release_blocks(); }

    std::size_t size_bytes() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }

    // The returned span lies in one block and remains valid until commit.
    std::span<std::byte> prepare(std::size_t limit = capacity) {
      manager_->check_owner();
      if (prepared_ != 0)
        throw std::logic_error("stream already has prepared bytes");
      if (limit == 0)
        return {};
      limit =
          (std::min)(limit, std::numeric_limits<std::size_t>::max() - size_);
      if (limit == 0)
        throw std::length_error("stream size overflow");

      if (!tail_ || tail_offset_ == capacity) {
        auto next = manager_->acquire(previous_);
        auto *last = next.get();
        if (tail_)
          tail_->next = std::move(next);
        else
          head_ = std::move(next);
        tail_ = last;
        previous_ = tail_->id;
        tail_offset_ = 0;
      }
      prepared_ = (std::min)(limit, capacity - tail_offset_);
      return std::span<std::byte>(tail_->data).subspan(tail_offset_, prepared_);
    }

    void commit(std::size_t count) {
      manager_->check_owner();
      if (count > prepared_)
        throw std::out_of_range("stream commit exceeds prepared bytes");
      size_ += count;
      tail_offset_ += count;
      prepared_ = 0;
    }

    std::span<const std::byte> front() const noexcept {
      if (empty())
        return {};
      return std::span<const std::byte>(head_->data)
          .subspan(head_offset_, (std::min)(size_, capacity - head_offset_));
    }

    // Consume a sent prefix, reclaiming complete blocks as we advance.
    void consume(std::size_t count) {
      manager_->check_owner();
      if (count > size_)
        throw std::out_of_range("stream consume exceeds available bytes");

      size_ -= count;
      while (count >= capacity - head_offset_) {
        count -= capacity - head_offset_;
        auto next = std::move(head_->next);
        head_ = std::move(next);
        head_offset_ = 0;
      }
      head_offset_ += count;
      if (!head_) {
        tail_ = nullptr;
        tail_offset_ = 0;
      }
    }

    void clear() {
      manager_->check_owner();
      if (prepared_ != 0)
        throw std::logic_error("stream has prepared bytes");
      release_blocks();
    }
  };
} // namespace maotl::network::detail
