#include "test_suites.hpp"

#include "MaoTL/serde/packer.hpp"
#include "MaoTL/serde/unpacker.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
  template <typename T> void check_roundtrip(const T &input, const char *name) {
    auto bytes = maotl::packer(input);

    // 1. 直接用 std::vector<std::byte> 反序列化
    auto [out_vec, consumed_vec] = maotl::unpacker<T>(bytes);
    assert(consumed_vec == bytes.size());
    assert(out_vec == input);

    // 2. 用 std::span<const std::byte> 反序列化
    std::span<const std::byte> sp{bytes};
    auto [out_span, consumed_span] = maotl::unpacker<T>(sp);
    assert(consumed_span == bytes.size());
    assert(out_span == input);

    std::cout << "[PASS] " << name << " (" << bytes.size() << " bytes)\n";
  }

  enum Color { Red = 0, Green = 1, Blue = 2 };

  enum class Status : std::uint8_t { Idle = 0, Running = 7, Error = 255 };

  struct Point {
    double x = 0.0;
    double y = 0.0;
    bool operator==(const Point &) const = default;
  };

  struct CustomPackable {
    std::int32_t tag = 0;
    std::string note;

    bool operator==(const CustomPackable &) const = default;

    std::vector<std::byte> pack() const {
      auto b1 = maotl::packer(tag);
      auto b2 = maotl::packer(note);
      b1.append_range(b2);
      return b1;
    }

    static std::pair<CustomPackable, std::size_t>
    unpack(std::span<const std::byte> data, std::size_t start) {
      auto [t, next1] = maotl::unpacker<std::int32_t>(data, start);
      auto [n, next2] = maotl::unpacker<std::string>(data, next1);
      return {CustomPackable{t, std::move(n)}, next2};
    }
  };

  struct ComplexRecord {
    std::uint64_t id = 0;
    bool active = false;
    Status status = Status::Idle;
    Color color = Red;
    std::string name;
    std::vector<std::int32_t> scores;
    std::vector<Point> path;
    CustomPackable custom;

    bool operator==(const ComplexRecord &) const = default;
  };

  class PrivateData {
    std::int32_t secret_ = 0;
    std::string label_;
    std::vector<std::uint16_t> items_;

  public:
    PrivateData() = default;
    PrivateData(std::int32_t secret, std::string label,
                std::vector<std::uint16_t> items)
        : secret_(secret), label_(std::move(label)), items_(std::move(items)) {}

    bool operator==(const PrivateData &) const = default;
  };

  struct EmptyStruct {
    bool operator==(const EmptyStruct &) const = default;
  };

  struct CustomOffset {
    std::vector<std::byte> pack() const { return {}; }

    static std::pair<CustomOffset, std::size_t>
    unpack(std::span<const std::byte> data, std::size_t start) {
      return {CustomOffset{}, start == 0 ? data.size() + 1 : start - 1};
    }
  };

  void test_fundamentals_and_enums() {
    check_roundtrip(true, "bool(true)");
    check_roundtrip(false, "bool(false)");
    check_roundtrip('A', "char");
    check_roundtrip(std::int8_t{-128}, "int8_t(min)");
    check_roundtrip(std::uint16_t{65535}, "uint16_t(max)");
    check_roundtrip(std::numeric_limits<std::int32_t>::min(), "int32_t(min)");
    check_roundtrip(std::numeric_limits<std::uint64_t>::max(), "uint64_t(max)");
    check_roundtrip(3.1415926f, "float");
    check_roundtrip(-2.718281828459045, "double");
    check_roundtrip(Green, "unscoped enum");
    check_roundtrip(Status::Error, "scoped enum class");
  }

  void test_strings() {
    check_roundtrip(std::string{}, "empty string");
    check_roundtrip(std::string{"Hello, MaoTL!"}, "ASCII string");
    check_roundtrip(std::string{"你好世界 - C++26 静态反射"}, "UTF-8 string");
    check_roundtrip(std::string{"a\0b\0c", 5}, "string with embedded NUL");
  }

  void test_vectors() {
    check_roundtrip(std::vector<std::int32_t>{}, "empty vector<int32_t>");
    check_roundtrip(std::vector<std::int32_t>{-1, 0, 42, 99999},
                    "vector<int32_t>");
    check_roundtrip(
        std::vector<Status>{Status::Idle, Status::Running, Status::Error},
        "vector<enum>");
    check_roundtrip(std::vector<std::string>{"", "alpha", "beta", "中文"},
                    "vector<string>");
    check_roundtrip(
        std::vector<std::vector<std::int32_t>>{{}, {1}, {2, 3, 4}, {}},
        "nested vector<vector<int32_t>>");
    check_roundtrip(std::vector<Point>{{1.5, -2.5}, {0.0, 100.25}},
                    "vector<Point>");
  }

  void test_span_serialization() {
    // 1. 动态长度 std::span<int32_t> -> 反序列化为 std::vector<int32_t>
    std::array<std::int32_t, 4> arr{10, 20, 30, 40};
    std::span<std::int32_t> dyn_span{arr};
    auto dyn_bytes = maotl::packer(dyn_span);
    auto [dyn_out, dyn_n] =
        maotl::unpacker<std::vector<std::int32_t>>(dyn_bytes);
    assert(dyn_n == dyn_bytes.size());
    assert(dyn_out == (std::vector<std::int32_t>{10, 20, 30, 40}));
    std::cout << "[PASS] span<int32_t> -> vector<int32_t>\n";

    // 2. 静态长度 std::span<const int32_t, 4> 与 vector 打包字节流完全一致
    std::span<const std::int32_t, 4> static_span{arr};
    auto static_bytes = maotl::packer(static_span);
    auto vec_bytes = maotl::packer(std::vector<std::int32_t>{10, 20, 30, 40});
    assert(static_bytes == vec_bytes);
    std::cout << "[PASS] span<const int32_t, 4> byte-identical to vector\n";

    // 3. 空 span
    std::span<std::int32_t> empty_span{};
    auto empty_bytes = maotl::packer(empty_span);
    auto [empty_out, empty_n] =
        maotl::unpacker<std::vector<std::int32_t>>(empty_bytes);
    assert(empty_n == empty_bytes.size());
    assert(empty_out.empty());
    std::cout << "[PASS] empty span<int32_t> -> empty vector<int32_t>\n";

    // 4. 非基本类型 span<const std::string>
    std::array<std::string, 3> strs{"one", "", "three"};
    auto str_bytes = maotl::packer(std::span<const std::string>{strs});
    auto [str_out, str_n] = maotl::unpacker<std::vector<std::string>>(
        std::span<const std::byte>{str_bytes});
    assert(str_n == str_bytes.size());
    assert(str_out == (std::vector<std::string>{"one", "", "three"}));
    std::cout << "[PASS] span<const string> -> vector<string>\n";

    // 5. std::array<std::byte, N> 作为 unpacker 输入
    auto int_bytes = maotl::packer(std::int32_t{0x12345678});
    std::array<std::byte, sizeof(std::int32_t)> raw_arr{};
    std::memcpy(raw_arr.data(), int_bytes.data(), raw_arr.size());
    auto [int_out, int_n] = maotl::unpacker<std::int32_t>(raw_arr);
    assert(int_n == raw_arr.size());
    assert(int_out == 0x12345678);
    std::cout << "[PASS] unpacker from std::array<std::byte, N>\n";
  }

  void test_structs_and_packable() {
    check_roundtrip(EmptyStruct{}, "EmptyStruct");
    check_roundtrip(Point{3.5, -4.25}, "Point");
    check_roundtrip(CustomPackable{77, "custom payload"}, "CustomPackable");

    ComplexRecord rec{
        .id = 123456789ULL,
        .active = true,
        .status = Status::Running,
        .color = Blue,
        .name = "record-1",
        .scores = {100, 95, 88},
        .path = {{0.0, 0.0}, {1.25, 2.5}},
        .custom = CustomPackable{42, "nested custom"},
    };
    check_roundtrip(rec, "ComplexRecord (nested + custom packable)");

    ComplexRecord empty_rec{};
    check_roundtrip(empty_rec, "ComplexRecord (default/empty fields)");

    PrivateData priv{1337, "top-secret", {1, 2, 3, 5, 8}};
    check_roundtrip(priv, "PrivateData (private members via reflection)");
  }

  void test_sequential_unpack_with_offset() {
    std::int32_t a = -2026;
    std::string b = "second";
    std::vector<Point> c{{1.0, 2.0}, {3.0, 4.0}};

    std::vector<std::byte> stream;
    stream.append_range(maotl::packer(a));
    stream.append_range(maotl::packer(b));
    stream.append_range(maotl::packer(c));

    std::span<const std::byte> view{stream};
    auto [out_a, pos1] = maotl::unpacker<std::int32_t>(view, 0);
    auto [out_b, pos2] = maotl::unpacker<std::string>(view, pos1);
    auto [out_c, pos3] = maotl::unpacker<std::vector<Point>>(view, pos2);

    assert(pos3 == stream.size());
    assert(out_a == a);
    assert(out_b == b);
    assert(out_c == c);
    std::cout << "[PASS] sequential unpack with start offset (" << stream.size()
              << " bytes)\n";
  }

  template <typename T>
  void check_unpack_out_of_range(std::span<const std::byte> bytes,
                                 std::size_t start = 0) {
    try {
      static_cast<void>(maotl::unpacker<T>(bytes, start));
    } catch (const std::out_of_range &) {
      return;
    }
    throw std::runtime_error("serde accepted out-of-range input");
  }

  template <typename T> void check_truncated_unpack(const T &input) {
    std::vector<std::byte> bytes{std::byte{0}};
    bytes.append_range(maotl::packer(input));
    const std::span<const std::byte> view{bytes};
    for (std::size_t length = 1; length < view.size(); ++length) {
      check_unpack_out_of_range<T>(view.first(length), 1);
    }
  }

  void test_serde_bounds() {
    const auto empty_prefix = maotl::packer(std::uint64_t{0});
    const auto one_prefix = maotl::packer(std::uint64_t{1});
    auto one_char = one_prefix;
    one_char.push_back(std::byte{0x2a});
    if (maotl::packer(std::string{}) != empty_prefix ||
        maotl::packer(std::vector<std::int32_t>{}) != empty_prefix ||
        maotl::packer(std::vector<EmptyStruct>(1)) != one_prefix ||
        maotl::packer(std::string(1, '\x2a')) != one_char) {
      throw std::runtime_error("serde did not write a uint64_t length prefix");
    }

    check_unpack_out_of_range<std::int32_t>({});
    check_unpack_out_of_range<EmptyStruct>(
        {}, std::numeric_limits<std::size_t>::max());
    check_truncated_unpack(std::int32_t{42});
    check_truncated_unpack(Status::Error);
    check_truncated_unpack(std::string{"payload"});
    check_truncated_unpack(std::vector<std::int32_t>{1, 2});
    check_truncated_unpack(std::vector<std::string>{"one", "two"});
    check_truncated_unpack(std::vector<std::vector<int>>{{}, {1}});
    check_truncated_unpack(Point{1.0, 2.0});
    check_truncated_unpack(CustomPackable{3, "note"});

    const auto huge_count =
        maotl::packer(std::numeric_limits<std::uint64_t>::max());
    check_unpack_out_of_range<std::string>(huge_count);
    check_unpack_out_of_range<std::vector<std::uint64_t>>(huge_count);
    const auto above_uint32 = maotl::packer(std::uint64_t{1} << 32);
    check_unpack_out_of_range<std::string>(above_uint32);
    check_unpack_out_of_range<std::vector<std::int32_t>>(above_uint32);
    check_unpack_out_of_range<CustomOffset>(huge_count);
    check_unpack_out_of_range<CustomOffset>(huge_count, huge_count.size());

    const auto empty_at_end =
        maotl::unpacker<EmptyStruct>(huge_count, huge_count.size());
    assert(empty_at_end.second == huge_count.size());
    check_roundtrip(std::vector<EmptyStruct>(3), "vector of zero-byte elements");
    std::cout << "[PASS] serde bounds checks\n";
  }
} // namespace

void maotl_tests::serde() {
  test_fundamentals_and_enums();
  test_strings();
  test_vectors();
  test_span_serialization();
  test_structs_and_packable();
  test_sequential_unpack_with_offset();
  test_serde_bounds();
}
