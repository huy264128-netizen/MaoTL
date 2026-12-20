#include "test_suites.hpp"

#include "MaoTL/dynamic_reflection/reflectable.hpp"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <functional>
#include <iostream>
#include <string_view>
#include <utility>
#include <vector>

namespace {
  void test_reflection_name_groups() {
    struct Empty {};
    assert(maotl::reflectable<Empty>::reflection_info.find("read").empty());

    struct Overloads {
      int read(int x) const { return x; }
      int other() const { return 0; }
      int read(double x) const { return static_cast<int>(x); }
      static int read() { return 1; }
    };
    const auto &info = maotl::reflectable<Overloads>::reflection_info;
    const auto matches = info.find("read");
    assert(matches.size() == 3);
    assert(matches[0] == &info.non_static_methods[0]);
    assert(matches[1] == &info.non_static_methods[2]);
    assert(matches[2] == &info.static_methods[0]);
    assert(info.find("other").size() == 1);
    assert(info.find("missing").empty());

    const maotl::reflectable<Overloads> instance;
    auto read_int = matches[0]->target<int(const Overloads &, int)>();
    auto read_double = matches[1]->target<int(const Overloads &, double)>();
    auto read_static = matches[2]->target<int()>();
    assert(read_int && read_double && read_static);
    assert(read_int(instance.wrapped_object(), 7) == 7);
    assert(read_double(instance.wrapped_object(), 8.5) == 8);
    assert(read_static() == 1);
    for (const auto *entry : matches)
      assert(entry->target<int(Overloads &, int)>() == nullptr);

    maotl::dynamic_reflection_info manual(info.non_static_methods,
                                          info.static_methods, {}, {});
    assert(std::ranges::equal(matches, manual.find("read")));

    using Read = int(const Overloads &, int);
    assert(!maotl_get_method_slot("read", &info));
    auto replacement = +[](const Overloads &, int x) { return x + 10; };
    assert(!maotl_replace_method("read", &info,
                                 reinterpret_cast<void *>(replacement)));
    assert(!maotl_restore_method("read", &info));
    bool replaced = manual.replace_method<Read>("read", replacement);
    assert(replaced && read_int(instance.wrapped_object(), 7) == 17);
    assert(read_double(instance.wrapped_object(), 8.5) == 8);
    assert(read_static() == 1);
    bool restored = info.restore_method<Read>("read");
    assert(restored && read_int(instance.wrapped_object(), 7) == 7);
  }

  void test_reflectable_registry() {
    struct Registered {
      int value = 3;
      int read() const { return value; }
    };
    using Default = maotl::reflectable<Registered>;
    using Named = maotl::reflectable<Registered, "registry.counter">;

    Named instance;
    auto info = maotl_find_reflectable("registry.counter");
    assert(info == &Named::reflection_info);
    auto read = info->find("read").front()->target<int(const Registered &)>();
    assert(read && read(instance.wrapped_object()) == 3);
    assert(maotl::find_reflectable(Default::class_name) ==
           &Default::reflection_info);
    assert(!maotl_find_reflectable(nullptr));
    assert(!maotl::find_reflectable("registry.missing"));

    Named second;
    assert(maotl_find_reflectable("registry.counter") == info);
    assert(maotl_get_reflectable_info("registry.counter") == info);
    assert(maotl::get_reflectable_info("registry.counter") == info);
    assert(!maotl_get_reflectable_info(nullptr));
    assert(!maotl::get_reflectable_info("registry.missing"));

    const auto names = maotl::get_reflectable_names();
    constexpr std::string_view counter_name = "registry.counter";
    assert(std::ranges::count(names, counter_name) == 1);
    assert(std::ranges::count(names, Default::class_name) == 1);
    const auto count = maotl_get_reflectable_names(nullptr, 0);
    assert(count == names.size());
    const char *first = nullptr;
    const auto total = maotl_get_reflectable_names(&first, 1);
    assert(total == count && first && names.front() == first);
    std::vector<const char *> c_names(count);
    const auto written = maotl_get_reflectable_names(c_names.data(), count);
    assert(written == count);
    assert(std::ranges::equal(names, c_names,
                              [](std::string_view cpp_name, const char *c_name) {
                                return cpp_name == c_name;
                              }));
  }

