#pragma once

#include "MaoTL/dynamic_reflection/reflectable.h"

#include <algorithm>
#include <array>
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
  } // namespace detail
} // namespace maotl
