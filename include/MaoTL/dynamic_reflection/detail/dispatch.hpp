#pragma once

#include "MaoTL/class_wrapper/class_wrapper.hpp"

#include <atomic>
#include <cstddef>
#include <memory>
#include <meta>
#include <type_traits>
#include <utility>

namespace maotl {
  namespace detail {
    template <std::meta::info Method>
    inline constexpr auto reflected_parameters =
        std::define_static_array(std::meta::parameters_of(Method));

    template <std::meta::info Method>
    inline constexpr bool has_explicit_receiver =
        !reflected_parameters<Method>.empty() &&
        std::meta::is_explicit_object_parameter(
            reflected_parameters<Method>.front());

    template <std::meta::info Method, typename T>
    consteval auto receiver_type() {
      using namespace std::meta;
      if constexpr (has_explicit_receiver<Method>) {
        return type_of(reflected_parameters<Method>.front());
      } else {
        using Const = std::conditional_t<is_const(Method), const T, T>;
        using Qualified =
            std::conditional_t<is_volatile(Method), volatile Const, Const>;
        using Receiver =
            std::conditional_t<is_rvalue_reference_qualified(Method),
                               Qualified &&, Qualified &>;
        return ^^Receiver;
      }
    }

    template <std::meta::info Method, typename T, typename... Args>
    consteval auto functional_method_call() {
      using namespace std::meta;
      if constexpr (is_static_member(Method)) {
        if constexpr (requires(Args &&...args) {
                        [:Method:](std::forward<Args>(args)...);
                      }) {
          return +[](Args... args) -> decltype(auto) {
            return [:Method:](std::forward<Args>(args)...);
          };
        }
      } else {
        using Receiver = [:receiver_type<Method, T>():];
        if constexpr (requires(Receiver &&object, Args &&...args) {
                        std::forward<Receiver>(object).[:Method:](
                            std::forward<Args>(args)...);
                      }) {
          return +[](Receiver object, Args... args) -> decltype(auto) {
            return std::forward<Receiver>(object).[:Method:](
                std::forward<Args>(args)...);
          };
        }
      }
    }

    template <typename T, std::meta::info Member>
    consteval auto reflection_address() {
      using namespace std::meta;
      if constexpr (is_function(Member)) {
        constexpr std::size_t offset = has_explicit_receiver<Member>;
        return []<std::size_t... I>(std::index_sequence<I...>) {
          return functional_method_call<
              Member, T, typename
              [:type_of(reflected_parameters<Member>[I + offset]):]...>();
        }(std::make_index_sequence<reflected_parameters<Member>.size() -
                                   offset>{});
      } else if constexpr (is_static_member(Member)) {
        using Field = [:type_of(Member):];
        return +[]() -> Field & { return [:Member:]; };
      } else {
        return +[](T &object) -> decltype(auto) { return (object.[:Member:]); };
      }
    }

    template <typename T, std::meta::info Method,
              typename Pointer = decltype(reflection_address<T, Method>())>
    struct method_slot;

    template <typename T, std::meta::info Method, typename Result,
              typename... Args>
    struct method_slot<T, Method, Result (*)(Args...)> {
      using Pointer = Result (*)(Args...);
      using AtomicPointer = std::atomic_ref<Pointer>;
      static constexpr Pointer original = reflection_address<T, Method>();
      alignas(AtomicPointer::required_alignment) static inline constinit Pointer
          current = original;

      static Result dispatch(Args... args) {
        auto fn = AtomicPointer(current).load(std::memory_order_acquire);
        return fn(std::forward<Args>(args)...);
      }

      // Writers hold the type's mutex. Publish the predecessor before the hook.
      static bool update(void (*replacement)(), void *previous) {
        auto slot = AtomicPointer(current);
        auto active = slot.load(std::memory_order_acquire);
        if (!replacement) {
          if (active == original)
            return false;
          slot.store(original, std::memory_order_release);
          return true;
        }

        auto next = reinterpret_cast<Pointer>(replacement);
        if (previous == &current || next == active || next == original)
          return false;
        if (previous)
          AtomicPointer(*static_cast<Pointer *>(previous))
              .store(active, std::memory_order_release);
        slot.store(next, std::memory_order_release);
        return true;
      }
    };

    template <typename T, std::meta::info Member>
    inline constexpr auto reflected_address = [] {
      if constexpr (std::meta::is_function(Member))
        return &method_slot<T, Member>::dispatch;
      else
        return reflection_address<T, Member>();
    }();

    template <typename T, std::meta::info Field>
    decltype(auto) access_reflected_field(T &object) {
      if constexpr (std::meta::is_static_member(Field))
        return reflected_address<T, Field>();
      else
        return reflected_address<T, Field>(object);
    }

    template <typename T, std::meta::info Field>
    struct reflected_callable_field_proxy {
      T *object;

      template <typename... Args>
        requires requires(T &instance, Args &&...args) {
          access_reflected_field<T, Field>(instance)(
              std::forward<Args>(args)...);
        }
      decltype(auto) operator()(Args &&...args) const {
        return access_reflected_field<T, Field>(*object)(
            std::forward<Args>(args)...);
      }
    };

    template <typename T, std::meta::info Method>
    struct reflected_method_proxy {
      T *object;

      template <typename... Args>
        requires requires(T &instance, Args &&...args) {
          reflected_address<T, Method>(instance, std::forward<Args>(args)...);
        }
      decltype(auto) operator()(Args &&...args) const & {
        return reflected_address<T, Method>(*object,
                                            std::forward<Args>(args)...);
      }

      template <typename... Args>
        requires requires(T &&instance, Args &&...args) {
          reflected_address<T, Method>(std::move(instance),
                                       std::forward<Args>(args)...);
        } && (std::meta::is_rvalue_reference_type(receiver_type<Method, T>()))
      decltype(auto) operator()(Args &&...args) && {
        return reflected_address<T, Method>(std::move(*object),
                                            std::forward<Args>(args)...);
      }
    };

    template <typename T, std::meta::info Member>
    decltype(auto) bind_reflected_member(T &object) {
      using namespace std::meta;
      if constexpr (is_function(Member) && !is_static_member(Member))
        return reflected_method_proxy<T, Member>{std::addressof(object)};
      else if constexpr (is_function(Member))
        return reflected_address<T, Member>;
      else if constexpr (is_callable_member<Member>())
        return reflected_callable_field_proxy<T, Member>{
            std::addressof(object)};
      else
        return access_reflected_field<T, Member>(object);
    }
  } // namespace detail
} // namespace maotl
