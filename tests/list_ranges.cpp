#include "test_suites.hpp"

#include "MaoTL/seq_container/list.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <random>
#include <span>
#include <string>
#include <vector>

namespace {
  // 区间删除 erase(first, last) / erase_count / clear 压力测试
  void test_range_erase_and_clear() {
    auto test_range_erase =
        []<std::size_t LF, std::size_t IF>(std::size_t n) {
          maotl::list<std::size_t, LF, std::uint32_t, IF> seq;
          std::vector<std::size_t> ref;
          std::mt19937_64 rng(0x55AA00ULL + LF * 31 + IF);

          auto check_all = [&]() {
            assert(seq.size() == ref.size());
            assert(seq.empty() == ref.empty());
            for (std::size_t i = 0; i < ref.size(); ++i) {
              assert(seq[static_cast<std::uint32_t>(i)] == ref[i]);
            }
            std::size_t idx = 0;
            for (auto v : seq) {
              assert(v == ref[idx++]);
            }
            assert(idx == ref.size());
            idx = ref.size();
            for (auto it = seq.rbegin(); it != seq.rend(); ++it) {
              assert(*it == ref[--idx]);
            }
            assert(idx == 0);
            idx = 0;
            seq.for_each_chunk([&](std::span<const std::size_t> chunk) {
              for (std::size_t v : chunk) {
                assert(v == ref[idx++]);
              }
            });
            assert(idx == ref.size());
          };

          for (std::size_t i = 0; i < n; ++i) {
            std::uint32_t pos =
                static_cast<std::uint32_t>(rng() % (ref.size() + 1));
            seq.insert(i, pos);
            ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), i);
          }

          // 空区间删除
          seq.erase(0, 0);
          seq.erase(seq.size(), seq.size());
          check_all();

          // 随机区间删除 +
          // 随机补插交错（覆盖单叶内、跨叶、跨多棵完整子树、头/尾/中间）
          for (std::size_t round = 0; round < 60 && !ref.empty(); ++round) {
            std::uint32_t a = static_cast<std::uint32_t>(rng() % ref.size());
            std::uint32_t b =
                static_cast<std::uint32_t>(rng() % (ref.size() - a + 1)) + a;
            if (round % 5 == 0) {
              a = 0;
            } else if (round % 5 == 1) {
              b = static_cast<std::uint32_t>(ref.size());
            }
            if (round % 2 == 0) {
              seq.erase(a, b);
            } else {
              seq.erase_count(a, static_cast<std::uint32_t>(b - a));
            }
            ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(a),
                      ref.begin() + static_cast<std::ptrdiff_t>(b));
            check_all();

