#include "MaoTL/seq_container/list.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <immintrin.h>
#include <iomanip>
#include <iostream>
#include <random>
#include <vector>

namespace {

  using Clock = std::chrono::steady_clock;

  inline void do_not_optimize(std::size_t x) {
    asm volatile("" : "+r"(x) : : "memory");
  }

  // ============================================================================
  // Baseline 1: AVX2 2-Level SIMD Counted B+ Tree (uint32_t weights, O(1)
  // update)
  // - Internal node stores raw uint32_t weights + block sums (every 8 weights)
  // - Point update is 2 instructions: weight[slot]++, block_sum[slot >> 3]++
  // - Routing uses AVX2 8-lane in-register prefix sum + movemask + countr_zero
  // ============================================================================
  template <typename T, std::size_t Fanout> class SimdBPlusSeq {
    static_assert(Fanout % 8 == 0 && Fanout >= 16 && Fanout <= 512);
    static constexpr std::size_t kBlocks = Fanout / 8;
    static constexpr std::uint32_t kNull =
        std::numeric_limits<std::uint32_t>::max();
    static constexpr std::uint32_t kMergeThreshold =
        static_cast<std::uint32_t>(Fanout * 3 / 10);

    struct Leaf {
      std::uint32_t prev = kNull;
      std::uint32_t next = kNull;
      std::uint32_t size = 0;
      std::array<T, Fanout> elem{};
    };

    struct alignas(32) Internal {
      std::uint32_t size = 0;
      alignas(32) std::array<std::uint32_t, Fanout> weight{};
      alignas(32) std::array<std::uint32_t, kBlocks> block_sum{};
      std::array<std::uint32_t, Fanout> child{};
    };

    maotl::object_pool<Internal, std::uint32_t> ipool;
    maotl::object_pool<Leaf, std::uint32_t> lpool;
    std::size_t height = 0;
    std::uint32_t root = 0;
    std::uint32_t first_leaf = 0;
    std::uint32_t last_leaf = 0;

    static inline __m256i avx2_prefix_sum_u32(__m256i v) noexcept {
      v = _mm256_add_epi32(v, _mm256_slli_si256(v, 4));
      v = _mm256_add_epi32(v, _mm256_slli_si256(v, 8));
      __m128i lo_sum = _mm_shuffle_epi32(_mm256_castsi256_si128(v), 0xFF);
      return _mm256_add_epi32(v, _mm256_set_m128i(lo_sum, _mm_setzero_si128()));
    }

    // Returns {slot, prefix_sum_before_slot}
    // UpperBound == true  -> first slot where prefix_incl > pos  (for [] /
    // erase) UpperBound == false -> first slot where prefix_incl >= pos (for
    // insert)
    template <bool UpperBound>
    static inline std::pair<std::size_t, std::uint32_t>
    find_slot_avx2(const Internal &n, std::uint32_t pos) noexcept {
      std::uint32_t acc = 0;
      std::size_t b = 0;
      const std::size_t num_blocks = (n.size + 7) >> 3;

      // 1. Coarse scan over 8-element block sums
      while (b + 1 < num_blocks) {
        std::uint32_t next_acc = acc + n.block_sum[b];
        if constexpr (UpperBound) {
          if (next_acc > pos)
            break;
        } else {
          if (next_acc >= pos)
            break;
        }
        acc = next_acc;
        ++b;
      }

      // 2. Fine AVX2 8-lane prefix sum inside block b
      const __m256i w = _mm256_load_si256(
          reinterpret_cast<const __m256i *>(n.weight.data() + (b << 3)));
      const __m256i p = avx2_prefix_sum_u32(w);
      const std::uint32_t rem = pos - acc;
      __m256i cmp;
      if constexpr (UpperBound) {
        // p > rem
        cmp = _mm256_cmpgt_epi32(p, _mm256_set1_epi32(static_cast<int>(rem)));
      } else {
        // p >= rem  <=>  p > rem - 1 (handle rem == 0 safely)
        if (rem == 0) {
          return {b << 3, acc};
        }
        cmp =
            _mm256_cmpgt_epi32(p, _mm256_set1_epi32(static_cast<int>(rem - 1)));
      }
      const unsigned mask =
          static_cast<unsigned>(_mm256_movemask_ps(_mm256_castsi256_ps(cmp)));
      const std::size_t lane =
          mask ? static_cast<std::size_t>(std::countr_zero(mask)) : 7;
      const std::size_t slot =
          std::min<std::size_t>((b << 3) + lane, n.size - 1);

      // Extract prefix sum strictly before `lane`
      std::uint32_t lane_prefix = 0;
      if (lane > 0) {
        alignas(32) std::uint32_t tmp[8];
        _mm256_store_si256(reinterpret_cast<__m256i *>(tmp), p);
        lane_prefix = tmp[lane - 1];
      }
      return {slot, acc + lane_prefix};
    }

    static void rebuild_block_sums(Internal &n) noexcept {
      std::memset(n.block_sum.data(), 0, sizeof(n.block_sum));
      const std::size_t nb = (n.size + 7) >> 3;
      for (std::size_t b = 0; b < nb; ++b) {
        std::uint32_t s = 0;
        const std::size_t base = b << 3;
        for (std::size_t k = 0; k < 8; ++k)
          s += n.weight[base + k];
        n.block_sum[b] = s;
      }
    }

    std::uint32_t internal_weight(std::uint32_t id) const noexcept {
      const auto &n = ipool[id];
      const std::size_t nb = (n.size + 7) >> 3;
      std::uint32_t s = 0;
      for (std::size_t b = 0; b < nb; ++b)
        s += n.block_sum[b];
      return s;
    }

    std::uint32_t split_internal(std::uint32_t idx) {
      std::uint32_t nid = ipool.allocate(Internal{});
      constexpr std::uint32_t old_sz = Fanout / 2;
      constexpr std::uint32_t new_sz = Fanout - old_sz;
      auto &l = ipool[idx];
      auto &r = ipool[nid];
      std::memcpy(r.weight.data(), l.weight.data() + old_sz,
                  new_sz * sizeof(std::uint32_t));
      std::memset(l.weight.data() + old_sz, 0, new_sz * sizeof(std::uint32_t));
      std::memcpy(r.child.data(), l.child.data() + old_sz,
                  new_sz * sizeof(std::uint32_t));
      l.size = old_sz;
      r.size = new_sz;
      rebuild_block_sums(l);
      rebuild_block_sums(r);
      return nid;
    }

    void insert_nonfull(std::uint32_t nid, std::size_t slot, std::uint32_t lw,
                        std::uint32_t nc, std::uint32_t rw) {
      auto &n = ipool[nid];
      const std::size_t move_n = n.size - (slot + 1);
      if (move_n > 0) {
        std::memmove(n.child.data() + slot + 2, n.child.data() + slot + 1,
                     move_n * sizeof(std::uint32_t));
        std::memmove(n.weight.data() + slot + 2, n.weight.data() + slot + 1,
                     move_n * sizeof(std::uint32_t));
      }
      n.weight[slot] = lw;
      n.weight[slot + 1] = rw;
      n.child[slot + 1] = nc;
      n.size++;
      rebuild_block_sums(n);
    }

    std::uint32_t handle_split(std::uint32_t nid, std::size_t slot,
                               std::uint32_t lw, std::uint32_t nc,
                               std::uint32_t rw) {
      if (ipool[nid].size == Fanout) {
        constexpr std::size_t old_sz = Fanout / 2;
        std::uint32_t rn = split_internal(nid);
        if (slot < old_sz)
          insert_nonfull(nid, slot, lw, nc, rw);
        else
          insert_nonfull(rn, slot - old_sz, lw, nc, rw);
        return rn;
      }
      insert_nonfull(nid, slot, lw, nc, rw);
      return kNull;
    }

    std::uint32_t insert_rec(T val, std::uint32_t pos, std::uint32_t nid,
                             std::size_t h) {
      if (h > 0) {
        auto [slot, psum] = find_slot_avx2<false>(ipool[nid], pos);
        std::uint32_t cid = ipool[nid].child[slot];
        std::uint32_t nn = insert_rec(val, pos - psum, cid, h - 1);
        if (nn != kNull) {
          std::uint32_t lw = (h == 1) ? lpool[cid].size : internal_weight(cid);
          std::uint32_t rw = (h == 1) ? lpool[nn].size : internal_weight(nn);
          return handle_split(nid, slot, lw, nn, rw);
        }
        ipool[nid].weight[slot]++;
        ipool[nid].block_sum[slot >> 3]++;
        return kNull;
      } else {
        if (lpool[nid].size == Fanout) {
          std::uint32_t nl = lpool.allocate(Leaf{});
          auto &l = lpool[nid];
          auto &r = lpool[nl];
          std::uint32_t old_next = l.next;
          r.prev = nid;
          r.next = old_next;
          l.next = nl;
          if (old_next != kNull)
            lpool[old_next].prev = nl;
          else
            last_leaf = nl;
          constexpr std::uint32_t old_sz = Fanout / 2;
          constexpr std::uint32_t new_sz = Fanout - old_sz;
          std::memcpy(r.elem.data(), l.elem.data() + old_sz,
                      new_sz * sizeof(T));
          l.size = old_sz;
          r.size = new_sz;
          if (pos <= old_sz) {
            std::memmove(l.elem.data() + pos + 1, l.elem.data() + pos,
                         (l.size - pos) * sizeof(T));
            l.elem[pos] = val;
            l.size++;
          } else {
            std::uint32_t lp = pos - old_sz;
            std::memmove(r.elem.data() + lp + 1, r.elem.data() + lp,
                         (r.size - lp) * sizeof(T));
            r.elem[lp] = val;
            r.size++;
          }
          return nl;
        }
        auto &l = lpool[nid];
        std::memmove(l.elem.data() + pos + 1, l.elem.data() + pos,
                     (l.size - pos) * sizeof(T));
        l.elem[pos] = val;
        l.size++;
        return kNull;
      }
    }

    void remove_child(std::uint32_t nid, std::size_t left_slot,
                      std::uint32_t new_lw) {
      auto &n = ipool[nid];
      n.weight[left_slot] = new_lw;
      const std::size_t move_n = n.size - (left_slot + 2);
      if (move_n > 0) {
        std::memmove(n.child.data() + left_slot + 1,
                     n.child.data() + left_slot + 2,
                     move_n * sizeof(std::uint32_t));
        std::memmove(n.weight.data() + left_slot + 1,
                     n.weight.data() + left_slot + 2,
                     move_n * sizeof(std::uint32_t));
      }
      n.size--;
      n.weight[n.size] = 0;
      rebuild_block_sums(n);
    }

    void update_two(std::uint32_t nid, std::size_t left_slot, std::uint32_t lw,
                    std::uint32_t rw) {
      auto &n = ipool[nid];
      n.block_sum[left_slot >> 3] += lw - n.weight[left_slot];
      n.weight[left_slot] = lw;
      n.block_sum[(left_slot + 1) >> 3] += rw - n.weight[left_slot + 1];
      n.weight[left_slot + 1] = rw;
    }

    template <bool IsLeaf> bool rebalance(std::uint32_t nid, std::size_t slot) {
      auto &p = ipool[nid];
      const std::uint32_t cid = p.child[slot];
      auto csize = [&](std::uint32_t id) {
        if constexpr (IsLeaf)
          return lpool[id].size;
        else
          return ipool[id].size;
      };
      auto cweight = [&](std::uint32_t id) {
        if constexpr (IsLeaf)
          return lpool[id].size;
        else
          return internal_weight(id);
      };

      const std::uint32_t cur_sz = csize(cid);
      if (slot > 0) {
        std::uint32_t lid = p.child[slot - 1];
        if (csize(lid) + cur_sz <= Fanout) {
          if constexpr (IsLeaf) {
            auto &l = lpool[lid], &r = lpool[cid];
            std::memcpy(l.elem.data() + l.size, r.elem.data(),
                        r.size * sizeof(T));
            l.size += r.size;
            l.next = r.next;
            if (r.next != kNull)
              lpool[r.next].prev = lid;
            else
              last_leaf = lid;
            lpool.deallocate(cid);
          } else {
            auto &l = ipool[lid], &r = ipool[cid];
            std::memcpy(l.weight.data() + l.size, r.weight.data(),
                        r.size * sizeof(std::uint32_t));
            std::memcpy(l.child.data() + l.size, r.child.data(),
                        r.size * sizeof(std::uint32_t));
            l.size += r.size;
            rebuild_block_sums(l);
            ipool.deallocate(cid);
          }
          remove_child(nid, slot - 1, cweight(lid));
          return ipool[nid].size <= kMergeThreshold;
        }
      }
      if (slot + 1 < p.size) {
        std::uint32_t rid = p.child[slot + 1];
        if (cur_sz + csize(rid) <= Fanout) {
          if constexpr (IsLeaf) {
            auto &l = lpool[cid], &r = lpool[rid];
            std::memcpy(l.elem.data() + l.size, r.elem.data(),
                        r.size * sizeof(T));
            l.size += r.size;
            l.next = r.next;
            if (r.next != kNull)
              lpool[r.next].prev = cid;
            else
              last_leaf = cid;
            lpool.deallocate(rid);
          } else {
            auto &l = ipool[cid], &r = ipool[rid];
            std::memcpy(l.weight.data() + l.size, r.weight.data(),
                        r.size * sizeof(std::uint32_t));
            std::memcpy(l.child.data() + l.size, r.child.data(),
                        r.size * sizeof(std::uint32_t));
            l.size += r.size;
            rebuild_block_sums(l);
            ipool.deallocate(rid);
          }
          remove_child(nid, slot, cweight(cid));
          return ipool[nid].size <= kMergeThreshold;
        }
      }
      if (slot > 0) {
        std::uint32_t lid = p.child[slot - 1];
        const std::uint32_t k = (csize(lid) - cur_sz) / 2;
        if constexpr (IsLeaf) {
          auto &l = lpool[lid], &r = lpool[cid];
          std::memmove(r.elem.data() + k, r.elem.data(), r.size * sizeof(T));
          std::memcpy(r.elem.data(), l.elem.data() + (l.size - k),
                      k * sizeof(T));
          l.size -= k;
          r.size += k;
        } else {
          auto &l = ipool[lid], &r = ipool[cid];
          std::memmove(r.weight.data() + k, r.weight.data(),
                       r.size * sizeof(std::uint32_t));
          std::memmove(r.child.data() + k, r.child.data(),
                       r.size * sizeof(std::uint32_t));
          std::memcpy(r.weight.data(), l.weight.data() + (l.size - k),
                      k * sizeof(std::uint32_t));
          std::memcpy(r.child.data(), l.child.data() + (l.size - k),
                      k * sizeof(std::uint32_t));
          std::memset(l.weight.data() + (l.size - k), 0,
                      k * sizeof(std::uint32_t));
          l.size -= k;
          r.size += k;
          rebuild_block_sums(l);
          rebuild_block_sums(r);
        }
        update_two(nid, slot - 1, cweight(lid), cweight(cid));
      } else {
        std::uint32_t rid = p.child[slot + 1];
        const std::uint32_t k = (csize(rid) - cur_sz) / 2;
        if constexpr (IsLeaf) {
          auto &l = lpool[cid], &r = lpool[rid];
          std::memcpy(l.elem.data() + l.size, r.elem.data(), k * sizeof(T));
          std::memmove(r.elem.data(), r.elem.data() + k,
                       (r.size - k) * sizeof(T));
          l.size += k;
          r.size -= k;
        } else {
          auto &l = ipool[cid], &r = ipool[rid];
          std::memcpy(l.weight.data() + l.size, r.weight.data(),
                      k * sizeof(std::uint32_t));
          std::memcpy(l.child.data() + l.size, r.child.data(),
                      k * sizeof(std::uint32_t));
          std::memmove(r.weight.data(), r.weight.data() + k,
                       (r.size - k) * sizeof(std::uint32_t));
          std::memmove(r.child.data(), r.child.data() + k,
                       (r.size - k) * sizeof(std::uint32_t));
          std::memset(r.weight.data() + (r.size - k), 0,
                      k * sizeof(std::uint32_t));
          l.size += k;
          r.size -= k;
          rebuild_block_sums(l);
          rebuild_block_sums(r);
        }
        update_two(nid, slot, cweight(cid), cweight(rid));
      }
      return false;
    }

    bool erase_rec(std::uint32_t pos, std::uint32_t nid, std::size_t h) {
      if (h > 0) {
        auto [slot, psum] = find_slot_avx2<true>(ipool[nid], pos);
        std::uint32_t cid = ipool[nid].child[slot];
        if (erase_rec(pos - psum, cid, h - 1)) {
          return h == 1 ? rebalance<true>(nid, slot)
                        : rebalance<false>(nid, slot);
        }
        ipool[nid].weight[slot]--;
        ipool[nid].block_sum[slot >> 3]--;
        return false;
      } else {
        auto &l = lpool[nid];
        std::memmove(l.elem.data() + pos, l.elem.data() + pos + 1,
                     (l.size - pos - 1) * sizeof(T));
        l.size--;
        return l.size <= kMergeThreshold;
      }
    }

  public:
    SimdBPlusSeq() {
      root = lpool.allocate(Leaf{});
      first_leaf = root;
      last_leaf = root;
    }

    std::size_t tree_height() const noexcept { return height; }

    void insert(T val, std::uint32_t pos) {
      std::uint32_t nn = insert_rec(val, pos, root, height);
      if (nn != kNull) {
        std::uint32_t lw =
            (height == 0) ? lpool[root].size : internal_weight(root);
        std::uint32_t rw = (height == 0) ? lpool[nn].size : internal_weight(nn);
        std::uint32_t nr = ipool.allocate(Internal{});
        auto &rn = ipool[nr];
        rn.size = 2;
        rn.child[0] = root;
        rn.child[1] = nn;
        rn.weight[0] = lw;
        rn.weight[1] = rw;
        rn.block_sum[0] = lw + rw;
        root = nr;
        height++;
      }
    }

    void erase(std::uint32_t pos) {
      erase_rec(pos, root, height);
      while (height > 0 && ipool[root].size == 1) {
        std::uint32_t old_root = root;
        root = ipool[old_root].child[0];
        ipool.deallocate(old_root);
        height--;
      }
    }

    T operator[](std::uint32_t pos) const noexcept {
      std::uint32_t nid = root;
      for (std::size_t h = height; h > 0; --h) {
        auto [slot, psum] = find_slot_avx2<true>(ipool[nid], pos);
        pos -= psum;
        nid = ipool[nid].child[slot];
      }
      return lpool[nid].elem[pos];
    }

    std::size_t sum_all() const noexcept {
      std::size_t s = 0;
      for (std::uint32_t id = first_leaf; id != kNull; id = lpool[id].next) {
        const auto &l = lpool[id];
        for (std::uint32_t i = 0; i < l.size; ++i)
          s += l.elem[i];
      }
      return s;
    }
  };

