#include "test_suites.hpp"

#include "MaoTL/cmd_channel/cmd_channel.hpp"
#include "MaoTL/collision/bvh2d.hpp"
#include "MaoTL/collision/gettoi.hpp"
#include "MaoTL/collision/polygon.hpp"
#include "MaoTL/dynamic_reflection/reflectable.hpp"
#include "MaoTL/seq_container/list.hpp"
#include "MaoTL/serde/packer.hpp"
#include "MaoTL/serde/unpacker.hpp"

#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iostream>
#include <limits>
#include <memory>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cmd_channel_commands {
  struct Append {
    int value;
    void execcmd(std::vector<int> &out) { out.push_back(value); }
  };
  using AppendAlias = Append;

  struct Callback {
    std::function<void()> action;
    void execcmd(std::vector<int> &) { action(); }
  };

  struct MoveOnly {
    std::unique_ptr<int> value;
    std::shared_ptr<int> lifetime;
    void execcmd(std::vector<int> &out) { out.push_back(*value); }
  };
} // namespace cmd_channel_commands

namespace {

  void test_collision_geometry() {
    using Box = maotl::AABB2D<int>;
    constexpr Box a{{-3, -2}, {2, 2}};
    constexpr Box b{{2, 2}, {5, 6}};
    static_assert(a.intersects(b));
    static_assert(a.contains(maotl::vec2{2, 2}));
    static_assert(a.merged(b) == Box{{-3, -2}, {5, 6}});
    static_assert(!a.intersects(Box{{3, 3}, {4, 4}}));
    static_assert(a.swept({3, -2}) == Box{{-3, -4}, {5, 2}});
    static_assert(a.swept({0, 0}) == a);

    const std::array boxes{a, b, a, Box{{0, 4}, {1, 4}}};
    maotl::BVH2D<int> tree(boxes);
    assert(tree.size() == boxes.size());
    for (int x = -4; x <= 6; ++x) {
      for (int y = -3; y <= 7; ++y) {
        const Box region{{x, y}, {x + 1, y + 1}};
        auto hits = tree.query(region);
        std::ranges::sort(hits);
        std::vector<std::size_t> expected;
        for (std::size_t i = 0; i < boxes.size(); ++i) {
          if (boxes[i].intersects(region)) {
            expected.push_back(i);
          }
        }
        assert(hits == expected);
      }
    }
    tree.rebuild(std::span{boxes}.first(1));
    assert(tree.query(a) == std::vector<std::size_t>{0});
    tree.rebuild({});
    assert(tree.empty() && tree.query(a).empty());

    const maotl::Polygon<int> polygon{
        {0, 0}, {4, 0}, {4, 4}, {2, 2}, {0, 4}, {0, 0}};
    assert(polygon.vertices().size() == 5);
    assert((polygon.bounds() == Box{{0, 0}, {4, 4}}));
    assert(polygon.signed_area() == 12);
    assert(polygon.contains({2, 1}));
    assert(polygon.contains({3, 3}));
    assert(polygon.contains({2, 2}));
    assert(!polygon.contains({2, 3}));
    const maotl::Polygon<int> reversed{
        {0, 0}, {0, 4}, {2, 2}, {4, 4}, {4, 0}};
    assert(reversed.signed_area() == -12 && reversed.area() == 12);
    assert(reversed.contains({2, 1}) && !reversed.contains({2, 3}));

    const maotl::Polygon<int> square{{0, 0}, {2, 0}, {2, 2}, {0, 2}};
    const auto swept = square.swept({2, 2});
    assert(swept.vertices().size() == 6);
    assert(swept.bounds() == square.bounds().swept({2, 2}));
    assert(swept.signed_area() == 12);
    assert(swept.contains({0, 0}) && swept.contains({4, 4}));
    assert(swept.contains({1, 3}) && !swept.contains({0, 4}));
    assert(square.swept({2, 0}).vertices().size() == 4);
    assert(std::ranges::equal(square.swept({0, 0}).vertices(),
                              square.vertices()));

    const maotl::Polygon<int> clockwise{{0, 0}, {0, 2}, {2, 2}, {2, 0}};
    const auto swept_back = clockwise.swept({-2, -2});
    assert(swept_back.signed_area() == -12);
    assert(swept_back.bounds() == clockwise.bounds().swept({-2, -2}));

    const maotl::Polygon<int> collinear{
        {0, 0}, {0, 1}, {0, 2}, {2, 2}, {2, 1}, {2, 0}, {1, 0}};
    for (const auto delta : {maotl::vec2{1, 0}, {0, 1}, {-1, 0}, {0, -1}}) {
      const auto stretched = collinear.swept(delta);
      assert(stretched.vertices().size() == 4);
      assert(stretched.signed_area() == -6);
      assert(stretched.bounds() == collinear.bounds().swept(delta));
    }

    const maotl::Polygon<long double> small_square{
        {0, 0}, {0.25L, 0}, {0.25L, 0.25L}, {0, 0.25L}};
    const auto tiny = std::numeric_limits<long double>::denorm_min();
    assert(small_square.swept({tiny, 0}).area() == small_square.area());

    constexpr auto max = std::numeric_limits<int>::max();
    bool overflow = false;
    try {
      static_cast<void>(Box{{0, 0}, {max, 0}}.swept({1, 0}));
    } catch (const std::overflow_error &) {
      overflow = true;
    }
    assert(overflow);
  }

