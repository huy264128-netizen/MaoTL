#include "test_suites.hpp"

#include "MaoTL/collision/bvh2d.hpp"
#include "MaoTL/collision/gettoi.hpp"
#include "MaoTL/collision/polygon.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <concepts>
#include <cstddef>
#include <limits>
#include <random>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
  void test_bvh_pairs() {
    using Box = maotl::AABB2D<int>;
    using Tree = maotl::BVH2D<int>;
    using Pairs = std::vector<std::pair<std::size_t, std::size_t>>;

    const auto check = [](std::span<const Box> a, std::span<const Box> b) {
      const Tree first(a);
      Tree second(b);
      const auto compare = [](Pairs hits, Pairs expected) {
        std::ranges::sort(hits);
        assert(hits == expected);
      };
      const auto brute_force = [](std::span<const Box> lhs,
                                  std::span<const Box> rhs, bool same) {
        Pairs result;
        for (std::size_t i = 0; i < lhs.size(); ++i) {
          for (std::size_t j = same ? i + 1 : 0; j < rhs.size(); ++j) {
            if (lhs[i].intersects(rhs[j])) {
              result.emplace_back(i, j);
            }
          }
        }
        return result;
      };
      compare(first.query_pairs(second), brute_force(a, b, false));
      compare(second.query_pairs(first), brute_force(b, a, false));
      const auto self = brute_force(a, a, true);
      compare(first.query_pairs(), self);
      compare(first.query_pairs(first), self);
      second.rebuild(a);
      // Identical inputs in distinct trees still have independent index spaces.
      compare(first.query_pairs(second), brute_force(a, a, false));
    };

    const Box point{{1, 1}, {1, 1}};
    const std::array boxes{Box{{1, 1}, {3, 2}}, Box{{0, 0}, {1, 1}},
                           point, point, Box{{-3, 2}, {-1, 2}}};
    check({}, {});
    check(boxes, {});
    check(std::array{point}, boxes);
    check(boxes, std::array{Box{{10, 10}, {20, 20}}});
    check(std::vector<Box>(25, point), std::vector<Box>(17, point));

    std::mt19937 rng(42);
    const auto random_boxes = [&](std::size_t count) {
      std::vector<Box> result;
      std::uniform_int_distribution<int> pos(-30, 30), extent(0, 8);
      for (std::size_t i = 0; i < count; ++i) {
        const auto x = pos(rng), y = pos(rng);
        result.emplace_back(maotl::vec2{x, y},
                            maotl::vec2{x + extent(rng), y + extent(rng)});
      }
      return result;
    };
    for (auto n : {2, 3, 7, 16, 31, 64, 129}) {
      check(random_boxes(n), random_boxes(137 - n));
    }
  }

  void test_collision_geometry() {
    using Box = maotl::AABB2D<int>;
    constexpr Box a{{-3, -2}, {2, 2}};
    constexpr Box b{{2, 2}, {5, 6}};
    static_assert(a.intersects(b));
    static_assert(a.contains(maotl::vec2{2, 2}));
    static_assert(a.merged(b) == Box{{-3, -2}, {5, 6}});
    static_assert(!a.intersects(Box{{3, 3}, {4, 4}}));
    static_assert(a.swept({3, -2}) == Box{{-3, -4}, {5, 2}});
    static_assert(a.swept({0, 0}) == a);

    const std::array boxes{a, b, a, Box{{0, 4}, {1, 4}}};
    maotl::BVH2D<int> tree(boxes);
    assert(tree.size() == boxes.size());
    for (int x = -4; x <= 6; ++x) {
      for (int y = -3; y <= 7; ++y) {
        const Box region{{x, y}, {x + 1, y + 1}};
        auto hits = tree.query(region);
        std::ranges::sort(hits);
        std::vector<std::size_t> expected;
        for (std::size_t i = 0; i < boxes.size(); ++i) {
          if (boxes[i].intersects(region)) {
            expected.push_back(i);
          }
        }
        assert(hits == expected);
      }
    }
    tree.rebuild(std::span{boxes}.first(1));
    assert(tree.query(a) == std::vector<std::size_t>{0});
    tree.rebuild({});
    assert(tree.empty() && tree.query(a).empty());

    const maotl::Polygon<int> polygon{
        {0, 0}, {4, 0}, {4, 4}, {2, 2}, {0, 4}, {0, 0}};
    assert(polygon.vertices().size() == 5);
    assert((polygon.bounds() == Box{{0, 0}, {4, 4}}));
    assert(polygon.signed_area() == 12);
    assert(polygon.contains({2, 1}));
    assert(polygon.contains({3, 3}));
    assert(polygon.contains({2, 2}));
    assert(!polygon.contains({2, 3}));
    const maotl::Polygon<int> reversed{
        {0, 0}, {0, 4}, {2, 2}, {4, 4}, {4, 0}};
    assert(reversed.signed_area() == -12 && reversed.area() == 12);
    assert(reversed.contains({2, 1}) && !reversed.contains({2, 3}));

    const maotl::Polygon<int> square{{0, 0}, {2, 0}, {2, 2}, {0, 2}};
    const auto swept = square.swept({2, 2});
    assert(swept.vertices().size() == 6);
    assert(swept.bounds() == square.bounds().swept({2, 2}));
    assert(swept.signed_area() == 12);
    assert(swept.contains({0, 0}) && swept.contains({4, 4}));
    assert(swept.contains({1, 3}) && !swept.contains({0, 4}));
    assert(square.swept({2, 0}).vertices().size() == 4);
    assert(std::ranges::equal(square.swept({0, 0}).vertices(),
                              square.vertices()));

    const maotl::Polygon<int> clockwise{{0, 0}, {0, 2}, {2, 2}, {2, 0}};
    const auto swept_back = clockwise.swept({-2, -2});
    assert(swept_back.signed_area() == -12);
    assert(swept_back.bounds() == clockwise.bounds().swept({-2, -2}));

    const maotl::Polygon<int> collinear{
        {0, 0}, {0, 1}, {0, 2}, {2, 2}, {2, 1}, {2, 0}, {1, 0}};
    for (const auto delta : {maotl::vec2{1, 0}, {0, 1}, {-1, 0}, {0, -1}}) {
      const auto stretched = collinear.swept(delta);
      assert(stretched.vertices().size() == 4);
      assert(stretched.signed_area() == -6);
      assert(stretched.bounds() == collinear.bounds().swept(delta));
    }

    const maotl::Polygon<long double> small_square{
        {0, 0}, {0.25L, 0}, {0.25L, 0.25L}, {0, 0.25L}};
    const auto tiny = std::numeric_limits<long double>::denorm_min();
    assert(small_square.swept({tiny, 0}).area() == small_square.area());

    constexpr auto max = std::numeric_limits<int>::max();
    bool overflow = false;
    try {
      static_cast<void>(Box{{0, 0}, {max, 0}}.swept({1, 0}));
    } catch (const std::overflow_error &) {
      overflow = true;
    }
    assert(overflow);
  }

  void test_gettoi() {
    using Box = maotl::AABB2D<int>;
    constexpr Box a{{0, 0}, {1, 1}};
    constexpr Box b{{4, 0}, {5, 1}};
    static_assert(maotl::gettoi(a, b, {6, 0}) == 0.5L);
    static_assert(maotl::gettoi(a, b, {2, 0}, {-4, 0}) == 0.5L);
    static_assert(maotl::gettoi(a, b, maotl::vec2{7.5, 0.0}) == 0.4L);
    static_assert(maotl::gettoi(a, b, {3, 0}) == 1);
    static_assert(!maotl::gettoi(a, b, {2, 0}));
    static_assert(!maotl::gettoi(a, b, {6, 0}, {6, 0}));
    static_assert(maotl::gettoi(a, a, {-1, 0}) == 0);
    static_assert(maotl::gettoi(a, Box{{1, 0}, {2, 1}}, {-1, 0}) == 0);
    // The swept AABB overlaps this obstacle, but the actual moving box does not.
    constexpr Box obstacle{{0, 4}, {1, 5}};
    static_assert(a.swept({4, 4}).intersects(obstacle));
    static_assert(!maotl::gettoi(a, obstacle, {4, 4}));

    const maotl::Polygon<int> p{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const maotl::Polygon<int> q{{4, 0}, {4, 1}, {5, 1}, {5, 0}};
    assert(maotl::gettoi(p, q, {6, 0}) == 0.5L);
    assert(maotl::gettoi(q, p, {-6, 0}) == 0.5L);
    assert(maotl::gettoi(p, q, {2, 0}, {-4, 0}) == 0.5L);
    assert(maotl::gettoi(p, q, {3, 0}) == 1);
    assert(!maotl::gettoi(p, q, {2, 0}));
    assert(!maotl::gettoi(p, q, {6, 0}, {6, 0}));
    assert(maotl::gettoi(p, p, {-1, 0}) == 0);

    const maotl::Polygon<int> corner{{4, 4}, {5, 4}, {5, 5}, {4, 5}};
    assert(maotl::gettoi(p, corner, {6, 6}) == 0.5L);
    const maotl::Polygon<int> triangle{{4, 0}, {5, 0}, {4, 1}};
    assert(maotl::gettoi(p, triangle, {6, 0}) == 0.5L);
    const maotl::Polygon<int> collinear{{0, 0}, {1, 0}, {2, 0},
                                       {2, 2}, {0, 2}, {0, 1}};
    assert(maotl::gettoi(collinear, q, {4, 0}) == 0.5L);
  }

  void test_makecircle() {
    const auto unit = maotl::makecircle(1);
    static_assert(std::same_as<decltype(unit), const maotl::Polygon<double>>);
    assert(unit.vertices().size() == 8);
    assert(unit.signed_area() > 0);
    assert((unit.bounds() == maotl::AABB2D<double>{{-1, -1}, {1, 1}}));

    const auto large = maotl::makecircle(100.0, maotl::vec2{3.0, 4.0});
    assert(large.vertices().size() == 56);
    assert((large.bounds() == maotl::AABB2D<double>{{-97, -96}, {103, 104}}));
    for (auto vertex : large.vertices()) {
      assert(std::abs((vertex - maotl::vec2{3.0, 4.0}).length() - 100) <
             1e-12);
    }
    assert(maotl::makecircle(0.01).vertices().size() == 8);

    const auto a = maotl::makecircle(2.0);
    const auto b = maotl::makecircle(2.0, maotl::vec2{8.0, 0.0});
    assert(maotl::gettoi(a, b, {8.0, 0.0}) == 0.5L);
    bool rejected = false;
    try {
      static_cast<void>(maotl::makecircle(0.0));
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    assert(rejected);
  }
} // namespace

void maotl_tests::collision() {
  test_bvh_pairs();
  test_collision_geometry();
  test_gettoi();
  test_makecircle();
}