  // ============================================================================
  // Baseline 2: 2-Level Tiered Vector (O(1) random read, O(sqrt(N))
  // insert/erase)
  // ============================================================================
  template <typename T, std::size_t B> class TieredVector {
    static_assert(std::has_single_bit(B));
    static constexpr std::size_t kMask = B - 1;
    static constexpr std::size_t kShift = std::countr_zero(B);

    struct Block {
      std::size_t head = 0;
      std::size_t sz = 0;
      std::array<T, B> data{};

      T &at(std::size_t i) noexcept { return data[(head + i) & kMask]; }
      const T &at(std::size_t i) const noexcept {
        return data[(head + i) & kMask];
      }

      void push_front(T v) noexcept {
        head = (head - 1) & kMask;
        data[head] = v;
        ++sz;
      }
      void push_back(T v) noexcept {
        data[(head + sz) & kMask] = v;
        ++sz;
      }
      T pop_front() noexcept {
        T v = data[head];
        head = (head + 1) & kMask;
        --sz;
        return v;
      }
      T pop_back() noexcept {
        --sz;
        return data[(head + sz) & kMask];
      }
      void insert_local(std::size_t pos, T v) noexcept {
        if (pos < sz - pos) {
          head = (head - 1) & kMask;
          for (std::size_t i = 0; i < pos; ++i)
            data[(head + i) & kMask] = data[(head + i + 1) & kMask];
          data[(head + pos) & kMask] = v;
        } else {
          for (std::size_t i = sz; i > pos; --i)
            data[(head + i) & kMask] = data[(head + i - 1) & kMask];
          data[(head + pos) & kMask] = v;
        }
        ++sz;
      }
      void erase_local(std::size_t pos) noexcept {
        if (pos < sz - 1 - pos) {
          for (std::size_t i = pos; i > 0; --i)
            data[(head + i) & kMask] = data[(head + i - 1) & kMask];
          head = (head + 1) & kMask;
        } else {
          for (std::size_t i = pos; i + 1 < sz; ++i)
            data[(head + i) & kMask] = data[(head + i + 1) & kMask];
        }
        --sz;
      }
    };

    std::vector<Block> blocks;
    std::size_t total = 0;

  public:
    TieredVector() { blocks.emplace_back(); }

    std::size_t size() const noexcept { return total; }

    T operator[](std::size_t pos) const noexcept {
      return blocks[pos >> kShift].at(pos & kMask);
    }

    void insert(T v, std::size_t pos) {
      if (blocks.back().sz == B)
        blocks.emplace_back();
      const std::size_t bi = pos >> kShift;
      const std::size_t off = pos & kMask;
      if (bi + 1 == blocks.size()) {
        blocks[bi].insert_local(off, v);
      } else {
        T carry = blocks[bi].pop_back();
        blocks[bi].insert_local(off, v);
        for (std::size_t i = bi + 1; i + 1 < blocks.size(); ++i) {
          T next_carry = blocks[i].pop_back();
          blocks[i].push_front(carry);
          carry = next_carry;
        }
        blocks.back().push_front(carry);
      }
      ++total;
    }

    void erase(std::size_t pos) {
      const std::size_t bi = pos >> kShift;
      const std::size_t off = pos & kMask;
      blocks[bi].erase_local(off);
      for (std::size_t i = bi; i + 1 < blocks.size(); ++i) {
        T carry = blocks[i + 1].pop_front();
        blocks[i].push_back(carry);
      }
      if (blocks.size() > 1 && blocks.back().sz == 0)
        blocks.pop_back();
      --total;
    }

    std::size_t sum_all() const noexcept {
      std::size_t s = 0;
      for (const auto &b : blocks) {
        for (std::size_t i = 0; i < b.sz; ++i)
          s += b.at(i);
      }
      return s;
    }
  };

