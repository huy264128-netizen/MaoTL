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
#include <type_traits>
#include <utility>
#include <vector>

namespace maotl::network {
  struct block_id {
    std::uint32_t pool = 0;
    std::uint16_t index = std::numeric_limits<std::uint16_t>::max();

    friend bool operator==(block_id, block_id) = default;
  };

  inline constexpr std::size_t default_block_size = 4096;

  template <std::size_t BlockSize> class basic_block_handle;
  template <std::size_t BlockSize> class basic_packet;
  template <std::size_t BlockSize> class basic_packet_allocator;
  namespace detail {
    template <std::size_t BlockSize> class basic_stream_buffer;
  }

  template <std::size_t BlockSize>
  class basic_block_manager
      : public std::enable_shared_from_this<basic_block_manager<BlockSize>> {
  public:
    static constexpr std::size_t block_size = BlockSize;
    static constexpr std::size_t blocks_per_pool = 256;
    static_assert(BlockSize > 0 &&
                  BlockSize < std::numeric_limits<std::uint32_t>::max());
    static_assert(BlockSize <=
                  std::numeric_limits<std::size_t>::max() / blocks_per_pool);

    static std::shared_ptr<basic_block_manager> create() {
      return std::shared_ptr<basic_block_manager>(new basic_block_manager);
    }

    static std::shared_ptr<basic_block_manager> local() {
      thread_local auto manager = create();
      return manager;
    }

    [[nodiscard]] basic_block_handle<BlockSize> allocate();
    [[nodiscard]] basic_block_handle<BlockSize> allocate(block_id previous);

    std::size_t pool_count() const {
      check_owner();
      return pools_.size();
    }

  private:
    friend class basic_block_handle<BlockSize>;
    friend class basic_packet<BlockSize>;
    friend class basic_packet_allocator<BlockSize>;
    friend class detail::basic_stream_buffer<BlockSize>;

    using reference_count_type =
        std::conditional_t<(BlockSize <
                            std::numeric_limits<std::uint16_t>::max()),
                           std::uint16_t, std::uint32_t>;
    using offset_type =
        std::conditional_t<(BlockSize - 1 <=
                            std::numeric_limits<std::uint16_t>::max()),
                           std::uint16_t, std::uint32_t>;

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
      std::atomic<reference_count_type> refs{0};
      std::array<std::byte, block_size> data;

      block_owner retain() noexcept {
        // At most one packet per byte plus the stream's reference.
        static_assert(block_size + 1 <=
                      std::numeric_limits<reference_count_type>::max());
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

    basic_block_manager() = default;
    basic_block_manager(const basic_block_manager &) = delete;
    basic_block_manager &operator=(const basic_block_manager &) = delete;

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

  template <std::size_t BlockSize>
  inline void basic_block_manager<BlockSize>::release_block::operator()(
      block *item) const noexcept {
    if (item->refs.fetch_sub(1, std::memory_order_acq_rel) == 1) {
      assert(!item->next);
      item->parent->occupied.reset(item->id.index);
    }
  }

  // Standalone allocations can outlive the caller's manager reference.
  template <std::size_t BlockSize> class basic_block_handle {
    friend class basic_block_manager<BlockSize>;
    using manager_type = basic_block_manager<BlockSize>;

    std::shared_ptr<manager_type> manager_;
    typename manager_type::block_owner owner_;

    basic_block_handle(std::shared_ptr<manager_type> manager,
                       typename manager_type::block_owner owner) noexcept
        : manager_(std::move(manager)), owner_(std::move(owner)) {}

  public:
    basic_block_handle() = default;
    basic_block_handle(basic_block_handle &&) noexcept = default;
    basic_block_handle &operator=(basic_block_handle &&other) noexcept {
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

  template <std::size_t BlockSize>
  inline basic_block_handle<BlockSize>
  basic_block_manager<BlockSize>::allocate(block_id previous) {
    check_owner();
    return basic_block_handle<BlockSize>(this->shared_from_this(),
                                         acquire(previous));
  }

  template <std::size_t BlockSize>
  inline basic_block_handle<BlockSize>
  basic_block_manager<BlockSize>::allocate() {
    check_owner();
    basic_block_handle<BlockSize> owner(this->shared_from_this(),
                                        acquire(previous_));
    previous_ = owner.id();
    return owner;
  }
  using block_manager = basic_block_manager<default_block_size>;
  using block_handle = basic_block_handle<default_block_size>;
} // namespace maotl::network