  void test_reflection_method_replacement() {
    struct Counter {
      int value = 3;
      int read() const { return value; }
      static int twice(int x) { return x * 2; }
    };
    using Wrapper = maotl::reflectable<Counter>;
    using Read = int(const Counter &);
    const auto &info = Wrapper::reflection_info;
    Wrapper first, second;
    second.value = 5;
    auto cached = info.find("read").front()->target<Read>();
    assert(cached && cached(first.wrapped_object()) == 3);

    using Fp = Read *;
    auto slot = static_cast<Fp *>(maotl_get_method_slot("read", &info));
    assert(slot && !maotl_get_method_slot("value", &info));
    assert(!maotl_get_method_slot("missing", &info));
    const auto original = *slot;
    static Fp before_first, before_second;
    auto replacement = +[](const Counter &self) {
      return std::atomic_ref(before_first).load()(self) + 10;
    };
    void *address = reinterpret_cast<void *>(replacement);
    bool replaced = maotl_replace_method_with_previous("read", &info, address,
                                                       &before_first);
    assert(before_first == original && *slot == replacement);
    assert(replaced && first.read() == 13 && second.read() == 15);
    assert(cached(first.wrapped_object()) == 13);
    assert(Wrapper{}.read() == 13);
    assert(!maotl_replace_method(nullptr, &info, address));
    assert(!maotl_replace_method("read", nullptr, address));
    assert(!maotl_replace_method("read", &info, nullptr));
    assert(
        !maotl_replace_method("read", &info, reinterpret_cast<void *>(cached)));
    assert(!maotl_replace_method("value", &info, address));
    assert(!maotl_restore_method(nullptr, &info));
    assert(!maotl_restore_method("read", nullptr));
    assert(!maotl_restore_method("missing", &info));
    assert(!info.replace_method<Read>("read", nullptr));
    assert(!info.replace_method("read", cached));
    assert(!info.replace_method("read", &Counter::twice));
    assert(!info.restore_method<int()>("read"));
    assert(!info.restore_method<int &(Counter &)>("value"));
    assert(!info.restore_method<Read>("missing"));
    assert(first.read() == 13);

    auto double_result = +[](const Counter &self) {
      return std::atomic_ref(before_second).load()(self) * 2;
    };
    void *second_address = reinterpret_cast<void *>(double_result);
    assert(!maotl_replace_method_with_previous("read", &info, second_address,
                                               slot));
    replaced = maotl_replace_method_with_previous("read", &info, second_address,
                                                  &before_second);
    assert(replaced && before_second == replacement && *slot == double_result);
    assert(first.read() == 26 && second.read() == 30);
    assert(cached(first.wrapped_object()) == 26);
    assert(!maotl_replace_method("read", &info, second_address));
    bool restored = maotl_restore_method("read", &info);
    assert(restored && first.read() == 3 && second.read() == 5);
    assert(before_first == original && before_second == replacement);
    assert(*slot == original && !maotl_restore_method("read", &info));
    assert(cached(first.wrapped_object()) == 3);

    // Restoring inside the replacement must not deadlock.
    auto twice = first.twice;
    auto once = +[](int x) {
      bool ok = maotl_restore_method("twice", &Wrapper::reflection_info);
      return ok ? x * 3 : -1;
    };
    replaced =
        maotl_replace_method("twice", &info, reinterpret_cast<void *>(once));
    int result = second.twice(4);
    assert(replaced && result == 12 && twice(4) == 8);
    std::cout << "[PASS] replace and restore reflected methods\n";
  }

