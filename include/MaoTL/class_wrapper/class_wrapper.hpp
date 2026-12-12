#pragma once
#include <concepts>
#include <cstddef>
#include <exception>
#include <memory>
#include <meta>
#include <type_traits>
#include <utility>
#include <vector>

namespace maotl {

  template <typename T, typename Derived = void> class class_wrapper;

  namespace detail {

    template <typename T>
    inline constexpr bool is_function_value =
        std::is_function_v<std::remove_pointer_t<std::remove_cvref_t<T>>>;

    consteval bool has_callable_interface(std::meta::info type) {
      using namespace std::meta;
      auto context = access_context::current();
      for (auto member : members_of(type, context)) {
        if (is_operator_function(member) &&
            operator_of(member) == op_parentheses && !is_deleted(member) &&
            !is_rvalue_reference_qualified(member))
          return true;
        if (is_operator_function_template(member) &&
            operator_of(member) == op_parentheses)
          return true;
        if (is_conversion_function(member) && !is_explicit(member) &&
            !is_deleted(member) && !is_rvalue_reference_qualified(member)) {
          auto result = remove_cvref(return_type_of(member));
          if (is_pointer_type(result))
            result = remove_pointer(result);
          if (is_function_type(result))
            return true;
        }
      }
      for (auto base : bases_of(type, context))
        if (has_callable_interface(type_of(base)))
          return true;
      return false;
    }

    consteval bool is_named_instance_function(std::meta::info member) {
      using namespace std::meta;
      return is_function(member) && has_identifier(member) &&
             !is_static_member(member) && !is_constructor(member) &&
             !is_destructor(member) && !is_operator_function(member) &&
             !is_conversion_function(member) && !is_deleted(member);
    }

    template <std::meta::info Member> consteval bool is_callable_member() {
      if constexpr (std::meta::is_function(Member)) {
        return true;
      } else {
        using MemberType = [:std::meta::type_of(Member):];
        using Value = std::remove_cvref_t<MemberType>;
        if constexpr (is_function_value<Value>)
          return true;
        else if constexpr ((std::is_class_v<Value> || std::is_union_v<Value>) &&
                           requires { sizeof(Value); })
          return has_callable_interface(^^Value);
        else
          return false;
      }
    }

    consteval auto wrapped_members(std::meta::info type,
                                   std::meta::access_context context) {
      using namespace std::meta;
      auto declared = members_of(type, context);
      std::vector<info> wrapped;
      for (auto member : nonstatic_data_members_of(type, context))
        if (has_identifier(member) && !is_bit_field(member))
          wrapped.push_back(member);
      for (auto member : declared) {
        if (!is_named_instance_function(member))
          continue;
        bool overloaded = false;
        for (auto other : declared)
          if (other != member && has_identifier(other) &&
              (is_function(other) || is_function_template(other)) &&
              identifier_of(other) == identifier_of(member)) {
            overloaded = true;
            break;
          }
        if (!overloaded)
          wrapped.push_back(member);
      }
      return wrapped;
    }

    template <typename T, typename Derived, std::meta::info Fn>
    class MethodProxy {
      using Wrapper = class_wrapper<T, Derived>;
      Wrapper *wrapper;

    public:
      explicit MethodProxy(Wrapper &wrapper)
          : wrapper(std::addressof(wrapper)) {}

      template <typename... Args>
        requires requires(T &object, Args &&...args) {
          object.[:Fn:](std::forward<Args>(args)...);
        }
      decltype(auto) operator()(Args &&...args) const {
        return wrapper->hook_receiver().Wrapper::template invoke_with_hooks<Fn>(
            std::forward<Args>(args)...);
      }
    };

    template <std::meta::info Member, typename T, typename Derived>
    decltype(auto) bind_member(class_wrapper<T, Derived> &wrapper, T &object) {
      if constexpr (is_callable_member<Member>())
        return MethodProxy<T, Derived, Member>(wrapper);
      else
        return (object.[:Member:]);
    }

