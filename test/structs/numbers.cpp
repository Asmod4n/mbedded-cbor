#include <cbor/decode.hpp>
#include <cbor/diagnostic_notation.hpp>
#include <cbor/error.hpp>
#include <cbor/structs.hpp>

#include <doctest/doctest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <expected>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

using cbor::error;

namespace structs_numbers
{
namespace
{

std::string bytes_of(std::string_view const edn)
{
    auto const bytes = cbor::diag2cbor(edn);
    REQUIRE(bytes.has_value());
    return *bytes;
}

template <class T>
error error_of_get(std::string_view const edn)
{
    auto const tree = cbor::decode(bytes_of(edn));
    REQUIRE(tree.has_value());
    auto const value = (*tree)->get<T>();
    REQUIRE_FALSE(value.has_value());
    return value.error();
}

struct sample {
    std::vector<int> values;
};

struct sample_queue {
    std::deque<int> values;
};

struct measure {
    double value;
    float rough;
};

} // namespace
// A float member reads a float of any width whose value float holds exactly, as an integer member reads an
// integer that it holds. 1.5 written in eight bytes is such a value; 0.1 in eight bytes is not.
TEST_CASE("numbers: a float member reads a double that float holds exactly, and else gives number_out_of_range")
{
    auto const exact = cbor::structs<measure>::decode(bytes_of(R"({"value": 0, "rough": 1.5_3})"));
    REQUIRE(exact.has_value());
    CHECK_EQ((*exact)->rough, 1.5f);
    auto const inexact = cbor::structs<measure>::decode(bytes_of(R"({"value": 0, "rough": 0.1_3})"));
    REQUIRE_FALSE(inexact.has_value());
    CHECK_EQ(inexact.error(), error::number_out_of_range);
}

// A variant reads the first alternative that takes the value, in the order of the alternatives. A double takes an
// integer that it holds exactly, so a variant whose first alternative is a text reads 21 into its double. A float
// does not take 0.1 in eight bytes, so the double after it takes that value.
TEST_CASE("numbers: a variant reads the first alternative that takes the value")
{
    auto const whole = cbor::structs<std::variant<std::string, double>>::decode(bytes_of("21"));
    REQUIRE(whole.has_value());
    REQUIRE(std::holds_alternative<double>(**whole));
    CHECK_EQ(std::get<double>(**whole), 21.0);
    auto const first = cbor::structs<std::variant<int, double>>::decode(bytes_of("21"));
    REQUIRE(first.has_value());
    CHECK_EQ(std::get<int>(**first), 21);
    auto const narrow = cbor::structs<std::variant<float, double>>::decode(bytes_of("1.5_3"));
    REQUIRE(narrow.has_value());
    CHECK_EQ(std::get<float>(**narrow), 1.5f);
    auto const wide = cbor::structs<std::variant<float, double>>::decode(bytes_of("0.1_3"));
    REQUIRE(wide.has_value());
    CHECK_EQ(std::get<double>(**wide), 0.1);
    auto const large = cbor::structs<std::variant<float, double>>::decode(bytes_of("16777217"));
    REQUIRE(large.has_value());
    CHECK_EQ(std::get<double>(**large), 16777217.0);
}

// A bignum is an integer (RFC 8949 3.4.3), so an integer member reads it as item::get reads it: the value where the
// member holds it, and else the error of item::get.
TEST_CASE("numbers: an integer member reads a bignum as item::get reads it")
{
    auto const large = cbor::structs<std::int64_t>::decode(bytes_of("2(h'010000000000000000')"));
    REQUIRE_FALSE(large.has_value());
    CHECK_EQ(large.error(), error_of_get<std::int64_t>("2(h'010000000000000000')"));
    CHECK_EQ(large.error(), error::number_out_of_range);
    auto const small = cbor::structs<std::int64_t>::decode(bytes_of("3(h'ff')"));
    REQUIRE(small.has_value());
    auto const tree = cbor::decode(bytes_of("3(h'ff')"));
    REQUIRE(tree.has_value());
    CHECK_EQ(**small, (*tree)->get<std::int64_t>());
    CHECK_EQ(**small, -256);
}

} // namespace structs_numbers

CBOR_DEFINE_TYPE_MEMBERS(structs_numbers::sample, cbor::untagged, values);
CBOR_DEFINE_TYPE_MEMBERS(structs_numbers::sample_queue, cbor::untagged, values);
CBOR_DEFINE_TYPE_MEMBERS(structs_numbers::measure, cbor::untagged, value, rough);

