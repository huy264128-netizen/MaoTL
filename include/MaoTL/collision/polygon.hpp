#pragma once

#include "MaoTL/collision/aabb2d.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>

namespace maotl {
  // Vertices describe one simple, nondegenerate ring in either winding.
  // Concave rings are supported. A repeated closing vertex is optional.
  template <detail::vec2_scalar T> class Polygon {
    std::vector<vec2<T>> vertices_;
    AABB2D<T> bounds_;

    // Promote before subtracting and multiplying to avoid integer overflow.
    static constexpr long double turn(vec2<T> a, vec2<T> b,
                                      vec2<T> c) noexcept {
      const auto ab_x = static_cast<long double>(b.x) - a.x;
      const auto ab_y = static_cast<long double>(b.y) - a.y;
      const auto ac_x = static_cast<long double>(c.x) - a.x;
      const auto ac_y = static_cast<long double>(c.y) - a.y;
      return ab_x * ac_y - ab_y * ac_x;
    }

  public:
    explicit Polygon(std::span<const vec2<T>> vertices) {
      if (vertices.size() > 1 && vertices.front() == vertices.back()) {
        vertices = vertices.first(vertices.size() - 1);
      }
      if (vertices.size() < 3) {
        throw std::invalid_argument("Polygon: at least three vertices required");
      }
      bounds_ = AABB2D<T>{vertices.front(), vertices.front()};
      for (auto vertex : vertices.subspan(1)) {
        bounds_ = bounds_.merged({vertex, vertex});
      }
      vertices_.assign(vertices.begin(), vertices.end());
    }

    Polygon(std::initializer_list<vec2<T>> vertices)
        : Polygon(std::span<const vec2<T>>{vertices}) {}

    [[nodiscard]] std::span<const vec2<T>> vertices() const noexcept {
      return vertices_;
    }

    [[nodiscard]] AABB2D<T> bounds() const noexcept { return bounds_; }

    // Positive for counterclockwise winding in Cartesian coordinates.
    [[nodiscard]] long double signed_area() const noexcept {
      long double twice_area = 0;
      for (std::size_t i = 2; i < vertices_.size(); ++i) {
        twice_area += turn(vertices_.front(), vertices_[i - 1], vertices_[i]);
      }
      return twice_area / 2;
    }

    [[nodiscard]] long double area() const noexcept {
      return std::abs(signed_area());
    }

    // Precondition: the polygon is convex. Delta is the full displacement.
    [[nodiscard]] Polygon swept(vec2<T> delta) const {
      if (delta == vec2<T>{} || vertices_.empty()) {
        return *this;
      }

      // Check the coordinate range of the complete translation.
      static_cast<void>(bounds_.swept(delta));
      const auto dx = static_cast<long double>(delta.x);
      const auto dy = static_cast<long double>(delta.y);
      const auto scale = std::max(std::abs(dx), std::abs(dy));
      const auto projection = [x = dx / scale, y = dy / scale,
                               origin = vertices_.front()](vec2<T> point) {
        return x * (static_cast<long double>(point.y) - origin.y) -
               y * (static_cast<long double>(point.x) - origin.x);
      };

      // The extreme projections locate the two supporting lines along delta.
      std::size_t min_index = 0;
      std::size_t max_index = 0;
      long double min_projection = 0;
      auto max_projection = min_projection;
      for (std::size_t i = 1; i < vertices_.size(); ++i) {
        const auto value = projection(vertices_[i]);
        if (value < min_projection) {
          min_projection = value;
          min_index = i;
        }
        if (value > max_projection) {
          max_projection = value;
          max_index = i;
        }
      }

      const bool counterclockwise = signed_area() > 0;
      const auto start = counterclockwise ? min_index : max_index;
      const auto end = counterclockwise ? max_index : min_index;
      const auto next = [this](std::size_t i) {
        return i + 1 == vertices_.size() ? 0 : i + 1;
      };
      const auto redundant = [counterclockwise](vec2<T> a, vec2<T> b,
                                                vec2<T> c) {
        const auto side = turn(a, b, c);
        return counterclockwise ? side <= 0 : side >= 0;
      };

      std::vector<vec2<T>> hull;
      hull.reserve(vertices_.size() + 2);
      const auto append = [&](vec2<T> point) {
        if (!hull.empty() && hull.back() == point) {
          return;
        }
        while (hull.size() >= 2 &&
               redundant(hull[hull.size() - 2], hull.back(), point)) {
          hull.pop_back();
        }
        hull.push_back(point);
      };

      // Translate one chain and keep the other in its original position.
      for (auto i = start; i != end; i = next(i)) {
        append(detail::swept_point(vertices_[i], delta));
      }
      append(detail::swept_point(vertices_[end], delta));
      for (auto i = end; i != start; i = next(i)) {
        append(vertices_[i]);
      }
      append(vertices_[start]);

      // A supporting line can coincide with an edge at the ring's seam.
      if (hull.front() == hull.back()) {
        hull.pop_back();
      }
      std::size_t first = 0;
      while (hull.size() - first > 3) {
        if (redundant(hull[hull.size() - 2], hull.back(), hull[first])) {
          hull.pop_back();
        } else if (redundant(hull.back(), hull[first], hull[first + 1])) {
          ++first;
        } else {
          break;
        }
      }
      return Polygon(std::span<const vec2<T>>{hull}.subspan(first));
    }

    // The boundary counts as inside. Predicates use long double arithmetic.
    [[nodiscard]] bool contains(vec2<T> point) const noexcept {
      if (vertices_.empty() || !bounds_.contains(point)) {
        return false;
      }
      bool inside = false;
      auto a = vertices_.back();
      for (auto b : vertices_) {
        const auto side = turn(a, b, point);
        if (side == 0 &&
            std::min(a.x, b.x) <= point.x && point.x <= std::max(a.x, b.x) &&
            std::min(a.y, b.y) <= point.y && point.y <= std::max(a.y, b.y)) {
          return true;
        }
        if ((a.y > point.y) != (b.y > point.y) &&
            ((b.y > a.y && side > 0) || (b.y < a.y && side < 0))) {
          inside = !inside;
        }
        a = b;
      }
      return inside;
    }
  };