  void verify_baselines() {
    constexpr std::size_t N = 2000;
    std::mt19937 rng(98765);
    std::vector<std::uint32_t> ref;
    maotl::list<std::uint32_t, 32, std::uint32_t> flex;
    SimdBPlusSeq<std::uint32_t, 32> simd;
    TieredVector<std::uint32_t, 32> tv;

    for (std::uint32_t i = 0; i < N; ++i) {
      std::uint32_t pos = rng() % (ref.size() + 1);
      ref.insert(ref.begin() + pos, i);
      flex.insert(i, pos);
      simd.insert(i, pos);
      tv.insert(i, pos);
    }
    for (std::uint32_t i = 0; i < N / 2; ++i) {
      std::uint32_t pos = rng() % ref.size();
      ref.erase(ref.begin() + pos);
      flex.erase(pos);
      simd.erase(pos);
      tv.erase(pos);
    }
    for (std::uint32_t i = 0; i < ref.size(); ++i) {
      assert(flex[i] == ref[i]);
      assert(simd[i] == ref[i]);
      assert(tv[i] == ref[i]);
    }
    std::size_t ref_sum = 0;
    for (auto x : ref)
      ref_sum += x;
    assert(simd.sum_all() == ref_sum);
    assert(tv.sum_all() == ref_sum);
  }

