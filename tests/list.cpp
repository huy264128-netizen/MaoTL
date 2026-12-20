#include "test_suites.hpp"

#include "MaoTL/seq_container/list.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace {
  void test_list_defaults() {
    using U32 = std::uint32_t;
    using Seq = maotl::list<U32>;
    static_assert(std::same_as<Seq, maotl::list<U32, 256, U32, 64>>);
    using Large = std::array<U32, 8>;
    static_assert(
        std::same_as<maotl::list<Large>, maotl::list<Large, 128, U32, 64>>);
    static_assert(std::same_as<maotl::list<std::string>,
                               maotl::list<std::string, 128, U32, 64>>);
    static_assert(std::same_as<maotl::index_list, maotl::list<std::size_t>>);
    static_assert(std::same_as<maotl::index_list::index_type, U32>);
    static_assert(
        std::same_as<maotl::list<int, 4>, maotl::list<int, 4, U32, 4>>);

    Seq seq;
    std::vector<U32> ref(256 * 64);
    for (U32 i = 0; i < ref.size(); ++i)
      ref[i] = i;
    seq.bulk_load(ref);
    assert(seq.tree_height() == 1);
    seq.insert(42, 256);
    ref.insert(ref.begin() + 256, 42);
    assert(seq.tree_height() == 2);
    assert(std::ranges::equal(seq, ref));
    seq.erase(128, seq.size());
    assert(seq.tree_height() == 0);
    ref.resize(128);
    assert(seq.read_range(0, seq.size()) == ref);

    maotl::list<U32, 256, std::uint64_t> wide;
    wide.bulk_load(ref);
    assert(std::ranges::equal(wide, ref));
    std::cout << "[PASS] list default fanout and 64-bit index opt-in\n";
  }

  template <size_t Fanout>
  void test_list_with_fanout(size_t count, const char *label) {
    maotl::list<size_t, Fanout> seq;
    std::vector<size_t> ref;

    assert(seq.empty());
    assert(seq.size() == 0);

    // 1. 头部插入 + 尾部插入 + 中间随机插入，触发多层分裂 (height = 0, 1, 2,
    // 3+)
    std::mt19937_64 rng(0xC0FFEEULL + Fanout);
    for (size_t i = 0; i < count; ++i) {
      size_t pos = 0;
      if (i % 5 == 0) {
        pos = 0;
      } else if (i % 5 == 1) {
        pos = ref.size();
      } else {
        pos = rng() % (ref.size() + 1);
      }
      seq.insert(i, pos);
      ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), i);
      assert(seq.size() == ref.size());
    }

    for (size_t i = 0; i < ref.size(); ++i) {
      assert(seq[i] == ref[i]);
    }
    const auto &cseq = seq;
    for (size_t i = 0; i < ref.size(); ++i) {
      assert(cseq[i] == ref[i]);
    }

    // 正向迭代器 & range-for 验证
    size_t idx = 0;
    for (const auto &v : cseq) {
      assert(v == ref[idx++]);
    }
    assert(idx == ref.size());

    // 反向迭代器验证 (--end() 及跨叶子回退)
    idx = ref.size();
    for (auto it = cseq.rbegin(); it != cseq.rend(); ++it) {
      assert(*it == ref[--idx]);
    }
    assert(idx == 0);

    std::cout << "[PASS] list<" << Fanout << "> " << label << " (" << count
              << " elements)\n";
  }

  void test_list_iterators() {
    using Seq = maotl::list<int, 3>;
    static_assert(std::bidirectional_iterator<Seq::iterator>);
    static_assert(std::bidirectional_iterator<Seq::const_iterator>);
    static_assert(std::ranges::bidirectional_range<Seq>);
    static_assert(std::ranges::bidirectional_range<const Seq>);

    // 默认构造迭代器比较
    assert(Seq::iterator{} == Seq::iterator{});
    assert(Seq::const_iterator{} == Seq::iterator{});

    // 空容器迭代
    Seq empty_seq;
    assert(empty_seq.begin() == empty_seq.end());
    assert(empty_seq.cbegin() == empty_seq.cend());
    assert(empty_seq.rbegin() == empty_seq.rend());

    // 插入并测试修改、后置 ++/--、iterator -> const_iterator 隐式转换与比较
    Seq seq;
    for (int i = 0; i < 20; ++i) {
      seq.insert(i, seq.size());
    }

    for (auto &x : seq) {
      x *= 10;
    }

    Seq::iterator it = seq.begin();
    Seq::const_iterator cit = it;
    assert(it == cit);
    assert(cit == it);
    assert(*cit == 0);
    assert(*it++ == 0);
    assert(*it == 10);
    assert(it != cit);
    assert(*(--it) == 0);
    assert(it == cit);

    // operator-> 测试
    maotl::list<std::string, 3> sseq;
    sseq.insert("alpha", 0);
    sseq.insert("beta", 1);
    sseq.insert("gamma", 2);
    sseq.insert("delta", 3);
    auto sit = sseq.begin();
    assert(sit->size() == 5);
    ++sit;
    assert(*sit == "beta");
    auto end_it = sseq.end();
    --end_it;
    assert(*end_it == "delta");

    std::cout << "[PASS] list bidirectional iterators\n";
  }

  template <size_t Fanout>
  void verify_list_matches(const maotl::list<size_t, Fanout> &seq,
                           const std::vector<size_t> &ref) {
    assert(seq.size() == ref.size());
    assert(seq.empty() == ref.empty());

    for (size_t i = 0; i < ref.size(); ++i) {
      assert(seq[i] == ref[i]);
    }

    size_t idx = 0;
    for (const auto &v : seq) {
      assert(v == ref[idx++]);
    }
    assert(idx == ref.size());

    idx = ref.size();
    for (auto it = seq.rbegin(); it != seq.rend(); ++it) {
      assert(*it == ref[--idx]);
    }
    assert(idx == 0);

    // for_each_chunk 分块遍历验证
    idx = 0;
    seq.for_each_chunk([&](std::span<const size_t> chunk) {
      for (size_t v : chunk) {
        assert(v == ref[idx++]);
      }
    });
    assert(idx == ref.size());
  }

  template <size_t Fanout>
  void test_list_erase_and_merge(size_t count, const char *label) {
    maotl::list<size_t, Fanout> seq;
    std::vector<size_t> ref;
    std::mt19937_64 rng(0xDEADBEEFULL + Fanout);

    // 1. 构建多层树
    for (size_t i = 0; i < count; ++i) {
      size_t pos = rng() % (ref.size() + 1);
      seq.insert(i, pos);
      ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), i);
    }
    const size_t peak_height = seq.tree_height();
    assert(peak_height >= 1);
    verify_list_matches(seq, ref);

    // 2. 随机混合插入与删除（覆盖左借位、右借位、左合并、右合并及滞回区间）
    for (size_t step = 0; step < count; ++step) {
      if (!ref.empty() && (step % 3 != 0)) {
        size_t pos = 0;
        if (step % 6 == 1) {
          pos = 0;
        } else if (step % 6 == 2) {
          pos = ref.size() - 1;
        } else {
          pos = rng() % ref.size();
        }
        seq.erase(pos);
        ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
      } else {
        size_t pos = rng() % (ref.size() + 1);
        size_t val = count + step;
        seq.insert(val, pos);
        ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), val);
      }
    }
    verify_list_matches(seq, ref);

    // 3. 持续删除至清空，验证树高坍缩回 0（证明叶子与内部节点合并均生效）
    size_t half = ref.size() / 2;
    while (ref.size() > half) {
      size_t pos = rng() % ref.size();
      seq.erase(pos);
      ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
    }
    verify_list_matches(seq, ref);

    while (!ref.empty()) {
      size_t pos =
          (ref.size() % 3 == 0)
              ? 0
              : ((ref.size() % 3 == 1) ? ref.size() - 1 : rng() % ref.size());
      seq.erase(pos);
      ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
    }
    assert(seq.empty());
    assert(seq.tree_height() == 0);
    assert(seq.begin() == seq.end());
    assert(seq.rbegin() == seq.rend());

    // 4. 清空后重新插入并验证对象池 freelist 复用正确性
    for (size_t i = 0; i < count / 2 + 5; ++i) {
      size_t pos = rng() % (ref.size() + 1);
      seq.insert(i * 7, pos);
      ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), i * 7);
    }
    verify_list_matches(seq, ref);

    std::cout << "[PASS] list<" << Fanout << "> erase/merge " << label
              << " (peak_height=" << peak_height << " -> 0)\n";
  }

  void test_list_borrow_and_merge_targeted() {
    // fanout=4, merge_threshold=1: 精确构造借位（左借/右借）与合并场景
    {
      maotl::list<size_t, 4> seq;
      std::vector<size_t> ref;
      // 先尾部插入 6 个元素，分裂成 [0,1] (size=2) 和 [2,3,4,5] (size=4)
      for (size_t i = 0; i < 6; ++i) {
        seq.insert(i, ref.size());
        ref.push_back(i);
      }
      assert(seq.tree_height() == 1);
      // 删掉左叶子的第 0 个元素：左叶子 size=1 <= merge_threshold(1)，右叶子
      // size=4， 1 + 4 > 4 无法合并 -> 触发 borrow_leaf_from_right
      seq.erase(0);
      ref.erase(ref.begin());
      verify_list_matches(seq, ref);
      assert(seq.tree_height() == 1);

      // 继续删至总数 <= 4，触发 merge_leaf_nodes 与根坍缩 -> height == 0
      seq.erase(0);
      ref.erase(ref.begin());
      seq.erase(0);
      ref.erase(ref.begin());
      verify_list_matches(seq, ref);
      assert(seq.tree_height() == 0);
    }

    // 构造左满右欠载，触发 borrow_leaf_from_left
    {
      maotl::list<size_t, 4> seq;
      std::vector<size_t> ref;
      // 插入 4 个元素后在头部再插 2 个，使左叶子 size=4，右叶子 size=2
      for (size_t i = 0; i < 4; ++i) {
        seq.insert(i + 10, ref.size());
        ref.push_back(i + 10);
      }
      seq.insert(1, 0);
      ref.insert(ref.begin(), 1);
      seq.insert(0, 0);
      ref.insert(ref.begin(), 0);
      assert(seq.tree_height() == 1);
      // 删掉右叶子元素：右叶子 size=1 <= 1，左叶子 size=4 -> 1 + 4 > 4 触发
      // borrow_leaf_from_left
      seq.erase(ref.size() - 1);
      ref.pop_back();
      verify_list_matches(seq, ref);
      assert(seq.tree_height() == 1);
    }

    // 非平凡类型 std::string 的删除与合并
    {
      maotl::list<std::string, 4> sseq;
      std::vector<std::string> sref;
      std::mt19937_64 rng(2026);
      for (size_t i = 0; i < 120; ++i) {
        size_t pos = rng() % (sref.size() + 1);
        std::string s = "str-" + std::to_string(i);
        sseq.insert(s, pos);
        sref.insert(sref.begin() + static_cast<std::ptrdiff_t>(pos), s);
      }
      while (!sref.empty()) {
        size_t pos = rng() % sref.size();
        sseq.erase(pos);
        sref.erase(sref.begin() + static_cast<std::ptrdiff_t>(pos));
        if (sref.size() % 17 == 0) {
          assert(sseq.size() == sref.size());
          for (size_t i = 0; i < sref.size(); ++i) {
            assert(sseq[i] == sref[i]);
          }
        }
      }
      assert(sseq.empty() && sseq.tree_height() == 0);
    }

    std::cout << "[PASS] list targeted borrow/merge & string erase\n";
  }
} // namespace

