#pragma once
#include "MaoTL/class_wrapper/class_wrapper.hpp"
#include "MaoTL/dynamic_reflection/reflectable.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <memory>
#include <meta>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <typeinfo>
#include <unordered_map>
#include <utility>
#include <vector>

namespace maotl {
  std::vector<std::string_view> get_reflectable_names();
  const dynamic_reflection_info *get_reflectable_info(std::string_view name);
  const dynamic_reflection_info *find_reflectable(std::string_view name);

  namespace detail {
    template <std::size_t N> struct reflectable_name {
      char value[N]{};

      constexpr reflectable_name(const char (&name)[N]) {
        std::copy_n(name, N, value);
      }

      constexpr explicit reflectable_name(std::string_view name) {
        std::copy(name.begin(), name.end(), value);
      }

      constexpr std::string_view view() const { return {value, N - 1}; }
    };

    template <typename T> consteval auto default_reflectable_name() {
      constexpr auto name = std::meta::display_string_of(^^T);
      return reflectable_name<name.size() + 1>(name);
    }

    void register_reflectable(std::string_view name,
                              const dynamic_reflection_info &info);

    template <typename T> struct reflectable_generator;

    struct method_access;
  } // namespace detail

  class dynamic_reflection_entry {
    friend struct detail::method_access;
    using erased_address = void (*)();
    // Defer the pointer cast so the table itself can be constant-initialized.
    erased_address (*address_)();
    bool (*set_override_)(erased_address, void *);
    void *slot_;

  public:
    std::string_view name;
    const std::type_info &type;

    constexpr dynamic_reflection_entry(std::string_view name,
                                       const std::type_info &type,
                                       erased_address (*address)(),
                                       bool (*set_override)(erased_address,
                                                            void *) = nullptr,
                                       void *slot = nullptr)
        : address_(address), set_override_(set_override), slot_(slot),
          name(name), type(type) {}

    // Use the entry point's function type, including the receiver if required.
    template <typename Signature>
      requires std::is_function_v<Signature>
    Signature *target() const noexcept {
      if (type != typeid(Signature *))
        return nullptr;
      return reinterpret_cast<Signature *>(address_());
    }
  };

  namespace detail {
    using entry_table = std::span<const dynamic_reflection_entry>;
    using entry_group = std::span<const dynamic_reflection_entry *const>;

    constexpr void
    sort_entries(std::span<const dynamic_reflection_entry *> entries,
                 const std::array<entry_table, 4> &tables) {
      std::size_t index = 0;
      for (auto table : tables)
        for (const auto &entry : table)
          entries[index++] = &entry;

      // Preserve declaration order within each table's overload sets.
      std::stable_sort(entries.begin(), entries.end(), [](auto lhs, auto rhs) {
        return lhs->name < rhs->name;
      });
    }

    constexpr std::size_t group_entries(entry_group entries,
                                        std::span<entry_group> groups) {
      std::size_t count = 0;
      while (!entries.empty()) {
        std::size_t length = 1;
        while (length < entries.size() &&
               entries[length]->name == entries.front()->name)
          ++length;
        groups[count++] = entries.first(length);
        entries = entries.subspan(length);
      }
      return count;
    }
  } // namespace detail

  namespace detail {
    struct method_access {
      static const dynamic_reflection_entry *
      find(const std::string &name, const dynamic_reflection_info &info,
           const std::type_info *signature);

      static void *slot(const dynamic_reflection_entry &entry) {
        return entry.slot_;
      }

      static bool update(const dynamic_reflection_entry *entry,
                         void (*replacement)(), void *previous = nullptr) {
        if (!entry || (replacement && entry->address_() == replacement))
          return false;
        return entry->set_override_(replacement, previous);
      }
    };
  } // namespace detail

  struct dynamic_reflection_info {
    std::size_t non_static_method_count;
    std::size_t static_method_count;
    std::size_t non_static_field_count;
    std::size_t static_field_count;
    std::span<const dynamic_reflection_entry> non_static_methods;
    std::span<const dynamic_reflection_entry> static_methods;
    std::span<const dynamic_reflection_entry> non_static_fields;
    std::span<const dynamic_reflection_entry> static_fields;

