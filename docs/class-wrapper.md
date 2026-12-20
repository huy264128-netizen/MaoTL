# 类包装与方法锁

[返回文档首页](README.md) · [源码](../include/MaoTL/class_wrapper/)

`class_wrapper<T, Derived = void>` 持有一个 T 对象，在编译期生成可访问成员的引用和调用代理。成员绑定在包装对象拥有的实际对象上，复制或移动构造包装时会重新建立绑定。

## 自定义调用钩子

头文件为 `MaoTL/class_wrapper/class_wrapper.hpp`。通过 CRTP 派生自 `class_wrapper<T, Derived>`，由派生类实现 `beforeMethodExecute()` 和 `afterMethodExecute()`。

```cpp
#include <MaoTL/class_wrapper/class_wrapper.hpp>
#include <cassert>

struct Counter {
    int value = 0;
    void add(int n) { value += n; }
};

struct CountingCounter : maotl::class_wrapper<Counter, CountingCounter> {
    int calls = 0;
    void beforeMethodExecute() { ++calls; }
    void afterMethodExecute() {}
};

int main() {
    CountingCounter counter;
    counter.add(5);
    assert(counter.value == 5 && counter.calls == 1);
}
```

普通字段绑定实际成员的引用，可调用字段与符合条件的具名实例方法使用代理。重载方法名和位域会被筛除。代理通过调用前钩子、目标调用、成功返回后钩子的顺序执行，并保留目标返回类型。

当前基类的默认钩子被删除，因此直接调用裸 `class_wrapper<T>` 的方法代理需要派生类提供有效钩子。目标方法抛异常时，正常完成后的钩子不会执行，派生类需根据自己的资源管理策略处理异常路径。

## thread_lock_wrapper

头文件为 `MaoTL/class_wrapper/thread_lock_wrapper.hpp`。

`maotl::thread_lock_wrapper<T>` 继承上述类包装，为每个包装实例持有一把 `std::mutex`。通过代理进入的方法在调用前加锁，正常返回后解锁。

```cpp
#include <MaoTL/class_wrapper/thread_lock_wrapper.hpp>
#include <cassert>
#include <thread>

struct Counter {
    int value = 0;
    void add(int n) { value += n; }
};

int main() {
    maotl::thread_lock_wrapper<Counter> counter;
    {
        std::jthread first([&] { counter.add(2); });
        std::jthread second([&] { counter.add(3); });
    }
    assert(counter.value == 5);
}
```

方法代理提供调用期间的互斥。直接访问公开字段、逃逸到调用外的引用以及对象生命周期仍需调用方同步。互斥量不可重入。

若已加锁的目标方法抛异常，当前实现跳过自动解锁。获取锁的线程需要调用公开的 `afterMethodExecute()` 释放锁，再决定如何处理异常。

需要按名称查询成员或运行时替换方法，可使用[动态反射](dynamic-reflection.md)。