namespace structs_numbers
{

// Other encoders write a list of numbers as a plain array; the reader takes it beside the typed array of RFC
// 8746.
TEST_CASE("numbers: structs<T>::decode reads a plain array into a vector, an array and a deque of int")
{
    auto const vector = cbor::structs<std::vector<int>>::decode(bytes_of("[1, -2, 3]"));
    REQUIRE(vector.has_value());
    CHECK_EQ(**vector, std::vector{1, -2, 3});
    auto const array = cbor::structs<std::array<int, 3>>::decode(bytes_of("[1, -2, 3]"));
    REQUIRE(array.has_value());
    CHECK_EQ(**array, std::array{1, -2, 3});
    auto const deque = cbor::structs<std::deque<int>>::decode(bytes_of("[1, -2, 3]"));
    REQUIRE(deque.has_value());
    CHECK_EQ(**deque, std::deque{1, -2, 3});
    auto const member = cbor::structs<sample>::decode(bytes_of(R"({"values": [4, 5]})"));
    REQUIRE(member.has_value());
    CHECK_EQ((*member)->values, std::vector{4, 5});
}

// A std::array has a fixed count, as a std::array read from a typed array has.
TEST_CASE(
    "numbers: structs<T>::decode gives incorrect_type for a plain array of another count into a std::array")
{
    auto const shorter = cbor::structs<std::array<int, 3>>::decode(bytes_of("[1, 2]"));
    REQUIRE_FALSE(shorter.has_value());
    CHECK_EQ(shorter.error(), error::incorrect_type);
}

// cbor::encode writes a std::vector<int> as a typed array; each of the three containers reads it.
TEST_CASE("numbers: structs<T>::decode reads a typed array into a vector, an array and a deque of int")
{
    auto const typed = cbor::encode(std::vector{1, -2, 3});
    REQUIRE(typed.has_value());
    auto const vector = cbor::structs<std::vector<int>>::decode(std::string(*typed));
    REQUIRE(vector.has_value());
    CHECK_EQ(**vector, std::vector{1, -2, 3});
    auto const array = cbor::structs<std::array<int, 3>>::decode(std::string(*typed));
    REQUIRE(array.has_value());
    CHECK_EQ(**array, std::array{1, -2, 3});
    auto const deque = cbor::structs<std::deque<int>>::decode(std::string(*typed));
    REQUIRE(deque.has_value());
    CHECK_EQ(**deque, std::deque{1, -2, 3});
    auto const written = cbor::encode(sample{{4, 5}});
    REQUIRE(written.has_value());
    auto const member = cbor::structs<sample_queue>::decode(std::string(*written));
    REQUIRE(member.has_value());
    CHECK_EQ((*member)->values, std::deque{4, 5});
}

// Each element of a plain array is read as item::get reads a number of the element type.
TEST_CASE(
    "numbers: an element of a plain array that the element type cannot hold gives the error of item::get")
{
    auto const wide = cbor::structs<std::vector<std::uint8_t>>::decode(bytes_of("[1, 300]"));
    REQUIRE_FALSE(wide.has_value());
    CHECK_EQ(wide.error(), error_of_get<std::uint8_t>("300"));
    CHECK_EQ(wide.error(), error::number_out_of_range);
    auto const negative = cbor::structs<std::deque<std::uint32_t>>::decode(bytes_of("[-1]"));
    REQUIRE_FALSE(negative.has_value());
    CHECK_EQ(negative.error(), error_of_get<std::uint32_t>("-1"));
    auto const fraction = cbor::structs<std::array<int, 1>>::decode(bytes_of("[1.5]"));
    REQUIRE_FALSE(fraction.has_value());
    CHECK_EQ(fraction.error(), error_of_get<int>("1.5"));
    auto const text = cbor::structs<std::vector<int>>::decode(bytes_of(R"(["1"])"));
    REQUIRE_FALSE(text.has_value());
    CHECK_EQ(text.error(), error_of_get<int>(R"("1")"));
}

// A plain array of doubles from another encoder holds an integer where the value is whole.
TEST_CASE("numbers: structs<T>::decode reads integers and floats of a plain array into a vector of double")
{
    auto const mixed = cbor::structs<std::vector<double>>::decode(bytes_of("[1, 2.5, -3]"));
    REQUIRE(mixed.has_value());
    CHECK_EQ(**mixed, std::vector{1.0, 2.5, -3.0});
}

// A byte string is the form of bytes in CBOR; a vector of bytes reads it beside tag 64.
TEST_CASE("numbers: structs<T>::decode reads a byte string into a vector of std::uint8_t and of std::byte")
{
    auto const octets = cbor::structs<std::vector<std::uint8_t>>::decode(bytes_of("'ab'"));
    REQUIRE(octets.has_value());
    CHECK_EQ(**octets, std::vector<std::uint8_t>{'a', 'b'});
    auto const bytes = cbor::structs<std::vector<std::byte>>::decode(bytes_of("'ab'"));
    REQUIRE(bytes.has_value());
    CHECK_EQ(**bytes, std::vector{std::byte{'a'}, std::byte{'b'}});
    auto const empty = cbor::structs<std::vector<std::byte>>::decode(bytes_of("''"));
    REQUIRE(empty.has_value());
    CHECK((*empty)->empty());
    auto const plain = cbor::structs<std::vector<std::byte>>::decode(bytes_of("[1, 2]"));
    REQUIRE(plain.has_value());
    CHECK_EQ(**plain, std::vector{std::byte{1}, std::byte{2}});
}

// Other encoders write a whole number as an integer, also where the schema says double.
TEST_CASE("numbers: structs<T>::decode reads an integer into a double and a float member")
{
    auto const whole = cbor::structs<measure>::decode(bytes_of(R"({"value": 21, "rough": -21})"));
    REQUIRE(whole.has_value());
    CHECK_EQ((*whole)->value, 21.0);
    CHECK_EQ((*whole)->rough, -21.0f);
}

// 2^53 + 1 needs 54 bits of significand, and 2^24 + 1 needs 25; item::get<double>() refuses the first.
TEST_CASE("numbers: an integer that the floating type does not hold exactly gives number_out_of_range")
{
    auto const wide = cbor::structs<measure>::decode(bytes_of(R"({"value": 9007199254740993, "rough": 0})"));
    REQUIRE_FALSE(wide.has_value());
    CHECK_EQ(wide.error(), error_of_get<double>("9007199254740993"));
    CHECK_EQ(wide.error(), error::number_out_of_range);
    auto const rough = cbor::structs<measure>::decode(bytes_of(R"({"value": 0, "rough": 16777217})"));
    REQUIRE_FALSE(rough.has_value());
    CHECK_EQ(rough.error(), error::number_out_of_range);
    auto const exact =
        cbor::structs<measure>::decode(bytes_of(R"({"value": 9007199254740992, "rough": 16777216})"));
    REQUIRE(exact.has_value());
    CHECK_EQ((*exact)->value, 9007199254740992.0);
    CHECK_EQ((*exact)->rough, 16777216.0f);
}

// A float member reads a float of any width whose value float holds exactly, as an integer member reads an
// integer that it holds. 1.5 written in eight bytes is such a value; 0.1 in eight bytes is not.
TEST_CASE("numbers: a float member reads a double that float holds exactly, and else gives number_out_of_range")
{
    auto const exact = cbor::structs<measure>::decode(bytes_of(R"({"value": 0, "rough": 1.5_3})"));
    REQUIRE(exact.has_value());
    CHECK_EQ((*exact)->rough, 1.5f);
    auto const inexact = cbor::structs<measure>::decode(bytes_of(R"({"value": 0, "rough": 0.1_3})"));
    REQUIRE_FALSE(inexact.has_value());
    CHECK_EQ(inexact.error(), error::number_out_of_range);
}

// A variant reads the first alternative that takes the value, in the order of the alternatives. A double takes an
// integer that it holds exactly, so a variant whose first alternative is a text reads 21 into its double. A float
// does not take 0.1 in eight bytes, so the double after it takes that value.
TEST_CASE("numbers: a variant reads the first alternative that takes the value")
{
    auto const whole = cbor::structs<std::variant<std::string, double>>::decode(bytes_of("21"));
    REQUIRE(whole.has_value());
    REQUIRE(std::holds_alternative<double>(**whole));
    CHECK_EQ(std::get<double>(**whole), 21.0);
    auto const first = cbor::structs<std::variant<int, double>>::decode(bytes_of("21"));
    REQUIRE(first.has_value());
    CHECK_EQ(std::get<int>(**first), 21);
    auto const narrow = cbor::structs<std::variant<float, double>>::decode(bytes_of("1.5_3"));
    REQUIRE(narrow.has_value());
    CHECK_EQ(std::get<float>(**narrow), 1.5f);
    auto const wide = cbor::structs<std::variant<float, double>>::decode(bytes_of("0.1_3"));
    REQUIRE(wide.has_value());
    CHECK_EQ(std::get<double>(**wide), 0.1);
    auto const large = cbor::structs<std::variant<float, double>>::decode(bytes_of("16777217"));
    REQUIRE(large.has_value());
    CHECK_EQ(std::get<double>(**large), 16777217.0);
}

// A bignum is an integer (RFC 8949 3.4.3), so an integer member reads it as item::get reads it: the value where the
// member holds it, and else the error of item::get.
TEST_CASE("numbers: an integer member reads a bignum as item::get reads it")
{
    auto const large = cbor::structs<std::int64_t>::decode(bytes_of("2(h'010000000000000000')"));
    REQUIRE_FALSE(large.has_value());
    CHECK_EQ(large.error(), error_of_get<std::int64_t>("2(h'010000000000000000')"));
    CHECK_EQ(large.error(), error::number_out_of_range);
    auto const small = cbor::structs<std::int64_t>::decode(bytes_of("3(h'ff')"));
    REQUIRE(small.has_value());
    auto const tree = cbor::decode(bytes_of("3(h'ff')"));
    REQUIRE(tree.has_value());
    CHECK_EQ(**small, (*tree)->get<std::int64_t>());
    CHECK_EQ(**small, -256);
}

} // namespace structs_numbers