  // Inscribed regular polygon centered at center.
  // Round 8 * log2(1 + radius) up to a multiple of four, with at least
  // eight vertices, so all four axis extrema are represented exactly.
  template <detail::vec2_scalar T, detail::vec2_scalar U = T>
  [[nodiscard]] auto makecircle(T radius, vec2<U> center = {}) {
    using Result =
        std::common_type_t<typename vec2<T>::length_type,
                           typename vec2<U>::length_type>;
    using Point = vec2<Result>;
    const auto r = static_cast<long double>(radius);
    const auto cx = static_cast<long double>(center.x);
    const auto cy = static_cast<long double>(center.y);
    if (!(r > 0) || !std::isfinite(r) ||
        !std::isfinite(cx) || !std::isfinite(cy)) {
      throw std::invalid_argument("makecircle: radius must be positive and inputs finite");
    }
    constexpr auto limit =
        static_cast<long double>(std::numeric_limits<Result>::max());
    if (cx - r < -limit || cx + r > limit ||
        cy - r < -limit || cy + r > limit) {
      throw std::overflow_error("makecircle: circle exceeds coordinate range");
    }

    const auto quarter = static_cast<std::size_t>(std::max(
        2.0L, std::ceil(2 * std::log1p(r) / std::numbers::ln2_v<long double>)));
    std::vector<Point> vertices(quarter * 4);
    const auto point = [cx, cy](long double x, long double y) {
      return Point{static_cast<Result>(cx + x),
                   static_cast<Result>(cy + y)};
    };
    const auto step = std::numbers::pi_v<long double> / (2 * quarter);
    for (std::size_t i = 0; i < quarter; ++i) {
      const auto angle = step * i;
      const auto x = r * std::cos(angle);
      const auto y = r * std::sin(angle);
      vertices[i] = point(x, y);
      vertices[i + quarter] = point(-y, x);
      vertices[i + quarter * 2] = point(-x, -y);
      vertices[i + quarter * 3] = point(y, -x);
    }
    auto previous = vertices.back();
    for (auto vertex : vertices) {
      if (vertex == previous) {
        throw std::invalid_argument("makecircle: adjacent vertices coincide at coordinate precision");
      }
      previous = vertex;
    }
    return Polygon<Result>(vertices);
  }
} // namespace maotl