    template <typename T, typename Derived> struct class_wrapper_generator {
      struct members;

      static constexpr auto wrapped = std::define_static_array(
          wrapped_members(^^T, std::meta::access_context::current()));
      using indices = std::make_index_sequence<wrapped.size()>;

      consteval {
        using namespace std::meta;
        std::vector<info> specs;
        template for (constexpr auto member : wrapped) {
          if constexpr (is_callable_member<member>()) {
            using Proxy = MethodProxy<T, Derived, member>;
            specs.push_back(
                data_member_spec(^^Proxy, {
                                              .name = identifier_of(member)}));
          } else {
            using Reference = [:type_of(member):] &;
            specs.push_back(data_member_spec(
                ^^Reference, {
                                 .name = identifier_of(member)}));
          }
        }
        define_aggregate(^^members, specs);
      }
    };

    template <typename T> struct class_wrapper_storage {
      T wrappedObject_;
    };

  } // namespace detail

  // Initialize the wrapped object before binding any of the generated members.
  template <typename T, typename Derived>
  class class_wrapper
      : private detail::class_wrapper_storage<T>,
        public detail::class_wrapper_generator<T, Derived>::members {
    template <typename, typename, std::meta::info>
    friend class detail::MethodProxy;

    decltype(auto) hook_receiver() {
      if constexpr (std::is_void_v<Derived>)
        return (*this);
      else
        return static_cast<Derived &>(*this);
    }

    template <typename Self> struct AfterCall {
      Self &wrapper;
      int exceptionCount = std::uncaught_exceptions();

      ~AfterCall() noexcept(false) {
        if (std::uncaught_exceptions() == exceptionCount)
          wrapper.afterMethodExecute();
      }
    };

    template <std::meta::info Fn, typename... Args>
    decltype(auto) invoke_with_hooks(this auto &self, Args &&...args) {
      self.beforeMethodExecute();
      // Keep the result's type and run the hook after successful return.
      AfterCall after{self};
      auto &object = static_cast<detail::class_wrapper_storage<T> &>(
                         static_cast<class_wrapper &>(self))
                         .wrappedObject_;
      return object.[:Fn:](std::forward<Args>(args)...);
    }

    template <std::size_t... I, typename... Args>
    explicit class_wrapper(std::in_place_t, std::index_sequence<I...>,
                           Args &&...args)
        : detail::class_wrapper_storage<T>{T(std::forward<Args>(args)...)},
          detail::class_wrapper_generator<T, Derived>::members{
              detail::bind_member<
                  detail::class_wrapper_generator<T, Derived>::wrapped[I]>(
                  *this, detail::class_wrapper_storage<T>::wrappedObject_)...} {
    }

  protected:
    void beforeMethodExecute() = delete;
    void afterMethodExecute() = delete;

    // The derived-aware specialization is used as a base subobject.
    ~class_wrapper()
      requires(!std::is_void_v<Derived>)
    = default;

  public:
    class_wrapper()
      requires std::default_initializable<T>
        : class_wrapper(
              std::in_place,
              typename detail::class_wrapper_generator<T, Derived>::indices{}) {
    }

    template <typename Source>
      requires std::constructible_from<T, Source &&>
    explicit class_wrapper(Source &&object)
        : class_wrapper(
              std::in_place,
              typename detail::class_wrapper_generator<T, Derived>::indices{},
              std::forward<Source>(object)) {}

    ~class_wrapper()
      requires std::is_void_v<Derived>
    = default;

    class_wrapper(const class_wrapper &other)
      requires std::is_copy_constructible_v<T>
        : class_wrapper(
              static_cast<const detail::class_wrapper_storage<T> &>(other)
                  .wrappedObject_) {}

    class_wrapper(class_wrapper &&other)
      requires std::is_move_constructible_v<T>
        : class_wrapper(
              std::move(static_cast<detail::class_wrapper_storage<T> &>(other)
                            .wrappedObject_)) {}

    // Assignment updates the owned object while keeping the established
    // bindings.
    class_wrapper &operator=(const class_wrapper &other)
      requires std::is_copy_assignable_v<T>
    {
      static_cast<detail::class_wrapper_storage<T> &>(*this).wrappedObject_ =
          static_cast<const detail::class_wrapper_storage<T> &>(other)
              .wrappedObject_;
      return *this;
    }

    class_wrapper &operator=(class_wrapper &&other)
      requires std::is_move_assignable_v<T>
    {
      static_cast<detail::class_wrapper_storage<T> &>(*this).wrappedObject_ =
          std::move(static_cast<detail::class_wrapper_storage<T> &>(other)
                        .wrappedObject_);
      return *this;
    }
  };

  template <typename T>
  class_wrapper(T &&) -> class_wrapper<std::remove_cvref_t<T>>;

} // namespace maotl