  template <typename Seq>
  void bench_runner(const char *name, const std::vector<std::uint32_t> &ins_pos,
                    const std::vector<std::uint32_t> &read_pos,
                    const std::vector<std::uint32_t> &mix_pos,
                    const std::vector<std::uint32_t> &local_pos) {
    const std::size_t N = ins_pos.size();
    const std::size_t R = read_pos.size();
    const std::size_t M = mix_pos.size();
    const std::size_t L = local_pos.size();

    Seq seq;
    auto t0 = Clock::now();
    for (std::size_t i = 0; i < N; ++i)
      seq.insert(static_cast<std::uint32_t>(i), ins_pos[i]);
    double ins_ns =
        std::chrono::duration<double, std::nano>(Clock::now() - t0).count() / N;

    std::size_t s = 0;
    t0 = Clock::now();
    for (std::size_t i = 0; i < R; ++i)
      s += seq[read_pos[i]];
    double rd_ns =
        std::chrono::duration<double, std::nano>(Clock::now() - t0).count() / R;
    do_not_optimize(s);

    t0 = Clock::now();
    for (std::size_t i = 0; i < M; ++i) {
      seq.erase(mix_pos[i]);
      seq.insert(static_cast<std::uint32_t>(i), mix_pos[i]);
    }
    double mix_ns =
        std::chrono::duration<double, std::nano>(Clock::now() - t0).count() /
        (2 * M);

    // Localized edit workload (cursor-hot edits around a few hot spots)
    t0 = Clock::now();
    for (std::size_t i = 0; i < L; ++i) {
      seq.erase(local_pos[i]);
      seq.insert(static_cast<std::uint32_t>(i), local_pos[i]);
    }
    double loc_ns =
        std::chrono::duration<double, std::nano>(Clock::now() - t0).count() /
        (2 * L);

    t0 = Clock::now();
    if constexpr (requires { seq.sum_all(); }) {
      s = seq.sum_all();
    } else {
      s = 0;
      seq.for_each_chunk([&](std::span<const std::uint32_t> chunk) {
        std::size_t local = 0;
        for (std::uint32_t v : chunk)
          local += v;
        s += local;
      });
    }
    double iter_ns =
        std::chrono::duration<double, std::nano>(Clock::now() - t0).count() / N;
    do_not_optimize(s);

    std::cout << std::left << std::setw(28) << name << " | " << std::right
              << std::fixed << std::setprecision(1) << std::setw(7) << ins_ns
              << " | " << std::setw(5) << rd_ns << " | " << std::setw(7)
              << mix_ns << " | " << std::setw(7) << loc_ns << " | "
              << std::setprecision(2) << std::setw(4) << iter_ns << "\n";
  }

