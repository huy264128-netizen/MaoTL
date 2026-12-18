#include <meta>
namespace maotl {
  template <typename T1, typename T2, bool use_t1>
  consteval std::meta::info usetype_if() {
    if constexpr (use_t1) {
      return ^^T1;
    } else {
      return ^^T2;
    }
  }
} // namespace maotl
