#pragma once

#include <algorithm>
#include <cmath>
#include <concepts>
#include <stdexcept>
#include <type_traits>

namespace maotl {
  namespace detail {
    template <typename T>
    concept vec2_scalar =
        (std::integral<T> || std::floating_point<T>) &&
        std::same_as<T, std::remove_cv_t<T>> && !std::same_as<T, bool>;
  } // namespace detail

  template <detail::vec2_scalar T> struct vec2 {
    using length_type = std::conditional_t<std::integral<T>, double, T>;

    T x{};
    T y{};

    [[nodiscard]] constexpr bool operator==(const vec2 &) const = default;

    // Non-mutating arithmetic follows the built-in numeric promotions.
    template <detail::vec2_scalar U>
    [[nodiscard]] constexpr auto operator+(vec2<U> rhs) const noexcept {
      return vec2<decltype(x + rhs.x)>{x + rhs.x, y + rhs.y};
    }

    template <detail::vec2_scalar U>
    [[nodiscard]] constexpr auto operator-(vec2<U> rhs) const noexcept {
      return vec2<decltype(x - rhs.x)>{x - rhs.x, y - rhs.y};
    }

    [[nodiscard]] constexpr auto operator-() const noexcept
      requires(!std::unsigned_integral<T>)
    {
      return vec2<decltype(-x)>{-x, -y};
    }

    constexpr vec2 &operator+=(vec2 rhs) noexcept {
      x += rhs.x;
      y += rhs.y;
      return *this;
    }

    constexpr vec2 &operator-=(vec2 rhs) noexcept {
      x -= rhs.x;
      y -= rhs.y;
      return *this;
    }

    template <detail::vec2_scalar U>
    [[nodiscard]] constexpr auto operator*(U scalar) const noexcept {
      return vec2<decltype(x * scalar)>{x * scalar, y * scalar};
    }

    template <detail::vec2_scalar U>
    [[nodiscard]] constexpr auto operator*(vec2<U> rhs) const noexcept {
      return cross(rhs);
    }

    template <detail::vec2_scalar U>
    [[nodiscard]] constexpr auto operator/(U scalar) const {
      if (scalar == U{}) {
        throw std::domain_error("vec2: division by zero");
      }
      return vec2<decltype(x / scalar)>{x / scalar, y / scalar};
    }

    template <detail::vec2_scalar U>
      requires(std::floating_point<T> || std::integral<U>)
    constexpr vec2 &operator*=(U scalar) noexcept {
      x *= scalar;
      y *= scalar;
      return *this;
    }

    template <detail::vec2_scalar U>
      requires(std::floating_point<T> || std::integral<U>)
    constexpr vec2 &operator/=(U scalar) {
      const auto result = *this / scalar;
      x = static_cast<T>(result.x);
      y = static_cast<T>(result.y);
      return *this;
    }

    template <detail::vec2_scalar U>
    [[nodiscard]] constexpr auto dot(vec2<U> rhs) const noexcept {
      return x * rhs.x + y * rhs.y;
    }

    template <detail::vec2_scalar U>
    [[nodiscard]] constexpr auto cross(vec2<U> rhs) const noexcept {
      return x * rhs.y - y * rhs.x;
    }

    [[nodiscard]] constexpr auto perpendicular() const noexcept
      requires(!std::unsigned_integral<T>)
    {
      return vec2<decltype(-y)>{-y, x};
    }

    [[nodiscard]] constexpr auto length_squared() const noexcept {
      return dot(*this);
    }

    [[nodiscard]] constexpr length_type length() const noexcept {
      return std::hypot(static_cast<length_type>(x),
                        static_cast<length_type>(y));
    }

    [[nodiscard]] constexpr vec2<length_type> normalized() const {
      const auto vx = static_cast<length_type>(x);
      const auto vy = static_cast<length_type>(y);
      if (!std::isfinite(vx) || !std::isfinite(vy)) {
        throw std::domain_error("vec2: cannot normalize non-finite components");
      }
      const auto scale = std::max(std::abs(vx), std::abs(vy));
      if (scale == length_type{}) {
        throw std::domain_error("vec2: cannot normalize a zero vector");
      }
      // Scale before computing the norm to handle very large and small values.
      const vec2<length_type> scaled{vx / scale, vy / scale};
      return scaled / scaled.length();
    }
  };

  template <detail::vec2_scalar T, detail::vec2_scalar U>
  [[nodiscard]] constexpr auto operator*(T scalar, vec2<U> value) noexcept {
    return value * scalar;
  }
} // namespace maotl
