#pragma once
#include <mutex>
#include <type_traits>

#include <MaoTL/class_wrapper/class_wrapper.hpp>

namespace maotl {

  // Serializes calls through the method proxies using one mutex per wrapper.
  template <typename T>
  class thread_lock_wrapper : public class_wrapper<T, thread_lock_wrapper<T>> {
    friend class class_wrapper<T, thread_lock_wrapper<T>>;

    std::mutex methodMutex_;

    void beforeMethodExecute() { methodMutex_.lock(); }

  public:
    using class_wrapper<T, thread_lock_wrapper<T>>::class_wrapper;

    // After a target method throws, the thread that acquired the lock must call
    // this.
    void afterMethodExecute() noexcept { methodMutex_.unlock(); }
  };

  template <typename T>
  thread_lock_wrapper(T &&) -> thread_lock_wrapper<std::remove_cvref_t<T>>;

} // namespace maotl
