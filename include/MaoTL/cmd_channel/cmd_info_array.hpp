#pragma once
#include "MaoTL/cmd_channel/execcmd.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <meta>
#include <stdexcept>

namespace maotl::detail {
  template <std::meta::info ns> consteval auto command_types() {
    static_assert(std::meta::is_namespace(ns), "expected a command namespace");
    auto members =
        std::meta::members_of(ns, std::meta::access_context::current());
    std::erase_if(members, [](std::meta::info member) {
      return !std::meta::is_type(member) || std::meta::is_type_alias(member) ||
             !std::meta::is_class_type(member);
    });
    return std::define_static_array(members);
  }

  template <std::meta::info ns, typename... Args>
  consteval auto get_execcmd_array() {
    static constexpr auto types = command_types<ns>();
    std::array<exec_cmd_fn<Args...>, types.size()> result{};
    std::size_t index = 0;
    template for (constexpr auto member : types) {
      using Command = [:member:];
      static_assert(is_command<Command, Args...>,
                    "command must provide execcmd for the channel arguments");
      result[index++] = &exec_cmd<Command, Args...>;
    }
    return result;
  }

  template <std::meta::info ns, typename T> consteval std::size_t get_cmd_id() {
    constexpr auto types = command_types<ns>();
    constexpr auto position = std::ranges::find(types, ^^T);
    static_assert(position != types.end(),
                  "type is not in the command namespace");
    return static_cast<std::size_t>(position - types.begin());
  }

  template <std::meta::info ns, typename T>
  inline constexpr std::size_t cmdid = get_cmd_id<ns, T>();

  template <std::meta::info ns>
  consteval std::meta::info get_cmd_type(std::size_t id) {
    constexpr auto types = command_types<ns>();
    if (id >= types.size()) {
      throw std::out_of_range("invalid command id");
    }
    return types[id];
  }
} // namespace maotl::detail
