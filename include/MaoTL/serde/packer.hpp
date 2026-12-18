#pragma once
#include "MaoTL/serde/packconcepts.hpp"
#include <concepts>
#include <cstddef>
#include <cstring>
#include <limits>
#include <meta>
#include <span>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>
namespace maotl {
  namespace detail {
    inline serde_length_type serde_wire_count(std::size_t count) {
      if (count > std::numeric_limits<serde_length_type>::max()) {
        throw std::length_error("serde: element count exceeds uint64_t");
      }
      return static_cast<serde_length_type>(count);
    }

    inline std::vector<std::byte> pack_serde_bytes(const void *data,
                                                  serde_length_type count,
                                                  std::size_t element_size) {
      std::vector<std::byte> result;
      if (result.max_size() < sizeof(count) ||
          count > (result.max_size() - sizeof(count)) / element_size) {
        throw std::length_error("serde: packed data exceeds max_size");
      }
      const std::size_t bytes = static_cast<std::size_t>(count) * element_size;
      result.resize(sizeof(count) + bytes);
      std::memcpy(result.data(), &count, sizeof(count));
      if (bytes != 0) {
        std::memcpy(result.data() + sizeof(count), data, bytes);
      }
      return result;
    }
  } // namespace detail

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
      const auto size = detail::serde_wire_count(sp.size());
      if constexpr (std::is_fundamental_v<elementType> ||
                    std::is_enum_v<elementType>) {
        return detail::pack_serde_bytes(sp.data(), size, sizeof(elementType));
      } else {
        auto result = packer(size);
        for (const auto &i : sp) {
          result.append_range(packer(i));
        }
        return result;
      }
    } else if constexpr (std::same_as<Type, std::string>) { // string的处理
      return detail::pack_serde_bytes(
          obj.data(), detail::serde_wire_count(obj.size()), sizeof(char));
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