  void test_reflection_bindings() {
    struct Counter {
      int value = 0;
      std::function<int(int)> transform = [](int x) { return x + 1; };
      int &add(int amount) { return value += transform(amount); }
    };
    using Wrapper = maotl::reflectable<Counter>;
    Wrapper original;
    const auto &info = Wrapper::reflection_info;
    const auto methods = info.find("add");
    const auto callbacks = info.find("transform");
    assert(methods.size() == 1 && callbacks.size() == 1);
    auto add = methods.front()->target<int &(Counter &, int)>();
    auto transform =
        callbacks.front()->target<std::function<int(int)> &(Counter &)>();
    assert(add && transform);
    int &result = add(original.wrapped_object(), 2);
    assert(&result == &original.value && result == 3);

    Wrapper copy = original;
    transform(copy.wrapped_object()) = [](int x) { return x * 2; };
    assert(copy.transform(3) == 6 && original.transform(3) == 4);
    Wrapper moved = std::move(copy);
    assert(moved.transform(3) == 6);
    int &moved_result = moved.add(1);
    assert(&moved_result == &moved.value && moved.value == 5);
    assert(original.value == 3);

    Wrapper assigned;
    assigned = moved;
    int &copy_result = assigned.add(2);
    assert(&copy_result == &assigned.value && assigned.value == 9);
    assert(moved.value == 5);
    assigned = std::move(original);
    int &assigned_result = assigned.add(1);
    assert(&assigned_result == &assigned.value && assigned.value == 5);
    assert(assigned.transform(3) == 4);
    std::cout << "[PASS] reflection method dispatch and instance bindings\n";
  }

  struct ReflectionCallbacks {
    using Fp = int (*)(int);

    static int identity(int value) { return value; }
    static int twice(int value) { return value * 2; }

    int value = 1;
    Fp local = identity;
    static inline Fp handler = identity;
    static inline Fp next = identity;
  };

  void test_dynamic_reflection_updates() {
    using Wrapper = maotl::reflectable<ReflectionCallbacks>;
    using Fp = ReflectionCallbacks::Fp;
    const auto &info = Wrapper::reflection_info;
    Wrapper first, second;

    const auto values = info.find("value");
    const auto locals = info.find("local");
    const auto handlers = info.find("handler");
    const auto next_callbacks = info.find("next");
    assert(values.size() == 1 && locals.size() == 1 &&
           handlers.size() == 1 && next_callbacks.size() == 1);
    auto value = values.front()->target<int &(ReflectionCallbacks &)>();
    auto local = locals.front()->target<Fp &(ReflectionCallbacks &)>();
    auto handler = handlers.front()->target<Fp &()>();
    auto next = next_callbacks.front()->target<Fp &()>();
    assert(value && local && handler && next);

    value(first.wrapped_object()) = 42;
    local(first.wrapped_object()) = ReflectionCallbacks::twice;
    assert(first.value == 42 && second.value == 1);
    assert(first.local(3) == 6 && second.local(3) == 3);
    assert(first.handler(3) == 3 && second.handler(3) == 3);

    handler() = +[](int input) {
      static Fp *const next_slot = &Wrapper::reflection_info.find("next")
                                       .front()
                                       ->target<Fp &()>()();
      return (*next_slot)(input) + 1;
    };
    assert(first.handler(3) == 4 && second.handler(3) == 4);
    next() = ReflectionCallbacks::twice;
    assert(first.handler(3) == 7 && second.handler(3) == 7);

    handler() = ReflectionCallbacks::identity;
    next() = ReflectionCallbacks::identity;
    assert(first.handler(3) == 3 && second.handler(3) == 3);
    std::cout << "[PASS] runtime reflection field writes and callback replacement\n";
  }
} // namespace

void maotl_tests::dynamic_reflection() {
  test_reflection_name_groups();
  test_reflectable_registry();
  test_reflection_method_replacement();
  test_reflection_bindings();
  test_dynamic_reflection_updates();
}
