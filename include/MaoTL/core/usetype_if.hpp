#include <meta>
namespace maotl {
  template <typename T1, typename T2, bool use_t1>
  using usetype_if=[:use_t1?^^T1:^^T2:];
} // namespace maotl
