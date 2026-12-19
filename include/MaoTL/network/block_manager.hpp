#pragma once

#include "MaoTL/seq_container/atomic_bitset.hpp"
#include "MaoTL/seq_container/atomic_dynamic_bitset.hpp"
#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

namespace maotl::network {
  struct block_id {
    std::uint32_t pool = 0;
    std::uint16_t index = std::numeric_limits<std::uint16_t>::max();

    friend bool operator==(block_id, block_id) = default;
  };

  class block_handle;
  class packet;
  class packet_allocator;
  namespace detail {
    class stream_buffer;
  }

  class block_manager : public std::enable_shared_from_this<block_manager> {
  public:
    static constexpr std::size_t block_size = 4096;
    static constexpr std::size_t blocks_per_pool = 256;

    static std::shared_ptr<block_manager> create() {
      return std::shared_ptr<block_manager>(new block_manager);
    }

    static std::shared_ptr<block_manager> local() {
      thread_local auto manager = create();
      return manager;
    }

    [[nodiscard]] block_handle allocate();
    [[nodiscard]] block_handle allocate(block_id previous);

    std::size_t pool_count() const {
      check_owner();
      return pools_.size();
    }

  private:
    friend class block_handle;
    friend class packet;
    friend class packet_allocator;
    friend class detail::stream_buffer;

    struct block;
    struct pool;

    // Every owner releases exactly one intrusive reference.
    struct release_block {
      void operator()(block *item) const noexcept;
    };
    using block_owner = std::unique_ptr<block, release_block>;

    struct block {
      pool *parent;
      block_id id;
      // Owned by the stream or the packet crossing this boundary.
      block_owner next;
      std::atomic<std::uint16_t> refs{0};
      std::array<std::byte, block_size> data;

      block_owner retain() noexcept {
        // At most one packet per byte plus the stream's reference.
        static_assert(block_size + 1 <=
                      std::numeric_limits<std::uint16_t>::max());
        refs.fetch_add(1, std::memory_order_relaxed);
        return block_owner(this);
      }
    };

    struct pool {
      atomic_bitset<blocks_per_pool> occupied;
      std::array<block, blocks_per_pool> blocks;

      explicit pool(std::uint32_t number) {
        for (std::size_t i = 0; i < blocks.size(); ++i) {
          blocks[i].parent = this;
          blocks[i].id = {number, static_cast<std::uint16_t>(i)};
        }
      }
    };

    // Only the creating thread accesses the directory and its search hints.
    const std::thread::id owner_ = std::this_thread::get_id();
    block_id previous_;
    std::vector<std::unique_ptr<pool>> pools_;
    atomic_dynamic_bitset full_;

    block_manager() = default;
    block_manager(const block_manager &) = delete;
    block_manager &operator=(const block_manager &) = delete;

    void check_owner() const {
      if (std::this_thread::get_id() != owner_)
        throw std::logic_error("block_manager used outside its owning thread");
    }

    block_owner try_pool(std::size_t number, std::size_t start) {
      auto &p = *pools_[number];
      auto index = p.occupied.try_acquire(start);
      if (index == blocks_per_pool && start != 0)
        index = p.occupied.try_acquire();
      if (index == blocks_per_pool) {
        full_.set(number);
        return {};
      }
      auto &item = p.blocks[index];
      assert(item.refs.load() == 0 && !item.next);
      item.refs.store(1, std::memory_order_relaxed);
      return block_owner(&item);
    }

    block_owner search(block_id previous) {
      const auto count = pools_.size();
      if (count == 0)
        return {};

      const auto preferred = previous.pool < count ? previous.pool : 0;
      const auto start =
          previous.index < blocks_per_pool ? previous.index + 1 : 0;
      // Always probe the preferred pool, even when its hint is stale.
      if (auto owner = try_pool(preferred, start))
        return owner;

      auto scan = [&](std::size_t begin, std::size_t end) {
        for (auto i = full_.find_first_zero(begin); i < end;
             i = full_.find_first_zero(i + 1)) {
          auto owner = try_pool(i, 0);
          if (owner)
            return owner;
        }
        return block_owner{};
      };
      if (auto found = scan(preferred + 1, count))
        return found;
      return scan(0, preferred);
    }

    block_owner acquire(block_id previous) {
      if (auto owner = search(previous))
        return owner;

      const auto number = pools_.size();
      // Remote releases only clear occupied bits. Refresh stale full hints
      // before growing, retaining the same wraparound search order.
      if (number > 1) {
        full_.reset();
        if (auto owner = search(previous))
          return owner;
      }
      if (number > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("block_manager pool id overflow");
      pools_.push_back(
          std::make_unique<pool>(static_cast<std::uint32_t>(number)));
      try {
        full_.push_back(false);
      } catch (...) {
        pools_.pop_back();
        throw;
      }
      return try_pool(number, 0);
    }
  };

  inline void
  block_manager::release_block::operator()(block *item) const noexcept {
    if (item->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
      assert(!item->next);
      item->parent->occupied.reset(item->id.index);
    }
  }

  // Standalone allocations can outlive the caller's manager reference.
  class block_handle {
    friend class block_manager;

    std::shared_ptr<block_manager> manager_;
    block_manager::block_owner owner_;

    block_handle(std::shared_ptr<block_manager> manager,
                 block_manager::block_owner owner) noexcept
        : manager_(std::move(manager)), owner_(std::move(owner)) {}

  public:
    block_handle() = default;
    block_handle(block_handle &&) noexcept = default;
    block_handle &operator=(block_handle &&other) noexcept {
      if (this != &other) {
        owner_ = std::move(other.owner_);
        manager_ = std::move(other.manager_);
      }
      return *this;
    }

    void reset() noexcept {
      owner_.reset();
      manager_.reset();
    }

    explicit operator bool() const noexcept { return bool(owner_); }
    block_id id() const noexcept { return owner_ ? owner_->id : block_id{}; }

    std::span<std::byte> bytes() {
      if (!owner_)
        return {};
      return owner_->data;
    }
    std::span<const std::byte> bytes() const {
      if (!owner_)
        return {};
      return owner_->data;
    }
  };

  inline block_handle block_manager::allocate(block_id previous) {
    check_owner();
    return block_handle(shared_from_this(), acquire(previous));
  }

  inline block_handle block_manager::allocate() {
    check_owner();
    block_handle owner(shared_from_this(), acquire(previous_));
    previous_ = owner.id();
    return owner;
  }
} // namespace maotl::network