  void test_gettoi() {
    using Box = maotl::AABB2D<int>;
    constexpr Box a{{0, 0}, {1, 1}};
    constexpr Box b{{4, 0}, {5, 1}};
    static_assert(maotl::gettoi(a, b, {6, 0}) == 0.5L);
    static_assert(maotl::gettoi(a, b, {2, 0}, {-4, 0}) == 0.5L);
    static_assert(maotl::gettoi(a, b, maotl::vec2{7.5, 0.0}) == 0.4L);
    static_assert(maotl::gettoi(a, b, {3, 0}) == 1);
    static_assert(!maotl::gettoi(a, b, {2, 0}));
    static_assert(!maotl::gettoi(a, b, {6, 0}, {6, 0}));
    static_assert(maotl::gettoi(a, a, {-1, 0}) == 0);
    static_assert(maotl::gettoi(a, Box{{1, 0}, {2, 1}}, {-1, 0}) == 0);
    // The swept AABB overlaps this obstacle, but the actual moving box does not.
    constexpr Box obstacle{{0, 4}, {1, 5}};
    static_assert(a.swept({4, 4}).intersects(obstacle));
    static_assert(!maotl::gettoi(a, obstacle, {4, 4}));

    const maotl::Polygon<int> p{{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    const maotl::Polygon<int> q{{4, 0}, {4, 1}, {5, 1}, {5, 0}};
    assert(maotl::gettoi(p, q, {6, 0}) == 0.5L);
    assert(maotl::gettoi(q, p, {-6, 0}) == 0.5L);
    assert(maotl::gettoi(p, q, {2, 0}, {-4, 0}) == 0.5L);
    assert(maotl::gettoi(p, q, {3, 0}) == 1);
    assert(!maotl::gettoi(p, q, {2, 0}));
    assert(!maotl::gettoi(p, q, {6, 0}, {6, 0}));
    assert(maotl::gettoi(p, p, {-1, 0}) == 0);

    const maotl::Polygon<int> corner{{4, 4}, {5, 4}, {5, 5}, {4, 5}};
    assert(maotl::gettoi(p, corner, {6, 6}) == 0.5L);
    const maotl::Polygon<int> triangle{{4, 0}, {5, 0}, {4, 1}};
    assert(maotl::gettoi(p, triangle, {6, 0}) == 0.5L);
    const maotl::Polygon<int> collinear{{0, 0}, {1, 0}, {2, 0},
                                       {2, 2}, {0, 2}, {0, 1}};
    assert(maotl::gettoi(collinear, q, {4, 0}) == 0.5L);
  }

  void test_makecircle() {
    const auto unit = maotl::makecircle(1);
    static_assert(std::same_as<decltype(unit), const maotl::Polygon<double>>);
    assert(unit.vertices().size() == 8);
    assert(unit.signed_area() > 0);
    assert((unit.bounds() == maotl::AABB2D<double>{{-1, -1}, {1, 1}}));

    const auto large = maotl::makecircle(100.0, maotl::vec2{3.0, 4.0});
    assert(large.vertices().size() == 56);
    assert((large.bounds() == maotl::AABB2D<double>{{-97, -96}, {103, 104}}));
    for (auto vertex : large.vertices()) {
      assert(std::abs((vertex - maotl::vec2{3.0, 4.0}).length() - 100) <
             1e-12);
    }
    assert(maotl::makecircle(0.01).vertices().size() == 8);

    const auto a = maotl::makecircle(2.0);
    const auto b = maotl::makecircle(2.0, maotl::vec2{8.0, 0.0});
    assert(maotl::gettoi(a, b, {8.0, 0.0}) == 0.5L);
    bool rejected = false;
    try {
      static_cast<void>(maotl::makecircle(0.0));
    } catch (const std::invalid_argument &) {
      rejected = true;
    }
    assert(rejected);
  }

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

  template <size_t Fanout>
  void test_list_with_fanout(size_t count, const char *label) {
    maotl::list<size_t, Fanout> seq;
    std::vector<size_t> ref;

    assert(seq.empty());
    assert(seq.size() == 0);

    // 1. 头部插入 + 尾部插入 + 中间随机插入，触发多层分裂 (height = 0, 1, 2,
    // 3+)
    std::mt19937_64 rng(0xC0FFEEULL + Fanout);
    for (size_t i = 0; i < count; ++i) {
      size_t pos = 0;
      if (i % 5 == 0) {
        pos = 0;
      } else if (i % 5 == 1) {
        pos = ref.size();
      } else {
        pos = rng() % (ref.size() + 1);
      }
      seq.insert(i, pos);
      ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), i);
      assert(seq.size() == ref.size());
    }

    for (size_t i = 0; i < ref.size(); ++i) {
      assert(seq[i] == ref[i]);
    }
    const auto &cseq = seq;
    for (size_t i = 0; i < ref.size(); ++i) {
      assert(cseq[i] == ref[i]);
    }

    // 正向迭代器 & range-for 验证
    size_t idx = 0;
    for (const auto &v : cseq) {
      assert(v == ref[idx++]);
    }
    assert(idx == ref.size());

    // 反向迭代器验证 (--end() 及跨叶子回退)
    idx = ref.size();
    for (auto it = cseq.rbegin(); it != cseq.rend(); ++it) {
      assert(*it == ref[--idx]);
    }
    assert(idx == 0);

    std::cout << "[PASS] list<" << Fanout << "> " << label << " (" << count
              << " elements)\n";
  }

