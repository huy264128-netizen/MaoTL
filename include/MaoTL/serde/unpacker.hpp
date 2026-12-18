#pragma once
#include "MaoTL/serde/packconcepts.hpp"
#include <concepts>
#include <cstddef>
#include <cstring>
#include <meta>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
namespace maotl {
  namespace detail {
    inline std::size_t serde_payload_size(std::size_t remaining,
                                          serde_length_type count,
                                          std::size_t element_size) {
      if (count > remaining / element_size) {
        throw std::out_of_range("serde: truncated input");
      }
      return static_cast<std::size_t>(count) * element_size;
    }
  } // namespace detail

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
    if (start > rawdata.size()) {
      throw std::out_of_range("serde: start offset exceeds input size");
    }
    if constexpr (std::is_fundamental_v<Type> || std::is_enum_v<Type>) {
      if (sizeof(Type) > rawdata.size() - start) {
        throw std::out_of_range("serde: truncated input");
      }
      Type result;
      std::memcpy(&result, rawdata.data() + start, sizeof(Type));
      return {result, start + sizeof(Type)};
    } else if constexpr (is_std_span_v<Type>) {
      static_assert(
          !is_std_span_v<Type>,
          "std::span is a non-owning view and cannot be unpacked directly; "
          "unpack into std::vector instead!");
    } else if constexpr (is_std_vector_v<Type>) { // 处理vector
      const auto [size, payload_start] =
          unpacker<detail::serde_length_type>(rawdata, start);
      start = payload_start;
      using elementType = Type::value_type;
      static_assert(!std::same_as<elementType, bool>,
                    "std::vector<bool> is not supported!");
      static_assert(
          !(std::is_pointer_v<elementType> ||
            std::is_member_pointer_v<elementType> ||
            std::is_null_pointer_v<elementType>),
          "this program do not support any pointers!"); // 指针不应该被序列化
      Type vec;
      if constexpr (std::is_fundamental_v<elementType> ||
                    std::is_enum_v<elementType>) {
        const auto bytes = detail::serde_payload_size(
            rawdata.size() - start, size, sizeof(elementType));
        if (size > vec.max_size()) {
          throw std::length_error("serde: vector size exceeds max_size");
        }
        vec.resize(static_cast<typename Type::size_type>(size));
        if (bytes != 0) {
          std::memcpy(vec.data(), rawdata.data() + start, bytes);
        }
        start += bytes;
      } else {
        if (size > vec.max_size()) {
          throw std::length_error("serde: vector size exceeds max_size");
        }
        // 可变长度元素逐个解包，避免按输入声明的数量预分配。
        for (detail::serde_length_type i = 0; i < size; ++i) {
          auto [res, newstart] = unpacker<elementType>(rawdata, start);
          vec.push_back(std::move(res));
          start = newstart;
        }
      }
      return {std::move(vec), start};
    } else if constexpr (std::is_same_v<Type, std::string>) { // string 处理
      const auto [size, payload_start] =
          unpacker<detail::serde_length_type>(rawdata, start);
      const auto bytes = detail::serde_payload_size(
          rawdata.size() - payload_start, size, sizeof(char));
      std::string str;
      if (size > str.max_size()) {
        throw std::length_error("serde: string size exceeds max_size");
      }
      str.resize(static_cast<std::string::size_type>(size));
      if (bytes != 0) {
        std::memcpy(str.data(), rawdata.data() + payload_start, bytes);
      }
      return {std::move(str), payload_start + bytes};
    } else if constexpr (packable<Type>) {
      auto result = Type::unpack(rawdata, start);
      if (result.second < start || result.second > rawdata.size()) {
        throw std::out_of_range("serde: custom unpack returned invalid offset");
      }
      return result;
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
