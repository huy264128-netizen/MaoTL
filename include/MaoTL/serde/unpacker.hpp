#pragma once
#include "MaoTL/serde/packconcepts.hpp"
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <meta>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
namespace maotl {
  template <typename T>
  [[nodiscard]] std::pair<std::remove_cvref_t<T>, std::size_t>
  unpacker(std::span<const std::byte> rawdata, std::size_t start = 0) {
    using Type = std::remove_cvref_t<T>;
    static_assert(
        !(std::is_pointer_v<Type> || std::is_member_pointer_v<Type> ||
          std::is_null_pointer_v<Type>),
        "this program do not support any pointers!"); // 指针不应该被序列化
    // 含有指针的类不可序列化
    // 嵌套塞的会被递归干掉
    if constexpr (std::is_fundamental_v<Type> || std::is_enum_v<Type>) {
      Type result;
      std::memcpy(&result, rawdata.data() + start, sizeof(Type));
      return {result, start + sizeof(Type)};
    } else if constexpr (is_std_span_v<Type>) {
      static_assert(
          !is_std_span_v<Type>,
          "std::span is a non-owning view and cannot be unpacked directly; "
          "unpack into std::vector instead!");
    } else if constexpr (is_std_vector_v<Type>) { // 处理vector
      uint32_t size;
      std::memcpy(&size, rawdata.data() + start, sizeof(uint32_t));
      start += sizeof(size);
      using elementType = Type::value_type;
      static_assert(!std::same_as<elementType, bool>,
                    "std::vector<bool> is not supported!");
      static_assert(
          !(std::is_pointer_v<elementType> ||
            std::is_member_pointer_v<elementType> ||
            std::is_null_pointer_v<elementType>),
          "this program do not support any pointers!"); // 指针不应该被序列化
      Type vec(size);
      if constexpr (std::is_fundamental_v<elementType> ||
                    std::is_enum_v<elementType>) {
        if (size > 0) {
          std::memcpy(vec.data(), rawdata.data() + start,
                      size * sizeof(elementType));
          start += size * sizeof(elementType);
        }
      } else {
        for (uint32_t i = 0; i < size; i++) {
          auto [res, newstart] = unpacker<elementType>(rawdata, start);
          vec[i] = std::move(res);
          start = newstart;
        }
      }
      return {std::move(vec), start};
    } else if constexpr (std::is_same_v<Type, std::string>) { // string 处理
      uint32_t size;
      std::memcpy(&size, rawdata.data() + start, sizeof(uint32_t));
      start += sizeof(size);
      std::string str;
      str.resize(size);
      if (size > 0) {
        std::memcpy(str.data(), rawdata.data() + start, size * sizeof(char));
      }
      return {std::move(str), start + size * sizeof(char)};
    } else if constexpr (packable<Type>) {
      return Type::unpack(rawdata, start);
    } else {
      Type result;
      constexpr auto ctx = std::meta::access_context::unchecked();
      static constexpr auto members = std::define_static_array(
          std::meta::nonstatic_data_members_of(^^Type, ctx));
      template for (constexpr std::meta::info member :
                    members) { // 对于其他类型 递归处理
        using memberType = [:std::meta::type_of(member):];
        auto [res, newstart] = unpacker<memberType>(rawdata, start);
        result.[:member:] = std::move(res);
        start = newstart;
      }
      return {std::move(result), start};
    }
  }
} // namespace maotl
