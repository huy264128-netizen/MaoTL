#include "MaoTL/dynamic_reflection/reflection_info.hpp"

#include <cassert>
#include <map>

namespace maotl::detail {

  static auto &registry() {
    struct ReflectionRegistry {
      std::mutex mutex;
      std::map<std::string, const maotl_dynamic_reflection_info *, std::less<>>
          classes;
    };

    static ReflectionRegistry instance;
    return instance;
  }

  static const dynamic_reflection_entry *
  find_method(const char *name,
              const maotl_dynamic_reflection_info *info) noexcept {
    if (!name || !info)
      return nullptr;
    try {
      return method_access::find(name, *info, nullptr);
    } catch (...) {
      return nullptr;
    }
  }

  static bool update_method(const char *name,
                            const maotl_dynamic_reflection_info *info,
                            void *replacement,
                            void *previous = nullptr) noexcept {
    try {
      return method_access::update(find_method(name, info),
                                   reinterpret_cast<void (*)()>(replacement),
                                   previous);
    } catch (...) {
      // Report locking or allocation failures without unwinding through C.
      return false;
    }
  }

  void register_reflectable(std::string_view name,
                            const dynamic_reflection_info &info) {
    auto &state = registry();
    std::lock_guard lock(state.mutex);
    auto [entry, inserted] =
        state.classes.try_emplace(std::string(name), &info);
    assert((inserted || entry->second == &info) &&
           "Duplicate reflectable class name");
    if (!inserted && entry->second != &info)
      entry->second = nullptr;
  }

} // namespace maotl::detail

std::vector<std::string_view> maotl::get_reflectable_names() {
  auto &state = detail::registry();
  std::lock_guard lock(state.mutex);
  std::vector<std::string_view> names;
  names.reserve(state.classes.size());
  for (const auto &[name, info] : state.classes)
    if (info)
      names.emplace_back(name);
  return names;
}

const maotl::dynamic_reflection_info *
maotl::get_reflectable_info(std::string_view name) {
  auto &state = detail::registry();
  std::lock_guard lock(state.mutex);
  auto entry = state.classes.find(name);
  return entry == state.classes.end() ? nullptr : entry->second;
}

const maotl::dynamic_reflection_info *
maotl::find_reflectable(std::string_view name) {
  return get_reflectable_info(name);
}

extern "C" size_t maotl_get_reflectable_names(const char **names,
                                              size_t capacity) {
  try {
    auto &state = maotl::detail::registry();
    std::lock_guard lock(state.mutex);
    size_t count = 0;
    for (const auto &[name, info] : state.classes) {
      if (!info)
        continue;
      if (names && count < capacity)
        names[count] = name.c_str();
      ++count;
    }
    return count;
  } catch (...) {
    return 0;
  }
}

extern "C" const maotl_dynamic_reflection_info *
maotl_get_reflectable_info(const char *name) {
  if (!name)
    return nullptr;
  try {
    return maotl::get_reflectable_info(name);
  } catch (...) {
    return nullptr;
  }
}

extern "C" const maotl_dynamic_reflection_info *
maotl_find_reflectable(const char *name) {
  return maotl_get_reflectable_info(name);
}

extern "C" void *
maotl_get_method_slot(const char *name,
                      const maotl_dynamic_reflection_info *info) {
  auto entry = maotl::detail::find_method(name, info);
  return entry ? maotl::detail::method_access::slot(*entry) : nullptr;
}

extern "C" bool maotl_replace_method(const char *name,
                                     const maotl_dynamic_reflection_info *info,
                                     void *replacement) {
  return replacement && maotl::detail::update_method(name, info, replacement);
}

extern "C" bool
maotl_replace_method_with_previous(const char *name,
                                   const maotl_dynamic_reflection_info *info,
                                   void *replacement, void *previous) {
  return replacement && previous &&
         maotl::detail::update_method(name, info, replacement, previous);
}

extern "C" bool
maotl_restore_method(const char *name,
                     const maotl_dynamic_reflection_info *info) {
  return maotl::detail::update_method(name, info, nullptr);
}
