#pragma once

#include "MaoTL/collision/vec2.hpp"

#include <algorithm>
#include <cmath>
#include <concepts>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace maotl {
  namespace detail {
    template <vec2_scalar T>
    constexpr T swept_coordinate(T coordinate, T delta) {
      if constexpr (std::integral<T>) {
        if ((delta > T{} &&
             coordinate > std::numeric_limits<T>::max() - delta) ||
            (delta < T{} &&
             coordinate < std::numeric_limits<T>::lowest() - delta)) {
          throw std::overflow_error("swept: translated coordinate out of range");
        }
      }
      const auto translated = static_cast<T>(coordinate + delta);
      if constexpr (std::floating_point<T>) {
        if (!std::isfinite(translated)) {
          throw std::overflow_error("swept: translated coordinate is not finite");
        }
      }
      return translated;
    }

    template <vec2_scalar T>
    constexpr vec2<T> swept_point(vec2<T> point, vec2<T> delta) {
      return {swept_coordinate(point.x, delta.x),
              swept_coordinate(point.y, delta.y)};
    }
  } // namespace detail

  template <detail::vec2_scalar T> class AABB2D {
    vec2<T> min_{};
    vec2<T> max_{};

  public:
    constexpr AABB2D() = default;

    // Both corners are included. Zero-width and zero-height boxes are valid.
    constexpr AABB2D(vec2<T> min, vec2<T> max) : min_(min), max_(max) {
      if constexpr (std::floating_point<T>) {
        if (!std::isfinite(min.x) || !std::isfinite(min.y) ||
            !std::isfinite(max.x) || !std::isfinite(max.y)) {
          throw std::invalid_argument("AABB2D: corners must be finite");
        }
      }
      if (min.x > max.x || min.y > max.y) {
        throw std::invalid_argument("AABB2D: corners are out of order");
      }
    }

    [[nodiscard]] constexpr vec2<T> min() const noexcept { return min_; }
    [[nodiscard]] constexpr vec2<T> max() const noexcept { return max_; }

    [[nodiscard]] constexpr vec2<T> center() const noexcept {
      return {std::midpoint(min_.x, max_.x), std::midpoint(min_.y, max_.y)};
    }

    [[nodiscard]] constexpr bool contains(vec2<T> point) const noexcept {
      return min_.x <= point.x && point.x <= max_.x &&
             min_.y <= point.y && point.y <= max_.y;
    }

    [[nodiscard]] constexpr bool contains(const AABB2D &other) const noexcept {
      return contains(other.min_) && contains(other.max_);
    }

    [[nodiscard]] constexpr bool intersects(const AABB2D &other) const noexcept {
      return min_.x <= other.max_.x && other.min_.x <= max_.x &&
             min_.y <= other.max_.y && other.min_.y <= max_.y;
    }

    [[nodiscard]] constexpr AABB2D merged(const AABB2D &other) const {
      return {{std::min(min_.x, other.min_.x), std::min(min_.y, other.min_.y)},
              {std::max(max_.x, other.max_.x), std::max(max_.y, other.max_.y)}};
    }

    // Tight axis-aligned bounds over the full translation by delta.
    [[nodiscard]] constexpr AABB2D swept(vec2<T> delta) const {
      return merged({detail::swept_point(min_, delta),
                     detail::swept_point(max_, delta)});
    }

    [[nodiscard]] constexpr bool operator==(const AABB2D &) const = default;
  };
} // namespace maotl
