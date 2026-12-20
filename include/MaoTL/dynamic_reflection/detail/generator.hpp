#pragma once

#include "MaoTL/dynamic_reflection/detail/dispatch.hpp"
#include "MaoTL/dynamic_reflection/reflection_info.hpp"

#include <array>
#include <cstddef>
#include <meta>
#include <type_traits>
#include <typeinfo>
#include <utility>
#include <vector>

namespace maotl {
  namespace detail {
    enum class reflected_member_kind {
      non_static_method,
      static_method,
      non_static_field,
      static_field
    };

    template <typename T> struct reflectable_generator {
      struct Members;

      static constexpr auto declared = std::define_static_array(
          std::meta::members_of(^^T, std::meta::access_context::current()));

      static consteval auto select(reflected_member_kind kind) {
        using namespace std::meta;
        using enum reflected_member_kind;
        std::vector<info> selected;
        template for (constexpr auto member : declared) {
          if constexpr (has_identifier(member)) {
            constexpr bool is_static = is_static_member(member);
            if constexpr (is_function(member)) {
              if constexpr ((is_static || is_named_instance_function(member)) &&
                            !is_operator_function(member) &&
                            !is_deleted(member) &&
                            !is_vararg_function(member)) {
                // An immediate function cannot provide a runtime entry point.
                if constexpr (requires {
                                typename std::integral_constant<
                                    decltype(reflection_address<T, member>()),
                                    reflection_address<T, member>()>;
                              }) {
                  if (kind == (is_static ? static_method : non_static_method))
                    selected.push_back(member);
                }
              }
            } else if constexpr (is_nonstatic_data_member(member) ||
                                 (is_static && is_variable(member))) {
              // GCC 16 loses the lvalue in a dependent static-reference splice.
              if constexpr (is_static && is_reference_type(type_of(member)))
                continue;
              if (!is_bit_field(member) &&
                  kind == (is_static ? static_field : non_static_field))
                selected.push_back(member);
            }
          }
        }
        return selected;
      }

      static consteval auto bindings() {
        using namespace std::meta;
        using enum reflected_member_kind;
        auto bound = select(non_static_field);
        bound.append_range(select(static_field));
        for (auto kind : {non_static_method, static_method}) {
          for (auto method : select(kind)) {
            bool overloaded = false;
            for (auto other : declared)
              if (other != method && has_identifier(other) &&
                  (is_function(other) || is_function_template(other)) &&
                  identifier_of(other) == identifier_of(method)) {
                overloaded = true;
                break;
              }
            if (!overloaded)
              bound.push_back(method);
          }
        }
        return bound;
      }

      static constexpr auto wrapped = std::define_static_array(bindings());
      using indices = std::make_index_sequence<wrapped.size()>;

      consteval {
        using namespace std::meta;
        std::vector<info> specs;
        template for (constexpr auto member : wrapped) {
          using Binding =
              decltype(bind_reflected_member<T, member>(std::declval<T &>()));
          specs.push_back(
              data_member_spec(^^Binding, {
                                              .name = identifier_of(member)}));
        }
        define_aggregate(^^Members, specs);
      }

      template <std::meta::info Member>
      static consteval dynamic_reflection_entry make_entry() {
        auto address = +[] {
          return reinterpret_cast<void (*)()>(reflected_address<T, Member>);
        };
        auto name = std::meta::identifier_of(Member);
        const auto &type = typeid(decltype(reflected_address<T, Member>));
        if constexpr (std::meta::is_function(Member)) {
          using Slot = method_slot<T, Member>;
          return {name, type, address,
                  &dynamic_reflection_info::set_override<T, Slot>,
                  &Slot::current};
        } else
          return {name, type, address};
      }

      template <reflected_member_kind Kind> static consteval auto make_table() {
        static constexpr auto selected = std::define_static_array(select(Kind));
        return []<std::size_t... I>(std::index_sequence<I...>) {
          return std::array<dynamic_reflection_entry, sizeof...(I)>{
              make_entry<selected[I]>()...};
        }(std::make_index_sequence<selected.size()>{});
      }

      template <reflected_member_kind Kind>
      static constexpr auto table = make_table<Kind>();
    };
  } // namespace detail
} // namespace maotl