  void test_list_iterators() {
    using Seq = maotl::list<int, 3>;
    static_assert(std::bidirectional_iterator<Seq::iterator>);
    static_assert(std::bidirectional_iterator<Seq::const_iterator>);
    static_assert(std::ranges::bidirectional_range<Seq>);
    static_assert(std::ranges::bidirectional_range<const Seq>);

    // 默认构造迭代器比较
    assert(Seq::iterator{} == Seq::iterator{});
    assert(Seq::const_iterator{} == Seq::iterator{});

    // 空容器迭代
    Seq empty_seq;
    assert(empty_seq.begin() == empty_seq.end());
    assert(empty_seq.cbegin() == empty_seq.cend());
    assert(empty_seq.rbegin() == empty_seq.rend());

    // 插入并测试修改、后置 ++/--、iterator -> const_iterator 隐式转换与比较
    Seq seq;
    for (int i = 0; i < 20; ++i) {
      seq.insert(i, seq.size());
    }

    for (auto &x : seq) {
      x *= 10;
    }

    Seq::iterator it = seq.begin();
    Seq::const_iterator cit = it;
    assert(it == cit);
    assert(cit == it);
    assert(*cit == 0);
    assert(*it++ == 0);
    assert(*it == 10);
    assert(it != cit);
    assert(*(--it) == 0);
    assert(it == cit);

    // operator-> 测试
    maotl::list<std::string, 3> sseq;
    sseq.insert("alpha", 0);
    sseq.insert("beta", 1);
    sseq.insert("gamma", 2);
    sseq.insert("delta", 3);
    auto sit = sseq.begin();
    assert(sit->size() == 5);
    ++sit;
    assert(*sit == "beta");
    auto end_it = sseq.end();
    --end_it;
    assert(*end_it == "delta");

    std::cout << "[PASS] list bidirectional iterators\n";
  }

  template <size_t Fanout>
  void verify_list_matches(const maotl::list<size_t, Fanout> &seq,
                           const std::vector<size_t> &ref) {
    assert(seq.size() == ref.size());
    assert(seq.empty() == ref.empty());

    for (size_t i = 0; i < ref.size(); ++i) {
      assert(seq[i] == ref[i]);
    }

    size_t idx = 0;
    for (const auto &v : seq) {
      assert(v == ref[idx++]);
    }
    assert(idx == ref.size());

    idx = ref.size();
    for (auto it = seq.rbegin(); it != seq.rend(); ++it) {
      assert(*it == ref[--idx]);
    }
    assert(idx == 0);

    // for_each_chunk 分块遍历验证
    idx = 0;
    seq.for_each_chunk([&](std::span<const size_t> chunk) {
      for (size_t v : chunk) {
        assert(v == ref[idx++]);
      }
    });
    assert(idx == ref.size());
  }