  void run_scale(std::size_t N, std::size_t R, std::size_t M, std::size_t L,
                 bool run_tv_1024) {
    std::mt19937_64 rng(20261129 + N);
    std::vector<std::uint32_t> ins_pos(N), read_pos(R), mix_pos(M),
        local_pos(L);
    for (std::size_t i = 0; i < N; ++i)
      ins_pos[i] = static_cast<std::uint32_t>(rng() % (i + 1));
    for (std::size_t i = 0; i < R; ++i)
      read_pos[i] = static_cast<std::uint32_t>(rng() % N);
    for (std::size_t i = 0; i < M; ++i)
      mix_pos[i] = static_cast<std::uint32_t>(rng() % N);
    // Localized edits around 4 cursors (+/- 32)
    std::array<std::uint32_t, 4> cursors = {
        static_cast<std::uint32_t>(N / 5),
        static_cast<std::uint32_t>(2 * N / 5),
        static_cast<std::uint32_t>(3 * N / 5),
        static_cast<std::uint32_t>(4 * N / 5)};
    for (std::size_t i = 0; i < L; ++i) {
      std::uint32_t base = cursors[i & 3];
      local_pos[i] = base + static_cast<std::uint32_t>(rng() % 64);
    }

    std::cout << "\n=== N = " << N << " (T=uint32_t, R=" << R << ", Mix=" << M
              << ", Local=" << L << ") [ns/op] ===\n";
    std::cout << "Container                    | RandIns | Rd ns | RandMix | "
                 "LocalEd | Itns\n";
    std::cout << "-----------------------------+---------+-------+---------+---"
                 "------+-----\n";

    bench_runner<maotl::list<std::uint32_t, 128, std::uint32_t, 128>>(
        "list<128, u32>", ins_pos, read_pos, mix_pos, local_pos);
    bench_runner<maotl::list<std::uint32_t, 256, std::uint32_t, 256>>(
        "list<256, u32>", ins_pos, read_pos, mix_pos, local_pos);
    bench_runner<maotl::list<std::uint32_t, 512, std::uint32_t, 512>>(
        "list<512, u32>", ins_pos, read_pos, mix_pos, local_pos);
    bench_runner<SimdBPlusSeq<std::uint32_t, 128>>(
        "SimdBPlus<128, AVX2>", ins_pos, read_pos, mix_pos, local_pos);
    bench_runner<SimdBPlusSeq<std::uint32_t, 256>>(
        "SimdBPlus<256, AVX2>", ins_pos, read_pos, mix_pos, local_pos);
    bench_runner<SimdBPlusSeq<std::uint32_t, 512>>(
        "SimdBPlus<512, AVX2>", ins_pos, read_pos, mix_pos, local_pos);
    if (run_tv_1024) {
      bench_runner<TieredVector<std::uint32_t, 1024>>(
          "TieredVector<B=1024>", ins_pos, read_pos, mix_pos, local_pos);
    } else {
      bench_runner<TieredVector<std::uint32_t, 4096>>(
          "TieredVector<B=4096>", ins_pos, read_pos, mix_pos, local_pos);
    }
  }

} // namespace

int main() {
  verify_baselines();
  run_scale(500'000, 300'000, 50'000, 50'000, true);
  run_scale(10'000'000, 500'000, 100'000, 100'000, false);
  return 0;
}
