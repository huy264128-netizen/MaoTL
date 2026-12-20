#include "test_suites.hpp"

#include <iostream>

int main() {
  maotl_tests::collision();
  maotl_tests::serde();
  maotl_tests::list();
  maotl_tests::list_ranges();
  maotl_tests::cmd_channel();
  maotl_tests::rpc();
  maotl_tests::dynamic_reflection();
  maotl_tests::atomic_bits();
  maotl_tests::network();

  std::cout << "\nAll tests passed!\n";
  return 0;
}