    // Manually supplied tables can have sizes known only at runtime.
    dynamic_reflection_info(detail::entry_table methods,
                            detail::entry_table static_methods,
                            detail::entry_table fields,
                            detail::entry_table static_fields)
        : dynamic_reflection_info(
              std::array{methods, static_methods, fields, static_fields}) {
      const auto size = methods.size() + static_methods.size() + fields.size() +
                        static_fields.size();
      if (size == 0)
        return;
      owned_entries_ =
          std::make_shared<const dynamic_reflection_entry *[]>(size);
      owned_groups_ = std::make_shared<detail::entry_group[]>(size);
      std::span entries(owned_entries_.get(), size);
      std::span groups(owned_groups_.get(), size);
      detail::sort_entries(entries,
                           {methods, static_methods, fields, static_fields});
      index_groups(groups.first(detail::group_entries(entries, groups)));
    }

    detail::entry_group find(const std::string &name) const {
      auto found = name_index_.find(name);
      if (found == name_index_.end())
        return {};
      return by_name_[found->second];
    }

    template <typename Signature>
      requires std::is_function_v<Signature>
    bool replace_method(const std::string &name, Signature *replacement) const {
      if (!replacement)
        return false;
      auto entry =
          detail::method_access::find(name, *this, &typeid(Signature *));
      return detail::method_access::update(
          entry, reinterpret_cast<void (*)()>(replacement));
    }

    template <typename Signature>
      requires std::is_function_v<Signature>
    bool restore_method(const std::string &name) const {
      auto entry =
          detail::method_access::find(name, *this, &typeid(Signature *));
      return detail::method_access::update(entry, nullptr);
    }

  private:
    template <typename, detail::reflectable_name> friend class reflectable;
    template <typename> friend struct detail::reflectable_generator;

    // Copies and manually assembled views of the same type share the lock.
    template <typename T> static inline std::mutex method_mutex_;

    template <typename T, typename Slot>
    static bool set_override(void (*replacement)(), void *previous) {
      std::lock_guard lock(method_mutex_<T>);
      return Slot::update(replacement, previous);
    }

    explicit dynamic_reflection_info(
        const std::array<detail::entry_table, 4> &tables)
        : non_static_method_count(tables[0].size()),
          static_method_count(tables[1].size()),
          non_static_field_count(tables[2].size()),
          static_field_count(tables[3].size()), non_static_methods(tables[0]),
          static_methods(tables[1]), non_static_fields(tables[2]),
          static_fields(tables[3]) {}

    dynamic_reflection_info(const std::array<detail::entry_table, 4> &tables,
                            std::span<const detail::entry_group> groups,
                            std::string_view name)
        : dynamic_reflection_info(tables) {
      index_groups(groups);
      detail::register_reflectable(name, *this);
    }

    void index_groups(std::span<const detail::entry_group> groups) {
      by_name_ = groups;
      name_index_.reserve(groups.size());
      for (std::size_t i = 0; i < groups.size(); ++i)
        name_index_.emplace(std::string(groups[i].front()->name), i);
    }

    std::unordered_map<std::string, std::size_t> name_index_;
    std::span<const detail::entry_group> by_name_;
    std::shared_ptr<const dynamic_reflection_entry *[]> owned_entries_;
    std::shared_ptr<detail::entry_group[]> owned_groups_;
  };

  namespace detail {
    inline const dynamic_reflection_entry *
    method_access::find(const std::string &name,
                        const dynamic_reflection_info &info,
                        const std::type_info *signature) {
      const dynamic_reflection_entry *match = nullptr;
      for (auto entry : info.find(name)) {
        if (!entry->set_override_ || (signature && entry->type != *signature))
          continue;
        if (match)
          return nullptr;
        match = entry;
      }
      return match;
    }

    enum class reflected_member_kind {
      non_static_method,
      static_method,
      non_static_field,
      static_field
    };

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
