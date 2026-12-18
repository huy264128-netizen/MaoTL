#pragma once

#include "MaoTL/collision/polygon.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <span>
#include <stdexcept>

namespace maotl {
  namespace detail {
    using toi_point = vec2<long double>;

    template <vec2_scalar T>
    [[nodiscard]] constexpr toi_point toi_widen(vec2<T> value) noexcept {
      return {static_cast<long double>(value.x),
              static_cast<long double>(value.y)};
    }

    template <vec2_scalar A, vec2_scalar B>
    [[nodiscard]] constexpr toi_point toi_relative_delta(vec2<A> a,
                                                         vec2<B> b) {
      const auto delta = toi_widen(a) - toi_widen(b);
      if (!std::isfinite(delta.x) || !std::isfinite(delta.y)) {
        throw std::invalid_argument("gettoi: relative displacement must be finite");
      }
      return delta;
    }

    struct toi_interval {
      long double enter = 0;
      long double exit = 1;

      // Restrict the time interval to offset - speed * t >= 0.
      constexpr bool clip(long double offset, long double speed) {
        if (!std::isfinite(offset) || !std::isfinite(speed)) {
          throw std::overflow_error("gettoi: projection exceeds numeric range");
        }
        if (speed == 0) {
          return offset >= 0;
        }
        const auto time = offset / speed;
        if (speed > 0) {
          exit = std::min(exit, time);
        } else {
          enter = std::max(enter, time);
        }
        return enter <= exit;
      }
    };

    // A convex ring viewed counterclockwise from its lowest, leftmost vertex.
    // Negating the coordinates preserves the winding of the original ring.
    template <vec2_scalar T> struct toi_ring {
      std::span<const vec2<T>> points;
      bool negate;
      bool forward;
      std::size_t index = 0;
      std::size_t remaining;

      toi_ring(const Polygon<T> &polygon, bool negate)
          : points(polygon.vertices()), negate(negate),
            forward(polygon.signed_area() > 0), remaining(points.size()) {
        for (std::size_t i = 1; i < points.size(); ++i) {
          const auto vertex = point(i);
          const auto first = current();
          if (vertex.y < first.y ||
              (vertex.y == first.y && vertex.x < first.x)) {
            index = i;
          }
        }
        skip_zero_edges();
      }

      [[nodiscard]] toi_point point(std::size_t i) const noexcept {
        const auto value = toi_widen(points[i]);
        return negate ? -value : value;
      }

      [[nodiscard]] toi_point current() const noexcept { return point(index); }

      [[nodiscard]] std::size_t next() const noexcept {
        if (forward) {
          return index + 1 == points.size() ? 0 : index + 1;
        }
        return index == 0 ? points.size() - 1 : index - 1;
      }

      [[nodiscard]] toi_point edge() const noexcept {
        return point(next()) - current();
      }

      void advance() noexcept {
        index = next();
        --remaining;
        skip_zero_edges();
      }

      void skip_zero_edges() noexcept {
        while (remaining != 0 && edge() == toi_point{}) {
          index = next();
          --remaining;
        }
      }
    };

    // Edges of a convex ring are ordered by polar angle in [0, 2*pi).
    [[nodiscard]] constexpr bool toi_upper_half(toi_point edge) noexcept {
      return edge.y > 0 || (edge.y == 0 && edge.x >= 0);
    }
  } // namespace detail

  // Linear translations over t in [0, 1], including endpoint contact.
  // Return the first contact fraction, or nullopt if the interval is disjoint.
  template <detail::vec2_scalar T, detail::vec2_scalar U,
            detail::vec2_scalar A = T, detail::vec2_scalar B = A>
  [[nodiscard]] constexpr std::optional<long double>
  gettoi(const AABB2D<T> &a, const AABB2D<U> &b, vec2<A> delta_a,
         vec2<B> delta_b = {}) {
    const auto delta = detail::toi_relative_delta(delta_a, delta_b);
    const auto a_min = detail::toi_widen(a.min());
    const auto a_max = detail::toi_widen(a.max());
    const auto b_min = detail::toi_widen(b.min());
    const auto b_max = detail::toi_widen(b.max());
    detail::toi_interval interval;
    if (!interval.clip(a_max.x - b_min.x, -delta.x) ||
        !interval.clip(b_max.x - a_min.x, delta.x) ||
        !interval.clip(a_max.y - b_min.y, -delta.y) ||
        !interval.clip(b_max.y - a_min.y, delta.y)) {
      return std::nullopt;
    }
    return interval.enter;
  }

  // Both polygons must be convex and nondegenerate. Merge the edge directions
  // of A and -B to stream the boundary of A-B in O(n+m) time and O(1) space.
  // Clip the segment -t * (delta_a - delta_b) against that boundary.
  template <detail::vec2_scalar T, detail::vec2_scalar U,
            detail::vec2_scalar A = T, detail::vec2_scalar B = A>
  [[nodiscard]] std::optional<long double>
  gettoi(const Polygon<T> &a, const Polygon<U> &b, vec2<A> delta_a,
         vec2<B> delta_b = {}) {
    const auto delta = detail::toi_relative_delta(delta_a, delta_b);
    if (a.vertices().empty() || b.vertices().empty()) {
      return std::nullopt;
    }

    detail::toi_interval interval;
    detail::toi_ring left(a, false);
    detail::toi_ring right(b, true);
    while (left.remaining != 0 || right.remaining != 0) {
      const auto vertex = left.current() + right.current();
      bool take_left = right.remaining == 0;
      bool take_right = left.remaining == 0;
      if (!take_left && !take_right) {
        const auto l = left.edge();
        const auto r = right.edge();
        const bool l_upper = detail::toi_upper_half(l);
        const bool r_upper = detail::toi_upper_half(r);
        if (l_upper != r_upper) {
          take_left = l_upper;
          take_right = r_upper;
        } else {
          const auto cross = l.cross(r);
          if (!std::isfinite(cross)) {
            throw std::overflow_error("gettoi: edge cross product exceeds numeric range");
          }
          take_left = cross >= 0;
          take_right = cross <= 0;
        }
      }

      detail::toi_point edge{};
      if (take_left) {
        edge += left.edge();
        left.advance();
      }
      if (take_right) {
        edge += right.edge();
        right.advance();
      }
      if (!interval.clip(vertex.cross(edge), edge.cross(delta))) {
        return std::nullopt;
      }
    }
    return interval.enter;
  }
} // namespace maotl