            // 补插若干元素验证 freelist 复用
            for (std::size_t k = 0; k < 7; ++k) {
              std::uint32_t pos =
                  static_cast<std::uint32_t>(rng() % (ref.size() + 1));
              std::size_t val = n + round * 100 + k;
              seq.insert(val, pos);
              ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), val);
            }
          }
          check_all();

          // 整表区间删除 -> 应等价于 clear() 且树高归 0
          seq.erase(0, seq.size());
          ref.clear();
          assert(seq.empty() && seq.tree_height() == 0);
          check_all();
        };

    test_range_erase.template operator()<2, 2>(180);
    test_range_erase.template operator()<3, 3>(240);
    test_range_erase.template operator()<4, 4>(400);
    test_range_erase.template operator()<4, 8>(400);
    test_range_erase.template operator()<10, 10>(800);
    test_range_erase.template operator()<128, 128>(3000);

    // 非平凡类型 std::string 区间删除
    maotl::list<std::string, 4> sseq;
    std::vector<std::string> sref;
    for (std::size_t i = 0; i < 120; ++i) {
      std::string s = "range-" + std::to_string(i);
      sseq.insert(s, sseq.size());
      sref.push_back(s);
    }
    sseq.erase(15, 95);
    sref.erase(sref.begin() + 15, sref.begin() + 95);
    assert(sseq.size() == sref.size());
    for (std::size_t i = 0; i < sref.size(); ++i) {
      assert(sseq[i] == sref[i]);
    }
    sseq.clear();
    assert(sseq.empty() && sseq.tree_height() == 0);
    std::cout << "[PASS] list range erase (erase[first,last), erase_count, "
                 "clear)\n";
  }

  // 区间插入 + 区间读写 + 区间分块遍历压力测试
  void test_range_insert_and_access() {
    auto test_range_rw_insert = []<std::size_t LF, std::size_t IF>() {
      maotl::list<std::size_t, LF, std::uint32_t, IF> seq;
      std::vector<std::size_t> ref;
      std::mt19937_64 rng(0xCAFE00ULL + LF * 17 + IF);

      auto verify = [&]() {
        assert(seq.size() == ref.size());
        auto all = seq.read_range(0, seq.size());
        assert(all == ref);
        std::size_t idx = 0;
        for (auto v : seq) {
          assert(v == ref[idx++]);
        }
        assert(idx == ref.size());
        idx = ref.size();
        for (auto it = seq.rbegin(); it != seq.rend(); ++it) {
          assert(*it == ref[--idx]);
        }
        assert(idx == 0);
      };

      // 1. 空容器一次性大批量插入（直接自底向上长高多层）
      std::vector<std::size_t> init_batch(600);
      for (std::size_t i = 0; i < init_batch.size(); ++i) {
        init_batch[i] = i + 1;
      }
      seq.insert(0, std::span<const std::size_t>{init_batch});
      ref = init_batch;
      verify();

      // 2. 多轮随机位置批量插入（覆盖 0/1/单叶内/跨多叶/跨多内部节点）+
      // 区间读写 + 区间删
      for (std::size_t round = 0; round < 30; ++round) {
        std::size_t batch_len =
            (round % 5 == 0)
                ? 0
                : ((round % 5 == 1) ? 1 : (rng() % (LF * 3 + 5) + 2));
        std::vector<std::size_t> batch(batch_len);
        for (std::size_t i = 0; i < batch_len; ++i) {
          batch[i] = (round + 1) * 10000 + i;
        }
        std::uint32_t pos =
            static_cast<std::uint32_t>(rng() % (ref.size() + 1));
        seq.insert(pos, std::span<const std::size_t>{batch});
        ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos),
                   batch.begin(), batch.end());

        // 随机区间读
        std::uint32_t a = static_cast<std::uint32_t>(rng() % ref.size());
        std::uint32_t b =
            static_cast<std::uint32_t>(rng() % (ref.size() - a + 1)) + a;
        std::vector<std::size_t> buf(b - a);
        seq.read_range(a, std::span<std::size_t>{buf});
        assert(std::equal(buf.begin(), buf.end(),
                          ref.begin() + static_cast<std::ptrdiff_t>(a)));

        // 随机区间写（不破坏结构，不失效迭代器）
        std::vector<std::size_t> patch(b - a);
        for (std::size_t i = 0; i < patch.size(); ++i) {
          patch[i] = 9000000ULL + round * 1000 + i;
        }
        auto it_before = seq.begin();
        seq.write_range(a, std::span<const std::size_t>{patch});
        std::copy(patch.begin(), patch.end(),
                  ref.begin() + static_cast<std::ptrdiff_t>(a));
        assert(*it_before == ref[0]); // write_range 不使迭代器失效

        // 区间 for_each_chunk 原地修改 (+1)
        seq.for_each_chunk(a, b, [](std::span<std::size_t> chunk) {
          for (auto &x : chunk) {
            x += 1;
          }
        });
        for (std::size_t i = a; i < b; ++i) {
          ref[i] += 1;
        }

        if (round % 4 == 3 && ref.size() > 20) {
          std::uint32_t ea = static_cast<std::uint32_t>(rng() % ref.size());
          std::uint32_t eb =
              ea + static_cast<std::uint32_t>(rng() % (ref.size() - ea + 1));
          seq.erase(ea, eb);
          ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(ea),
                    ref.begin() + static_cast<std::ptrdiff_t>(eb));
        }
        verify();
      }
    };

    test_range_rw_insert.template operator()<2, 2>();
    test_range_rw_insert.template operator()<3, 3>();
    test_range_rw_insert.template operator()<4, 8>();
    test_range_rw_insert.template operator()<10, 10>();
    test_range_rw_insert.template operator()<128, 128>();

    // 初始化列表重载 + 非平凡类型 std::string
    maotl::list<std::string, 4> sseq;
    sseq.insert(0, {"a", "b", "c", "d", "e", "f"});
    sseq.insert(2, {"x1", "x2", "x3", "x4", "x5"});
    sseq.write_range(1, {"B", "X1", "X2"});
    auto sub = sseq.read_range(0, 5);
    assert((sub == std::vector<std::string>{"a", "B", "X1", "X2", "x3"}));
    std::cout << "[PASS] list range insert, read_range, write_range, "
                 "chunk[first,last)\n";
  }

  void test_string_insertion() {
    maotl::list<std::string, 4> sseq;
    std::vector<std::string> sref;
    for (size_t i = 0; i < 100; ++i) {
      size_t pos = i % (sref.size() + 1);
      std::string val = "item-" + std::to_string(i);
      sseq.insert(val, pos);
      sref.insert(sref.begin() + static_cast<std::ptrdiff_t>(pos), val);
    }
    assert(sseq.size() == sref.size());
    for (size_t i = 0; i < sref.size(); ++i) {
      assert(sseq[i] == sref[i]);
    }
    std::cout << "[PASS] list<std::string, 4> (100 elements)\n";
  }

  // bulk_load 与右边界尾插满载优化测试
  void test_bulk_load_and_append() {
    std::vector<std::uint32_t> data(5000);
    for (std::uint32_t i = 0; i < 5000; ++i) {
      data[i] = i * 7 + 3;
    }
    maotl::list<std::uint32_t, 16, std::uint32_t, 8> bseq;
    bseq.bulk_load({});
    assert(bseq.empty() && bseq.tree_height() == 0);

    bseq.bulk_load(std::span<const std::uint32_t>{data});
    assert(bseq.size() == data.size());
    for (std::uint32_t i = 0; i < data.size(); ++i) {
      assert(bseq[i] == data[i]);
    }
    // 验证 bulk_load 后继续随机插删与反向遍历
    std::mt19937_64 rng(0xB01C2026ULL);
    std::vector<std::uint32_t> ref = data;
    for (int step = 0; step < 300; ++step) {
      std::uint32_t p = static_cast<std::uint32_t>(rng() % ref.size());
      bseq.erase(p);
      ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(p));
      std::uint32_t q = static_cast<std::uint32_t>(rng() % (ref.size() + 1));
      std::uint32_t v = static_cast<std::uint32_t>(step + 99999);
      bseq.insert(v, q);
      ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(q), v);
    }
    assert(bseq.size() == ref.size());
    for (std::size_t i = 0; i < ref.size(); ++i) {
      assert(bseq[static_cast<std::uint32_t>(i)] == ref[i]);
    }

    // 顺序尾插满载测试 + 立即尾删触发借位/合并
    maotl::list<std::uint32_t, 8, std::uint32_t, 8> tseq;
    for (std::uint32_t i = 0; i < 500; ++i) {
      tseq.insert(i, tseq.size());
    }
    assert(tseq.size() == 500);
    for (std::uint32_t i = 0; i < 500; ++i) {
      assert(tseq[i] == i);
    }
    for (int i = 499; i >= 0; --i) {
      tseq.erase(static_cast<std::uint32_t>(i));
    }
    assert(tseq.empty() && tseq.tree_height() == 0);
    std::cout << "[PASS] list bulk_load & right-edge tail-append\n";
  }
} // namespace

void maotl_tests::list_ranges() {
  test_range_erase_and_clear();
  test_range_insert_and_access();
  test_string_insertion();
  test_bulk_load_and_append();
}
