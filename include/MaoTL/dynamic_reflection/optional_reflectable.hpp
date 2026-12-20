#include "MaoTL/dynamic_reflection/reflectable.hpp" // IWYU pragma: keep
#include <cstddef>
#include <meta>
namespace maotl{
    template<typename T,detail::reflectable_name Name,bool allow_dynamic_reflect>
    using optional_reflectable=[:allow_dynamic_reflect?^^reflectable<T,Name>:^^T:];
}
