#pragma once
#include <concepts>
#include <cstddef>
#include <utility>
#include <vector>
namespace maotl {
  template <typename T, std::unsigned_integral IndexType = std::size_t>
  class object_pool {
    std::vector<T> objects;
    std::vector<IndexType> freelist;

  public:
    using index_type = IndexType;

    IndexType allocate(T object) {
      if (freelist.empty()) {
        objects.emplace_back(std::move(object));
        return static_cast<IndexType>(objects.size() - 1);
      } else {
        IndexType allocated_id = freelist.back();
        freelist.pop_back();
        objects[allocated_id] = std::move(object);
        return allocated_id;
      }
    }
    void deallocate(IndexType index) { freelist.push_back(index); }
    T &operator[](const IndexType index) { return objects[index]; }
    const T &operator[](const IndexType index) const { return objects[index]; }
  };
} // namespace maotl
