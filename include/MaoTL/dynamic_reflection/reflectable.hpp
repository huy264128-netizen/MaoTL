#pragma once

#include "MaoTL/dynamic_reflection/detail/generator.hpp"

#include <array>
#include <concepts>
#include <cstddef>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>

namespace maotl {
  template <typename T, detail::reflectable_name Name =
                            detail::default_reflectable_name<T>()>
  class reflectable : private detail::class_wrapper_storage<T>,
                      public detail::reflectable_generator<T>::Members {
    using Storage = detail::class_wrapper_storage<T>;
    using Generator = detail::reflectable_generator<T>;
    using Members = typename Generator::Members;

    template <std::size_t... I, typename... Args>
    explicit reflectable(std::index_sequence<I...>, Args &&...args)
        : Storage{T(std::forward<Args>(args)...)},
          Members{detail::bind_reflected_member<T, Generator::wrapped[I]>(
              Storage::wrappedObject_)...} {
      (void)&reflection_info;
    }

    static dynamic_reflection_info make_reflection_info() {
      using enum detail::reflected_member_kind;
      static constexpr std::array<detail::entry_table, 4> tables{
          Generator::template table<non_static_method>,
          Generator::template table<static_method>,
          Generator::template table<non_static_field>,
          Generator::template table<static_field>};
      constexpr auto size = tables[0].size() + tables[1].size() +
                            tables[2].size() + tables[3].size();
      static constexpr auto entries = [] {
        std::array<const dynamic_reflection_entry *, size> result{};
        detail::sort_entries(result, tables);
        return result;
      }();
      static constexpr auto grouped = [] {
        std::array<detail::entry_group, size> result{};
        auto count = detail::group_entries(entries, result);
        return std::pair{result, count};
      }();

      const auto &[groups, count] = grouped;
      return dynamic_reflection_info(tables, std::span(groups).first(count),
                                     class_name);
    }

  public:
    static constexpr std::string_view class_name = Name.view();
    static_assert(!class_name.empty() &&
                  class_name.find('\0') == std::string_view::npos);

    static inline const dynamic_reflection_info reflection_info =
        make_reflection_info();

    reflectable()
      requires std::default_initializable<T>
        : reflectable(typename Generator::indices{}) {}

    template <typename Source>
      requires(!std::same_as<std::remove_cvref_t<Source>, reflectable> &&
               std::constructible_from<T, Source &&>)
    explicit reflectable(Source &&source)
        : reflectable(typename Generator::indices{},
                      std::forward<Source>(source)) {}

    reflectable(const reflectable &other)
      requires std::is_copy_constructible_v<T>
        : reflectable(typename Generator::indices{}, other.wrapped_object()) {}

    reflectable(reflectable &&other)
      requires std::is_move_constructible_v<T>
        : reflectable(typename Generator::indices{},
                      std::move(other.wrapped_object())) {}

    reflectable &operator=(const reflectable &other)
      requires std::is_copy_assignable_v<T>
    {
      wrapped_object() = other.wrapped_object();
      return *this;
    }

    reflectable &operator=(reflectable &&other)
      requires std::is_move_assignable_v<T>
    {
      wrapped_object() = std::move(other.wrapped_object());
      return *this;
    }

    T &wrapped_object() noexcept { return Storage::wrappedObject_; }
    const T &wrapped_object() const noexcept { return Storage::wrappedObject_; }
  };

  template <typename T>
  reflectable(T &&) -> reflectable<std::remove_cvref_t<T>>;
} // namespace maotl