void maotl_tests::list() {
  test_list_defaults();
  test_list_with_fanout<2>(200, "min fanout=2 (deep tree)");
  test_list_with_fanout<3>(300, "odd fanout=3");
  test_list_with_fanout<4>(500, "even fanout=4");
  test_list_with_fanout<5>(500, "odd fanout=5");
  test_list_with_fanout<128>(2000, "fanout=128");
  test_list_iterators();
  test_list_borrow_and_merge_targeted();
  test_list_erase_and_merge<2>(200, "fanout=2 (threshold=0)");
  test_list_erase_and_merge<3>(300, "fanout=3 (threshold=0)");
  test_list_erase_and_merge<4>(500, "fanout=4 (threshold=1)");
  test_list_erase_and_merge<5>(500, "fanout=5 (threshold=1)");
  test_list_erase_and_merge<10>(800, "fanout=10 (threshold=3)");
  test_list_erase_and_merge<128>(3000, "fanout=128 (threshold=38)");

  // 自定义 IndexType 测试（uint32_t 与 uint16_t）
  {
    maotl::list<std::uint32_t, 128, std::uint32_t> seq32;
    std::vector<std::uint32_t> ref32;
    std::mt19937 rng(3232);
    for (std::uint32_t i = 0; i < 2000; ++i) {
      std::uint32_t pos = rng() % (ref32.size() + 1);
      seq32.insert(i, pos);
      ref32.insert(ref32.begin() + static_cast<std::ptrdiff_t>(pos), i);
    }
    for (std::uint32_t i = 0; i < 1000; ++i) {
      std::uint32_t pos = rng() % ref32.size();
      seq32.erase(pos);
      ref32.erase(ref32.begin() + static_cast<std::ptrdiff_t>(pos));
    }
    assert(seq32.size() == ref32.size());
    for (std::uint32_t i = 0; i < ref32.size(); ++i) {
      assert(seq32[i] == ref32[i]);
    }
    std::uint32_t idx = 0;
    for (auto v : seq32) {
      assert(v == ref32[idx++]);
    }
    assert(idx == ref32.size());

    maotl::list<std::size_t, 32, std::uint16_t> seq16;
    for (std::uint16_t i = 0; i < 500; ++i) {
      seq16.insert(i * 3, i / 2);
    }
    assert(seq16.size() == 500);
    while (!seq16.empty()) {
      seq16.erase(0);
    }
    assert(seq16.empty() && seq16.tree_height() == 0);
    std::cout << "[PASS] list custom IndexType (uint32_t & uint16_t)\n";
  }

  // 异构扇出测试（LeafFanout != InternalFanout，含平凡与非平凡类型）
  {
    auto run_hetero = []<typename T, std::size_t LF, std::size_t IF>(
                          auto make_val, std::size_t n) {
      maotl::list<T, LF, std::uint32_t, IF> seq;
      std::vector<T> ref;
      std::mt19937 rng(LF * 1000 + IF);
      for (std::size_t i = 0; i < n; ++i) {
        std::uint32_t pos = rng() % (ref.size() + 1);
        T v = make_val(i);
        seq.insert(v, pos);
        ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), v);
      }
      for (std::size_t i = 0; i < n / 2; ++i) {
        std::uint32_t pos = rng() % ref.size();
        seq.erase(pos);
        ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
      }
      assert(seq.size() == ref.size());
      for (std::size_t i = 0; i < ref.size(); ++i) {
        assert(seq[static_cast<std::uint32_t>(i)] == ref[i]);
      }
      while (!ref.empty()) {
        std::uint32_t pos = rng() % ref.size();
        seq.erase(pos);
        ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
      }
      assert(seq.empty() && seq.tree_height() == 0);
    };

    run_hetero.template operator()<std::uint32_t, 4, 8>(
        [](std::size_t i) { return static_cast<std::uint32_t>(i); }, 400);
    run_hetero.template operator()<std::size_t, 8, 4>(
        [](std::size_t i) { return i * 11; }, 400);
    run_hetero.template operator()<std::string, 3, 5>(
        [](std::size_t i) { return "h-" + std::to_string(i); }, 200);
    std::cout << "[PASS] list heterogeneous fanout (Leaf != Internal)\n";
  }
}