  template <size_t Fanout>
  void test_list_erase_and_merge(size_t count, const char *label) {
    maotl::list<size_t, Fanout> seq;
    std::vector<size_t> ref;
    std::mt19937_64 rng(0xDEADBEEFULL + Fanout);

    // 1. 构建多层树
    for (size_t i = 0; i < count; ++i) {
      size_t pos = rng() % (ref.size() + 1);
      seq.insert(i, pos);
      ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), i);
    }
    const size_t peak_height = seq.tree_height();
    assert(peak_height >= 1);
    verify_list_matches(seq, ref);

    // 2. 随机混合插入与删除（覆盖左借位、右借位、左合并、右合并及滞回区间）
    for (size_t step = 0; step < count; ++step) {
      if (!ref.empty() && (step % 3 != 0)) {
        size_t pos = 0;
        if (step % 6 == 1) {
          pos = 0;
        } else if (step % 6 == 2) {
          pos = ref.size() - 1;
        } else {
          pos = rng() % ref.size();
        }
        seq.erase(pos);
        ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
      } else {
        size_t pos = rng() % (ref.size() + 1);
        size_t val = count + step;
        seq.insert(val, pos);
        ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), val);
      }
    }
    verify_list_matches(seq, ref);

    // 3. 持续删除至清空，验证树高坍缩回 0（证明叶子与内部节点合并均生效）
    size_t half = ref.size() / 2;
    while (ref.size() > half) {
      size_t pos = rng() % ref.size();
      seq.erase(pos);
      ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
    }
    verify_list_matches(seq, ref);

    while (!ref.empty()) {
      size_t pos =
          (ref.size() % 3 == 0)
              ? 0
              : ((ref.size() % 3 == 1) ? ref.size() - 1 : rng() % ref.size());
      seq.erase(pos);
      ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
    }
    assert(seq.empty());
    assert(seq.tree_height() == 0);
    assert(seq.begin() == seq.end());
    assert(seq.rbegin() == seq.rend());

    // 4. 清空后重新插入并验证对象池 freelist 复用正确性
    for (size_t i = 0; i < count / 2 + 5; ++i) {
      size_t pos = rng() % (ref.size() + 1);
      seq.insert(i * 7, pos);
      ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), i * 7);
    }
    verify_list_matches(seq, ref);

    std::cout << "[PASS] list<" << Fanout << "> erase/merge " << label
              << " (peak_height=" << peak_height << " -> 0)\n";
  }

  void test_list_borrow_and_merge_targeted() {
    // fanout=4, merge_threshold=1: 精确构造借位（左借/右借）与合并场景
    {
      maotl::list<size_t, 4> seq;
      std::vector<size_t> ref;
      // 先尾部插入 6 个元素，分裂成 [0,1] (size=2) 和 [2,3,4,5] (size=4)
      for (size_t i = 0; i < 6; ++i) {
        seq.insert(i, ref.size());
        ref.push_back(i);
      }
      assert(seq.tree_height() == 1);
      // 删掉左叶子的第 0 个元素：左叶子 size=1 <= merge_threshold(1)，右叶子
      // size=4， 1 + 4 > 4 无法合并 -> 触发 borrow_leaf_from_right
      seq.erase(0);
      ref.erase(ref.begin());
      verify_list_matches(seq, ref);
      assert(seq.tree_height() == 1);

      // 继续删至总数 <= 4，触发 merge_leaf_nodes 与根坍缩 -> height == 0
      seq.erase(0);
      ref.erase(ref.begin());
      seq.erase(0);
      ref.erase(ref.begin());
      verify_list_matches(seq, ref);
      assert(seq.tree_height() == 0);
    }

    // 构造左满右欠载，触发 borrow_leaf_from_left
    {
      maotl::list<size_t, 4> seq;
      std::vector<size_t> ref;
      // 插入 4 个元素后在头部再插 2 个，使左叶子 size=4，右叶子 size=2
      for (size_t i = 0; i < 4; ++i) {
        seq.insert(i + 10, ref.size());
        ref.push_back(i + 10);
      }
      seq.insert(1, 0);
      ref.insert(ref.begin(), 1);
      seq.insert(0, 0);
      ref.insert(ref.begin(), 0);
      assert(seq.tree_height() == 1);
      // 删掉右叶子元素：右叶子 size=1 <= 1，左叶子 size=4 -> 1 + 4 > 4 触发
      // borrow_leaf_from_left
      seq.erase(ref.size() - 1);
      ref.pop_back();
      verify_list_matches(seq, ref);
      assert(seq.tree_height() == 1);
    }

    // 非平凡类型 std::string 的删除与合并
    {
      maotl::list<std::string, 4> sseq;
      std::vector<std::string> sref;
      std::mt19937_64 rng(2026);
      for (size_t i = 0; i < 120; ++i) {
        size_t pos = rng() % (sref.size() + 1);
        std::string s = "str-" + std::to_string(i);
        sseq.insert(s, pos);
        sref.insert(sref.begin() + static_cast<std::ptrdiff_t>(pos), s);
      }
      while (!sref.empty()) {
        size_t pos = rng() % sref.size();
        sseq.erase(pos);
        sref.erase(sref.begin() + static_cast<std::ptrdiff_t>(pos));
        if (sref.size() % 17 == 0) {
          assert(sseq.size() == sref.size());
          for (size_t i = 0; i < sref.size(); ++i) {
            assert(sseq[i] == sref[i]);
          }
        }
      }
      assert(sseq.empty() && sseq.tree_height() == 0);
    }

    std::cout << "[PASS] list targeted borrow/merge & string erase\n";
  }

  void test_list() {
    test_list_with_fanout<2>(200, "min fanout=2 (deep tree)");
    test_list_with_fanout<3>(300, "odd fanout=3");
    test_list_with_fanout<4>(500, "even fanout=4");
    test_list_with_fanout<5>(500, "odd fanout=5");
    test_list_with_fanout<128>(2000, "index_list fanout=128");
    test_list_iterators();
    test_list_borrow_and_merge_targeted();
    test_list_erase_and_merge<2>(200, "fanout=2 (threshold=0)");
    test_list_erase_and_merge<3>(300, "fanout=3 (threshold=0)");
    test_list_erase_and_merge<4>(500, "fanout=4 (threshold=1)");
    test_list_erase_and_merge<5>(500, "fanout=5 (threshold=1)");
    test_list_erase_and_merge<10>(800, "fanout=10 (threshold=3)");
    test_list_erase_and_merge<128>(3000, "fanout=128 (threshold=38)");

    // 自定义 IndexType 测试（uint32_t 与 uint16_t）
    {
      maotl::list<std::uint32_t, 128, std::uint32_t> seq32;
      std::vector<std::uint32_t> ref32;
      std::mt19937 rng(3232);
      for (std::uint32_t i = 0; i < 2000; ++i) {
        std::uint32_t pos = rng() % (ref32.size() + 1);
        seq32.insert(i, pos);
        ref32.insert(ref32.begin() + static_cast<std::ptrdiff_t>(pos), i);
      }
      for (std::uint32_t i = 0; i < 1000; ++i) {
        std::uint32_t pos = rng() % ref32.size();
        seq32.erase(pos);
        ref32.erase(ref32.begin() + static_cast<std::ptrdiff_t>(pos));
      }
      assert(seq32.size() == ref32.size());
      for (std::uint32_t i = 0; i < ref32.size(); ++i) {
        assert(seq32[i] == ref32[i]);
      }
      std::uint32_t idx = 0;
      for (auto v : seq32) {
        assert(v == ref32[idx++]);
      }
      assert(idx == ref32.size());

      maotl::list<std::size_t, 32, std::uint16_t> seq16;
      for (std::uint16_t i = 0; i < 500; ++i) {
        seq16.insert(i * 3, i / 2);
      }
      assert(seq16.size() == 500);
      while (!seq16.empty()) {
        seq16.erase(0);
      }
      assert(seq16.empty() && seq16.tree_height() == 0);
      std::cout << "[PASS] list custom IndexType (uint32_t & uint16_t)\n";
    }

    // 异构扇出测试（LeafFanout != InternalFanout，含平凡与非平凡类型）
    {
      auto run_hetero = []<typename T, std::size_t LF, std::size_t IF>(
                            auto make_val, std::size_t n) {
        maotl::list<T, LF, std::uint32_t, IF> seq;
        std::vector<T> ref;
        std::mt19937 rng(LF * 1000 + IF);
        for (std::size_t i = 0; i < n; ++i) {
          std::uint32_t pos = rng() % (ref.size() + 1);
          T v = make_val(i);
          seq.insert(v, pos);
          ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), v);
        }
        for (std::size_t i = 0; i < n / 2; ++i) {
          std::uint32_t pos = rng() % ref.size();
          seq.erase(pos);
          ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
        }
        assert(seq.size() == ref.size());
        for (std::size_t i = 0; i < ref.size(); ++i) {
          assert(seq[static_cast<std::uint32_t>(i)] == ref[i]);
        }
        while (!ref.empty()) {
          std::uint32_t pos = rng() % ref.size();
          seq.erase(pos);
          ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(pos));
        }
        assert(seq.empty() && seq.tree_height() == 0);
      };

      run_hetero.template operator()<std::uint32_t, 4, 8>(
          [](std::size_t i) { return static_cast<std::uint32_t>(i); }, 400);
      run_hetero.template operator()<std::size_t, 8, 4>(
          [](std::size_t i) { return i * 11; }, 400);
      run_hetero.template operator()<std::string, 3, 5>(
          [](std::size_t i) { return "h-" + std::to_string(i); }, 200);
      std::cout << "[PASS] list heterogeneous fanout (Leaf != Internal)\n";
    }

    // 区间删除 erase(first, last) / erase_count / clear 压力测试
    {
      auto test_range_erase =
          []<std::size_t LF, std::size_t IF>(std::size_t n) {
            maotl::list<std::size_t, LF, std::uint32_t, IF> seq;
            std::vector<std::size_t> ref;
            std::mt19937_64 rng(0x55AA00ULL + LF * 31 + IF);

            auto check_all = [&]() {
              assert(seq.size() == ref.size());
              assert(seq.empty() == ref.empty());
              for (std::size_t i = 0; i < ref.size(); ++i) {
                assert(seq[static_cast<std::uint32_t>(i)] == ref[i]);
              }
              std::size_t idx = 0;
              for (auto v : seq) {
                assert(v == ref[idx++]);
              }
              assert(idx == ref.size());
              idx = ref.size();
              for (auto it = seq.rbegin(); it != seq.rend(); ++it) {
                assert(*it == ref[--idx]);
              }
              assert(idx == 0);
              idx = 0;
              seq.for_each_chunk([&](std::span<const std::size_t> chunk) {
                for (std::size_t v : chunk) {
                  assert(v == ref[idx++]);
                }
              });
              assert(idx == ref.size());
            };

            for (std::size_t i = 0; i < n; ++i) {
              std::uint32_t pos =
                  static_cast<std::uint32_t>(rng() % (ref.size() + 1));
              seq.insert(i, pos);
              ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), i);
            }

            // 空区间删除
            seq.erase(0, 0);
            seq.erase(seq.size(), seq.size());
            check_all();

            // 随机区间删除 +
            // 随机补插交错（覆盖单叶内、跨叶、跨多棵完整子树、头/尾/中间）
            for (std::size_t round = 0; round < 60 && !ref.empty(); ++round) {
              std::uint32_t a = static_cast<std::uint32_t>(rng() % ref.size());
              std::uint32_t b =
                  static_cast<std::uint32_t>(rng() % (ref.size() - a + 1)) + a;
              if (round % 5 == 0) {
                a = 0;
              } else if (round % 5 == 1) {
                b = static_cast<std::uint32_t>(ref.size());
              }
              if (round % 2 == 0) {
                seq.erase(a, b);
              } else {
                seq.erase_count(a, static_cast<std::uint32_t>(b - a));
              }
              ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(a),
                        ref.begin() + static_cast<std::ptrdiff_t>(b));
              check_all();

              // 补插若干元素验证 freelist 复用
              for (std::size_t k = 0; k < 7; ++k) {
                std::uint32_t pos =
                    static_cast<std::uint32_t>(rng() % (ref.size() + 1));
                std::size_t val = n + round * 100 + k;
                seq.insert(val, pos);
                ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos), val);
              }
            }
            check_all();

            // 整表区间删除 -> 应等价于 clear() 且树高归 0
            seq.erase(0, seq.size());
            ref.clear();
            assert(seq.empty() && seq.tree_height() == 0);
            check_all();
          };

      test_range_erase.template operator()<2, 2>(180);
      test_range_erase.template operator()<3, 3>(240);
      test_range_erase.template operator()<4, 4>(400);
      test_range_erase.template operator()<4, 8>(400);
      test_range_erase.template operator()<10, 10>(800);
      test_range_erase.template operator()<128, 128>(3000);

      // 非平凡类型 std::string 区间删除
      maotl::list<std::string, 4> sseq;
      std::vector<std::string> sref;
      for (std::size_t i = 0; i < 120; ++i) {
        std::string s = "range-" + std::to_string(i);
        sseq.insert(s, sseq.size());
        sref.push_back(s);
      }
      sseq.erase(15, 95);
      sref.erase(sref.begin() + 15, sref.begin() + 95);
      assert(sseq.size() == sref.size());
      for (std::size_t i = 0; i < sref.size(); ++i) {
        assert(sseq[i] == sref[i]);
      }
      sseq.clear();
      assert(sseq.empty() && sseq.tree_height() == 0);
      std::cout << "[PASS] list range erase (erase[first,last), erase_count, "
                   "clear)\n";
    }

    // 区间插入 + 区间读写 + 区间分块遍历压力测试
    {
      auto test_range_rw_insert = []<std::size_t LF, std::size_t IF>() {
        maotl::list<std::size_t, LF, std::uint32_t, IF> seq;
        std::vector<std::size_t> ref;
        std::mt19937_64 rng(0xCAFE00ULL + LF * 17 + IF);

        auto verify = [&]() {
          assert(seq.size() == ref.size());
          auto all = seq.read_range(0, seq.size());
          assert(all == ref);
          std::size_t idx = 0;
          for (auto v : seq) {
            assert(v == ref[idx++]);
          }
          assert(idx == ref.size());
          idx = ref.size();
          for (auto it = seq.rbegin(); it != seq.rend(); ++it) {
            assert(*it == ref[--idx]);
          }
          assert(idx == 0);
        };

        // 1. 空容器一次性大批量插入（直接自底向上长高多层）
        std::vector<std::size_t> init_batch(600);
        for (std::size_t i = 0; i < init_batch.size(); ++i) {
          init_batch[i] = i + 1;
        }
        seq.insert(0, std::span<const std::size_t>{init_batch});
        ref = init_batch;
        verify();

        // 2. 多轮随机位置批量插入（覆盖 0/1/单叶内/跨多叶/跨多内部节点）+
        // 区间读写 + 区间删
        for (std::size_t round = 0; round < 30; ++round) {
          std::size_t batch_len =
              (round % 5 == 0)
                  ? 0
                  : ((round % 5 == 1) ? 1 : (rng() % (LF * 3 + 5) + 2));
          std::vector<std::size_t> batch(batch_len);
          for (std::size_t i = 0; i < batch_len; ++i) {
            batch[i] = (round + 1) * 10000 + i;
          }
          std::uint32_t pos =
              static_cast<std::uint32_t>(rng() % (ref.size() + 1));
          seq.insert(pos, std::span<const std::size_t>{batch});
          ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(pos),
                     batch.begin(), batch.end());

          // 随机区间读
          std::uint32_t a = static_cast<std::uint32_t>(rng() % ref.size());
          std::uint32_t b =
              static_cast<std::uint32_t>(rng() % (ref.size() - a + 1)) + a;
          std::vector<std::size_t> buf(b - a);
          seq.read_range(a, std::span<std::size_t>{buf});
          assert(std::equal(buf.begin(), buf.end(),
                            ref.begin() + static_cast<std::ptrdiff_t>(a)));

          // 随机区间写（不破坏结构，不失效迭代器）
          std::vector<std::size_t> patch(b - a);
          for (std::size_t i = 0; i < patch.size(); ++i) {
            patch[i] = 9000000ULL + round * 1000 + i;
          }
          auto it_before = seq.begin();
          seq.write_range(a, std::span<const std::size_t>{patch});
          std::copy(patch.begin(), patch.end(),
                    ref.begin() + static_cast<std::ptrdiff_t>(a));
          assert(*it_before == ref[0]); // write_range 不使迭代器失效

          // 区间 for_each_chunk 原地修改 (+1)
          seq.for_each_chunk(a, b, [](std::span<std::size_t> chunk) {
            for (auto &x : chunk) {
              x += 1;
            }
          });
          for (std::size_t i = a; i < b; ++i) {
            ref[i] += 1;
          }

          if (round % 4 == 3 && ref.size() > 20) {
            std::uint32_t ea = static_cast<std::uint32_t>(rng() % ref.size());
            std::uint32_t eb =
                ea + static_cast<std::uint32_t>(rng() % (ref.size() - ea + 1));
            seq.erase(ea, eb);
            ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(ea),
                      ref.begin() + static_cast<std::ptrdiff_t>(eb));
          }
          verify();
        }
      };

      test_range_rw_insert.template operator()<2, 2>();
      test_range_rw_insert.template operator()<3, 3>();
      test_range_rw_insert.template operator()<4, 8>();
      test_range_rw_insert.template operator()<10, 10>();
      test_range_rw_insert.template operator()<128, 128>();

      // 初始化列表重载 + 非平凡类型 std::string
      maotl::list<std::string, 4> sseq;
      sseq.insert(0, {"a", "b", "c", "d", "e", "f"});
      sseq.insert(2, {"x1", "x2", "x3", "x4", "x5"});
      sseq.write_range(1, {"B", "X1", "X2"});
      auto sub = sseq.read_range(0, 5);
      assert((sub == std::vector<std::string>{"a", "B", "X1", "X2", "x3"}));
      std::cout << "[PASS] list range insert, read_range, write_range, "
                   "chunk[first,last)\n";
    }

    // 非平凡类型测试
    maotl::list<std::string, 4> sseq;
    std::vector<std::string> sref;
    for (size_t i = 0; i < 100; ++i) {
      size_t pos = i % (sref.size() + 1);
      std::string val = "item-" + std::to_string(i);
      sseq.insert(val, pos);
      sref.insert(sref.begin() + static_cast<std::ptrdiff_t>(pos), val);
    }
    assert(sseq.size() == sref.size());
    for (size_t i = 0; i < sref.size(); ++i) {
      assert(sseq[i] == sref[i]);
    }
    std::cout << "[PASS] list<std::string, 4> (100 elements)\n";

    // bulk_load 与右边界尾插满载优化测试
    {
      std::vector<std::uint32_t> data(5000);
      for (std::uint32_t i = 0; i < 5000; ++i) {
        data[i] = i * 7 + 3;
      }
      maotl::list<std::uint32_t, 16, std::uint32_t, 8> bseq;
      bseq.bulk_load({});
      assert(bseq.empty() && bseq.tree_height() == 0);

      bseq.bulk_load(std::span<const std::uint32_t>{data});
      assert(bseq.size() == data.size());
      for (std::uint32_t i = 0; i < data.size(); ++i) {
        assert(bseq[i] == data[i]);
      }
      // 验证 bulk_load 后继续随机插删与反向遍历
      std::mt19937_64 rng(0xB01C2026ULL);
      std::vector<std::uint32_t> ref = data;
      for (int step = 0; step < 300; ++step) {
        std::uint32_t p = static_cast<std::uint32_t>(rng() % ref.size());
        bseq.erase(p);
        ref.erase(ref.begin() + static_cast<std::ptrdiff_t>(p));
        std::uint32_t q = static_cast<std::uint32_t>(rng() % (ref.size() + 1));
        std::uint32_t v = static_cast<std::uint32_t>(step + 99999);
        bseq.insert(v, q);
        ref.insert(ref.begin() + static_cast<std::ptrdiff_t>(q), v);
      }
      assert(bseq.size() == ref.size());
      for (std::size_t i = 0; i < ref.size(); ++i) {
        assert(bseq[static_cast<std::uint32_t>(i)] == ref[i]);
      }

      // 顺序尾插满载测试 + 立即尾删触发借位/合并
      maotl::list<std::uint32_t, 8, std::uint32_t, 8> tseq;
      for (std::uint32_t i = 0; i < 500; ++i) {
        tseq.insert(i, tseq.size());
      }
      assert(tseq.size() == 500);
      for (std::uint32_t i = 0; i < 500; ++i) {
        assert(tseq[i] == i);
      }
      for (int i = 499; i >= 0; --i) {
        tseq.erase(static_cast<std::uint32_t>(i));
      }
      assert(tseq.empty() && tseq.tree_height() == 0);
      std::cout << "[PASS] list bulk_load & right-edge tail-append\n";
    }
  }

  void test_cmd_channel() {
    using namespace cmd_channel_commands;
    using Channel =
        maotl::cmd_channel<^^cmd_channel_commands, std::vector<int> &>;
    static_assert(maotl::detail::get_cmd_type<^^cmd_channel_commands>(
                      maotl::detail::cmdid<^^cmd_channel_commands, Append>) ==
                  ^^Append);

    std::vector<int> out;
    Channel channel;
    channel.send_buffer();
    auto failing_payload = std::make_shared<int>();
    std::weak_ptr<int> failed = failing_payload;
    channel.addto_buffer(Callback{[payload = std::move(failing_payload)] {
      throw std::runtime_error("command failed");
    }});
    AppendAlias first{0};
    channel.addto_buffer(first);
    channel.recieve_all(out);
    assert(out.empty());
    channel.send_buffer();
    for (int value : {1, 2, 3}) {
      channel.addto_buffer(Append{value});
      channel.send_buffer();
    }
    try {
      channel.recieve_all(out);
      assert(false);
    } catch (const std::runtime_error &) {
    }
    assert(failed.expired());
    assert(out.empty());

    // The first send fills the wrapped queue, and the second expands it.
    channel.addto_buffer(MoveOnly{std::make_unique<int>(4), {}});
    channel.send_buffer();
    channel.addto_buffer(Append{5});
    channel.send_buffer();
    channel.recieve_all(out);
    assert((out == std::vector{0, 1, 2, 3, 4, 5}));

    std::weak_ptr<int> published, staged;
    {
      Channel pending;
      auto payload = std::make_shared<int>();
      published = payload;
      pending.addto_buffer(MoveOnly{{}, std::move(payload)});
      pending.send_buffer();
      payload = std::make_shared<int>();
      staged = payload;
      pending.addto_buffer(MoveOnly{{}, std::move(payload)});
      assert(!published.expired() && !staged.expired());
    }
    assert(published.expired() && staged.expired());
    std::cout
        << "[PASS] cmd_channel batching, FIFO, exceptions and ownership\n";
  }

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

int main() {
  test_collision_geometry();
  test_gettoi();
  test_makecircle();
  test_fundamentals_and_enums();
  test_strings();
  test_vectors();
  test_span_serialization();
  test_structs_and_packable();
  test_sequential_unpack_with_offset();
  test_serde_bounds();
  test_list();
  test_cmd_channel();
  test_reflection_name_groups();
  test_reflectable_registry();
  test_reflection_method_replacement();
  test_reflection_bindings();
  test_dynamic_reflection_updates();
  maotl_tests::atomic_bits();
  maotl_tests::network();

  std::cout << "\nAll tests passed!\n";
  return 0;
}
