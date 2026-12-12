#pragma once
#include "MaoTL/serde/packconcepts.hpp"
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <meta>
#include <span>
#include <string>
#include <type_traits>
#include <vector>
namespace maotl {

  template <typename T>
  [[nodiscard]] std::vector<std::byte> packer(const T &obj) { // 通用的处理部分
    using Type = std::remove_cvref_t<T>;
    static_assert(
        !(std::is_pointer_v<Type> || std::is_member_pointer_v<Type> ||
          std::is_null_pointer_v<Type>),
        "this program do not support any pointers!"); // 指针不应该被序列化
                                                      // 含有指针的类不可序列化
                                                      // 嵌套塞的会被递归干掉
    if constexpr (std::is_fundamental_v<Type> ||
                  std::is_enum_v<Type>) { // 基本类型直接写入
      std::vector<std::byte> result;
      result.resize(sizeof(Type));
      std::memcpy(result.data(), &obj, sizeof(Type));
      return result;
    } else if constexpr (is_std_vector_v<Type> ||
                         is_std_span_v<Type>) { // vector/span 统一按 span 处理
      std::vector<std::byte> result;
      using elementType = std::remove_cv_t<typename Type::value_type>;
      static_assert(!(is_std_vector_v<Type> && std::same_as<elementType, bool>),
                    "std::vector<bool> is not supported!");
      static_assert(
          !(std::is_pointer_v<elementType> ||
            std::is_member_pointer_v<elementType> ||
            std::is_null_pointer_v<elementType>),
          "this program do not support any pointers!"); // 指针不应该被序列化
                                                        // 含有指针的类不可序列化
      std::span<const elementType> sp{obj};
      assert(sp.size() <= std::numeric_limits<uint32_t>::max());
      uint32_t size = static_cast<uint32_t>(sp.size());
      if (size == 0) {
        result.resize(sizeof(size));
        std::memcpy(result.data(), &size, sizeof(size));
      } else if constexpr (std::is_fundamental_v<elementType> ||
                           std::is_enum_v<elementType>) {
        result.resize(sizeof(size) + sizeof(elementType) * sp.size());
        std::memcpy(result.data(), &size, sizeof(size));
        std::memcpy(result.data() + sizeof(size), sp.data(),
                    sizeof(elementType) * sp.size());
      } else {
        result.resize(sizeof(size));
        std::memcpy(result.data(), &size, sizeof(size));
        for (const auto &i : sp) {
          result.append_range(packer(i));
        }
      }
      return result;
    } else if constexpr (std::same_as<Type, std::string>) { // string的处理
      const std::string &str = obj;
      uint32_t size = static_cast<uint32_t>(str.size());
      assert(obj.size() <= std::numeric_limits<uint32_t>::max());
      std::vector<std::byte> result;
      result.resize(sizeof(size) + size * sizeof(char));
      std::memcpy(result.data(), &size, sizeof(size));
      if (size == 0) {
        return result;
      }
      std::memcpy(result.data() + sizeof(size), str.data(),
                  size * sizeof(char));
      return result;
    }

    else if constexpr (packable<Type>) { // 自己实现了就自己玩去
      return obj.pack();
    } else {
      std::vector<std::byte> result;
      constexpr auto ctx = std::meta::access_context::unchecked();
      static constexpr auto members = std::define_static_array(
          std::meta::nonstatic_data_members_of(^^Type, ctx));
      template for (constexpr std::meta::info member :
                    members) { // 对于其他类型 递归处理
        result.append_range(packer(obj.[:member:]));
      }
      return result;
    }
  }
} // namespace maotl
